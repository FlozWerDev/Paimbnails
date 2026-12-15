#include "../ObsManager.hpp"
#include "../ui/ObsStudioPopup.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../auto-preview/services/OffscreenLevelRenderer.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>

#include <algorithm>

using namespace geode::prelude;
using namespace paimon::obs;

namespace {

int readCurrentPercent(PlayLayer* pl) {
    if (!pl) return 0;
    return std::clamp(static_cast<int>(pl->getCurrentPercentInt()), 0, 100);
}

int readBestPercent(PlayLayer* pl) {
    if (!pl || !pl->m_level) return 0;
    return pl->m_isPracticeMode
        ? pl->m_level->m_practicePercent
        : pl->m_level->m_normalPercent.value();
}

} // namespace

class $modify(PaimonObsPlayLayer, PlayLayer) {
    struct Fields {
        int lastPct = 0;
        int sessionBestPct = 0;
        bool initialized = false;
        bool completed = false;
        int lastCoinCount = 0;
    };

    static void onModify(auto& self) {
        (void)self.setHookPriorityPost("PlayLayer::init", geode::Priority::Late);
        (void)self.setHookPriorityPost("PlayLayer::resetLevel", geode::Priority::Late);
        (void)self.setHookPriorityPost("PlayLayer::destroyPlayer", geode::Priority::Late);
        (void)self.setHookPriorityPost("PlayLayer::levelComplete", geode::Priority::Late);
        (void)self.setHookPriorityPost("PlayLayer::postUpdate", geode::Priority::Late);
        (void)self.setHookPriorityPost("PlayLayer::onQuit", geode::Priority::Late);
    }

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        bool const offscreenRender = paimon::autopreview::OffscreenLevelRenderer::isRendering();
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        if (offscreenRender || paimon::isRuntimeShuttingDown()) return true;

        std::string name = level ? std::string(level->m_levelName) : "Level";
        int levelId = level ? level->m_levelID.value() : 0;
        int best = readBestPercent(this);
        m_fields->sessionBestPct = best;
        m_fields->initialized = true;
        ObsManager::get().onEnterLevel(name, levelId, best);
        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        if (paimon::isRuntimeShuttingDown() || !m_fields->initialized) return;
        m_fields->lastPct = 0;
        m_fields->completed = false;
        int best = readBestPercent(this);
        m_fields->sessionBestPct = std::max(m_fields->sessionBestPct, best);
        ObsManager::get().onAttemptStart(this->m_attempts, m_fields->sessionBestPct);
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        if (paimon::isRuntimeShuttingDown() || !m_fields->initialized) return;

        int pct = readCurrentPercent(this);
        if (pct != m_fields->lastPct) {
            m_fields->lastPct = pct;
            ObsManager::get().onProgressUpdate(pct, m_fields->sessionBestPct);
            if (pct > m_fields->sessionBestPct && pct > 0) {
                if (!this->m_isPracticeMode) {
                    m_fields->sessionBestPct = pct;
                }
                ObsManager::get().onNewBest(pct, this->m_isPracticeMode);
            }
        }

        if (this->m_collectedItems) {
            int coins = static_cast<int>(this->m_collectedItems->count());
            if (coins > m_fields->lastCoinCount) {
                m_fields->lastCoinCount = coins;
                ObsManager::get().onCoinCollected();
            }
        }
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool wasDead = this->m_playerDied;
        PlayLayer::destroyPlayer(player, object);
        if (paimon::isRuntimeShuttingDown() || !m_fields->initialized) return;
        if (!wasDead && this->m_playerDied) {
            ObsManager::get().onPlayerDeath(readCurrentPercent(this), this->m_isPracticeMode);
        }
    }

    void levelComplete() {
        PlayLayer::levelComplete();
        if (paimon::isRuntimeShuttingDown() || !m_fields->initialized) return;
        if (!m_fields->completed) {
            m_fields->completed = true;
            ObsManager::get().onLevelComplete(this->m_isPracticeMode);
        }
    }

    void onQuit() {
        ObsManager::get().onExitLevel();
        PlayLayer::onQuit();
    }
};

