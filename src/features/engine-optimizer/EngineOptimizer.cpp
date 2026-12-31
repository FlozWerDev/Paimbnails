#include "EngineOptimizer.hpp"

#include "../../core/RuntimeLifecycle.hpp"
#include "../thumbnails/services/ThumbnailLoader.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <thread>

using namespace geode::prelude;

namespace paimon::engineopt {

EngineOptimizer& EngineOptimizer::get() {
    // Heap-leaked so threads/caches never run in atexit after GD teardown.
    static auto* instance = new EngineOptimizer();
    return *instance;
}

void EngineOptimizer::init() {
    if (m_initialized) return;
    m_initialized = true;
    applyWorkerCount();
    log::info("[PaimonEngineOpt] Initialized (effective={}, workers={}, sharedLoad={}, gpu={}, trigger={})",
              isEffectivelyEnabled(),
              m_pool.workerCount(),
              m_config.sharedCpuGpuLoad,
              m_config.gpuEngineAccel,
              m_config.triggerEngineAccel);
}

void EngineOptimizer::syncConfig(EngineOptimizerConfig const& cfg, bool frameInterpEnabled) {
    m_config = cfg;
    m_config.sanitize();

    bool const activeNow = m_config.isEffectivelyActive(frameInterpEnabled)
        && !paimon::isRuntimeShuttingDown();
    m_effectiveEnabled.store(activeNow, std::memory_order_release);

    applyWorkerCount();

    if (!activeNow) {
        m_subtick.reset();
        setBackgroundModIOPaused(false);
    } else if (m_inGameplay.load(std::memory_order_relaxed)
               && !m_paused.load(std::memory_order_relaxed)) {
        setBackgroundModIOPaused(m_config.pauseModBackgroundIO);
    }
}

void EngineOptimizer::applyWorkerCount() {
    bool const wantWorkers = isEffectivelyEnabled()
        && m_config.multithreading
        && !paimon::isRuntimeShuttingDown();
    int const hw = static_cast<int>(std::thread::hardware_concurrency());
    int const target = wantWorkers
        ? m_config.resolveWorkerCount(static_cast<unsigned>(std::max(1, hw)))
        : 0;
    m_pool.configure(target);
    m_balancer.reportActiveWorkers(m_pool.workerCount());
}

void EngineOptimizer::setBackgroundModIOPaused(bool paused) {
    if (m_bgIOPaused == paused) return;
    m_bgIOPaused = paused;
    if (ThumbnailLoader::isInitialized()) {
        ThumbnailLoader::get().setGameplayPaused(paused);
    }
}

void EngineOptimizer::onEnterLevel() {
    m_inGameplay.store(true, std::memory_order_release);
    m_paused.store(false, std::memory_order_release);
    m_subtick.reset();
    m_balancer.reset();
    m_balancer.reportActiveWorkers(m_pool.workerCount());

    if (isEffectivelyEnabled()) {
        m_pool.markHot();
        setBackgroundModIOPaused(m_config.pauseModBackgroundIO);
    }
}

void EngineOptimizer::onResetLevel() {
    m_subtick.reset();
    GPUEngineBridge::get().clearAtlasShadows();
}

void EngineOptimizer::onExitLevel() {
    m_inGameplay.store(false, std::memory_order_release);
    m_paused.store(false, std::memory_order_release);
    m_subtick.reset();
    GPUEngineBridge::get().clearAtlasShadows();
    setBackgroundModIOPaused(false);
}

void EngineOptimizer::onPauseChanged(bool paused) {
    m_paused.store(paused, std::memory_order_release);
    if (isEffectivelyEnabled() && m_inGameplay.load(std::memory_order_relaxed)) {
        setBackgroundModIOPaused(!paused && m_config.pauseModBackgroundIO);
    } else {
        setBackgroundModIOPaused(false);
    }
}

void EngineOptimizer::onEndFrame() {
    ++m_frameCounter;
    if (m_frameCounter % 180 == 0) {
        GPUEngineBridge::get().sweepStaleAtlases(m_frameCounter);
    }
    m_subtick.endFrame();
    if (isActive()) {
        m_balancer.endFrame(m_config.sharedCpuGpuLoad);
    }
}

void EngineOptimizer::onGLContextReload(bool deleteHandles) {
    GPUEngineBridge::get().onGLContextReload(deleteHandles);
}

void EngineOptimizer::shutdown() {
    m_inGameplay.store(false, std::memory_order_release);
    m_effectiveEnabled.store(false, std::memory_order_release);
    setBackgroundModIOPaused(false);
    m_pool.shutdown();
    m_subtick.reset();
    GPUEngineBridge::get().shutdown();
}

} // namespace paimon::engineopt
