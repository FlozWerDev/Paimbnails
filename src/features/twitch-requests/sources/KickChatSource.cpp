#include "KickChatSource.hpp"

#include "../../../utils/Localization.hpp"
#include "../../../utils/WebSocketClient.hpp"

#include <Geode/Geode.hpp>

#include <matjson.hpp>

using namespace geode::prelude;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

// public pusher app the kick.com frontend uses for chat.
constexpr char const* kPusherHost = "ws-us2.pusher.com";
constexpr char const* kPusherPath =
    "/app/32cbd69e4b950bf97679?protocol=7&client=js&version=8.4.0-rc2&flash=false";
constexpr float kSubscribeTimeout = 15.f;

// kick sends emotes inline as [emote:1730794:emojilol]; the digits inside would
// look like a level id to the parser, so they become the emote name.
std::string stripEmotes(std::string const& content) {
    std::string result;
    size_t pos = 0;
    while (pos < content.size()) {
        size_t open = content.find("[emote:", pos);
        if (open == std::string::npos) {
            result.append(content, pos, std::string::npos);
            break;
        }
        result.append(content, pos, open - pos);
        size_t close = content.find(']', open);
        if (close == std::string::npos) {
            result.append(content, open, std::string::npos);
            break;
        }
        size_t nameStart = content.rfind(':', close);
        if (nameStart != std::string::npos && nameStart > open + 6) {
            result.append(content, nameStart + 1, close - nameStart - 1);
        }
        pos = close + 1;
    }
    return result;
}

} // namespace

KickChatSource::KickChatSource(std::string channel, ChatCallbacks callbacks)
    : ChatSourceBase(std::move(callbacks)), m_channel(std::move(channel)) {}

KickChatSource::~KickChatSource() {
    if (m_socket) m_socket->disconnect();
}

void KickChatSource::start() {
    m_chatroom = 0;
    m_listening = false;
    m_subscribed = false;
    status(std::string(tx("Buscando el chat de kick/", "Looking up kick/")) + m_channel + tx("...", " chat..."));
    resolveChatroom();
}

void KickChatSource::stop() {
    ChatSourceBase::stop();
    if (m_socket) m_socket->disconnect();
}

bool KickChatSource::isOpen() const {
    return m_socket && m_socket->isOpen();
}

void KickChatSource::resolveChatroom() {
    httpGet("https://kick.com/api/v2/channels/" + m_channel,
        [this](bool ok, std::string body) {
            if (stopped()) return;
            if (!ok || body.empty()) {
                fail(tx("Kick no respondio; reintentando...", "Kick did not respond; retrying..."));
                return;
            }

            auto parsed = matjson::parse(body);
            if (!parsed) {
                fail(tx("Kick devolvio algo que no entendemos", "Kick returned an unexpected response"));
                return;
            }
            auto id = parsed.unwrap()["chatroom"]["id"].asInt();
            if (!id || id.unwrap() <= 0) {
                fail(std::string(tx("No encontramos el canal kick/", "Could not find channel kick/")) + m_channel);
                return;
            }
            m_chatroom = id.unwrap();
            connectSocket();
        });
}

