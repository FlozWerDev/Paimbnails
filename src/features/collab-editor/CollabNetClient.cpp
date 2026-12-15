#include "CollabNetClient.hpp"
#include "../../core/RuntimeLifecycle.hpp"

#include "../../utils/Localization.hpp"
#include "../../utils/MainThreadDelay.hpp"
#include "../../utils/WebHelper.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <cctype>
#include <chrono>

using namespace geode::prelude;

namespace paimon::collab {

namespace {

using paimon::loc::tx;

// covers the short host-startup/reconnect window without hiding a bad room code.
constexpr int kJoinMaxRetries = 3;
constexpr int kJoinRetryMs = 2500;
constexpr int kTransientMaxRetries = 4;
constexpr int kTransientRetryMs = 2000;
constexpr int kHostReconnectMaxRetries = 40;
constexpr int kHostReconnectRetryMs = 2500;
constexpr int kEmptyPollDelayMs = 10;

bool isTransientHttpError(int status) {
    return status == 0 || status == 408 || status == 429 || status >= 500;
}

std::string normalizeBaseUrl(std::string value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) {
        value.erase(value.begin());
    }
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) {
        value.pop_back();
    }
    while (!value.empty() && value.back() == '/') value.pop_back();
    return value;
}

std::string normalizeRoomCode(std::string const& value) {
    std::string out;
    out.reserve(value.size());
    for (unsigned char ch : value) {
        if (std::isalnum(ch)) out.push_back(static_cast<char>(std::toupper(ch)));
    }
    return out;
}

// server error envelope {error:{code,message}} with per-call fallbacks.
std::pair<std::string, std::string> parseErrorBody(
    geode::Result<matjson::Value, matjson::ParseError> const& parsed, std::string code, std::string message) {
    if (parsed) {
        auto v = parsed.unwrap();
        if (v.contains("error")) {
            code = v["error"]["code"].asString().unwrapOr(code);
            message = v["error"]["message"].asString().unwrapOr(message);
        }
    }
    return {std::move(code), std::move(message)};
}
}

CollabNetClient::~CollabNetClient() {
    // invalidate callbacks before stop() dispatches its best-effort leave.
    m_lifetime.reset();
    stop();
    m_onMessage = {};
    m_onState = {};
}

void CollabNetClient::setCallbacks(MessageCb onMessage, StateCb onState) {
    m_onMessage = std::move(onMessage);
    m_onState = std::move(onState);
}

std::string CollabNetClient::apiUrl(std::string const& suffix) const {
    return m_base + suffix;
}

void CollabNetClient::start(std::string baseUrl, std::string roomCode, std::string username,
                            PeerAppearance appearance, ConnectMode mode) {
    beginStart(std::move(baseUrl), std::move(roomCode), std::move(username),
               std::move(appearance), mode, false);
}

void CollabNetClient::beginStart(std::string baseUrl, std::string roomCode, std::string username,
                                 PeerAppearance appearance, ConnectMode mode,
                                 bool preserveResumeToken) {
    std::string resumeToken = preserveResumeToken ? m_resumeToken : "";
    // host recovery keeps the old room alive until create-room replaces its session.
    stopInternal(!(preserveResumeToken && mode == ConnectMode::Create));
    m_base = normalizeBaseUrl(std::move(baseUrl));
    m_room = normalizeRoomCode(roomCode);
    m_user = std::move(username);
    m_appearance = std::move(appearance);
    m_resumeToken = std::move(resumeToken);
    m_mode = mode;
    m_active = true;
    m_pollFailures = 0;
    m_joinRetries = 0;
    m_createRetries = 0;
    m_hostReconnectRetries = 0;
    ++m_gen;
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);
    if (m_onState) {
        auto onState = m_onState;
        onState(ConnState::Connecting, tx("Conectando...", "Connecting..."));
        if (lifetime.expired() || !m_active || gen != m_gen) return;
    }
    if (mode == ConnectMode::Create) {
        doCreate();
    } else {
        doJoin();
    }
}

