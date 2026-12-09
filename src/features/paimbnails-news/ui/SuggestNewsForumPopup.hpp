#pragma once

#include "../../../ui/PaimonPopup.hpp"

#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/TextInput.hpp>
#include <functional>
#include <string>

namespace paimon::news {

// Modal dialog letting any verified user suggest a Discord news channel
// with Public or Private (server-bound `/code`) visibility.
class SuggestNewsForumPopup final : public PaimonPopup {
public:
    using SubmittedCallback = std::function<void()>;

    static SuggestNewsForumPopup* create(SubmittedCallback onSubmitted = {});

private:
    bool init(SubmittedCallback onSubmitted);
    void onClose(cocos2d::CCObject* sender) override;

    void setPrivateSelected(bool isPrivate);
    void onChannelIdChanged(std::string const& text);
    void onNameChanged(std::string const& text);
    void onDescChanged(std::string const& text);
    void updateSubmitState();
    void setStatus(std::string const& text, cocos2d::ccColor3B color);
    void onSubmit();

    SubmittedCallback m_onSubmitted;
    std::string m_channelIdText;
    std::string m_nameText;
    std::string m_descText;
    bool m_isPrivate = false;
    bool m_submitting = false;

    CCMenuItemSpriteExtra* m_publicBtn = nullptr;
    CCMenuItemSpriteExtra* m_privateBtn = nullptr;
    cocos2d::CCLabelBMFont* m_visHintLabel = nullptr;
    geode::TextInput* m_channelInput = nullptr;
    geode::TextInput* m_nameInput = nullptr;
    geode::TextInput* m_descInput = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    CCMenuItemSpriteExtra* m_submitBtn = nullptr;
    CCMenuItemSpriteExtra* m_cancelBtn = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
};

} // namespace paimon::news
