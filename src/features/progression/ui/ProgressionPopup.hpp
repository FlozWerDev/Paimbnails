#pragma once
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include "../data/ProgressionBadges.hpp"
#include <array>
#include <string>
#include <vector>

namespace paimon::progression {

class ProgressionPopup : public PaimonPopup {
public:
    static ProgressionPopup* create(BadgeContext const& ctx, std::string const& username);

protected:
    enum class Filter { All, Owned, Locked };
    static constexpr int kTabCount = 4;

    bool init(BadgeContext const& ctx, std::string const& username);

    void buildTabs();
    void showTab(int index, bool animated);
    cocos2d::CCNode* buildPage(int index);
    cocos2d::CCNode* buildOverview();
    cocos2d::CCNode* buildTiers();
    cocos2d::CCNode* buildSources();
    cocos2d::CCNode* buildBadges();

    void buildCategoryList(cocos2d::CCNode* page, float width, float height);
    void buildFilterRow(cocos2d::CCNode* page, float left, float right, float y);
    void refreshBadgeControls();
    void rebuildGrid();

    void onTab(cocos2d::CCObject* sender);
    void onTier(cocos2d::CCObject* sender);
    void onCategory(cocos2d::CCObject* sender);
    void onFilter(cocos2d::CCObject* sender);
    // tag is the index into allBadges().
    void onBadge(cocos2d::CCObject* sender);

    BadgeContext m_ctx;
    BadgeBoard m_board;
    int m_tab = -1;
    int m_category = -1;
    Filter m_filter = Filter::All;

    cocos2d::CCNode* m_pageHolder = nullptr;
    std::array<cocos2d::CCNode*, kTabCount> m_pages{};
    std::vector<cocos2d::CCLabelBMFont*> m_tabLabels;
    std::vector<float> m_tabCenters;
    geode::NineSlice* m_tabPill = nullptr;

    geode::ScrollLayer* m_grid = nullptr;
    cocos2d::CCLabelBMFont* m_gridTitle = nullptr;
    cocos2d::CCLabelBMFont* m_gridCount = nullptr;
    cocos2d::CCLabelBMFont* m_gridEmpty = nullptr;
    geode::NineSlice* m_categoryPill = nullptr;
    std::vector<CCMenuItemSpriteExtra*> m_categoryRows;
    std::vector<cocos2d::CCLabelBMFont*> m_categoryNames;
    std::vector<geode::NineSlice*> m_filterBgs;
    std::vector<cocos2d::CCLabelBMFont*> m_filterLabels;
};

} // namespace paimon::progression
