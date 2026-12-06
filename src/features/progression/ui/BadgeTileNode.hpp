#pragma once

#include <Geode/Geode.hpp>
#include "../data/ProgressionBadges.hpp"

namespace paimon::progression {

enum BadgeTileFlags : unsigned {
    TileNone     = 0,
    TileGoal     = 1u << 0, // short goal under the glyph ("35K", "#100")
    TileProgress = 1u << 1, // thin bar under locked tiles that have started
    TileAnimated = 1u << 2, // epic+ glow breathes; off in big grids
};

// badge face: rarity sets the frame, category tints the well.
class BadgeTileNode : public cocos2d::CCNode {
public:
    using cocos2d::CCNode::init;
    static BadgeTileNode* create(BadgeState const& state, float size, unsigned flags = TileGoal);

    void playIntro(float delay);
    void playUnlock();

protected:
    bool init(BadgeState const& state, float size, unsigned flags);

    BadgeDef const* m_badge = nullptr;
    float m_size = 44.f;
    cocos2d::CCNode* m_content = nullptr;
};

char const* badgeFrame(BadgeRarity rarity);

} // namespace paimon::progression
