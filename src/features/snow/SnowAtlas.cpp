#include "SnowAtlas.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace cocos2d;

namespace paimon::snow {

namespace {

constexpr int kAtlasSize = 128;
constexpr float kInvSize = 1.f / static_cast<float>(kAtlasSize);
constexpr float kPi = 3.14159265358979323846f;

inline float smoothstep(float edge0, float edge1, float x) {
    float const t = std::clamp((x - edge0) / (edge1 - edge0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

inline float distSegment(float px, float py, float ax, float ay, float bx, float by) {
    float const abx = bx - ax;
    float const aby = by - ay;
    float const lenSq = abx * abx + aby * aby;
    float const t = lenSq > 1e-6f ? std::clamp(((px - ax) * abx + (py - ay) * aby) / lenSq, 0.f, 1.f) : 0.f;
    float const dx = px - (ax + abx * t);
    float const dy = py - (ay + aby * t);
    return std::sqrt(dx * dx + dy * dy);
}

inline void setPixel(std::vector<uint8_t>& rgba, int x, int y, uint8_t r, uint8_t g, uint8_t b, float alpha01) {
    if (x < 0 || x >= kAtlasSize || y < 0 || y >= kAtlasSize) return;
    size_t const idx = static_cast<size_t>((y * kAtlasSize + x) * 4);
    uint8_t const a = static_cast<uint8_t>(std::clamp(std::lround(alpha01 * 255.f), 0l, 255l));
    rgba[idx + 0] = r;
    rgba[idx + 1] = g;
    rgba[idx + 2] = b;
    rgba[idx + 3] = a;
}

AtlasUV cellUV(int x0, int y0, int x1, int y1) {
    return {
        (static_cast<float>(x0) + 0.5f) * kInvSize,
        (static_cast<float>(y0) + 0.5f) * kInvSize,
        (static_cast<float>(x1) - 0.5f) * kInvSize,
        (static_cast<float>(y1) - 0.5f) * kInvSize,
    };
}

} // namespace

SnowAtlas& SnowAtlas::get() {
    static auto* inst = new SnowAtlas();
    return *inst;
}

SnowAtlas::SnowAtlas() {
    buildLayout();
}

void SnowAtlas::buildLayout() {
    // 2px zero-alpha padding around every glyph prevents bilinear atlas bleeding.
    m_layout.bokeh = cellUV(2, 2, 62, 62);
    m_layout.flakeDot = cellUV(66, 2, 126, 62);
    m_layout.crystal = cellUV(2, 66, 62, 126);
    m_layout.sparkle = cellUV(66, 66, 110, 110);

    // Strip at x=[114..125], y=[66..125] (y=66 top, y=125 bottom in image coords -> v in [0,1])
    m_layout.capStrip.uMid = 119.5f * kInvSize;
    m_layout.capStrip.vTopEdge = 66.5f * kInvSize;
    m_layout.capStrip.vSolidTop = 76.5f * kInvSize;
    m_layout.capStrip.vSolidBot = 114.5f * kInvSize;
    m_layout.capStrip.vBotEdge = 124.5f * kInvSize;
}

CCTexture2D* SnowAtlas::texture() {
    if (m_texture) return m_texture;

    std::vector<uint8_t> rgba(static_cast<size_t>(kAtlasSize) * kAtlasSize * 4u, 0u);

    // 1. Cell (2..61, 2..61): soft Gaussian bokeh disc
    {
        float const cx = 31.5f;
        float const cy = 31.5f;
        float const maxR = 26.f;
        for (int y = 2; y < 62; ++y) {
            for (int x = 2; x < 62; ++x) {
                float const r = std::hypot(static_cast<float>(x) - cx, static_cast<float>(y) - cy) / maxR;
                if (r >= 1.f) continue;
                float const g = std::exp(-r * r * 4.2f) * (1.f - smoothstep(0.75f, 1.f, r));
                float const halo = 0.22f * (1.f - smoothstep(0.25f, 0.96f, r));
                float const a = std::clamp(std::max(g, halo), 0.f, 1.f);
                setPixel(rgba, x, y, 255, 255, 255, a);
            }
        }
    }

    // 2. Cell (66..125, 2..61): crisp icy core + soft outer halo
    {
        float const cx = 95.5f;
        float const cy = 31.5f;
        float const maxR = 26.f;
        for (int y = 2; y < 62; ++y) {
            for (int x = 66; x < 126; ++x) {
                float const r = std::hypot(static_cast<float>(x) - cx, static_cast<float>(y) - cy) / maxR;
                if (r >= 1.f) continue;
                float const core = 1.f - smoothstep(0.16f, 0.42f, r);
                float const glow = 0.55f * std::exp(-r * r * 6.5f) * (1.f - smoothstep(0.68f, 1.f, r));
                float const a = std::clamp(std::max(core, glow), 0.f, 1.f);
                setPixel(rgba, x, y, 255, 255, 255, a);
            }
        }
    }

    // 3. Cell (2..61, 66..125): 6-point dendritic crystal snowflake
    {
        float const cx = 31.5f;
        float const cy = 95.5f;
        float const armLen = 23.5f;
        std::array<float, 6> angles{};
        for (int i = 0; i < 6; ++i) angles[i] = static_cast<float>(i) * (kPi / 3.f);

        for (int y = 66; y < 126; ++y) {
            for (int x = 2; x < 62; ++x) {
                float const fx = static_cast<float>(x) - cx;
                float const fy = static_cast<float>(y) - cy;
                float const r = std::hypot(fx, fy);
                if (r > 27.5f) continue;

                float minD = 1e9f;
                for (float ang : angles) {
                    float const ux = std::cos(ang);
                    float const uy = std::sin(ang);
                    float const px = -uy;
                    float const py = ux;

                    // Primary arm
                    minD = std::min(minD, distSegment(fx, fy, 0.f, 0.f, ux * armLen, uy * armLen));

                    // Two pairs of angled dendritic branches per arm
                    for (int tier = 0; tier < 2; ++tier) {
                        float const dAlong = (tier == 0) ? 10.5f : 16.5f;
                        float const bLen = (tier == 0) ? 7.2f : 5.0f;
                        float const ox = ux * dAlong;
                        float const oy = uy * dAlong;
                        float const dirX1 = ux * 0.55f + px * 0.835f;
                        float const dirY1 = uy * 0.55f + py * 0.835f;
                        float const dirX2 = ux * 0.55f - px * 0.835f;
                        float const dirY2 = uy * 0.55f - py * 0.835f;
                        minD = std::min(minD, distSegment(fx, fy, ox, oy, ox + dirX1 * bLen, oy + dirY1 * bLen));
                        minD = std::min(minD, distSegment(fx, fy, ox, oy, ox + dirX2 * bLen, oy + dirY2 * bLen));
                    }
                }

                float const lineAlpha = 1.f - smoothstep(0.95f, 2.35f, minD);
                float const centerGlow = 0.85f * (1.f - smoothstep(1.8f, 5.2f, r));
                float const outerFade = 1.f - smoothstep(23.f, 27.5f, r);
                float const a = std::clamp(std::max(lineAlpha, centerGlow) * outerFade, 0.f, 1.f);
                setPixel(rgba, x, y, 255, 255, 255, a);
            }
        }
    }

    // 4. Cell (66..109, 66..109): 4-point diamond frost glint
    {
        float const cx = 87.5f;
        float const cy = 87.5f;
        for (int y = 66; y < 110; ++y) {
            for (int x = 66; x < 110; ++x) {
                float const ax = std::fabs(static_cast<float>(x) - cx);
                float const ay = std::fabs(static_cast<float>(y) - cy);
                float const r = std::hypot(ax, ay);
                if (r > 19.f) continue;
                float const hRay = std::exp(-ax * 0.14f - ay * 0.95f);
                float const vRay = std::exp(-ay * 0.14f - ax * 0.95f);
                float const core = std::exp(-r * r * 0.12f);
                float const fade = 1.f - smoothstep(14.f, 19.f, r);
                float const a = std::clamp(std::max({hRay, vRay, core}) * fade, 0.f, 1.f);
                setPixel(rgba, x, y, 255, 255, 255, a);
            }
        }
    }

    // 5. Strip (114..125, 66..125): vertically feathered white strip for fluffy snow caps
    {
        for (int y = 66; y <= 125; ++y) {
            float alpha = 1.f;
            if (y < 76) {
                alpha = smoothstep(66.f, 76.f, static_cast<float>(y));
            } else if (y > 115) {
                alpha = 1.f - smoothstep(115.f, 125.f, static_cast<float>(y));
            }
            for (int x = 114; x <= 125; ++x) {
                setPixel(rgba, x, y, 255, 255, 255, alpha);
            }
        }
    }

    auto* tex = new CCTexture2D();
    bool const ok = tex->initWithData(
        rgba.data(),
        kCCTexture2DPixelFormat_RGBA8888,
        kAtlasSize,
        kAtlasSize,
        CCSize{static_cast<float>(kAtlasSize), static_cast<float>(kAtlasSize)}
    );
    if (!ok) {
        tex->release();
        geode::log::error("[SnowAtlas] Failed to create procedural snow atlas texture");
        return nullptr;
    }

    ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    tex->setTexParameters(&params);
    m_texture = tex;
    return m_texture;
}

void SnowAtlas::invalidate(bool deleteTexture) {
    if (!m_texture) return;
    if (deleteTexture) {
        m_texture->release();
    }
    m_texture = nullptr;
}

} // namespace paimon::snow
