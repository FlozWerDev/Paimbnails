#pragma once

#include "LevelInfoMenuScrollMath.hpp"
#include <Geode/Geode.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>
#include <cstdint>
#include <vector>

namespace paimon::levelinfo_scroll {

class SideMenuScrollLayout;

class LevelInfoSideMenuScroller : public cocos2d::CCLayer {
public:
    ~LevelInfoSideMenuScroller() override;

    static LevelInfoSideMenuScroller* attach(
        LevelInfoLayer* owner,
        cocos2d::CCMenu* menu,
        bool isLeftSide
    );

    void refreshNow();
    void onMenuLayoutApplied(cocos2d::CCNode* appliedTo);

    bool scrollWheel(float y, float x) override;
    void update(float dt) override;
    void onExit() override;
    void cleanup() override;

private:
    struct TrackedItem {
        geode::Ref<cocos2d::CCMenuItem> item;
        geode::Ref<cocos2d::CCMenu> externalMenu;
        cocos2d::CCPoint originalPos{0.f, 0.f};
        float baseScale = 1.f;
        float displayScale = 1.f;
        bool originallyEnabled = true;
        bool hiddenByScroller = false;
        bool scrollerHidVisible = false;
        bool excludedExternally = false;
        bool hasApplied = false;
        cocos2d::CCPoint lastPos{0.f, 0.f};
        float lastScaleFactor = 1.f;
        uint8_t lastOpacity = 255;
    };

    bool initScroller(LevelInfoLayer* owner, cocos2d::CCMenu* menu, bool isLeftSide);
    void detachFromMenu();
    void installArrowMenu();
    CCMenuItemSpriteExtra* createArrowButton(
        bool isUp,
        cocos2d::CCNodeRGBA*& outPivot,
        cocos2d::CCSprite*& outSprite
    );

    void syncItems(bool forceRecompute);
    cocos2d::CCMenuItem* findLeftSettingsButton(cocos2d::CCMenu*& outMenu);
    void captureCenterAndOrder();
    void updateItemMetrics();
    bool hasCustomLayoutInMenu();
    void restoreInactiveState(bool runOriginalLayout);
    void applyVisuals(float dt, bool reducedMotion);
    bool isTopInteractiveLayer();
    cocos2d::CCRect worldHoverRect() const;
    void onArrowUp(cocos2d::CCObject*);
    void onArrowDown(cocos2d::CCObject*);

    LevelInfoLayer* m_owner = nullptr;
    geode::Ref<cocos2d::CCMenu> m_menu;
    geode::Ref<geode::Layout> m_originalLayout;
    geode::Ref<geode::Layout> m_proxyLayout;

    geode::Ref<cocos2d::CCMenu> m_arrowMenu;
    geode::Ref<CCMenuItemSpriteExtra> m_upBtn;
    geode::Ref<CCMenuItemSpriteExtra> m_downBtn;
    geode::Ref<cocos2d::CCNodeRGBA> m_upPivot;
    geode::Ref<cocos2d::CCNodeRGBA> m_downPivot;
    geode::Ref<cocos2d::CCSprite> m_upSprite;
    geode::Ref<cocos2d::CCSprite> m_downSprite;

    std::vector<TrackedItem> m_tracked;
    std::vector<size_t> m_activeIndices;
    ScrollControllerState m_state;

    bool m_isLeftSide = true;
    bool m_centerCaptured = false;
    bool m_suspended = false;
    bool m_applyingLayout = false;
    bool m_hoveringStrip = false;
    bool m_hoveringUp = false;
    bool m_hoveringDown = false;
    bool m_lastReducedMotion = false;
    float m_bobTime = 0.f;
    float m_slotStep = 40.f;
    float m_arrowOffset = 34.f;
    float m_maxItemWidth = 40.f;
    float m_maxItemHeight = 40.f;
    unsigned int m_lastMenuChildCount = 0;
    uint64_t m_checkedCustomRevision = 0;
    bool m_cachedHasCustom = false;
    bool m_customCacheValid = false;
    bool m_detached = false;
    cocos2d::CCMenuItem* m_lastExternalSettingsBtn = nullptr;
    cocos2d::CCPoint m_menuCenterLocal{0.f, 0.f};
};

} // namespace paimon::levelinfo_scroll