void CollabNetClient::stop() {
    stopInternal(true);
}

void CollabNetClient::stopInternal(bool notifyServer) {
    bool wasJoined = m_joined;
    std::string base = m_base;
    std::string room = m_room;
    int clientId = m_clientId;
    std::string sessionToken = m_sessionToken;

    m_active = false;
    m_joined = false;
    m_clientId = 0;
    m_sessionToken.clear();
    m_resumeToken.clear();
    m_resyncInFlight = false;
    m_pollFailures = 0;
    m_joinRetries = 0;
    m_createRetries = 0;
    m_hostReconnectRetries = 0;
    m_stateRequestsInFlight.clear();
    m_pendingStateRequests.clear();
    ++m_gen; // invalidate in-flight callbacks.

    // best-effort leave so the server frees the slot promptly.
    if (notifyServer && !paimon::isRuntimeShuttingDown() &&
        wasJoined && clientId > 0 && !base.empty()) {
        auto body = matjson::makeObject({
            {"room", room},
            {"client", static_cast<int64_t>(clientId)},
        });
        auto req = web::WebRequest();
        req.header("Content-Type", "application/json");
        req.header("Authorization", "Bearer " + sessionToken);
        req.bodyString(body.dump(matjson::NO_INDENTATION));
        WebHelper::dispatch(std::move(req), "POST", base + "/api/leave",
            [](web::WebResponse) {});
    }
}

void CollabNetClient::restart(ConnectMode mode) {
    if (m_base.empty() || m_room.empty()) return;
    // copy because start() moves its arguments into these members.
    beginStart(std::string(m_base), std::string(m_room), std::string(m_user),
               m_appearance, mode, true);
}

void CollabNetClient::closeRoom() {
    if (!m_active || !m_joined || m_clientId == 0 || m_base.empty()) return;

    auto body = matjson::makeObject({
        {"room", m_room},
        {"client", static_cast<int64_t>(m_clientId)},
    });
    auto req = web::WebRequest();
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + m_sessionToken);
    req.bodyString(body.dump(matjson::NO_INDENTATION));
    WebHelper::dispatch(std::move(req), "POST", apiUrl("/api/close-room"),
        [](web::WebResponse) {});

    // server closes the room; invalidate local state so poll/ops/leave stop.
    m_active = false;
    m_joined = false;
    m_clientId = 0;
    m_sessionToken.clear();
    m_resumeToken.clear();
    m_resyncInFlight = false;
    m_stateRequestsInFlight.clear();
    m_pendingStateRequests.clear();
    ++m_gen;
}

bool CollabNetClient::isOpen() const {
    return m_active && m_joined;
}

void CollabNetClient::requestResync(ResyncCb cb) {
    if (!isOpen() || m_resyncInFlight) {
        if (cb && !isOpen()) cb(false, 0);
        return;
    }
    m_resyncInFlight = true;
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);
    auto body = matjson::makeObject({
        {"room", m_room},
        {"client", static_cast<int64_t>(m_clientId)},
    });
    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(20));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + m_sessionToken);
    req.bodyString(body.dump(matjson::NO_INDENTATION));
    WebHelper::dispatch(std::move(req), "POST", apiUrl("/api/resync"),
        [this, lifetime, gen, cb = std::move(cb)](web::WebResponse res) {
            if (lifetime.expired() || gen != m_gen) return;
            m_resyncInFlight = false;
            if (cb) cb(res.code() == 200, res.code());
        });
}

void CollabNetClient::sendReconcileBuckets(matjson::Value const& buckets, ReconcileBucketsCb cb) {
    if (!isOpen()) {
        if (cb) cb(false, 0, matjson::Value());
        return;
    }
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);
    auto body = matjson::makeObject({
        {"room", m_room},
        {"client", static_cast<int64_t>(m_clientId)},
        {"buckets", buckets},
    });
    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(25));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + m_sessionToken);
    req.bodyString(body.dump(matjson::NO_INDENTATION));
    WebHelper::dispatch(std::move(req), "POST", apiUrl("/api/reconcile-buckets"),
        [this, lifetime, gen, cb = std::move(cb)](web::WebResponse res) {
            if (!cb || lifetime.expired() || gen != m_gen) return;
            auto parsed = matjson::parse(res.string().unwrapOr(""));
            cb(res.code() == 200 && parsed.isOk(), res.code(),
               parsed ? parsed.unwrap() : matjson::Value());
        });
}

