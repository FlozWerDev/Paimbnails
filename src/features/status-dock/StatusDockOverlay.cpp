#include "StatusDock.hpp"

#include "../../core/modules/ModuleRegistry.hpp"
#include "../../utils/ActivePauseLayer.hpp"
#include "../../utils/MainThreadDelay.hpp"
#include "../../utils/SafeNodeHandle.hpp"

#include <Geode/binding/LevelInfoLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/loader/Event.hpp>
#include <Geode/loader/SettingV3.hpp>

using namespace geode::prelude;

namespace paimon::statusdock {

namespace {

// true only while the current pause was opened by toggleDockAnywhere(), so a
// second toggle can resume instead of leaving the player stranded in pause.
bool s_pausedByDock = false;

bool settingBool(char const* key, bool fallback) {
    auto* mod = Mod::get();
    if (!mod || !mod->hasSetting(key)) return fallback;
    return mod->getSettingValue<bool>(key);
}

CCNode* ensureDock(CCNode* host, int zOrder) {
    if (!host) return nullptr;
    if (auto* existing = findDockIn(host)) return existing;
    auto* dock = createDock();
    if (!dock) return nullptr;
    host->addChild(dock, zOrder);
    relayoutDock(dock);
    return dock;
}

bool dockIsEphemeral(CCNode* dock, CCNode* scene) {
    // attached straight to the scene (gameplay without auto-pause, editor):
    // closing the panel removes it so no pill floats over the action.
    return dock && scene && dock->getParent() == scene;
}

// pauseGame() may take a frame to present its PauseLayer. Until it shows up
// the dock sits on the scene; move it under the pause layer as soon as it
// appears, or drop it if the player already resumed without us.
void migrateDockToPauseLayer(WeakRef<CCNode> weakDock, int triesLeft) {
    auto dockRef = weakDock.lock();
    auto* dock = dockRef.data();
    if (!dock) {
        s_pausedByDock = false;
        return;
    }
    if (auto* pauseLayer = paimon::findOpenPauseLayerInScene()) {
        dock->removeFromParentAndCleanup(true);
        pauseLayer->addChild(dock, 280);
        relayoutDock(dock);
        return;
    }
    auto* playLayer = PlayLayer::get();
    if (!playLayer || !playLayer->m_isPaused) {
        s_pausedByDock = false;
        dock->removeFromParentAndCleanup(true);
        return;
    }
    if (triesLeft > 0) {
        scheduleMainThreadDelay(0.05f, [weakDock, triesLeft]() {
            migrateDockToPauseLayer(weakDock, triesLeft - 1);
        });
    } else {
        s_pausedByDock = false;
    }
}

} // namespace

void toggleDockAnywhere() {
    if (!paimon::modules::isEnabled("paimbnails.statusdock.menu")) return;

    auto* director = CCDirector::get();
    auto* scene = director ? director->getRunningScene() : nullptr;
    if (!scene) return;

    // the level screen keeps its vanilla look: no dock there, not even on key.
    if (!paimon::findOpenPauseLayerInScene() && paimon::safeGetChildByType<LevelInfoLayer>(scene, 0)) return;

    if (auto* dock = findDockIn(scene)) {
        bool const wasOpen = dockPanelOpen(dock);
        setDockPanelOpen(dock, !wasOpen);
        if (wasOpen) {
            bool const resume = s_pausedByDock;
            s_pausedByDock = false;
            if (resume) {
                // resume through the pause layer button path; this destroys
                // the pause layer (and the dock inside it), so nothing after.
                if (auto* pauseLayer = paimon::findOpenPauseLayerInScene()) {
                    pauseLayer->onResume(nullptr);
                    return;
                }
            }
            if (dockIsEphemeral(dock, scene)) dock->removeFromParentAndCleanup(true);
        }
        return;
    }

    // no dock on screen: spawn one on the topmost useful host.
    s_pausedByDock = false;
    auto* pauseLayer = paimon::findOpenPauseLayerInScene();
    auto* playLayer = PlayLayer::get();

    bool const autoPause = !pauseLayer && playLayer && !playLayer->m_isPaused
        && settingBool("status-dock-auto-pause", true);
    if (autoPause) {
        playLayer->pauseGame(true);
        s_pausedByDock = true;
        pauseLayer = paimon::findOpenPauseLayerInScene();
    }

    CCNode* host = pauseLayer ? static_cast<CCNode*>(pauseLayer) : scene;
    int const zOrder = pauseLayer ? 280 : 9999;
    if (auto* dock = ensureDock(host, zOrder)) {
        setDockPanelOpen(dock, true);
        if (autoPause && !pauseLayer) {
            migrateDockToPauseLayer(WeakRef<CCNode>(dock), 10);
        }
    }
}

} // namespace paimon::statusdock

$execute {
    // mouse/scroll extended binds reach this same event via ExtendedKeybind.
    KeybindSettingPressedEventV3(Mod::get(), "status-dock-keybind").listen(
        +[](Keybind const&, bool down, bool repeat, double) {
            if (!down || repeat) return;
            paimon::statusdock::toggleDockAnywhere();
        }
    ).leak();
}
