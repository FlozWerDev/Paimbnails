#include "../services/MenuMusicEffects.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include <Geode/modify/FMODAudioEngine.hpp>

using namespace geode::prelude;

class $modify(PaimonMenuMusicEffectsFMOD, FMODAudioEngine) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("FMODAudioEngine::playMusic", geode::Priority::VeryLate);
    }

    $override
    void playMusic(std::string path, bool shouldLoop, float fadeInTime, int channel) {
        FMODAudioEngine::playMusic(path, shouldLoop, fadeInTime, channel);
        if (paimon::isRuntimeShuttingDown()) return;
        paimon::menumusic::MenuMusicEffects::get().onMusicStarted(
            static_cast<std::string>(path));
    }

    $override
    void update(float dt) {
        FMODAudioEngine::update(dt);
        if (paimon::isRuntimeShuttingDown()) return;
        paimon::menumusic::MenuMusicEffects::get().tick(dt);
    }
};
