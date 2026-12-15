#include "AchievementCrypto.hpp"

#include "../../../utils/HmacSha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace paimon::achievements {

namespace {

std::string bytesToHexLower(std::span<std::uint8_t const> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(bytes.size() * 2);
    for (size_t i = 0; i < bytes.size(); ++i) {
        uint8_t const b = bytes[i];
        out[i * 2] = kHex[(b >> 4) & 0x0F];
        out[i * 2 + 1] = kHex[b & 0x0F];
    }
    return out;
}

std::span<std::uint8_t const> asBytes(std::string_view s) {
    return {reinterpret_cast<std::uint8_t const*>(s.data()), s.size()};
}

void appendInt(std::string& out, int64_t value) {
    out.push_back(':');
    out += std::to_string(value);
}

void appendUInt(std::string& out, uint64_t value) {
    out.push_back(':');
    out += std::to_string(value);
}

void appendStr(std::string& out, std::string_view value) {
    out.push_back(':');
    out.append(value.data(), value.size());
}

} // namespace

int expectedSnowmanSpawnXRatioBps(uint32_t serverSeed) {
    return 3000 + static_cast<int>(serverSeed % 4801u);
}

float expectedSnowmanSpawnXRatio(uint32_t serverSeed) {
    return static_cast<float>(expectedSnowmanSpawnXRatioBps(serverSeed)) / 10000.f;
}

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
) {
    if (!std::isfinite(viewportW) || !std::isfinite(groundY) || !std::isfinite(spawnX) ||
        !std::isfinite(intactSeconds) || !std::isfinite(cubeX) || !std::isfinite(cubeY) ||
        !std::isfinite(cubeVx) || !std::isfinite(cubeVy)) {
        return std::nullopt;
    }

    SnowSnowQuantizedTelemetry t;
    t.viewportW10 = static_cast<int64_t>(std::llround(static_cast<double>(viewportW) * 10.0));
    t.groundY10 = static_cast<int64_t>(std::llround(static_cast<double>(groundY) * 10.0));
    t.spawnX10 = static_cast<int64_t>(std::llround(static_cast<double>(spawnX) * 10.0));
    t.intactMs = static_cast<int64_t>(std::llround(static_cast<double>(intactSeconds) * 1000.0));
    t.cubeX10 = static_cast<int64_t>(std::llround(static_cast<double>(cubeX) * 10.0));
    t.cubeY10 = static_cast<int64_t>(std::llround(static_cast<double>(cubeY) * 10.0));
    t.cubeVx10 = static_cast<int64_t>(std::llround(static_cast<double>(cubeVx) * 10.0));
    t.cubeVy10 = static_cast<int64_t>(std::llround(static_cast<double>(cubeVy) * 10.0));
    t.pieceCount = pieceCount;
    t.puffCount = puffCount;

    if (t.viewportW10 < 800 || t.viewportW10 > 100000) return std::nullopt;
    if (t.groundY10 < -2000 || t.groundY10 > 40000) return std::nullopt;
    if (t.spawnX10 < 0 || t.spawnX10 > t.viewportW10) return std::nullopt;
    if (t.intactMs < 80 || t.intactMs > 600000) return std::nullopt;
    if (t.cubeX10 < -5000 || t.cubeX10 > t.viewportW10 + 5000) return std::nullopt;
    if (t.cubeY10 < -5000 || t.cubeY10 > 50000) return std::nullopt;
    if (std::abs(t.cubeVx10) > 25000 || std::abs(t.cubeVy10) > 25000) return std::nullopt;
    if (t.pieceCount != 8 || t.puffCount < 40 || t.puffCount > 96) return std::nullopt;

    double const qGroundY = static_cast<double>(t.groundY10) / 10.0;
    double const qSpawnX = static_cast<double>(t.spawnX10) / 10.0;
    double const qCubeX = static_cast<double>(t.cubeX10) / 10.0;
    double const qCubeY = static_cast<double>(t.cubeY10) / 10.0;
    bool const hitX = (qCubeX + 14.5 >= qSpawnX - 16.0) && (qCubeX - 14.5 <= qSpawnX + 16.0);
    bool const hitY = (qCubeY - 14.5 <= qGroundY + 42.0) && (qCubeY + 14.5 >= qGroundY);
    if (!hitX || !hitY) return std::nullopt;

    return t;
}

std::string buildSnowSnowProofCanonical(
    std::string_view challengeId,
    std::string_view nonce,
    int accountID,
    std::string_view achievementId,
    uint32_t serverSeed,
    SnowSnowQuantizedTelemetry const& t
) {
    std::string out;
    out.reserve(160);
    out += "paimon-ach-proof-v1";
    appendStr(out, challengeId);
    appendStr(out, nonce);
    appendInt(out, accountID);
    appendStr(out, achievementId);
    appendUInt(out, serverSeed);
    appendInt(out, t.viewportW10);
    appendInt(out, t.groundY10);
    appendInt(out, t.spawnX10);
    appendInt(out, t.intactMs);
    appendInt(out, t.cubeX10);
    appendInt(out, t.cubeY10);
    appendInt(out, t.cubeVx10);
    appendInt(out, t.cubeVy10);
    appendInt(out, t.pieceCount);
    appendInt(out, t.puffCount);
    return out;
}

