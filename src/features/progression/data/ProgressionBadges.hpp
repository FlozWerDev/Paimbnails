#pragma once

#include "ProgressionStats.hpp"

#include <Geode/cocos/include/ccTypes.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::progression {

enum class BadgeMetric {
    Stars,
    Moons,
    Diamonds,
    SecretCoins,
    UserCoins,
    Demons,
    EasyDemons,
    MediumDemons,
    HardDemons,
    InsaneDemons,
    ExtremeDemons,
    PlatformerDemons,
    WeeklyDemons,
    GauntletDemons,
    CreatorPoints,
    MapPacks,
    DailyLevels,
    InsaneLevels,
    HarderLevels,
    GlobalRank,
    Level,
    TotalExp,
};

enum class BadgeRarity {
    Common,
    Uncommon,
    Rare,
    Epic,
    Legendary,
    Mythic,
};

struct BadgeDef {
    char const* id;
    char const* category;
    char const* name;
    char const* glyph;
    BadgeMetric metric;
    int64_t threshold;
    BadgeRarity rarity;
};

struct BadgeCategory {
    char const* id;
    char const* name;
    char const* glyph;
    cocos2d::ccColor3B color;
};

// built once per profile, evaluated against everything.
struct BadgeContext {
    PlayerStats stats;
    int level = 1;
    int64_t exp = 0;
};

BadgeContext makeContext(PlayerStats const& stats);

std::vector<BadgeDef> const& allBadges();
std::vector<BadgeCategory> const& allCategories();

// global rank counts down, everything else counts up.
bool metricIsInverted(BadgeMetric metric);
int64_t metricValue(BadgeContext const& ctx, BadgeMetric metric);

bool isUnlocked(BadgeDef const& badge, BadgeContext const& ctx);
float badgeProgress(BadgeDef const& badge, BadgeContext const& ctx);
int unlockedCount(BadgeContext const& ctx);

// every badge evaluated once; ui reads this instead of re-running the metrics.
struct BadgeState {
    BadgeDef const* def = nullptr;
    bool unlocked = false;
    float progress = 0.f;
};

struct BadgeBoard {
    std::vector<BadgeState> states; // same order as allBadges()
    int unlocked = 0;

    BadgeState const& of(BadgeDef const& badge) const;
};

BadgeBoard evaluateBadges(BadgeContext const& ctx);

// every badge on the same metric, easiest first.
std::vector<BadgeDef const*> badgeChain(BadgeDef const& badge);

cocos2d::ccColor3B rarityColor(BadgeRarity rarity);
// rarity paints the frame, the category paints the face behind the glyph.
cocos2d::ccColor3B categoryColor(std::string_view categoryId);
char const* rarityId(BadgeRarity rarity);

std::string metricLabel(BadgeMetric metric);
std::string rarityLabel(BadgeRarity rarity);
std::string categoryLabel(std::string_view categoryId);
std::string badgeRequirement(BadgeDef const& badge);
// two or three characters for the tile: "35k", "#100".
std::string badgeShortGoal(BadgeDef const& badge);
std::string badgeProgressText(BadgeDef const& badge, BadgeContext const& ctx);
// "120 more stars"; empty once unlocked.
std::string badgeRemainingText(BadgeDef const& badge, BadgeContext const& ctx);

} // namespace paimon::progression
