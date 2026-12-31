#include "TwitchChatService.hpp"
#include "ui/TwitchChatOverlay.hpp"
#include "../pause-tools/PauseTools.hpp"
#include "../../core/RuntimeLifecycle.hpp"
#include "../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>

using namespace geode::prelude;

namespace {

cocos2d::CCSprite* createTwitchChatToolIcon() {
    auto* icon = CircleButtonSprite::createWithSpriteFrameName(
        "GJ_chatBtn_001.png", 1.f, CircleBaseColor::DarkPurple, CircleBaseSize::Medium);
    if (icon) return icon;
    auto* fallback = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn_001.png");
    if (!fallback) return nullptr;
    return CircleButtonSprite::create(fallback, CircleBaseColor::DarkPurple, CircleBaseSize::Medium);
}

} // namespace

$execute {
    paimon::pause_tools::add({
        "twitch-chat",
        "Twitch Chat",
        "Chat Twitch",
        createTwitchChatToolIcon,
        [] {
            paimon::twitch_chat::TwitchChatOverlay::toggle();
        },
        nullptr,
        40,
    });

#if defined(GEODE_IS_DESKTOP)
    if (auto* mod = Mod::get(); mod && mod->hasSetting("twitch-chat-keybind")) {
        KeybindSettingPressedEventV3(mod, "twitch-chat-keybind").listen(
            +[](Keybind const&, bool down, bool repeat, double) {
                if (!down || repeat || paimon::isRuntimeShuttingDown()) return;
                Loader::get()->queueInMainThread([] {
                    if (paimon::isRuntimeShuttingDown()) return;
                    paimon::twitch_chat::TwitchChatOverlay::toggle();
                });
            }
        ).leak();
    }
#endif
}

$on_mod(Loaded) {
    listenForSettingChanges<std::string>("twitch-chat-channel", +[](std::string) {
        if (paimon::twitch_chat::TwitchChatService::isInitialized()
            && paimon::twitch_chat::TwitchChatService::get().isOverlayOpen()) {
            paimon::twitch_chat::TwitchChatService::get().reconnect();
        }
    });
}

$on_game(TexturesLoaded) {
    paimon::twitch_chat::TwitchChatOverlay::reattachIfNeeded();
}

$on_game(Exiting) {
    paimon::twitch_chat::TwitchChatOverlay::hide();
    if (paimon::twitch_chat::TwitchChatService::isInitialized()) {
        paimon::twitch_chat::TwitchChatService::get().shutdown();
    }
}
