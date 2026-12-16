#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../model/CreatorAlertModels.hpp"
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/utils/function.hpp>
#include <array>
#include <string>

namespace paimon::creatoralerts {

class CreatorSocialsConfigPopup : public PaimonPopup {
public:
    static CreatorSocialsConfigPopup* create(
        int accountID,
        std::string const& username,
        std::string const& gdTwitch = "",
        std::string const& gdYoutube = "",
        geode::CopyableFunction<void()> onSaved = nullptr
    );

protected:
    bool init(
        int accountID,
        std::string const& username,
        std::string const& gdTwitch,
        std::string const& gdYoutube,
        geode::CopyableFunction<void()> onSaved
    );
    void onExit() override;
    void cleanup() override;
    void onClose(cocos2d::CCObject* sender) override;

private:
    void fetchCurrentProfile();
    void syncInputsToDraft();
    void applyDraftToInputs();
    void updateSummaryAndButtons();
    void onImportFromGD();
    void onPreviewToast();
    void onSave();

    int m_accountID = 0;
    std::string m_username;
    std::string m_gdTwitch;
    std::string m_gdYoutube;
    geode::CopyableFunction<void()> m_onSaved;

    CreatorProfileData m_profile;
    std::array<std::string, kPlatformCount> m_draftHandles{};
    std::array<geode::TextInput*, kPlatformCount> m_inputs{};
    std::array<ButtonSprite*, kPlatformCount> m_statusBadges{};
    std::array<cocos2d::CCLabelBMFont*, kPlatformCount> m_statusLabels{};

    bool m_loading = true;
    bool m_saving = false;
    bool m_inputsDetached = false;
    std::string m_error;

    cocos2d::CCLabelBMFont* m_summarySubLabel = nullptr;
    cocos2d::CCLabelBMFont* m_footerStatusLabel = nullptr;
    CCMenuItemSpriteExtra* m_importBtn = nullptr;
    CCMenuItemSpriteExtra* m_saveBtn = nullptr;
};

} // namespace paimon::creatoralerts
