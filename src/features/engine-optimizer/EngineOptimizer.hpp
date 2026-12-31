#pragma once

#include "EngineOptimizerConfig.hpp"
#include "EngineWorkPool.hpp"
#include "GPUEngineBridge.hpp"
#include "SharedWorkloadBalancer.hpp"
#include "TriggerEngineCore.hpp"

#include <atomic>

namespace paimon::engineopt {

// Lean central coordinator for the zero-loss GD Engine Optimizer.
// Owned as a heap-leaked singleton; explicitly torn down in RuntimeLifecycle.cpp
// and GLContextReload.cpp before Cocos/GL/WeakRefPool destruction.
class EngineOptimizer {
public:
    static EngineOptimizer& get();

    void init();
    void syncConfig(EngineOptimizerConfig const& cfg, bool frameInterpEnabled);

    EngineOptimizerConfig const& config() const { return m_config; }
    bool isEffectivelyEnabled() const {
        return m_effectiveEnabled.load(std::memory_order_acquire);
    }
    bool isInGameplay() const {
        return m_inGameplay.load(std::memory_order_acquire);
    }
    bool isActive() const {
        return isEffectivelyEnabled() && isInGameplay();
    }
    bool isTriggerAccelActive() const {
        return isActive() && m_config.triggerEngineAccel;
    }
    bool isGpuAccelActive() const {
        return isActive() && m_config.gpuEngineAccel;
    }
    bool isAtlasStreamingActive() const {
        return isGpuAccelActive() && m_config.atlasDeltaStreaming;
    }
    bool isParallelInterpActive() const {
        return isActive() && m_config.multithreading && m_config.parallelCullingBatch;
    }
    uint64_t frameCounter() const { return m_frameCounter; }

    // Level lifecycle (main thread only).
    void onEnterLevel();
    void onResetLevel();
    void onExitLevel();
    void onPauseChanged(bool paused);
    void onEndFrame();

    // Active subsystem accessors.
    EngineWorkPool&               workPool()  { return m_pool; }
    SharedWorkloadBalancer&       balancer()  { return m_balancer; }
    SharedWorkloadBalancer const& balancer() const { return m_balancer; }
    SubtickCoalescer&             subtick()   { return m_subtick; }
    GPUEngineBridge&              gpuBridge() { return GPUEngineBridge::get(); }

    FrameTelemetrySnapshot telemetry() const { return m_balancer.snapshot(); }

    void onGLContextReload(bool deleteHandles = true);
    void shutdown();

private:
    EngineOptimizer() = default;
    EngineOptimizer(EngineOptimizer const&) = delete;
    EngineOptimizer& operator=(EngineOptimizer const&) = delete;

    void applyWorkerCount();
    void setBackgroundModIOPaused(bool paused);

    EngineOptimizerConfig  m_config;
    bool                   m_initialized = false;
    bool                   m_bgIOPaused = false;

    std::atomic<bool>      m_effectiveEnabled{false};
    std::atomic<bool>      m_inGameplay{false};
    std::atomic<bool>      m_paused{false};
    uint64_t               m_frameCounter = 0;

    EngineWorkPool         m_pool;
    SharedWorkloadBalancer m_balancer;
    SubtickCoalescer       m_subtick;
};

} // namespace paimon::engineopt
