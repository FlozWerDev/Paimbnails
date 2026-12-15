#pragma once

#include <Geode/Geode.hpp>
#include "../../../utils/HttpClient.hpp"
#include "../../moderation/services/ModeratorCache.hpp"
#include "../../moderation/services/ModerationService.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include <chrono>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace paimon::roles {

// canonical role identifiers. kept in sync with the server's role keys.
inline constexpr char const* kAdmin  = "admin";
inline constexpr char const* kMod    = "mod";
inline constexpr char const* kDev    = "dev";
inline constexpr char const* kVip    = "vip";
inline constexpr char const* kHelper = "helper";
inline constexpr char const* kIdea   = "idea";

struct UserRoles {
    bool admin  = false;
    bool mod    = false;
    bool dev    = false;
    bool vip    = false;
    bool helper = false;
    bool idea   = false;

    bool any() const { return admin || mod || dev || vip || helper || idea; }

    static UserRoles fromFlags(HttpClient::UserRoleFlags const& f) {
        UserRoles r;
        r.admin  = f.isAdmin;
        r.mod    = f.isMod || f.isAdmin;
        r.dev    = f.isDev;
        r.vip    = f.isVip;
        r.helper = f.isHelper;
        r.idea   = f.isIdea;
        return r;
    }
};

// roles come from one /api/roles list loaded at startup; per-username requests are
// only the fallback for servers without that route or while it keeps failing.
class RoleService {
public:
    using Callback = geode::CopyableFunction<void(UserRoles)>;

    static RoleService& get() {
        static RoleService instance;
        return instance;
    }

    std::optional<UserRoles> lookup(std::string const& username) {
        std::string key = geode::utils::string::toLower(username);
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_directoryReady) return directoryRolesLocked(key);
        auto now = std::chrono::steady_clock::now();
        purgeExpiredLocked(now);
        auto it = m_cache.find(key);
        if (it == m_cache.end()) return std::nullopt;
        touchLruLocked(key);
        return it->second.roles;
    }

    void update(std::string const& username, UserRoles roles) {
        std::string key = geode::utils::string::toLower(username);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            insertLocked(key, roles);
        }
        // keep the legacy mod/admin caches consistent.
        moderatorCacheInsert(username, roles.mod, roles.admin);
        ModerationService::get().updateUserStatusCache(username, roles.mod, roles.admin);
    }

    // called after a role change: forget per-user answers and reload the list.
    void clear() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_cache.clear();
            m_order.clear();
            m_orderSet.clear();
        }
        requestDirectory(true);
    }

    // startup: one request for every admin, mod, vip, helper and idea member.
    void preloadDirectory() { requestDirectory(false); }

    // full role set per username on main thread; concurrent requests coalesce.
    void fetch(std::string const& username, Callback cb) {
        if (username.empty()) { dispatch(std::move(cb), {}); return; }

        std::string lowered = geode::utils::string::toLower(username);
        bool refresh = false;
        bool waitForDirectory = false;
        std::optional<UserRoles> answer;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto now = std::chrono::steady_clock::now();
            bool canRetry = now - m_directoryAttemptAt >= DIRECTORY_RETRY;
            if (m_directoryReady) {
                answer = directoryRolesLocked(lowered);
                refresh = now - m_directoryLoadedAt >= DIRECTORY_REFRESH && canRetry;
            } else if (m_directoryLoading || canRetry) {
                m_directoryWaiters.emplace_back(username, std::move(cb));
                waitForDirectory = true;
            }
        }
        if (answer) {
            if (refresh) requestDirectory(false);
            dispatch(std::move(cb), *answer);
            return;
        }
        if (waitForDirectory) {
            requestDirectory(false);
            return;
        }

        // list unavailable and recently failed: answer per user, as before /api/roles.
        if (auto cached = lookup(username)) {
            dispatch(std::move(cb), *cached);
            return;
        }

        std::string key = geode::utils::string::toLower(username);
        {
            std::lock_guard<std::mutex> lock(m_inflightMutex);
            auto it = m_inflight.find(key);
            if (it != m_inflight.end()) {
                it->second.push_back(std::move(cb));
                return;
            }
            m_inflight[key].push_back(std::move(cb));
        }

        // server keys roles by username; viewer's accountid suffices for mod-code auth.
        int viewerAccountID = 0;
        if (auto* am = GJAccountManager::get()) viewerAccountID = am->m_accountID;

        HttpClient::get().checkUserRoles(username, viewerAccountID,
            [this, key, username](HttpClient::UserRoleFlags const& flags, bool ok) {
                UserRoles roles = ok ? UserRoles::fromFlags(flags) : UserRoles{};
                if (ok) update(username, roles);
                resolveInflight(key, roles);
            });
    }

