#include "SnowSimulation.hpp"

#include <algorithm>
#include <cmath>

namespace paimon::snow {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.f * kPi;

inline float clamp01(float v) {
    return std::clamp(v, 0.f, 1.f);
}

inline float smoothstep01(float t) {
    t = clamp01(t);
    return t * t * (3.f - 2.f * t);
}

inline float binU(int bin) {
    return (static_cast<float>(bin) + 0.5f) / static_cast<float>(kContourBins);
}

inline bool isBinDrawable(ContourProfile const& c, int bin) {
    return bin >= 0 && bin < kContourBins && c.surfaceY[bin] >= 0.f && c.catchWeight[bin] > 0.02f;
}

inline bool isCliffBreak(ContourProfile const& c, int leftBin, int rightBin) {
    return std::fabs(c.surfaceY[rightBin] - c.surfaceY[leftBin]) > kCliffThresholdY;
}

inline float distPointToSegmentSq(Vec2 p, Vec2 a, Vec2 b, float& outT) {
    float const abx = b.x - a.x;
    float const aby = b.y - a.y;
    float const lenSq = abx * abx + aby * aby;
    if (lenSq <= 1e-5f) {
        outT = 0.f;
        float const dx = p.x - a.x;
        float const dy = p.y - a.y;
        return dx * dx + dy * dy;
    }
    outT = std::clamp(((p.x - a.x) * abx + (p.y - a.y) * aby) / lenSq, 0.f, 1.f);
    float const cx = a.x + abx * outT;
    float const cy = a.y + aby * outT;
    float const dx = p.x - cx;
    float const dy = p.y - cy;
    return dx * dx + dy * dy;
}

inline float capMaxLimit(ButtonLedge const& ledge, SnowConfig const& cfg) {
    float const h = ledgeHeight(ledge);
    if (h <= 1.f) return 0.f;
    if (h < 36.f) {
        return std::max(0.f, std::min(cfg.maxPileHeight * 0.65f, h * 0.21f));
    }
    return std::max(0.f, std::min(cfg.maxPileHeight, h * 0.24f));
}

inline bool pointInsideRect(Vec2 p, Rect const& r) {
    return p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h;
}

inline Vec2 clampPointToRect(Vec2 p, Rect const& r) {
    return {
        std::clamp(p.x, r.x, r.x + r.w),
        std::clamp(p.y, r.y, r.y + r.h),
    };
}

inline void finalizeSegmentWeights(ContourProfile& prof, float aspectRatio) {
    float const invAspect = 1.f / std::max(0.25f, aspectRatio);

    int i = 0;
    while (i < kContourBins) {
        if (prof.surfaceY[i] < 0.f) {
            prof.catchWeight[i] = 0.f;
            ++i;
            continue;
        }
        int segStart = i;
        int segEnd = i;
        while (segEnd + 1 < kContourBins &&
               prof.surfaceY[segEnd + 1] >= 0.f &&
               !isCliffBreak(prof, segEnd, segEnd + 1)) {
            ++segEnd;
        }

        int const segLen = segEnd - segStart + 1;
        if (segLen < 2) {
            prof.surfaceY[segStart] = -1.f;
            prof.catchWeight[segStart] = 0.f;
            i = segEnd + 1;
            continue;
        }

        // Smooth pixel quantization within the contiguous segment (never across cliffs)
        std::array<float, kContourBins> smoothed = prof.surfaceY;
        for (int b = segStart + 1; b < segEnd; ++b) {
            smoothed[b] = 0.2f * prof.surfaceY[b - 1] +
                          0.6f * prof.surfaceY[b] +
                          0.2f * prof.surfaceY[b + 1];
        }
        for (int b = segStart; b <= segEnd; ++b) {
            prof.surfaceY[b] = smoothed[b];
        }

        for (int b = segStart; b <= segEnd; ++b) {
            float const segU = static_cast<float>(b - segStart) / static_cast<float>(segLen - 1);
            float const endTaper = std::pow(std::max(0.f, std::sin(segU * kPi)), 0.45f);

            int const prevB = std::max(segStart, b - 1);
            int const nextB = std::min(segEnd, b + 1);
            float const du = std::max(1e-3f, static_cast<float>(nextB - prevB) / static_cast<float>(kContourBins));
            float const dy = std::fabs(prof.surfaceY[nextB] - prof.surfaceY[prevB]);
            float const slope = (dy / du) * invAspect;
            float const slopeFactor = 1.f - smoothstep01((slope - 0.75f) / 1.4f) * 0.75f;

            prof.catchWeight[b] = std::clamp(endTaper * slopeFactor, 0.f, 1.f);
        }

        i = segEnd + 1;
    }

    prof.valid = false;
    for (int b = 0; b < kContourBins; ++b) {
        if (isBinDrawable(prof, b)) {
            prof.valid = true;
            break;
        }
    }
}

inline float sampleSegmentValue(
    std::array<float, kContourBins> const& arr,
    int segStart,
    int segEnd,
    float fBin
) {
    float const clamped = std::clamp(fBin, static_cast<float>(segStart), static_cast<float>(segEnd));
    int const i1 = std::clamp(static_cast<int>(std::floor(clamped)), segStart, segEnd);
    int const i0 = std::max(segStart, i1 - 1);
    int const i2 = std::min(segEnd, i1 + 1);
    int const i3 = std::min(segEnd, i1 + 2);
    float const t = clamped - static_cast<float>(i1);
    float const t2 = t * t;
    float const t3 = t2 * t;

    float const p0 = arr[i0];
    float const p1 = arr[i1];
    float const p2 = arr[i2];
    float const p3 = arr[i3];
    return 0.5f * (
        (2.f * p1) +
        (-p0 + p2) * t +
        (2.f * p0 - 5.f * p1 + 4.f * p2 - p3) * t2 +
        (-p0 + 3.f * p1 - 3.f * p2 + p3) * t3
    );
}

struct ThemePalette {
    Color4B flakeFar{};
    Color4B flakeMid{};
    Color4B flakeNear{};
    Color4B shadowBase{};
    Color4B capBottom{};
    Color4B capMid{};
    Color4B capCrest{};
    Color4B sparkle{};
};

inline ThemePalette paletteForTheme(int themeInt) {
    switch (static_cast<SnowTheme>(themeInt)) {
        case SnowTheme::PureWhite:
            return {
                {240, 246, 255, 255},
                {252, 254, 255, 255},
                {255, 255, 255, 255},
                {28, 42, 72, 255},
                {218, 232, 248, 255},
                {245, 250, 255, 255},
                {255, 255, 255, 255},
                {255, 255, 255, 255},
            };
        case SnowTheme::AuroraFrost:
            return {
                {196, 244, 255, 255},
                {226, 248, 255, 255},
                {238, 238, 255, 255},
                {24, 48, 86, 255},
                {190, 232, 252, 255},
                {234, 248, 255, 255},
                {252, 254, 255, 255},
                {205, 252, 255, 255},
            };
        case SnowTheme::GlacierIce:
        default:
            return {
                {212, 234, 255, 255},
                {238, 248, 255, 255},
                {250, 254, 255, 255},
                {24, 44, 82, 255},
                {195, 228, 255, 255},
                {242, 250, 255, 255},
                {255, 255, 255, 255},
                {225, 248, 255, 255},
            };
    }
}

inline Color4B withAlpha(Color4B c, float alpha01) {
    uint8_t const a = static_cast<uint8_t>(std::clamp(std::lround(clamp01(alpha01) * 255.f), 0l, 255l));
    return {c.r, c.g, c.b, a};
}

inline void emitRotatedQuad(
    std::vector<Vertex>& out,
    float cx,
    float cy,
    float halfSize,
    float rot,
    AtlasUV const& uv,
    Color4B color
) {
    if (color.a == 0 || halfSize <= 0.1f) return;
    float const c = std::cos(rot);
    float const s = std::sin(rot);
    float const dx0 = (-halfSize) * c - (-halfSize) * s;
    float const dy0 = (-halfSize) * s + (-halfSize) * c;
    float const dx1 = (halfSize) * c - (-halfSize) * s;
    float const dy1 = (halfSize) * s + (-halfSize) * c;

    float const x0 = cx + dx0, y0 = cy + dy0;
    float const x1 = cx + dx1, y1 = cy + dy1;
    float const x2 = cx - dx0, y2 = cy - dy0;
    float const x3 = cx - dx1, y3 = cy - dy1;

    out.push_back({x0, y0, color, uv.u0, uv.v1});
    out.push_back({x1, y1, color, uv.u1, uv.v1});
    out.push_back({x2, y2, color, uv.u1, uv.v0});

    out.push_back({x0, y0, color, uv.u0, uv.v1});
    out.push_back({x2, y2, color, uv.u1, uv.v0});
    out.push_back({x3, y3, color, uv.u0, uv.v0});
}

inline void emitQuadBand(
    std::vector<Vertex>& out,
    Vec2 const& b0,
    Vec2 const& b1,
    Vec2 const& t0,
    Vec2 const& t1,
    float uCoord,
    float vBot,
    float vTop,
    Color4B const& cBot0,
    Color4B const& cBot1,
    Color4B const& cTop0,
    Color4B const& cTop1
) {
    out.push_back({b0.x, b0.y, cBot0, uCoord, vBot});
    out.push_back({b1.x, b1.y, cBot1, uCoord, vBot});
    out.push_back({t1.x, t1.y, cTop1, uCoord, vTop});

    out.push_back({b0.x, b0.y, cBot0, uCoord, vBot});
    out.push_back({t1.x, t1.y, cTop1, uCoord, vTop});
    out.push_back({t0.x, t0.y, cTop0, uCoord, vTop});
}

} // namespace

