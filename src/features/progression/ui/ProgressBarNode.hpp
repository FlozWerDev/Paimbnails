#pragma once

#include <Geode/Geode.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <string>

namespace paimon::progression {

// capsule bar; ticks only while a fill animation runs.
class ProgressBarNode : public cocos2d::CCNode {
public:
    using cocos2d::CCNode::init;
    static ProgressBarNode* create(float width, float height);

    void setFillColor(cocos2d::ccColor3B color);
    void setProgress(float progress);
    void animateTo(float progress, float delay, float duration);
    float progress() const { return m_shown; }

    // centred caption, created on first use.
    void setText(std::string const& text, float scale = 0.f,
        cocos2d::ccColor3B color = {255, 255, 255});

    // white capsule that fades out over the fill.
    void flash();

    void update(float dt) override;

protected:
    bool init(float width, float height);
    void apply(float progress);

    float m_width = 100.f;
    float m_height = 12.f;
    float m_pad = 2.f;
    float m_shown = 0.f;
    float m_from = 0.f;
    float m_target = 0.f;
    float m_delay = 0.f;
    float m_elapsed = 0.f;
    float m_duration = 0.f;
    bool m_ticking = false;
    geode::NineSlice* m_fill = nullptr;
    cocos2d::CCLabelBMFont* m_label = nullptr;
};

} // namespace paimon::progression
