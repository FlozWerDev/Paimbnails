#include "TwitchChatService.hpp"

#include "../../core/RuntimeLifecycle.hpp"
#include "../../utils/Localization.hpp"
#include "../../utils/MainThreadDelay.hpp"
#include "../../utils/WebSocketClient.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <random>

using namespace geode::prelude;

namespace paimon::twitch_chat {

namespace {

using paimon::loc::tx;

constexpr char const* kTwitchWsHost = "irc-ws.chat.twitch.tv";
constexpr size_t kMaxEvents = 250;
constexpr float kJoinTimeoutSec = 12.f;
constexpr float kPingIntervalSec = 120.f;
constexpr int kMaxReconnectDelaySec = 30;

constexpr char const* kChannelSettingKey = "twitch-chat-channel";
constexpr char const* kFallbackChannelSettingKey = "twitch-requests-channel";
constexpr char const* kShowJoinsKey = "twitch-chat-show-joins";
constexpr char const* kShowPartsKey = "twitch-chat-show-parts";
constexpr char const* kShowEventsKey = "twitch-chat-show-events";

std::string makeAnonymousNick() {
    std::random_device device;
    std::mt19937 engine(device());
    std::uniform_int_distribution<int> digits(10000, 99999);
    return "justinfan" + std::to_string(digits(engine));
}

std::string currentTimeHHMM() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
#if defined(_WIN32)
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif
    return fmt::format("{:02d}:{:02d}", tmBuf.tm_hour, tmBuf.tm_min);
}

bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

} // namespace

bool TwitchChatService::s_initialized = false;

TwitchChatService& TwitchChatService::get() {
    static auto* instance = new TwitchChatService();
    s_initialized = true;
    return *instance;
}

bool TwitchChatService::isInitialized() {
    return s_initialized;
}

void TwitchChatService::shutdown() {
    m_shuttingDown = true;
    m_overlayOpen = false;
    disconnectNow();
}

std::string TwitchChatService::resolvedChannel() const {
    auto* mod = Mod::get();
    if (!mod) return {};
    if (mod->hasSetting(kChannelSettingKey)) {
        std::string ch = normalizeTwitchChannel(mod->getSettingValue<std::string>(kChannelSettingKey));
        if (!ch.empty()) return ch;
    }
    if (mod->hasSetting(kFallbackChannelSettingKey)) {
        std::string ch = normalizeTwitchChannel(mod->getSettingValue<std::string>(kFallbackChannelSettingKey));
        if (!ch.empty()) return ch;
    }
    return {};
}

void TwitchChatService::setChannel(std::string raw) {
    std::string normalized = normalizeTwitchChannel(std::move(raw));
    if (auto* mod = Mod::get(); mod && mod->hasSetting(kChannelSettingKey)) {
        mod->setSettingValue<std::string>(kChannelSettingKey, normalized);
        (void)mod->saveData();
    }
    if (m_overlayOpen) {
        reconnect();
    }
}

void TwitchChatService::setOverlayOpen(bool open) {
    if (m_shuttingDown) {
        m_overlayOpen = false;
        disconnectNow();
        return;
    }
    m_overlayOpen = open;
    if (open) {
        m_reconnectDelaySec = 3;
        connectNow();
    } else {
        disconnectNow();
        m_state = ConnectionState::Disconnected;
        m_statusText.clear();
        ++m_revision;
    }
}

void TwitchChatService::reconnect() {
    if (m_shuttingDown || !m_overlayOpen) return;
    m_reconnectDelaySec = 3;
    connectNow();
}

bool TwitchChatService::showJoins() const {
    auto* mod = Mod::get();
    return mod ? mod->getSavedValue<bool>(kShowJoinsKey, true) : true;
}

void TwitchChatService::setShowJoins(bool enabled) {
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<bool>(kShowJoinsKey, enabled);
        (void)mod->saveData();
    }
    ++m_revision;
}

bool TwitchChatService::showParts() const {
    auto* mod = Mod::get();
    return mod ? mod->getSavedValue<bool>(kShowPartsKey, true) : true;
}

void TwitchChatService::setShowParts(bool enabled) {
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<bool>(kShowPartsKey, enabled);
        (void)mod->saveData();
    }
    ++m_revision;
}

bool TwitchChatService::showEvents() const {
    auto* mod = Mod::get();
    return mod ? mod->getSavedValue<bool>(kShowEventsKey, true) : true;
}

void TwitchChatService::setShowEvents(bool enabled) {
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<bool>(kShowEventsKey, enabled);
        (void)mod->saveData();
    }
    ++m_revision;
}

std::vector<TwitchChatEvent> TwitchChatService::snapshot() const {
    return std::vector<TwitchChatEvent>(m_events.begin(), m_events.end());
}

