#include "CollabPresence.hpp"

#include "../../utils/WebHelper.hpp"
#include "../../core/RuntimeLifecycle.hpp"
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
    return Mod::get()->getSettingValue<bool>("collab-invites");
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
    if (m_started || !invitesEnabled()) return;
    auto* acc = GJAccountManager::sharedState();
    if (!acc || acc->m_accountID <= 0) return; // not signed in: nothing to reach

    m_accountId = acc->m_accountID;
    if (!m_lifetime->load(std::memory_order_acquire)) {
        m_lifetime = std::make_shared<std::atomic<bool>>(true);
    }
    m_started = true;
    ++m_gen;
    registerSelf();
}

void CollabPresence::stop() {
    if (!m_started) return;
    int account = m_accountId;
    std::string token = m_token;
    m_started = false;
    m_token.clear();
    ++m_gen; // invalidate in-flight polls
    m_lifetime->store(false, std::memory_order_release);

    if (account > 0) {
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

    std::string name = defaultDisplayName();
    auto body = matjson::makeObject({
        {"accountID", static_cast<int64_t>(m_accountId)},
        {"username", name},
    });

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(15));
    req.header("Content-Type", "application/json");
    if (!m_token.empty()) req.header("Authorization", "Bearer " + m_token);
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    WebHelper::dispatch(std::move(req), "POST", baseUrl() + "/api/presence/register",
        [this, gen](web::WebResponse res) {
            if (!m_started || gen != m_gen) return;
            if (res.ok()) {
                m_retryAttempts = 0;
                if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
                    std::string token = parsed.unwrap()["presenceToken"].asString().unwrapOr("");
                    if (!token.empty()) m_token = std::move(token);
                }
                poll();
            } else if (res.code() == 409) {
                // previous presence slot expires after 45s on server after a fast restart.
                m_retryAttempts = 0;
                scheduleRetry(gen, 5000);
            } else {
                int shift = std::min(m_retryAttempts++, 4);
                int delay = std::min(5000 * (1 << shift), 60000);
                scheduleRetry(gen, delay);
            }
        });
}

void CollabPresence::poll() {
    if (!m_started || m_accountId <= 0) return;
    uint64_t gen = m_gen;

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(35));
    req.header("Authorization", "Bearer " + m_token);
    std::string url = baseUrl() + fmt::format("/api/presence/poll?account={}", m_accountId);

    WebHelper::dispatch(std::move(req), "GET", url,
        [this, gen](web::WebResponse res) {
            if (!m_started || gen != m_gen) return;

            if (!res.ok()) {
                scheduleRetry(gen, 3000);
                return;
            }

            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (!parsed) {
                poll();
                return;
            }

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

void CollabPresence::handleInvite(std::string const& room, std::string const& fromName) {
    if (room.empty()) return;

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
    paimon::collab::CollabPresence::get().start();
}
