#include "CollabPresence.hpp"

#include "../../utils/WebHelper.hpp"
#include "../../core/RuntimeLifecycle.hpp"
#include "../onboarding/WelcomeFlow.hpp"
#include "../creator-alerts/services/CreatorAlertService.hpp"
#include "../user-status/services/UserStatusService.hpp"
#include "CollabInviteBanner.hpp"
#include "CollabManager.hpp"
#include "CollabPopups.hpp"
#include "CollabTypes.hpp"
#include "../../utils/MainThreadDelay.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJAccountManager.hpp>

using namespace geode::prelude;

namespace paimon::collab {

namespace {

bool invitesEnabled() {
    auto* mod = Mod::get();
    return !mod || mod->getSettingValue<bool>("collab-invites");
}

bool presenceEnabled() {
    auto* mod = Mod::get();
    if (!mod) return true;
    return mod->getSettingValue<bool>("user-status-enabled") ||
           mod->getSettingValue<bool>("collab-invites") ||
           mod->getSettingValue<bool>("creator-alerts-enabled");
}

std::string baseUrl() {
    return std::string(kServerBaseUrl);
}

} // namespace

CollabPresence& CollabPresence::get() {
    static auto* instance = new CollabPresence();
    return *instance;
}

void CollabPresence::start() {
    if (m_started || !presenceEnabled()) return;
    if (!paimon::onboarding::isAccepted()) return;
    auto* acc = GJAccountManager::sharedState();
    if (!acc || acc->m_accountID <= 0) return; // not signed in: nothing to reach

    m_accountId = acc->m_accountID;
    if (!m_lifetime->load(std::memory_order_acquire)) {
        m_lifetime = std::make_shared<std::atomic<bool>>(true);
    }
    m_started = true;
    m_registerInFlight = false;
    ++m_gen;
    registerSelf();
}

void CollabPresence::reregister() {
    if (!m_started) {
        start();
        return;
    }
    m_token.clear();
    m_registerInFlight = false;
    m_retryAttempts = 0;
    ++m_gen;
    registerSelf();
}

void CollabPresence::nudgeRegister() {
    if (!m_started) {
        start();
        return;
    }
    if (isRegistered() || m_registerInFlight) return;
    m_retryAttempts = 0;
    ++m_gen;
    registerSelf();
}

void CollabPresence::stop() {
    if (!m_started) return;
    int account = m_accountId;
    std::string token = m_token;
    m_started = false;
    m_registerInFlight = false;
    m_token.clear();
    ++m_gen; // invalidate in-flight polls
    m_lifetime->store(false, std::memory_order_release);

    if (account > 0 && !token.empty()) {
        auto body = matjson::makeObject({{"accountID", static_cast<int64_t>(account)}});
        auto req = web::WebRequest();
        req.header("Content-Type", "application/json");
        req.header("Authorization", "Bearer " + token);
        req.bodyString(body.dump(matjson::NO_INDENTATION));
        WebHelper::dispatch(std::move(req), "POST", baseUrl() + "/api/presence/leave",
            [](web::WebResponse) {});
    }
}

void CollabPresence::registerSelf() {
    if (!m_started || m_accountId <= 0) return;
    uint64_t gen = m_gen;
    m_registerInFlight = true;
    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);

