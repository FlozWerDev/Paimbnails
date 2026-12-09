#pragma once

#include "../PaimonModsClient.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <string>
#include <vector>

namespace paimon::mods {

// Embedded 4th tab inside PaimonHubLayer: Store + Installed + My Mods + Moderation + Local .pmod + PaiForge
class PaimonModsPanel : public cocos2d::CCNodeRGBA {
public:
    static PaimonModsPanel* create(cocos2d::CCSize size, bool gdMode);

    void onTabActivated();
    void setupGlassChrome();
    bool handleScrollWheel(float x, float y);

protected:
    using cocos2d::CCNodeRGBA::init;
    bool init(cocos2d::CCSize size, bool gdMode);

private:
    enum class SubTab { Store = 0, Installed = 1, Mine = 2, Moderation = 3 };

    bool m_gdMode = false;
    bool m_hasActivated = false;
    SubTab m_subTab = SubTab::Store;
    std::string m_sort = "featured";
    std::string m_category = "all";
    bool m_fairPlayOnly = false;
    std::string m_query;
    bool m_canModerate = false;

    std::vector<StoreModSummary> m_storeMods;
    std::vector<StoreModSummary> m_myMods;
    std::vector<StoreModSummary> m_queueMods;

    cocos2d::CCMenu* m_topMenu = nullptr;
    cocos2d::CCMenu* m_filterMenu = nullptr;
    geode::TextInput* m_searchInput = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    cocos2d::CCLabelBMFont* m_statusLbl = nullptr;
    CCMenuItemSpriteExtra* m_tabStoreBtn = nullptr;
    CCMenuItemSpriteExtra* m_tabInstBtn = nullptr;
    CCMenuItemSpriteExtra* m_tabMineBtn = nullptr;
    CCMenuItemSpriteExtra* m_tabModBtn = nullptr;
    CCMenuItemSpriteExtra* m_sortBtn = nullptr;
    CCMenuItemSpriteExtra* m_fairBtn = nullptr;

    void buildUI();
    void switchSubTab(SubTab tab);
    void updateSubTabButtons();
    void refreshCurrentTab(bool resetScroll = false, bool forceRefresh = false);
    void fetchStore(bool resetScroll = false, bool forceRefresh = false);
    void fetchMine(bool resetScroll = false, bool forceRefresh = false);
    void fetchQueue(bool resetScroll = false, bool forceRefresh = false);
    void rebuildStoreList(std::vector<StoreModSummary> const& items, char const* emptyMsg, bool resetScroll = false);
    void rebuildInstalledList(bool resetScroll = false);
    void onImportLocalPmod();
    void onNewModForge();
    void onCycleSort();
};

} // namespace paimon::mods
