#pragma once
#include "../../../ui/PaimonPopup.hpp"

#include "../services/PhysicsWorkspace.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/ScrollLayer.hpp>

#include <array>
#include <functional>
#include <string>

namespace paimon::editorphysics {

std::string bodyName(std::size_t index);

// per body and per object materials: what the lab sliders set for everyone, one
// captured body (and one of its objects) can override here.
class PhysicsBodyPopup : public PaimonPopup {
public:
    static PhysicsBodyPopup* create(
        std::size_t body,
        int object,
        std::function<void()> onChange
    );

private:
    bool init() override;
    void selectTab(int tab);
    void adjust(int field, int direction);
    void cycleBackend();
    void cycleNativePreset(int direction);
    void adjustNative(int field, int direction);
    void toggleNativePlayer(int player);
    void resetOverrides();
    void refreshValues();
    void refreshNativeValues();

    std::size_t m_body = 0;
    int m_object = -1;
    std::function<void()> m_onChange;
    int m_activeTab = 0;

    CCMenuItemSpriteExtra* m_tabPropsBtn = nullptr;
    CCMenuItemSpriteExtra* m_tabNativeBtn = nullptr;
    geode::ScrollLayer* m_propsScroll = nullptr;
    geode::Scrollbar* m_propsScrollbar = nullptr;
    cocos2d::CCNode* m_nativePanel = nullptr;

    cocos2d::CCLabelBMFont* m_summaryMotionLabel = nullptr;
    cocos2d::CCLabelBMFont* m_summaryBackendLabel = nullptr;

    std::array<cocos2d::CCLabelBMFont*, 10> m_valueLabels{};
    CCMenuItemSpriteExtra* m_backendBtn = nullptr;
    CCMenuItemSpriteExtra* m_presetBtn = nullptr;
    CCMenuItemSpriteExtra* m_player1Btn = nullptr;
    CCMenuItemSpriteExtra* m_player2Btn = nullptr;
    cocos2d::CCLabelBMFont* m_strengthLabel = nullptr;
    cocos2d::CCLabelBMFont* m_sensorLabel = nullptr;
};

} // namespace paimon::editorphysics
