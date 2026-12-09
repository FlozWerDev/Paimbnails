#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../services/PaimbnailsNewsService.hpp"

#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/TextInput.hpp>
#include <functional>
#include <string>

namespace paimon::news {

// Modal dialog for entering a guild-bound invite code (`PAIM-XXXX-XXXX-XXXX`)
// to unlock and read a private Discord news forum.
class JoinPrivateForumPopup final : public PaimonPopup {
public:
    using JoinedCallback = std::function<void(NewsProvider const& provider)>;

    static JoinPrivateForumPopup* create(JoinedCallback onJoined = {});

private:
    bool init(JoinedCallback onJoined);
    void onClose(cocos2d::CCObject* sender) override;

    void onCodeChanged(std::string const& text);
    void onSubmit();
    void updateSubmitState();
    void setStatus(std::string const& text, cocos2d::ccColor3B color);

    JoinedCallback m_onJoined;
    std::string m_codeText;
    bool m_submitting = false;

    geode::TextInput* m_codeInput = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    CCMenuItemSpriteExtra* m_submitBtn = nullptr;
    CCMenuItemSpriteExtra* m_cancelBtn = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
};

} // namespace paimon::news
