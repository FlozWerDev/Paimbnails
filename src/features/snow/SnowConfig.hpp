#pragma once

#include <algorithm>
#include <cmath>

namespace paimon::snow {

enum class SnowPreset : int {
    Soft = 0,
    Cozy = 1,
    Blizzard = 2,
    Lite = 3,
    Custom = 4,
};

enum class SnowTheme : int {
    PureWhite = 0,
    GlacierIce = 1,
    AuroraFrost = 2,
};

struct SnowConfig {
    bool enabled = true;
    int preset = static_cast<int>(SnowPreset::Cozy);
    int theme = static_cast<int>(SnowTheme::GlacierIce);
    float density = 1.0f;
    float windStrength = 0.65f;
    float accumulationRate = 1.0f;
    float maxPileHeight = 9.5f;
    float brushRadius = 36.f;
    bool frostSparkles = true;
    bool snowInPause = false;
    bool snowOnAssets = true;
    bool mainMenuOnly = true;
};

inline void sanitizeConfig(SnowConfig& cfg) {
    if (cfg.preset < static_cast<int>(SnowPreset::Soft) ||
        cfg.preset > static_cast<int>(SnowPreset::Custom)) {
        cfg.preset = static_cast<int>(SnowPreset::Cozy);
    }
    if (cfg.theme < static_cast<int>(SnowTheme::PureWhite) ||
        cfg.theme > static_cast<int>(SnowTheme::AuroraFrost)) {
        cfg.theme = static_cast<int>(SnowTheme::GlacierIce);
    }
    if (!std::isfinite(cfg.density)) cfg.density = 1.0f;
    if (!std::isfinite(cfg.windStrength)) cfg.windStrength = 0.65f;
    if (!std::isfinite(cfg.accumulationRate)) cfg.accumulationRate = 1.0f;
    if (!std::isfinite(cfg.maxPileHeight)) cfg.maxPileHeight = 9.5f;
    if (!std::isfinite(cfg.brushRadius)) cfg.brushRadius = 36.f;

    cfg.density = std::clamp(cfg.density, 0.2f, 1.8f);
    cfg.windStrength = std::clamp(cfg.windStrength, 0.0f, 1.5f);
    cfg.accumulationRate = std::clamp(cfg.accumulationRate, 0.0f, 1.8f);
    cfg.maxPileHeight = std::clamp(cfg.maxPileHeight, 3.0f, 15.0f);
    cfg.brushRadius = std::clamp(cfg.brushRadius, 18.0f, 72.0f);
}

inline void applyPreset(SnowConfig& cfg, SnowPreset preset) {
    switch (preset) {
        case SnowPreset::Soft:
            cfg.density = 0.62f;
            cfg.windStrength = 0.35f;
            cfg.accumulationRate = 0.72f;
            cfg.maxPileHeight = 7.5f;
            cfg.brushRadius = 36.f;
            cfg.frostSparkles = true;
            break;
        case SnowPreset::Cozy:
            cfg.density = 1.00f;
            cfg.windStrength = 0.65f;
            cfg.accumulationRate = 1.00f;
            cfg.maxPileHeight = 9.5f;
            cfg.brushRadius = 36.f;
            cfg.frostSparkles = true;
            break;
        case SnowPreset::Blizzard:
            cfg.density = 1.55f;
            cfg.windStrength = 1.28f;
            cfg.accumulationRate = 1.45f;
            cfg.maxPileHeight = 13.0f;
            cfg.brushRadius = 42.f;
            cfg.frostSparkles = true;
            break;
        case SnowPreset::Lite:
            cfg.density = 0.42f;
            cfg.windStrength = 0.28f;
            cfg.accumulationRate = 0.65f;
            cfg.maxPileHeight = 6.5f;
            cfg.brushRadius = 34.f;
            cfg.frostSparkles = false;
            break;
        case SnowPreset::Custom:
            break;
    }
    cfg.preset = static_cast<int>(preset);
    sanitizeConfig(cfg);
}

inline int targetFlakeCount(SnowConfig const& cfg, bool isMobile) {
    float const d = std::clamp(std::isfinite(cfg.density) ? cfg.density : 1.0f, 0.2f, 1.8f);
    if (isMobile) {
        return std::clamp(static_cast<int>(std::lround(90.f * d)), 20, 180);
    }
    return std::clamp(static_cast<int>(std::lround(145.f * d)), 24, 300);
}

} // namespace paimon::snow
