#pragma once

#include <algorithm>
#include <cstdint>

namespace paimon::engineopt {

enum class OptProfile : int {
    Balanced       = 0,
    MaxFPS         = 1,
    UltraStability = 2,
    Custom         = 3,
};

struct EngineOptimizerConfig {
    bool enabled              = true;
    bool linkWithFrameInterp  = true;
    int  profile              = static_cast<int>(OptProfile::Balanced);

    // Multithreaded worker pool (pure-POD SoA work only; never Cocos/GL).
    bool multithreading       = true;
    int  workerThreads        = 0; // 0 = Auto (clamp(hw - 1, 1, 6)), else 1..8

    // Dynamic CPU <-> Worker <-> GPU workload sharing and adaptive pacing.
    bool sharedCpuGpuLoad     = true;

    // Zero-loss GPU rendering & state optimizations.
    bool gpuEngineAccel       = true;

    // HyperCore Delta-Range + VBO Orphan streaming for dirty CCTextureAtlas uploads.
    bool atlasDeltaStreaming  = true;

    // Zero-loss trigger engine optimizations (dirty caches, zero-delta skips,
    // empty subsystem bypass, physics-safe visual sub-tick coalescing).
    bool triggerEngineAccel   = true;

    // Parallel static decoration OBB pre-culling + batch/dedup helpers.
    bool parallelCullingBatch = true;

    // Pause non-essential Paimbnails background disk/network work inside levels.
    bool pauseModBackgroundIO = true;

    void applyProfile(OptProfile p) {
        profile = static_cast<int>(p);
        switch (p) {
            case OptProfile::Balanced:
                multithreading       = true;
                workerThreads        = 0;
                sharedCpuGpuLoad     = true;
                gpuEngineAccel       = true;
                atlasDeltaStreaming  = true;
                triggerEngineAccel   = true;
                parallelCullingBatch = true;
                pauseModBackgroundIO = true;
                break;
            case OptProfile::MaxFPS:
                multithreading       = true;
                workerThreads        = 0;
                sharedCpuGpuLoad     = true;
                gpuEngineAccel       = true;
                atlasDeltaStreaming  = true;
                triggerEngineAccel   = true;
                parallelCullingBatch = true;
                pauseModBackgroundIO = true;
                break;
            case OptProfile::UltraStability:
                multithreading       = true;
                workerThreads        = 2;
                sharedCpuGpuLoad     = true;
                gpuEngineAccel       = true;
                atlasDeltaStreaming  = false;
                triggerEngineAccel   = true;
                parallelCullingBatch = false;
                pauseModBackgroundIO = true;
                break;
            case OptProfile::Custom:
                break;
        }
        sanitize();
    }

    void sanitize() {
        profile       = std::clamp(profile, 0, 3);
        workerThreads = std::clamp(workerThreads, 0, 8);
    }

    int resolveWorkerCount(unsigned hwConcurrency) const {
        if (!multithreading) return 0;
        if (workerThreads > 0) return std::clamp(workerThreads, 1, 8);
        if (hwConcurrency <= 2) return 1;
        return static_cast<int>(std::clamp(hwConcurrency - 1, 1u, 6u));
    }

    bool isEffectivelyActive(bool frameInterpEnabled) const {
        return enabled && (!linkWithFrameInterp || frameInterpEnabled);
    }
};

} // namespace paimon::engineopt