ContourProfile buildProfileFromAlphaMask(
    uint8_t const* rgbaBottomUp,
    int width,
    int height,
    float aspectRatio,
    bool isWideAsset
) {
    ContourProfile prof;
    if (!rgbaBottomUp || width <= 0 || height <= 0) return prof;

    std::vector<float> colTop(static_cast<size_t>(width), -1.f);
    for (int x = 0; x < width; ++x) {
        for (int y = height - 1; y >= 0; --y) {
            size_t const idx = static_cast<size_t>((y * width + x) * 4);
            if (rgbaBottomUp[idx + 3] >= 115) {
                colTop[x] = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
                break;
            }
        }
    }

    float maxSurfaceY = -1.f;
    for (int b = 0; b < kContourBins; ++b) {
        int const x0 = std::clamp((b * width) / kContourBins, 0, width - 1);
        int const x1 = std::clamp(((b + 1) * width) / kContourBins, x0 + 1, width);
        float bestY = -1.f;
        for (int x = x0; x < x1; ++x) {
            if (colTop[x] > bestY) bestY = colTop[x];
        }
        prof.surfaceY[b] = bestY;
        if (bestY > maxSurfaceY) maxSurfaceY = bestY;
    }

    if (maxSurfaceY < 0.f) return prof;

    // For compact buttons (e.g. Daily chest + "DAILY" label below), drop low appendages
    // while keeping stepped shoulders like the Play '+' corners (drop ~0.2..0.35).
    if (!isWideAsset) {
        float const minKeepY = maxSurfaceY - 0.52f;
        for (int b = 0; b < kContourBins; ++b) {
            if (prof.surfaceY[b] >= 0.f && prof.surfaceY[b] < minKeepY) {
                prof.surfaceY[b] = -1.f;
            }
        }
    }

    finalizeSegmentWeights(prof, aspectRatio);
    return prof;
}

