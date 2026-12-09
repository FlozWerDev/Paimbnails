#pragma once

#include "../SnowConfig.hpp"
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/binding/Slider.hpp>
#include <array>

namespace paimon::snow {

class SnowConfigPopup final : public PaimonPopup {
public:
    static SnowConfigPopup* create();

protected:
    bool init() override;
    void update(float dt) override;
    void cleanup() override;

private:
    SnowConfig m_work{};

    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statsLabel = nullptr;
    CCMenuItemToggler* m_enableToggle = nullptr;

    std::array<CCMenuItemSpriteExtra*, 4> m_presetBtns{};
    std::array<CCMenuItemSpriteExtra*, 3> m_themeBtns{};

    Slider* m_densitySlider = nullptr;
    Slider* m_windSlider = nullptr;
    Slider* m_accumSlider = nullptr;
    Slider* m_brushSlider = nullptr;

    cocos2d::CCLabelBMFont* m_densityVal = nullptr;
    cocos2d::CCLabelBMFont* m_windVal = nullptr;
    cocos2d::CCLabelBMFont* m_accumVal = nullptr;
    cocos2d::CCLabelBMFont* m_brushVal = nullptr;

    CCMenuItemToggler* m_assetsToggle = nullptr;
    CCMenuItemToggler* m_sparklesToggle = nullptr;
    CCMenuItemToggler* m_mainMenuToggle = nullptr;

    void onToggleEnabled(cocos2d::CCObject*);
    void onSelectPreset(int preset);
    void onSelectTheme(int theme);
    void onDensityChanged(cocos2d::CCObject*);
    void onWindChanged(cocos2d::CCObject*);
    void onAccumChanged(cocos2d::CCObject*);
    void onBrushChanged(cocos2d::CCObject*);
    void onToggleAssets(cocos2d::CCObject*);
    void onToggleSparkles(cocos2d::CCObject*);
    void onToggleMainMenuOnly(cocos2d::CCObject*);
    void onBrushAll();
    void onReset();

    void applyAndSync(bool markCustomPreset);
    void refreshUI();
    void refreshStats();
};

} // namespace paimon::snow