std::vector<TwitchChatEvent> TwitchChatService::snapshotAfter(uint64_t seq) const {
    std::vector<TwitchChatEvent> out;
    for (auto const& ev : m_events) {
        if (ev.seq > seq) out.push_back(ev);
    }
    return out;
}

void TwitchChatService::clear() {
    m_events.clear();
    ++m_revision;
}

bool TwitchChatService::shouldStore(ChatEventKind kind) const {
    switch (kind) {
        case ChatEventKind::Message:
            return true;
        case ChatEventKind::Join:
            return showJoins();
        case ChatEventKind::Part:
            return showParts();
        case ChatEventKind::Cheer:
        case ChatEventKind::Sub:
        case ChatEventKind::Raid:
        case ChatEventKind::Announcement:
        case ChatEventKind::System:
            return showEvents();
    }
    return true;
}

void TwitchChatService::pushEvent(TwitchChatEvent event) {
    if (!shouldStore(event.kind)) return;
    event.seq = ++m_seq;
    if (event.timeStr.empty()) {
        event.timeStr = currentTimeHHMM();
    }
    m_events.push_back(std::move(event));
    while (m_events.size() > kMaxEvents) {
        m_events.pop_front();
    }
    ++m_revision;
}

void TwitchChatService::pushSystemMessage(std::string text) {
    TwitchChatEvent ev;
    ev.kind = ChatEventKind::System;
    ev.text = std::move(text);
    pushEvent(std::move(ev));
}

void TwitchChatService::removeMessageById(std::string const& id) {
    if (id.empty()) return;
    auto const prevSize = m_events.size();
    std::erase_if(m_events, [&](TwitchChatEvent const& ev) {
        return !ev.id.empty() && ev.id == id;
    });
    if (m_events.size() != prevSize) {
        ++m_revision;
    }
}

void TwitchChatService::disconnectNow() {
    ++m_generation;
    m_joined = false;
    m_reconnectScheduled = false;
    m_buffer.clear();
    if (m_socket) {
        m_socket->disconnect();
        m_socket.reset();
    }
}

void TwitchChatService::connectNow() {
    disconnectNow();
    if (m_shuttingDown || paimon::isRuntimeShuttingDown() || !m_overlayOpen) return;

    std::string targetChannel = resolvedChannel();
    if (targetChannel != m_channel) {
        m_events.clear();
        m_chatters.clear();
        m_channel = targetChannel;
    } else {
        m_chatters.clear();
    }

    if (m_channel.empty()) {
        m_state = ConnectionState::NeedsChannel;
        m_statusText = tx("Elige un canal de Twitch", "Pick a Twitch channel");
        ++m_revision;
        return;
    }

    m_nick = makeAnonymousNick();
    m_joined = false;
    m_state = ConnectionState::Connecting;
    m_statusText = std::string(tx("Conectando a #", "Connecting to #")) + m_channel + "...";
    ++m_revision;

    uint64_t const gen = m_generation;
    m_socket = std::make_unique<paimon::net::WebSocketClient>();
    paimon::net::WebSocketClient::Options options;
    options.host = kTwitchWsHost;
    options.label = "Twitch";

    bool const started = m_socket->connect(
        std::move(options),
        [this, gen] {
            if (m_shuttingDown || paimon::isRuntimeShuttingDown()) return;
            handleOpen(gen);
        },
        [this, gen](std::string msg) {
            if (m_shuttingDown || paimon::isRuntimeShuttingDown()) return;
            handleMessage(gen, std::move(msg));
        },
        [this, gen](std::string err) {
            if (m_shuttingDown || paimon::isRuntimeShuttingDown()) return;
            handleClose(gen, std::move(err));
        }
    );

    if (!started) {
        m_socket.reset();
        m_state = ConnectionState::Error;
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
        m_statusText = tx("No se pudo iniciar la conexion", "Could not start connection");
#else
        m_statusText = tx("No disponible en esta plataforma", "Unavailable on this platform");
#endif
        pushSystemMessage(m_statusText);
        ++m_revision;
        return;
    }

    scheduleJoinTimeout(gen);
}

void TwitchChatService::handleOpen(uint64_t gen) {
    if (gen != m_generation || m_shuttingDown || !m_socket) return;
    m_socket->send("CAP REQ :twitch.tv/membership twitch.tv/tags twitch.tv/commands\r\n");
    m_socket->send("PASS SCHMOOPIIE\r\n");
    m_socket->send("NICK " + m_nick + "\r\n");
    m_socket->send("JOIN #" + m_channel + "\r\n");
    m_statusText = std::string(tx("Entrando a #", "Joining #")) + m_channel + "...";
    ++m_revision;
    schedulePing(gen);
}

