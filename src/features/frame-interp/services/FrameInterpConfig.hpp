#pragma once

#include "../../engine-optimizer/EngineOptimizerConfig.hpp"

// frame interpolation config. own json (frame_interp.json), like rtx.

namespace paimon::frameinterp {

// draw lag behind simulation, in physics steps: a full step never
// extrapolates; zero draws the present by guessing the last stretch.
enum class Latency : int {
    Smooth   = 0,
    Balanced = 1,
    Instant  = 2,
};

enum class GenMode : int {
    Off      = 0,
    Fixed    = 1,
    Adaptive = 2,
};

enum class Quality : int {
    Performance = 0,
    Balanced    = 1,
    Ultra       = 2,
};

enum class InterpCurve : int {
    Linear = 0,
    Cubic  = 1,
};

inline constexpr int kMinMultiplier = 1;
inline constexpr int kMaxMultiplier = 20;

struct FrameInterpConfig {
    bool  enabled        = false;
    bool  camera         = true;
    bool  scenery        = true;
    bool  players        = true;
    bool  movingObjects  = true;

    int   latency        = static_cast<int>(Latency::Smooth);
    float strength       = 1.00f;
    int   objectLimit    = 600;
    int   curve          = static_cast<int>(InterpCurve::Cubic);

    // GPU hybrid camera + optical flow Multi-Frame Generation (up to x20 FPS)
    int   genMode        = static_cast<int>(GenMode::Fixed);
    int   multiplier     = 2;
    int   targetFps      = 240;
    int   quality        = static_cast<int>(Quality::Balanced);
    bool  unlockFpsCap   = true;
    bool  hudProtection  = true;
    float sharpness      = 0.20f;
    bool  showFpsOverlay = false;

    bool  inGameplay     = true;
    bool  inEditor       = true;
    bool  inMenus        = false;

    // Redesigned zero-loss GD Engine Optimizer (multithreaded CPU + GPU + triggers),
    // linked to Frame Interpolation settings and persisted in frame_interp.json.
    paimon::engineopt::EngineOptimizerConfig engine{};
};

// lag fraction kept per mode.
double latencyLag(int latency);

} // namespace paimon::frameinterp
