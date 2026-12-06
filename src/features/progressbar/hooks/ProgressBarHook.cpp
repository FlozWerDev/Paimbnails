#include <Geode/Geode.hpp>
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../framework/HookConventions.hpp"
#include <Geode/cocos/layers_scenes_transitions_nodes/CCTransition.h>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>

#include "../services/ProgressBarManager.hpp"
#include "../ui/ProgressBarConfigPopup.hpp"
#include "../../gameplay-performance/GameplayPerformance.hpp"
#include "../../pause-tools/PauseTools.hpp"
#include "../../../utils/SpriteHelper.hpp"

using namespace geode::prelude;
using namespace cocos2d;

// registered with the global scheduler so it keeps ticking even while gameplay is paused.
class ProgressBarTicker : public CCNode {
public:
    static ProgressBarTicker* create() {
        auto* ret = new ProgressBarTicker();
        if (ret && ret->init()) { ret->autorelease(); return ret; }
        delete ret;
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        this->setID("paimon-progressbar-ticker"_spr);
        return true;
    }

    void update(float) override {
        if (paimon::isRuntimeShuttingDown()) return;
        if (paimon::gameplayperf::isOptionActive(
                paimon::gameplayperf::kModVisualsModuleId)) return;
        auto* dir = CCDirector::get();
        if (!dir || dir->getNextScene()) return;
        auto* scene = dir->getRunningScene();
        if (!scene || typeinfo_cast<CCTransitionScene*>(scene)) return;
        auto* pl = PlayLayer::get();
        if (!pl) return;
        auto& mgr = ProgressBarManager::get();
        if (mgr.attachedPlayLayer() != pl) return;
        if (!pl->isRunning() || pl->getParent() != scene) {
            mgr.detachPlayLayer(pl);
            return;
        }
        mgr.applyToPlayLayer(pl, pl->m_isPracticeMode);
    }
};

namespace {
geode::Ref<ProgressBarTicker>& s_progressBarTicker = *new geode::Ref<ProgressBarTicker>();

void ensureProgressBarTicker() {
    if (s_progressBarTicker) return;
    s_progressBarTicker = ProgressBarTicker::create();
    if (!s_progressBarTicker) {
        log::error("[ProgressBar] Failed to create ticker");
        return;
    }
    auto* dir = CCDirector::get();
    if (!dir) return;
    auto* sch = dir->getScheduler();
    if (!sch) return;
    sch->scheduleUpdateForTarget(s_progressBarTicker.data(), 0, false);
}

void shutdownProgressBarTicker() {
    ProgressBarManager::get().detachPlayLayer(nullptr);
    if (!s_progressBarTicker) return;
    if (auto* dir = CCDirector::get()) {
        if (auto* sch = dir->getScheduler()) {
            sch->unscheduleUpdateForTarget(s_progressBarTicker.data());
        }
    }
    (void)s_progressBarTicker.take();
}
} // namespace

$on_game(Exiting) {
    shutdownProgressBarTicker();
}

class ProgressBarDragLayer : public CCLayer {
public:
    static ProgressBarDragLayer* create() {
        auto* ret = new ProgressBarDragLayer();
        if (ret && ret->init()) { ret->autorelease(); return ret; }
        delete ret;
        return nullptr;
    }

    bool init() override {
        if (!CCLayer::init()) return false;
        this->setID("paimon-progressbar-drag-layer"_spr);
        this->setTouchEnabled(true);
        return true;
    }

    void registerWithTouchDispatcher() override {
        // priority just above pauselayer (typically -128).
        CCDirector::get()->getTouchDispatcher()
            ->addTargetedDelegate(this, -129, true);
    }

