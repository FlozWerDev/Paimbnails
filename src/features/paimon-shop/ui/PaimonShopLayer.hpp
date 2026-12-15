#pragma once
#include <Geode/Geode.hpp>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include "../data/ShopPreset.hpp"

namespace paimon::shop {
class PaimonShopLayer : public cocos2d::CCLayer {
public:
    static PaimonShopLayer* create();
    static void open();
    ~PaimonShopLayer() override;
protected:
    bool init() override;
    void onExit() override;
    void cleanup() override;
    void keyBackClicked() override;
private:
    enum class EmptyKind { Library, NoResults, Error };

    struct RailNavItem {
        CCMenuItemSpriteExtra* button = nullptr;
        cocos2d::CCNode* activeBg = nullptr;
        cocos2d::CCNode* idleBg = nullptr;
        cocos2d::CCLabelBMFont* label = nullptr;
        cocos2d::CCLabelBMFont* count = nullptr;
        int filterValue = -1;
        cocos2d::ccColor3B accent{255, 255, 255};
    };

    geode::TextInput* m_search = nullptr;
    cocos2d::CCMenu* m_chromeMenu = nullptr;
    // card buttons and empty-state actions; m_content holds the art around them.
    cocos2d::CCMenu* m_cards = nullptr;
    cocos2d::CCNode* m_content = nullptr;
    cocos2d::CCLabelBMFont* m_status = nullptr;
    cocos2d::CCLabelBMFont* m_pageLabel = nullptr;
    cocos2d::CCLabelBMFont* m_sortLabel = nullptr;
    cocos2d::CCNode* m_sortActiveBg = nullptr;
    cocos2d::CCNode* m_sortIdleBg = nullptr;
    cocos2d::CCLabelBMFont* m_restoreLabel = nullptr;
    cocos2d::CCNode* m_restoreActiveBg = nullptr;
    cocos2d::CCNode* m_restoreIdleBg = nullptr;
    CCMenuItemSpriteExtra* m_previous = nullptr;
    CCMenuItemSpriteExtra* m_next = nullptr;
    CCMenuItemSpriteExtra* m_restore = nullptr;
    CCMenuItemSpriteExtra* m_clearSearch = nullptr;
    std::vector<RailNavItem> m_railItems;
    int m_filter = -1;
    bool m_sortByName = false;
    size_t m_page = 0;
    std::uint64_t m_searchDebounce = 0;
    std::unordered_map<std::string, std::string> m_previewCache;
    cocos2d::CCSize m_winSize{};
    float m_railW = 148.f;

    void buildBackgroundAndShell();
    void buildLeftRail();
    void buildTopCommandBar();
    void buildBottomBar();
    void updateRailSelection(std::array<size_t, 5> const& counts);
    void refresh(bool animate = false);
    void showEmptyState(EmptyKind kind, std::string const& detail = {});
    CCMenuItemSpriteExtra* makeCard(Listing const& entry, cocos2d::CCSize size);
    void clearFilters();
    void openPreset(std::string const& id);
    void createPreset();
    void importPreset();
    void restoreBackup();
    std::function<void()> refreshCallback();
};
} // namespace paimon::shop