void CollabNetClient::onJoinLikeSuccess(matjson::Value value) {
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);
    uint64_t gen = m_gen;
    std::string sessionToken = value["sessionToken"].asString().unwrapOr("");
    if (sessionToken.size() < 32) {
        emitError("upgrade_required", tx("El servidor no entrego una sesion segura", "Server did not provide a secure session"));
        return;
    }
    m_sessionToken = std::move(sessionToken);
    if (auto resume = value["resumeToken"].asString(); resume && !resume.unwrap().empty()) {
        m_resumeToken = resume.unwrap();
    }
    m_clientId = static_cast<int>(value["clientId"].asInt().unwrapOr(0));
    m_joined = true;
    m_pollFailures = 0;
    m_joinRetries = 0;
    m_createRetries = 0;
    m_hostReconnectRetries = 0;
    value["t"] = "join_ok";
    bool isHost = value.contains("isHost") && value["isHost"].asBool().unwrapOr(false);
    log::info("[Collab] joined room={} clientId={} isHost={}", m_room, m_clientId, isHost);
    if (m_onState) {
        auto onState = m_onState;
        onState(ConnState::Connected, tx("Conectado", "Connected"));
        if (lifetime.expired() || !m_active || gen != m_gen) return;
    }
    if (m_onMessage) {
        auto onMessage = m_onMessage;
        onMessage(value);
        if (lifetime.expired() || !m_active || gen != m_gen) return;
    }
    poll();
}

void CollabNetClient::emitError(std::string const& code, std::string const& message) {
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);
    auto onMessage = m_onMessage;
    auto onState = m_onState;
    m_active = false;
    if (onMessage) {
        onMessage(matjson::makeObject({
            {"t", "error"}, {"code", code}, {"message", message},
        }));
        if (lifetime.expired()) return;
    }
    if (onState) onState(ConnState::Disconnected, message);
}

void CollabNetClient::applyAppearanceBody(matjson::Value& body) const {
    body["accountID"] = static_cast<int64_t>(m_appearance.accountID);
    body["iconID"] = static_cast<int64_t>(m_appearance.iconID);
    body["iconType"] = static_cast<int64_t>(m_appearance.iconType);
    body["color1"] = static_cast<int64_t>(m_appearance.color1);
    body["color2"] = static_cast<int64_t>(m_appearance.color2);
    body["glowColor"] = static_cast<int64_t>(m_appearance.glowColor);
    body["glowEnabled"] = m_appearance.glowEnabled;
    if (m_appearance.hasCustomCursor && !m_appearance.cursorData.empty()) {
        body["hasCustomCursor"] = true;
        body["cursorData"] = m_appearance.cursorData;
        body["cursorScale"] = static_cast<double>(m_appearance.cursorScale);
        body["cursorOpacity"] = static_cast<int64_t>(m_appearance.cursorOpacity);
    }
}