std::string buildJoinDiscordProofCanonical(
    std::string_view challengeId,
    std::string_view nonce,
    int accountID,
    uint32_t serverSeed,
    std::string_view inviteCode,
    std::string_view source
) {
    std::string out;
    out.reserve(128);
    out += "paimon-ach-proof-v1";
    appendStr(out, challengeId);
    appendStr(out, nonce);
    appendInt(out, accountID);
    appendStr(out, "join_discord");
    appendUInt(out, serverSeed);
    appendStr(out, inviteCode);
    appendStr(out, source);
    return out;
}

std::string buildFollowCreatorProofCanonical(
    std::string_view challengeId,
    std::string_view nonce,
    int accountID,
    uint32_t serverSeed,
    int targetAccountID,
    int targetUserID,
    std::string_view trigger
) {
    std::string out;
    out.reserve(128);
    out += "paimon-ach-proof-v1";
    appendStr(out, challengeId);
    appendStr(out, nonce);
    appendInt(out, accountID);
    appendStr(out, "follow_flozwer");
    appendUInt(out, serverSeed);
    appendInt(out, targetAccountID);
    appendInt(out, targetUserID);
    appendStr(out, trigger);
    return out;
}

std::string buildEventProofCanonical(
    std::string_view challengeId,
    std::string_view nonce,
    int accountID,
    std::string_view achievementId,
    uint32_t serverSeed,
    std::string_view action,
    std::string_view detail
) {
    std::string out;
    out.reserve(144);
    out += "paimon-ach-proof-v1";
    appendStr(out, challengeId);
    appendStr(out, nonce);
    appendInt(out, accountID);
    appendStr(out, achievementId);
    appendUInt(out, serverSeed);
    appendStr(out, action);
    appendStr(out, detail);
    return out;
}

std::string computeProofDigestHex(std::string_view canonical) {
    std::array<std::uint8_t, 32> digest{};
    paimon::crypto::sha256(asBytes(canonical), digest.data());
    return bytesToHexLower(digest);
}

bool hasLeadingZeroBits(uint8_t const hash[32], int bits) {
    if (!hash || bits <= 0) return true;
    int const fullBytes = bits / 8;
    int const remBits = bits % 8;
    if (fullBytes > 32) return false;
    for (int i = 0; i < fullBytes; ++i) {
        if (hash[i] != 0) return false;
    }
    if (remBits > 0) {
        if (fullBytes >= 32) return false;
        uint8_t const mask = static_cast<uint8_t>((0xFFu << (8 - remBits)) & 0xFFu);
        if ((hash[fullBytes] & mask) != 0) return false;
    }
    return true;
}

std::optional<uint32_t> solveProofOfWork(
    std::string_view challengeId,
    std::string_view nonce,
    std::string_view proofDigestHex,
    int powBits,
    uint32_t maxIterations
) {
    int const bits = std::clamp(powBits, 0, 22);
    std::string prefix;
    prefix.reserve(32 + challengeId.size() + nonce.size() + proofDigestHex.size());
    prefix += "paimon-ach-pow-v1:";
    prefix.append(challengeId.data(), challengeId.size());
    prefix.push_back(':');
    prefix.append(nonce.data(), nonce.size());
    prefix.push_back(':');
    prefix.append(proofDigestHex.data(), proofDigestHex.size());
    prefix.push_back(':');

    std::string candidate;
    candidate.reserve(prefix.size() + 16);
    std::array<std::uint8_t, 32> digest{};
    for (uint32_t i = 0; i < maxIterations; ++i) {
        candidate.assign(prefix);
        candidate += std::to_string(i);
        paimon::crypto::sha256(asBytes(candidate), digest.data());
        if (hasLeadingZeroBits(digest.data(), bits)) {
            return i;
        }
    }
    return std::nullopt;
}

std::string computeClientAttestationMacHex(
    std::string_view apiKey,
    std::string_view challengeId,
    std::string_view nonce,
    int accountID,
    std::string_view achievementId,
    std::string_view proofDigestHex,
    uint32_t powNonce
) {
    std::string keyMaterial;
    keyMaterial.reserve(32 + apiKey.size() + kAchievementAttestSalt.size());
    keyMaterial += "paimon-ach-attest-key-v1:";
    keyMaterial.append(apiKey.data(), apiKey.size());
    keyMaterial.push_back(':');
    keyMaterial.append(kAchievementAttestSalt.data(), kAchievementAttestSalt.size());

    std::array<std::uint8_t, 32> hmacKey{};
    paimon::crypto::sha256(asBytes(keyMaterial), hmacKey.data());

    std::string msg;
    msg.reserve(128 + challengeId.size() + nonce.size() + achievementId.size() + proofDigestHex.size());
    msg += "paimon-ach-mac-v1";
    appendStr(msg, challengeId);
    appendStr(msg, nonce);
    appendInt(msg, accountID);
    appendStr(msg, achievementId);
    appendStr(msg, proofDigestHex);
    appendUInt(msg, powNonce);

    std::array<std::uint8_t, 32> mac{};
    paimon::crypto::hmacSha256(hmacKey, asBytes(msg), mac.data());
    return bytesToHexLower(mac);
}

} // namespace paimon::achievements
