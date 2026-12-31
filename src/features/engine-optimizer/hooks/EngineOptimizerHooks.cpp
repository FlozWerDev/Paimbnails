#include <Geode/Geode.hpp>
#include <Geode/binding/GJEffectManager.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/ShaderLayer.hpp>
#include <Geode/modify/CCTextureAtlas.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/GJEffectManager.hpp>
#include <Geode/modify/GameObject.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/ShaderLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>

#include "../EngineOptimizer.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../auto-preview/services/OffscreenLevelRenderer.hpp"
#include "../../gameplay-performance/GameplayPerformance.hpp"
#include "../../transitions/services/DynamicPanelTransitions.hpp"

#include <algorithm>
#include <chrono>

using namespace geode::prelude;

namespace {
inline paimon::engineopt::EngineOptimizer& eng() {
    return paimon::engineopt::EngineOptimizer::get();
}

inline bool isLegacyShaderCutActive() {
    return paimon::gameplayperf::isOptionActive(paimon::gameplayperf::kShadersModuleId);
}

inline bool isLegacyGradientCutActive() {
    return paimon::gameplayperf::isOptionActive(paimon::gameplayperf::kGradientsModuleId);
}

// Guarantees SubtickCoalescer always exits tick scope even on early return.
struct ScopedTickGuard {
    paimon::engineopt::EngineOptimizer& optimizer;
    bool active;
    bool isLastTick;
    std::chrono::steady_clock::time_point t0{};

    ScopedTickGuard(paimon::engineopt::EngineOptimizer& opt, bool act, float dt, bool last)
        : optimizer(opt), active(act), isLastTick(last) {
        if (active) {
            optimizer.subtick().beginTick(dt, isLastTick);
            if (isLastTick) {
                t0 = std::chrono::steady_clock::now();
            }
        }
    }

    ~ScopedTickGuard() {
        if (!active) return;
        optimizer.subtick().endTick();
        if (isLastTick) {
            auto const t1 = std::chrono::steady_clock::now();
            float const ms = std::chrono::duration<float, std::milli>(t1 - t0).count();
            optimizer.balancer().reportMainCpuMs(ms);
            optimizer.onEndFrame();
        }
    }
};
} // namespace

