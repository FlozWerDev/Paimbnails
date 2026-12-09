#pragma once
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/Geode.hpp>

#include "../services/DynamicSongConfig.hpp"

namespace paimon::dynsong {

class DynamicSongPopup : public PaimonPopup {
public:
    static DynamicSongPopup* create();

protected:
    bool init() override;
    void update(float dt) override;
    bool scrollWheel(float x, float y) override;
    void onExit() override;

    void rebuild();
    void scheduleRebuild();
    void persist();

    // runs the dive and the surface back to back on whatever is playing, so
    // the sliders can be judged by ear instead of by number.
    void previewDive();
    void previewSurface(float dt);
    void toggleHoldFilter(bool hold);
    void syncRandomWindowControls();

    cocos2d::CCNode* makeStatusRow(float width);
    void refreshStatus();

private:
    DynamicSongConfig m_cfg{};
    int m_tab = 0; // 0 = basic, 1 = dive, 2 = advanced

    geode::ScrollLayer* m_scroll = nullptr;
    float m_scrollTargetY = 0.f;
    bool m_scrollTargetSet = false;

    cocos2d::CCLabelBMFont* m_statusMain = nullptr;
    cocos2d::CCLabelBMFont* m_statusSub = nullptr;
    float m_statusSubWidth = 360.f;

    Slider* m_randomMinSlider = nullptr;
    cocos2d::CCLabelBMFont* m_randomMinLabel = nullptr;
    Slider* m_randomMaxSlider = nullptr;
    cocos2d::CCLabelBMFont* m_randomMaxLabel = nullptr;
    CCMenuItemToggler* m_holdFilterToggle = nullptr;

    float m_uiClock = 0.f;
    float m_lastStatusRefresh = -1.f;
    bool m_previewing = false;
    bool m_holdingFilter = false;
};

} // namespace paimon::dynsong