void CollabNetClient::doJoin() {
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);

    auto body = matjson::makeObject({
        {"roomCode", m_room},
        {"username", m_user},
        {"protocol", static_cast<int64_t>(kProtocolVersion)},
    });
    applyAppearanceBody(body);

    auto req = web::WebRequest();
    // allow slow vps startup or a temporarily busy host.
    req.timeout(asp::Duration::fromSecs(45));
    req.header("Content-Type", "application/json");
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    log::info("[Collab] join room={} user={} ...", m_room, m_user);
    WebHelper::dispatch(std::move(req), "POST", apiUrl("/api/join"),
        [this, lifetime, gen](web::WebResponse res) {
            if (lifetime.expired() || !m_active || gen != m_gen) return;

            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (res.code() == 200 && parsed) {
                log::info("[Collab] join ok (HTTP 200)");
                onJoinLikeSuccess(parsed.unwrap());
                return;
            }

            log::warn("[Collab] join failed HTTP {} body={}", res.code(), res.string().unwrapOr(""));
            auto [code, message] = parseErrorBody(parsed, "join_failed", tx("No se pudo unir a la sala", "Could not join room"));

            // join never auto-creates; retry startup/reconnect 404s first.
            if (res.code() == 404 && code == "room_not_found") {
                if (m_joinRetries < kJoinMaxRetries) {
                    ++m_joinRetries;
                    if (m_onState) {
                        auto onState = m_onState;
                        onState(ConnState::Connecting, fmt::format(
                            fmt::runtime(tx("La sala aun no aparece; reintentando ({}/{})...",
                                            "Room not found yet; retrying ({}/{})...")),
                            m_joinRetries, kJoinMaxRetries));
                        if (lifetime.expired() || !m_active || gen != m_gen) return;
                    }
                    scheduleJoinRetry(gen, kJoinRetryMs);
                    return;
                }
                emitError("room_not_found",
                    tx("Esa sala no existe. Revisa el codigo con el host o crea una sala nueva.",
                       "That room does not exist. Check the code with the host or create a new room."));
                return;
            }

            if (res.code() == 409 && code == "host_reconnecting") {
                if (m_hostReconnectRetries < kHostReconnectMaxRetries) {
                    ++m_hostReconnectRetries;
                    if (m_onState) {
                        auto onState = m_onState;
                        onState(ConnState::Connecting, fmt::format(
                            fmt::runtime(tx("El host se esta reconectando ({}/{})...",
                                            "Host is reconnecting ({}/{})...")),
                            m_hostReconnectRetries, kHostReconnectMaxRetries));
                        if (lifetime.expired() || !m_active || gen != m_gen) return;
                    }
                    scheduleJoinRetry(gen, kHostReconnectRetryMs);
                    return;
                }
                emitError("host_reconnecting",
                    tx("El host no pudo volver a la sala. Pidele que cree una nueva.",
                       "The host could not rejoin the room. Ask them to create a new one."));
                return;
            }

            if (isTransientHttpError(res.code()) && m_joinRetries < kTransientMaxRetries) {
                ++m_joinRetries;
                if (m_onState) {
                    auto onState = m_onState;
                    onState(ConnState::Connecting, fmt::format(
                        fmt::runtime(tx("Reintentando conexion ({}/{})...",
                                        "Retrying connection ({}/{})...")),
                        m_joinRetries, kTransientMaxRetries));
                    if (lifetime.expired() || !m_active || gen != m_gen) return;
                }
                scheduleJoinRetry(gen, kTransientRetryMs * m_joinRetries);
                return;
            }

            emitError(code, message);
        });
}

