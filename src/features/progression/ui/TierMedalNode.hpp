#pragma once

#include <Geode/Geode.hpp>
#include "../data/ProgressionTiers.hpp"

namespace paimon::progression {

enum class MedalMode {
    Animated, // tier effects loop (hero, toast, detail)
    Static,   // same art, no loops (lists, profile chip)
    Locked,   // grey, no effects (tier road ahead of the player)
};

// tier medal: rim tinted by the tier, recessed face, gloss and level number.
class TierMedalNode : public cocos2d::CCNode {
public:
    using cocos2d::CCNode::init;
    static TierMedalNode* create(int level, float size, MedalMode mode = MedalMode::Animated);

    void setLevel(int level);
    // ring around the medal; negative hides it.
    void setProgress(float progress);
    void playIntro(float delay);
    void playLevelUp();

protected:
    bool init(int level, float size, MedalMode mode);
    void rebuild();
    void buildEffects(Tier const& tier);
    void updateRing(Tier const& tier);
    void startIdle();

    int m_level = 1;
    float m_size = 40.f;
    float m_progress = -1.f;
    MedalMode m_mode = MedalMode::Animated;
    cocos2d::CCNode* m_content = nullptr;
    cocos2d::CCNode* m_ring = nullptr;
    cocos2d::CCProgressTimer* m_ringFill = nullptr;
};

char const* medalFrame(TierFrame frame);

} // namespace paimon::progression
