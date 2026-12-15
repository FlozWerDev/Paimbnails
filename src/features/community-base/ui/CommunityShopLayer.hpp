#pragma once

#include <Geode/Geode.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <matjson.hpp>
#include <string>
#include <vector>

namespace paimon::community {

// paimon shop, community side: every approved preset, gradient, icon and
// comment background, with likes, dislikes and downloads.
class CommunityShopLayer : public cocos2d::CCLayer {
public:
    // `type`: "presets", "gradients", "icons" or "backgrounds".
    static CommunityShopLayer* create(std::string const& type = "presets");
    static void open(std::string const& type = "presets");

protected:
    using cocos2d::CCLayer::init;
    bool init(std::string const& type);
    void keyBackClicked() override;

private:
    struct ChannelTab {
        std::string id;
        CCMenuItemSpriteExtra* button = nullptr;
        cocos2d::CCNode* activeBg = nullptr;
        cocos2d::CCNode* idleBg = nullptr;
        cocos2d::CCLabelBMFont* label = nullptr;
        float baseY = 0.f;
    };

    struct FilterChip {
        std::string id;
        CCMenuItemSpriteExtra* button = nullptr;
        cocos2d::CCNode* activeBg = nullptr;
        cocos2d::CCNode* idleBg = nullptr;
        cocos2d::CCLabelBMFont* label = nullptr;
    };

    std::string m_type;
    std::string m_filter;
    std::string m_sort = "new";
    int m_offset = 0;
    bool m_hasMore = false;
    int m_token = 0;

    cocos2d::CCSize m_winSize{};
    float m_boardLeft = 0.f;
    float m_boardW = 500.f;
    float m_boardBottom = 10.f;
    float m_boardTop = 258.f;
    float m_stageBottom = 37.f;
    float m_stageTop = 222.f;

    cocos2d::CCMenu* m_chromeMenu = nullptr;
    cocos2d::CCMenu* m_cards = nullptr;
    cocos2d::CCMenu* m_filterMenu = nullptr;
    cocos2d::CCNode* m_stateContent = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    cocos2d::CCLabelBMFont* m_status = nullptr;
    cocos2d::CCLabelBMFont* m_pageLabel = nullptr;
    cocos2d::CCLabelBMFont* m_loadingLabel = nullptr;
    cocos2d::CCLabelBMFont* m_sortLabel = nullptr;
    cocos2d::CCNode* m_sortBgNew = nullptr;
    cocos2d::CCNode* m_sortBgPopular = nullptr;
    cocos2d::CCNode* m_sortBgTop = nullptr;
    CCMenuItemSpriteExtra* m_prev = nullptr;
    CCMenuItemSpriteExtra* m_next = nullptr;
    std::vector<ChannelTab> m_tabs;
    std::vector<FilterChip> m_filters;

    void buildBackdropAndBoard();
    void buildHeader();
    void buildChannelTabsAndSort();
    void buildBottomStripAndArrows();
    void updateTabAndSortChrome();
    void updateFilterChipsChrome();
    void selectType(std::string const& type);
    void buildFilters();
    void load();
    void showEmptyState(std::string const& headingText, std::string const& bodyText, bool isError, bool showSuggestCta);
    void showItems(matjson::Value const& items);
    void openItem(matjson::Value const& item);
};

} // namespace paimon::community