    std::string name = defaultDisplayName();
    auto body = paimon::status::UserStatusService::get().buildRegisterPayload(m_accountId, name);

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(15));
    req.header("Content-Type", "application/json");
    if (!m_token.empty()) req.header("Authorization", "Bearer " + m_token);
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    WebHelper::dispatch(std::move(req), "POST", baseUrl() + "/api/presence/register",
        [this, lifetime, gen](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            if (!m_started || gen != m_gen) return;
            m_registerInFlight = false;
            if (res.ok()) {
                m_retryAttempts = 0;
                if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
                    std::string token = parsed.unwrap()["presenceToken"].asString().unwrapOr("");
                    if (!token.empty()) m_token = std::move(token);
                }
                paimon::status::UserStatusService::get().onPresenceRegistered();
                paimon::creatoralerts::CreatorAlertService::get().onPresenceRegistered();
                poll();
            } else if (res.code() == 409) {
                // previous presence slot expires after 45s on server after a fast restart.
                m_retryAttempts = 0;
                scheduleRetry(gen, 5000);
            } else {
                int shift = std::min(m_retryAttempts++, 4);
                int delay = std::min(2000 * (1 << shift), 30000);
                scheduleRetry(gen, delay);
            }
        });
}

void CollabPresence::poll() {
    if (!m_started || m_accountId <= 0) return;
    uint64_t gen = m_gen;
    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(35));
    req.header("Authorization", "Bearer " + m_token);
    std::string url = baseUrl() + fmt::format("/api/presence/poll?account={}", m_accountId);

    WebHelper::dispatch(std::move(req), "GET", url,
        [this, lifetime, gen](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            if (!m_started || gen != m_gen) return;

            if (!res.ok()) {
                if (res.code() == 401) {
                    reregister();
                    return;
                }
                int const shift = std::min(m_pollRetryAttempts++, 4);
                int const delay = std::min(2000 * (1 << shift), 30000);
                schedulePollRetry(gen, delay);
                return;
            }

            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (!parsed) {
                int const shift = std::min(m_pollRetryAttempts++, 4);
                int const delay = std::min(2000 * (1 << shift), 30000);
                schedulePollRetry(gen, delay);
                return;
            }
            m_pollRetryAttempts = 0;

            bool needsReregister = false;
            auto value = parsed.unwrap();
            if (auto arr = value["messages"].asArray()) {
                for (auto const& msg : arr.unwrap()) {
                    if (!msg.isObject()) continue;
                    std::string t = msg["t"].asString().unwrapOr("");
                    if (t == "invite") {
                        handleInvite(
                            msg["room"].asString().unwrapOr(""),
                            msg["fromName"].asString().unwrapOr("")
                        );
                    } else if (t == "creator_alert") {
                        paimon::creatoralerts::CreatorAlertService::get().onIncomingAlert(msg);
                    } else if (t == "error" && msg["code"].asString().unwrapOr("") == "not_registered") {
                        needsReregister = true;
                    }
                }
            }

            if (needsReregister) {
                registerSelf();
            } else {
                poll();
            }
        });
}

void CollabPresence::scheduleRetry(uint64_t gen, int ms) {
    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    paimon::scheduleMainThreadDelay(static_cast<float>(ms) / 1000.f, [this, lifetime, gen]() {
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
        if (!m_started || gen != m_gen) return;
        registerSelf();
    });
}

void CollabPresence::schedulePollRetry(uint64_t gen, int ms) {
    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    paimon::scheduleMainThreadDelay(static_cast<float>(ms) / 1000.f, [this, lifetime, gen]() {
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
        if (!m_started || gen != m_gen) return;
        poll();
    });
}

void CollabPresence::handleInvite(std::string const& room, std::string const& fromName) {
    if (room.empty()) return;
    if (!invitesEnabled() || paimon::status::UserStatusService::get().suppressesIncomingInvites()) {
        return;
    }

    std::string normRoom;
    normRoom.reserve(room.size());
    for (unsigned char c : room) {
        if (std::isalnum(c)) normRoom.push_back(static_cast<char>(std::toupper(c)));
    }
    // ignore self-invites to our own room; never interrupt an active session.
    auto& mgr = CollabManager::get();
    if (mgr.connected() && mgr.roomCode() == normRoom) return;

    queueInMainThread([room, fromName]() {
        CollabInviteBanner::present(room, fromName);
    });
}

} // namespace paimon::collab

$on_game(Loaded) {
    paimon::status::UserStatusService::get().start();
}
