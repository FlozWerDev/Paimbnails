#pragma once

#include <Geode/Geode.hpp>
#include "../data/ProgressionTiers.hpp"
#include <cstdint>
#include <functional>
#include <vector>

namespace paimon::progression {

class ProgressBarNode;

// level bar: a gain that crosses levels plays one segment per level,
// so the fill wraps instead of snapping back.
class XPBarNode : public cocos2d::CCNode {
public:
    using cocos2d::CCNode::init;
    static XPBarNode* create(float width, float height);

    void setTier(Tier const& tier);
    void setExp(int64_t exp);
    void animateTo(int64_t exp, float duration);
    // fires the moment the fill crosses into a new level.
    void setLevelUpCallback(std::function<void(int)> callback);

    void update(float dt) override;

protected:
    struct Segment {
        int64_t from = 0;
        int64_t to = 0;
        float duration = 0.f;
    };

    bool init(float width, float height);
    void apply(int64_t exp, int level);
    void stopTicking();

    float m_height = 12.f;
    int64_t m_exp = 0;
    std::vector<Segment> m_queue;
    size_t m_segment = 0;
    float m_segmentTime = 0.f;
    bool m_ticking = false;
    ProgressBarNode* m_bar = nullptr;
    std::function<void(int)> m_onLevelUp;
};

} // namespace paimon::progression
