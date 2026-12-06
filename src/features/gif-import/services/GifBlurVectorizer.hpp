#pragma once

#include "../GifImportTypes.hpp"
#include "GifParallel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <queue>
#include <string>
#include <vector>

namespace paimon::gifimport {

struct BlurFrameTarget {
    std::vector<float> rgb;    // width * height * 3, premultiplied light in [0..255]
    std::vector<float> weight; // width * height, per-cell importance
};

struct BlurBuildInput {
    int width = 0;
    int height = 0;
    std::vector<BlurFrameTarget> frames;
    std::vector<Color> basePalette;
    std::vector<PlanStamp> const* softStamps = nullptr;
    bool quarterGlow = false;
    bool softBackdrop = true;
    int maxColors = 24;
    int objectBudget = 12000;
    float minGlowDiameter = 4.f;
    bool loop = true;
};

struct BlurBuildOutput {
    std::vector<Color> palette;
    std::vector<float> opacityScales;
    std::vector<Primitive> staticObjects;
    std::vector<VisibilityTrack> tracks;
    std::string strategy;
};

namespace blurvec {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kLutSide = 64;
constexpr int kTileSize = 4;

struct LightVec {
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;

    float normSq() const { return r * r + g * g + b * b; }
};

struct BlurGlow {
    float x = 0.f;
    float y = 0.f;
    float w = 4.f;
    float h = 4.f;
    float rot = 0.f;
    int color = 0;
    bool alive = true;
};

struct MaskLut {
    std::array<float, kLutSide * kLutSide> values{};
    float meanAlpha = 0.183f;
    float meanAlphaSq = 0.095f;
    // Scale-invariant overlap ratio rho = D / spacing such that a lattice of
    // glows at peak opacity unitAlpha sums to 1.0 with < 0.4% ripple.
    float rho = 3.18f;
    float unitAlpha = 0.54f;
};

inline float wrapEllipseAngle(float deg) {
    float r = std::fmod(deg, 180.f);
    if (r < 0.f) r += 180.f;
    if (r >= 179.5f || r < 0.5f) r = 0.f;
    return r;
}

inline float sampleStampBilinear(StampMask const& mask, float u, float v) {
    if (mask.empty() || u < 0.f || v < 0.f || u >= 1.f || v >= 1.f) return 0.f;
    float const mx = std::clamp(u * mask.width - 0.5f, 0.f, static_cast<float>(mask.width - 1));
    float const my = std::clamp(v * mask.height - 0.5f, 0.f, static_cast<float>(mask.height - 1));
    int const x0 = static_cast<int>(mx);
    int const y0 = static_cast<int>(my);
    int const x1 = std::min(x0 + 1, mask.width - 1);
    int const y1 = std::min(y0 + 1, mask.height - 1);
    float const fx = mx - x0;
    float const fy = my - y0;
    auto at = [&](int x, int y) {
        return mask.coverage[static_cast<std::size_t>(y) * mask.width + x] * (1.f / 255.f);
    };
    return (at(x0, y0) * (1.f - fx) + at(x1, y0) * fx) * (1.f - fy) +
           (at(x0, y1) * (1.f - fx) + at(x1, y1) * fx) * fy;
}

inline MaskLut buildMaskLut(std::vector<PlanStamp> const& stamps, bool quarterGlow) {
    MaskLut lut;
    double sum = 0.0;
    double sumSq = 0.0;
    for (int y = 0; y < kLutSide; ++y) {
        float const v = (y + 0.5f) / static_cast<float>(kLutSide);
        for (int x = 0; x < kLutSide; ++x) {
            float const u = (x + 0.5f) / static_cast<float>(kLutSide);
            float a = 0.f;
            if (!quarterGlow) {
                a = sampleStampBilinear(stamps[0].mask, u, v);
            } else {
                int q = 0;
                float qu = u * 2.f;
                float qv = v * 2.f;
                if (u < 0.5f && v < 0.5f) {
                    q = 0;
                } else if (u >= 0.5f && v < 0.5f) {
                    q = 1;
                    qu -= 1.f;
                } else if (u >= 0.5f && v >= 0.5f) {
                    q = 2;
                    qu -= 1.f;
                    qv -= 1.f;
                } else {
                    q = 3;
                    qv -= 1.f;
                }
                a = sampleStampBilinear(stamps[static_cast<std::size_t>(3 + q)].mask, qu, qv);
            }
            lut.values[static_cast<std::size_t>(y) * kLutSide + x] = a;
            sum += a;
            sumSq += static_cast<double>(a) * a;
        }
    }
    double const count = static_cast<double>(kLutSide * kLutSide);
    lut.meanAlpha = static_cast<float>(std::max(0.01, sum / count));
    lut.meanAlphaSq = static_cast<float>(std::max(0.005, sumSq / count));

    // Empirically calibrate lattice overlap ratio rho directly on the actual GD
    // glow LUT so any falloff shape (broad Gaussian, squared premultiplied a^2,
    // quarter-composite, or fallback) achieves < 3.5% ripple (zero visible dot grid)
    // and exact unit light conservation.
    auto evalLattice = [&](float candidateRho) {
        constexpr int kSamples = 8;
        int const reach = static_cast<int>(std::ceil(candidateRho * 0.5f)) + 1;
        float minS = std::numeric_limits<float>::max();
        float maxS = 0.f;
        double sumS = 0.0;
        for (int sy = 0; sy < kSamples; ++sy) {
            float const fy = (sy + 0.5f) / static_cast<float>(kSamples);
            for (int sx = 0; sx < kSamples; ++sx) {
                float const fx = (sx + 0.5f) / static_cast<float>(kSamples);
                float total = 0.f;
                for (int dy = -reach; dy <= reach; ++dy) {
                    float const v = (fy - static_cast<float>(dy)) / candidateRho + 0.5f;
                    if (v < 0.f || v >= 1.f) continue;
                    int const iy = std::min(kLutSide - 1, static_cast<int>(v * kLutSide));
                    std::size_t const row = static_cast<std::size_t>(iy) * kLutSide;
                    for (int dx = -reach; dx <= reach; ++dx) {
                        float const u = (fx - static_cast<float>(dx)) / candidateRho + 0.5f;
                        if (u < 0.f || u >= 1.f) continue;
                        int const ix = std::min(kLutSide - 1, static_cast<int>(u * kLutSide));
                        total += lut.values[row + static_cast<std::size_t>(ix)];
                    }
                }
                minS = std::min(minS, total);
                maxS = std::max(maxS, total);
                sumS += total;
            }
        }
        float const meanS = static_cast<float>(sumS / (kSamples * kSamples));
        float const ripple = meanS > 1e-4f ? (maxS - minS) / meanS : 1.f;
        return std::pair<float, float>{ripple, meanS};
    };

    float bestRho = 3.2f;
    float bestRipple = std::numeric_limits<float>::max();
    float bestMeanS = std::max(0.25f, bestRho * bestRho * lut.meanAlpha);
    for (int step = 0; step <= 18; ++step) {
        float const candidateRho = 2.4f + step * 0.2f;
        auto const [ripple, meanS] = evalLattice(candidateRho);
        if (meanS < 1.15f) continue;
        if (ripple < bestRipple) {
            bestRipple = ripple;
            bestRho = candidateRho;
            bestMeanS = meanS;
        }
        if (ripple <= 0.035f && meanS >= 1.45f) {
            bestRho = candidateRho;
            bestMeanS = meanS;
            break;
        }
    }
    lut.rho = bestRho;
    lut.unitAlpha = std::min(1.f, 1.f / std::max(0.25f, bestMeanS));
    return lut;
}

struct AdditiveBasis {
    std::vector<LightVec> vectors;
    std::size_t mainCount = 0;
};

inline AdditiveBasis buildAdditiveBasis(
    std::vector<Color> const& basePalette,
    std::vector<BlurFrameTarget> const& frames,
    int maxColors,
    float unitAlpha
) {
    AdditiveBasis result;
    std::vector<Color> unique;
    unique.reserve(basePalette.size());
    for (auto const& c : basePalette) {
        if (c.r == 0 && c.g == 0 && c.b == 0) continue;
        bool dup = false;
        for (auto const& existing : unique) {
            int const dr = static_cast<int>(c.r) - existing.r;
            int const dg = static_cast<int>(c.g) - existing.g;
            int const db = static_cast<int>(c.b) - existing.b;
            if (dr * dr + dg * dg + db * db <= 16) {
                dup = true;
                break;
            }
        }
        if (!dup) unique.push_back(c);
    }
    if (unique.empty()) return result;

    std::vector<double> colorEnergy(unique.size(), 0.0);
    for (auto const& frame : frames) {
        std::size_t const pixels = frame.weight.size();
        for (std::size_t i = 0; i < pixels; ++i) {
            float const r = frame.rgb[i * 3];
            float const g = frame.rgb[i * 3 + 1];
            float const b = frame.rgb[i * 3 + 2];
            if (r + g + b < 6.f) continue;
            std::size_t best = 0;
            float bestDist = std::numeric_limits<float>::max();
            for (std::size_t c = 0; c < unique.size(); ++c) {
                float const dr = r - unique[c].r;
                float const dg = g - unique[c].g;
                float const db = b - unique[c].b;
                float const d = dr * dr + dg * dg + db * db;
                if (d < bestDist) {
                    bestDist = d;
                    best = c;
                }
            }
            colorEnergy[best] += static_cast<double>(r + g + b);
        }
    }

    std::vector<std::size_t> order(unique.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return colorEnergy[a] > colorEnergy[b];
    });

    // Find brightest color for an optional single-glow specular highlight channel
    // so bright small accents (eyes, sparkles, snow) cost 1 glow instead of 2-3.
    int brightestIdx = -1;
    int brightestLuma = 0;
    for (std::size_t i = 0; i < unique.size(); ++i) {
        int const luma = (unique[i].r * 3 + unique[i].g * 6 + unique[i].b) / 10;
        if (luma > brightestLuma) {
            brightestLuma = luma;
            brightestIdx = static_cast<int>(i);
        }
    }

    int const budget = std::max(1, maxColors);
    bool const wantHighlight = budget >= 6 && brightestIdx >= 0 && brightestLuma >= 210;
    int const highlightSlots = wantHighlight ? 1 : 0;

    int softCount = 0;
    if (budget - highlightSlots >= 2) {
        int const avail = budget - highlightSlots;
        if (static_cast<int>(unique.size()) < avail) {
            softCount = std::min(static_cast<int>(unique.size()), avail - static_cast<int>(unique.size()));
            softCount = std::min(softCount, std::max(1, avail / 3));
        } else if (avail >= 8) {
            softCount = avail / 4;
        }
    }
    int const mainCount = std::min(static_cast<int>(unique.size()), budget - softCount - highlightSlots);