void CollabNetClient::doCreate() {
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);

    // empty initial snapshot; the host streams objects via bulk /api/seed after.
    auto body = matjson::makeObject({
        {"roomCode", m_room},
        {"username", m_user},
        {"protocol", static_cast<int64_t>(kProtocolVersion)},
        {"initialObjects", matjson::Value::array()},
    });
    if (!m_resumeToken.empty()) body["resumeToken"] = m_resumeToken;
    applyAppearanceBody(body);

    auto req = web::WebRequest();
    // same slow-start allowance as join.
    req.timeout(asp::Duration::fromSecs(45));
    req.header("Content-Type", "application/json");
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    log::info("[Collab] create-room room={} user={} ...", m_room, m_user);
    WebHelper::dispatch(std::move(req), "POST", apiUrl("/api/create-room"),
        [this, lifetime, gen](web::WebResponse res) {
            if (lifetime.expired() || !m_active || gen != m_gen) return;

            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (res.code() == 200 && parsed) {
                log::info("[Collab] create-room ok (HTTP 200)");
                onJoinLikeSuccess(parsed.unwrap());
                return;
            }

            log::warn("[Collab] create-room failed HTTP {} body={}", res.code(), res.string().unwrapOr(""));
            auto [code, message] = parseErrorBody(parsed, "create_failed", tx("No se pudo crear la sala", "Could not create room"));

            // create mode never silently joins another room; a taken code asks for a new one.
            if (res.code() == 409 && code == "room_exists") {
                emitError("room_exists", tx("Ese codigo ya esta en uso. Genera uno nuevo.", "That code is already in use. Generate a new one."));
                return;
            }

            if (isTransientHttpError(res.code()) && m_createRetries < kTransientMaxRetries) {
                ++m_createRetries;
                if (m_onState) {
                    auto onState = m_onState;
                    onState(ConnState::Connecting, fmt::format(
                        fmt::runtime(tx("Reintentando crear sala ({}/{})...",
                                        "Retrying room creation ({}/{})...")),
                        m_createRetries, kTransientMaxRetries));
                    if (lifetime.expired() || !m_active || gen != m_gen) return;
                }
                scheduleCreateRetry(gen, kTransientRetryMs * m_createRetries);
                return;
            }

            emitError(code, message);
        });
}

void CollabNetClient::poll() {
    if (!m_active || !m_joined) return;
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(35));
    req.header("Authorization", "Bearer " + m_sessionToken);
    std::string url = apiUrl(fmt::format("/api/poll?room={}&client={}", m_room, m_clientId));

    WebHelper::dispatch(std::move(req), "GET", url,
        [this, lifetime, gen](web::WebResponse res) {
            if (lifetime.expired() || !m_active || gen != m_gen) return;

            if (!res.ok()) {
                ++m_pollFailures;
                int shift = std::min(m_pollFailures - 1, 3);
                int delay = std::min(1500 * (1 << shift), 15000);
                delay += (m_clientId * 137 + m_pollFailures * 97) % 400;
                scheduleRetry(gen, delay);
                return;
            }

            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (!parsed) {
                ++m_pollFailures;
                int shift = std::min(m_pollFailures - 1, 3);
                int delay = std::min(1500 * (1 << shift), 15000);
                scheduleRetry(gen, delay);
                return;
            }

            m_pollFailures = 0;
            bool receivedMessage = false;
            auto value = parsed.unwrap();
            if (value.contains("messages")) {
                if (auto arr = value["messages"].asArray()) {
                    for (auto const& msg : arr.unwrap()) {
                        receivedMessage = true;
                        if (m_onMessage) {
                            auto onMessage = m_onMessage;
                            onMessage(msg);
                            if (lifetime.expired() || !m_active || gen != m_gen) return;
                        }
                    }
                }
            }
            if (receivedMessage) poll();
            else scheduleRetry(gen, kEmptyPollDelayMs);
        });
}

void CollabNetClient::scheduleDelayed(uint64_t gen, int ms, RetryAction action) {
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);
    float delaySec = std::max(0.f, static_cast<float>(ms) / 1000.f);
    paimon::scheduleMainThreadDelay(delaySec, [this, lifetime, gen, action]() {
        if (lifetime.expired()) return;
        if (!m_active || gen != m_gen) return;
        if (action == RetryAction::Create) doCreate();
        else if (action == RetryAction::Join) doJoin();
        else poll();
    });
}

void CollabNetClient::scheduleCreateRetry(uint64_t gen, int ms) {
    scheduleDelayed(gen, ms, RetryAction::Create);
}

void CollabNetClient::scheduleJoinRetry(uint64_t gen, int ms) {
    scheduleDelayed(gen, ms, RetryAction::Join);
}

void CollabNetClient::scheduleRetry(uint64_t gen, int ms) {
    scheduleDelayed(gen, ms, RetryAction::Poll);
}