    void onExit() override {
        ProgressBarManager::get().endDrag();
        if (auto* dir = CCDirector::get()) {
            if (auto* td = dir->getTouchDispatcher()) {
                td->removeDelegate(this);
            }
        }
        CCLayer::onExit();
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent*) override {
        auto& mgr = ProgressBarManager::get();
        if (!mgr.isFreeDragActive()) return false;

        auto* pl = PlayLayer::get();
        if (!pl) return false;

        CCNode* bar = mgr.getActiveBarNode(pl);
        if (!bar || !bar->getParent()) return false;

        auto worldPos = touch->getLocation();

        auto bb = bar->boundingBox();
        auto* parent = bar->getParent();
        CCPoint bl = parent->convertToWorldSpace(ccp(bb.getMinX(), bb.getMinY()));
        CCPoint tr = parent->convertToWorldSpace(ccp(bb.getMaxX(), bb.getMaxY()));
        const float kPad = 10.f;
        float minX = std::min(bl.x, tr.x) - kPad;
        float maxX = std::max(bl.x, tr.x) + kPad;
        float minY = std::min(bl.y, tr.y) - kPad;
        float maxY = std::max(bl.y, tr.y) + kPad;
        if (worldPos.x < minX || worldPos.x > maxX) return false;
        if (worldPos.y < minY || worldPos.y > maxY) return false;

        mgr.beginDrag(worldPos);
        return true;
    }

    void ccTouchMoved(CCTouch* touch, CCEvent*) override {
        ProgressBarManager::get().updateDrag(touch->getLocation());
    }

    void ccTouchEnded(CCTouch*, CCEvent*) override {
        ProgressBarManager::get().endDrag();
    }

    void ccTouchCancelled(CCTouch*, CCEvent*) override {
        ProgressBarManager::get().endDrag();
    }
};

class $modify(PaimonProgressBarPlayLayer, PlayLayer) {
    $override
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        ensureProgressBarTicker();
        // Attach this PlayLayer strictly for its live lifetime (detached on onQuit / onExit).
        ProgressBarManager::get().attachPlayLayer(this);
        this->addOnExitCallback([self = this] {
            ProgressBarManager::get().detachPlayLayer(self);
            return true;
        });
        return true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        auto& mgr = ProgressBarManager::get();
        if (!mgr.config().enabled) return;
        float startPct = this->getCurrentPercent();
        if (!std::isfinite(startPct)) startPct = 0.f;
        float bestPct = this->m_level
            ? static_cast<float>(this->m_isPracticeMode ? this->m_level->m_practicePercent : this->m_level->m_normalPercent.value())
            : 0.f;
        mgr.notifyLevelReset(startPct, bestPct, this->m_isPlatformer, this->m_isPracticeMode);
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool const realHit = player && object != this->m_anticheatSpike
            && (player == this->m_player1 || player == this->m_player2);
        PlayLayer::destroyPlayer(player, object);
        if (realHit && ProgressBarManager::get().config().enabled) {
            float pct = this->getCurrentPercent();
            if (std::isfinite(pct) && pct > 0.f) {
                ProgressBarManager::get().notifyDeath(pct);
            }
        }
    }

    void onQuit() {
        // Detach before PlayLayer begins tearing down / transitioning out.
        ProgressBarManager::get().detachPlayLayer(this);
        PlayLayer::onQuit();
    }
};

namespace {
CCSprite* createProgressBarToolIcon() {
    // valid GD 2.2091 frames wrapped in CircleButtonSprite, like the other pause tools.
    CCSprite* glyph = paimon::SpriteHelper::safeCreateWithFrameName("GJ_timeIcon_001.png");
    if (!glyph) glyph = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");
    if (!glyph) glyph = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn_001.png");
    if (!glyph) return nullptr;
    return CircleButtonSprite::create(glyph, CircleBaseColor::Green, CircleBaseSize::Medium);
}
} // namespace

// the config popup lives in the shared Paimbnails pause tools popup.
$execute {
    paimon::pause_tools::add({
        "progress-bar", "Progress", "Progreso", createProgressBarToolIcon,
        [] { if (auto* popup = ProgressBarConfigPopup::create()) popup->show(); },
        nullptr, 30,
    });
}

class $modify(PaimonProgressBarPauseLayer, PauseLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "PauseLayer::customSetup");
    }

    $override
    void customSetup() {
        PauseLayer::customSetup();
        this->maybeAttachDragOverlay();
    }

    void maybeAttachDragOverlay() {
        if (!ProgressBarManager::get().isFreeDragActive()) return;
        if (this->getChildByID("paimon-progressbar-drag-layer"_spr)) return;

        auto* dragLayer = ProgressBarDragLayer::create();
        if (!dragLayer) return;
        auto winSize = CCDirector::get()->getWinSize();
        dragLayer->setContentSize(winSize);
        dragLayer->setPosition({0.f, 0.f});
        this->addChild(dragLayer, -1);
    }
};