class $modify(PaimonObsBaseGameLayer, GJBaseGameLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPost("GJBaseGameLayer::handleButton", geode::Priority::Late);
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
        if (paimon::isRuntimeShuttingDown()) return;
        if (paimon::getLivePlayLayer()) {
            ObsManager::get().onPlayerInput(!isPlayer1, down);
        }
    }
};

class $modify(PaimonObsPauseLayer, PauseLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPost("PauseLayer::customSetup", geode::Priority::Late);
        (void)self.setHookPriorityPost("PauseLayer::onResume", geode::Priority::Late);
    }

    void customSetup() {
        PauseLayer::customSetup();
        if (!paimon::isRuntimeShuttingDown()) {
            ObsManager::get().onSceneChanged("pause");
        }
    }

    void onResume(CCObject* sender) {
        if (!paimon::isRuntimeShuttingDown()) {
            ObsManager::get().onSceneChanged("gameplay");
        }
        PauseLayer::onResume(sender);
    }
};

class $modify(PaimonObsEditorLayer, LevelEditorLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPost("LevelEditorLayer::init", geode::Priority::Late);
    }

    bool init(GJGameLevel* level, bool noUI) {
        if (!LevelEditorLayer::init(level, noUI)) return false;
        if (!paimon::isRuntimeShuttingDown()) {
            ObsManager::get().onSceneChanged("editor");
        }
        this->addOnExitCallback([] {
            if (!paimon::isRuntimeShuttingDown()) {
                ObsManager::get().onSceneChanged("menu");
            }
            return true;
        });
        return true;
    }
};

class $modify(PaimonObsMenuLayer, MenuLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPost("MenuLayer::init", geode::Priority::Late);
    }

    bool init() {
        if (!MenuLayer::init()) return false;
        if (!paimon::isRuntimeShuttingDown()) {
            ObsManager::get().init();
            ObsManager::get().onSceneChanged("menu");
        }
        return true;
    }
};

class $modify(PaimonObsDirector, CCDirector) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("cocos2d::CCDirector::drawScene", geode::Priority::VeryEarly);
    }

    void drawScene() {
        if (!paimon::isRuntimeShuttingDown()) {
            ObsManager::get().beginFrameExclusion();
        }
        CCDirector::drawScene();
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
        if (!paimon::isRuntimeShuttingDown()) {
            ObsManager::get().onPreSwapBeforeCursor();
            ObsManager::get().onPreSwapAfterCursor();
            ObsManager::get().endFrameExclusionRedraw();
            ObsManager::get().onPostSwap();
        }
#endif
    }
};

$execute {
    auto* mod = Mod::get();
    if (!mod) return;

    auto bindKey = [&](char const* settingId, auto fn) {
        if (!mod->hasSetting(settingId)) return;
        KeybindSettingPressedEventV3(mod, settingId).listen(
            [fn](Keybind const&, bool down, bool repeat, double) {
                if (!down || repeat || paimon::isRuntimeShuttingDown()) return;
                Loader::get()->queueInMainThread([fn]() {
                    if (!paimon::isRuntimeShuttingDown()) fn();
                });
            }
        ).leak();
    };

    bindKey("obs-studio-keybind", []() { ObsStudioPopup::toggle(); });
    bindKey("obs-record-keybind", []() { ObsManager::get().toggleRecording(); });
    bindKey("obs-pause-record-keybind", []() { ObsManager::get().togglePauseRecording(); });
    bindKey("obs-stream-keybind", []() { ObsManager::get().toggleStreaming(); });
    bindKey("obs-clip-keybind", []() { ObsManager::get().saveManualSmartClip(); });
    bindKey("obs-replay-toggle-keybind", []() { ObsManager::get().toggleReplayBuffer(); });
    bindKey("obs-mute-mic-keybind", []() { ObsManager::get().toggleMicMute(); });
    bindKey("obs-snapshot-keybind", []() { ObsManager::get().takeSnapshot(); });

    if (mod->hasSetting("obs-ptt-keybind")) {
        KeybindSettingPressedEventV3(mod, "obs-ptt-keybind").listen(
            [](Keybind const&, bool down, bool repeat, double) {
                if (repeat || paimon::isRuntimeShuttingDown()) return;
                ObsManager::get().setPushToTalk(down);
            }
        ).leak();
    }
}