ContourProfile makeRoundedRectProfile(float cornerFrac) {
    ContourProfile prof;
    float const cf = std::clamp(cornerFrac, 0.02f, 0.30f);
    for (int b = 0; b < kContourBins; ++b) {
        float const u = binU(b);
        if (u < 0.04f || u > 0.96f) {
            prof.surfaceY[b] = -1.f;
            continue;
        }
        float edgeDist = std::min(u, 1.f - u);
        float y = 0.97f;
        if (edgeDist < cf) {
            float const t = 1.f - edgeDist / cf;
            y -= 0.08f * (1.f - std::sqrt(std::max(0.f, 1.f - t * t)));
        }
        prof.surfaceY[b] = y;
    }
    finalizeSegmentWeights(prof, 1.4f);
    return prof;
}

ContourProfile makeCircleProfile() {
    ContourProfile prof;
    for (int b = 0; b < kContourBins; ++b) {
        float const u = binU(b);
        float const dx = (u - 0.5f) / 0.45f;
        if (std::fabs(u - 0.5f) > 0.40f || std::fabs(dx) >= 1.f) {
            prof.surfaceY[b] = -1.f;
            continue;
        }
        prof.surfaceY[b] = 0.5f + 0.47f * std::sqrt(std::max(0.f, 1.f - dx * dx));
    }
    finalizeSegmentWeights(prof, 1.0f);
    return prof;
}

SnowSimulation::SnowSimulation() {
    m_flakes.reserve(320);
    m_caps.reserve(80);
    m_puffs.reserve(kMaxPuffs);
    m_sparkles.reserve(kMaxSparkles);
}

void SnowSimulation::reset() {
    m_flakes.clear();
    m_caps.clear();
    m_puffs.clear();
    m_sparkles.clear();
    m_time = 0.f;
    m_sparkleCooldown = 0.25f;
}

void SnowSimulation::clearCaps() {
    m_caps.clear();
    m_sparkles.clear();
}

void SnowSimulation::blowAllSnowAway() {
    for (auto& cap : m_caps) {
        for (int i = 0; i < kCapBins; ++i) {
            float const h = cap.bins[i];
            if (h > 0.4f && isBinDrawable(cap.ledge.contour, i)) {
                Vec2 const basePos = worldPointOnLedge(cap.ledge, binU(i), cap.ledge.contour.surfaceY[i]);
                Vec2 const pos{basePos.x, basePos.y + h * 0.4f};
                int const burst = (i % 3 == 0) ? 2 : 1;
                for (int b = 0; b < burst; ++b) {
                    Vec2 const vel{randRange(-75.f, 95.f), randRange(45.f, 125.f)};
                    spawnPuff(pos, vel, randRange(3.8f, 7.2f), randRange(0.42f, 0.82f),
                              (rand01() < 0.35f) ? 2 : 1);
                }
            }
            cap.bins[i] = 0.f;
        }
    }
    m_sparkles.clear();
}

int SnowSimulation::snowyButtonCount() const {
    int count = 0;
    for (auto const& cap : m_caps) {
        if (cap.visibleAlpha <= 0.05f) continue;
        float maxH = 0.f;
        for (float b : cap.bins) maxH = std::max(maxH, b);
        if (maxH > 0.5f) ++count;
    }
    return count;
}

