#pragma once

#include "../model/AchievementTypes.hpp"
#include "../../snow/SnowmanSimulation.hpp"

#include <Geode/Geode.hpp>
#include <chrono>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace paimon::achievements {

class AchievementService {
public:
    using CatalogCallback = geode::CopyableFunction<void(bool ok, std::vector<AchievementEntry> const& items, int64_t serverTimeMs, std::string const& error)>;
    using UserAchievementsCallback = geode::CopyableFunction<void(bool ok, UserAchievementsData const& data, std::string const& error)>;
    using UserSummaryCallback = geode::CopyableFunction<void(bool ok, UserAchievementsSummary const& summary, std::string const& error)>;

    static AchievementService& get();

    void preloadCatalog();

    void fetchCatalog(CatalogCallback cb, bool forceRefresh = false);
    void fetchUserAchievements(int accountID, UserAchievementsCallback cb, bool forceRefresh = false);
    void fetchUserSummary(int accountID, UserSummaryCallback cb, bool forceRefresh = false);

    std::optional<UserAchievementsSummary> peekUserSummary(int accountID) const;
    void invalidateUser(int accountID);
    void invalidateAll();

    // Challenge lease for natural menu snowman shatter ("snow_snow")
    void ensureSnowmanLease();
    std::optional<AchievementChallengeLease> peekSnowmanLease() const;
    void onSnowmanShattered(paimon::snow::SnowmanShatterEvent const& ev, std::string const& boundChallengeId);

private:
    AchievementService() = default;

    struct CachedCatalog {
        std::vector<AchievementEntry> items;
        int64_t serverTimeMs = 0;
        std::chrono::steady_clock::time_point fetchedAt{};
    };

    struct CachedUserData {
        UserAchievementsData data;
        std::chrono::steady_clock::time_point fetchedAt{};
    };

    struct CachedUserSummary {
        UserAchievementsSummary summary;
        std::chrono::steady_clock::time_point fetchedAt{};
    };

    std::optional<CachedCatalog> m_catalogCache;
    std::unordered_map<int, CachedUserData> m_userCache;
    std::unordered_map<int, CachedUserSummary> m_summaryCache;

    std::optional<AchievementChallengeLease> m_snowLease;
    bool m_leaseInFlight = false;
    bool m_claimInFlight = false;
    bool m_snowUnlockedKnown = false;
    bool m_snowRevokedKnown = false;
    bool m_snowWindowKnownClosed = false;
    std::chrono::steady_clock::time_point m_lastCatalogCheckAt{};
    std::chrono::steady_clock::time_point m_lastChallengeAttemptAt{};
    std::chrono::steady_clock::time_point m_lastGuestHintAt{};
    std::chrono::steady_clock::time_point m_lastClosedHintAt{};

    void requestSnowSnowChallenge();
    void submitClaimWithProof(
        AchievementChallengeLease lease,
        SnowSnowQuantizedTelemetry telemetry,
        std::string proofDigest,
        uint32_t powNonce,
        std::string clientMac
    );
    void trimUserCaches();
};

} // namespace paimon::achievements
