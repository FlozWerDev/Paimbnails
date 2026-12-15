#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../model/AchievementTypes.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/Scrollbar.hpp>
#include <array>
#include <string>
#include <vector>

namespace paimon::achievements {

class AchievementsPopup : public PaimonPopup {
public:
    static AchievementsPopup* create(
        int accountID,
        std::string const& username,
        bool isOwnProfile = false
    );
    static void openOwn();

protected:
    enum class Filter { All = 0, Unlocked = 1, Locked = 2 };

    bool init(int accountID, std::string const& username, bool isOwnProfile);
    void onClose(cocos2d::CCObject* sender) override;

    void load(bool forceRefresh);
    void renderSummary();
    void renderList();
    void updateFilterButtons();
    void setStatus(char const* text, bool loading = false, cocos2d::ccColor3B color = {255, 255, 255});

    void onSelectFilter(Filter filter);
    void onRefresh();
    void onVerifyAccount();
    void onInspectAchievement(AchievementEntry const& entry);
    void onActionJoinDiscord();
    void onActionFollowCreator();
    void onActionVisitUrl(std::string const& achievementId, std::string const& url);
    void onActionSyncServer();

    int m_accountID = 0;
    std::string m_username;
    bool m_isOwnProfile = false;
    bool m_catalogOnlyMode = false;
    bool m_loading = false;
    Filter m_filter = Filter::All;

    UserAchievementsData m_data{};
    std::string m_errorText;

    cocos2d::CCNode* m_summary = nullptr;
    cocos2d::CCLabelBMFont* m_summaryTitle = nullptr;
    cocos2d::CCLabelBMFont* m_summarySub = nullptr;
    cocos2d::CCLabelBMFont* m_pointsLabel = nullptr;
    cocos2d::CCLabelBMFont* m_percentLabel = nullptr;

    std::array<CCMenuItemSpriteExtra*, 3> m_filterBtns{};
    CCMenuItemSpriteExtra* m_refreshBtn = nullptr;
    CCMenuItemSpriteExtra* m_verifyBtn = nullptr;

    geode::ScrollLayer* m_scroll = nullptr;
    geode::Scrollbar* m_scrollbar = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
};

} // namespace paimon::achievements