    result.mainCount = static_cast<std::size_t>(mainCount);
    result.vectors.reserve(static_cast<std::size_t>(mainCount + softCount + highlightSlots));
    float const mainScale = unitAlpha;
    float const softScale = unitAlpha * 0.42f;
    for (int i = 0; i < mainCount; ++i) {
        auto const& c = unique[order[static_cast<std::size_t>(i)]];
        result.vectors.push_back({c.r * mainScale, c.g * mainScale, c.b * mainScale});
    }
    for (int i = 0; i < softCount; ++i) {
        auto const& c = unique[order[static_cast<std::size_t>(i)]];
        LightVec const soft{c.r * softScale, c.g * softScale, c.b * softScale};
        if (soft.r < 2.5f && soft.g < 2.5f && soft.b < 2.5f) continue;
        result.vectors.push_back(soft);
    }
    if (wantHighlight) {
        auto const& c = unique[static_cast<std::size_t>(brightestIdx)];
        float const hiScale = std::min(0.92f, unitAlpha * 1.70f);
        result.vectors.push_back({c.r * hiScale, c.g * hiScale, c.b * hiScale});
    }
    return result;
}

inline void refineAdditivePalette(
    std::vector<LightVec>& basis,
    std::vector<BlurGlow> const& glows,
    BlurFrameTarget const& target,
    int width,
    int height,
    MaskLut const& lut,
    int iterations = 3
) {
    if (basis.empty() || glows.empty()) return;
    std::size_t const pixels = static_cast<std::size_t>(width) * height;
    std::vector<std::vector<std::size_t>> byColor(basis.size());
    for (std::size_t i = 0; i < glows.size(); ++i) {
        if (glows[i].alive && glows[i].color >= 0 &&
            static_cast<std::size_t>(glows[i].color) < basis.size()) {
            byColor[static_cast<std::size_t>(glows[i].color)].push_back(i);
        }
    }

    auto accumulateChannel = [&](std::size_t c, std::vector<float>& footprint) {
        std::fill(footprint.begin(), footprint.end(), 0.f);
        auto const* lutData = lut.values.data();
        for (std::size_t gi : byColor[c]) {
            auto const& g = glows[gi];
            bool const rotated = std::abs(g.rot) > 0.5f;
            float cosA = 1.f, sinA = 0.f;
            float extX = g.w * 0.5f, extY = g.h * 0.5f;
            if (rotated) {
                float const rad = g.rot * kPi / 180.f;
                cosA = std::cos(rad);
                sinA = std::sin(rad);
                extX = std::abs(cosA) * g.w * 0.5f + std::abs(sinA) * g.h * 0.5f;
                extY = std::abs(sinA) * g.w * 0.5f + std::abs(cosA) * g.h * 0.5f;
            }
            int const x0 = std::max(0, static_cast<int>(std::floor(g.x - extX)));
            int const x1 = std::min(width - 1, static_cast<int>(std::ceil(g.x + extX)));
            int const y0 = std::max(0, static_cast<int>(std::floor(g.y - extY)));
            int const y1 = std::min(height - 1, static_cast<int>(std::ceil(g.y + extY)));
            float const invW = 1.f / g.w;
            float const invH = 1.f / g.h;
            for (int py = y0; py <= y1; ++py) {
                float const dy = py + 0.5f - g.y;
                std::size_t const row = static_cast<std::size_t>(py) * width;
                for (int px = x0; px <= x1; ++px) {
                    float const dx = px + 0.5f - g.x;
                    float const u = (rotated ? (dx * cosA + dy * sinA) : dx) * invW + 0.5f;
                    float const v = (rotated ? (-dx * sinA + dy * cosA) : dy) * invH + 0.5f;
                    if (u < 0.f || v < 0.f || u >= 1.f || v >= 1.f) continue;
                    int const ix = std::min(kLutSide - 1, static_cast<int>(u * kLutSide));
                    int const iy = std::min(kLutSide - 1, static_cast<int>(v * kLutSide));
                    footprint[row + px] += lutData[static_cast<std::size_t>(iy) * kLutSide + ix];
                }
            }
        }
    };

    std::vector<float> light(pixels * 3, 0.f);
    std::vector<float> footprint(pixels, 0.f);
    for (std::size_t c = 0; c < basis.size(); ++c) {
        if (byColor[c].empty()) continue;
        accumulateChannel(c, footprint);
        auto const& v = basis[c];
        for (std::size_t i = 0; i < pixels; ++i) {
            float const s = footprint[i];
            if (s <= 0.f) continue;
            light[i * 3] += v.r * s;
            light[i * 3 + 1] += v.g * s;
            light[i * 3 + 2] += v.b * s;
        }
    }

    for (int iter = 0; iter < iterations; ++iter) {
        for (std::size_t c = 0; c < basis.size(); ++c) {
            if (byColor[c].empty()) continue;
            accumulateChannel(c, footprint);
            double numR = 0.0, numG = 0.0, numB = 0.0, den = 0.0;
            for (std::size_t i = 0; i < pixels; ++i) {
                float const s = footprint[i];
                if (s <= 0.f) continue;
                double const ws = static_cast<double>(target.weight[i]) * s;
                auto clampedRes = [&](std::size_t ch) {
                    float const t = target.rgb[i * 3 + ch];
                    float const l = light[i * 3 + ch];
                    // Pure-white pixels clip cleanly at 255 in GD, but clamp excess
                    // above 268 so white zones cannot drift and bleed into neighbors.
                    if (t >= 252.f && l > 255.f) {
                        return l <= 268.f ? 0.f : (268.f - l);
                    }
                    return t - l;
                };
                numR += ws * clampedRes(0);
                numG += ws * clampedRes(1);
                numB += ws * clampedRes(2);
                den += ws * s;
            }
            if (den <= 1e-4) continue;
            LightVec const oldV = basis[c];
            auto clampDelta = [](float base, float val) {
                float const lo = std::max(0.f, base * 0.68f - 6.f);
                float const hi = std::min(255.f, base * 1.34f + 6.f);
                return std::clamp(val, lo, hi);
            };
            LightVec newV{
                clampDelta(oldV.r, oldV.r + static_cast<float>(numR / den)),
                clampDelta(oldV.g, oldV.g + static_cast<float>(numG / den)),
                clampDelta(oldV.b, oldV.b + static_cast<float>(numB / den))};
            if (std::max({newV.r, newV.g, newV.b}) < 4.f) newV = oldV;
            float const dr = newV.r - oldV.r;
            float const dg = newV.g - oldV.g;
            float const db = newV.b - oldV.b;
            basis[c] = newV;
            for (std::size_t i = 0; i < pixels; ++i) {
                float const s = footprint[i];
                if (s <= 0.f) continue;
                light[i * 3] += dr * s;
                light[i * 3 + 1] += dg * s;
                light[i * 3 + 2] += db * s;
            }
        }
    }
}

class BlurSplatSolver {
public:
    BlurSplatSolver(
        int width,
        int height,
        BlurFrameTarget const& target,
        MaskLut const& lut,
        std::vector<LightVec>& basis,
        std::size_t mainCount,
        bool softBackdrop
    )
        : m_width(width),
          m_height(height),
          m_target(target),
          m_lut(lut),
          m_basis(basis),
          m_mainCount(mainCount),
          m_softBackdrop(softBackdrop),
          m_tw((width + kTileSize - 1) / kTileSize),
          m_th((height + kTileSize - 1) / kTileSize),
          m_light(static_cast<std::size_t>(width) * height * 3, 0.f),
          m_res(target.rgb),
          m_tileEnergy(static_cast<std::size_t>(m_tw) * m_th, 0.f),
          m_tileExhausted(static_cast<std::size_t>(m_tw) * m_th, 0) {
        refreshBasisNorms();
        rebuildAllTiles();
    }

    void seedInitialLight(std::vector<float> const& initialLight) {
        if (initialLight.size() != m_light.size()) return;
        m_initialLight = initialLight;
        m_light = initialLight;
        for (std::size_t i = 0; i < m_light.size(); ++i) {
            m_res[i] = m_target.rgb[i] - m_light[i];
        }
        rebuildAllTiles();
    }

    std::vector<float> const& light() const { return m_light; }

    std::vector<BlurGlow> solve(float minDiam, int maxGlows, bool allowPaletteRefinement) {
        std::vector<BlurGlow> glows;
        if (maxGlows <= 0 || m_basis.empty() || m_width <= 0 || m_height <= 0) return glows;

        float const clampedMin = std::clamp(minDiam, 2.f, 20.f);

        // Phase 1: Anisotropic 2:1-balanced density-invariant quadtree + same-color
        // strip merging. Uses additive-aware RMS/dark-spill criteria so gentle
        // gradients and bright highlights on darker backgrounds don't shatter
        // uniform regions into tiny tiles.
        int const quadBudget = std::max(1, static_cast<int>(std::floor(maxGlows * 0.80f)));
        buildQuadtreeBase(clampedMin, quadBudget, glows);
        std::size_t const quadCount = glows.size();

        // Phase 1.5: Continuous Gauss-Seidel (x, y, w, h, rot, color) refinement
        // melts 2:1 transition seams and aligns elliptical glows along edges.
        if (!glows.empty()) {
            optimizeGlowsJointly(glows, clampedMin, 2, 0.f, quadCount, true);
            rebuildAllTiles();
        }

        // Phase 2: Residual-guided elliptical & highlight splatting repairs borders,
        // blends continuous gradients, and restores crisp bright highlights.
        int const remainingBudget = std::max(0, maxGlows - static_cast<int>(glows.size()));
        int const refineCap = std::min(
            remainingBudget,
            std::max(24, static_cast<int>(glows.size() * 0.28f + (m_width + m_height) * 0.85f)));
        if (refineCap > 0) {
            refineResidualSplats(clampedMin, refineCap, glows);
        }

        // Phase 3: Spatial pairwise elliptical merging collapses overlapping/adjacent
        // glow pairs into single oriented ellipses under a tight exact-L2 budget.
        float const finestEffArea = clampedMin * clampedMin * m_lut.meanAlphaSq;
        mergeNearbyGlows(glows, clampedMin, std::max(18.f, finestEffArea * 2.8f * 2.8f * 3.f));

        // Phase 4: Coarse-to-fine alternating minimization between palette channels
        // and continuous glow boxes (locks in sub-pixel precision after merging).
        float const pruneThreshold = std::max(22.f, finestEffArea * 3.4f * 3.4f * 3.f);
        if (allowPaletteRefinement && !glows.empty()) {
            refineAdditivePalette(m_basis, glows, m_target, m_width, m_height, m_lut, 3);
            refreshBasisNorms();
            rebuildLightFromGlows(glows);
            optimizeGlowsJointly(glows, clampedMin, 2, pruneThreshold, quadCount, true, true);
            refineAdditivePalette(m_basis, glows, m_target, m_width, m_height, m_lut, 2);
            refreshBasisNorms();
            rebuildLightFromGlows(glows);
        } else {
            optimizeGlowsJointly(glows, clampedMin, 1, pruneThreshold, quadCount, true, true);
        }

        glows.erase(
            std::remove_if(glows.begin(), glows.end(), [](BlurGlow const& g) { return !g.alive; }),
            glows.end());
        return glows;
    }

private:
    struct Seed {
        float x = 0.f;
        float y = 0.f;
        float angleDeg = 0.f;
        float anisotropy = 1.f;
        float posEnergy = 0.f;
    };

    struct Candidate {
        float x = 0.f;
        float y = 0.f;
        float w = 4.f;
        float h = 4.f;
        float rot = 0.f;
        int color = -1;
        float gain = 0.f;
    };

    struct QuadNode {
        int gx = 0;
        int gy = 0;
        int gw = 1;
        int gh = 1;
        float meanR = 0.f;
        float meanG = 0.f;
        float meanB = 0.f;
        float splitScore = 0.f;
        float sse = 0.f;
        float priority = 0.f;
        int color = -1;
        bool active = false;

        bool operator<(QuadNode const& other) const {
            return priority < other.priority;
        }
    };

    void refreshBasisNorms() {
        m_basisNormSq.resize(m_basis.size());
        for (std::size_t i = 0; i < m_basis.size(); ++i) {
            m_basisNormSq[i] = m_basis[i].normSq();
        }
    }

