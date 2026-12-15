#pragma once

#include <cstdint>
#include <atomic>
#include <memory>
#include <string>

namespace paimon::collab {

// account-keyed presence for inviting online friends; globed-style, only while signed in.
class CollabPresence {
public:
    static CollabPresence& get();

    // idempotent. registers the local gd account and starts the invite/status poll.
    void start();
    void reregister();
    void nudgeRegister();
    void stop();

    bool isStarted() const { return m_started; }
    bool isRegistered() const { return m_started && !m_token.empty(); }
    int accountId() const { return m_accountId; }
    std::string const& token() const { return m_token; }

private:
    void registerSelf();
    void poll();
    void scheduleRetry(uint64_t gen, int ms);
    void schedulePollRetry(uint64_t gen, int ms);
    void handleInvite(std::string const& room, std::string const& fromName);

    bool m_started = false;
    bool m_registerInFlight = false;
    int m_accountId = 0;
    int m_retryAttempts = 0;
    int m_pollRetryAttempts = 0;
    std::string m_token;
    uint64_t m_gen = 0;
    std::shared_ptr<std::atomic<bool>> m_lifetime = std::make_shared<std::atomic<bool>>(true);
};

} // namespace paimon::collab
