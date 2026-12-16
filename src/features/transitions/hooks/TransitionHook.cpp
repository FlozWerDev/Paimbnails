#include <Geode/Geode.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/GameManager.hpp>
#include <exception>
#include "../services/LevelEntryEffects.hpp"
#include "../services/TransitionManager.hpp"
#include "../services/DynamicTransitionManager.hpp"
#include "../services/NativeSceneNavigation.hpp"
#include "../ui/CustomTransitionScene.hpp"
#include "../ui/DynamicTransitionScene.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

using namespace geode::prelude;

static std::atomic<bool> s_applying{false};

static std::atomic<bool> s_gameReady{false};

struct ApplyingGuard {
    ApplyingGuard()  { s_applying.store(true); }
    ~ApplyingGuard() { s_applying.store(false); }
    ApplyingGuard(ApplyingGuard const&) = delete;
    ApplyingGuard& operator=(ApplyingGuard const&) = delete;
};

static CCScene* unwrapTransition(CCTransitionScene* trans) {
    if (trans && trans->m_pInScene) return trans->m_pInScene;
    return nullptr;
}

// compare exact dynamic types. a third-party subclass is never ours to replace.
static bool isVanillaTransition(CCTransitionScene* trans) {
    if (!trans) return false;
    auto const& type = typeid(*trans);
    return type == typeid(CCTransitionScene) || type == typeid(CCTransitionFade) ||
        type == typeid(CCTransitionCrossFade) || type == typeid(CCTransitionMoveInL) ||
        type == typeid(CCTransitionMoveInR) || type == typeid(CCTransitionMoveInT) ||
        type == typeid(CCTransitionMoveInB) || type == typeid(CCTransitionSlideInL) ||
        type == typeid(CCTransitionSlideInR) || type == typeid(CCTransitionSlideInT) ||
        type == typeid(CCTransitionSlideInB) || type == typeid(CCTransitionShrinkGrow) ||
        type == typeid(CCTransitionRotoZoom) || type == typeid(CCTransitionJumpZoom) ||
        type == typeid(CCTransitionFlipX) || type == typeid(CCTransitionFlipY) ||
        type == typeid(CCTransitionFlipAngular) || type == typeid(CCTransitionZoomFlipX) ||
        type == typeid(CCTransitionZoomFlipY) || type == typeid(CCTransitionZoomFlipAngular) ||
        type == typeid(CCTransitionFadeTR) || type == typeid(CCTransitionFadeBL) ||
        type == typeid(CCTransitionFadeUp) || type == typeid(CCTransitionFadeDown) ||
        type == typeid(CCTransitionTurnOffTiles) || type == typeid(CCTransitionSplitCols) ||
        type == typeid(CCTransitionSplitRows) || type == typeid(CCTransitionPageTurn) ||
        type == typeid(CCTransitionProgressRadialCW) || type == typeid(CCTransitionProgressRadialCCW) ||
        type == typeid(CCTransitionProgressInOut) || type == typeid(CCTransitionProgressOutIn) ||
        type == typeid(CCTransitionProgressHorizontal) || type == typeid(CCTransitionProgressVertical);
}

static bool canIntercept() {
    if (s_applying) return false;
    if (!s_gameReady) return false;
    auto* director = CCDirector::get();
    if (typeinfo_cast<CCTransitionScene*>(director->getRunningScene())) return false;
    if (director->getNextScene()) return false;
    return true;
}

// detect playlayer destinations so levelentryconfig can override the global preset.
static bool destContainsPlayLayer(CCScene* scene) {
    return paimon::safeGetChildByType<PlayLayer>(scene, 0) != nullptr;
}

static TransitionConfig selectConfig(CCScene* destScene) {
    auto& tm = TransitionManager::get();
    if (tm.hasLevelEntryConfig() && destContainsPlayLayer(destScene)) {
        return tm.getLevelEntryConfig();
    }
    return tm.getGlobalConfig();
}