    void rebuildLightFromGlows(std::vector<BlurGlow> const& glows) {
        if (m_initialLight.size() == m_light.size()) {
            m_light = m_initialLight;
        } else {
            std::fill(m_light.begin(), m_light.end(), 0.f);
        }
        for (std::size_t i = 0; i < m_light.size(); ++i) {
            m_res[i] = m_target.rgb[i] - m_light[i];
        }
        for (auto const& g : glows) {
            if (g.alive) applyGlow(g, 1.f, false);
        }
    }

    float clampX(float x) const {
        float const margin = 0.5f;
        if (m_width <= 1) return 0.5f;
        return std::clamp(x, margin, static_cast<float>(m_width) - margin);
    }

    float clampY(float y) const {
        float const margin = 0.5f;
        if (m_height <= 1) return 0.5f;
        return std::clamp(y, margin, static_cast<float>(m_height) - margin);
    }

    int nearestBasisColor(float targetR, float targetG, float targetB, float scaleFactor) const {
        int best = -1;
        float bestDist = targetR * targetR + targetG * targetG + targetB * targetB;
        // Prefer main and soft channels for lattice tiles (skip full-bright highlight
        // slot if present, which is meant for isolated Phase 2 highlights).
        std::size_t const limit = m_basis.size();
        for (std::size_t c = 0; c < limit; ++c) {
            float const cr = m_basis[c].r * scaleFactor;
            float const cg = m_basis[c].g * scaleFactor;
            float const cb = m_basis[c].b * scaleFactor;
            float const dr = targetR - cr;
            float const dg = targetG - cg;
            float const db = targetB - cb;
            float const dist = dr * dr + dg * dg + db * db;
            if (dist < bestDist) {
                bestDist = dist;
                best = static_cast<int>(c);
            }
        }
        return best;
    }

    void buildQuadtreeBase(float minDiam, int quadBudget, std::vector<BlurGlow>& glows) {
        float const effectiveDiam = std::max(minDiam, m_lut.rho * 0.92f);
        float const baseStep = std::max(1.f, effectiveDiam / m_lut.rho);
        int const gridW = std::max(1, static_cast<int>(std::lround(m_width / baseStep)));
        int const gridH = std::max(1, static_cast<int>(std::lround(m_height / baseStep)));
        float const stepX = static_cast<float>(m_width) / static_cast<float>(gridW);
        float const stepY = static_cast<float>(m_height) / static_cast<float>(gridH);
        float const densityScale = 1.f / m_lut.unitAlpha;

        auto makeNode = [&](int gx, int gy, int gw, int gh) {
            QuadNode node;
            node.gx = gx;
            node.gy = gy;
            node.gw = gw;
            node.gh = gh;

            float const fx0 = gx * stepX;
            float const fy0 = gy * stepY;
            float const fx1 = (gx + gw) * stepX;
            float const fy1 = (gy + gh) * stepY;
            int const px0 = std::clamp(static_cast<int>(std::floor(fx0)), 0, m_width - 1);
            int const py0 = std::clamp(static_cast<int>(std::floor(fy0)), 0, m_height - 1);
            int const px1 = std::clamp(static_cast<int>(std::ceil(fx1)) - 1, px0, m_width - 1);
            int const py1 = std::clamp(static_cast<int>(std::ceil(fy1)) - 1, py0, m_height - 1);

            double sumR = 0.0, sumG = 0.0, sumB = 0.0;
            int count = 0;
            for (int y = py0; y <= py1; ++y) {
                std::size_t const row = static_cast<std::size_t>(y) * m_width;
                for (int x = px0; x <= px1; ++x) {
                    std::size_t const idx3 = (row + x) * 3;
                    sumR += std::max(0.f, m_res[idx3]);
                    sumG += std::max(0.f, m_res[idx3 + 1]);
                    sumB += std::max(0.f, m_res[idx3 + 2]);
                    ++count;
                }
            }
            if (count == 0) return node;
            node.meanR = static_cast<float>(sumR / count);
            node.meanG = static_cast<float>(sumG / count);
            node.meanB = static_cast<float>(sumB / count);

            // Additive-aware error metrics:
            // - Pixels brighter than the block mean can be topped up later in Phase 2
            //   (e.g. snowflakes on sky, eye highlights), so only weight positive excess mildly.
            // - Pixels DARKER than the block mean represent irreversible additive spill
            //   (dark outlines, shadows, background), so weight them heavily.
            float const padX = (gw > 1 || gh > 1) ? gw * stepX * 0.36f : 0.f;
            float const padY = (gw > 1 || gh > 1) ? gh * stepY * 0.36f : 0.f;
            int const hx0 = std::max(0, static_cast<int>(std::floor(fx0 - padX)));
            int const hy0 = std::max(0, static_cast<int>(std::floor(fy0 - padY)));
            int const hx1 = std::min(m_width - 1, static_cast<int>(std::ceil(fx1 + padX)) - 1);
            int const hy1 = std::min(m_height - 1, static_cast<int>(std::ceil(fy1 + padY)) - 1);

            double insideSse = 0.0;
            double haloDarkSse = 0.0;
            int haloCount = 0;
            float maxInsideDark = 0.f;
            float maxHaloDark = 0.f;
            for (int y = hy0; y <= hy1; ++y) {
                bool const insideY = (y >= py0 && y <= py1);
                std::size_t const row = static_cast<std::size_t>(y) * m_width;
                for (int x = hx0; x <= hx1; ++x) {
                    bool const inside = insideY && (x >= px0 && x <= px1);
                    std::size_t const idx3 = (row + x) * 3;
                    float const pr = std::max(0.f, m_res[idx3]);
                    float const pg = std::max(0.f, m_res[idx3 + 1]);
                    float const pb = std::max(0.f, m_res[idx3 + 2]);
                    float const ur = std::max(0.f, node.meanR - pr);
                    float const ug = std::max(0.f, node.meanG - pg);
                    float const ub = std::max(0.f, node.meanB - pb);
                    float const underSq = ur * ur + ug * ug + ub * ub;
                    if (inside) {
                        float const or_ = std::max(0.f, pr - node.meanR);
                        float const og = std::max(0.f, pg - node.meanG);
                        float const ob = std::max(0.f, pb - node.meanB);
                        float const overSq = or_ * or_ + og * og + ob * ob;
                        // Dark drops count full; small bright outliers (snowflakes/highlights)
                        // count gently so uniform skies stay merged.
                        insideSse += static_cast<double>(underSq + 0.45f * overSq);
                        maxInsideDark = std::max(maxInsideDark, std::sqrt(underSq));
                    } else {
                        haloDarkSse += static_cast<double>(underSq);
                        maxHaloDark = std::max(maxHaloDark, std::sqrt(underSq));
                        ++haloCount;
                    }
                }
            }
            float const insideRms = static_cast<float>(std::sqrt(insideSse / std::max(1, count)));
            float const haloRms = haloCount > 0
                ? static_cast<float>(std::sqrt(haloDarkSse / haloCount)) * 0.55f
                : 0.f;
            node.splitScore = std::max({
                insideRms,
                maxInsideDark * 0.58f,
                haloRms,
                maxHaloDark * 0.30f});
            node.sse = static_cast<float>(insideSse + haloDarkSse * 0.18);
            node.color = nearestBasisColor(node.meanR, node.meanG, node.meanB, densityScale);
            node.active = node.color >= 0 && (node.meanR + node.meanG + node.meanB) > 10.f;
            bool const onBorder = gx == 0 || gy == 0 || gx + gw == gridW || gy + gh == gridH;
            if (m_softBackdrop && onBorder && std::max(gw, gh) >= 3 &&
                (node.meanR + node.meanG + node.meanB) > 90.f) {
                node.splitScore = std::max(node.splitScore, 24.f);
                node.sse = std::max(node.sse, 120.f * static_cast<float>(gw * gh));
            }
            node.priority = (gw > 1 || gh > 1) ? node.sse : 0.f;
            return node;
        };

        auto shouldSplit = [&](QuadNode const& node) {
            if (node.gw <= 1 && node.gh <= 1) return false;
            int const maxSide = std::max(node.gw, node.gh);
            float const tol = maxSide >= 4 ? 21.f : 27.f;
            return node.splitScore > tol;
        };

        int const rootStep = std::min(8, std::max(gridW, gridH));
        std::priority_queue<QuadNode> pq;
        std::vector<QuadNode> leaves;
        int activeCount = 0;

        auto pushOrStore = [&](QuadNode node) {
            if (node.active) ++activeCount;
            if (shouldSplit(node)) {
                pq.push(node);
            } else {
                leaves.push_back(node);
            }
        };

        for (int gy = 0; gy < gridH; gy += rootStep) {
            int const gh = std::min(rootStep, gridH - gy);
            for (int gx = 0; gx < gridW; gx += rootStep) {
                int const gw = std::min(rootStep, gridW - gx);
                pushOrStore(makeNode(gx, gy, gw, gh));
            }
        }

        // Anisotropic best-first BSP/Quadtree subdivision:
        // picks a 2-way horizontal or vertical split whenever one axis explains the
        // error cleanly (saving 2 objects on straight edges & sky gradients!), and
        // falls back to a 4-way split at corners/curved contours.
        while (!pq.empty()) {
            QuadNode const cur = pq.top();
            int const w1 = cur.gw > 1 ? cur.gw / 2 : cur.gw;
            int const w2 = cur.gw - w1;
            int const h1 = cur.gh > 1 ? cur.gh / 2 : cur.gh;
            int const h2 = cur.gh - h1;

            if (w2 > 0 && h2 > 0) {
                bool const allowH = (static_cast<float>(cur.gw) / std::min(h1, h2)) <= 2.5f;
                bool const allowV = (static_cast<float>(cur.gh) / std::min(w1, w2)) <= 2.5f;
                float errH = std::numeric_limits<float>::max();
                float errV = std::numeric_limits<float>::max();
                QuadNode hA, hB, vA, vB;
                if (allowH) {
                    hA = makeNode(cur.gx, cur.gy, cur.gw, h1);
                    hB = makeNode(cur.gx, cur.gy + h1, cur.gw, h2);
                    errH = hA.sse + hB.sse;
                }
                if (allowV) {
                    vA = makeNode(cur.gx, cur.gy, w1, cur.gh);
                    vB = makeNode(cur.gx + w1, cur.gy, w2, cur.gh);
                    errV = vA.sse + vB.sse;
                }
                bool const preferH = allowH && errH < cur.sse * 0.45f && errH <= errV * 0.85f;
                bool const preferV = !preferH && allowV && errV < cur.sse * 0.45f && errV <= errH * 0.85f;

                int const pieces = (preferH || preferV) ? 2 : 4;
                if (activeCount - (cur.active ? 1 : 0) + pieces > quadBudget) {
                    // Try a cheaper 2-way cut if 4-way won't fit budget.
                    if (pieces == 4 && activeCount - (cur.active ? 1 : 0) + 2 <= quadBudget &&
                        (allowH || allowV)) {
                        pq.pop();
                        if (cur.active) --activeCount;
                        if (errH <= errV) {
                            pushOrStore(std::move(hA));
                            pushOrStore(std::move(hB));
                        } else {
                            pushOrStore(std::move(vA));
                            pushOrStore(std::move(vB));
                        }
                        continue;
                    }
                    break;
                }
                pq.pop();
                if (cur.active) --activeCount;
                if (preferH) {
                    pushOrStore(std::move(hA));
                    pushOrStore(std::move(hB));
                } else if (preferV) {
                    pushOrStore(std::move(vA));
                    pushOrStore(std::move(vB));
                } else {
                    pushOrStore(makeNode(cur.gx, cur.gy, w1, h1));
                    pushOrStore(makeNode(cur.gx + w1, cur.gy, w2, h1));
                    pushOrStore(makeNode(cur.gx, cur.gy + h1, w1, h2));
                    pushOrStore(makeNode(cur.gx + w1, cur.gy + h1, w2, h2));
                }
            } else {
                if (activeCount - (cur.active ? 1 : 0) + 2 > quadBudget) break;
                pq.pop();
                if (cur.active) --activeCount;
                if (w2 > 0) {
                    pushOrStore(makeNode(cur.gx, cur.gy, w1, cur.gh));
                    pushOrStore(makeNode(cur.gx + w1, cur.gy, w2, cur.gh));
                } else {
                    pushOrStore(makeNode(cur.gx, cur.gy, cur.gw, h1));
                    pushOrStore(makeNode(cur.gx, cur.gy + h1, cur.gw, h2));
                }
            }
        }

        while (!pq.empty()) {
            leaves.push_back(pq.top());
            pq.pop();
        }

        // Enforce 2:1 balance across neighboring leaves so adjacent scales transition smoothly.
        std::vector<int> cellScale(static_cast<std::size_t>(gridW) * gridH, 1);
        auto paintCellScale = [&](QuadNode const& n) {
            int const s = std::max(n.gw, n.gh);
            for (int y = n.gy; y < n.gy + n.gh; ++y) {
                for (int x = n.gx; x < n.gx + n.gw; ++x) {
                    cellScale[static_cast<std::size_t>(y) * gridW + x] = s;
                }
            }
        };
        for (auto const& leaf : leaves) paintCellScale(leaf);

        auto needsBalanceSplit = [&](QuadNode const& n) {
            int const s = std::max(n.gw, n.gh);
            if (s < 3 || !n.active) return false;
            int const minAllowed = (s + 1) / 2;
            if (n.gy > 0) {
                int const y = n.gy - 1;
                for (int x = n.gx; x < n.gx + n.gw; ++x) {
                    if (cellScale[static_cast<std::size_t>(y) * gridW + x] < minAllowed) return true;
                }
            }
            if (n.gy + n.gh < gridH) {
                int const y = n.gy + n.gh;
                for (int x = n.gx; x < n.gx + n.gw; ++x) {
                    if (cellScale[static_cast<std::size_t>(y) * gridW + x] < minAllowed) return true;
                }
            }
            if (n.gx > 0) {
                int const x = n.gx - 1;
                for (int y = n.gy; y < n.gy + n.gh; ++y) {
                    if (cellScale[static_cast<std::size_t>(y) * gridW + x] < minAllowed) return true;
                }
            }
            if (n.gx + n.gw < gridW) {
                int const x = n.gx + n.gw;
                for (int y = n.gy; y < n.gy + n.gh; ++y) {
                    if (cellScale[static_cast<std::size_t>(y) * gridW + x] < minAllowed) return true;
                }
            }
            return false;
        };

        for (int pass = 0; pass < 3; ++pass) {
            bool splitAny = false;
            std::vector<QuadNode> nextLeaves;
            nextLeaves.reserve(leaves.size() + 32);
            for (auto const& n : leaves) {
                bool const splitX = n.gw >= n.gh && n.gw > 1;
                bool const splitY = n.gh >= n.gw && n.gh > 1;
                int const pieces = (splitX ? 2 : 1) * (splitY ? 2 : 1);
                if (needsBalanceSplit(n) && activeCount + pieces - 1 <= quadBudget) {
                    int const w1 = splitX ? n.gw / 2 : n.gw;
                    int const w2 = n.gw - w1;
                    int const h1 = splitY ? n.gh / 2 : n.gh;
                    int const h2 = n.gh - h1;
                    if (n.active) --activeCount;
                    auto addChild = [&](int gx, int gy, int gw, int gh) {
                        QuadNode c = makeNode(gx, gy, gw, gh);
                        if (c.active) ++activeCount;
                        paintCellScale(c);
                        nextLeaves.push_back(c);
                    };
                    if (w2 > 0 && h2 > 0) {
                        addChild(n.gx, n.gy, w1, h1);
                        addChild(n.gx + w1, n.gy, w2, h1);
                        addChild(n.gx, n.gy + h1, w1, h2);
                        addChild(n.gx + w1, n.gy + h1, w2, h2);
                    } else if (w2 > 0) {
                        addChild(n.gx, n.gy, w1, h1);
                        addChild(n.gx + w1, n.gy, w2, h1);
                    } else if (h2 > 0) {
                        addChild(n.gx, n.gy, w1, h1);
                        addChild(n.gx, n.gy + h1, w1, h2);
                    }
                    splitAny = true;
                } else {
                    nextLeaves.push_back(n);
                }
            }
            leaves = std::move(nextLeaves);
            if (!splitAny) break;
        }

        // Merge adjacent same-color leaves into density-invariant strips (e.g. 2x1, 1x2,
        // 3x1, 4x2) while keeping aspect <= 2.6:1 and low color error. Every merge saves
        // 1 object with exact density 1.0!
        std::vector<int> owner(static_cast<std::size_t>(gridW) * gridH, -1);
        std::vector<bool> leafAlive(leaves.size(), true);
        auto paintOwner = [&](int idx) {
            auto const& n = leaves[static_cast<std::size_t>(idx)];
            for (int y = n.gy; y < n.gy + n.gh; ++y) {
                for (int x = n.gx; x < n.gx + n.gw; ++x) {
                    owner[static_cast<std::size_t>(y) * gridW + x] = idx;
                }
            }
        };
        for (std::size_t i = 0; i < leaves.size(); ++i) paintOwner(static_cast<int>(i));

        for (int pass = 0; pass < 2; ++pass) {
            bool mergedAny = false;
            for (std::size_t i = 0; i < leaves.size(); ++i) {
                if (!leafAlive[i] || !leaves[i].active) continue;
                auto& a = leaves[i];
                auto tryMerge = [&](int nx, int ny, bool horizontal) -> bool {
                    if (nx < 0 || ny < 0 || nx >= gridW || ny >= gridH) return false;
                    int const j = owner[static_cast<std::size_t>(ny) * gridW + nx];
                    if (j < 0 || j == static_cast<int>(i) || !leafAlive[static_cast<std::size_t>(j)]) return false;
                    auto const& b = leaves[static_cast<std::size_t>(j)];
                    if (!b.active || b.color != a.color) return false;
                    if (horizontal && (b.gy != a.gy || b.gh != a.gh)) return false;
                    if (!horizontal && (b.gx != a.gx || b.gw != a.gw)) return false;
                    int const newW = horizontal ? (a.gw + b.gw) : a.gw;
                    int const newH = horizontal ? a.gh : (a.gh + b.gh);
                    if (std::max(newW, newH) > 4) return false;
                    if (m_softBackdrop && (a.meanR + a.meanG + a.meanB) > 90.f) {
                        if ((a.gx == 0 || a.gx + newW == gridW) && newW > 2) return false;
                        if ((a.gy == 0 || a.gy + newH == gridH) && newH > 2) return false;
                    }
                    float const aspect = static_cast<float>(std::max(newW, newH)) /
                        static_cast<float>(std::min(newW, newH));
                    if (aspect > 2.6f) return false;
                    // Check mean RGB closeness before merging.
                    float const dr = a.meanR - b.meanR;
                    float const dg = a.meanG - b.meanG;
                    float const db = a.meanB - b.meanB;
                    if (dr * dr + dg * dg + db * db > 28.f * 28.f) return false;
                    QuadNode const combined = makeNode(a.gx, a.gy, newW, newH);
                    if (!combined.active || combined.color != a.color || combined.splitScore > 28.f) {
                        return false;
                    }
                    a = combined;
                    leafAlive[static_cast<std::size_t>(j)] = false;
                    paintOwner(static_cast<int>(i));
                    return true;
                };
                if (tryMerge(a.gx + a.gw, a.gy, true) || tryMerge(a.gx, a.gy + a.gh, false)) {
                    mergedAny = true;
                }
            }
            if (!mergedAny) break;
        }

        for (std::size_t i = 0; i < leaves.size(); ++i) {
            if (!leafAlive[i]) continue;
            auto const& leaf = leaves[i];
            if (!leaf.active || leaf.color < 0) continue;
            float const cx = (leaf.gx + leaf.gw * 0.5f) * stepX;
            float const cy = (leaf.gy + leaf.gh * 0.5f) * stepY;
            float const w = std::max(minDiam, leaf.gw * stepX * m_lut.rho);
            float const h = std::max(minDiam, leaf.gh * stepY * m_lut.rho);
            BlurGlow g{clampX(cx), clampY(cy), w, h, 0.f, leaf.color, true};
            applyGlow(g, 1.f);
            glows.push_back(g);
            if (static_cast<int>(glows.size()) >= quadBudget) break;
        }
    }

