#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace paimon::achievements {

struct AchievementWindowInfo {
    std::string kind = "always";
    bool isOpen = false;
    int startMonth = 0;
    int startDay = 0;
    int endMonth = 0;
    int endDay = 0;
    int64_t currentWindowStartMs = 0;
    int64_t currentWindowEndMs = 0;
    int64_t nextWindowStartMs = 0;
};

struct AchievementEntry {
    std::string id;
    int order = 0;
    std::string category;
    std::string rarity;
    int points = 0;
    std::string icon;
    std::string titleEs;
    std::string titleEn;
    std::string descEs;
    std::string descEn;
    std::string hintEs;
    std::string hintEn;
    std::string verificationMode;
    bool secret = false;
    AchievementWindowInfo window{};
    int globalUnlockCount = 0;
    bool unlocked = false;
    int64_t unlockedAt = 0;
    int earnedYear = 0;
};

struct UserAchievementsData {
    int accountID = 0;
    std::string username;
    int64_t serverTimeMs = 0;
    int unlockedCount = 0;
    int totalCount = 0;
    int points = 0;
    int totalPoints = 0;
    std::vector<AchievementEntry> achievements;
};

struct UserAchievementsSummary {
    int accountID = 0;
    int unlockedCount = 0;
    int totalCount = 0;
    int points = 0;
    int totalPoints = 0;
};

struct AchievementChallengeLease {
    std::string achievementId;
    int accountID = 0;
    std::string challengeId;
    std::string challengeToken;
    std::string nonce;
    uint32_t serverSeed = 0;
    int powBits = 14;
    int minDwellMs = 2500;
    int64_t serverIssuedAt = 0;
    int64_t serverExpiresAt = 0;
    std::chrono::steady_clock::time_point localIssuedAt{};
    std::chrono::steady_clock::time_point localExpiresAt{};
};

struct SnowSnowQuantizedTelemetry {
    int64_t viewportW10 = 0;
    int64_t groundY10 = 0;
    int64_t spawnX10 = 0;
    int64_t intactMs = 0;
    int64_t cubeX10 = 0;
    int64_t cubeY10 = 0;
    int64_t cubeVx10 = 0;
    int64_t cubeVy10 = 0;
    int pieceCount = 0;
    int puffCount = 0;
};

struct AchievementClaimResult {
    bool ok = false;
    bool unlocked = false;
    bool alreadyUnlocked = false;
    std::string achievementId;
    int64_t unlockedAt = 0;
    int earnedYear = 0;
    std::string receipt;
    std::string errorCode;
    std::string error;
};

} // namespace paimon::achievements
