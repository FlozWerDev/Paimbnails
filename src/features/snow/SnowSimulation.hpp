#pragma once

#include "SnowConfig.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace paimon::snow {

struct Vec2 {
    float x = 0.f;
    float y = 0.f;
};

struct Rect {
    float x = 0.f;
    float y = 0.f;
    float w = 0.f;
    float h = 0.f;
};

struct Color4B {
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
    uint8_t a = 255;
};

struct Vertex {
    float x = 0.f;
    float y = 0.f;
    Color4B color{};
    float u = 0.f;
    float v = 0.f;
};

struct AtlasUV {
    float u0 = 0.f;
    float v0 = 0.f;
    float u1 = 1.f;
    float v1 = 1.f;
};

struct CapStripUV {
    float uMid = 0.f;
    float vTopEdge = 0.f;
    float vSolidTop = 0.f;
    float vSolidBot = 0.f;
    float vBotEdge = 0.f;
};

struct AtlasLayout {
    AtlasUV bokeh{};
    AtlasUV flakeDot{};
    AtlasUV crystal{};
    AtlasUV sparkle{};
    CapStripUV capStrip{};
};

inline constexpr int kContourBins = 32;
inline constexpr float kCliffThresholdY = 0.11f;

struct ContourProfile {
    std::array<float, kContourBins> surfaceY{};
    std::array<float, kContourBins> catchWeight{};
    bool valid = false;

    ContourProfile() {
        surfaceY.fill(-1.f);
        catchWeight.fill(0.f);
    }
};

ContourProfile buildProfileFromAlphaMask(
    uint8_t const* rgbaBottomUp,
    int width,
    int height,
    float aspectRatio,
    bool isWideAsset
);

ContourProfile makeRoundedRectProfile(float cornerFrac = 0.09f);
ContourProfile makeCircleProfile();

struct ButtonLedge {
    uint64_t id = 0;
    Vec2 origin{};
    Vec2 axisX{};
    Vec2 axisY{};
    ContourProfile contour{};
    bool isAsset = false;
    bool hasClip = false;
    Rect clipRect{};
    bool activeThisFrame = true;
};

inline Vec2 worldPointOnLedge(ButtonLedge const& ledge, float u, float v) {
    return {
        ledge.origin.x + ledge.axisX.x * u + ledge.axisY.x * v,
        ledge.origin.y + ledge.axisX.y * u + ledge.axisY.y * v
    };
}

inline float ledgeWidth(ButtonLedge const& ledge) {
    return std::hypot(ledge.axisX.x, ledge.axisX.y);
}

inline float ledgeHeight(ButtonLedge const& ledge) {
    return std::hypot(ledge.axisY.x, ledge.axisY.y);
}

inline Vec2 ledgeUpNormal(ButtonLedge const& ledge) {
    float const len = ledgeHeight(ledge);
    if (len <= 1e-4f) return {0.f, 1.f};
    return {ledge.axisY.x / len, ledge.axisY.y / len};
}

struct BrushStroke {
    Vec2 from{};
    Vec2 to{};
    Vec2 velocity{};
    float radius = 36.f;
    float strength = 1.0f;
};

class SnowSimulation final {
public:
    static constexpr int kCapBins = kContourBins;
    static constexpr int kMaxPuffs = 180;
    static constexpr int kMaxSparkles = 48;

    struct Flake {
        float x = 0.f;
        float y = 0.f;
        float vx = 0.f;
        float vy = 0.f;
        float baseVy = -30.f;
        float size = 5.f;
        float alpha = 0.7f;
        float phase = 0.f;
        float swayAmp = 10.f;
        float swayFreq = 1.f;
        float rot = 0.f;
        float rotSpeed = 0.f;
        float twinklePhase = 0.f;
        uint8_t layer = 1;
        uint8_t glyph = 1;
    };

    struct Puff {
        float x = 0.f;
        float y = 0.f;
        float vx = 0.f;
        float vy = 0.f;
        float size = 5.f;
        float life = 0.f;
        float maxLife = 0.6f;
        float rot = 0.f;
        float rotSpeed = 0.f;
        uint8_t glyph = 1;
    };

    struct Sparkle {
        uint64_t ledgeId = 0;
        int bin = 0;
        float life = 0.f;
        float maxLife = 1.0f;
        float size = 6.f;
    };

    struct ButtonCap {
        uint64_t id = 0;
        ButtonLedge ledge{};
        std::array<float, kCapBins> bins{};
        float visibleAlpha = 0.f;
        float unseenTimer = 0.f;
        float seed = 0.f;
    };

    SnowSimulation();

    void reset();
    void clearCaps();
    void blowAllSnowAway();

    void step(
        float dt,
        Vec2 viewportSize,
        SnowConfig const& cfg,
        bool isMobile,
        std::vector<ButtonLedge> const& ledges,
        std::vector<BrushStroke> const& strokes
    );

    void buildVertices(
        std::vector<Vertex>& outVertices,
        AtlasLayout const& atlas,
        SnowConfig const& cfg
    ) const;

    std::vector<Flake> const& flakes() const { return m_flakes; }
    std::vector<ButtonCap> const& caps() const { return m_caps; }
    std::vector<Puff> const& puffs() const { return m_puffs; }
    std::vector<Sparkle> const& sparkles() const { return m_sparkles; }

    int activeFlakeCount() const { return static_cast<int>(m_flakes.size()); }
    int snowyButtonCount() const;

private:
    std::vector<Flake> m_flakes;
    std::vector<ButtonCap> m_caps;
    std::vector<Puff> m_puffs;
    std::vector<Sparkle> m_sparkles;
    float m_time = 0.f;
    float m_sparkleCooldown = 0.25f;
    uint32_t m_rngState = 0x9E3779B9u;

    float rand01();
    float randRange(float lo, float hi);
    Flake makeFlake(Vec2 viewportSize, bool anywhereY);
    void spawnPuff(Vec2 pos, Vec2 vel, float size, float life, uint8_t glyph);
    ButtonCap* findCap(uint64_t id);
    ButtonCap const* findCap(uint64_t id) const;
};

} // namespace paimon::snow
