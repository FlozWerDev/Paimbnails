#pragma once
#include "../../../ui/PaimonPopup.hpp"

// manual tag pins outrank anything inferred from play history.
#include <Geode/Geode.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/Scrollbar.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>

#include <functional>
#include <string>
#include <vector>

namespace paimon::foryou {

class TagPreferencesPopup : public PaimonPopup {
public:
    static TagPreferencesPopup* create(std::function<void()> onChanged = nullptr);

    void onExit() override;
    void cleanup() override;

protected:
    enum class FilterTab {
        All = 0,
        Gameplay,
        Style,
        Theme,
        Meta,
        Active
    };

    struct TabControl {
        FilterTab tab = FilterTab::All;
        CCMenuItemSpriteExtra* button = nullptr;
        geode::NineSlice* idleBg = nullptr;
        geode::NineSlice* activeBg = nullptr;
        cocos2d::CCLabelBMFont* label = nullptr;
        float maxLabelWidth = 40.f;
    };

    struct Chip {
        std::string tag;
        cocos2d::ccColor3B color{255, 255, 255};
        geode::NineSlice* bgNeutral = nullptr;
        geode::NineSlice* bgLove = nullptr;
        geode::NineSlice* bgAvoid = nullptr;
        cocos2d::CCSprite* dotNeutral = nullptr;
        cocos2d::CCSprite* iconLove = nullptr;
        cocos2d::CCSprite* iconAvoid = nullptr;
        cocos2d::CCLabelBMFont* label = nullptr;
    };

    bool init(std::function<void()> onChanged);
    void onClose(cocos2d::CCObject* sender) override;

    void buildContent();
    void onTagToggle(cocos2d::CCObject* sender);
    void onTabSelect(cocos2d::CCObject* sender);
    void onSearchChanged(std::string const& text);
    void onClearSearch(cocos2d::CCObject* sender);
    void onClearAll(cocos2d::CCObject* sender);
    void onInstallLevelTags(cocos2d::CCObject* sender);

    void refreshChip(Chip const& chip) const;
    void refreshTabs();
    void refreshFooter();
    void notifyChanged();

    std::function<void()> m_onChanged;
    FilterTab m_activeTab = FilterTab::All;
    std::string m_searchQuery;

    geode::TextInput* m_searchInput = nullptr;
    CCMenuItemSpriteExtra* m_searchClearBtn = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    geode::Scrollbar* m_scrollbar = nullptr;

    std::vector<TabControl> m_tabs;
    std::vector<Chip> m_chips;

    cocos2d::CCLabelBMFont* m_summaryLabel = nullptr;
    cocos2d::CCLabelBMFont* m_summaryAvoidLabel = nullptr;
    CCMenuItemSpriteExtra* m_clearBtn = nullptr;
    geode::NineSlice* m_clearActiveBg = nullptr;
    geode::NineSlice* m_clearDisabledBg = nullptr;
    cocos2d::CCLabelBMFont* m_clearLabel = nullptr;
};

} // namespace paimon::foryou
