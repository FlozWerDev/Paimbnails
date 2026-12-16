#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../model/CreatorAlertModels.hpp"
#include <vector>

namespace paimon::creatoralerts {

class CreatorSubscriptionsPopup : public PaimonPopup {
public:
    static CreatorSubscriptionsPopup* create();

protected:
    bool init() override;
    void cleanup() override;
    void onClose(cocos2d::CCObject* sender) override;

private:
    enum class Tab { Following, Recent };

    void buildToolbar();
    void loadData();
    void rebuildList();
    void selectTab(Tab tab);
    void setLoading(bool loading);
    void updateStatusLabel();

    Tab m_tab = Tab::Following;
    bool m_loading = false;
    std::string m_error;
    std::vector<SubscriptionItem> m_subs;
    std::vector<CreatorAlertEvent> m_alerts;

    CCMenuItemSpriteExtra* m_tabFollowingBtn = nullptr;
    CCMenuItemSpriteExtra* m_tabRecentBtn = nullptr;
    cocos2d::CCLabelBMFont* m_summarySubLabel = nullptr;
    cocos2d::CCLabelBMFont* m_summaryCountLabel = nullptr;
    cocos2d::CCLabelBMFont* m_footerStatusLabel = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;
    cocos2d::CCNode* m_spinner = nullptr;
    cocos2d::CCNode* m_listViewport = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    geode::Scrollbar* m_scrollbar = nullptr;
};

} // namespace paimon::creatoralerts
