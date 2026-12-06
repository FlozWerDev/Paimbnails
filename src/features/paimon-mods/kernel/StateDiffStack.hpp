#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace paimon::mods {

struct ScreenTintState {
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
    float opacity = 0.f;
    float remainingSec = 0.f;
    float totalSec = 0.f;
    bool timed = false;
    bool fadeOut = false; // true for flash
};

struct ShaderFxState {
    std::string effect; // glitch, bloom, pulse, vignette, chromatic, neon
    float intensity = 0.f;
    float remainingSec = 0.f;
    bool timed = false;
};

struct CameraShakeState {
    float intensity = 0.f;
    float remainingSec = 0.f;
};

struct CameraZoomState {
    float zoom = 1.f;
    float remainingSec = 0.f;
    float totalSec = 0.f;
};

struct RainbowHudState {
    bool enabled = false;
    float speed = 1.8f;
};

struct RgbTint {
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
};

struct ModStateLayer {
    std::string modId;
    uint64_t priority = 0;

    std::optional<float> hudOpacity;
    std::optional<ScreenTintState> screenTint;
    std::optional<ScreenTintState> flash;
    std::optional<ShaderFxState> shaderFx;
    std::optional<CameraShakeState> cameraShake;
    std::optional<CameraZoomState> cameraZoom;
    std::optional<RainbowHudState> rainbowHud;

    // Reversible audio mix overrides
    std::optional<float> musicVolume;
    std::optional<float> sfxVolume;
    std::optional<float> musicPitch;

    // Sandbox gameplay overrides (always paired with safeMode = true)
    std::optional<float> timeScale;
    std::optional<float> playerScale;
    std::optional<float> gravityMult;
    std::optional<RgbTint> playerTint;
    std::optional<float> playerOpacity;
    bool forcesSafeMode = false;
};

struct EffectiveKernelState {
    float hudOpacity = 1.f;
    bool hasHudOpacity = false;
    std::optional<ScreenTintState> screenTint;
    std::optional<ScreenTintState> flash;
    std::optional<ShaderFxState> shaderFx;
    std::optional<CameraShakeState> cameraShake;
    std::optional<CameraZoomState> cameraZoom;
    std::optional<RainbowHudState> rainbowHud;

    std::optional<float> musicVolume;
    std::optional<float> sfxVolume;
    std::optional<float> musicPitch;

    float timeScale = 1.f;
    float playerScale = 1.f;
    float gravityMult = 1.f;
    std::optional<RgbTint> playerTint;
    std::optional<float> playerOpacity;
    bool safeModeActive = false;
};

class StateDiffStack {
public:
    ModStateLayer& layerFor(std::string const& modId) {
        for (auto& l : m_layers) {
            if (l.modId == modId) return l;
        }
        ModStateLayer l;
        l.modId = modId;
        l.priority = ++m_nextPriority;
        m_layers.push_back(std::move(l));
        return m_layers.back();
    }

    void removeMod(std::string const& modId) {
        m_layers.erase(
            std::remove_if(m_layers.begin(), m_layers.end(),
                [&](ModStateLayer const& l) { return l.modId == modId; }),
            m_layers.end());
    }

    void clearVisualFor(std::string const& modId) {
        for (auto& l : m_layers) {
            if (l.modId == modId) {
                l.screenTint.reset();
                l.flash.reset();
                l.shaderFx.reset();
                l.cameraShake.reset();
                l.cameraZoom.reset();
                l.rainbowHud.reset();
            }
        }
    }

    void clearAudioFor(std::string const& modId) {
        for (auto& l : m_layers) {
            if (l.modId == modId) {
                l.musicVolume.reset();
                l.sfxVolume.reset();
                l.musicPitch.reset();
            }
        }
    }

    void clearSandboxFor(std::string const& modId) {
        for (auto& l : m_layers) {
            if (l.modId == modId) {
                l.timeScale.reset();
                l.playerScale.reset();
                l.gravityMult.reset();
                l.playerTint.reset();
                l.playerOpacity.reset();
                l.forcesSafeMode = false;
            }
        }
    }

    void tick(float dt) {
        if (dt <= 0.f || !std::isfinite(dt)) return;
        for (auto& l : m_layers) {
            if (l.screenTint && l.screenTint->timed) {
                l.screenTint->remainingSec -= dt;
                if (l.screenTint->remainingSec <= 0.f) l.screenTint.reset();
            }
            if (l.flash) {
                l.flash->remainingSec -= dt;
                if (l.flash->remainingSec <= 0.f) l.flash.reset();
            }
            if (l.shaderFx && l.shaderFx->timed) {
                l.shaderFx->remainingSec -= dt;
                if (l.shaderFx->remainingSec <= 0.f) l.shaderFx.reset();
            }
            if (l.cameraShake) {
                l.cameraShake->remainingSec -= dt;
                if (l.cameraShake->remainingSec <= 0.f) l.cameraShake.reset();
            }
            if (l.cameraZoom) {
                l.cameraZoom->remainingSec -= dt;
                if (l.cameraZoom->remainingSec <= 0.f) l.cameraZoom.reset();
            }
        }
    }

    EffectiveKernelState composite() const {
        EffectiveKernelState eff;
        for (auto const& l : m_layers) {
            if (l.hudOpacity) {
                eff.hudOpacity = *l.hudOpacity;
                eff.hasHudOpacity = true;
            }
            if (l.screenTint) eff.screenTint = l.screenTint;
            if (l.flash) eff.flash = l.flash;
            if (l.shaderFx) eff.shaderFx = l.shaderFx;
            if (l.cameraShake) {
                if (!eff.cameraShake || l.cameraShake->intensity > eff.cameraShake->intensity) {
                    eff.cameraShake = l.cameraShake;
                }
            }
            if (l.cameraZoom) eff.cameraZoom = l.cameraZoom;
            if (l.rainbowHud) eff.rainbowHud = l.rainbowHud;
            if (l.musicVolume) eff.musicVolume = l.musicVolume;
            if (l.sfxVolume) eff.sfxVolume = l.sfxVolume;
            if (l.musicPitch) eff.musicPitch = l.musicPitch;
            if (l.timeScale) { eff.timeScale = *l.timeScale; eff.safeModeActive = true; }
            if (l.playerScale) { eff.playerScale = *l.playerScale; eff.safeModeActive = true; }
            if (l.gravityMult) { eff.gravityMult = *l.gravityMult; eff.safeModeActive = true; }
            if (l.playerTint) { eff.playerTint = l.playerTint; eff.safeModeActive = true; }
            if (l.playerOpacity) { eff.playerOpacity = l.playerOpacity; eff.safeModeActive = true; }
            if (l.forcesSafeMode) eff.safeModeActive = true;
        }
        return eff;
    }

    void clearAll() { m_layers.clear(); }

private:
    std::vector<ModStateLayer> m_layers;
    uint64_t m_nextPriority = 0;
};

} // namespace paimon::mods