static CCScene* createTransitionSafe(
    CCScene* realDest,
    TransitionConfig const& cfg,
    bool isPush = false)
{
    auto& tm = TransitionManager::get();
    if (!realDest) return nullptr;
    if (tm.isCustomSafeModeTripped()) {
        auto fallbackCfg = cfg;
        fallbackCfg.type = TransitionType::Fade;
        auto* fallback = tm.createNativeTransition(fallbackCfg, realDest);
        return fallback ? static_cast<CCScene*>(fallback) : realDest;
    }

    auto* trans = tm.createTransition(cfg, realDest, isPush);
    if (trans) return trans;

    tm.tripCustomSafeMode("createTransition returned nullptr");
    log::warn("[TransitionHook] createTransition returned nullptr, falling back");

    auto fallbackCfg = cfg;
    fallbackCfg.type = TransitionType::Fade;
    auto* fallback = tm.createNativeTransition(fallbackCfg, realDest);
    return fallback ? static_cast<CCScene*>(fallback) : realDest;
}

class $modify(PaimonDirector, CCDirector) {
    static void onModify(auto& self) {
        if (self.setHookPriorityBeforePre(
                "cocos2d::CCDirector::replaceScene",
                "undefined0.smooth-level-enter"
            ).isErr()) {
            (void)self.setHookPriorityPre(
                "cocos2d::CCDirector::replaceScene",
                geode::Priority::VeryEarly
            );
        }
        (void)self.setHookPriorityPre("cocos2d::CCDirector::pushScene", geode::Priority::VeryEarly);
        (void)self.setHookPriorityPre("cocos2d::CCDirector::popSceneWithTransition", geode::Priority::VeryEarly);
        (void)self.setHookPriorityPre("cocos2d::CCDirector::popScene", geode::Priority::VeryEarly);
    }

    bool replaceSceneOrFallback(CCScene* target, CCScene* original, char const* label) {
        if (CCDirector::replaceScene(target)) return true;
        if (target == original || m_pNextScene) return false;
        log::warn("[TransitionHook] {} transition was rejected; falling back to native scene", label);
        return CCDirector::replaceScene(original);
    }

    bool replaceScene(CCScene* scene) {
        if (!scene) return CCDirector::replaceScene(scene);

        // first menulayer pass marks the game ready.
        if (!s_gameReady) {
            bool foundMenu = paimon::safeGetChildByType<MenuLayer>(scene, 0) != nullptr;
            if (!foundMenu) {
                if (auto* trans = typeinfo_cast<CCTransitionScene*>(scene)) {
                    foundMenu = trans->m_pInScene &&
                        paimon::safeGetChildByType<MenuLayer>(trans->m_pInScene, 0) != nullptr;
                }
            }
            if (foundMenu) s_gameReady = true;
            return CCDirector::replaceScene(scene);
        }

        if (!canIntercept()) return CCDirector::replaceScene(scene);

        if (typeinfo_cast<paimon::transitions::dynamic::DynamicTransitionScene*>(scene))
            return CCDirector::replaceScene(scene);
        if (typeinfo_cast<CustomTransitionScene*>(scene)) {
            paimon::transitions::dynamic::clearHistory();
            return CCDirector::replaceScene(scene);
        }

        auto* nativeTrans = typeinfo_cast<CCTransitionScene*>(scene);
        if (nativeTrans && !isVanillaTransition(nativeTrans)) {
            paimon::transitions::dynamic::clearHistory();
            return CCDirector::replaceScene(scene);
        }

        CCScene* realDest = nativeTrans ? unwrapTransition(nativeTrans) : scene;
        if (!realDest) return CCDirector::replaceScene(scene);
        if (paimon::transitions::requiresNativeSceneNavigation(m_pRunningScene, realDest)) {
            paimon::transitions::dynamic::clearHistory();
            return CCDirector::replaceScene(scene);
        }

        Ref<CCScene> safeDest = realDest;
        {
            ApplyingGuard guard;
            if (auto* dynamic = paimon::transitions::dynamic::createTransition(realDest, false, !nativeTrans))
                return replaceSceneOrFallback(dynamic, scene, "dynamic");
        }
        if (!nativeTrans) return CCDirector::replaceScene(scene);
        if (destContainsPlayLayer(realDest) &&
            !(TransitionManager::get().isEnabled() && TransitionManager::get().hasLevelEntryConfig()) &&
            paimon::transitions::shouldUseLevelEntryTransition()) {
            ApplyingGuard guard;
            if (auto* levelTransition =
                    paimon::transitions::createLevelEntryTransition(realDest)) {
                return replaceSceneOrFallback(levelTransition, scene, "level entry");
            }
            log::warn("[TransitionHook] Level entry transition could not be created; using configured fallback");
        }

        bool leavingLevel = paimon::transitions::isLevelExitTransitionPending() ||
            destContainsPlayLayer(m_pRunningScene);
        if (!destContainsPlayLayer(realDest) && leavingLevel &&
            paimon::transitions::shouldUseLevelExitTransition()) {
            ApplyingGuard guard;
            if (auto* levelTransition =
                    paimon::transitions::createLevelExitTransition(realDest)) {
                return replaceSceneOrFallback(levelTransition, scene, "level exit");
            }
            log::warn("[TransitionHook] Level exit transition could not be created; using configured fallback");
        }

        if (!TransitionManager::get().isEnabled()) {
            return CCDirector::replaceScene(scene);
        }

        auto cfg = selectConfig(realDest);
        ApplyingGuard guard;
        auto* ourTrans = createTransitionSafe(realDest, cfg);
        return replaceSceneOrFallback(ourTrans ? ourTrans : realDest, scene, "configured");
    }

