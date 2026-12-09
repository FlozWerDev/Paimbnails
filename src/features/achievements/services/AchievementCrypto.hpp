#pragma once

#include "../model/AchievementTypes.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace paimon::achievements {

inline constexpr std::string_view kAchievementAttestSalt = "paimbnails-ach-2026-v1-9f3a7c1e5b8d2046";

int expectedSnowmanSpawnXRatioBps(uint32_t serverSeed);
float expectedSnowmanSpawnXRatio(uint32_t serverSeed);

std::optional<SnowSnowQuantizedTelemetry> quantizeSnowSnowTelemetry(
    float viewportW,
    float groundY,
    float spawnX,
    float intactSeconds,
    float cubeX,
    float cubeY,
    float cubeVx,
    float cubeVy,
    int pieceCount,
    int puffCount
);

std::string buildSnowSnowProofCanonical(
    std::string_view challengeId,
    std::string_view nonce,
    int accountID,
    std::string_view achievementId,
    uint32_t serverSeed,
    SnowSnowQuantizedTelemetry const& t
);

std::string computeProofDigestHex(std::string_view canonical);

bool hasLeadingZeroBits(uint8_t const hash[32], int bits);

std::optional<uint32_t> solveProofOfWork(
    std::string_view challengeId,
    std::string_view nonce,
    std::string_view proofDigestHex,
    int powBits,
    uint32_t maxIterations = 10000000u
);

std::string computeClientAttestationMacHex(
    std::string_view apiKey,
    std::string_view challengeId,
    std::string_view nonce,
    int accountID,
    std::string_view achievementId,
    std::string_view proofDigestHex,
    uint32_t powNonce
);

} // namespace paimon::achievements