void TwitchChatService::handleMessage(uint64_t gen, std::string message) {
    if (gen != m_generation || m_shuttingDown) return;
    m_buffer += message;
    if (m_buffer.size() > 512 * 1024) {
        m_buffer.clear();
        return;
    }

    size_t newline = 0;
    while ((newline = m_buffer.find('\n')) != std::string::npos) {
        std::string line = m_buffer.substr(0, newline);
        m_buffer.erase(0, newline + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        handleLine(gen, line);
        if (gen != m_generation || m_shuttingDown) return;
    }
}

void TwitchChatService::handleLine(uint64_t gen, std::string_view line) {
    if (gen != m_generation || m_shuttingDown) return;

    auto parsed = parseTwitchIrcLine(line, m_channel, m_nick, isSpanish());
    switch (parsed.kind) {
        case ParsedIrcKind::Ignore:
            break;
        case ParsedIrcKind::Ping:
            if (m_socket) m_socket->send("PONG" + parsed.payload + "\r\n");
            break;
        case ParsedIrcKind::RoomJoined:
            if (!m_joined) {
                m_joined = true;
                m_reconnectDelaySec = 3;
                m_state = ConnectionState::Connected;
                m_statusText = "#" + m_channel;
                pushSystemMessage(
                    std::string(tx("Conectado al chat de #", "Connected to #"))
                    + m_channel + tx("", " chat"));
                ++m_revision;
            }
            break;
        case ParsedIrcKind::Reconnect:
            handleClose(gen, tx("Twitch pidio reconectar", "Twitch requested reconnect"));
            break;
        case ParsedIrcKind::FatalError:
            disconnectNow();
            m_state = ConnectionState::Error;
            m_statusText = parsed.payload.empty()
                ? std::string(tx("Error de canal", "Channel error"))
                : parsed.payload;
            pushSystemMessage(m_statusText);
            ++m_revision;
            break;
        case ParsedIrcKind::NamesList: {
            auto const prev = m_chatters.size();
            for (auto& name : parsed.names) {
                if (m_chatters.size() >= 10000) break;
                m_chatters.insert(std::move(name));
            }
            if (m_chatters.size() != prev) ++m_revision;
            break;
        }
        case ParsedIrcKind::ClearMessage:
            removeMessageById(parsed.payload);
            break;
        case ParsedIrcKind::Event: {
            auto& ev = parsed.event;
            if (ev.kind == ChatEventKind::Join) {
                auto [it, inserted] = m_chatters.insert(ev.login);
                if (!inserted) break; // Avoid duplicate join echo when already present from 353.
                pushEvent(std::move(ev));
            } else if (ev.kind == ChatEventKind::Part) {
                auto const erased = m_chatters.erase(ev.login);
                if (erased == 0) break;
                pushEvent(std::move(ev));
            } else if (ev.kind == ChatEventKind::Message || ev.kind == ChatEventKind::Cheer) {
                if (!ev.login.empty() && m_chatters.size() < 10000) {
                    m_chatters.insert(ev.login);
                }
                pushEvent(std::move(ev));
            } else {
                pushEvent(std::move(ev));
            }
            break;
        }
    }
}

void TwitchChatService::handleClose(uint64_t gen, std::string error) {
    if (gen != m_generation || m_shuttingDown) return;
    if (m_socket) {
        m_socket->disconnect();
        m_socket.reset();
    }
    m_joined = false;
    m_state = ConnectionState::Error;
    m_statusText = error.empty()
        ? std::string(tx("Chat desconectado", "Chat disconnected"))
        : std::move(error);
    pushSystemMessage(m_statusText);
    ++m_revision;
    scheduleReconnect(gen);
}

void TwitchChatService::schedulePing(uint64_t gen) {
    paimon::scheduleMainThreadDelay(kPingIntervalSec, [this, gen] {
        if (m_shuttingDown || gen != m_generation || !m_socket || !m_socket->isOpen()) return;
        m_socket->send("PING :paimon\r\n");
        schedulePing(gen);
    });
}

void TwitchChatService::scheduleJoinTimeout(uint64_t gen) {
    paimon::scheduleMainThreadDelay(kJoinTimeoutSec, [this, gen] {
        if (m_shuttingDown || gen != m_generation || m_joined) return;
        handleClose(
            gen,
            std::string(tx("No se encontro #", "Could not find #"))
                + m_channel + tx("; revisa el nombre", "; check the channel name"));
    });
}

void TwitchChatService::scheduleReconnect(uint64_t gen) {
    if (m_shuttingDown || !m_overlayOpen || m_reconnectScheduled || gen != m_generation) return;
    m_reconnectScheduled = true;
    int const delay = std::clamp(m_reconnectDelaySec, 3, kMaxReconnectDelaySec);
    m_reconnectDelaySec = std::min(kMaxReconnectDelaySec, m_reconnectDelaySec * 2);

    paimon::scheduleMainThreadDelay(static_cast<float>(delay), [this, gen] {
        if (m_shuttingDown || gen != m_generation || !m_overlayOpen) return;
        m_reconnectScheduled = false;
        connectNow();
    });
}

} // namespace paimon::twitch_chat