    bool pushSceneOrFallback(CCScene* target, CCScene* original, char const* label) {
        if (CCDirector::pushScene(target)) return true;
        if (target == original || m_pNextScene) return false;
        log::warn("[TransitionHook] {} push transition was rejected; falling back to native scene", label);
        return CCDirector::pushScene(original);
    }

    bool pushScene(CCScene* scene) {
        if (!scene || !canIntercept()) return CCDirector::pushScene(scene);

        if (typeinfo_cast<paimon::transitions::dynamic::DynamicTransitionScene*>(scene))
            return CCDirector::pushScene(scene);
        if (typeinfo_cast<CustomTransitionScene*>(scene)) {
            paimon::transitions::dynamic::clearHistory();
            return CCDirector::pushScene(scene);
        }

        auto* nativeTrans = typeinfo_cast<CCTransitionScene*>(scene);
        if (nativeTrans && !isVanillaTransition(nativeTrans)) {
            paimon::transitions::dynamic::clearHistory();
            return CCDirector::pushScene(scene);
        }

        CCScene* realDest = nativeTrans ? unwrapTransition(nativeTrans) : scene;
        if (!realDest) return CCDirector::pushScene(scene);
        if (paimon::transitions::requiresNativeSceneNavigation(m_pRunningScene, realDest)) {
            paimon::transitions::dynamic::clearHistory();
            return CCDirector::pushScene(scene);
        }

        Ref<CCScene> safeDest = realDest;
        {
            ApplyingGuard guard;
            if (auto* dynamic = paimon::transitions::dynamic::createTransition(realDest, false, !nativeTrans))
                return pushSceneOrFallback(dynamic, scene, "dynamic");
        }
        if (!nativeTrans) return CCDirector::pushScene(scene);
        if (destContainsPlayLayer(realDest) &&
            !(TransitionManager::get().isEnabled() && TransitionManager::get().hasLevelEntryConfig()) &&
            paimon::transitions::shouldUseLevelEntryTransition()) {
            ApplyingGuard guard;
            if (auto* levelTransition =
                    paimon::transitions::createLevelEntryTransition(realDest)) {
                return pushSceneOrFallback(levelTransition, scene, "level entry");
            }
        }

        bool leavingLevel = paimon::transitions::isLevelExitTransitionPending() ||
            destContainsPlayLayer(m_pRunningScene);
        if (!destContainsPlayLayer(realDest) && leavingLevel &&
            paimon::transitions::shouldUseLevelExitTransition()) {
            ApplyingGuard guard;
            if (auto* levelTransition =
                    paimon::transitions::createLevelExitTransition(realDest)) {
                return pushSceneOrFallback(levelTransition, scene, "level exit");
            }
        }

        if (!TransitionManager::get().isEnabled()) return CCDirector::pushScene(scene);

        auto cfg = selectConfig(realDest);
        ApplyingGuard guard;
        auto* ourTrans = createTransitionSafe(realDest, cfg, true);
        return pushSceneOrFallback(ourTrans ? ourTrans : realDest, scene, "configured");
    }