    void refineResidualSplats(float minDiam, int maxAdd, std::vector<BlurGlow>& glows) {
        float const maxSide = static_cast<float>(std::max(m_width, m_height));
        float const maxD = std::clamp(
            std::min(maxSide * 0.42f, std::max(minDiam * 4.f, 16.f)),
            minDiam, 40.f);

        std::vector<float> scales;
        for (float d = maxD; d > minDiam * 1.18f; d *= 0.65f) {
            scales.push_back(d);
        }
        scales.push_back(minDiam);

        float const finestEffArea = minDiam * minDiam * m_lut.meanAlphaSq;
        float const minFinalGain = std::max(24.f, finestEffArea * 4.4f * 4.4f * 3.f);

        int added = 0;
        std::uint32_t tierGen = 0;
        for (std::size_t si = 0; si < scales.size() && added < maxAdd; ++si) {
            float const d = scales[si];
            bool const isFinest = (si + 1 == scales.size());
            float const overshootLambda = d >= minDiam * 2.0f ? 4.5f
                : d > minDiam * 1.15f ? 2.5f : 1.55f;
            float const maxSpillRatio = d >= minDiam * 2.0f ? 0.12f
                : d > minDiam * 1.15f ? 0.22f : 0.40f;

            float const effArea = d * d * m_lut.meanAlphaSq;
            float const tierRms = isFinest ? 4.4f : (d >= minDiam * 2.0f ? 8.2f : 5.8f);
            float const tierThreshold = std::max(minFinalGain, effArea * tierRms * tierRms * 3.f);

            int const passes = isFinest ? 2 : 1;
            for (int pass = 0; pass < passes && added < maxAdd; ++pass) {
                ++tierGen;
                int const maxTierSteps = isFinest
                    ? (maxAdd - added)
                    : std::min(maxAdd - added, std::max(24, (m_width * m_height) / std::max(1, static_cast<int>(d * d * 0.25f))));

                int placedInTier = 0;
                while (placedInTier < maxTierSteps && added < maxAdd) {
                    int const bestTile = pickBestTile(tierGen);
                    if (bestTile < 0) break;

                    int const tx = bestTile % m_tw;
                    int const ty = bestTile / m_tw;
                    auto const seed = findTileSeed(tx, ty, d);
                    if (seed.posEnergy < 12.f) {
                        m_tileExhausted[static_cast<std::size_t>(bestTile)] = tierGen;
                        continue;
                    }

                    Candidate best = searchCandidatesAt(
                        seed.x, seed.y, seed.angleDeg, seed.anisotropy,
                        d, minDiam, overshootLambda, maxSpillRatio);

                    if (best.gain >= tierThreshold * 0.75f) {
                        best = refineCandidate(best, minDiam, overshootLambda, maxSpillRatio);
                    }

                    if (best.gain >= tierThreshold && best.color >= 0) {
                        BlurGlow g{best.x, best.y, best.w, best.h, wrapEllipseAngle(best.rot), best.color, true};
                        applyGlow(g, 1.f);
                        glows.push_back(g);
                        ++placedInTier;
                        ++added;
                    } else {
                        m_tileExhausted[static_cast<std::size_t>(bestTile)] = tierGen;
                    }
                }
                if (placedInTier == 0) break;
            }
        }
    }

