#pragma once

#include "../services/IdeasService.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <string>
#include <vector>

namespace paimon::ideas {

class IdeasLayer final : public cocos2d::CCLayer {
public:
    static IdeasLayer* create();
    static cocos2d::CCScene* scene();
    static void open();

protected:
    bool init() override;
    ~IdeasLayer() override;
    void onExit() override;
    void cleanup() override;
    void onEnterTransitionDidFinish() override;
    void keyBackClicked() override;
    bool scrollWheel(float x, float y) override;
    void update(float dt) override;

    void buildChrome();
    void buildFilterBar();
    void refreshAuthStrip();
    void fetchIdeas(bool reset);
    void rebuildList(bool resetScroll = true);
    bool canDecideNow() const;

    void onBack(cocos2d::CCObject*);
    void onRefresh(cocos2d::CCObject*);
    void onOpenCreate();
    void onCycleSort();
    void onOpenIdeaDetail(IdeaItem const& idea);
    void onOpenIdeaVote(std::string const& ideaId);
    void onQuickDecision(std::string const& ideaId, IdeaStatus status);

    std::vector<IdeaItem> m_ideas;
    IdeaViewer m_viewer;
    IdeaFilter m_filter = IdeaFilter::All;
    IdeaSort m_sort = IdeaSort::Recent;
    std::string m_searchQuery;
    int m_offset = 0;
    bool m_hasMore = false;
    bool m_loading = false;
    bool m_isExiting = false;

    cocos2d::CCMenu* m_mainMenu = nullptr;
    cocos2d::CCNode* m_filterBar = nullptr;
    CCMenuItemSpriteExtra* m_sortBtn = nullptr;
    CCMenuItemSpriteExtra* m_clearSearchBtn = nullptr;
    geode::TextInput* m_searchInput = nullptr;
    cocos2d::CCNode* m_authBar = nullptr;
    cocos2d::CCLabelBMFont* m_authLabel = nullptr;
    CCMenuItemSpriteExtra* m_verifyBtn = nullptr;
    geode::NineSlice* m_listBg = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;

    float m_listX = 18.f;
    float m_listY = 16.f;
    float m_listW = 480.f;
    float m_listH = 180.f;
    float m_scrollTarget = 0.f;
    bool m_scrollTargetSet = false;
    uint32_t m_fetchGeneration = 0;
};

} // namespace paimon::ideas
