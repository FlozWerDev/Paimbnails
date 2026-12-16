#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../model/CreatorAlertModels.hpp"
#include <Geode/utils/function.hpp>
#include <array>
#include <string>

namespace paimon::creatoralerts {

class CreatorNotifyPopup : public PaimonPopup {
public:
    static CreatorNotifyPopup* create(
        int creatorAccountID,
        std::string const& creatorName,
        geode::CopyableFunction<void()> onSaved = nullptr
    );

protected:
    bool init(
        int creatorAccountID,
        std::string const& creatorName,
        geode::CopyableFunction<void()> onSaved
    );

private:
    void fetchRemoteProfile();
    void rebuildRows();
    void updateSummaryAndQuickButtons();
    void onToggleAll();
    void onToggleMute();
    void onSave();

    int m_creatorAccountID = 0;
    std::string m_creatorName;
    geode::CopyableFunction<void()> m_onSaved;

    CreatorProfileData m_profile;
    std::array<PlatformSub, kPlatformCount> m_draftSubs{};
    bool m_muted = false;
    bool m_loading = true;
    bool m_saving = false;
    std::string m_error;

    cocos2d::CCLabelBMFont* m_summaryNameLabel = nullptr;
    cocos2d::CCLabelBMFont* m_summarySubLabel = nullptr;
    cocos2d::CCLabelBMFont* m_footerStatusLabel = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;
    cocos2d::CCNode* m_spinner = nullptr;
    cocos2d::CCNode* m_listViewport = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    geode::Scrollbar* m_scrollbar = nullptr;
    CCMenuItemSpriteExtra* m_allBtn = nullptr;
    CCMenuItemSpriteExtra* m_muteBtn = nullptr;
    CCMenuItemSpriteExtra* m_saveBtn = nullptr;
};

} // namespace paimon::creatoralerts
