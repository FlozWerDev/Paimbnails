#include "../ui/ObsStudioPopup.hpp"
#include "../ObsManager.hpp"
#include "../../pause-tools/PauseTools.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>

using namespace geode::prelude;

$execute {
    paimon::pause_tools::add({
        "obs-studio",
        "OBS Studio",
        "OBS Studio",
        []() -> cocos2d::CCSprite* {
            auto* spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_playBtn2_001.png");
            if (!spr) spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn_001.png");
            return spr;
        },
        []() {
            paimon::obs::ObsStudioPopup::open();
        },
        nullptr,
        5
    });
}
