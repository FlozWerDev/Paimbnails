#pragma once

#include "../services/IdeasService.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace paimon::ideas {

class IdeasPanel : public cocos2d::CCNodeRGBA {
public:
    static IdeasPanel* create(cocos2d::CCSize size, bool gdMode);

    void onTabActivated();
    void setupGlassChrome();
    bool handleScrollWheel(float x, float y);

protected:
    using cocos2d::CCNodeRGBA::init;
    ~IdeasPanel() override;
    bool init(cocos2d::CCSize size, bool gdMode);
    void onExit() override;
    void cleanup() override;
    void update(float dt) override;

private:
    // per-card nodes that can be refreshed in place (votes) without rebuilding the list
    struct CardRefs {
        geode::Ref<cocos2d::CCNode> card;
        geode::Ref<cocos2d::CCNode> voteColumn;
        float yBot = 0.f;
    };

    void buildUI();
    void buildFilterBar();
    void refreshAuthStrip();
    void refreshStats(bool animate = false);
    void fetchIdeas(bool reset);
    void rebuildList(bool resetScroll = true);
    void showSkeleton(bool visible);
    void buildEmptyState(float scrollW, float scrollH, cocos2d::CCNode* content);
    void setRefreshSpinning(bool spinning);
    void updateScrollAffordances(float dt);
    void updateVisibleCards();
    bool canDecideNow() const;

    cocos2d::CCNode* buildCard(IdeaItem const& idea, float cardW, int index, bool isTop);
    cocos2d::CCNode* buildVoteColumn(IdeaItem const& idea, float height);
    void refreshCardVotes(std::string const& ideaId, bool pop);

    void onRefresh();
    void onOpenCreate();
    void onCycleSort();
    void onOpenIdeaDetail(IdeaItem const& idea);
    void onQuickVote(std::string const& ideaId, int direction);
    void onQuickDecision(std::string const& ideaId, IdeaStatus status);
    void onScrollToTop();

    bool m_gdMode = false;
    bool m_hasActivated = false;
    std::vector<IdeaItem> m_ideas;
    IdeaViewer m_viewer;
    IdeaFilter m_filter = IdeaFilter::All;
    IdeaSort m_sort = IdeaSort::Recent;
    std::string m_searchQuery;
    int m_offset = 0;
    bool m_hasMore = false;
    bool m_loading = false;
    float m_searchDebounce = -1.f;
    std::unordered_set<std::string> m_votingIds;
    std::unordered_map<std::string, CardRefs> m_cards;

    cocos2d::CCMenu* m_menu = nullptr;
    cocos2d::CCNode* m_filterBar = nullptr;
    CCMenuItemSpriteExtra* m_sortBtn = nullptr;
    CCMenuItemSpriteExtra* m_createBtn = nullptr;
    CCMenuItemSpriteExtra* m_refreshBtn = nullptr;
    CCMenuItemSpriteExtra* m_clearSearchBtn = nullptr;
    CCMenuItemSpriteExtra* m_scrollTopBtn = nullptr;
    geode::TextInput* m_searchInput = nullptr;
    cocos2d::CCNode* m_authBar = nullptr;
    cocos2d::CCNode* m_statsBar = nullptr;
    CCMenuItemSpriteExtra* m_verifyBtn = nullptr;
    geode::NineSlice* m_listBg = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    cocos2d::CCNode* m_skeleton = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;

    float m_padX = 6.f;
    float m_controlsTopY = 200.f;
    float m_rightControlsW = 200.f;
    float m_searchY = 170.f;
    float m_searchW = 200.f;
    float m_listX = 6.f;
    float m_listY = 6.f;
    float m_listW = 460.f;
    float m_listH = 170.f;
    float m_scrollTarget = 0.f;
    bool m_scrollTargetSet = false;
    bool m_scrollTopShown = false;
    float m_lastCullY = 1e9f;
    float m_createImageScale = 1.f;
    std::uint32_t m_fetchGeneration = 0;
};

} // namespace paimon::ideas