// Lean, verified GD 2.2091 hooks — every hook eliminates real redundant work:
// - No CCSpriteBatchNode::draw hook (Cocos2d already checks getTotalQuads() == 0).
// - No addToGroup/removeFromGroup hooks (GD 2.2 m_groups is already O(1) vector).
// - No hash-table color cache or setObjectColor/setChildColor/resetObject hooks
//   (3-cycle L1 getColor()/getOpacity() check directly on leaf decorations has zero RAM/stale risk).
// - onExit is inherited on GJBaseGameLayer (handled via NodeEvent addOnExitCallback).
class $modify(PaimonEngineBaseLayer, GJBaseGameLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("GJBaseGameLayer::processCommands", geode::Priority::Late);
        (void)self.setHookPriorityPre("GJBaseGameLayer::moveObjects", geode::Priority::Early);
        (void)self.setHookPriorityPre("GJBaseGameLayer::rotateObjects", geode::Priority::Early);
        (void)self.setHookPriorityPre("GJBaseGameLayer::processAreaEffects", geode::Priority::Late);
        (void)self.setHookPriorityPre("GJBaseGameLayer::processAreaTintGroupAction", geode::Priority::Early);
        (void)self.setHookPriorityPre("GJBaseGameLayer::updateGradientLayers", geode::Priority::Late);
        (void)self.setHookPriorityPre("GJBaseGameLayer::updateShaderLayer", geode::Priority::Late);
        (void)self.setHookPriorityPre("GJBaseGameLayer::updateLevelColors", geode::Priority::Late);
        (void)self.setHookPriorityPre("GJBaseGameLayer::updateGroundShadows", geode::Priority::Late);
        (void)self.setHookPriorityPre("GJBaseGameLayer::updateParticles", geode::Priority::Late);
        (void)self.setHookPriorityPre("GJBaseGameLayer::updateSpecialLabels", geode::Priority::Late);
        (void)self.setHookPriorityPre("GJBaseGameLayer::updateTimerLabels", geode::Priority::Late);
        (void)self.setHookPriorityPre("GJBaseGameLayer::updateProximityVolumeEffects", geode::Priority::Late);
#ifndef GEODE_IS_WINDOWS
        (void)self.setHookPriorityPre("GJBaseGameLayer::processAreaVisualActions", geode::Priority::Late);
#endif
    }

    bool init() {
        if (!GJBaseGameLayer::init()) return false;
        if (paimon::autopreview::OffscreenLevelRenderer::isRendering()) return true;
        eng().onEnterLevel();
        this->addOnExitCallback([] {
            if (!paimon::isRuntimeShuttingDown()
                && !paimon::autopreview::OffscreenLevelRenderer::isRendering()) {
                eng().onExitLevel();
            }
            return true;
        });
        return true;
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto& optimizer = eng();
        bool const active = optimizer.isActive()
            && !m_isEditor
            && !paimon::isRuntimeShuttingDown();
        ScopedTickGuard const guard(optimizer, active, dt, isLastTick);

        // Always execute original commands: 100% exact physics & trigger semantics.
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }

    void moveObjects(CCArray* objects, double dx, double dy, bool lockPlayerY) {
        // Only skip provably empty groups. Never skip non-empty (0,0) moves
        // because moving platforms update m_lastPosition to clear carry velocity.
        if (eng().isTriggerAccelActive()
            && (!objects || !objects->data || objects->data->num == 0)) {
            eng().balancer().addEmptyMovesSkipped(1);
            return;
        }
        GJBaseGameLayer::moveObjects(objects, dx, dy, lockPlayerY);
    }

    void rotateObjects(CCArray* objects, float rotation, CCPoint position,
                       CCPoint offset, bool finished, bool unused) {
        if (eng().isTriggerAccelActive()
            && (!objects || !objects->data || objects->data->num == 0)) {
            eng().balancer().addEmptyMovesSkipped(1);
            return;
        }
        GJBaseGameLayer::rotateObjects(objects, rotation, position, offset, finished, unused);
    }

    void processAreaEffects(std::vector<EnterEffectInstance>* effects,
                            GJAreaActionType type, float dt, bool visibleFrame) {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()) {
            if (!effects || effects->empty()) {
                optimizer.balancer().addTriggerOpsSkipped(1);
                return;
            }
            // Only coalesce pure-visual Fade and Tint actions; never Move, Rotate, or Scale.
            if (type == GJAreaActionType::Fade || type == GJAreaActionType::Tint) {
                int const ch = (type == GJAreaActionType::Fade)
                    ? paimon::engineopt::SubtickCoalescer::kChannelAreaFade
                    : paimon::engineopt::SubtickCoalescer::kChannelAreaTint;
                float accumDt = 0.f;
                if (!optimizer.subtick().consumeVisualDt(ch, dt, accumDt)) {
                    optimizer.balancer().addTriggerOpsSkipped(1);
                    return;
                }
                GJBaseGameLayer::processAreaEffects(effects, type, accumDt, visibleFrame);
                return;
            }
        }
        GJBaseGameLayer::processAreaEffects(effects, type, dt, visibleFrame);
    }

    void processAreaTintGroupAction(CCArray* objects, EnterEffectInstance* instance,
                                    CCPoint position, bool targetGroups) {
        if (eng().isTriggerAccelActive()
            && (!objects || !objects->data || objects->data->num == 0)) {
            eng().balancer().addTriggerOpsSkipped(1);
            return;
        }
        GJBaseGameLayer::processAreaTintGroupAction(objects, instance, position, targetGroups);
    }

#ifndef GEODE_IS_WINDOWS
    void processAreaVisualActions(float dt) {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()) {
            float accumDt = 0.f;
            if (!optimizer.subtick().consumeVisualDt(
                    paimon::engineopt::SubtickCoalescer::kChannelAreaVisual, dt, accumDt)) {
                optimizer.balancer().addTriggerOpsSkipped(1);
                return;
            }
            GJBaseGameLayer::processAreaVisualActions(accumDt);
            return;
        }
        GJBaseGameLayer::processAreaVisualActions(dt);
    }