    bool popSceneWithTransition(float duration, PopTransition type) {
        if (!canIntercept()) {
            return CCDirector::popSceneWithTransition(duration, type);
        }

        auto& stack = m_pobScenesStack;
        if (!stack || stack->count() < 2) {
            return CCDirector::popSceneWithTransition(duration, type);
        }

        auto* destScene = typeinfo_cast<CCScene*>(stack->objectAtIndex(stack->count() - 2));
        if (!destScene || !m_pRunningScene || destScene == m_pRunningScene) {
            return CCDirector::popSceneWithTransition(duration, type);
        }
        if (paimon::transitions::requiresNativeSceneNavigation(m_pRunningScene, destScene)) {
            paimon::transitions::dynamic::clearHistory();
            return CCDirector::popSceneWithTransition(duration, type);
        }

        // capture fromscene before popping, so the replacement keeps the right source.
        auto* fromScene = m_pRunningScene;
        Ref<CCScene> safeFrom = fromScene;
        Ref<CCScene> safeDest = destScene;

        ApplyingGuard guard;
        bool useLevelExit = (paimon::transitions::isLevelExitTransitionPending() || destContainsPlayLayer(fromScene)) &&
            !destContainsPlayLayer(destScene) &&
            paimon::transitions::shouldUseLevelExitTransition();
        auto* dynamic = useLevelExit ? nullptr :
            paimon::transitions::dynamic::createTransition(destScene, true);
        if (!dynamic && !useLevelExit && !TransitionManager::get().isEnabled()) {
            return CCDirector::popSceneWithTransition(duration, type);
        }

        auto cfg = selectConfig(destScene);

        // build while the outgoing scene is still the source; native init
        // retains both scenes before pop edits the stack.
        CCScene* ourTrans = dynamic ? dynamic : useLevelExit
            ? static_cast<CCScene*>(paimon::transitions::createLevelExitTransition(destScene))
            : createTransitionSafe(destScene, cfg);
        if (!ourTrans) {
            return CCDirector::popSceneWithTransition(duration, type);
        }
        Ref<CCScene> safeTransition = ourTrans;
        CCDirector::popScene();

        return replaceSceneOrFallback(ourTrans, destScene, "pop");
    }

    void popScene() {
        if (!canIntercept() || !m_pobScenesStack || m_pobScenesStack->count() < 2) {
            CCDirector::popScene();
            return;
        }
        auto* destination = typeinfo_cast<CCScene*>(m_pobScenesStack->objectAtIndex(m_pobScenesStack->count() - 2));
        if (!m_pRunningScene || !destination || destination == m_pRunningScene) {
            CCDirector::popScene();
            return;
        }
        if (paimon::transitions::requiresNativeSceneNavigation(m_pRunningScene, destination)) {
            paimon::transitions::dynamic::clearHistory();
            CCDirector::popScene();
            return;
        }
        ApplyingGuard guard;
        auto* transition = paimon::transitions::dynamic::createTransition(destination, true, true);
        if (!transition) {
            CCDirector::popScene();
            return;
        }
        Ref<CCScene> safeTransition = transition;
        CCDirector::popScene();
        replaceSceneOrFallback(transition, destination, "instant pop");
    }

};

class $modify(PaimonTransitionGameManager, GameManager) {
    static void onModify(auto& self) {
        if (self.setHookPriorityBeforePre(
                "GameManager::returnToLastScene",
                "dankmeme.globed2"
            ).isErr()) {
            (void)self.setHookPriorityPre(
                "GameManager::returnToLastScene",
                geode::Priority::VeryEarly
            );
        }
    }

    void returnToLastScene(GJGameLevel* level) {
        paimon::transitions::LevelExitTransitionScope exitScope(PlayLayer::get());
        GameManager::returnToLastScene(level);
    }
};