    float boxSse(int x0, int y0, int x1, int y1) const {
        float sse = 0.f;
        for (int y = y0; y <= y1; ++y) {
            std::size_t const row = static_cast<std::size_t>(y) * m_width;
            for (int x = x0; x <= x1; ++x) {
                std::size_t const idx = row + x;
                std::size_t const idx3 = idx * 3;
                float const r = m_res[idx3];
                float const g = m_res[idx3 + 1];
                float const b = m_res[idx3 + 2];
                sse += m_target.weight[idx] * (r * r + g * g + b * b);
            }
        }
        return sse;
    }

    std::array<int, 4> glowBounds(BlurGlow const& g) const {
        bool const rotated = std::abs(g.rot) > 0.5f;
        float extX = g.w * 0.5f;
        float extY = g.h * 0.5f;
        if (rotated) {
            float const rad = g.rot * kPi / 180.f;
            float const c = std::abs(std::cos(rad));
            float const s = std::abs(std::sin(rad));
            extX = c * g.w * 0.5f + s * g.h * 0.5f;
            extY = s * g.w * 0.5f + c * g.h * 0.5f;
        }
        return {
            std::max(0, static_cast<int>(std::floor(g.x - extX))),
            std::max(0, static_cast<int>(std::floor(g.y - extY))),
            std::min(m_width - 1, static_cast<int>(std::ceil(g.x + extX))),
            std::min(m_height - 1, static_cast<int>(std::ceil(g.y + extY)))};
    }

    // Spatial pairwise merging: collapses pairs of nearby/overlapping glows into
    // a single oriented elliptical glow whenever exact L2 error stays within tolerance.
    void mergeNearbyGlows(std::vector<BlurGlow>& glows, float minD, float baseMergeTol) {
        if (glows.size() < 2) return;
        float const maxW = std::min(
            static_cast<float>(std::max(m_width, m_height)) * 0.65f,
            std::max(minD * 6.5f, 44.f));

        int const cellSize = std::max(4, static_cast<int>(std::ceil(minD)));
        int const gw = (m_width + cellSize - 1) / cellSize;
        int const gh = (m_height + cellSize - 1) / cellSize;
        std::vector<std::vector<std::size_t>> buckets(static_cast<std::size_t>(gw) * gh);
        for (std::size_t i = 0; i < glows.size(); ++i) {
            if (!glows[i].alive) continue;
            int const bx = std::clamp(static_cast<int>(glows[i].x) / cellSize, 0, gw - 1);
            int const by = std::clamp(static_cast<int>(glows[i].y) / cellSize, 0, gh - 1);
            buckets[static_cast<std::size_t>(by) * gw + bx].push_back(i);
        }

        // Process smallest glows first (highest object-count leverage).
        std::vector<std::size_t> order(glows.size());
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return glows[a].w * glows[a].h < glows[b].w * glows[b].h;
        });

