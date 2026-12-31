#pragma once

#include "../../../ui/PaimonPopup.hpp"

#include <Geode/ui/TextInput.hpp>

#include <array>

namespace paimon::twitch_chat {

class TwitchChatConfigPopup final : public PaimonPopup {
public:
    static TwitchChatConfigPopup* create();
    static void open();

private:
    ~TwitchChatConfigPopup() override;
    bool init();

    void selectOpacity(float opacity);
    void updateOpacityButtons();
    void onSaveAndConnect();

    geode::TextInput* m_channelInput = nullptr;
    std::array<CCMenuItemSpriteExtra*, 4> m_opacityBtns{};
    float m_opacity = 0.85f;
};

} // namespace paimon::twitch_chat
