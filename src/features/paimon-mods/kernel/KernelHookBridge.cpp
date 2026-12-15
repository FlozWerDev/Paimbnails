#include "PaimonKernel.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../framework/HookConventions.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/CCKeyboardDispatcher.hpp>
#include <Geode/modify/CreatorLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/GJGarageLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/modify/LevelSearchLayer.hpp>
#include <Geode/modify/LevelSelectLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/ProfilePage.hpp>

using namespace geode::prelude;

namespace {

char const* safeHotkeyName(enumKeyCodes key) {
    switch (key) {
        case KEY_F2: return "F2";
        case KEY_F3: return "F3";
        case KEY_F4: return "F4";
        case KEY_F6: return "F6";
        case KEY_F7: return "F7";
        case KEY_F8: return "F8";
        case KEY_H:  return "H";
        case KEY_J:  return "J";
        case KEY_K:  return "K";
        case KEY_M:  return "M";
        case KEY_N:  return "N";
        case KEY_V:  return "V";
        case KEY_B:  return "B";
        default:     return nullptr;
    }
}

class $modify(PaimonKernelMenuHook, MenuLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "MenuLayer::init");
    }

    bool init() {
        if (!MenuLayer::init()) return false;
        // boot reads every .pmod. the loading screen cannot dismiss until init
        // returns, so the disk walk waits until the menu is on screen.
        this->scheduleOnce(schedule_selector(PaimonKernelMenuHook::deferredBoot), 0.05f);
        return true;
    }

    void deferredBoot(float) {
        if (paimon::isRuntimeShuttingDown()) return;
        auto& k = paimon::mods::PaimonKernel::get();
        if (k.isPreviewStageActive()) return;
        k.boot();
        k.onSceneLayerEntered("MenuLayer", this);
        if (k.hasEvent(paimon::mods::EVT_MENU_OPENED)) {
            k.dispatchEvent({paimon::mods::EVT_MENU_OPENED, "", 0.0});
        }
    }
};

class $modify(PaimonKernelGarageHook, GJGarageLayer) {
    bool init() {
        if (!GJGarageLayer::init()) return false;
        auto& k = paimon::mods::PaimonKernel::get();
        if (k.isPreviewStageActive()) return true;
        k.onSceneLayerEntered("GJGarageLayer", this);
        if (k.hasEvent(paimon::mods::EVT_GARAGE_OPENED)) {
            k.dispatchEvent({paimon::mods::EVT_GARAGE_OPENED, "", 0.0});
        }
        return true;
    }
};

class $modify(PaimonKernelCreatorHook, CreatorLayer) {
    bool init() {
        if (!CreatorLayer::init()) return false;
        auto& k = paimon::mods::PaimonKernel::get();
        if (k.isPreviewStageActive()) return true;
        k.onSceneLayerEntered("CreatorLayer", this);
        if (k.hasEvent(paimon::mods::EVT_CREATOR_OPENED)) {
            k.dispatchEvent({paimon::mods::EVT_CREATOR_OPENED, "", 0.0});
        }
        return true;
    }
};

class $modify(PaimonKernelSearchHook, LevelSearchLayer) {
    bool init(int type) {
        if (!LevelSearchLayer::init(type)) return false;
        auto& k = paimon::mods::PaimonKernel::get();
        if (k.isPreviewStageActive()) return true;
        k.onSceneLayerEntered("LevelSearchLayer", this);
        if (k.hasEvent(paimon::mods::EVT_SEARCH_OPENED)) {
            k.dispatchEvent({paimon::mods::EVT_SEARCH_OPENED, "", 0.0});
        }
        return true;
    }
};

class $modify(PaimonKernelLevelSelectHook, LevelSelectLayer) {
    bool init(int page) {
        if (!LevelSelectLayer::init(page)) return false;
        auto& k = paimon::mods::PaimonKernel::get();
        if (k.isPreviewStageActive()) return true;
        k.onSceneLayerEntered("LevelSelectLayer", this);
        return true;
    }
};

