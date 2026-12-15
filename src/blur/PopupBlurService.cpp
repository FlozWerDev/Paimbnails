#include "PopupBlurService.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/OverlayManager.hpp>
#include "../core/Settings.hpp"
#include "../utils/EditorContext.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "../framework/compat/ModCompat.hpp"
#include "../utils/SafeNodeHandle.hpp"
#include "../utils/MainThreadDelay.hpp"
#include "PaiblurNode.hpp"
#include <algorithm>
#include <unordered_map>
#include <utility>

using namespace cocos2d;
using namespace geode::prelude;

namespace paimon::popupblur {

bool isEditorContextActive() {
    return paimon::isEditorScene();
}

struct RegistryEntry {
    Ref<CCNode> blurRef;
    paimon::SafeNodeHandle<CCNode> blurHandle;
    paimon::SafeNodeHandle<CCNode> parentHandle;
    float ageSeconds = 0.f;
    bool fadingOut = false;
};

static CCNode* liveBlur(RegistryEntry const& e) {
    return e.blurHandle.get();
}

// parent liveness guard: never walk or detach a node after its parent dies.
static bool parentAlive(RegistryEntry const& e) {
    return e.parentHandle.get() != nullptr;
}

static std::unordered_map<CCNode*, RegistryEntry>& blurRegistry() {
    static auto* map = new std::unordered_map<CCNode*, RegistryEntry>();
    return *map;
}

static void updateBlurVisibility() {
    CCNode* top = nullptr;
    for (auto const& [key, entry] : blurRegistry()) {
        auto* blur = liveBlur(entry);
        if (!blur || entry.fadingOut || !parentAlive(entry) || !blur->getParent()) continue;
        if (!top || blur->getZOrder() > top->getZOrder() ||
            (blur->getZOrder() == top->getZOrder() &&
                blur->getOrderOfArrival() > top->getOrderOfArrival())) {
            top = blur;
        }
    }
    for (auto& [key, entry] : blurRegistry()) {
        if (auto* blur = liveBlur(entry); blur && !entry.fadingOut) blur->setVisible(blur == top);
    }
}

class WatchdogTarget : public cocos2d::CCObject {
public:
    void tick(float dt);
};

static bool g_watchdogScheduled = false;

static WatchdogTarget* getWatchdogTarget() {
    static WatchdogTarget* target = []() {
        auto* t = new WatchdogTarget();
        t->autorelease();
        t->retain();
        return t;
    }();
    return target;
}

static void fadeAndRemoveBlurNode(CCNode* blur, paimon::SafeNodeHandle<CCNode> parentHandle, float duration) {
    if (!blur || !blur->getParent()) return;
    auto* parent = parentHandle.get();
    if (!parent || blur->getParent() != parent) return;
    blur->stopAllActions();
    if (duration <= 0.01f) {
        blur->removeFromParent();
        return;
    }
    paimon::SafeNodeHandle<CCNode> blurHandle{blur};
    blur->runAction(CCFadeTo::create(duration, 0));
    paimon::scheduleMainThreadDelay(duration, [blurHandle, parentHandle]() {
        if (paimon::isRuntimeShuttingDown()) return;
        auto* node = blurHandle.get();
        auto* owner = parentHandle.get();
        if (node && owner && node->getParent() == owner) {
            node->removeFromParent();
        }
    });
}

static void scheduleWatchdogIfNeeded() {
    if (g_watchdogScheduled) return;
    auto* director = CCDirector::get();
    if (!director) return;
    auto* scheduler = director->getScheduler();
    if (!scheduler) return;
    scheduler->scheduleSelector(
        schedule_selector(WatchdogTarget::tick),
        getWatchdogTarget(),
        0.25f,
        false
    );
    g_watchdogScheduled = true;
}

static void unscheduleWatchdogIfIdle() {
    if (!g_watchdogScheduled) return;
    if (!blurRegistry().empty()) return;
    auto* director = CCDirector::get();
    if (!director) return;
    auto* scheduler = director->getScheduler();
    if (!scheduler) return;
    scheduler->unscheduleSelector(
        schedule_selector(WatchdogTarget::tick),
        getWatchdogTarget()
    );
    g_watchdogScheduled = false;
}

static CCNode* findSceneRoot(CCNode* node) {
    if (!node) return nullptr;
    CCNode* cur = node;
    while (cur->getParent()) cur = cur->getParent();
    return cur;
}

static bool popupStillChildOf(CCNode* parent, CCNode* popupPtr) {
    if (!parent || !popupPtr) return false;
    auto* children = parent->getChildren();
    if (!children) return false;
    for (auto* child : CCArrayExt<CCObject*>(children)) {
        if (child == popupPtr) return true;
    }
    return false;
}

void WatchdogTarget::tick(float dt) {
    if (paimon::isRuntimeShuttingDown()) {
        unscheduleWatchdogIfIdle();
        return;
    }
    auto& reg = blurRegistry();
    if (reg.empty()) {
        unscheduleWatchdogIfIdle();
        return;
    }

    auto* director = CCDirector::get();
    auto* runningScene = director ? director->getRunningScene() : nullptr;

    std::vector<CCNode*> toRemoveFromRegistry;
    std::vector<std::pair<CCNode*, paimon::SafeNodeHandle<CCNode>>> toFadeBlurs;
    std::vector<CCNode*> toInstantRemoveBlurs;

    for (auto& [popupKey, entry] : reg) {
        entry.ageSeconds += dt;

        CCNode* blur = liveBlur(entry);
        if (!blur) {
            toRemoveFromRegistry.push_back(popupKey);
            continue;
        }
        if (!parentAlive(entry) || !blur->getParent()) {
            toRemoveFromRegistry.push_back(popupKey);
            continue;
        }

        if (runningScene) {
            CCNode* blurScene = findSceneRoot(blur);
            auto* overlayMgr = static_cast<CCNode*>(geode::OverlayManager::get());
            if (blurScene && blurScene != runningScene && blurScene != overlayMgr) {
                toInstantRemoveBlurs.push_back(blur);
                toRemoveFromRegistry.push_back(popupKey);
                continue;
            }
        }

        if (entry.fadingOut) continue;

        CCNode* parent = blur->getParent();

        bool popupPresent = popupStillChildOf(parent, popupKey);
        if (!popupPresent && entry.ageSeconds > 0.2f) {
            toFadeBlurs.push_back({blur, entry.parentHandle});
            entry.fadingOut = true;
            continue;
        }
    }

    for (auto* b : toInstantRemoveBlurs) {
        if (b && b->getParent()) b->removeFromParent();
    }
    for (auto& [b, parentHandle] : toFadeBlurs) {
        fadeAndRemoveBlurNode(b, parentHandle, 0.18f);
    }
    for (auto* k : toRemoveFromRegistry) {
        reg.erase(k);
    }
    if (!toRemoveFromRegistry.empty() || !toFadeBlurs.empty()) updateBlurVisibility();

    if (reg.empty()) {
        unscheduleWatchdogIfIdle();
    }
}

Config getConfig() {
    Config cfg;
    cfg.enabled = paimon::settings::popupblur::enabled();
    cfg.intensity = std::max(0.1f, static_cast<float>(paimon::settings::popupblur::intensity()));
    cfg.darkness = std::clamp(static_cast<float>(paimon::settings::popupblur::darkness()), 0.0f, 1.0f);
    return cfg;
}

static cocos2d::CCNode* applyPaiblurDynamic(CCNode* popup, CCNode* parent, Config const& cfg) {
    if (!popup || !parent) return nullptr;
    auto* director = CCDirector::get();
    if (!director) return nullptr;
    auto winSize = director->getWinSize();
    if (winSize.width <= 0.f || winSize.height <= 0.f) return nullptr;

    auto* paiblur = paimon::paiblur::PaiblurNode::create(winSize, cfg.intensity, cfg.darkness);
    if (!paiblur) return nullptr;

    parent->addChild(paiblur, popup->getZOrder() - 1);

    RegistryEntry entry;
    entry.blurRef = Ref<CCNode>(paiblur);
    entry.blurHandle = paiblur;
    entry.parentHandle = parent;
    entry.ageSeconds = 0.f;
    entry.fadingOut = false;
    blurRegistry()[popup] = std::move(entry);
    updateBlurVisibility();
    scheduleWatchdogIfNeeded();

    float fadeDuration = std::clamp(
        static_cast<float>(paimon::settings::popupblur::fadeDuration()),
        0.0f, 1.0f);
    paiblur->fadeIn(fadeDuration);

    return paiblur;
}

bool captureAndApply(CCNode* popup) {
    if (!popup) return false;
    auto cfg = getConfig();
    if (!cfg.enabled) return false;
    return captureAndApplyWithConfig(popup, cfg);
}

void keepBehindPopup(CCNode* popup) {
    if (!popup) return;
    auto it = blurRegistry().find(popup);
    if (it == blurRegistry().end() || it->second.fadingOut) return;
    CCNode* blur = liveBlur(it->second);
    if (!blur || !parentAlive(it->second) || !blur->getParent()) return;
    int const z = popup->getZOrder() - 1;
    if (blur->getZOrder() != z) {
        blur->getParent()->reorderChild(blur, z);
    }
    updateBlurVisibility();
}

bool captureAndApplyWithConfig(CCNode* popup, Config cfg) {
    if (!popup) return false;

    if (isEditorContextActive()) return false;

    if (paimon::compat::ModCompat::externalGlobalBlurActive()) {
        return false;
    }

    auto* parent = popup->getParent();
    if (!parent) return false;

    cleanup(popup);

    if (applyPaiblurDynamic(popup, parent, cfg)) {
        return true;
    }

    log::warn("[PopupBlur] Paiblur unavailable; popup blur skipped");
    return false;
}

static void cleanupImpl(CCNode* popup, float fadeDuration) {
    if (!popup) return;

    auto& reg = blurRegistry();
    auto it = reg.find(popup);
    if (it == reg.end()) return;

    // move the entry out before erasing so its ref stays valid.
    RegistryEntry entry = std::move(it->second);
    reg.erase(it);
    unscheduleWatchdogIfIdle();

    updateBlurVisibility();

    CCNode* blurNode = liveBlur(entry);
    // drop freed/orphaned nodes without touching their dangling parent.
    if (!blurNode || !parentAlive(entry) || !blurNode->getParent()) return;

    if (fadeDuration <= 0.01f) {
        auto parentHandle = entry.parentHandle;
        auto blurHandle = entry.blurHandle;
        Ref<CCNode> keepAlive = Ref<CCNode>(blurNode);
        Loader::get()->queueInMainThread([keepAlive, parentHandle, blurHandle]() {
            if (paimon::isRuntimeShuttingDown()) return;
            auto* node = keepAlive.data();
            auto* owner = parentHandle.get();
            if (node && owner && node->getParent() == owner) {
                node->removeFromParent();
            }
        });
        return;
    }

    fadeAndRemoveBlurNode(blurNode, entry.parentHandle, fadeDuration);
}

void cleanup(CCNode* popup) {
    cleanupImpl(popup, 0.f);
}

void cleanupWithFade(CCNode* popup, float duration) {
    cleanupImpl(popup, duration);
}

void cleanupAllActive(float fadeDuration) {
    auto& reg = blurRegistry();
    if (reg.empty()) return;

    // fade only live parents; reg.clear() disposes orphaned entries safely.
    std::vector<std::pair<Ref<CCNode>, paimon::SafeNodeHandle<CCNode>>> toFade;
    toFade.reserve(reg.size());
    for (auto& [_, entry] : reg) {
        CCNode* blur = liveBlur(entry);
        if (blur && parentAlive(entry) && blur->getParent()) {
            toFade.push_back({Ref<CCNode>(blur), entry.parentHandle});
        }
    }
    reg.clear();
    unscheduleWatchdogIfIdle();

    for (auto& [ref, parentHandle] : toFade) {
        fadeAndRemoveBlurNode(ref.data(), parentHandle, fadeDuration);
    }
}

static void fadeBlurNode(CCNode* blur, bool hide, float duration) {
    if (!blur) return;
    GLubyte target = hide ? 0 : 255;
    float dur = std::max(0.f, duration);

    // fade opacity; paiblurnode derives blur radius from it. avoid dynamic_cast.
    if (auto* rgba = typeinfo_cast<CCNodeRGBA*>(blur)) {
        rgba->stopAllActions();
        if (dur <= 0.01f) {
            rgba->setOpacity(target);
            rgba->setVisible(true); // keep in tree; opacity alone drives draw
            return;
        }
        rgba->setVisible(true);
        rgba->runAction(CCFadeTo::create(dur, target));
        return;
    }

    blur->setVisible(!hide);
}

void setLivePreviewMode(CCNode* popup, bool active, float duration) {
    if (!popup) return;

    auto& reg = blurRegistry();
    auto it = reg.find(popup);
    if (it != reg.end() && !it->second.fadingOut) {
        if (CCNode* blur = liveBlur(it->second)) {
            if (parentAlive(it->second) && blur->getParent()) {
                fadeBlurNode(blur, active, duration);
            }
        }
    }

    // also hunt sibling/scene children to cover reparent races and external keys.
    auto fadeMatching = [&](CCNode* parent) {
        if (!parent) return;
        auto* kids = parent->getChildren();
        if (!kids) return;
        for (auto* child : CCArrayExt<CCNode*>(kids)) {
            if (!child) continue;
            auto id = std::string(child->getID());
            if (id.find("paiblur") != std::string::npos ||
                id.find("popup-blur") != std::string::npos) {
                fadeBlurNode(child, active, duration);
            }
        }
    };

    fadeMatching(popup->getParent());
    if (auto* dir = CCDirector::get()) {
        fadeMatching(dir->getRunningScene());
    }
}

}
