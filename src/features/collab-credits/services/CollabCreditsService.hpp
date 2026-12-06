#pragma once

#include "../model/CollabCreditsTypes.hpp"

#include <Geode/Geode.hpp>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

class GJGameLevel;

namespace paimon::collabs {

class CollabCreditsService {
public:
    using SummaryCallback = geode::CopyableFunction<void(bool ok, UserCollabSummary const& summary, std::string const& error)>;
    using UserLevelsCallback = geode::CopyableFunction<void(bool ok, UserCollabListResponse const& data, std::string const& error)>;
    using LevelCallback = geode::CopyableFunction<void(bool ok, LevelCollabResponse const& data, std::string const& error)>;
    using GdUserLookupCallback = geode::CopyableFunction<void(bool ok, ResolvedGdUser const& user, std::string const& error)>;
    using GdLevelLookupCallback = geode::CopyableFunction<void(bool ok, CollabLevelInfo const& level, std::string const& error)>;
    using GdLookupToken = std::uint64_t;

    static CollabCreditsService& get();
    static CollabLevelInfo extractLevelMeta(GJGameLevel* level);

    std::optional<UserCollabSummary> peekUserSummary(int accountID) const;
    std::optional<LevelCollabResponse> peekLevelCollabs(int levelID) const;

    void invalidateUser(int accountID);
    void invalidateLevel(int levelID);
    void invalidateAll();

    GdLookupToken lookupUserInGD(std::string const& username, GdUserLookupCallback callback);
    GdLookupToken lookupLevelInGD(int levelID, GdLevelLookupCallback callback, bool bypassCache = false);
    void cancelGdLookup(GdLookupToken token);

    void fetchUserSummary(int accountID, SummaryCallback callback, bool force = false);
    void fetchUserLevels(
        int accountID,
        std::string const& sort,
        std::string const& tier,
        std::string const& query,
        bool includeHost,
        int offset,
        int limit,
        UserLevelsCallback callback
    );
    void fetchLevelCollabs(int levelID, LevelCallback callback, bool force = false, int creatorAccountID = 0);

    void addParticipant(
        int levelID,
        int participantAccountID,
        std::string const& participantUsername,
        std::string const& role,
        std::optional<CollabLevelInfo> const& levelMeta,
        LevelCallback callback
    );
    void removeParticipant(
        int levelID,
        int targetAccountID,
        std::string const& targetUsername,
        std::optional<CollabLevelInfo> const& levelMeta,
        LevelCallback callback
    );
    void refreshLevelMeta(
        int levelID,
        std::optional<CollabLevelInfo> const& levelMeta,
        LevelCallback callback
    );

private:
    CollabCreditsService() = default;

    struct CachedSummary {
        UserCollabSummary value;
        std::chrono::steady_clock::time_point fetched;
    };
    struct CachedLevel {
        LevelCollabResponse value;
        std::chrono::steady_clock::time_point fetched;
    };

    std::unordered_map<int, CachedSummary> m_summaryCache;
    std::unordered_map<int, CachedLevel> m_levelCache;
};

} // namespace paimon::collabs
