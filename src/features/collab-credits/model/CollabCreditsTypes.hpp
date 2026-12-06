#pragma once

#include <Geode/Geode.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace paimon::collabs {

enum class RateTier : int {
    Unrated = 0,
    Star = 1,
    Featured = 2,
    Epic = 3,
    Legendary = 4,
    Mythic = 5,
};

inline RateTier rateTierFromInt(int value) {
    if (value <= 0) return RateTier::Unrated;
    if (value >= 5) return RateTier::Mythic;
    return static_cast<RateTier>(value);
}

inline int rateTierPoints(RateTier tier) {
    return static_cast<int>(tier);
}

inline char const* rateTierName(RateTier tier, bool spanish) {
    switch (tier) {
        case RateTier::Mythic:    return "Mythic";
        case RateTier::Legendary: return "Legendary";
        case RateTier::Epic:      return "Epic";
        case RateTier::Featured:  return "Featured";
        case RateTier::Star:      return "Star Rate";
        case RateTier::Unrated:
        default:                  return spanish ? "Sin rate" : "Unrated";
    }
}

inline char const* rateTierShort(RateTier tier) {
    switch (tier) {
        case RateTier::Mythic:    return "Mythic";
        case RateTier::Legendary: return "Legend";
        case RateTier::Epic:      return "Epic";
        case RateTier::Featured:  return "Feat";
        case RateTier::Star:      return "Star";
        case RateTier::Unrated:
        default:                  return "Unrated";
    }
}

inline cocos2d::ccColor3B rateTierColor(RateTier tier) {
    switch (tier) {
        case RateTier::Mythic:    return {100, 245, 255};
        case RateTier::Legendary: return {255, 130, 245};
        case RateTier::Epic:      return {255, 145, 70};
        case RateTier::Featured:  return {255, 225, 95};
        case RateTier::Star:      return {235, 245, 155};
        case RateTier::Unrated:
        default:                  return {165, 170, 185};
    }
}

struct ResolvedGdUser {
    int accountID = 0;
    int userID = 0;
    std::string username;
};

struct CollabParticipant {
    int accountID = 0;
    std::string username;
    std::string role;
    bool isHost = false;
    int earnedPoints = 0;
    std::string addedByUsername;
    int64_t createdAt = 0;
    int64_t updatedAt = 0;
};

struct CollabLevelInfo {
    int levelID = 0;
    std::string levelName;
    int creatorAccountID = 0;
    std::string creatorName;
    int stars = 0;
    bool featured = false;
    int epicValue = 0;
    RateTier rateTier = RateTier::Unrated;
    int collabPoints = 0;
    int likes = 0;
    int downloads = 0;
    std::string difficulty;
    std::string partialDiff;
    std::string length;
    bool platformer = false;
    int participantCount = 0;
    // populated on per-user collab lists
    std::string role;
    bool isHost = false;
    int earnedPoints = 0;
    int64_t joinedAt = 0;
    int64_t createdAt = 0;
    int64_t updatedAt = 0;
};

struct CollabTierCounts {
    int unrated = 0;
    int star = 0;
    int featured = 0;
    int epic = 0;
    int legendary = 0;
    int mythic = 0;
};

struct UserCollabSummary {
    int accountID = 0;
    std::string username;
    int collabPoints = 0;
    int totalCollabs = 0;
    int nonHostCollabs = 0;
    int ratedCollabs = 0;
    CollabTierCounts tiers;
};

struct LevelCollabResponse {
    bool exists = false;
    bool canEdit = false;
    std::string editorRole; // "admin", "mod", "creator", or ""
    CollabLevelInfo level;
    std::vector<CollabParticipant> participants;
};

struct UserCollabListResponse {
    UserCollabSummary summary;
    std::string sort;
    int total = 0;
    int offset = 0;
    int limit = 50;
    bool hasMore = false;
    std::vector<CollabLevelInfo> levels;
};

} // namespace paimon::collabs
