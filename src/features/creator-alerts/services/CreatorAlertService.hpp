#pragma once

#include "../model/CreatorAlertModels.hpp"
#include <Geode/utils/function.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace paimon::creatoralerts {

class CreatorAlertService {
public:
    using ProfileCallback = geode::CopyableFunction<void(bool ok, CreatorProfileData data, std::string err)>;
    using SubscribeCallback = geode::CopyableFunction<void(bool ok, bool subscribed, int subscriberCount, std::string err)>;
    using SubscriptionsCallback = geode::CopyableFunction<void(bool ok, std::vector<SubscriptionItem> items, std::string err)>;
    using FeedCallback = geode::CopyableFunction<void(bool ok, std::vector<CreatorAlertEvent> alerts, std::vector<CreatorAlertEvent> liveNow, std::string err)>;
    using AnnounceCallback = geode::CopyableFunction<void(bool ok, int deliveredOnline, int retryAfterSec, std::string err)>;

    static CreatorAlertService& get();
    static bool isInitialized();

    void start();
    void shutdown();

    // Called by CollabPresence when presence registration completes.
    void onPresenceRegistered();
    // Called by CollabPresence when a "creator_alert" message arrives on /api/presence/poll.
    void onIncomingAlert(matjson::Value const& msg);

    static bool canDisplayNow();
    void showPreviewAlert();

    std::optional<CreatorProfileData> peekCachedProfile(int accountID) const;
    void invalidateProfileCache(int accountID);

    void fetchProfile(int accountID, bool forceRefresh, ProfileCallback cb);
    void saveOwnProfile(std::array<std::string, kPlatformCount> const& handles, ProfileCallback cb);
    void saveSubscription(
        int creatorAccountID,
        std::string const& creatorName,
        bool muted,
        std::array<PlatformSub, kPlatformCount> const& platforms,
        SubscribeCallback cb
    );
    void fetchSubscriptions(SubscriptionsCallback cb);
    void fetchFeed(bool liveOnly, FeedCallback cb);
    void sendManualAnnouncement(
        Platform platform,
        std::string const& kind,
        std::string const& title,
        AnnounceCallback cb
    );

private:
    CreatorAlertService() = default;

    struct CachedProfile {
        CreatorProfileData data;
        std::chrono::steady_clock::time_point fetchedAt;
    };

    void enqueueAlert(CreatorAlertEvent ev);
    void pumpPendingQueue();
    void scheduleQueuePump(float delaySec);
    bool markSeen(std::string const& eventId);

    bool m_started = false;
    bool m_launchFeedChecked = false;
    bool m_toastActive = false;
    bool m_pumpScheduled = false;
    uint64_t m_gen = 0;
    std::shared_ptr<std::atomic<bool>> m_lifetime = std::make_shared<std::atomic<bool>>(true);

    std::deque<CreatorAlertEvent> m_pendingAlerts;
    std::deque<std::string> m_seenOrder;
    std::unordered_set<std::string> m_seenEventIds;
    std::unordered_map<int, CachedProfile> m_profileCache;
};

} // namespace paimon::creatoralerts
