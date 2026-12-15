#pragma once

#include "../services/PaimbnailsNewsService.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace paimon::news {

// Ranked layer showing the most-voted public news channel providers,
// plus entry points to suggest a forum, join a private forum via /code,
// and (for verified Paimbnails admins) inspect hidden private forums.
class TopNewsForumsLayer final : public cocos2d::CCLayer {
public:
    using SelectChannelCallback = std::function<void(std::string const& channelId)>;

    static TopNewsForumsLayer* create(SelectChannelCallback onSelectChannel = {});
    static cocos2d::CCScene* scene(SelectChannelCallback onSelectChannel = {});
    static void open(SelectChannelCallback onSelectChannel = {});

private:
    using cocos2d::CCLayer::init;
    bool init(SelectChannelCallback onSelectChannel);
    ~TopNewsForumsLayer() override;
    void onExit() override;
    void cleanup() override;
    void onEnterTransitionDidFinish() override;
    void keyBackClicked() override;

    void buildChrome();
    void layoutActionRow();
    void refreshAuthBanner();
    void refreshSummaryStats();
    void loadTop(bool force);
    void loadAdminHidden(bool force);
    void toggleAdminHiddenView();
    void rebuildList();
    cocos2d::CCNode* createServerIcon(NewsProvider const& provider);
    cocos2d::CCNode* createForumRow(NewsProvider const& provider, float width, std::size_t index);

    void onBack(cocos2d::CCObject* sender);
    void onRefresh(cocos2d::CCObject* sender);
    void onOpenAuth();
    void onOpenSuggestPopup();
    void onOpenJoinCodePopup();
    void onToggleFavorite(std::string const& channelId);
    void onOpenForum(NewsProvider const& provider);

    SelectChannelCallback m_onSelectChannel;
    std::vector<NewsProvider> m_providers;
    std::vector<NewsProvider> m_hiddenProviders;
    std::unordered_set<std::string> m_pendingVotes;
    std::string m_searchQuery;

    GJListLayer* m_listLayer = nullptr;
    cocos2d::CCNode* m_authNode = nullptr;
    cocos2d::CCLabelBMFont* m_authLabel = nullptr;
    CCMenuItemSpriteExtra* m_verifyButton = nullptr;
    CCMenuItemSpriteExtra* m_clearSearchButton = nullptr;
    CCMenuItemSpriteExtra* m_suggestButton = nullptr;
    CCMenuItemSpriteExtra* m_codeButton = nullptr;
    CCMenuItemSpriteExtra* m_hiddenToggleButton = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;
    geode::TextInput* m_searchInput = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    bool m_showingAdminHidden = false;
    bool m_loading = false;
    bool m_isExiting = false;
};

} // namespace paimon::news