void KickChatSource::connectSocket() {
    if (stopped()) return;
    status(std::string(tx("Conectando al chat de kick/", "Connecting to kick/")) + m_channel + tx("...", " chat..."));

    m_socket = std::make_unique<paimon::net::WebSocketClient>();
    paimon::net::WebSocketClient::Options options;
    options.host = kPusherHost;
    options.path = kPusherPath;
    options.label = "Kick";

    bool const started = m_socket->connect(
        std::move(options),
        [this, life = lifeToken()] {
            if (life.expired()) return;
            onMain([this] {
                if (stopped() || !m_socket) return;
                // Fallback subscribe if pusher:connection_established does not arrive separately.
                if (!m_subscribed) {
                    m_subscribed = true;
                    m_socket->send(fmt::format(
                        R"({{"event":"pusher:subscribe","data":{{"auth":"","channel":"chatrooms.{}.v2"}}}})",
                        m_chatroom));
                    schedulePing(m_pingInterval);
                }
            });
        },
        [this, life = lifeToken()](std::string frame) {
            if (life.expired()) return;
            onMain([this, frame = std::move(frame)]() mutable {
                handleFrame(std::move(frame));
            });
        },
        [this, life = lifeToken()](std::string error) {
            if (life.expired()) return;
            onMain([this, error = std::move(error)]() mutable {
                fail(error.empty() ? std::string(tx("Chat de Kick desconectado", "Kick chat disconnected")) : std::move(error));
            });
        }
    );
    if (!started) {
#ifdef GEODE_IS_WINDOWS
        fail(tx("No se pudo iniciar la conexion al chat de Kick", "Could not start Kick chat connection"));
#else
        fail(tx("El chat de Kick solo funciona en Windows", "Kick chat only works on Windows"));
#endif
        return;
    }

    // pusher accepts the subscribe silently when something is off, so give the
    // confirmation a deadline instead of sitting in "connecting" forever.
    later(kSubscribeTimeout, [this] {
        if (stopped() || m_listening) return;
        fail(std::string(tx("Kick no confirmo el chat de kick/", "Kick did not confirm chat for kick/")) + m_channel);
    });
}

void KickChatSource::schedulePing(float intervalSeconds) {
    later(intervalSeconds, [this, intervalSeconds] {
        if (stopped() || !m_socket || !m_socket->isOpen()) return;
        m_socket->send(R"({"event":"pusher:ping","data":{}})");
        schedulePing(intervalSeconds);
    });
}

void KickChatSource::handleFrame(std::string frame) {
    if (stopped()) return;

    auto parsed = matjson::parse(frame);
    if (!parsed) return;
    auto value = parsed.unwrap();
    auto event = value["event"].asString().unwrapOr("");
    if (event.empty()) return;

    if (event == "pusher:connection_established") {
        if (auto dataStr = value["data"].asString(); dataStr) {
            if (auto dataJson = matjson::parse(dataStr.unwrap()); dataJson) {
                auto timeout = dataJson.unwrap()["activity_timeout"].asDouble().unwrapOr(120.0);
                m_pingInterval = std::clamp(static_cast<float>(timeout) * 0.75f, 30.f, 90.f);
            }
        }
        if (m_socket && !m_subscribed) {
            m_subscribed = true;
            m_socket->send(fmt::format(
                R"({{"event":"pusher:subscribe","data":{{"auth":"","channel":"chatrooms.{}.v2"}}}})",
                m_chatroom));
            schedulePing(m_pingInterval);
        }
        return;
    }
    if (event == "pusher:ping") {
        if (m_socket) m_socket->send(R"({"event":"pusher:pong","data":{}})");
        return;
    }
    if (event == "pusher:error") {
        log::warn("[KickChat] pusher:error payload: {}", frame);
        fail(tx("Kick rechazo la conexion al chat", "Kick rejected the chat connection"));
        return;
    }
    if (event == "pusher_internal:subscription_succeeded") {
        m_listening = true;
        ready(std::string(tx("Escuchando el chat de kick/", "Listening to kick/")) + m_channel + tx("", " chat"));
        return;
    }
    // event name arrives as app\events\chatmessageevent.
    if (event.find("ChatMessageEvent") == std::string::npos) return;

    // data is a json document inside a json string.
    if (auto data = value["data"].asString(); data) {
        handleChatMessage(data.unwrap());
    }
}

void KickChatSource::handleChatMessage(std::string const& payload) {
    auto parsed = matjson::parse(payload);
    if (!parsed) return;
    auto message = parsed.unwrap();

    auto content = message["content"].asString().unwrapOr("");
    if (content.empty()) return;
    auto requester = message["sender"]["username"].asString().unwrapOr("Kick");

    ChatMessage incoming;
    incoming.requester = std::move(requester);
    incoming.text = stripEmotes(content);
    incoming.messageID = message["id"].asString().unwrapOr("");
    if (auto id = message["id"].asInt(); id) incoming.messageID = std::to_string(id.unwrap());
    if (auto id = message["sender"]["id"].asInt(); id) incoming.userID = std::to_string(id.unwrap());
    deliver(std::move(incoming));
}

} // namespace paimon::twitch