float SnowSimulation::rand01() {
    uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x ? x : 0x6D2B79F5u;
    return static_cast<float>(m_rngState & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

float SnowSimulation::randRange(float lo, float hi) {
    return lo + (hi - lo) * rand01();
}

SnowSimulation::Flake SnowSimulation::makeFlake(Vec2 viewportSize, bool anywhereY) {
    Flake f;
    float const r = rand01();
    if (r < 0.36f) {
        f.layer = 0;
        f.baseVy = -randRange(14.f, 24.f);
        f.size = randRange(2.8f, 5.0f);
        f.alpha = randRange(0.28f, 0.48f);
        f.swayAmp = randRange(4.f, 9.f);
        f.swayFreq = randRange(0.6f, 1.2f);
        f.glyph = 0;
    } else if (r < 0.80f) {
        f.layer = 1;
        f.baseVy = -randRange(26.f, 42.f);
        f.size = randRange(4.2f, 7.6f);
        f.alpha = randRange(0.55f, 0.85f);
        f.swayAmp = randRange(8.f, 16.f);
        f.swayFreq = randRange(0.9f, 1.7f);
        f.glyph = (rand01() < 0.38f) ? 2 : 1;
    } else {
        f.layer = 2;
        f.baseVy = -randRange(44.f, 66.f);
        f.size = randRange(6.8f, 11.4f);
        f.alpha = randRange(0.40f, 0.70f);
        f.swayAmp = randRange(12.f, 24.f);
        f.swayFreq = randRange(1.1f, 2.0f);
        f.glyph = (rand01() < 0.25f) ? 2 : 0;
    }

    float const padX = 24.f;
    f.x = randRange(-padX, std::max(40.f, viewportSize.x) + padX);
    f.y = anywhereY
        ? randRange(0.f, std::max(40.f, viewportSize.y))
        : std::max(40.f, viewportSize.y) + randRange(4.f, 32.f);
    f.vx = randRange(-6.f, 6.f);
    f.vy = f.baseVy;
    f.phase = randRange(0.f, kTwoPi);
    f.twinklePhase = randRange(0.f, kTwoPi);
    f.rot = randRange(0.f, kTwoPi);
    f.rotSpeed = randRange(-1.4f, 1.4f);
    return f;
}

void SnowSimulation::spawnPuff(Vec2 pos, Vec2 vel, float size, float life, uint8_t glyph) {
    if (m_puffs.size() >= static_cast<size_t>(kMaxPuffs)) {
        m_puffs.erase(m_puffs.begin());
    }
    Puff p;
    p.x = pos.x;
    p.y = pos.y;
    p.vx = vel.x;
    p.vy = vel.y;
    p.size = size;
    p.life = life;
    p.maxLife = std::max(0.15f, life);
    p.rot = randRange(0.f, kTwoPi);
    p.rotSpeed = randRange(-3.2f, 3.2f);
    p.glyph = glyph;
    m_puffs.push_back(p);
}

SnowSimulation::ButtonCap* SnowSimulation::findCap(uint64_t id) {
    for (auto& cap : m_caps) {
        if (cap.id == id) return &cap;
    }
    return nullptr;
}

SnowSimulation::ButtonCap const* SnowSimulation::findCap(uint64_t id) const {
    for (auto const& cap : m_caps) {
        if (cap.id == id) return &cap;
    }
    return nullptr;
}

void SnowSimulation::step(
    float dt,
    Vec2 viewportSize,
    SnowConfig const& cfg,
    bool isMobile,
    std::vector<ButtonLedge> const& ledges,
    std::vector<BrushStroke> const& strokes
) {
    if (!std::isfinite(dt) || dt <= 0.f) return;
    dt = std::clamp(dt, 0.f, 0.05f);
    if (viewportSize.x < 10.f || viewportSize.y < 10.f) return;

    m_time += dt;

    int const wantFlakes = targetFlakeCount(cfg, isMobile);
    while (static_cast<int>(m_flakes.size()) < wantFlakes) {
        m_flakes.push_back(makeFlake(viewportSize, true));
    }
    if (static_cast<int>(m_flakes.size()) > wantFlakes) {
        m_flakes.resize(static_cast<size_t>(wantFlakes));
    }

    for (auto& cap : m_caps) {
        cap.ledge.activeThisFrame = false;
    }
    for (auto const& ledge : ledges) {
        if (ledge.id == 0 || !ledge.contour.valid) continue;
        if (auto* existing = findCap(ledge.id)) {
            existing->ledge = ledge;
            existing->ledge.activeThisFrame = true;
            existing->unseenTimer = 0.f;
        } else {
            ButtonCap cap;
            cap.id = ledge.id;
            cap.ledge = ledge;
            cap.ledge.activeThisFrame = true;
            cap.visibleAlpha = 0.25f;
            cap.unseenTimer = 0.f;
            cap.seed = static_cast<float>((ledge.id * 2654435761u) & 0xFFFFu) * 0.001f;
            m_caps.push_back(cap);
        }
    }

    for (auto it = m_caps.begin(); it != m_caps.end();) {
        if (it->ledge.activeThisFrame) {
            it->visibleAlpha = std::min(1.f, it->visibleAlpha + dt * 5.5f);
            for (int b = 0; b < kCapBins; ++b) {
                if (!isBinDrawable(it->ledge.contour, b)) {
                    it->bins[b] = 0.f;
                }
            }
            ++it;
        } else {
            it->unseenTimer += dt;
            it->visibleAlpha = std::max(0.f, it->visibleAlpha - dt * 4.5f);
            if (it->unseenTimer > 3.5f) {
                it = m_caps.erase(it);
            } else {
                ++it;
            }
        }
    }

    if (cfg.accumulationRate <= 0.01f) {
        for (auto& cap : m_caps) {
            for (float& b : cap.bins) {
                b = std::max(0.f, b - dt * 8.f);
            }
        }
    }

    // Apply pointer/touch brush strokes to flakes and accumulated caps
    for (auto const& stroke : strokes) {
        float const radius = std::max(12.f, stroke.radius);
        float const radiusSq = radius * radius;
        float const wakeRadius = radius * 1.45f;
        float const wakeRadiusSq = wakeRadius * wakeRadius;
        float const vx = stroke.velocity.x;
        float const vy = stroke.velocity.y;
        float const speed = std::sqrt(vx * vx + vy * vy);
        float const strokeDist = std::hypot(stroke.to.x - stroke.from.x, stroke.to.y - stroke.from.y);
        float const travelFactor = std::clamp(strokeDist / std::max(10.f, radius * 0.90f), 0.04f, 1.0f);
        float const speedFactor = std::clamp((speed - 25.f) / 360.f, 0.14f, 1.35f);

        for (auto& flake : m_flakes) {
            if (flake.layer == 0) continue;
            float t = 0.f;
            float const dSq = distPointToSegmentSq({flake.x, flake.y}, stroke.from, stroke.to, t);
            if (dSq < wakeRadiusSq) {
                float const d = std::sqrt(dSq);
                float const falloff = smoothstep01(1.f - d / wakeRadius);
                float const cx = stroke.from.x + (stroke.to.x - stroke.from.x) * t;
                float const cy = stroke.from.y + (stroke.to.y - stroke.from.y) * t;
                float ox = flake.x - cx;
                float oy = flake.y - cy;
                float const olen = std::sqrt(ox * ox + oy * oy);
                if (olen > 1e-3f) {
                    ox /= olen;
                    oy /= olen;
                } else {
                    ox = 0.f;
                    oy = 1.f;
                }
                flake.vx += (vx * 0.42f + ox * 75.f) * falloff * stroke.strength * dt * 16.f;
                flake.vy += (vy * 0.35f + oy * 55.f + 22.f) * falloff * stroke.strength * dt * 16.f;
                flake.vx = std::clamp(flake.vx, -240.f, 240.f);
                flake.vy = std::clamp(flake.vy, -180.f, 220.f);
            }
        }

        float const strokeMinX = std::min(stroke.from.x, stroke.to.x) - radius - cfg.maxPileHeight;
        float const strokeMaxX = std::max(stroke.from.x, stroke.to.x) + radius + cfg.maxPileHeight;
        float const strokeMinY = std::min(stroke.from.y, stroke.to.y) - radius - cfg.maxPileHeight;
        float const strokeMaxY = std::max(stroke.from.y, stroke.to.y) + radius + cfg.maxPileHeight;

        for (auto& cap : m_caps) {
            if (!cap.ledge.activeThisFrame || cap.visibleAlpha < 0.1f) continue;

            Vec2 const p00 = cap.ledge.origin;
            Vec2 const p10 = worldPointOnLedge(cap.ledge, 1.f, 0.f);
            Vec2 const p01 = worldPointOnLedge(cap.ledge, 0.f, 1.f);
            Vec2 const p11 = worldPointOnLedge(cap.ledge, 1.f, 1.f);
            float const capMinX = std::min({p00.x, p10.x, p01.x, p11.x});
            float const capMaxX = std::max({p00.x, p10.x, p01.x, p11.x});
            float const capMinY = std::min({p00.y, p10.y, p01.y, p11.y}) - 6.f;
            float const capMaxY = std::max({p00.y, p10.y, p01.y, p11.y}) + cfg.maxPileHeight;

            if (capMaxX < strokeMinX || capMinX > strokeMaxX ||
                capMaxY < strokeMinY || capMinY > strokeMaxY) {
                continue;
            }

            Vec2 const normal = ledgeUpNormal(cap.ledge);
            float const limit = capMaxLimit(cap.ledge, cfg);
            int const pushDir = (std::fabs(vx) > 35.f) ? (vx > 0.f ? 1 : -1) : 0;
            std::array<float, kCapBins> nextBins = cap.bins;

            for (int i = 0; i < kCapBins; ++i) {
                float const h = cap.bins[i];
                if (h <= 0.02f || !isBinDrawable(cap.ledge.contour, i)) continue;

                Vec2 const basePos = worldPointOnLedge(cap.ledge, binU(i), cap.ledge.contour.surfaceY[i]);
                Vec2 const testPos{
                    basePos.x + normal.x * (h * 0.45f),
                    basePos.y + normal.y * (h * 0.45f)
                };
                if (cap.ledge.hasClip && !pointInsideRect(testPos, cap.ledge.clipRect)) continue;

                float t = 0.f;
                float const dSq = distPointToSegmentSq(testPos, stroke.from, stroke.to, t);
                if (dSq < radiusSq) {
                    float const d = std::sqrt(dSq);
                    float const falloff = smoothstep01(1.f - d / radius);
                    float const cohesion = 0.48f + 0.52f * clamp01(h / 4.5f);
                    float const removeFrac = std::clamp(
                        falloff * stroke.strength * speedFactor * travelFactor * cohesion * 0.58f,
                        0.f, 0.42f);
                    float const removed = std::min(
                        h, h * removeFrac + 0.22f * falloff * stroke.strength * travelFactor * cohesion);
                    nextBins[i] = std::max(0.f, nextBins[i] - removed);

                    // Lateral snowplow displacement along swipe direction
                    bool spilledOffEdge = false;
                    if (pushDir != 0 && removed > 0.05f) {
                        int const nb = i + pushDir;
                        bool const validNb = (nb >= 0 && nb < kCapBins) &&
                            isBinDrawable(cap.ledge.contour, nb) &&
                            !isCliffBreak(cap.ledge.contour, std::min(i, nb), std::max(i, nb));
                        float const pushedMass = removed * 0.35f;
                        if (validNb) {
                            float const nbMax = limit * cap.ledge.contour.catchWeight[nb] * 1.18f;
                            nextBins[nb] = std::min(nbMax, nextBins[nb] + pushedMass);
                        } else {
                            spilledOffEdge = true;
                        }
                    }

                    if (removed > 0.20f) {
                        int const numPuffs = (removed > 1.6f || spilledOffEdge) ? 2 : 1;
                        for (int p = 0; p < numPuffs; ++p) {
                            bool const heavyClump = spilledOffEdge || (rand01() < 0.35f);
                            Vec2 const pVel{
                                vx * randRange(0.18f, 0.42f) + randRange(-42.f, 42.f),
                                vy * randRange(0.14f, 0.34f) + (heavyClump ? randRange(12.f, 48.f) : randRange(32.f, 82.f))
                            };
                            spawnPuff(testPos, pVel,
                                      heavyClump ? randRange(4.2f, 6.2f) : randRange(2.8f, 4.8f),
                                      heavyClump ? randRange(0.38f, 0.68f) : randRange(0.30f, 0.58f),
                                      (rand01() < 0.3f) ? 2 : 1);
                        }
                    }
                }
            }
            cap.bins = nextBins;
        }
    }

    float const windX = cfg.windStrength * (
        14.f + 11.f * std::sin(m_time * 0.37f) + 6.f * std::sin(m_time * 0.91f + 1.4f)
    );

    float const padX = 28.f;
    for (auto& f : m_flakes) {
        float const prevY = f.y;

        float const layerScale = (f.layer == 0) ? 0.55f : (f.layer == 1 ? 0.90f : 1.18f);
        float const swayVx = f.swayAmp * std::sin(m_time * f.swayFreq + f.phase);
        float const targetVx = windX * layerScale + swayVx;
        f.vx += (targetVx - f.vx) * std::min(1.f, dt * 3.2f);
        f.vy += (f.baseVy - f.vy) * std::min(1.f, dt * 3.6f);

        f.x += f.vx * dt;
        f.y += f.vy * dt;
        f.rot += f.rotSpeed * dt;

        if (f.x < -padX) f.x = viewportSize.x + padX;
        else if (f.x > viewportSize.x + padX) f.x = -padX;

        bool landed = false;
        if (cfg.accumulationRate > 0.01f && f.layer > 0 && f.vy < 0.f && !m_caps.empty()) {
            for (auto& cap : m_caps) {
                if (!cap.ledge.activeThisFrame || cap.visibleAlpha < 0.35f) continue;

                float const denom = cap.ledge.axisX.x;
                if (std::fabs(denom) < 4.f) continue;
                float const u = (f.x - cap.ledge.origin.x) / denom;
                if (u <= 0.01f || u >= 0.99f) continue;

                int const centerBin = std::clamp(
                    static_cast<int>(std::floor(u * static_cast<float>(kCapBins))),
                    0, kCapBins - 1);
                if (!isBinDrawable(cap.ledge.contour, centerBin)) continue;

                Vec2 const surf = worldPointOnLedge(cap.ledge, u, cap.ledge.contour.surfaceY[centerBin]);
                float const currentH = cap.bins[centerBin];
                if (prevY >= surf.y - 2.f && f.y <= surf.y + currentH + 1.5f) {
                    if (cap.ledge.hasClip && !pointInsideRect(surf, cap.ledge.clipRect)) {
                        continue;
                    }
                    float const limit = capMaxLimit(cap.ledge, cfg);
                    float const binLimit = limit * cap.ledge.contour.catchWeight[centerBin];
                    if (currentH < binLimit) {
                        float const deposit = cfg.accumulationRate * f.size * 0.22f;
                        static constexpr float kKernel[3] = {0.22f, 0.56f, 0.22f};
                        for (int k = -1; k <= 1; ++k) {
                            int const b = centerBin + k;
                            if (b < 0 || b >= kCapBins) continue;
                            if (!isBinDrawable(cap.ledge.contour, b)) continue;
                            if (k != 0 && isCliffBreak(cap.ledge.contour, std::min(centerBin, b), std::max(centerBin, b))) {
                                continue;
                            }
                            float const bLimit = limit * cap.ledge.contour.catchWeight[b];
                            cap.bins[b] = std::min(bLimit, cap.bins[b] + deposit * kKernel[k + 1]);
                        }
                    }
                    landed = true;
                    break;
                }
            }
        }

        if (landed || f.y < -18.f) {
            f = makeFlake(viewportSize, false);
        }
    }

    // Gentle ambient dusting + segment-safe angle-of-repose relaxation
    for (auto& cap : m_caps) {
        if (!cap.ledge.activeThisFrame) continue;
        float const limit = capMaxLimit(cap.ledge, cfg);
        if (limit <= 0.1f) continue;

        if (cfg.accumulationRate > 0.01f && cap.visibleAlpha > 0.5f) {
            float const trickle = cfg.accumulationRate * (0.45f + 0.55f * cfg.density) * dt * 0.42f;
            for (int i = 0; i < kCapBins; ++i) {
                if (!isBinDrawable(cap.ledge.contour, i)) {
                    cap.bins[i] = 0.f;
                    continue;
                }
                float const localLimit = limit * cap.ledge.contour.catchWeight[i];
                if (cap.bins[i] < localLimit) {
                    float const u = binU(i);
                    float const noise = 0.72f + 0.28f * std::sin(u * 13.f + cap.seed + m_time * 0.2f);
                    cap.bins[i] = std::min(localLimit, cap.bins[i] + trickle * noise);
                }
            }
        }

        float const relax = std::min(0.4f, 0.18f * dt * 20.f);
        for (int i = 0; i + 1 < kCapBins; ++i) {
            if (!isBinDrawable(cap.ledge.contour, i) ||
                !isBinDrawable(cap.ledge.contour, i + 1) ||
                isCliffBreak(cap.ledge.contour, i, i + 1)) {
                continue;
            }
            float const diff = cap.bins[i] - cap.bins[i + 1];
            if (std::fabs(diff) > 1.25f) {
                float const transfer = (diff - (diff > 0.f ? 1.25f : -1.25f)) * relax;
                cap.bins[i] = std::max(0.f, cap.bins[i] - transfer);
                cap.bins[i + 1] = std::max(0.f, cap.bins[i + 1] + transfer);
            }
        }
    }

    for (auto it = m_puffs.begin(); it != m_puffs.end();) {
        it->life -= dt;
        if (it->life <= 0.f) {
            it = m_puffs.erase(it);
            continue;
        }
        it->vx *= std::max(0.f, 1.f - dt * 2.4f);
        it->vy -= 130.f * dt;
        it->x += it->vx * dt;
        it->y += it->vy * dt;
        it->rot += it->rotSpeed * dt;
        ++it;
    }

    for (auto it = m_sparkles.begin(); it != m_sparkles.end();) {
        it->life -= dt;
        if (it->life <= 0.f || !cfg.frostSparkles) {
            it = m_sparkles.erase(it);
        } else {
            ++it;
        }
    }

    if (cfg.frostSparkles && !m_caps.empty()) {
        m_sparkleCooldown -= dt;
        if (m_sparkleCooldown <= 0.f && m_sparkles.size() < static_cast<size_t>(kMaxSparkles)) {
            m_sparkleCooldown = randRange(0.14f, 0.34f);
            size_t const startIdx = static_cast<size_t>(randRange(0.f, static_cast<float>(m_caps.size())));
            for (size_t attempt = 0; attempt < m_caps.size(); ++attempt) {
                auto const& cap = m_caps[(startIdx + attempt) % m_caps.size()];
                if (!cap.ledge.activeThisFrame || cap.visibleAlpha < 0.6f) continue;
                int const bin = std::clamp(static_cast<int>(randRange(1.f, static_cast<float>(kCapBins - 1))), 0, kCapBins - 1);
                if (isBinDrawable(cap.ledge.contour, bin) && cap.bins[bin] > 2.8f) {
                    Sparkle sp;
                    sp.ledgeId = cap.id;
                    sp.bin = bin;
                    sp.maxLife = randRange(0.65f, 1.35f);
                    sp.life = sp.maxLife;
                    sp.size = randRange(4.8f, 8.2f);
                    m_sparkles.push_back(sp);
                    break;
                }
            }
        }
    }
}

void SnowSimulation::buildVertices(
    std::vector<Vertex>& outVertices,
    AtlasLayout const& atlas,
    SnowConfig const& cfg
) const {
    outVertices.clear();
    ThemePalette const pal = paletteForTheme(cfg.theme);

    auto emitFlake = [&](Flake const& f, Color4B baseColor) {
        float const twinkle = 0.80f + 0.20f * std::sin(m_time * 2.4f + f.twinklePhase);
        Color4B const col = withAlpha(baseColor, f.alpha * twinkle);
        AtlasUV const& uv = (f.glyph == 0) ? atlas.bokeh
                          : (f.glyph == 2 ? atlas.crystal : atlas.flakeDot);
        emitRotatedQuad(outVertices, f.x, f.y, f.size * 0.5f, f.rot, uv, col);
    };

    // Pass 1: Far flakes
    for (auto const& f : m_flakes) {
        if (f.layer == 0) emitFlake(f, pal.flakeFar);
    }

    // Pass 2: Adaptive multi-segment button & asset snow caps
    float const vTopEdge = atlas.capStrip.vTopEdge;
    float const vSolidTop = atlas.capStrip.vSolidTop;
    float const vSolidBot = atlas.capStrip.vSolidBot;
    float const vBotEdge = atlas.capStrip.vBotEdge;
    float const uStrip = atlas.capStrip.uMid;

    for (auto const& cap : m_caps) {
        if (cap.visibleAlpha <= 0.01f || !cap.ledge.contour.valid) continue;

        float const worldW = ledgeWidth(cap.ledge);
        float const worldH = ledgeHeight(cap.ledge);
        if (worldW < 8.f || worldH < 8.f) continue;

        Vec2 const normal = ledgeUpNormal(cap.ledge);
        // Embed base slightly into top sprite border so snow sits 100% flush with zero floating gap
        float const sink = std::clamp(worldH * 0.032f, 0.8f, 2.2f);
        float const va = cap.visibleAlpha;

        int b = 0;
        while (b < kCapBins) {
            if (!isBinDrawable(cap.ledge.contour, b)) {
                ++b;
                continue;
            }
            int segStart = b;
            int segEnd = b;
            while (segEnd + 1 < kCapBins &&
                   isBinDrawable(cap.ledge.contour, segEnd + 1) &&
                   !isCliffBreak(cap.ledge.contour, segEnd, segEnd + 1)) {
                ++segEnd;
            }
            b = segEnd + 1;

            int const segLen = segEnd - segStart + 1;
            if (segLen < 2) continue;

            float maxSegH = 0.f;
            for (int k = segStart; k <= segEnd; ++k) {
                maxSegH = std::max(maxSegH, cap.bins[k]);
            }
            if (maxSegH <= 0.22f) continue;

            int const subSteps = (segLen - 1) * 2 + 1;
            Vec2 prevBase{}, prevShadow{}, prevCrest{}, prevRimTop{};
            float prevOpacity = 0.f;
            bool hasPrev = false;

            for (int s = 0; s < subSteps; ++s) {
                float const segU = static_cast<float>(s) / static_cast<float>(subSteps - 1);
                float const fBin = static_cast<float>(segStart) + segU * static_cast<float>(segLen - 1);
                float const u = (fBin + 0.5f) / static_cast<float>(kCapBins);

                float const surfY = std::clamp(
                    sampleSegmentValue(cap.ledge.contour.surfaceY, segStart, segEnd, fBin),
                    0.f, 1.f);
                float const endTaper = std::pow(std::max(0.f, std::sin(segU * kPi)), 0.45f);
                float const h = std::max(0.f, sampleSegmentValue(cap.bins, segStart, segEnd, fBin)) *
                                (0.25f + 0.75f * endTaper);
                float const opacity = va * clamp01(h / 0.75f);

                Vec2 const surfPos = worldPointOnLedge(cap.ledge, u, surfY);
                Vec2 base{surfPos.x - normal.x * sink, surfPos.y - normal.y * sink};

                float const drape = std::min(h * 0.42f, 2.6f) *
                    (0.70f + 0.30f * std::sin(u * 16.f + cap.seed));
                float const shadowDrop = drape + std::min(h * 0.30f + 1.0f, 2.6f);

                Vec2 bot{base.x - normal.x * drape, base.y - normal.y * drape};
                Vec2 shadow{base.x - normal.x * shadowDrop, base.y - normal.y * shadowDrop};
                Vec2 crest{base.x + normal.x * h, base.y + normal.y * h};
                float const rimThick = std::min(1.6f, h * 0.42f + 0.35f);
                Vec2 rimTop{crest.x + normal.x * rimThick, crest.y + normal.y * rimThick};

                if (cap.ledge.hasClip) {
                    Rect const& cr = cap.ledge.clipRect;
                    if (base.x < cr.x || base.x > cr.x + cr.w ||
                        crest.y < cr.y || shadow.y > cr.y + cr.h) {
                        hasPrev = false;
                        continue;
                    }
                    bot = clampPointToRect(bot, cr);
                    shadow = clampPointToRect(shadow, cr);
                    crest = clampPointToRect(crest, cr);
                    rimTop = clampPointToRect(rimTop, cr);
                }

                if (hasPrev && (opacity > 0.01f || prevOpacity > 0.01f)) {
                    Color4B const shBot0 = withAlpha(pal.shadowBase, prevOpacity * 0.28f);
                    Color4B const shBot1 = withAlpha(pal.shadowBase, opacity * 0.28f);
                    Color4B const shTop0 = withAlpha(pal.shadowBase, prevOpacity * 0.05f);
                    Color4B const shTop1 = withAlpha(pal.shadowBase, opacity * 0.05f);
                    emitQuadBand(outVertices, prevShadow, shadow, prevBase, bot,
                                 uStrip, vBotEdge, vSolidBot, shBot0, shBot1, shTop0, shTop1);

                    Color4B const bodyBot0 = withAlpha(pal.capBottom, prevOpacity * 0.96f);
                    Color4B const bodyBot1 = withAlpha(pal.capBottom, opacity * 0.96f);
                    Color4B const bodyTop0 = withAlpha(pal.capCrest, prevOpacity);
                    Color4B const bodyTop1 = withAlpha(pal.capCrest, opacity);
                    emitQuadBand(outVertices, prevBase, bot, prevCrest, crest,
                                 uStrip, vSolidBot, vSolidTop, bodyBot0, bodyBot1, bodyTop0, bodyTop1);

                    Color4B const rimBot0 = withAlpha(pal.capCrest, prevOpacity);
                    Color4B const rimBot1 = withAlpha(pal.capCrest, opacity);
                    Color4B const rimTop0 = withAlpha(pal.capCrest, prevOpacity * 0.92f);
                    Color4B const rimTop1 = withAlpha(pal.capCrest, opacity * 0.92f);
                    emitQuadBand(outVertices, prevCrest, crest, prevRimTop, rimTop,
                                 uStrip, vSolidTop, vTopEdge, rimBot0, rimBot1, rimTop0, rimTop1);
                }

                prevBase = bot;
                prevShadow = shadow;
                prevCrest = crest;
                prevRimTop = rimTop;
                prevOpacity = opacity;
                hasPrev = true;
            }
        }
    }

    // Pass 3: Frost sparkles
    if (cfg.frostSparkles) {
        for (auto const& sp : m_sparkles) {
            auto const* cap = findCap(sp.ledgeId);
            if (!cap || !cap->ledge.activeThisFrame || cap->visibleAlpha < 0.25f) continue;
            if (!isBinDrawable(cap->ledge.contour, sp.bin)) continue;
            float const h = cap->bins[sp.bin];
            if (h <= 1.0f) continue;

            float const worldH = ledgeHeight(cap->ledge);
            float const sink = std::clamp(worldH * 0.032f, 0.8f, 2.2f);
            Vec2 const normal = ledgeUpNormal(cap->ledge);
            Vec2 const surfPos = worldPointOnLedge(cap->ledge, binU(sp.bin), cap->ledge.contour.surfaceY[sp.bin]);
            Vec2 const pos{
                surfPos.x + normal.x * (h * 0.82f - sink),
                surfPos.y + normal.y * (h * 0.82f - sink)
            };
            if (cap->ledge.hasClip && !pointInsideRect(pos, cap->ledge.clipRect)) continue;

            float const phase = 1.f - clamp01(sp.life / sp.maxLife);
            float const pulse = std::sin(phase * kPi);
            float const sz = sp.size * (0.65f + 0.35f * pulse);
            emitRotatedQuad(outVertices, pos.x, pos.y, sz * 0.5f, phase * 0.7f,
                            atlas.sparkle, withAlpha(pal.sparkle, pulse * cap->visibleAlpha * 0.9f));
        }
    }

    // Pass 4: Mid flakes
    for (auto const& f : m_flakes) {
        if (f.layer == 1) emitFlake(f, pal.flakeMid);
    }

    // Pass 5: Near bokeh flakes + brush puffs
    for (auto const& f : m_flakes) {
        if (f.layer == 2) emitFlake(f, pal.flakeNear);
    }

    for (auto const& p : m_puffs) {
        float const t = clamp01(p.life / p.maxLife);
        float const alpha = smoothstep01(t) * 0.9f;
        float const half = p.size * 0.5f * (0.65f + 0.35f * t);
        AtlasUV const& uv = (p.glyph == 2) ? atlas.crystal : atlas.flakeDot;
        emitRotatedQuad(outVertices, p.x, p.y, half, p.rot, uv, withAlpha(pal.capCrest, alpha));
    }
}

} // namespace paimon::snow
