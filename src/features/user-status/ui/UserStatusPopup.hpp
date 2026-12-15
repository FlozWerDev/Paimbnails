#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../model/UserStatusTypes.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class PaimonDrawNode;

namespace paimon::status {

class UserStatusPopup : public PaimonPopup {
public:
    static UserStatusPopup* createSelf();
    static UserStatusPopup* createForUser(
        int accountID,
        std::string const& username,
        std::optional<UserStatusInfo> initial = std::nullopt
    );

    ~UserStatusPopup() override;

protected:
    bool init(bool isSelf, int accountID, std::string const& username, std::optional<UserStatusInfo> initial);
    void onClose(cocos2d::CCObject* sender) override;

private:
    void fetchStatus(bool forceRefresh);
    void fetchSummary(bool forceRefresh);

    void renderSummary();
    void renderToolbar();
    void renderContent(bool resetScroll);
    void renderFooter();

    void buildSelfRows();
    void buildViewerRows();

    void onSelectState(PresenceState state);
    void onSaveCustomStatus();
    void onClearCustomStatus();
    void onCycleMood();
    void onCycleExpiry();
    void onInviteToCollab();
    void onJoinCollab();
    void onOpenLevel();
    void onOpenProfileViews();
    void setBusy(bool busy);

    bool m_isSelf = false;
    int m_accountID = 0;
    std::string m_targetUsername;
    UserStatusInfo m_status;
    ServerStatusSummary m_summary;
    bool m_hasSummary = false;
    bool m_loaded = false;
    bool m_busy = false;
    uint64_t m_selfListenerId = 0;

    // Self-editor transient state
    size_t m_moodIndex = 0;
    size_t m_expiryIndex = 0;
    std::string m_draftCustomText;

    cocos2d::CCNode* m_summaryContainer = nullptr;
    cocos2d::CCNode* m_toolbarContainer = nullptr;
    cocos2d::CCNode* m_footerContainer = nullptr;
    cocos2d::CCLabelBMFont* m_footerLeftLabel = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    geode::Scrollbar* m_scrollbar = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    geode::TextInput* m_customInput = nullptr;
};

} // namespace paimon::status
