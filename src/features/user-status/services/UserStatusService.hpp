#pragma once

#include "../model/UserStatusTypes.hpp"
#include <Geode/utils/function.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace paimon::status {

class UserStatusService {
public:
    using StatusCallback = geode::CopyableFunction<void(bool ok, UserStatusInfo const&)>;
    using BatchCallback = geode::CopyableFunction<void(
        bool ok,
        std::unordered_map<int, UserStatusInfo> const&,
        ServerStatusSummary const&
    )>;
    using SummaryCallback = geode::CopyableFunction<void(bool ok, ServerStatusSummary const&)>;
    using SelfStatusListener = geode::CopyableFunction<void(UserStatusInfo const&)>;

    static UserStatusService& get();
    static bool isInitialized();

    // Idempotent startup; safe to call multiple times (e.g. after onboarding or GD login).
    void start();
    void ensureStarted();
    void shutdown();

    // Invoked by CollabPresence when register/re-register finishes.
    void onPresenceRegistered();

    // Builds the initial registration payload for CollabPresence.
    matjson::Value buildRegisterPayload(int accountID, std::string const& username);

    // Self controls (persisted in Mod saved values and synced to the Collab server).
    void setManualState(PresenceState state);
    void setCustomStatus(std::string text, std::string emoji, int64_t expiresInSec = 0);
    void clearCustomStatus();
    void setPrivacy(StatusPrivacy const& privacy);

    PresenceState manualState() const { return m_manualState; }
    PresenceState effectiveSelfState() const;
    bool isAutoAway() const { return m_autoAwayActive; }
    std::string const& customText() const { return m_customText; }
    std::string const& customEmoji() const { return m_customEmoji; }
    int64_t customExpiresAt() const { return m_customExpiresAt; }
    StatusPrivacy privacy() const;
    UserActivity currentActivity() const { return m_lastActivity; }
    UserStatusInfo getLocalSelfStatus() const;

    uint64_t addSelfStatusListener(SelfStatusListener cb);
    void removeSelfStatusListener(uint64_t id);

    // Server queries with TTL cache and in-flight deduplication.
    void getUserStatus(int accountID, StatusCallback cb, bool forceRefresh = false);
    void getBatchStatuses(std::vector<int> const& accountIDs, BatchCallback cb, bool forceRefresh = false);
    void getSummary(SummaryCallback cb, bool forceRefresh = false);

    std::optional<UserStatusInfo> getCachedStatus(int accountID) const;
    ServerStatusSummary getCachedSummary() const { return m_cachedSummary; }
    void invalidateUserCache(int accountID);

    // Helper to check if invites should be suppressed locally for DND/Invisible.
    bool suppressesIncomingInvites() const;

private:
    UserStatusService() = default;

    struct CachedUserEntry {
        UserStatusInfo info;
        std::chrono::steady_clock::time_point fetchedAt;
    };

    void loadSavedPrefs();
    void savePrefs() const;
    void scheduleTick();
    void tickActivity();
    UserActivity captureCurrentActivity() const;
    bool isAppFocused() const;
    void pushStatusUpdate(bool force = false);
    void notifySelfListeners();
    void expireLocalCustomIfNeeded();

    bool m_started = false;
    bool m_prefsLoaded = false;
    bool m_tickScheduled = false;
    uint64_t m_tickGen = 0;
    std::shared_ptr<std::atomic<bool>> m_lifetime = std::make_shared<std::atomic<bool>>(true);

    PresenceState m_manualState = PresenceState::Online;
    bool m_autoAwayActive = false;
    std::string m_customText;
    std::string m_customEmoji;
    int64_t m_customExpiresAt = 0;
    StatusPrivacy m_privacy;

    UserActivity m_lastActivity;
    std::string m_activityFingerprint;
    std::chrono::steady_clock::time_point m_lastActivityChangeAt = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point m_unfocusedSince{};
    bool m_wasFocused = true;
    std::chrono::steady_clock::time_point m_lastPushAt{};
    PresenceState m_lastPushedState = PresenceState::Offline;
    UserActivity m_lastPushedActivity;

    std::unordered_map<int, CachedUserEntry> m_userCache;
    std::unordered_map<int, std::vector<StatusCallback>> m_inFlightUser;
    ServerStatusSummary m_cachedSummary;
    std::chrono::steady_clock::time_point m_summaryFetchedAt{};

    uint64_t m_nextListenerId = 1;
    std::unordered_map<uint64_t, SelfStatusListener> m_selfListeners;
};

} // namespace paimon::status