void CollabNetClient::dispatchStateJson(std::string channel, std::string suffix,
                                        matjson::Value body, int retryCount) {
    if (!isOpen()) return;

    if (!m_stateRequestsInFlight.insert(channel).second) {
        m_pendingStateRequests.insert_or_assign(
            channel, PendingStateRequest{std::move(suffix), std::move(body), 0}
        );
        return;
    }

    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);
    bool const critical = (channel == "set_perms" || channel == "level_settings");
    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(critical ? 12 : 6));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + m_sessionToken);
    req.bodyString(body.dump(matjson::NO_INDENTATION));
    WebHelper::dispatch(std::move(req), "POST", apiUrl(suffix),
        [this, lifetime, gen, channel, suffix, body, retryCount, critical](web::WebResponse res) mutable {
            if (lifetime.expired() || gen != m_gen) return;
            m_stateRequestsInFlight.erase(channel);

            auto pending = m_pendingStateRequests.find(channel);
            if (pending != m_pendingStateRequests.end()) {
                if (!isOpen()) return;
                auto next = std::move(pending->second);
                m_pendingStateRequests.erase(pending);
                dispatchStateJson(std::move(channel), std::move(next.suffix), std::move(next.body), next.retries);
                return;
            }

            if (!isOpen()) return;
            if (critical && res.code() == 409 && m_onMessage) {
                auto onMessage = m_onMessage;
                onMessage(matjson::makeObject({
                    {"t", "error"},
                    {"code", "not_joined"},
                    {"message", "Session expired"},
                }));
                return;
            }
            if (critical && res.code() != 200 && isTransientHttpError(res.code()) && retryCount < 3) {
                int delayMs = 600 * (retryCount + 1);
                paimon::scheduleMainThreadDelay(static_cast<float>(delayMs) / 1000.f,
                    [this, lifetime, gen, channel = std::move(channel), suffix = std::move(suffix),
                     body = std::move(body), retryCount]() mutable {
                        if (lifetime.expired() || gen != m_gen || !isOpen()) return;
                        dispatchStateJson(std::move(channel), std::move(suffix), std::move(body), retryCount + 1);
                    });
            }
        });
}

void CollabNetClient::sendJson(matjson::Value const& value) {
    if (!isOpen()) return;
    std::string t = value.contains("t") ? value["t"].asString().unwrapOr("") : "";

    matjson::Value body;
    std::string suffix;
    if (t == "op_batch") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"ops", value.contains("ops") ? value["ops"] : matjson::Value::array()},
        });
        suffix = "/api/ops";
    } else if (t == "set_perms") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"permissions", value.contains("permissions") ? value["permissions"] : matjson::Value::object()},
        });
        suffix = "/api/perms";
    } else if (t == "chat") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"text", value.contains("text") ? value["text"] : matjson::Value("")},
        });
        suffix = "/api/chat";
    } else if (t == "voice") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"seq", value.contains("seq") ? value["seq"] : matjson::Value(0)},
            {"data", value.contains("data") ? value["data"] : matjson::Value("")},
        });
        suffix = "/api/voice";
    } else if (t == "select") {
        // ephemeral peer-selection presence (not part of level lww state).
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"rects", value.contains("rects") ? value["rects"] : matjson::Value::array()},
        });
        suffix = "/api/select";
    } else if (t == "camera") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"x", value.contains("x") ? value["x"] : matjson::Value(0)},
            {"y", value.contains("y") ? value["y"] : matjson::Value(0)},
            {"z", value.contains("z") ? value["z"] : matjson::Value(1)},
            {"mx", value.contains("mx") ? value["mx"] : matjson::Value(0)},
            {"my", value.contains("my") ? value["my"] : matjson::Value(0)},
            {"mv", value.contains("mv") ? value["mv"] : matjson::Value(true)},
            {"l", value.contains("l") ? value["l"] : matjson::Value(-1)},
            {"pt", value.contains("pt") ? value["pt"] : matjson::Value(false)},
        });
        suffix = "/api/camera";
    } else if (t == "workzone") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"x", value.contains("x") ? value["x"] : matjson::Value(0)},
            {"y", value.contains("y") ? value["y"] : matjson::Value(0)},
            {"w", value.contains("w") ? value["w"] : matjson::Value(0)},
            {"h", value.contains("h") ? value["h"] : matjson::Value(0)},
        });
        suffix = "/api/workzone";
    } else if (t == "ping") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"x", value.contains("x") ? value["x"] : matjson::Value(0)},
            {"y", value.contains("y") ? value["y"] : matjson::Value(0)},
        });
        suffix = "/api/ping";
    } else if (t == "claim_layer") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"layer", value.contains("layer") ? value["layer"] : matjson::Value(0)},
        });
        suffix = "/api/claim-layer";
    } else if (t == "level_settings") {
        body = value;
        body["room"] = m_room;
        body["client"] = static_cast<int64_t>(m_clientId);
        suffix = "/api/level-settings";
    } else if (t == "kick") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"target", value.contains("target") ? value["target"] : matjson::Value(0)},
        });
        suffix = "/api/kick";
    } else if (t == "release_layers") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"layer", value.contains("layer") ? value["layer"] : matjson::Value(-1)},
        });
        suffix = "/api/release-layers";
    } else if (t == "typing") {
        body = matjson::makeObject({
            {"room", m_room},
            {"client", static_cast<int64_t>(m_clientId)},
            {"typing", value.contains("typing") ? value["typing"] : matjson::Value(false)},
        });
        suffix = "/api/typing";
    } else {
        return;
    }

    if (t == "select" || t == "camera" || t == "workzone" ||
        t == "set_perms" || t == "level_settings" || t == "typing") {
        dispatchStateJson(std::move(t), std::move(suffix), std::move(body));
        return;
    }

    auto req = web::WebRequest();
    // voice/pings/claims are perishable: short timeout caps slow-connection pileup.
    bool ephemeral = (t == "voice" || t == "ping" || t == "claim_layer");
    req.timeout(asp::Duration::fromSecs(ephemeral ? 6 : 15));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + m_sessionToken);
    req.bodyString(body.dump(matjson::NO_INDENTATION));
    WebHelper::dispatch(std::move(req), "POST", apiUrl(suffix),
        [](web::WebResponse) {});
}

