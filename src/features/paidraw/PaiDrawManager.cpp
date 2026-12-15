#include "PaiDrawManager.hpp"

#include "../../core/RuntimeLifecycle.hpp"
#include "../../core/modules/ModuleRegistry.hpp"
#include "../../framework/EventBus.hpp"
#include "../../utils/AccountVerifier.hpp"
#include "../../utils/HttpUrl.hpp"
#include "../../utils/Localization.hpp"
#include "../../utils/MainThreadDelay.hpp"
#include "../../utils/PaimonNotification.hpp"
#include "../../utils/WebHelper.hpp"
#include "../achievements/services/AchievementService.hpp"
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/loader/Loader.hpp>
#include <Geode/utils/string.hpp>
#include <Geode/utils/web.hpp>
#include <algorithm>
#include <unordered_set>

using namespace geode::prelude;

namespace paidraw {

namespace {

template <typename T, typename Convert>
T jsonOr(matjson::Value const& value, char const* key, T fallback, Convert&& convert) {
    if (!value.isObject() || !value.contains(key)) return fallback;
    return convert(value[key]).unwrapOr(fallback);
}

std::string jsonString(matjson::Value const& value, char const* key, std::string fallback = "") {
    return jsonOr(value, key, std::move(fallback), [](matjson::Value const& v) { return v.asString(); });
}

int jsonInt(matjson::Value const& value, char const* key, int fallback = 0) {
    return jsonOr(value, key, fallback, [](matjson::Value const& v) { return v.asInt(); });
}

int64_t jsonInt64(matjson::Value const& value, char const* key, int64_t fallback = 0) {
    if (!value.isObject() || !value.contains(key)) return fallback;
    if (auto i = value[key].asInt()) return i.unwrap();
    if (auto d = value[key].asDouble()) return static_cast<int64_t>(d.unwrap());
    return fallback;
}

uint64_t jsonUInt64(matjson::Value const& value, char const* key, uint64_t fallback = 0) {
    if (!value.isObject() || !value.contains(key)) return fallback;
    if (value[key].isString()) {
        auto parsed = geode::utils::numFromString<uint64_t>(value[key].asString().unwrapOr("0"));
        if (parsed) return parsed.unwrap();
    }
    if (auto i = value[key].asInt()) return static_cast<uint64_t>(std::max<int64_t>(0, i.unwrap()));
    if (auto d = value[key].asDouble()) return static_cast<uint64_t>(std::max(0.0, d.unwrap()));
    return fallback;
}

double jsonDouble(matjson::Value const& value, char const* key, double fallback = 0.0) {
    return jsonOr(value, key, fallback, [](matjson::Value const& v) { return v.asDouble(); });
}

bool jsonBool(matjson::Value const& value, char const* key, bool fallback = false) {
    return jsonOr(value, key, fallback, [](matjson::Value const& v) { return v.asBool(); });
}

bool isOfficialPaiDrawUrl(std::string_view url) {
    auto parsed = paimon::net::parseHttpUrl(url);
    if (!parsed) return false;
    if (parsed->host == "node.akiomae.xyz") {
        return (parsed->scheme == "http" && parsed->port == 4401)
            || (parsed->scheme == "https" && parsed->port == 443);
    }
    return false;
}

template <typename Enum>
Enum parseEnum(std::string const& text, std::initializer_list<std::pair<char const*, Enum>> cases, Enum fallback) {
    auto lower = geode::utils::string::toLower(text);
    for (auto const& [k, v] : cases) {
        if (lower == k) return v;
    }
    return fallback;
}

PlayerStatus parseStatus(std::string const& s) {
    return parseEnum(s, {
        {"playing", PlayerStatus::Playing},
        {"room", PlayerStatus::InRoom},
        {"in_room", PlayerStatus::InRoom},
    }, PlayerStatus::Free);
}

RoomState parseRoomState(std::string const& s) {
    return parseEnum(s, {
        {"in_game", RoomState::InGame},
        {"playing", RoomState::InGame},
    }, RoomState::Waiting);
}

GameMode parseMode(std::string const& s) {
    return parseEnum(s, {
        {"speed", GameMode::Speed},
        {"freedraw", GameMode::FreeDraw},
        {"chain", GameMode::Chain},
        {"animation", GameMode::Animation},
        {"blind", GameMode::Blind},
    }, GameMode::Classic);
}

RoundPhase parsePhase(std::string const& s) {
    return parseEnum(s, {
        {"word_pick", RoundPhase::WordPick},
        {"drawing", RoundPhase::Drawing},
        {"intermission", RoundPhase::Intermission},
        {"chain_prompt", RoundPhase::ChainPrompt},
        {"chain_draw", RoundPhase::ChainDraw},
        {"chain_guess", RoundPhase::ChainGuess},
        {"chain_reveal", RoundPhase::ChainReveal},
        {"results", RoundPhase::Results},
    }, RoundPhase::Lobby);
}

WordLanguage parseLanguage(std::string const& s) {
    return parseEnum(s, {
        {"en", WordLanguage::English},
        {"english", WordLanguage::English},
        {"es + en", WordLanguage::Both},
        {"both", WordLanguage::Both},
    }, WordLanguage::Spanish);
}

WordCategory parseCategory(std::string const& s) {
    return parseEnum(s, {
        {"gd", WordCategory::GD},
        {"gaming", WordCategory::Gaming},
        {"animals", WordCategory::Animals},
        {"food", WordCategory::Food},
        {"objects", WordCategory::Objects},
        {"actions", WordCategory::Actions},
    }, WordCategory::All);
}

DrawTool parseTool(std::string const& s) {
    return parseEnum(s, {
        {"brush", DrawTool::Brush},
        {"marker", DrawTool::Marker},
        {"spray", DrawTool::Spray},
        {"eraser", DrawTool::Eraser},
        {"fill", DrawTool::Fill},
        {"line", DrawTool::Line},
        {"rect", DrawTool::Rect},
        {"circle", DrawTool::Circle},
        {"eyedropper", DrawTool::Eyedropper},
        {"stamp", DrawTool::Stamp},
    }, DrawTool::Pencil);
}

DrawOpKind parseOpKind(std::string const& s) {
    return parseEnum(s, {
        {"fill", DrawOpKind::Fill},
        {"line", DrawOpKind::Line},
        {"rect", DrawOpKind::Rect},
        {"circle", DrawOpKind::Circle},
        {"stamp", DrawOpKind::Stamp},
        {"bg", DrawOpKind::Background},
    }, DrawOpKind::Stroke);
}

SymmetryMode parseSymmetry(std::string const& s) {
    return parseEnum(s, {
        {"mirror_x", SymmetryMode::MirrorX},
        {"mirror_y", SymmetryMode::MirrorY},
        {"quad", SymmetryMode::Quad},
    }, SymmetryMode::None);
}

StampKind parseStamp(std::string const& s) {
    return parseEnum(s, {
        {"spike", StampKind::Spike},
        {"portal", StampKind::Portal},
        {"star", StampKind::Star},
        {"heart", StampKind::Heart},
        {"arrow", StampKind::Arrow},
    }, StampKind::Cube);
}

} // namespace

PaiDrawManager& PaiDrawManager::get() {
    static PaiDrawManager instance;
    return instance;
}

PaiDrawManager::PaiDrawManager() = default;

PaiDrawManager::~PaiDrawManager() {
    shutdown();
}

void PaiDrawManager::init() {
    if (m_initialized) return;
    if (!paimon::modules::isEnabled("paimbnails.paidraw.menu")) return;
    m_initialized = true;
    {
        std::lock_guard lock(m_mutex);
        m_state.initialized = true;
    }
    loadSavedState();
    resetLocalSession();
}

void PaiDrawManager::shutdown() {
    m_shuttingDown = true;
    disconnect();
}

SessionState PaiDrawManager::snapshot() const {
    std::lock_guard lock(m_mutex);
    return m_state;
}

std::string PaiDrawManager::authTokenSnapshot() const {
    std::lock_guard lock(m_mutex);
    return m_state.authToken;
}

std::string PaiDrawManager::displayNameSnapshot() const {
    std::lock_guard lock(m_mutex);
    return m_state.displayName;
}

int64_t PaiDrawManager::localAccountIdSnapshot() const {
    std::lock_guard lock(m_mutex);
    return m_state.localAccountID;
}

SessionState PaiDrawManager::copyState() const {
    std::lock_guard lock(m_mutex);
    return m_state;
}

ActivitySnapshot PaiDrawManager::activitySnapshot(bool includeRoomName) const {
    std::lock_guard lock(m_mutex);
    ActivitySnapshot a;
    a.connecting = m_state.connecting;
    a.connected = m_state.connected;
    a.offlinePreview = m_state.offlinePreview;
    a.soloStudio = m_state.soloStudio;
    a.inRoom = m_state.currentRoomId != 0;
    a.localPlayerIsDrawer = m_state.currentRound.localPlayerIsDrawer;
    if (includeRoomName && a.inRoom) a.roomName = m_state.currentRoom.config.name;
    a.playerCount = m_state.currentRoom.playerCount();
    a.maxPlayers = m_state.currentRoom.config.maxPlayers;
    return a;
}

bool PaiDrawManager::isReady() const {
    std::lock_guard lock(m_mutex);
    return m_state.connected || m_state.soloStudio;
}

void PaiDrawManager::queueMain(geode::Function<void()> fn) const {
    if (m_shuttingDown) return;
    Loader::get()->queueInMainThread([fn = std::move(fn)]() mutable {
        if (paimon::isRuntimeShuttingDown()) return;
        if (fn) fn();
    });
}

void PaiDrawManager::loadSavedState() {
    auto* mod = Mod::get();
    if (!mod) return;

    std::lock_guard lock(m_mutex);
    m_state.authToken = mod->getSavedValue<std::string>("paidraw_auth_token", "");
    m_state.serverURL = mod->getSavedValue<std::string>("paidraw_server_url", kDefaultServerUrl);
    if (!isOfficialPaiDrawUrl(m_state.serverURL)) {
        m_state.serverURL = kDefaultServerUrl;
    }
    m_state.displayName = mod->getSavedValue<std::string>("paidraw_username", "");
    m_state.settings = mod->getSavedValue<matjson::Value>("paidraw_settings", matjson::Value::object());
    m_state.stats = mod->getSavedValue<matjson::Value>("paidraw_stats", matjson::Value::object());
}

void PaiDrawManager::saveSessionData() {
    auto* mod = Mod::get();
    if (!mod) return;
    auto st = copyState();
    mod->setSavedValue("paidraw_auth_token", st.authToken);
    mod->setSavedValue("paidraw_server_url", st.serverURL);
    mod->setSavedValue("paidraw_username", st.displayName);
    mod->setSavedValue("paidraw_settings", st.settings);
    paimon::requestDeferredModSave();
}

void PaiDrawManager::resetLocalSession() {
    auto account = AccountVerifier::get().verify();
    std::lock_guard lock(m_mutex);
    m_state.localAccountID = static_cast<int64_t>(std::max(account.accountID, 0));
    if (m_state.displayName.empty()) {
        m_state.displayName = account.username.empty() ? "Player" : account.username;
    }
    m_state.onlinePlayers.clear();
    m_state.rooms.clear();
    m_state.onlineCount = 0;
    m_state.currentRoom = RoomInfo();
    m_state.currentRoomId = 0;
    m_state.currentRound = RoundState();
    m_state.roomChat.clear();
    m_state.canvasOps.clear();
    m_state.liveStrokes.clear();
    m_state.results = MatchResults();
    m_state.soloStudio = false;
    m_state.offlinePreview = false;
}

std::string PaiDrawManager::baseServerUrl() const {
    std::lock_guard lock(m_mutex);
    return isOfficialPaiDrawUrl(m_state.serverURL) ? m_state.serverURL : std::string(kDefaultServerUrl);
}

void PaiDrawManager::ensureConnected() {
    init();
    {
        std::lock_guard lock(m_mutex);
        if (m_state.connected || m_authInFlight) return;
        m_state.connecting = true;
        m_state.soloStudio = false;
        m_state.offlinePreview = false;
    }
    publishConnection(paimon::loc::tx("Conectando a Collab Server...", "Connecting to Collab Server..."));
    authenticate();
}

void PaiDrawManager::disconnect() {
    ++m_pollGen;
    m_authInFlight = false;
    m_pollInFlight = false;
    m_opFlushScheduled = false;
    m_liveFlushScheduled = false;

    std::string token;
    bool wasConnected = false;
    {
        std::lock_guard lock(m_mutex);
        wasConnected = m_state.connected && m_state.authenticated;
        token = m_state.authToken;
        m_state.connected = false;
        m_state.connecting = false;
        m_state.authenticated = false;
        m_state.currentRoomId = 0;
        m_state.currentRoom = RoomInfo();
        m_state.canvasOps.clear();
        m_state.liveStrokes.clear();
        m_pendingOps.clear();
        m_hasPendingLive = false;
    }

    if (wasConnected && !token.empty() && !m_shuttingDown && !paimon::isRuntimeShuttingDown()) {
        auto empty = matjson::Value::object();
        requestJson("POST", "/api/paidraw/lobby/leave", &empty, true, 5, [](bool, int, matjson::Value const&, std::string const&) {});
    }

    if (!m_shuttingDown) {
        publishConnection(paimon::loc::tx("Desconectado", "Disconnected"));
    }
}

void PaiDrawManager::enterSoloStudio() {
    init();
    ++m_pollGen;
    {
        std::lock_guard lock(m_mutex);
        m_state.soloStudio = true;
        m_state.offlinePreview = true;
        m_state.connecting = false;
        m_state.currentRoomId = 0;
        m_state.currentRoom = RoomInfo();
        m_state.currentRoom.config.name = "Solo Studio";
        m_state.currentRoom.config.mode = GameMode::Animation;
        m_state.currentRound = RoundState();
        m_state.currentRound.phase = RoundPhase::Drawing;
        m_state.currentRound.localPlayerIsDrawer = true;
        m_state.currentRound.maxFrames = kMaxAnimFrames;
        m_state.currentRound.prompt = paimon::loc::tx("Estudio Libre", "Solo Art Studio");
        m_state.canvasOps.clear();
        m_state.liveStrokes.clear();
    }
    publishConnection(paimon::loc::tx("Modo Estudio Local", "Solo Studio Mode"));
}

void PaiDrawManager::exitSoloStudio() {
    {
        std::lock_guard lock(m_mutex);
        m_state.soloStudio = false;
        m_state.offlinePreview = false;
        m_state.canvasOps.clear();
    }
    publishConnection(paimon::loc::tx("Conectado", "Connected"));
}

void PaiDrawManager::authenticate() {
    if (m_authInFlight || m_shuttingDown) return;
    auto base = baseServerUrl();
    if (!isOfficialPaiDrawUrl(base)) {
        publishConnection(paimon::loc::tx("Servidor PaiDraw no valido", "Invalid PaiDraw server"));
        return;
    }

    int64_t accountID = 0;
    std::string username;
    int iconID = 1;
    int iconType = 0;
    int color1 = 0;
    int color2 = 3;
    int glowColor = 0;
    bool glow = false;

    if (auto* am = GJAccountManager::get(); am && am->m_accountID > 0) {
        accountID = am->m_accountID;
        username = am->m_username;
    }
    if (auto* gm = GameManager::get()) {
        if (username.empty() && !gm->m_playerName.empty()) username = gm->m_playerName;
        iconType = static_cast<int>(gm->m_playerIconType);
        iconID = gm->activeIconForType(gm->m_playerIconType);
        if (iconID <= 0) {
            iconType = 0;
            iconID = gm->m_playerFrame;
        }
        iconID = std::max(1, iconID);
        color1 = gm->getPlayerColor();
        color2 = gm->getPlayerColor2();
        glowColor = gm->m_playerGlowColor;
        glow = gm->m_playerGlow;
    }
    if (username.empty()) username = displayNameSnapshot();
    if (username.empty()) username = "GD Player";

    m_authInFlight = true;
    auto payload = matjson::makeObject({
        {"accountID", accountID},
        {"username", username},
        {"iconID", iconID},
        {"iconType", iconType},
        {"color1", color1},
        {"color2", color2},
        {"glowColor", glowColor},
        {"glow", glow},
        {"savedToken", authTokenSnapshot()},
    });

    uint32_t gen = ++m_pollGen;
    requestJson("POST", "/api/paidraw/auth", &payload, false, 10,
        [this, gen](bool ok, int, matjson::Value const& resp, std::string const& err) {
            m_authInFlight = false;
            if (m_shuttingDown || gen != m_pollGen) return;
            if (!ok) {
                {
                    std::lock_guard lock(m_mutex);
                    m_state.connecting = false;
                    m_state.connected = false;
                    m_state.authenticated = false;
                }
                publishConnection(err.empty() ? paimon::loc::tx("Sin conexion al servidor", "Could not connect to server") : err);
                return;
            }

            bool saveTok = false;
            {
                std::lock_guard lock(m_mutex);
                m_state.connecting = false;
                m_state.connected = true;
                m_state.authenticated = true;
                m_pollBackoffMs = 1000;

                auto tok = jsonString(resp, "token");
                if (!tok.empty() && tok != m_state.authToken) {
                    m_state.authToken = tok;
                    saveTok = true;
                }
                m_state.localAccountID = jsonInt64(resp, "accountID", m_state.localAccountID);
                if (resp.contains("player") && resp["player"].isObject()) {
                    auto p = parsePlayer(resp["player"]);
                    if (!p.name.empty()) m_state.displayName = p.name;
                }
                m_lobbySeq = jsonUInt64(resp, "lobbySeq", 0);
            }
            if (saveTok) saveSessionData();

            if (resp.contains("lobby") && resp["lobby"].isObject()) {
                applyLobbyJson(resp["lobby"]);
            }
            if (resp.contains("room") && resp["room"].isObject()) {
                applyRoomJson(resp["room"], true);
            }

            publishConnection(paimon::loc::tx("Conectado", "Connected"));
            startLongPoll(gen);
        });
}

void PaiDrawManager::refreshLobby() {
    auto st = copyState();
    if (!st.connected || !st.authenticated) {
        ensureConnected();
        return;
    }
    if (m_pollInFlight) return;
    startLongPoll(m_pollGen);
}

void PaiDrawManager::startLongPoll(uint32_t generation) {
    if (m_shuttingDown || m_pollInFlight || generation != m_pollGen) return;
    auto st = copyState();
    if (!st.connected || !st.authenticated || st.soloStudio) return;

    m_pollInFlight = true;
    uint64_t lSeq = 0, rSeq = 0, oSeq = 0;
    int rtt = 0;
    {
        std::lock_guard lock(m_mutex);
        lSeq = m_lobbySeq;
        rSeq = m_roomSeq;
        oSeq = m_opSeq;
        rtt = m_lastRttMs;
    }

    std::string path = fmt::format(
        "/api/paidraw/poll?lobbySeq={}&roomSeq={}&opSeq={}&wait=18000&rttMs={}",
        lSeq, rSeq, oSeq, rtt
    );
    uint64_t sentAt = nowMs();

    requestJson("GET", path, nullptr, true, 25,
        [this, generation, sentAt](bool ok, int status, matjson::Value const& resp, std::string const& err) {
            m_pollInFlight = false;
            if (m_shuttingDown || generation != m_pollGen) return;

            if (!ok) {
                if (status == 401) {
                    {
                        std::lock_guard lock(m_mutex);
                        m_state.connected = false;
                        m_state.authenticated = false;
                        m_state.authToken.clear();
                    }
                    authenticate();
                    return;
                }
                schedulePollRetry(generation);
                return;
            }

            int rttSample = static_cast<int>(std::clamp<uint64_t>(nowMs() - sentAt, 1, 9999));
            // Only measure RTT from fast responses (not 18s long-poll idle timeouts)
            if (rttSample < 2000) {
                std::lock_guard lock(m_mutex);
                m_lastRttMs = rttSample;
                m_state.pingMs = rttSample;
            }
            m_pollBackoffMs = 1000;
            applyPollPayload(resp, m_lastRttMs);
            startLongPoll(generation);
        });
}

void PaiDrawManager::schedulePollRetry(uint32_t generation) {
    int delayMs = m_pollBackoffMs;
    m_pollBackoffMs = std::min(8000, m_pollBackoffMs * 2);
    paimon::scheduleMainThreadDelay(static_cast<float>(delayMs) / 1000.f, [this, generation]() {
        if (m_shuttingDown || generation != m_pollGen) return;
        startLongPoll(generation);
    });
}

void PaiDrawManager::applyPollPayload(matjson::Value const& resp, int) {
    {
        std::lock_guard lock(m_mutex);
        m_lobbySeq = jsonUInt64(resp, "lobbySeq", m_lobbySeq);
        if (resp.contains("roomSeq")) m_roomSeq = jsonUInt64(resp, "roomSeq", m_roomSeq);
        if (resp.contains("opSeq")) m_opSeq = jsonUInt64(resp, "opSeq", m_opSeq);
    }

    if (resp.contains("lobby") && resp["lobby"].isObject()) {
        applyLobbyJson(resp["lobby"]);
    }
    if (resp.contains("room") && resp["room"].isObject()) {
        applyRoomJson(resp["room"], true);
    }
    bool cleared = jsonBool(resp, "canvasCleared", false);
    if (cleared || (resp.contains("ops") && resp["ops"].isArray())) {
        applyOpBatchJson(resp["ops"], cleared);
    }
    if (resp.contains("removedOpIds") && resp["removedOpIds"].isArray()) {
        std::vector<uint64_t> ids;
        for (auto const& v : resp["removedOpIds"].asArray().unwrap()) {
            if (auto id = v.asInt()) ids.push_back(static_cast<uint64_t>(id.unwrap()));
        }
        if (!ids.empty()) {
            {
                std::unordered_set<uint64_t> idSet(ids.begin(), ids.end());
                std::lock_guard lock(m_mutex);
                m_state.canvasOps.erase(
                    std::remove_if(m_state.canvasOps.begin(), m_state.canvasOps.end(), [&](DrawOp const& o) {
                        return idSet.contains(o.opId);
                    }),
                    m_state.canvasOps.end()
                );
            }
            publishCanvasOpsRemoved(std::move(ids));
        }
    }
    if (resp.contains("liveStrokes") && resp["liveStrokes"].isArray()) {
        std::vector<LiveStrokeCursor> live;
        for (auto const& item : resp["liveStrokes"].asArray().unwrap()) {
            LiveStrokeCursor ls;
            ls.authorId = jsonInt64(item, "authorId", 0);
            ls.authorName = jsonString(item, "authorName");
            ls.tool = parseTool(jsonString(item, "tool", "pencil"));
            ls.size = static_cast<float>(jsonDouble(item, "size", 6.0));
            ls.x = static_cast<float>(jsonDouble(item, "x", 0.0));
            ls.y = static_cast<float>(jsonDouble(item, "y", 0.0));
            if (item.contains("color") && item["color"].isObject()) {
                auto const& c = item["color"];
                ls.color = {
                    static_cast<GLubyte>(std::clamp(jsonInt(c, "r", 0), 0, 255)),
                    static_cast<GLubyte>(std::clamp(jsonInt(c, "g", 0), 0, 255)),
                    static_cast<GLubyte>(std::clamp(jsonInt(c, "b", 0), 0, 255)),
                };
            }
            if (item.contains("points") && item["points"].isArray()) {
                for (auto const& pv : item["points"].asArray().unwrap()) {
                    ls.points.push_back({
                        static_cast<float>(jsonDouble(pv, "x", 0.0)),
                        static_cast<float>(jsonDouble(pv, "y", 0.0)),
                    });
                }
            }
            live.push_back(std::move(ls));
        }
        publishLiveStrokes(std::move(live));
    }
    if (resp.contains("reactions") && resp["reactions"].isArray()) {
        std::vector<ReactionBadge> reacts;
        for (auto const& rv : resp["reactions"].asArray().unwrap()) {
            ReactionBadge b;
            b.seq = jsonUInt64(rv, "seq", 0);
            b.senderId = jsonInt64(rv, "senderId", 0);
            b.senderName = jsonString(rv, "senderName");
            b.kind = jsonString(rv, "kind", "fire");
            reacts.push_back(std::move(b));
        }
        if (!reacts.empty()) publishReactions(std::move(reacts));
    }
}

void PaiDrawManager::applyLobbyJson(matjson::Value const& lobby) {
    {
        std::lock_guard lock(m_mutex);
        m_state.onlinePlayers.clear();
        if (lobby.contains("players") && lobby["players"].isArray()) {
            for (auto const& pv : lobby["players"].asArray().unwrap()) {
                m_state.onlinePlayers.push_back(parsePlayer(pv));
            }
        }
        m_state.rooms.clear();
        if (lobby.contains("rooms") && lobby["rooms"].isArray()) {
            for (auto const& rv : lobby["rooms"].asArray().unwrap()) {
                m_state.rooms.push_back(parseRoom(rv));
            }
        }
        m_state.onlineCount = jsonInt(lobby, "onlineCount", static_cast<int>(m_state.onlinePlayers.size()));
    }
    publishLobby();
}

void PaiDrawManager::applyRoomJson(matjson::Value const& roomVal, bool publish) {
    RoomInfo room = parseRoom(roomVal);
    RoundState round;
    if (roomVal.contains("round") && roomVal["round"].isObject()) {
        round = parseRound(roomVal["round"]);
    }
    std::vector<ChatMessage> chat;
    if (roomVal.contains("chat") && roomVal["chat"].isArray()) {
        for (auto const& cv : roomVal["chat"].asArray().unwrap()) {
            chat.push_back(parseChat(cv));
        }
    }
    MatchResults results;
    bool hasResults = false;
    if (roomVal.contains("results") && roomVal["results"].isObject()) {
        results = parseResults(roomVal["results"]);
        hasResults = true;
    }

    {
        std::lock_guard lock(m_mutex);
        m_state.currentRoomId = room.id;
        m_state.currentRoom = room;
        m_state.currentRound = round;
        m_state.roomChat = std::move(chat);
        if (hasResults) m_state.results = results;
    }

    if (publish) {
        publishRoom();
        publishChat();
        publishRound();
        if (hasResults) publishResults();
    }
}

void PaiDrawManager::applyOpBatchJson(matjson::Value const& opsArr, bool canvasCleared) {
    std::vector<DrawOp> parsed;
    if (opsArr.isArray()) {
        for (auto const& ov : opsArr.asArray().unwrap()) {
            parsed.push_back(parseDrawOp(ov));
        }
    }

    if (canvasCleared) {
        {
            std::lock_guard lock(m_mutex);
            m_state.canvasOps = parsed;
        }
        publishCanvasReset();
        return;
    }

    if (parsed.empty()) return;

    int64_t selfId = localAccountIdSnapshot();
    std::vector<DrawOp> remoteOnly;
    {
        std::lock_guard lock(m_mutex);
        for (auto const& op : parsed) {
            m_state.canvasOps.push_back(op);
            if (op.authorId != selfId) {
                remoteOnly.push_back(op);
            }
        }
    }
    if (!remoteOnly.empty()) {
        publishCanvasOpsAdded(std::move(remoteOnly));
    }
}

// ── Actions ─────────────────────────────────────────────────────────────────

void PaiDrawManager::createRoom(RoomConfig const& config) {
    ensureConnected();
    auto customArr = matjson::Value::array();
    for (auto const& w : config.customWords) customArr.push(w);

    auto payload = matjson::makeObject({
        {"name", config.name},
        {"mode", modeSlug(config.mode)},
        {"maxPlayers", config.maxPlayers},
        {"rounds", config.rounds},
        {"roundTimeSeconds", config.roundTimeSeconds},
        {"language", languageLabel(config.language)},
        {"category", categorySlug(config.category)},
        {"password", config.password},
        {"isPrivate", config.isPrivate},
        {"customWords", customArr},
    });

    requestJson("POST", "/api/paidraw/rooms", &payload, true, 10,
        [this](bool ok, int, matjson::Value const& resp, std::string const& err) {
            if (!ok) {
                PaimonNotify::show(err.empty() ? "Could not create room" : err, geode::NotificationIcon::Error);
                return;
            }
            {
                std::lock_guard lock(m_mutex);
                m_roomSeq = jsonUInt64(resp, "roomSeq", 0);
                m_opSeq = jsonUInt64(resp, "opSeq", 0);
                m_state.canvasOps.clear();
            }
            if (resp.contains("room") && resp["room"].isObject()) {
                applyRoomJson(resp["room"], true);
            }
            paimon::achievements::AchievementService::get().claimEventAchievement(
                "paidraw_artist", "create_room", "room", false
            );
        });
}

void PaiDrawManager::joinRoom(uint32_t roomId, std::string const& password) {
    ensureConnected();
    auto payload = matjson::makeObject({
        {"roomId", static_cast<int64_t>(roomId)},
        {"password", password},
    });
    requestJson("POST", "/api/paidraw/rooms/join", &payload, true, 10,
        [this, roomId](bool ok, int, matjson::Value const& resp, std::string const& err) {
            if (!ok) {
                PaimonNotify::show(err.empty() ? "Could not join room" : err, geode::NotificationIcon::Error);
                return;
            }
            {
                std::lock_guard lock(m_mutex);
                m_roomSeq = jsonUInt64(resp, "roomSeq", 0);
                m_opSeq = jsonUInt64(resp, "opSeq", 0);
                m_state.canvasOps.clear();
            }
            if (resp.contains("room") && resp["room"].isObject()) {
                applyRoomJson(resp["room"], true);
            }
            if (resp.contains("ops") && resp["ops"].isArray()) {
                applyOpBatchJson(resp["ops"], true);
            }
            paimon::achievements::AchievementService::get().claimEventAchievement(
                "paidraw_artist", "join_room", std::to_string(roomId), false
            );
        });
}

void PaiDrawManager::joinRoomByCode(std::string const& code, std::string const& password) {
    ensureConnected();
    auto clean = code;
    geode::utils::string::trimIP(clean);
    auto payload = matjson::makeObject({
        {"code", clean},
        {"password", password},
    });
    requestJson("POST", "/api/paidraw/rooms/join", &payload, true, 10,
        [this, clean](bool ok, int, matjson::Value const& resp, std::string const& err) {
            if (!ok) {
                PaimonNotify::show(err.empty() ? "Room not found" : err, geode::NotificationIcon::Error);
                return;
            }
            {
                std::lock_guard lock(m_mutex);
                m_roomSeq = jsonUInt64(resp, "roomSeq", 0);
                m_opSeq = jsonUInt64(resp, "opSeq", 0);
                m_state.canvasOps.clear();
            }
            if (resp.contains("room") && resp["room"].isObject()) {
                applyRoomJson(resp["room"], true);
            }
            if (resp.contains("ops") && resp["ops"].isArray()) {
                applyOpBatchJson(resp["ops"], true);
            }
            paimon::achievements::AchievementService::get().claimEventAchievement(
                "paidraw_artist", "join_room", clean, false
            );
        });
}

void PaiDrawManager::leaveRoom() {
    auto st = copyState();
    {
        std::lock_guard lock(m_mutex);
        m_state.currentRoomId = 0;
        m_state.currentRoom = RoomInfo();
        m_state.currentRound = RoundState();
        m_state.roomChat.clear();
        m_state.canvasOps.clear();
        m_state.liveStrokes.clear();
        m_pendingOps.clear();
        m_hasPendingLive = false;
        m_roomSeq = 0;
        m_opSeq = 0;
    }
    publishRoom();

    if (st.connected && st.currentRoomId != 0) {
        auto empty = matjson::Value::object();
        requestJson("POST", "/api/paidraw/rooms/leave", &empty, true, 8,
            [this](bool ok, int, matjson::Value const& resp, std::string const&) {
                if (!ok) return;
                if (resp.contains("lobbySeq")) {
                    std::lock_guard lock(m_mutex);
                    m_lobbySeq = jsonUInt64(resp, "lobbySeq", m_lobbySeq);
                }
                if (resp.contains("lobby") && resp["lobby"].isObject()) {
                    applyLobbyJson(resp["lobby"]);
                }
            });
    }
}

void PaiDrawManager::updateRoomConfig(RoomConfig const& config) {
    auto customArr = matjson::Value::array();
    for (auto const& w : config.customWords) customArr.push(w);
    auto payload = matjson::makeObject({
        {"name", config.name},
        {"mode", modeSlug(config.mode)},
        {"maxPlayers", config.maxPlayers},
        {"rounds", config.rounds},
        {"roundTimeSeconds", config.roundTimeSeconds},
        {"language", languageLabel(config.language)},
        {"category", categorySlug(config.category)},
        {"password", config.password},
        {"isPrivate", config.isPrivate},
        {"customWords", customArr},
    });
    requestJson("POST", "/api/paidraw/rooms/config", &payload, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const& err) {
            if (!ok) {
                PaimonNotify::show(err.empty() ? "Could not update config" : err, geode::NotificationIcon::Error);
                return;
            }
            if (resp.contains("room") && resp["room"].isObject()) {
                applyRoomJson(resp["room"], true);
            }
        });
}