#endif

    void updateGradientLayers() {
        if (isLegacyGradientCutActive()) {
            GJBaseGameLayer::updateGradientLayers();
            return;
        }
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()) {
            if (!m_gradientLayers || m_activeGradients <= 0) {
                optimizer.balancer().addTriggerOpsSkipped(1);
                return;
            }
            if (!optimizer.subtick().shouldRunVisual(
                    paimon::engineopt::SubtickCoalescer::kChannelGradients)) {
                optimizer.balancer().addTriggerOpsSkipped(1);
                return;
            }
        }
        GJBaseGameLayer::updateGradientLayers();
    }

    void updateShaderLayer(float dt) {
        if (isLegacyShaderCutActive()) {
            GJBaseGameLayer::updateShaderLayer(dt);
            return;
        }
        auto& optimizer = eng();
        if (optimizer.isGpuAccelActive() && !m_shaderLayer) {
            optimizer.balancer().addNeutralShaderBypasses(1);
            return;
        }
        if (optimizer.isTriggerAccelActive()) {
            float accumDt = 0.f;
            if (!optimizer.subtick().consumeVisualDt(
                    paimon::engineopt::SubtickCoalescer::kChannelShaders, dt, accumDt)) {
                optimizer.balancer().addTriggerOpsSkipped(1);
                return;
            }
            GJBaseGameLayer::updateShaderLayer(accumDt);
            return;
        }
        GJBaseGameLayer::updateShaderLayer(dt);
    }

    void updateLevelColors() {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()
            && !optimizer.subtick().shouldRunVisual(
                paimon::engineopt::SubtickCoalescer::kChannelLevelColors)) {
            optimizer.balancer().addTriggerOpsSkipped(1);
            return;
        }
        GJBaseGameLayer::updateLevelColors();
    }

    void updateGroundShadows() {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()
            && !optimizer.subtick().shouldRunVisual(
                paimon::engineopt::SubtickCoalescer::kChannelGroundShadows)) {
            optimizer.balancer().addTriggerOpsSkipped(1);
            return;
        }
        GJBaseGameLayer::updateGroundShadows();
    }

    void updateParticles(float dt) {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()) {
            float accumDt = 0.f;
            if (!optimizer.subtick().consumeVisualDt(
                    paimon::engineopt::SubtickCoalescer::kChannelParticles, dt, accumDt)) {
                optimizer.balancer().addTriggerOpsSkipped(1);
                return;
            }
            GJBaseGameLayer::updateParticles(accumDt);
            return;
        }
        GJBaseGameLayer::updateParticles(dt);
    }

    void updateSpecialLabels() {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()
            && !optimizer.subtick().shouldRunVisual(
                paimon::engineopt::SubtickCoalescer::kChannelSpecialLabels)) {
            optimizer.balancer().addTriggerOpsSkipped(1);
            return;
        }
        GJBaseGameLayer::updateSpecialLabels();
    }

    void updateTimerLabels() {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()) {
            if (m_timeLabelObjects.empty()
                || !optimizer.subtick().shouldRunVisual(
                    paimon::engineopt::SubtickCoalescer::kChannelTimerLabels)) {
                optimizer.balancer().addTriggerOpsSkipped(1);
                return;
            }
        }
        GJBaseGameLayer::updateTimerLabels();
    }

    void updateProximityVolumeEffects() {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()) {
            if (m_activeSfxTriggers.empty()
                || !optimizer.subtick().shouldRunVisual(
                    paimon::engineopt::SubtickCoalescer::kChannelProximityVol)) {
                optimizer.balancer().addTriggerOpsSkipped(1);
                return;
            }
        }
        GJBaseGameLayer::updateProximityVolumeEffects();
    }
};