void CollabNetClient::sendOps(matjson::Value const& ops, OpsCb cb) {
    if (!isOpen()) {
        if (cb) cb(false, 0, 0);
        return;
    }
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);

    auto body = matjson::makeObject({
        {"room", m_room},
        {"client", static_cast<int64_t>(m_clientId)},
        {"ops", ops},
    });

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(20));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + m_sessionToken);
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    WebHelper::dispatch(std::move(req), "POST", apiUrl("/api/ops"),
        [this, lifetime, gen, cb = std::move(cb)](web::WebResponse res) {
            if (!cb) return;
            // new generation means stop()/start() ran mid-flight; outbox reset too, stay silent.
            if (lifetime.expired() || gen != m_gen) return;
            int accepted = 0;
            if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
                accepted = static_cast<int>(parsed.unwrap()["count"].asInt().unwrapOr(0));
            }
            cb(res.code() == 200, res.code(), accepted);
        });
}

void CollabNetClient::sendSeed(matjson::Value const& objects, bool finalChunk, SeedCb cb) {
    if (!isOpen()) {
        if (cb) cb(false, 0, 0, 0);
        return;
    }
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);

    auto body = matjson::makeObject({
        {"room", m_room},
        {"client", static_cast<int64_t>(m_clientId)},
        {"objects", objects},
        {"final", finalChunk},
    });

    auto req = web::WebRequest();
    // big levels: a chunk can be ~1mb of json; give the host time to upload.
    req.timeout(asp::Duration::fromSecs(45));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + m_sessionToken);
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    WebHelper::dispatch(std::move(req), "POST", apiUrl("/api/seed"),
        [this, lifetime, gen, cb = std::move(cb)](web::WebResponse res) {
            if (!cb) return;
            if (lifetime.expired() || gen != m_gen) return;
            int accepted = 0;
            int total = 0;
            if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
                auto v = parsed.unwrap();
                accepted = static_cast<int>(v["accepted"].asInt().unwrapOr(0));
                total = static_cast<int>(v["total"].asInt().unwrapOr(0));
            }
            cb(res.code() == 200, res.code(), accepted, total);
        });
}