        for (std::size_t i : order) {
            auto& g1 = glows[i];
            if (!g1.alive) continue;
            int const bx = std::clamp(static_cast<int>(g1.x) / cellSize, 0, gw - 1);
            int const by = std::clamp(static_cast<int>(g1.y) / cellSize, 0, gh - 1);
            float const area1 = g1.w * g1.h;
            float const span1 = std::max(g1.w, g1.h);
            auto const& v1 = m_basis[static_cast<std::size_t>(g1.color)];

            std::size_t bestPartner = glows.size();
            float bestDistSq = std::numeric_limits<float>::max();

            for (int ny = std::max(0, by - 1); ny <= std::min(gh - 1, by + 1); ++ny) {
                for (int nx = std::max(0, bx - 1); nx <= std::min(gw - 1, bx + 1); ++nx) {
                    for (std::size_t j : buckets[static_cast<std::size_t>(ny) * gw + nx]) {
                        if (j == i || !glows[j].alive) continue;
                        auto const& g2 = glows[j];
                        float const area2 = g2.w * g2.h;
                        if (std::max(area1, area2) > 2.8f * std::min(area1, area2)) continue;
                        auto const& v2 = m_basis[static_cast<std::size_t>(g2.color)];
                        float const cdr = v1.r - v2.r;
                        float const cdg = v1.g - v2.g;
                        float const cdb = v1.b - v2.b;
                        if (cdr * cdr + cdg * cdg + cdb * cdb > 36.f * 36.f * 3.f) continue;

                        float const dx = g2.x - g1.x;
                        float const dy = g2.y - g1.y;
                        float const dSq = dx * dx + dy * dy;
                        float const maxDist = 0.58f * (span1 + std::max(g2.w, g2.h)) * 0.5f;
                        if (dSq > maxDist * maxDist) continue;
                        if (dSq < bestDistSq) {
                            bestDistSq = dSq;
                            bestPartner = j;
                        }
                    }
                }
            }
            if (bestPartner >= glows.size()) continue;

            auto& g2 = glows[bestPartner];
            float const dx = g2.x - g1.x;
            float const dy = g2.y - g1.y;
            float const dist = std::sqrt(bestDistSq);
            float const mx = clampX(0.5f * (g1.x + g2.x));
            float const my = clampY(0.5f * (g1.y + g2.y));
            float const theta = dist > 0.25f
                ? wrapEllipseAngle(std::atan2(dy, dx) * 180.f / kPi)
                : g1.rot;
            float const avgW = 0.5f * (g1.w + g2.w);
            float const avgH = 0.5f * (g1.h + g2.h);
            float const major = std::clamp(std::hypot(avgW, dist * 1.45f), minD, maxW);
            float const minor = std::clamp(std::min(avgW, avgH) * 1.15f, minD, maxW);

            auto const b1 = glowBounds(g1);
            auto const b2 = glowBounds(g2);
            int const ux0 = std::min(b1[0], b2[0]);
            int const uy0 = std::min(b1[1], b2[1]);
            int const ux1 = std::max(b1[2], b2[2]);
            int const uy1 = std::max(b1[3], b2[3]);

            float const sseBefore = boxSse(ux0, uy0, ux1, uy1);
            applyGlow(g1, -1.f, false);
            applyGlow(g2, -1.f, false);
            float const sseEmpty = boxSse(ux0, uy0, ux1, uy1);

            Candidate merged;
            auto tryMerged = [&](float cx, float cy, float w, float h, float rot) {
                w = std::clamp(w, minD, maxW);
                h = std::clamp(h, minD, maxW);
                Candidate const c = evalShape(cx, cy, w, h, rot, 1.0f, 1.0f, true);
                if (c.color >= 0 && c.gain > merged.gain) merged = c;
            };
            tryMerged(mx, my, major, minor, theta);
            tryMerged(mx, my, major * 1.15f, minor * 1.08f, theta);
            tryMerged(mx, my, avgW * 1.25f, avgH * 1.25f, 0.f);
            if (merged.color >= 0) {
                float const nudge = std::clamp(dist * 0.25f, 0.25f, 0.75f);
                float const cx0 = merged.x, cy0 = merged.y, mw0 = merged.w, mh0 = merged.h, mr0 = merged.rot;
                tryMerged(clampX(cx0 + dx * (nudge / std::max(dist, 0.25f))),
                          clampY(cy0 + dy * (nudge / std::max(dist, 0.25f))), mw0, mh0, mr0);
                tryMerged(clampX(cx0 - dx * (nudge / std::max(dist, 0.25f))),
                          clampY(cy0 - dy * (nudge / std::max(dist, 0.25f))), mw0, mh0, mr0);
            }

            float const mergedEffArea = merged.w * merged.h * m_lut.meanAlphaSq;
            float const tol = std::max(baseMergeTol, mergedEffArea * 2.6f * 2.6f * 3.f);
            float const sseAfter = sseEmpty - merged.gain;
            if (merged.color >= 0 && (sseAfter - sseBefore) <= tol) {
                g1.x = merged.x;
                g1.y = merged.y;
                g1.w = merged.w;
                g1.h = merged.h;
                g1.rot = wrapEllipseAngle(merged.rot);
                g1.color = merged.color;
                g2.alive = false;
                applyGlow(g1, 1.f, false);
            } else {
                applyGlow(g1, 1.f, false);
                applyGlow(g2, 1.f, false);
            }
        }
    }

    void updateTile(int tx, int ty) {
        int const x0 = tx * kTileSize;
        int const y0 = ty * kTileSize;
        int const x1 = std::min(m_width, x0 + kTileSize);
        int const y1 = std::min(m_height, y0 + kTileSize);
        float sum = 0.f;
        for (int y = y0; y < y1; ++y) {
            std::size_t const row = static_cast<std::size_t>(y) * m_width;
            for (int x = x0; x < x1; ++x) {
                std::size_t const idx = row + x;
                std::size_t const idx3 = idx * 3;
                float const rr = std::max(0.f, m_res[idx3]);
                float const rg = std::max(0.f, m_res[idx3 + 1]);
                float const rb = std::max(0.f, m_res[idx3 + 2]);
                sum += m_target.weight[idx] * (rr * rr + rg * rg + rb * rb);
            }
        }
        std::size_t const ti = static_cast<std::size_t>(ty) * m_tw + tx;
        m_tileEnergy[ti] = sum;
        m_tileExhausted[ti] = 0;
    }

    void rebuildAllTiles() {
        for (int ty = 0; ty < m_th; ++ty) {
            for (int tx = 0; tx < m_tw; ++tx) {
                updateTile(tx, ty);
            }
        }
    }

    int pickBestTile(std::uint32_t tierGen) const {
        int best = -1;
        float bestVal = 1.f;
        std::size_t const total = m_tileEnergy.size();
        for (std::size_t i = 0; i < total; ++i) {
            if (m_tileExhausted[i] == tierGen) continue;
            if (m_tileEnergy[i] > bestVal) {
                bestVal = m_tileEnergy[i];
                best = static_cast<int>(i);
            }
        }
        return best;
    }

    Seed findTileSeed(int tx, int ty, float d) const {
        int const x0 = tx * kTileSize;
        int const y0 = ty * kTileSize;
        int const x1 = std::min(m_width, x0 + kTileSize);
        int const y1 = std::min(m_height, y0 + kTileSize);
        int peakX = x0;
        int peakY = y0;
        float peakVal = -1.f;
        for (int y = y0; y < y1; ++y) {
            std::size_t const row = static_cast<std::size_t>(y) * m_width;
            for (int x = x0; x < x1; ++x) {
                std::size_t const idx = row + x;
                std::size_t const idx3 = idx * 3;
                float const rr = std::max(0.f, m_res[idx3]);
                float const rg = std::max(0.f, m_res[idx3 + 1]);
                float const rb = std::max(0.f, m_res[idx3 + 2]);
                float const val = m_target.weight[idx] * (rr * rr + rg * rg + rb * rb);
                if (val > peakVal) {
                    peakVal = val;
                    peakX = x;
                    peakY = y;
                }
            }
        }
        Seed seed;
        seed.x = clampX(peakX + 0.5f);
        seed.y = clampY(peakY + 0.5f);
        seed.posEnergy = std::max(0.f, peakVal);
        if (peakVal < 12.f) return seed;

        std::size_t const peakIdx3 = (static_cast<std::size_t>(peakY) * m_width + peakX) * 3;
        float const refR = std::max(0.f, m_res[peakIdx3]);
        float const refG = std::max(0.f, m_res[peakIdx3 + 1]);
        float const refB = std::max(0.f, m_res[peakIdx3 + 2]);
        float const refLen = std::sqrt(refR * refR + refG * refG + refB * refB) + 1e-4f;

        int const rad = std::clamp(static_cast<int>(std::lround(d * 0.35f)), 2, 8);
        int const step = rad > 6 ? 2 : 1;
        int const wx0 = std::max(0, peakX - rad);
        int const wx1 = std::min(m_width - 1, peakX + rad);
        int const wy0 = std::max(0, peakY - rad);
        int const wy1 = std::min(m_height - 1, peakY + rad);

        double sumW = 0.0, cx = 0.0, cy = 0.0;
        for (int y = wy0; y <= wy1; y += step) {
            std::size_t const row = static_cast<std::size_t>(y) * m_width;
            for (int x = wx0; x <= wx1; x += step) {
                std::size_t const idx3 = (row + x) * 3;
                float const rr = std::max(0.f, m_res[idx3]);
                float const rg = std::max(0.f, m_res[idx3 + 1]);
                float const rb = std::max(0.f, m_res[idx3 + 2]);
                float const proj = (rr * refR + rg * refG + rb * refB) / refLen;
                if (proj <= 6.f) continue;
                sumW += proj;
                cx += proj * (x + 0.5);
                cy += proj * (y + 0.5);
            }
        }
        if (sumW > 1e-3) {
            cx /= sumW;
            cy /= sumW;
            double xx = 0.0, xy = 0.0, yy = 0.0;
            for (int y = wy0; y <= wy1; y += step) {
                std::size_t const row = static_cast<std::size_t>(y) * m_width;
                for (int x = wx0; x <= wx1; x += step) {
                    std::size_t const idx3 = (row + x) * 3;
                    float const rr = std::max(0.f, m_res[idx3]);
                    float const rg = std::max(0.f, m_res[idx3 + 1]);
                    float const rb = std::max(0.f, m_res[idx3 + 2]);
                    float const proj = (rr * refR + rg * refG + rb * refB) / refLen;
                    if (proj <= 6.f) continue;
                    double const dx = x + 0.5 - cx;
                    double const dy = y + 0.5 - cy;
                    xx += proj * dx * dx;
                    xy += proj * dx * dy;
                    yy += proj * dy * dy;
                }
            }
            xx /= sumW;
            xy /= sumW;
            yy /= sumW;
            double const spread = std::hypot(xx - yy, 2.0 * xy);
            double const lam1 = std::max(0.25, (xx + yy + spread) * 0.5);
            double const lam2 = std::max(0.25, (xx + yy - spread) * 0.5);
            seed.anisotropy = static_cast<float>(std::sqrt(lam1 / lam2));
            seed.angleDeg = static_cast<float>(0.5 * std::atan2(2.0 * xy, xx - yy) * 180.0 / kPi);
            seed.x = clampX(static_cast<float>(0.65 * (peakX + 0.5) + 0.35 * cx));
            seed.y = clampY(static_cast<float>(0.65 * (peakY + 0.5) + 0.35 * cy));
        }
        return seed;
    }

    Candidate evalShape(
        float x,
        float y,
        float w,
        float h,
        float rot,
        float overshootLambda,
        float maxSpillRatio = 1.f,
        bool exactFullStep = false
    ) const {
        Candidate out{x, y, w, h, rot, -1, 0.f};
        if (w <= 0.5f || h <= 0.5f) return out;

        bool const rotated = std::abs(rot) > 0.5f;
        float cosA = 1.f, sinA = 0.f;
        float extX = w * 0.5f;
        float extY = h * 0.5f;
        if (rotated) {
            float const rad = rot * kPi / 180.f;
            cosA = std::cos(rad);
            sinA = std::sin(rad);
            extX = std::abs(cosA) * w * 0.5f + std::abs(sinA) * h * 0.5f;
            extY = std::abs(sinA) * w * 0.5f + std::abs(cosA) * h * 0.5f;
        }
        int const x0 = std::max(0, static_cast<int>(std::floor(x - extX)));
        int const x1 = std::min(m_width - 1, static_cast<int>(std::ceil(x + extX)));
        int const y0 = std::max(0, static_cast<int>(std::floor(y - extY)));
        int const y1 = std::min(m_height - 1, static_cast<int>(std::ceil(y + extY)));
        if (x0 > x1 || y0 > y1) return out;

        int const spanMax = std::max(x1 - x0 + 1, y1 - y0 + 1);
        int const step = exactFullStep ? 1 : (spanMax > 44 ? 3 : spanMax > 22 ? 2 : 1);
        float const stepWeight = static_cast<float>(step * step);

        float const invW = 1.f / w;
        float const invH = 1.f / h;

        float bR = 0.f, bG = 0.f, bB = 0.f, energy = 0.f;
        auto const* lut = m_lut.values.data();

        if (!rotated) {
            for (int py = y0; py <= y1; py += step) {
                float const v = (py + 0.5f - y) * invH + 0.5f;
                if (v < 0.f || v >= 1.f) continue;
                int const iy = std::min(kLutSide - 1, static_cast<int>(v * kLutSide));
                float const* lutRow = lut + static_cast<std::size_t>(iy) * kLutSide;
                std::size_t const row = static_cast<std::size_t>(py) * m_width;
                for (int px = x0; px <= x1; px += step) {
                    float const u = (px + 0.5f - x) * invW + 0.5f;
                    if (u < 0.f || u >= 1.f) continue;
                    int const ix = std::min(kLutSide - 1, static_cast<int>(u * kLutSide));
                    float const a = lutRow[ix];
                    if (a <= 0.002f) continue;
                    std::size_t const idx = row + px;
                    std::size_t const idx3 = idx * 3;
                    float const wa = m_target.weight[idx] * a;
                    bR += wa * m_res[idx3];
                    bG += wa * m_res[idx3 + 1];
                    bB += wa * m_res[idx3 + 2];
                    energy += wa * a;
                }
            }
        } else {
            for (int py = y0; py <= y1; py += step) {
                float const dy = py + 0.5f - y;
                std::size_t const row = static_cast<std::size_t>(py) * m_width;
                for (int px = x0; px <= x1; px += step) {
                    float const dx = px + 0.5f - x;
                    float const u = (dx * cosA + dy * sinA) * invW + 0.5f;
                    float const v = (-dx * sinA + dy * cosA) * invH + 0.5f;
                    if (u < 0.f || v < 0.f || u >= 1.f || v >= 1.f) continue;
                    int const ix = std::min(kLutSide - 1, static_cast<int>(u * kLutSide));
                    int const iy = std::min(kLutSide - 1, static_cast<int>(v * kLutSide));
                    float const a = lut[static_cast<std::size_t>(iy) * kLutSide + ix];
                    if (a <= 0.002f) continue;
                    std::size_t const idx = row + px;
                    std::size_t const idx3 = idx * 3;
                    float const wa = m_target.weight[idx] * a;
                    bR += wa * m_res[idx3];
                    bG += wa * m_res[idx3 + 1];
                    bB += wa * m_res[idx3 + 2];
                    energy += wa * a;
                }
            }
        }

        if (energy <= 1e-4f) return out;

        std::array<int, 3> topIdx{-1, -1, -1};
        std::array<float, 3> topGain{0.f, 0.f, 0.f};
        for (std::size_t c = 0; c < m_basis.size(); ++c) {
            auto const& v = m_basis[c];
            float const g = 2.f * (v.r * bR + v.g * bG + v.b * bB) - m_basisNormSq[c] * energy;
            if (g <= topGain[2]) continue;
            int pos = g > topGain[0] ? 0 : g > topGain[1] ? 1 : 2;
            for (int k = 2; k > pos; --k) {
                topIdx[k] = topIdx[k - 1];
                topGain[k] = topGain[k - 1];
            }
            topIdx[pos] = static_cast<int>(c);
            topGain[pos] = g;
        }
        if (topIdx[0] < 0) return out;

        if (overshootLambda <= 1.01f && maxSpillRatio >= 0.99f) {
            out.color = topIdx[0];
            out.gain = topGain[0] * stepWeight;
            return out;
        }

        auto scoreColor = [&](int c) -> float {
            auto const& v = m_basis[static_cast<std::size_t>(c)];
            float posGain = 0.f;
            float negLoss = 0.f;
            auto accum = [&](std::size_t idx, float a) {
                std::size_t const idx3 = idx * 3;
                float const wt = m_target.weight[idx];
                float const r0 = m_res[idx3];
                float const g0 = m_res[idx3 + 1];
                float const b0 = m_res[idx3 + 2];
                float const r1 = r0 - a * v.r;
                float const g1 = g0 - a * v.g;
                float const b1 = b0 - a * v.b;
                auto channelStep = [&](float before, float after) {
                    float const oldPos = std::max(0.f, before);
                    float const newPos = std::max(0.f, after);
                    float const oldNeg = std::max(0.f, -before);
                    float const newNeg = std::max(0.f, -after);
                    posGain += wt * (oldPos * oldPos - newPos * newPos);
                    negLoss += wt * (newNeg * newNeg - oldNeg * oldNeg);
                };
                channelStep(r0, r1);
                channelStep(g0, g1);
                channelStep(b0, b1);
            };
            if (!rotated) {
                for (int py = y0; py <= y1; py += step) {
                    float const vt = (py + 0.5f - y) * invH + 0.5f;
                    if (vt < 0.f || vt >= 1.f) continue;
                    int const iy = std::min(kLutSide - 1, static_cast<int>(vt * kLutSide));
                    float const* lutRow = lut + static_cast<std::size_t>(iy) * kLutSide;
                    std::size_t const row = static_cast<std::size_t>(py) * m_width;
                    for (int px = x0; px <= x1; px += step) {
                        float const ut = (px + 0.5f - x) * invW + 0.5f;
                        if (ut < 0.f || ut >= 1.f) continue;
                        int const ix = std::min(kLutSide - 1, static_cast<int>(ut * kLutSide));
                        float const a = lutRow[ix];
                        if (a <= 0.002f) continue;
                        accum(row + px, a);
                    }
                }
            } else {
                for (int py = y0; py <= y1; py += step) {
                    float const dy = py + 0.5f - y;
                    std::size_t const row = static_cast<std::size_t>(py) * m_width;
                    for (int px = x0; px <= x1; px += step) {
                        float const dx = px + 0.5f - x;
                        float const ut = (dx * cosA + dy * sinA) * invW + 0.5f;
                        float const vt = (-dx * sinA + dy * cosA) * invH + 0.5f;
                        if (ut < 0.f || vt < 0.f || ut >= 1.f || vt >= 1.f) continue;
                        int const ix = std::min(kLutSide - 1, static_cast<int>(ut * kLutSide));
                        int const iy = std::min(kLutSide - 1, static_cast<int>(vt * kLutSide));
                        float const a = lut[static_cast<std::size_t>(iy) * kLutSide + ix];
                        if (a <= 0.002f) continue;
                        accum(row + px, a);
                    }
                }
            }
            if (posGain <= 0.f) return 0.f;
            if (negLoss > maxSpillRatio * posGain) return 0.f;
            return (posGain - overshootLambda * negLoss) * stepWeight;
        };

        for (int idx : topIdx) {
            if (idx < 0) break;
            float const sc = scoreColor(idx);
            if (sc > out.gain) {
                out.color = idx;
                out.gain = sc;
            }
        }
        return out;
    }

    Candidate searchCandidatesAt(
        float x,
        float y,
        float angleDeg,
        float anisotropy,
        float d,
        float minD,
        float overshootLambda,
        float maxSpillRatio
    ) const {
        float const maxW = std::min(
            static_cast<float>(std::max(m_width, m_height)) * 0.55f,
            std::max(minD * 5.f, 36.f));
        auto clampDim = [&](float v) { return std::clamp(v, minD, maxW); };

        Candidate best;
        auto test = [&](float w, float h, float rot) {
            w = clampDim(w);
            h = clampDim(h);
            Candidate const cand = evalShape(x, y, w, h, rot, overshootLambda, maxSpillRatio);
            if (cand.gain > best.gain) best = cand;
        };

        test(d, d, 0.f);
        if (d * 0.78f >= minD) test(d * 0.78f, d * 0.78f, 0.f);
        test(d * 1.45f, d * 0.78f, 0.f);
        test(d * 0.78f, d * 1.45f, 0.f);
        if (d >= minD * 1.4f) {
            test(d * 2.0f, d * 0.75f, 0.f);
            test(d * 0.75f, d * 2.0f, 0.f);
        }
        if (anisotropy > 1.15f) {
            float const folded = std::fmod(std::abs(angleDeg), 90.f);
            if (folded > 8.f && folded < 82.f) {
                test(d * 1.55f, d * 0.78f, angleDeg);
            }
        }
        return best;
    }

    Candidate refineCandidate(
        Candidate best,
        float minD,
        float overshootLambda,
        float maxSpillRatio
    ) const {
        float const maxW = std::min(
            static_cast<float>(std::max(m_width, m_height)) * 0.55f,
            std::max(minD * 5.f, 36.f));
        float const posStep = std::max(0.5f, std::min(best.w, best.h) * 0.14f);

        Candidate current = best;
        for (auto const [dx, dy] : {std::pair{-posStep, 0.f}, {posStep, 0.f}, {0.f, -posStep}, {0.f, posStep}}) {
            float const nx = clampX(current.x + dx);
            float const ny = clampY(current.y + dy);
            Candidate const c = evalShape(
                nx, ny, current.w, current.h, current.rot, overshootLambda, maxSpillRatio);
            if (c.gain > best.gain) best = c;
        }

        current = best;
        for (float factor : {1.22f, 0.82f}) {
            float const nw = std::clamp(current.w * factor, minD, maxW);
            if (std::abs(nw - current.w) > 0.15f) {
                Candidate const c = evalShape(
                    current.x, current.y, nw, current.h, current.rot, overshootLambda, maxSpillRatio);
                if (c.gain > best.gain) best = c;
            }
            float const nh = std::clamp(current.h * factor, minD, maxW);
            if (std::abs(nh - current.h) > 0.15f) {
                Candidate const c = evalShape(
                    current.x, current.y, current.w, nh, current.rot, overshootLambda, maxSpillRatio);
                if (c.gain > best.gain) best = c;
            }
        }
        return best;
    }

    void applyGlow(BlurGlow const& g, float sign, bool updateTiles = true) {
        if (g.color < 0 || static_cast<std::size_t>(g.color) >= m_basis.size()) return;
        auto const& v = m_basis[static_cast<std::size_t>(g.color)];
        float const vr = v.r * sign;
        float const vg = v.g * sign;
        float const vb = v.b * sign;

        bool const rotated = std::abs(g.rot) > 0.5f;
        float cosA = 1.f, sinA = 0.f;
        float extX = g.w * 0.5f;
        float extY = g.h * 0.5f;
        if (rotated) {
            float const rad = g.rot * kPi / 180.f;
            cosA = std::cos(rad);
            sinA = std::sin(rad);
            extX = std::abs(cosA) * g.w * 0.5f + std::abs(sinA) * g.h * 0.5f;
            extY = std::abs(sinA) * g.w * 0.5f + std::abs(cosA) * g.h * 0.5f;
        }
        int const x0 = std::max(0, static_cast<int>(std::floor(g.x - extX)));
        int const x1 = std::min(m_width - 1, static_cast<int>(std::ceil(g.x + extX)));
        int const y0 = std::max(0, static_cast<int>(std::floor(g.y - extY)));
        int const y1 = std::min(m_height - 1, static_cast<int>(std::ceil(g.y + extY)));
        if (x0 > x1 || y0 > y1) return;

        float const invW = 1.f / g.w;
        float const invH = 1.f / g.h;
        auto const* lut = m_lut.values.data();

        if (!rotated) {
            for (int py = y0; py <= y1; ++py) {
                float const vt = (py + 0.5f - g.y) * invH + 0.5f;
                if (vt < 0.f || vt >= 1.f) continue;
                int const iy = std::min(kLutSide - 1, static_cast<int>(vt * kLutSide));
                float const* lutRow = lut + static_cast<std::size_t>(iy) * kLutSide;
                std::size_t const row = static_cast<std::size_t>(py) * m_width;
                for (int px = x0; px <= x1; ++px) {
                    float const ut = (px + 0.5f - g.x) * invW + 0.5f;
                    if (ut < 0.f || ut >= 1.f) continue;
                    int const ix = std::min(kLutSide - 1, static_cast<int>(ut * kLutSide));
                    float const a = lutRow[ix];
                    if (a <= 0.f) continue;
                    std::size_t const idx3 = (row + px) * 3;
                    m_light[idx3] += vr * a;
                    m_light[idx3 + 1] += vg * a;
                    m_light[idx3 + 2] += vb * a;
                    m_res[idx3] = m_target.rgb[idx3] - m_light[idx3];
                    m_res[idx3 + 1] = m_target.rgb[idx3 + 1] - m_light[idx3 + 1];
                    m_res[idx3 + 2] = m_target.rgb[idx3 + 2] - m_light[idx3 + 2];
                }
            }
        } else {
            for (int py = y0; py <= y1; ++py) {
                float const dy = py + 0.5f - g.y;
                std::size_t const row = static_cast<std::size_t>(py) * m_width;
                for (int px = x0; px <= x1; ++px) {
                    float const dx = px + 0.5f - g.x;
                    float const ut = (dx * cosA + dy * sinA) * invW + 0.5f;
                    float const vt = (-dx * sinA + dy * cosA) * invH + 0.5f;
                    if (ut < 0.f || vt < 0.f || ut >= 1.f || vt >= 1.f) continue;
                    int const ix = std::min(kLutSide - 1, static_cast<int>(ut * kLutSide));
                    int const iy = std::min(kLutSide - 1, static_cast<int>(vt * kLutSide));
                    float const a = lut[static_cast<std::size_t>(iy) * kLutSide + ix];
                    if (a <= 0.f) continue;
                    std::size_t const idx3 = (row + px) * 3;
                    m_light[idx3] += vr * a;
                    m_light[idx3 + 1] += vg * a;
                    m_light[idx3 + 2] += vb * a;
                    m_res[idx3] = m_target.rgb[idx3] - m_light[idx3];
                    m_res[idx3 + 1] = m_target.rgb[idx3 + 1] - m_light[idx3 + 1];
                    m_res[idx3 + 2] = m_target.rgb[idx3 + 2] - m_light[idx3 + 2];
                }
            }
        }

        if (!updateTiles) return;
        int const tx0 = x0 / kTileSize;
        int const tx1 = std::min(m_tw - 1, x1 / kTileSize);
        int const ty0 = y0 / kTileSize;
        int const ty1 = std::min(m_th - 1, y1 / kTileSize);
        for (int ty = ty0; ty <= ty1; ++ty) {
            for (int tx = tx0; tx <= tx1; ++tx) {
                updateTile(tx, ty);
            }
        }
    }

    // Gauss-Seidel continuous (x, y, w, h, rot, color) coordinate descent on exact L2 SSE.
    void optimizeGlowsJointly(
        std::vector<BlurGlow>& glows,
        float minD,
        int passes,
        float residualPruneThreshold,
        std::size_t quadCount,
        bool tryRotation,
        bool fineFinalPass = false
    ) {
        if (glows.empty()) return;
        float const maxW = std::min(
            static_cast<float>(std::max(m_width, m_height)) * 0.65f,
            std::max(minD * 6.5f, 44.f));

        for (int pass = 0; pass < passes; ++pass) {
            bool const fine = fineFinalPass && (pass + 1 == passes);
            float const shrink = fine ? 0.92f : 0.85f;
            float const grow = fine ? 1.09f : 1.17f;
            float const rotStep = fine ? 10.f : 16.f;
            float const posRatio = fine ? 0.08f : 0.12f;
            float const posLo = fine ? 0.18f : 0.25f;
            float const posHi = fine ? 0.55f : 0.95f;

            for (std::size_t i = 0; i < glows.size(); ++i) {
                auto& g = glows[i];
                if (!g.alive) continue;
                applyGlow(g, -1.f, false);

                Candidate best = evalShape(g.x, g.y, g.w, g.h, g.rot, 1.0f, 1.0f, false);
                bool const isQuad = i < quadCount;
                float const pruneLimit = isQuad ? 0.f : residualPruneThreshold;

                if (best.color < 0 || best.gain <= pruneLimit) {
                    best = evalShape(g.x, g.y, g.w, g.h, g.rot, 1.0f, 1.0f, true);
                    if (best.color < 0 || best.gain <= pruneLimit) {
                        g.alive = false;
                        continue;
                    }
                }

                float const w0 = best.w;
                float const h0 = best.h;
                float const x0 = best.x;
                float const y0 = best.y;
                float const r0 = best.rot;
                auto tryBox = [&](float nx, float ny, float nw, float nh, float nr) {
                    nw = std::clamp(nw, minD, maxW);
                    nh = std::clamp(nh, minD, maxW);
                    Candidate const c = evalShape(nx, ny, nw, nh, nr, 1.0f, 1.0f, false);
                    if (c.color >= 0 && c.gain > best.gain * 1.004f) best = c;
                };
                tryBox(x0, y0, w0 * shrink, h0 * shrink, r0);
                tryBox(x0, y0, w0 * grow, h0 * grow, r0);
                tryBox(x0, y0, w0 * shrink, h0, r0);
                tryBox(x0, y0, w0 * grow, h0, r0);
                tryBox(x0, y0, w0, h0 * shrink, r0);
                tryBox(x0, y0, w0, h0 * grow, r0);

                // Orient elliptical glows tangent to diagonal contours and curves.
                if (tryRotation && std::max(best.w, best.h) > std::min(best.w, best.h) * 1.16f) {
                    float const bx = best.x, by = best.y, bw = best.w, bh = best.h, br = best.rot;
                    if (std::abs(br) < 1.f && !fine) {
                        tryBox(bx, by, bw, bh, 26.f);
                        tryBox(bx, by, bw, bh, 154.f);
                        tryBox(bx, by, bw, bh, 45.f);
                        tryBox(bx, by, bw, bh, 135.f);
                    } else {
                        tryBox(bx, by, bw, bh, wrapEllipseAngle(br + rotStep));
                        tryBox(bx, by, bw, bh, wrapEllipseAngle(br - rotStep));
                    }
                }

                float const posStep = std::clamp(std::min(best.w, best.h) * posRatio, posLo, posHi);
                float const bx = best.x;
                float const by = best.y;
                float const bw = best.w;
                float const bh = best.h;
                float const br = best.rot;
                tryBox(clampX(bx - posStep), by, bw, bh, br);
                tryBox(clampX(bx + posStep), by, bw, bh, br);
                tryBox(bx, clampY(by - posStep), bw, bh, br);
                tryBox(bx, clampY(by + posStep), bw, bh, br);

                g.x = best.x;
                g.y = best.y;
                g.w = best.w;
                g.h = best.h;
                g.rot = wrapEllipseAngle(best.rot);
                g.color = best.color;
                applyGlow(g, 1.f, false);
            }
        }
    }

    int m_width = 0;
    int m_height = 0;
    BlurFrameTarget const& m_target;
    MaskLut const& m_lut;
    std::vector<LightVec>& m_basis;
    std::size_t m_mainCount = 0;
    std::vector<float> m_basisNormSq;
    bool m_softBackdrop = true;
    int m_tw = 0;
    int m_th = 0;
    std::vector<float> m_initialLight;
    std::vector<float> m_light;
    std::vector<float> m_res;
    std::vector<float> m_tileEnergy;
    std::vector<std::uint32_t> m_tileExhausted;
};