// Verified against GD 2.2091 .bro: updateVisibility, resetLevel, pauseGame,
// resume, onQuit all exist across Win/Mac/iOS/Android.
class $modify(PaimonEnginePlayLayer, PlayLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("PlayLayer::updateVisibility", geode::Priority::Late);
        (void)self.setHookPriorityPre("PlayLayer::onQuit", geode::Priority::Late);
        (void)self.setHookPriorityPost("PlayLayer::resetLevel", geode::Priority::Late);
        (void)self.setHookPriorityPost("PlayLayer::pauseGame", geode::Priority::Late);
        (void)self.setHookPriorityPost("PlayLayer::resume", geode::Priority::Late);
    }

    void updateVisibility(float dt) {
        auto& optimizer = eng();
        if (!optimizer.isActive() || paimon::isRuntimeShuttingDown()) {
            PlayLayer::updateVisibility(dt);
            return;
        }
        auto const t0 = std::chrono::steady_clock::now();
        {
            paimon::transitions::dynamic::FastBypassGuard const panelBypass;
            PlayLayer::updateVisibility(dt);
        }
        auto const t1 = std::chrono::steady_clock::now();
        float const ms = std::chrono::duration<float, std::milli>(t1 - t0).count();
        optimizer.balancer().reportVisibilityMs(ms);
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        if (!paimon::isRuntimeShuttingDown()
            && !paimon::autopreview::OffscreenLevelRenderer::isRendering()) {
            eng().onResetLevel();
        }
    }

    void pauseGame(bool unfocused) {
        PlayLayer::pauseGame(unfocused);
        if (!paimon::isRuntimeShuttingDown()
            && !paimon::autopreview::OffscreenLevelRenderer::isRendering()) {
            eng().onPauseChanged(true);
        }
    }

    void resume() {
        PlayLayer::resume();
        if (!paimon::isRuntimeShuttingDown()
            && !paimon::autopreview::OffscreenLevelRenderer::isRendering()) {
            eng().onPauseChanged(false);
        }
    }

    void onQuit() {
        if (!paimon::isRuntimeShuttingDown()
            && !paimon::autopreview::OffscreenLevelRenderer::isRendering()) {
            eng().onExitLevel();
        }
        PlayLayer::onQuit();
    }
};

// Verified against GD 2.2091 .bro:
// - updateSpawnTriggers exists across Win/Mac/iOS/Android.
// - updatePulseEffects exists on Win/Mac/Android (no iOS addr).
class $modify(PaimonEngineEffectManager, GJEffectManager) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("GJEffectManager::updateSpawnTriggers", geode::Priority::Early);
#ifndef GEODE_IS_IOS
        (void)self.setHookPriorityPre("GJEffectManager::updatePulseEffects", geode::Priority::Early);
#endif
    }

    void updateSpawnTriggers(float dt) {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive() && m_spawnTriggerActions.empty()) {
            optimizer.balancer().addTriggerOpsSkipped(1);
            return;
        }
        GJEffectManager::updateSpawnTriggers(dt);
    }

#ifndef GEODE_IS_IOS
    void updatePulseEffects(float dt) {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()
            && m_pulseEffectVector.empty()
            && m_pulseEffectMap.empty()) {
            optimizer.balancer().addTriggerOpsSkipped(1);
            return;
        }
        GJEffectManager::updatePulseEffects(dt);
    }
#endif
};

// Verified against GD 2.2091 .bro: performCalculations exists across Win/Mac/iOS/Android.
class $modify(PaimonEngineShaderLayer, ShaderLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("ShaderLayer::performCalculations", geode::Priority::Early);
    }

    void performCalculations() {
        // Only skip when shaders are genuinely inactive AND no tween/effect is pending,
        // so triggered shaders always activate on the exact frame requested.
        if (!isLegacyShaderCutActive()
            && eng().isGpuAccelActive()
            && !m_state.m_usesShaders
            && m_state.m_tweenActions.empty()
            && !m_state.m_cGEnable
            && !m_state.m_splitActive) {
            eng().balancer().addNeutralShaderBypasses(1);
            return;
        }
        ShaderLayer::performCalculations();
    }
};

