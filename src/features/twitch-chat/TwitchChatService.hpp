#pragma once

#include "TwitchChatParser.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace paimon::net { class WebSocketClient; }

namespace paimon::twitch_chat {

enum class ConnectionState {
    Disconnected,
    NeedsChannel,
    Connecting,
    Connected,
    Error,
};

class TwitchChatService final {
public:
    static TwitchChatService& get();
    static bool isInitialized();

    void shutdown();

    ConnectionState state() const { return m_state; }
    std::string const& statusText() const { return m_statusText; }
    std::string const& activeChannel() const { return m_channel; }
    std::string resolvedChannel() const;
    void setChannel(std::string raw);

    bool isOverlayOpen() const { return m_overlayOpen; }
    void setOverlayOpen(bool open);
    void reconnect();

    bool showJoins() const;
    void setShowJoins(bool enabled);
    bool showParts() const;
    void setShowParts(bool enabled);
    bool showEvents() const;
    void setShowEvents(bool enabled);

    size_t chatterCount() const { return m_chatters.size(); }
    uint64_t revision() const { return m_revision; }
    uint64_t latestSeq() const { return m_seq; }

    std::vector<TwitchChatEvent> snapshot() const;
    std::vector<TwitchChatEvent> snapshotAfter(uint64_t seq) const;
    void clear();

private:
    TwitchChatService() = default;

    bool shouldStore(ChatEventKind kind) const;
    void pushEvent(TwitchChatEvent event);
    void pushSystemMessage(std::string text);
    void removeMessageById(std::string const& id);

    void connectNow();
    void disconnectNow();
    void handleOpen(uint64_t gen);
    void handleMessage(uint64_t gen, std::string message);
    void handleLine(uint64_t gen, std::string_view line);
    void handleClose(uint64_t gen, std::string error);
    void schedulePing(uint64_t gen);
    void scheduleJoinTimeout(uint64_t gen);
    void scheduleReconnect(uint64_t gen);

    static bool s_initialized;

    bool m_shuttingDown = false;
    bool m_overlayOpen = false;
    bool m_joined = false;
    bool m_reconnectScheduled = false;
    int m_reconnectDelaySec = 3;

    ConnectionState m_state = ConnectionState::Disconnected;
    std::string m_statusText;
    std::string m_channel;
    std::string m_nick;
    std::string m_buffer;

    uint64_t m_generation = 0;
    uint64_t m_seq = 0;
    uint64_t m_revision = 0;

    std::unique_ptr<paimon::net::WebSocketClient> m_socket;
    std::deque<TwitchChatEvent> m_events;
    std::unordered_set<std::string> m_chatters;
};

} // namespace paimon::twitch_chat
