#pragma once

#include <Geode/cocos/cocoa/CCGeometry.h>
#include <Geode/cocos/include/ccTypes.h>
#include <array>
#include <cstdint>

namespace paimon::progression {

inline constexpr int kMaxLevel = 200;
inline constexpr int kLevelsPerTier = 10;
inline constexpr int kTierCount = kMaxLevel / kLevelsPerTier;

// silhouette alone reads as progress from across the screen.
enum class TierFrame {
    Pill,
    Shield,
    Hexagon,
    Star,
    Crown,
};

enum TierEffect : uint32_t {
    TierEffectNone   = 0,
    TierEffectGlow   = 1u << 0,
    TierEffectSweep  = 1u << 1,
    TierEffectPulse  = 1u << 2,
    TierEffectSparks = 1u << 3,
    TierEffectOrbit  = 1u << 4,
};

struct Tier {
    char const* id;
    char const* name;
    int index;
    cocos2d::ccColor3B base;
    cocos2d::ccColor3B accent;
    TierFrame frame;
    uint32_t effects;
};

// curve: 50(l-1)^2 + 150(l-1). maxed accounts land ~150, l200 stays out of reach.
int64_t expForLevel(int level);
int levelForExp(int64_t exp);

// span and offset of exp inside its own level.
int64_t expSpanOfLevel(int level);
int64_t expIntoLevel(int64_t exp);
float levelProgress(int64_t exp);

std::array<Tier, kTierCount> const& allTiers();
Tier const& tierAt(int index);
Tier const& tierForLevel(int level);
int tierIndexForLevel(int level);

// first level of the next tier, or kmaxlevel.
int nextTierLevel(int index);

// inclusive level range covered by a tier.
int tierFirstLevel(int index);
int tierLastLevel(int index);

} // namespace paimon::progression
