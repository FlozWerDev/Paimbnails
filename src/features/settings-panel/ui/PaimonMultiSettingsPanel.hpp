#pragma once

#include <Geode/Geode.hpp>

namespace paimon::settings_ui { struct SettingsSubcategory; }

class PaimonMultiSettingsPanel : public cocos2d::CCLayer {
protected:
    using cocos2d::CCLayer::init;
    cocos2d::CCSprite* m_blurBg = nullptr;
    cocos2d::CCLayerColor* m_darkOverlay = nullptr;

    // main panel (drags whole)
    cocos2d::CCNode* m_panelContainer = nullptr;
    cocos2d::CCNodeRGBA* m_panelBg = nullptr;
    cocos2d::CCNodeRGBA* m_titleBarBg = nullptr;
    cocos2d::CCLabelBMFont* m_titleLabel = nullptr;

    cocos2d::CCMenu* m_sidebarMenu = nullptr;
    cocos2d::CCNodeRGBA* m_sidebarBg = nullptr;
    std::vector<CCMenuItemSpriteExtra*> m_sidebarButtons;
    cocos2d::CCNodeRGBA* m_sidebarAccent = nullptr;
    int m_selectedCategory = 0;

    geode::ScrollLayer* m_scrollLayer = nullptr;

    geode::TextInput* m_searchInput = nullptr;
    std::string m_searchQuery;
    std::vector<paimon::settings_ui::SettingsSubcategory const*> m_searchJobs;
    std::vector<geode::Ref<cocos2d::CCNode>> m_searchRows;
    std::size_t m_searchJobIndex = 0;

    bool m_isDragging = false;
    cocos2d::CCPoint m_dragOffset;

    bool m_isClosing = false;
    float m_panelScale = 1.f;

    // touch priority computed at open (force-priority aware)
    int m_touchPrio = -600;
    int m_childTouchPrio = -601;

    static constexpr float PANEL_W = 480.f;
    static constexpr float PANEL_H = 280.f;
    static constexpr float TITLE_BAR_H = 28.f;
    static constexpr float SIDEBAR_W = 112.f;
    static constexpr float CORNER_RADIUS = 8.f;
    static constexpr float CONTENT_W = PANEL_W - SIDEBAR_W;
    static constexpr float CONTENT_H = PANEL_H - TITLE_BAR_H;

    bool init(cocos2d::CCSprite* blurBg, int initialCategory);

    void buildTitleBar();
    void buildSidebar();
    void buildContentArea();
    void selectCategory(int index);
    void rebuildContent();
    void relayoutContent();
    void updateSidebarAccent();

    void onSearchChanged(std::string const& query);
    void buildSearchResults(std::string const& query);
    void startPendingSearch(float);
    void processSearchBatch(float);
    void cancelSearch();
    void showSearchResults();

    void runEntryAnimation();

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchCancelled(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;

    bool isTouchInTitleBar(cocos2d::CCPoint const& worldPos);
    bool isTouchInPanel(cocos2d::CCPoint const& worldPos);
    bool isTouchInSearchInput(cocos2d::CCPoint const& worldPos) const;

    void keyBackClicked() override;
    void onClose(cocos2d::CCObject*);
    void onExit() override;

public:
    ~PaimonMultiSettingsPanel() override;
    static PaimonMultiSettingsPanel* create(cocos2d::CCSprite* blurBg, int initialCategory = 0);
    void animateClose();
    void onCloseFinished();
    void setSelectedCategory(int index);
    bool isClosing() const { return m_isClosing; }
};
