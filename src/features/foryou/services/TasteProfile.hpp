#pragma once

#include "ForYouMath.hpp"

#include <Geode/Geode.hpp>
#include <matjson.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace paimon::foryou {

struct LevelInteraction {
    int playCount = 0;
    float playSeconds = 0.f;
    int attempts = 0;
    int bestPercent = 0;
    bool completed = false;

    // +1 liked, -1 disliked, 0 untouched.
    int vote = 0;
    bool favoriteLevel = false;
    // 1..5; 0 means unrated.
    int thumbnailRating = 0;
    bool dismissed = false;

    int difficulty = 0;        // 0 or 10..60.
    int demonDifficulty = 0;   // 0 = n/a, 1..5 (Easy..Extreme).
    bool autoLevel = false;
    int stars = 0;
    int length = 0;            // 0..4.
    bool platformer = false;
    bool featured = false;
    int epicTier = 0;          // 0 none, 1 epic, 2 legendary, 3 mythic.
    int songID = 0;
    int creatorID = 0;         // GD accountID.
    int creatorUserID = 0;     // GD userID (needed for UsersLevels search).

    int64_t lastSeen = 0;
    std::vector<std::string> tags;
};

struct SeedPreferences {
    bool seeded = false;
    int difficulty = 30;
    float platformerRatio = 0.f;
    int length = 5;
    int minRatingTier = 0;     // 0=StarRated, 1=Featured, 2=Epic, 3=Legendary, 4=Mythic.
    int demonDifficulty = 0;   // 0=any, 1..5=Easy..Extreme.
};

struct TasteSnapshot {
    // signed affinity, roughly [-1, 1].
    std::unordered_map<std::string, float> tagAffinity;
    // strongest first; negatives drive exclusion.
    std::vector<std::string> topTags;
    std::vector<std::string> avoidedTags;

    std::unordered_map<int, float> creatorAffinity;
    std::unordered_map<int, float> songAffinity;
    std::vector<int> topCreators;
    std::vector<int> topSongs;
    std::vector<int> topPositiveLevels;

    std::array<float, kDifficultyBuckets> difficultyHistogram{};
    std::array<float, kLengthBuckets> lengthHistogram{};
    std::array<float, 6> demonHistogram{};   // index 0 unused.

    float starRatedRatio = 0.f;
    float featuredRatio = 0.f;
    float epicRatio = 0.f;
    float legendaryRatio = 0.f;
    float mythicRatio = 0.f;
    float platformerRatio = 0.f;

    int preferredDifficulty = 0;       // histogram mode, gd units (0 or 10..60).
    int secondaryDifficulty = 0;     // second strongest bucket if >= 0.18 mass, else 0.
    int preferredLength = 5;           // 5 = no preference / platformer.
    int preferredDemonDifficulty = 0;  // 0 = any, 1..5 = Easy..Extreme.
    int explicitMinRatingTier = -1;    // 0..4 when seeded, -1 otherwise.

    // meaningful interaction count used for confidence.
    int signalCount = 0;
    int likeCount = 0;
    int dislikeCount = 0;
    int taggedSignalCount = 0;

    std::unordered_set<int> favoriteCreators;
    std::unordered_set<int> followedCreators;
    std::unordered_set<int> favoriteLevels;
    std::unordered_map<int, int> creatorAccountToUserID;

    // manual choices outrank inferred history; values are +1/-1.
    std::unordered_map<std::string, int> pinnedTags;
};

class TasteProfile {
public:
    static TasteProfile& get();
    static bool isInitialized();

    void onLevelEnter(GJGameLevel* level);
    void onLevelExit(GJGameLevel* level);
    void onLevelComplete(GJGameLevel* level);
    void onLevelVote(int levelID, bool liked);
    void onThumbnailRated(int levelID, int stars);
    void onTagsResolved(int levelID, std::vector<std::string> const& tags);
    void onLevelDismissed(int levelID);
    void onLevelDismissed(GJGameLevel* level, std::vector<std::string> const& tags = {});

    void onFavoriteCreator(int creatorID, int userID = 0);
    void onUnfavoriteCreator(int creatorID);
    void onFavoriteLevel(int levelID);
    void onFavoriteLevel(GJGameLevel* level);
    void onUnfavoriteLevel(int levelID);
    bool isCreatorFavorited(int creatorID) const;
    bool isLevelFavorited(int levelID) const;

    // +1 love, -1 avoid, 0 clear.
    void setPinnedTag(std::string const& tag, int vote);
    int pinnedTagVote(std::string const& tag) const;
    std::pair<int, int> pinnedTagCounts() const; // {loved, avoided}
    void clearPinnedTags();

    void seedPreferences(int difficulty, float platformerRatio, int length,
                         bool starRated, bool featured, bool epic, int demonDifficulty,
                         int minRatingTier = -1);
    SeedPreferences currentPreferences() const;

    // Must run on main thread; idempotently imports GD saved/completed/liked levels and followed creators.
    void syncFromGameHistory();

    TasteSnapshot snapshot() const;
    bool isWarm() const;
    bool isKnownLevel(int levelID) const;
    bool isAlreadyPlayedInGD(int levelID) const;
    // best positive level for similarity, or 0.
    int favouriteLevelIDForSimilarity() const;
    std::unordered_set<int> knownLevelIDs() const;
    std::vector<int> untaggedTopLevelIDs(size_t maxCount) const;

    void load();
    void save();

private:
    TasteProfile();

    // events mark the snapshot stale; reads rebuild it off the event path.
    void rebuildLocked() const;
    void ensureSnapshotLocked() const;
    void populateMetadataLocked(LevelInteraction& rec, GJGameLevel* level);
    void backfillLevelAndTags(int levelID, bool fetchTagsIfEmpty);
    // blend onboarding priors smoothly using Bayesian pseudo-counts.
    void applySeedLocked(TasteSnapshot& snapshot, float& qualityWeight,
                         float& ratedWeight, float& featuredWeight,
                         float& epicWeight, float& legendaryWeight,
                         float& mythicWeight, float& platformerWeight) const;
    float interactionWeightLocked(LevelInteraction const& rec) const;

    matjson::Value toJson(LevelInteraction const& rec) const;
    LevelInteraction fromJson(matjson::Value const& value, bool migrateV3) const;
    // migrate v2 liked values and missing dismissals.
    LevelInteraction fromLegacyJson(matjson::Value const& value) const;

    std::filesystem::path profilePath() const;

    std::unordered_map<int, LevelInteraction> m_levels;
    mutable TasteSnapshot m_snapshot;
    mutable bool m_snapshotStale = true;

    std::unordered_set<int> m_favoriteCreators;
    std::unordered_set<int> m_followedCreators;
    std::unordered_set<int> m_favoriteLevels;
    std::unordered_set<int> m_gdPlayedIDs;
    std::unordered_map<int, int> m_creatorAccountToUserID;
    std::unordered_map<std::string, int> m_pinnedTags;

    // preserve seed values so reloads do not drift.
    bool m_seeded = false;
    int m_seedDifficulty = 30;
    float m_seedPlatformerRatio = 0.f;
    int m_seedLength = 5;
    bool m_seedStarRated = true;
    bool m_seedFeatured = false;
    bool m_seedEpic = false;
    int m_seedDemonDifficulty = 0;
    int m_seedMinRatingTier = 0;
    int64_t m_seedUpdatedAt = 0;

    bool m_dirty = false;

    int m_activeSessionLevelID = 0;
    std::chrono::steady_clock::time_point m_sessionStart;

    mutable std::mutex m_mutex;
};

} // namespace paimon::foryou
