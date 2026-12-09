#pragma once

#include "ChatSource.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace paimon::net { class WebSocketClient; }

namespace paimon::twitch {

// kick chat over pusher with a public subscription: resolve the chatroom
// over http, then listen on chatrooms.<id>.v2 without auth.
class KickChatSource final : public ChatSourceBase {
public:
    KickChatSource(std::string channel, ChatCallbacks callbacks);
    ~KickChatSource() override;

    void start() override;
    void stop() override;
    bool isOpen() const override;

private:
    void resolveChatroom();
    void connectSocket();
    void schedulePing(float intervalSeconds);
    void handleFrame(std::string frame);
    void handleChatMessage(std::string const& payload);

    std::string m_channel;
    int64_t m_chatroom = 0;
    bool m_listening = false;
    bool m_subscribed = false;
    float m_pingInterval = 90.f;
    std::unique_ptr<paimon::net::WebSocketClient> m_socket;
};

} // namespace paimon::twitch