inline void appendBlurPrimitives(
    std::vector<Primitive>& out,
    std::vector<BlurGlow> glows,
    std::vector<int> const& colorRemap,
    bool quarterGlow
) {
    std::stable_sort(glows.begin(), glows.end(), [](BlurGlow const& a, BlurGlow const& b) {
        return a.w * a.h > b.w * b.h;
    });
    out.reserve(out.size() + glows.size() * (quarterGlow ? 4 : 1));
    for (auto const& g : glows) {
        if (!g.alive || g.color < 0 || static_cast<std::size_t>(g.color) >= colorRemap.size()) continue;
        int const mapped = colorRemap[static_cast<std::size_t>(g.color)];
        if (mapped < 0) continue;
        auto const col = static_cast<std::uint16_t>(mapped);
        if (!quarterGlow) {
            out.push_back({g.x, g.y, g.w, g.h, g.rot, col, PrimitiveKind::Stamp, 0, 0});
        } else {
            float const halfW = g.w * 0.5f;
            float const halfH = g.h * 0.5f;
            float const offX = halfW * 0.5f;
            float const offY = halfH * 0.5f;
            float const rad = g.rot * kPi / 180.f;
            float const c = std::cos(rad);
            float const s = std::sin(rad);
            constexpr float dx[]{-1.f, 1.f, 1.f, -1.f};
            constexpr float dy[]{-1.f, -1.f, 1.f, 1.f};
            for (int q = 0; q < 4; ++q) {
                float const lx = dx[q] * offX;
                float const ly = dy[q] * offY;
                float const wx = g.x + lx * c - ly * s;
                float const wy = g.y + lx * s + ly * c;
                out.push_back({
                    wx, wy, halfW, halfH, g.rot, col,
                    PrimitiveKind::Stamp, 0, static_cast<std::uint16_t>(3 + q)});
            }
        }
    }
}

