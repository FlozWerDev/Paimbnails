#include <Geode/Geode.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>

#include "../../../core/RuntimeLifecycle.hpp"
#include "../services/FrameGenRenderer.hpp"
#include "../services/FrameInterpolator.hpp"

using namespace geode::prelude;

namespace {
inline paimon::frameinterp::FrameInterpolator& interp() {
    return paimon::frameinterp::FrameInterpolator::get();
}
inline paimon::frameinterp::FrameGenRenderer& frameGen() {
    return paimon::frameinterp::FrameGenRenderer::get();
}
}

class $modify(PaimonFrameGenDirector, CCDirector) {
    static void onModify(auto& self) {
        // Must run before ObsGameHooks and MainThreadPerf so synthetic subframes
        // skip scheduler, scene visit, RTX, and OBS recording cleanly.
        (void)self.setHookPriorityPre("cocos2d::CCDirector::drawScene", geode::Priority::First);
    }

    void drawScene() {
        if (!paimon::isRuntimeShuttingDown()) {
            auto& gen = frameGen();
            if (gen.tryPresentSyntheticFrame(this)) return;
            gen.onRealFrameBegin(this);
        }
        CCDirector::drawScene();
    }
};

class $modify(PaimonFrameInterpBaseLayer, GJBaseGameLayer) {
    static void onModify(auto& self) {
        // last in the chain wraps the real draw: any other mod hooking visit
        // still sees the true positions.
        (void)self.setHookPriority("GJBaseGameLayer::visit", geode::Priority::VeryLate);
    }

    bool init() {
        if (!GJBaseGameLayer::init()) return false;
        this->addOnExitCallback([] {
            interp().reset();
            frameGen().notifyDiscontinuity();
            return true;
        });
        return true;
    }

    double getModifiedDelta(float dt) {
        double const stepped = GJBaseGameLayer::getModifiedDelta(dt);
        interp().onStepped(stepped, m_extraDelta);
        return stepped;
    }

    void visit() {
        interp().beginVisit(this);
        GJBaseGameLayer::visit();
        interp().endVisit();
    }
};

class $modify(PaimonFrameInterpPlayLayer, PlayLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPost("PlayLayer::destroyPlayer", geode::Priority::Late);
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        interp().reset();
        frameGen().notifyDiscontinuity();
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool const wasDead = this->m_playerDied;
        PlayLayer::destroyPlayer(player, object);
        if (!wasDead && this->m_playerDied) {
            frameGen().notifyDiscontinuity();
        }
    }

    void onQuit() {
        interp().reset();
        frameGen().notifyDiscontinuity();
        PlayLayer::onQuit();
    }
};

class $modify(PaimonFrameInterpEditorLayer, LevelEditorLayer) {
    void onPlaytest() {
        interp().reset();
        frameGen().notifyDiscontinuity();
        LevelEditorLayer::onPlaytest();
    }

    void onStopPlaytest() {
        interp().reset();
        frameGen().notifyDiscontinuity();
        LevelEditorLayer::onStopPlaytest();
    }
};