void PaiDrawManager::toggleReady() {
    auto body = matjson::makeObject({{"action", "ready"}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

void PaiDrawManager::startGame() {
    auto body = matjson::makeObject({{"action", "start"}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const& err) {
            if (!ok) {
                PaimonNotify::show(err.empty() ? "Cannot start game" : err, geode::NotificationIcon::Error);
                return;
            }
            if (resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

void PaiDrawManager::playAgain() {
    auto body = matjson::makeObject({{"action", "play_again"}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

void PaiDrawManager::kickPlayer(int64_t targetId) {
    auto body = matjson::makeObject({{"action", "kick"}, {"targetId", targetId}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

void PaiDrawManager::pickWord(int choiceIndex) {
    auto body = matjson::makeObject({{"action", "pick_word"}, {"index", choiceIndex}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

void PaiDrawManager::sendDrawOp(DrawOp const& op) {
    auto st = copyState();
    if (st.soloStudio) return;
    if (!st.connected || st.currentRoomId == 0) return;

    {
        std::lock_guard lock(m_mutex);
        m_pendingOps.push_back(op);
        m_hasPendingLive = false;
    }
    queueOpFlush();
}

void PaiDrawManager::sendLiveStroke(DrawTool tool, cocos2d::ccColor3B color, float size, std::vector<Vec2f> const& points, Vec2f cursor) {
    auto st = copyState();
    if (st.soloStudio || !st.connected || st.currentRoomId == 0) return;

    {
        std::lock_guard lock(m_mutex);
        m_hasPendingLive = true;
        m_pendingLive.authorId = st.localAccountID;
        m_pendingLive.tool = tool;
        m_pendingLive.color = color;
        m_pendingLive.size = size;
        m_pendingLive.x = cursor.x;
        m_pendingLive.y = cursor.y;
        m_pendingLive.points = points;
    }
    queueLiveFlush();
}

void PaiDrawManager::queueOpFlush() {
    if (m_opFlushScheduled || m_shuttingDown) return;
    m_opFlushScheduled = true;
    paimon::scheduleMainThreadDelay(0.03f, [this]() {
        m_opFlushScheduled = false;
        if (!m_shuttingDown) flushPendingOps();
    });
}

void PaiDrawManager::flushPendingOps() {
    std::vector<DrawOp> batch;
    {
        std::lock_guard lock(m_mutex);
        if (m_pendingOps.empty()) return;
        batch.swap(m_pendingOps);
    }
    auto opsJson = matjson::Value::array();
    for (auto const& op : batch) {
        opsJson.push(serializeDrawOp(op));
    }
    auto body = matjson::makeObject({
        {"action", "draw_ops"},
        {"ops", opsJson},
    });
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("opSeq")) {
                std::lock_guard lock(m_mutex);
                uint64_t seq = jsonUInt64(resp, "opSeq", m_opSeq);
                if (seq > m_opSeq) m_opSeq = seq;
            }
        });
}

void PaiDrawManager::queueLiveFlush() {
    if (m_liveFlushScheduled || m_shuttingDown) return;
    m_liveFlushScheduled = true;
    paimon::scheduleMainThreadDelay(0.06f, [this]() {
        m_liveFlushScheduled = false;
        if (!m_shuttingDown) flushLiveStroke();
    });
}

void PaiDrawManager::flushLiveStroke() {
    LiveStrokeCursor ls;
    {
        std::lock_guard lock(m_mutex);
        if (!m_hasPendingLive) return;
        ls = std::move(m_pendingLive);
        m_hasPendingLive = false;
    }
    auto pts = matjson::Value::array();
    size_t start = ls.points.size() > 24 ? ls.points.size() - 24 : 0;
    for (size_t i = start; i < ls.points.size(); ++i) {
        pts.push(matjson::makeObject({{"x", ls.points[i].x}, {"y", ls.points[i].y}}));
    }
    auto body = matjson::makeObject({
        {"action", "draw_live"},
        {"tool", toolSlug(ls.tool)},
        {"size", ls.size},
        {"x", ls.x},
        {"y", ls.y},
        {"color", matjson::makeObject({{"r", ls.color.r}, {"g", ls.color.g}, {"b", ls.color.b}})},
        {"points", pts},
    });
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 5, [](bool, int, matjson::Value const&, std::string const&) {});
}

void PaiDrawManager::undoLastOp(int frame) {
    auto body = matjson::makeObject({{"action", "undo_op"}, {"frame", frame}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (!ok) return;
            uint64_t removedId = jsonUInt64(resp, "removedOpId", 0);
            if (removedId) {
                {
                    std::lock_guard lock(m_mutex);
                    m_state.canvasOps.erase(
                        std::remove_if(m_state.canvasOps.begin(), m_state.canvasOps.end(), [removedId](DrawOp const& o) {
                            return o.opId == removedId;
                        }),
                        m_state.canvasOps.end()
                    );
                }
                publishCanvasOpsRemoved({removedId});
            }
        });
}

void PaiDrawManager::clearCanvas() {
    auto body = matjson::makeObject({{"action", "clear_canvas"}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const&, std::string const&) {
            if (!ok) return;
            {
                std::lock_guard lock(m_mutex);
                m_state.canvasOps.clear();
            }
            publishCanvasReset();
        });
}

void PaiDrawManager::sendRoomChat(std::string const& text) {
    sendGuess(text);
}

void PaiDrawManager::sendGuess(std::string const& text) {
    auto clean = text;
    geode::utils::string::trimIP(clean);
    if (clean.empty()) return;
    auto body = matjson::makeObject({{"action", "guess"}, {"text", clean}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) {
                applyRoomJson(resp["room"], true);
            }
        });
}

void PaiDrawManager::sendReaction(std::string const& kind) {
    auto body = matjson::makeObject({{"action", "react"}, {"reaction", kind}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 5, [](bool, int, matjson::Value const&, std::string const&) {});
}

void PaiDrawManager::submitChainText(std::string const& text) {
    auto body = matjson::makeObject({{"action", "chain_submit"}, {"text", text}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

void PaiDrawManager::submitChainDrawing(std::vector<DrawOp> const& ops) {
    auto arr = matjson::Value::array();
    for (auto const& op : ops) arr.push(serializeDrawOp(op));
    auto body = matjson::makeObject({{"action", "chain_submit"}, {"ops", arr}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 12,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

void PaiDrawManager::navigateChainReveal(std::string const& dir) {
    auto body = matjson::makeObject({{"action", "chain_nav"}, {"dir", dir}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

void PaiDrawManager::setAnimationFrame(int frame) {
    auto body = matjson::makeObject({{"action", "anim_frame"}, {"frame", frame}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 6,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

void PaiDrawManager::rollFreeDrawPrompt() {
    auto body = matjson::makeObject({{"action", "next_prompt"}});
    requestJson("POST", "/api/paidraw/rooms/action", &body, true, 8,
        [this](bool ok, int, matjson::Value const& resp, std::string const&) {
            if (ok && resp.contains("room") && resp["room"].isObject()) applyRoomJson(resp["room"], true);
        });
}

// ── Parsers & Serializers ───────────────────────────────────────────────────

PlayerInfo PaiDrawManager::parsePlayer(matjson::Value const& v) const {
    PlayerInfo p;
    p.accountID = jsonInt64(v, "accountID", 0);
    p.name = jsonString(v, "name", "Player");
    p.iconID = jsonInt(v, "iconID", 1);
    p.iconType = jsonInt(v, "iconType", 0);
    p.color1 = jsonInt(v, "color1", 0);
    p.color2 = jsonInt(v, "color2", 3);
    p.glowColor = jsonInt(v, "glowColor", 0);
    p.glow = jsonBool(v, "glow", false);
    p.status = parseStatus(jsonString(v, "status", "free"));
    p.ready = jsonBool(v, "ready", false);
    p.host = jsonBool(v, "host", false);
    p.guessed = jsonBool(v, "guessed", false);
    p.pingMs = jsonInt(v, "pingMs", 0);
    p.score = jsonInt(v, "score", 0);
    p.streak = jsonInt(v, "streak", 0);
    p.roundGain = jsonInt(v, "roundGain", 0);
    return p;
}

RoomInfo PaiDrawManager::parseRoom(matjson::Value const& v) const {
    RoomInfo r;
    r.id = static_cast<uint32_t>(std::max<int64_t>(0, jsonInt64(v, "id", 0)));
    r.code = jsonString(v, "code");
    r.hostId = jsonInt64(v, "hostId", 0);
    r.hostName = jsonString(v, "hostName");
    r.hasPassword = jsonBool(v, "hasPassword", false);
    r.state = parseRoomState(jsonString(v, "state", "waiting"));
    r.phase = parsePhase(jsonString(v, "phase", "lobby"));
    r.listedPlayerCount = jsonInt(v, "playerCount", 0);

    matjson::Value const* cfg = (v.contains("config") && v["config"].isObject()) ? &v["config"] : &v;
    r.config.name = jsonString(*cfg, "name", "PaiDraw Room");
    r.config.mode = parseMode(jsonString(*cfg, "mode", "classic"));
    r.config.maxPlayers = jsonInt(*cfg, "maxPlayers", 8);
    r.config.rounds = jsonInt(*cfg, "rounds", 4);
    r.config.roundTimeSeconds = jsonInt(*cfg, "roundTimeSeconds", 80);
    r.config.language = parseLanguage(jsonString(*cfg, "language", "ES"));
    r.config.category = parseCategory(jsonString(*cfg, "category", "all"));
    r.config.isPrivate = jsonBool(*cfg, "isPrivate", false);
    r.hasPassword = r.hasPassword || jsonBool(*cfg, "hasPassword", false);
    if (cfg->contains("customWords") && (*cfg)["customWords"].isArray()) {
        for (auto const& cw : (*cfg)["customWords"].asArray().unwrap()) {
            auto s = cw.asString().unwrapOr("");
            if (!s.empty()) r.config.customWords.push_back(s);
        }
    }

    if (v.contains("players") && v["players"].isArray()) {
        for (auto const& pv : v["players"].asArray().unwrap()) {
            r.players.push_back(parsePlayer(pv));
        }
    }
    return r;
}

RoundState PaiDrawManager::parseRound(matjson::Value const& v) const {
    RoundState rs;
    rs.phase = parsePhase(jsonString(v, "phase", "lobby"));
    rs.currentRound = jsonInt(v, "currentRound", 1);
    rs.totalRounds = jsonInt(v, "totalRounds", 4);
    rs.drawingPlayerId = jsonInt64(v, "drawingPlayerId", 0);
    rs.drawingPlayerName = jsonString(v, "drawingPlayerName");
    rs.localPlayerIsDrawer = jsonBool(v, "localPlayerIsDrawer", false);
    rs.maskedWord = jsonString(v, "maskedWord");
    rs.drawerWord = jsonString(v, "drawerWord");
    rs.correctWord = jsonString(v, "correctWord");
    rs.prompt = jsonString(v, "prompt");
    rs.activeFrame = jsonInt(v, "activeFrame", 0);
    rs.maxFrames = jsonInt(v, "maxFrames", 1);
    rs.timeLeftSeconds = jsonInt(v, "timeLeftSeconds", 0);
    rs.endsAtLocalMs = rs.timeLeftSeconds > 0 ? nowMs() + static_cast<uint64_t>(rs.timeLeftSeconds) * 1000ULL : 0;

    if (v.contains("wordChoices") && v["wordChoices"].isArray()) {
        for (auto const& wv : v["wordChoices"].asArray().unwrap()) {
            WordChoice wc;
            wc.index = jsonInt(wv, "index", 0);
            wc.word = jsonString(wv, "word");
            wc.difficulty = jsonString(wv, "difficulty", "easy");
            wc.category = jsonString(wv, "category", "gd");
            rs.wordChoices.push_back(std::move(wc));
        }
    }

    if (v.contains("chainTask") && v["chainTask"].isObject()) {
        auto const& cv = v["chainTask"];
        rs.chain.step = jsonInt(cv, "step", 0);
        rs.chain.totalSteps = jsonInt(cv, "totalSteps", 0);
        rs.chain.submitted = jsonBool(cv, "submitted", false);
        rs.chain.submittedCount = jsonInt(cv, "submittedCount", 0);
        rs.chain.totalPlayers = jsonInt(cv, "totalPlayers", 0);
        rs.chain.prevText = jsonString(cv, "prevText");
        rs.chain.revealBookIndex = jsonInt(cv, "revealBookIndex", 0);
        rs.chain.revealStepIndex = jsonInt(cv, "revealStepIndex", 0);
        if (cv.contains("prevOps") && cv["prevOps"].isArray()) {
            for (auto const& ov : cv["prevOps"].asArray().unwrap()) {
                rs.chain.prevOps.push_back(parseDrawOp(ov));
            }
        }
        if (cv.contains("revealBooks") && cv["revealBooks"].isArray()) {
            for (auto const& bv : cv["revealBooks"].asArray().unwrap()) {
                ChainBook book;
                book.ownerId = jsonInt64(bv, "ownerId", 0);
                book.ownerName = jsonString(bv, "ownerName");
                if (bv.contains("entries") && bv["entries"].isArray()) {
                    for (auto const& ev : bv["entries"].asArray().unwrap()) {
                        ChainEntry ent;
                        ent.kind = jsonString(ev, "kind", "text");
                        ent.authorId = jsonInt64(ev, "authorId", 0);
                        ent.authorName = jsonString(ev, "authorName");
                        ent.text = jsonString(ev, "text");
                        if (ev.contains("ops") && ev["ops"].isArray()) {
                            for (auto const& ov : ev["ops"].asArray().unwrap()) {
                                ent.ops.push_back(parseDrawOp(ov));
                            }
                        }
                        book.entries.push_back(std::move(ent));
                    }
                }
                rs.chain.revealBooks.push_back(std::move(book));
            }
        }
    }
    return rs;
}

ChatMessage PaiDrawManager::parseChat(matjson::Value const& v) const {
    ChatMessage m;
    m.senderId = jsonInt64(v, "senderId", 0);
    m.senderName = jsonString(v, "senderName");
    m.text = jsonString(v, "text");
    m.timestamp = jsonUInt64(v, "timestamp", 0);
    m.system = jsonBool(v, "system", false);
    m.correct = jsonBool(v, "correct", false);
    m.nearGuess = jsonBool(v, "nearGuess", false);
    return m;
}

DrawOp PaiDrawManager::parseDrawOp(matjson::Value const& v) const {
    DrawOp op;
    op.seq = jsonUInt64(v, "seq", 0);
    op.opId = jsonUInt64(v, "opId", op.seq);
    op.authorId = jsonInt64(v, "authorId", 0);
    op.frame = jsonInt(v, "frame", 0);
    op.layer = jsonInt(v, "layer", 0);
    op.kind = parseOpKind(jsonString(v, "kind", "stroke"));
    op.tool = parseTool(jsonString(v, "tool", "pencil"));
    op.symmetry = parseSymmetry(jsonString(v, "symmetry", "none"));
    op.stampId = parseStamp(jsonString(v, "stampId", "cube"));
    op.size = static_cast<float>(jsonDouble(v, "size", 6.0));
    op.opacity = static_cast<float>(jsonDouble(v, "opacity", 1.0));
    op.filled = jsonBool(v, "filled", false);
    op.seed = static_cast<uint32_t>(jsonUInt64(v, "seed", 1));
    if (v.contains("color") && v["color"].isObject()) {
        auto const& c = v["color"];
        op.color = {
            static_cast<GLubyte>(std::clamp(jsonInt(c, "r", 0), 0, 255)),
            static_cast<GLubyte>(std::clamp(jsonInt(c, "g", 0), 0, 255)),
            static_cast<GLubyte>(std::clamp(jsonInt(c, "b", 0), 0, 255)),
        };
    }
    if (v.contains("points") && v["points"].isArray()) {
        for (auto const& pv : v["points"].asArray().unwrap()) {
            op.points.push_back({
                static_cast<float>(jsonDouble(pv, "x", 0.0)),
                static_cast<float>(jsonDouble(pv, "y", 0.0)),
            });
        }
    }
    return op;
}

matjson::Value PaiDrawManager::serializeDrawOp(DrawOp const& op) {
    auto pts = matjson::Value::array();
    for (auto const& p : op.points) {
        pts.push(matjson::makeObject({{"x", p.x}, {"y", p.y}}));
    }
    return matjson::makeObject({
        {"frame", op.frame},
        {"layer", op.layer},
        {"kind", opKindSlug(op.kind)},
        {"tool", toolSlug(op.tool)},
        {"symmetry", symmetrySlug(op.symmetry)},
        {"stampId", stampSlug(op.stampId)},
        {"color", matjson::makeObject({{"r", op.color.r}, {"g", op.color.g}, {"b", op.color.b}})},
        {"size", op.size},
        {"opacity", op.opacity},
        {"filled", op.filled},
        {"seed", static_cast<int64_t>(op.seed)},
        {"points", pts},
    });
}

MatchResults PaiDrawManager::parseResults(matjson::Value const& v) const {
    MatchResults res;
    res.bestDrawer = jsonString(v, "bestDrawer");
    res.fastestGuesser = jsonString(v, "fastestGuesser");
    res.hardestWord = jsonString(v, "hardestWord");
    if (v.contains("leaderboard") && v["leaderboard"].isArray()) {
        for (auto const& pv : v["leaderboard"].asArray().unwrap()) {
            res.leaderboard.push_back(parsePlayer(pv));
        }
    }
    return res;
}

// ── Event Publishing ────────────────────────────────────────────────────────

void PaiDrawManager::publishConnection(std::string const& message) {
    auto st = copyState();
    queueMain([st = std::move(st), message]() {
        paimon::EventBus::get().publish(ConnectionEvent{
            st.connected, st.authenticated, st.soloStudio, st.pingMs, message
        });
    });
}

void PaiDrawManager::publishLobby() {
    auto st = copyState();
    queueMain([st = std::move(st)]() {
        paimon::EventBus::get().publish(LobbyUpdatedEvent{
            st.onlineCount, std::move(st.onlinePlayers), std::move(st.rooms)
        });
    });
}

void PaiDrawManager::publishRoom() {
    auto st = copyState();
    queueMain([room = std::move(st.currentRoom)]() mutable {
        paimon::EventBus::get().publish(RoomUpdatedEvent{std::move(room)});
    });
}

void PaiDrawManager::publishChat() {
    auto st = copyState();
    queueMain([msgs = std::move(st.roomChat)]() mutable {
        paimon::EventBus::get().publish(ChatUpdatedEvent{std::move(msgs)});
    });
}

void PaiDrawManager::publishRound() {
    auto st = copyState();
    queueMain([round = std::move(st.currentRound)]() mutable {
        paimon::EventBus::get().publish(RoundUpdatedEvent{std::move(round)});
    });
}

void PaiDrawManager::publishResults() {
    auto st = copyState();
    queueMain([results = std::move(st.results)]() mutable {
        paimon::EventBus::get().publish(ResultsUpdatedEvent{std::move(results)});
    });
}

void PaiDrawManager::publishCanvasReset() {
    auto st = copyState();
    queueMain([ops = std::move(st.canvasOps)]() mutable {
        paimon::EventBus::get().publish(CanvasResetEvent{std::move(ops)});
    });
}

void PaiDrawManager::publishCanvasOpsAdded(std::vector<DrawOp> ops) {
    queueMain([ops = std::move(ops)]() mutable {
        paimon::EventBus::get().publish(CanvasOpsAddedEvent{std::move(ops)});
    });
}

void PaiDrawManager::publishCanvasOpsRemoved(std::vector<uint64_t> opIds) {
    queueMain([opIds = std::move(opIds)]() mutable {
        paimon::EventBus::get().publish(CanvasOpsRemovedEvent{std::move(opIds)});
    });
}

void PaiDrawManager::publishLiveStrokes(std::vector<LiveStrokeCursor> live) {
    queueMain([live = std::move(live)]() mutable {
        paimon::EventBus::get().publish(LiveStrokesEvent{std::move(live)});
    });
}

void PaiDrawManager::publishReactions(std::vector<ReactionBadge> reactions) {
    queueMain([reactions = std::move(reactions)]() mutable {
        paimon::EventBus::get().publish(ReactionsEvent{std::move(reactions)});
    });
}

// ── HTTP Helper ─────────────────────────────────────────────────────────────

void PaiDrawManager::requestJson(
    std::string const& method,
    std::string const& path,
    matjson::Value const* body,
    bool requireAuth,
    int timeoutSecs,
    geode::CopyableFunction<void(bool, int, matjson::Value const&, std::string const&)> callback
) {
    auto base = baseServerUrl();
    while (!base.empty() && base.back() == '/') base.pop_back();
    if (!isOfficialPaiDrawUrl(base)) {
        if (callback) callback(false, 0, matjson::Value::object(), "Invalid PaiDraw server URL");
        return;
    }

    auto url = base + path;
    auto req = geode::utils::web::WebRequest();
    req.timeout(asp::Duration::fromSecs(timeoutSecs));
    req.followRedirects(false);
    req.acceptEncoding("gzip, deflate");
    req.header("Accept", "application/json");

    if (requireAuth) {
        auto tok = authTokenSnapshot();
        if (!tok.empty()) req.header("Authorization", fmt::format("Bearer {}", tok));
    }
    if (body) {
        req.header("Content-Type", "application/json");
        req.bodyString(body->dump(matjson::NO_INDENTATION));
    }

    WebHelper::dispatch(std::move(req), method, url,
        [this, cb = std::move(callback)](geode::utils::web::WebResponse res) mutable {
            if (m_shuttingDown) return;
            int code = res.code();
            auto bodyText = res.string().unwrapOr("{}");
            auto parsed = matjson::parse(bodyText);
            if (!res.ok()) {
                std::string msg = fmt::format("HTTP {}", code);
                if (parsed) {
                    auto const& v = parsed.unwrap();
                    if (v.contains("error") && v["error"].isObject()) {
                        msg = jsonString(v["error"], "message", msg);
                    }
                }
                if (cb) cb(false, code, parsed ? parsed.unwrap() : matjson::Value::object(), msg);
                return;
            }
            if (!parsed) {
                if (cb) cb(false, code, matjson::Value::object(), "Invalid JSON");
                return;
            }
            if (cb) cb(true, code, parsed.unwrap(), "");
        });
}

} // namespace paidraw
