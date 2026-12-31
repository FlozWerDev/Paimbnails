#pragma once

#include <Geode/Geode.hpp>
#include "SafeNodeHandle.hpp"

// loading overlay: gd circle + paimon mascot, status text, fun facts.
// falls back to loadingspinner under texture packs.
class PaimonLoadingOverlay : public cocos2d::CCLayerColor {
protected:
    paimon::SafeNodeHandle<cocos2d::CCNode> m_badge;          // ring + mascot cluster
    paimon::SafeNodeHandle<cocos2d::CCSprite> m_ring;
    paimon::SafeNodeHandle<geode::LoadingSpinner> m_spinner;  // fallback only
    paimon::SafeNodeHandle<cocos2d::CCLabelBMFont> m_statusLabel;
    paimon::SafeNodeHandle<cocos2d::CCLabelBMFont> m_funFactLabel;

    std::string m_baseText;      // status text without the animated dots
    float m_spinnerSize = 40.f;
    float m_centerX = 0.f;       // layout anchors set in showat()
    float m_statusY = 0.f;
    int m_dotCount = 0;
    bool m_dismissed = false;

    using cocos2d::CCLayerColor::init;
    bool init(std::string const& statusText, float spinnerSize);
    void showAt(cocos2d::CCNode* parent, cocos2d::CCPoint const& position, cocos2d::CCSize const& size, int zOrder);
    void positionStatusLabel();
    void updateDots(float);
    void swapFunFact(float);
    void pickNewFact();
    void startPulse();

public:
    static PaimonLoadingOverlay* create(
        std::string const& statusText = "Loading...",
        float spinnerSize = 40.f
    );

    void show(cocos2d::CCNode* parent, int zOrder = 200);
    void showLocal(cocos2d::CCNode* parent, int zOrder = 200);
    void dismiss();
    void updateText(std::string const& text);

    void registerWithTouchDispatcher() override;
    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
};