void CollabNetClient::sendInvite(int accountId, std::string const& fromName, InviteCb cb) {
    if (!isOpen()) {
        if (cb) cb(false, false, tx("No estas conectado a la sala", "You are not connected to the room"));
        return;
    }
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);

    auto body = matjson::makeObject({
        {"room", m_room},
        {"client", static_cast<int64_t>(m_clientId)},
        {"account", static_cast<int64_t>(accountId)},
        {"fromName", fromName},
    });

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(15));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + m_sessionToken);
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    WebHelper::dispatch(std::move(req), "POST", apiUrl("/api/invite"),
        [this, lifetime, gen, cb = std::move(cb)](web::WebResponse res) {
            if (!cb) return;
            // new generation means stop()/start() ran mid-flight; stay silent.
            if (lifetime.expired() || gen != m_gen) return;
            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (res.code() == 200 && parsed) {
                auto v = parsed.unwrap();
                bool online = v.contains("online") && v["online"].asBool().unwrapOr(false);
                std::string reason = v["reason"].asString().unwrapOr("");
                std::string msg = online
                    ? tx("Invitacion enviada", "Invite sent")
                    : (reason == "dnd"
                        ? tx("El usuario esta en modo No molestar", "User is in Do Not Disturb mode")
                        : tx("El usuario no esta en linea", "User is offline"));
                cb(true, online, msg);
                return;
            }
            std::string message = tx("No se pudo enviar la invitacion", "Could not send invite");
            if (parsed) {
                auto v = parsed.unwrap();
                if (v.contains("error")) message = v["error"]["message"].asString().unwrapOr(message);
            }
            cb(false, false, message);
        });
}

void CollabNetClient::sendReleaseLayers(int layer) {
    sendJson(matjson::makeObject({
        {"t", "release_layers"},
        {"layer", static_cast<int64_t>(layer)},
    }));
}

void CollabNetClient::sendTyping(bool typing) {
    sendJson(matjson::makeObject({
        {"t", "typing"},
        {"typing", typing},
    }));
}

void CollabNetClient::measureRtt(RttCb cb) {
    if (!isOpen()) {
        if (cb) cb(false, -1, 0, 0, 0, 0);
        return;
    }
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<uint8_t>(m_lifetime);
    auto startedAt = std::chrono::steady_clock::now();
    int64_t tsMs = std::chrono::duration_cast<std::chrono::milliseconds>(startedAt.time_since_epoch()).count();

    auto body = matjson::makeObject({
        {"room", m_room},
        {"client", static_cast<int64_t>(m_clientId)},
        {"ts", tsMs},
    });
    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(6));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + m_sessionToken);
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    WebHelper::dispatch(std::move(req), "POST", apiUrl("/api/ping-rtt"),
        [this, lifetime, gen, startedAt, cb = std::move(cb)](web::WebResponse res) {
            if (!cb || lifetime.expired() || gen != m_gen) return;
            if (res.code() != 200) {
                cb(false, -1, 0, 0, 0, 0);
                return;
            }
            int rttMs = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - startedAt
                ).count()
            );
            int objects = 0;
            size_t bytes = 0;
            int maxObjects = 0;
            size_t maxRoomBytes = 0;
            if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
                auto v = parsed.unwrap();
                objects = static_cast<int>(v["objects"].asInt().unwrapOr(0));
                bytes = static_cast<size_t>(std::max<int64_t>(0, v["bytes"].asInt().unwrapOr(0)));
                maxObjects = static_cast<int>(v["maxObjects"].asInt().unwrapOr(0));
                maxRoomBytes = static_cast<size_t>(std::max<int64_t>(0, v["maxRoomBytes"].asInt().unwrapOr(0)));
            }
            cb(true, rttMs, objects, bytes, maxObjects, maxRoomBytes);
        });
}

}