// Zero-RAM 3-cycle L1 color/opacity dedup directly against authoritative Cocos state.
// Immune to stale cache issues across resetObject / activateObject / setObjectColor.
class $modify(PaimonEngineGameObject, GameObject) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("GameObject::updateMainColor", geode::Priority::Early);
        (void)self.setHookPriorityPre("GameObject::updateSecondaryColor", geode::Priority::Early);
        (void)self.setHookPriorityPre("GameObject::setOpacity", geode::Priority::Early);
    }

    void updateMainColor(ccColor3B const& color) {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()
            && m_isDecoration
            && !m_hasParticles
            && !m_colorSpriteLocked
            && (!m_pChildren || m_pChildren->count() == 0)
            && PlayLayer::get() != nullptr) {
            auto const cur = this->getColor();
            bool const glowMatches = !m_glowSprite
                || m_cantColorGlow
                || m_customGlowColor
                || m_glowColorIsLBG
                || (m_glowSprite->getColor().r == color.r
                    && m_glowSprite->getColor().g == color.g
                    && m_glowSprite->getColor().b == color.b);
            if (cur.r == color.r && cur.g == color.g && cur.b == color.b && glowMatches) {
                optimizer.balancer().addColorUpdatesSkipped(1);
                return;
            }
        }
        GameObject::updateMainColor(color);
    }

    void updateSecondaryColor(ccColor3B const& color) {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()
            && m_isDecoration
            && m_colorSprite
            && (!m_colorSprite->getChildren() || m_colorSprite->getChildrenCount() == 0)
            && PlayLayer::get() != nullptr) {
            auto const cur = m_colorSprite->getColor();
            if (cur.r == color.r && cur.g == color.g && cur.b == color.b) {
                optimizer.balancer().addColorUpdatesSkipped(1);
                return;
            }
        }
        GameObject::updateSecondaryColor(color);
    }

    void setOpacity(unsigned char opacity) {
        auto& optimizer = eng();
        if (optimizer.isTriggerAccelActive()
            && m_isDecoration
            && !m_glowSprite
            && !m_hasParticles
            && !m_isColorSpriteBlack
            && !m_isObjectBlack
            && m_opacityMod >= 0.999f
            && (!m_pChildren || m_pChildren->count() == 0)
            && PlayLayer::get() != nullptr) {
            if (this->getOpacity() == opacity
                && (!m_colorSprite || m_colorSprite->getOpacity() == opacity)) {
                optimizer.balancer().addOpacityUpdatesSkipped(1);
                return;
            }
        }
        GameObject::setOpacity(opacity);
    }
};

// HyperCore Delta-Range + VBO Orphan Streaming for dirty CCTextureAtlas uploads.
// Verified in Cocos2d.bro & Geode/modify/CCTextureAtlas.hpp across platforms.
class $modify(PaimonEngineTextureAtlas, cocos2d::CCTextureAtlas) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("cocos2d::CCTextureAtlas::drawNumberOfQuads", geode::Priority::Early);
        (void)self.setHookPriorityPre("cocos2d::CCTextureAtlas::resizeCapacity", geode::Priority::Early);
        (void)self.setHookPriorityPre("cocos2d::CCTextureAtlas::initWithTexture", geode::Priority::Early);
    }

    bool initWithTexture(CCTexture2D* tex, unsigned int capacity) {
        eng().gpuBridge().invalidateAtlas(this);
        return CCTextureAtlas::initWithTexture(tex, capacity);
    }

    bool resizeCapacity(unsigned int n) {
        eng().gpuBridge().invalidateAtlas(this);
        return CCTextureAtlas::resizeCapacity(n);
    }

    void drawNumberOfQuads(unsigned int n, unsigned int start) {
        auto& optimizer = eng();
        if (m_bDirty
            && n > 0
            && m_uTotalQuads >= 64
            && m_pBuffersVBO[0] != 0
            && m_pQuads != nullptr
            && m_uCapacity >= m_uTotalQuads
            && optimizer.isAtlasStreamingActive()
            && !paimon::isRuntimeShuttingDown()) {
            size_t const endReq = static_cast<size_t>(start) + static_cast<size_t>(n);
            size_t const activeQuads = std::min<size_t>(
                static_cast<size_t>(m_uCapacity),
                std::max<size_t>(static_cast<size_t>(m_uTotalQuads), endReq));
            auto const res = optimizer.gpuBridge().streamAtlasIfOptimized(
                this,
                m_pBuffersVBO[0],
                m_pTexture ? m_pTexture->getName() : 0u,
                m_pQuads,
                sizeof(ccV3F_C4B_T2F_Quad),
                activeQuads,
                static_cast<size_t>(m_uCapacity),
                optimizer.frameCounter(),
                optimizer.config().multithreading ? &optimizer.workPool() : nullptr,
                size_t{1024});
            if (res.handled) {
                m_bDirty = false;
                if (res.skipped) {
                    optimizer.balancer().addAtlasUploadSkipped(res.bytesSaved);
                } else if (res.partial) {
                    optimizer.balancer().addAtlasPartialUpload(res.bytesSaved);
                } else if (res.orphaned) {
                    optimizer.balancer().addAtlasOrphanUpload();
                }
            }
        }
        CCTextureAtlas::drawNumberOfQuads(n, start);
    }
};