class $modify(PaimonKernelEditorHook, LevelEditorLayer) {
    bool init(GJGameLevel* level, bool noUI) {
        if (!LevelEditorLayer::init(level, noUI)) return false;
        auto& k = paimon::mods::PaimonKernel::get();
        k.onSceneLayerEntered("LevelEditorLayer", this);
        if (k.hasEvent(paimon::mods::EVT_EDITOR_OPENED)) {
            k.dispatchEvent({paimon::mods::EVT_EDITOR_OPENED, "", 0.0});
        }
        return true;
    }
};

class $modify(PaimonKernelPlayHook, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        auto& k = paimon::mods::PaimonKernel::get();
        k.onSceneLayerEntered("PlayLayer", this);
        k.onPlayLayerInit(this);
        return true;
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        paimon::mods::PaimonKernel::get().onPlayLayerUpdate(this, dt);
    }

    void destroyPlayer(PlayerObject* player, GameObject* obj) {
        paimon::mods::PaimonKernel::get().onPlayLayerDeath(this);
        PlayLayer::destroyPlayer(player, obj);
    }

    void levelComplete() {
        auto& k = paimon::mods::PaimonKernel::get();
        if (k.isSafeModeActive()) {
            this->m_isTestMode = true;
        }
        if (k.hasEvent(paimon::mods::EVT_LEVEL_COMPLETED)) {
            k.dispatchEvent({paimon::mods::EVT_LEVEL_COMPLETED, "", 100.0});
        }
        PlayLayer::levelComplete();
    }

    void onQuit() {
        paimon::mods::PaimonKernel::get().onPlayLayerExit();
        PlayLayer::onQuit();
    }
};

class $modify(PaimonKernelBaseGameHook, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        if (down && isPlayer1 && button == 1) {
            auto& k = paimon::mods::PaimonKernel::get();
            if (k.hasEvent(paimon::mods::EVT_PLAYER_JUMP)) {
                k.onPlayLayerJump();
            }
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }
};

class $modify(PaimonKernelPauseHook, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto& k = paimon::mods::PaimonKernel::get();
        k.onSceneLayerEntered("PauseLayer", this);
        if (k.hasEvent(paimon::mods::EVT_PAUSE_OPENED)) {
            k.dispatchEvent({paimon::mods::EVT_PAUSE_OPENED, "", 0.0});
        }
    }
};

class $modify(PaimonKernelLevelInfoHook, LevelInfoLayer) {
    bool init(GJGameLevel* level, bool challenge) {
        if (!LevelInfoLayer::init(level, challenge)) return false;
        auto& k = paimon::mods::PaimonKernel::get();
        k.onSceneLayerEntered("LevelInfoLayer", this);
        if (k.hasEvent(paimon::mods::EVT_LEVEL_INFO_OPENED)) {
            k.dispatchEvent({paimon::mods::EVT_LEVEL_INFO_OPENED, "", 0.0});
        }
        return true;
    }
};

class $modify(PaimonKernelProfileHook, ProfilePage) {
    bool init(int accountID, bool ownProfile) {
        if (!ProfilePage::init(accountID, ownProfile)) return false;
        auto& k = paimon::mods::PaimonKernel::get();
        k.onSceneLayerEntered("ProfilePage", this);
        if (k.hasEvent(paimon::mods::EVT_PROFILE_OPENED)) {
            k.dispatchEvent({paimon::mods::EVT_PROFILE_OPENED, "", 0.0});
        }
        return true;
    }
};

class $modify(PaimonKernelKeyHook, CCKeyboardDispatcher) {
    bool dispatchKeyboardMSG(enumKeyCodes key, bool isKeyDown, bool isKeyRepeat, double t) {
        if (isKeyDown && !isKeyRepeat) {
            auto& k = paimon::mods::PaimonKernel::get();
            if (k.hasEvent(paimon::mods::EVT_KEY_PRESSED)) {
                if (char const* name = safeHotkeyName(key)) {
                    k.onKeyPressed(name);
                }
            }
        }
        return CCKeyboardDispatcher::dispatchKeyboardMSG(key, isKeyDown, isKeyRepeat, t);
    }
};

} // namespace