private:
    RoleService() = default;
    RoleService(RoleService const&) = delete;
    RoleService& operator=(RoleService const&) = delete;

    struct Entry {
        UserRoles roles;
        std::chrono::steady_clock::time_point timestamp;
    };

    static constexpr size_t MAX_SIZE = 200;
    static constexpr auto TTL = std::chrono::minutes(30);
    static constexpr auto DIRECTORY_REFRESH = std::chrono::minutes(30);
    static constexpr auto DIRECTORY_RETRY = std::chrono::minutes(2);

    // guarded by m_mutex.
    std::unordered_map<std::string, UserRoles> m_directory;
    bool m_directoryReady = false;
    bool m_directoryLoading = false;
    std::chrono::steady_clock::time_point m_directoryLoadedAt{};
    std::chrono::steady_clock::time_point m_directoryAttemptAt{};
    std::vector<std::pair<std::string, Callback>> m_directoryWaiters;

    std::mutex m_mutex;
    std::unordered_map<std::string, Entry> m_cache;
    std::list<std::string> m_order;
    std::unordered_set<std::string> m_orderSet;

    std::mutex m_inflightMutex;
    std::unordered_map<std::string, std::vector<Callback>> m_inflight;

    static void dispatch(Callback cb, UserRoles roles) {
        geode::Loader::get()->queueInMainThread([cb = std::move(cb), roles]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            cb(roles);
        });
    }

    UserRoles directoryRolesLocked(std::string const& key) const {
        auto it = m_directory.find(key);
        return it == m_directory.end() ? UserRoles{} : it->second;
    }

    // force skips the retry throttle; a request already in flight is never duplicated.
    void requestDirectory(bool force) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_directoryLoading) return;
            auto now = std::chrono::steady_clock::now();
            if (!force && m_directoryReady && now - m_directoryLoadedAt < DIRECTORY_REFRESH) return;
            m_directoryLoading = true;
            m_directoryAttemptAt = now;
        }
        HttpClient::get().getRoleDirectory([this](bool ok, HttpClient::RoleDirectory const& list) {
            onDirectoryLoaded(ok, list);
        });
    }

    void onDirectoryLoaded(bool ok, HttpClient::RoleDirectory const& list) {
        std::unordered_map<std::string, UserRoles> built;
        if (ok) {
            for (auto const& name : list.admin)  { auto& r = built[name]; r.admin = r.mod = r.vip = true; }
            for (auto const& name : list.mod)    { auto& r = built[name]; r.mod = r.vip = true; }
            for (auto const& name : list.dev)    built[name].dev = true;
            for (auto const& name : list.vip)    built[name].vip = true;
            for (auto const& name : list.helper) built[name].helper = true;
            for (auto const& name : list.idea)   built[name].idea = true;
        }

        std::vector<std::pair<std::string, Callback>> waiters;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_directoryLoading = false;
            if (ok) {
                m_directory = std::move(built);
                m_directoryReady = true;
                m_directoryLoadedAt = std::chrono::steady_clock::now();
            }
            waiters = std::move(m_directoryWaiters);
            m_directoryWaiters.clear();
        }
        if (ok) {
            geode::log::info("[RoleService] role list loaded: {} admin, {} mod, {} dev, {} vip, {} helper, {} idea",
                list.admin.size(), list.mod.size(), list.dev.size(), list.vip.size(), list.helper.size(), list.idea.size());
        } else {
            geode::log::warn("[RoleService] role list unavailable; using per-user checks");
        }
        // ready: answered from the list. failed: the retry throttle sends them per user.
        for (auto& [username, cb] : waiters) fetch(username, std::move(cb));
    }

    void resolveInflight(std::string const& key, UserRoles roles) {
        std::vector<Callback> waiters;
        {
            std::lock_guard<std::mutex> lock(m_inflightMutex);
            auto it = m_inflight.find(key);
            if (it == m_inflight.end()) return;
            waiters = std::move(it->second);
            m_inflight.erase(it);
        }
        for (auto& cb : waiters) dispatch(std::move(cb), roles);
    }

    void insertLocked(std::string const& key, UserRoles roles) {
        auto now = std::chrono::steady_clock::now();
        purgeExpiredLocked(now);
        if (m_cache.find(key) != m_cache.end()) {
            m_cache[key] = {roles, now};
            touchLruLocked(key);
            return;
        }
        while (m_cache.size() >= MAX_SIZE && !m_order.empty()) {
            auto oldest = m_order.front();
            m_cache.erase(oldest);
            m_orderSet.erase(oldest);
            m_order.pop_front();
        }
        m_cache[key] = {roles, now};
        m_order.push_back(key);
        m_orderSet.insert(key);
    }

    void touchLruLocked(std::string const& key) {
        if (m_orderSet.find(key) == m_orderSet.end()) return;
        m_order.remove(key);
        m_order.push_back(key);
    }

    void purgeExpiredLocked(std::chrono::steady_clock::time_point now) {
        for (auto it = m_cache.begin(); it != m_cache.end();) {
            if (now - it->second.timestamp > TTL) {
                m_order.remove(it->first);
                m_orderSet.erase(it->first);
                it = m_cache.erase(it);
            } else {
                ++it;
            }
        }
    }
};

} // namespace paimon::roles