inline void encodePaletteAndRemap(
    std::vector<LightVec> const& basis,
    std::vector<bool> const& used,
    std::vector<Color>& palette,
    std::vector<float>& opacityScales,
    std::vector<int>& remap
) {
    remap.assign(basis.size(), -1);
    palette.clear();
    opacityScales.clear();
    for (std::size_t c = 0; c < basis.size(); ++c) {
        if (!used[c]) continue;
        auto const& v = basis[c];
        float const peak = std::max({v.r, v.g, v.b});
        if (peak < 1.f) continue;
        // Encode attenuated additive light directly in RGB at opacity 1.0:
        // in OpenGL additive blending (GL_SRC_ALPHA, GL_ONE), RGB_dim * 1.0
        // equals RGB_bright * op to within 0.5/255 while staying 100% immune
        // to GD Editor Preview Mode OFF or ColorAction opacity resets.
        Color const rgb{
            static_cast<std::uint8_t>(std::lround(std::clamp(v.r, 0.f, 255.f))),
            static_cast<std::uint8_t>(std::lround(std::clamp(v.g, 0.f, 255.f))),
            static_cast<std::uint8_t>(std::lround(std::clamp(v.b, 0.f, 255.f)))};
        if (rgb.r == 0 && rgb.g == 0 && rgb.b == 0) continue;
        remap[c] = static_cast<int>(palette.size());
        palette.push_back(rgb);
        opacityScales.push_back(1.f);
    }
}

inline bool targetsNearlyEqual(BlurFrameTarget const& a, BlurFrameTarget const& b) {
    if (a.rgb.size() != b.rgb.size()) return false;
    for (std::size_t i = 0; i < a.rgb.size(); ++i) {
        if (std::abs(a.rgb[i] - b.rgb[i]) > 3.f) return false;
    }
    return true;
}

} // namespace blurvec

inline BlurBuildOutput buildBlurGeometry(BlurBuildInput const& input) {
    BlurBuildOutput out;
    if (!input.softStamps || input.softStamps->size() != 7 || input.frames.empty() ||
        input.width <= 0 || input.height <= 0) {
        return out;
    }

    auto const lut = blurvec::buildMaskLut(*input.softStamps, input.quarterGlow);
    auto basis = blurvec::buildAdditiveBasis(
        input.basePalette, input.frames, input.maxColors, lut.unitAlpha);
    if (basis.vectors.empty()) return out;

    int const glowCost = input.quarterGlow ? 4 : 1;
    int const backdropCost = input.softBackdrop ? 1 : 0;
    int const availableObjects = std::max(0, input.objectBudget - backdropCost);

    if (input.frames.size() == 1) {
        int const maxGlows = availableObjects / glowCost;
        blurvec::BlurSplatSolver solver(
            input.width, input.height, input.frames.front(), lut,
            basis.vectors, basis.mainCount, input.softBackdrop);
        auto glows = solver.solve(input.minGlowDiameter, maxGlows, true);

        std::vector<bool> used(basis.vectors.size(), false);
        for (auto const& g : glows) {
            if (g.alive && g.color >= 0 && static_cast<std::size_t>(g.color) < used.size()) {
                used[static_cast<std::size_t>(g.color)] = true;
            }
        }
        std::vector<int> remap;
        blurvec::encodePaletteAndRemap(basis.vectors, used, out.palette, out.opacityScales, remap);
        blurvec::appendBlurPrimitives(out.staticObjects, std::move(glows), remap, input.quarterGlow);
        out.strategy = "quad+splat";
        return out;
    }

    std::size_t const frameCount = input.frames.size();
    std::size_t const pixels = static_cast<std::size_t>(input.width) * input.height;

    BlurFrameTarget staticTarget;
    staticTarget.rgb.assign(pixels * 3, 0.f);
    staticTarget.weight.assign(pixels, 1.f);
    std::size_t staticPixels = 0;
    for (std::size_t i = 0; i < pixels; ++i) {
        float const r0 = input.frames[0].rgb[i * 3];
        float const g0 = input.frames[0].rgb[i * 3 + 1];
        float const b0 = input.frames[0].rgb[i * 3 + 2];
        bool constant = true;
        float sumR = r0, sumG = g0, sumB = b0;
        for (std::size_t f = 1; f < frameCount; ++f) {
            float const rf = input.frames[f].rgb[i * 3];
            float const gf = input.frames[f].rgb[i * 3 + 1];
            float const bf = input.frames[f].rgb[i * 3 + 2];
            if (std::abs(rf - r0) > 14.f || std::abs(gf - g0) > 14.f || std::abs(bf - b0) > 14.f) {
                constant = false;
                break;
            }
            sumR += rf;
            sumG += gf;
            sumB += bf;
        }
        if (constant && (sumR + sumG + sumB) > 6.f) {
            float const invF = 1.f / static_cast<float>(frameCount);
            staticTarget.rgb[i * 3] = sumR * invF;
            staticTarget.rgb[i * 3 + 1] = sumG * invF;
            staticTarget.rgb[i * 3 + 2] = sumB * invF;
            staticTarget.weight[i] = input.frames[0].weight[i];
            ++staticPixels;
        } else {
            staticTarget.weight[i] = 2.5f;
        }
    }

    std::size_t const estTriggers = frameCount * 4 + 4;
    int const visualBudget = std::max(0, availableObjects - static_cast<int>(estTriggers));
    int const totalMaxGlows = visualBudget / glowCost;

    std::vector<int> uniqueOwner(frameCount, -1);
    std::vector<std::size_t> uniqueFrames;
    for (std::size_t f = 0; f < frameCount; ++f) {
        for (std::size_t uf : uniqueFrames) {
            if (blurvec::targetsNearlyEqual(input.frames[f], input.frames[uf])) {
                uniqueOwner[f] = static_cast<int>(uf);
                break;
            }
        }
        if (uniqueOwner[f] < 0) {
            uniqueOwner[f] = static_cast<int>(f);
            uniqueFrames.push_back(f);
        }
    }

    float const staticShare = staticPixels > 0
        ? std::clamp(
              static_cast<float>(staticPixels) /
                  static_cast<float>(staticPixels + (pixels - staticPixels) * uniqueFrames.size()),
              0.15f, 0.65f)
        : 0.f;
    int const staticGlowBudget = staticPixels > 0
        ? std::max(1, static_cast<int>(std::floor(totalMaxGlows * staticShare)))
        : 0;

    std::vector<blurvec::BlurGlow> staticGlows;
    std::vector<float> staticLight(pixels * 3, 0.f);
    if (staticGlowBudget > 0) {
        auto staticBasis = basis.vectors;
        blurvec::BlurSplatSolver staticSolver(
            input.width, input.height, staticTarget, lut,
            staticBasis, basis.mainCount, input.softBackdrop);
        staticGlows = staticSolver.solve(input.minGlowDiameter, staticGlowBudget, false);
        staticLight = staticSolver.light();
    }

    int const remainingGlows = std::max(0, totalMaxGlows - static_cast<int>(staticGlows.size()));
    int const perFrameGlows = uniqueFrames.empty()
        ? 0
        : std::max(1, remainingGlows / static_cast<int>(uniqueFrames.size()));

    std::vector<std::vector<blurvec::BlurGlow>> frameGlows(uniqueFrames.size());
    parallelFor(uniqueFrames.size(), [&](std::size_t idx) {
        std::size_t const f = uniqueFrames[idx];
        auto localBasis = basis.vectors;
        blurvec::BlurSplatSolver frameSolver(
            input.width, input.height, input.frames[f], lut,
            localBasis, basis.mainCount, input.softBackdrop);
        frameSolver.seedInitialLight(staticLight);
        frameGlows[idx] = frameSolver.solve(input.minGlowDiameter, perFrameGlows, false);
    });

    std::vector<bool> used(basis.vectors.size(), false);
    auto markUsed = [&](std::vector<blurvec::BlurGlow> const& list) {
        for (auto const& g : list) {
            if (g.alive && g.color >= 0 && static_cast<std::size_t>(g.color) < used.size()) {
                used[static_cast<std::size_t>(g.color)] = true;
            }
        }
    };
    markUsed(staticGlows);
    for (auto const& fg : frameGlows) markUsed(fg);

    std::vector<int> remap;
    blurvec::encodePaletteAndRemap(basis.vectors, used, out.palette, out.opacityScales, remap);
    blurvec::appendBlurPrimitives(out.staticObjects, std::move(staticGlows), remap, input.quarterGlow);

    for (std::size_t idx = 0; idx < uniqueFrames.size(); ++idx) {
        if (frameGlows[idx].empty()) continue;
        std::size_t const ownerFrame = uniqueFrames[idx];
        VisibilityTrack track;
        track.mask.assign((frameCount + 63) / 64, 0);
        for (std::size_t f = 0; f < frameCount; ++f) {
            if (uniqueOwner[f] == static_cast<int>(ownerFrame)) {
                track.mask[f / 64] |= std::uint64_t{1} << (f % 64);
            }
        }
        blurvec::appendBlurPrimitives(track.objects, std::move(frameGlows[idx]), remap, input.quarterGlow);
        if (!track.objects.empty()) out.tracks.push_back(std::move(track));
    }

    out.strategy = "quad+temporal";
    return out;
}

} // namespace paimon::gifimport
