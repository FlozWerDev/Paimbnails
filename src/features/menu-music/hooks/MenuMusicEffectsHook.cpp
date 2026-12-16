#include "../services/MenuMusicEffects.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../audio/services/AudioContextCoordinator.hpp"

#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <Geode/modify/FMODAudioEngine.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>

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
            static_cast<std::string>(path), channel);
    }

    $override
    void stopAllMusic(bool p0) {
        FMODAudioEngine::stopAllMusic(p0);
        if (paimon::isRuntimeShuttingDown()) return;
        paimon::menumusic::MenuMusicEffects::get().onMusicStopped();
    }

    $override
    void update(float dt) {
        FMODAudioEngine::update(dt);
        if (paimon::isRuntimeShuttingDown()) return;
        paimon::menumusic::MenuMusicEffects::get().tick(dt);
    }
};

class $modify(PaimonMenuMusicEffectsEditorLayer, LevelEditorLayer) {
    $override
    bool init(GJGameLevel* level, bool noUI) {
        if (!noUI && !paimon::isRuntimeShuttingDown()) {
            AudioContextCoordinator::get().notifyEditorEntered();
            if (auto* engine = FMODAudioEngine::sharedEngine()) {
                engine->stopAllMusic(true);
            }
        }

        if (!LevelEditorLayer::init(level, noUI)) {
            if (!noUI && !paimon::isRuntimeShuttingDown() && !LevelEditorLayer::get()) {
                AudioContextCoordinator::get().notifyEditorExited();
            }
            return false;
        }

        if (!noUI && !paimon::isRuntimeShuttingDown()) {
            AudioContextCoordinator::get().notifyEditorEntered();
            this->addOnExitCallback([] {
                if (!paimon::isRuntimeShuttingDown()) {
                    AudioContextCoordinator::get().notifyEditorExited();
                }
            });
        }
        return true;
    }
};

class $modify(PaimonMenuMusicEffectsEditorPauseLayer, EditorPauseLayer) {
    $override
    void onExitEditor(CCObject* sender) {
        if (!paimon::isRuntimeShuttingDown()) {
            AudioContextCoordinator::get().notifyEditorExited();
        }
        EditorPauseLayer::onExitEditor(sender);
    }
};
