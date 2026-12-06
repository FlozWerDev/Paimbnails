#pragma once

#include "../GifImportTypes.hpp"
#include "ColorSpace.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace paimon::gifimport {

struct VertXFrameSource {
    int delayMs = 100;
    // width * height * 4 RGBA bytes (post-background-masking; a == 0 means transparent).
    std::vector<std::uint8_t> rgba;
};

struct VertXBuildInput {
    int width = 0;
    int height = 0;
    std::vector<VertXFrameSource> frames;
    int maxColors = 24;
    int objectBudget = 5000;
    int alphaThreshold = 96;
    bool enable2DAdditive = true;   // from options.gradientWash
    bool seamlessBackdrop = true;   // from options.softBackdrop
    bool sharpEdges = false;        // true when options.sampling == SamplingMode::Pixel
    bool loop = true;
};

struct VertXBuildOutput {
    std::vector<Color> palette;
    std::vector<float> paletteOpacities;
    int transparentPaletteIndex = -1;
    std::vector<GradientVertex> vertices;
    std::vector<GradientPatch> patches;
    std::size_t gradientObjects = 0; // Exact emitted 2903 trigger count
    std::size_t anchorObjects = 0;   // Exact emitted anchor count (== vertices.size())
    std::size_t animSpawnTriggers = 0;
    std::string strategy;
};

namespace vertxvec {

struct RGBf {
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;
};

inline RGBf clampRgb(RGBf c) {
    return {
        std::clamp(c.r, 0.f, 255.f),
        std::clamp(c.g, 0.f, 255.f),
        std::clamp(c.b, 0.f, 255.f)
    };
}

inline float colorSqDist(RGBf a, RGBf b) {
    float const dr = a.r - b.r;
    float const dg = a.g - b.g;
    float const db = a.b - b.b;
    return dr * dr + dg * dg + db * db;
}

inline Color roundColor(RGBf c) {
    return {
        static_cast<std::uint8_t>(std::lround(std::clamp(c.r, 0.f, 255.f))),
        static_cast<std::uint8_t>(std::lround(std::clamp(c.g, 0.f, 255.f))),
        static_cast<std::uint8_t>(std::lround(std::clamp(c.b, 0.f, 255.f)))
    };
}

inline double orient2d(double ax, double ay, double bx, double by, double px, double py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

// Positive if p lies strictly inside circumcircle of CCW triangle (a, b, c).
inline bool inCircumcircle(
    double ax, double ay,
    double bx, double by,
    double cx, double cy,
    double px, double py
) {
    double const dax = ax - px;
    double const day = ay - py;
    double const dbx = bx - px;
    double const dby = by - py;
    double const dcx = cx - px;
    double const dcy = cy - py;

    double const da2 = dax * dax + day * day;
    double const db2 = dbx * dbx + dby * dby;
    double const dc2 = dcx * dcx + dcy * dcy;

    double const det =
        dax * (dby * dc2 - db2 * dcy) -
        day * (dbx * dc2 - db2 * dcx) +
        da2 * (dbx * dcy - dby * dcx);
    // orient2d uses (bx-ax)*(cy-ay)-(by-ay)*(cx-ax); positive in screen-down coords
    // corresponds to CW in standard math coords, so sign flips with orient2d(a,b,c).
    double const ori = orient2d(ax, ay, bx, by, cx, cy);
    return ori > 0.0 ? (det > 1e-8) : (det < -1e-8);
}

inline float triMinAltitude(
    float ax, float ay,
    float bx, float by,
    float cx, float cy
) {
    float const area2 = std::abs(static_cast<float>(orient2d(ax, ay, bx, by, cx, cy)));
    float const l0 = std::hypot(bx - ax, by - ay);
    float const l1 = std::hypot(cx - bx, cy - by);
    float const l2 = std::hypot(ax - cx, ay - cy);
    float const maxLen = std::max({l0, l1, l2, 1e-4f});
    return area2 / maxLen;
}

// Solve 1D linear ramp C(s) = a + b * s, s in [0, 1], then evaluate exact SSE.
inline void fit1DRamp(
    double n,
    double sumS,
    double sumSS,
    std::array<double, 3> const& sumC,
    std::array<double, 3> const& sumSC,
    std::array<double, 3> const& sumCC,
    RGBf& outS0,
    RGBf& outS1,
    double& outSse
) {
    if (n <= 0.5) {
        outS0 = outS1 = {};
        outSse = 0.0;
        return;
    }
    double const meanS = sumS / n;
    double const varS = sumSS - n * meanS * meanS;
    std::array<double, 3> a{};
    std::array<double, 3> b{};
    for (int k = 0; k < 3; ++k) {
        double const meanC = sumC[k] / n;
        if (varS > 1e-8) {
            double const covSC = sumSC[k] - meanS * sumC[k];
            b[k] = covSC / varS;
            a[k] = meanC - b[k] * meanS;
        } else {
            b[k] = 0.0;
            a[k] = meanC;
        }
        double const e0 = a[k];
        double const e1 = a[k] + b[k];
        if (e0 < 0.0 || e0 > 255.0 || e1 < 0.0 || e1 > 255.0) {
            double const cMid = std::clamp(a[k] + 0.5 * b[k], 0.0, 255.0);
            double scale = 1.0;
            double const d0 = e0 - cMid;
            double const d1 = e1 - cMid;
            if (cMid + d0 < 0.0 && d0 < -1e-6) scale = std::min(scale, -cMid / d0);
            if (cMid + d0 > 255.0 && d0 > 1e-6) scale = std::min(scale, (255.0 - cMid) / d0);
            if (cMid + d1 < 0.0 && d1 < -1e-6) scale = std::min(scale, -cMid / d1);
            if (cMid + d1 > 255.0 && d1 > 1e-6) scale = std::min(scale, (255.0 - cMid) / d1);
            scale = std::clamp(scale, 0.0, 1.0);
            double const n0 = cMid + d0 * scale;
            double const n1 = cMid + d1 * scale;
            a[k] = n0;
            b[k] = n1 - n0;
        }
    }
    double sse = 0.0;
    for (int k = 0; k < 3; ++k) {
        double const err = sumCC[k]
            - 2.0 * a[k] * sumC[k]
            - 2.0 * b[k] * sumSC[k]
            + n * a[k] * a[k]
            + 2.0 * a[k] * b[k] * sumS
            + b[k] * b[k] * sumSS;
        sse += std::max(0.0, err);
    }
    outS0 = clampRgb({static_cast<float>(a[0]), static_cast<float>(a[1]), static_cast<float>(a[2])});
    outS1 = clampRgb({static_cast<float>(a[0] + b[0]), static_cast<float>(a[1] + b[1]), static_cast<float>(a[2] + b[2])});
    outSse = sse;
}

struct TriFit {
    bool active = false;
    int opaqueCount = 0;
    int totalCount = 0;
    int apexChoice = 0; // 0, 1, or 2
    RGBf apexColor{};   // topColor (at apex)
    RGBf edgeColor{};   // bottomColor (along opposite edge)
    double sse = 0.0;
    float worstX = 0.f;
    float worstY = 0.f;
    double maxPixErr = 0.0;
    bool hasWorst = false;
};

inline TriFit evaluateTri1D(
    std::array<GradientVertex, 3> const& pts,
    std::vector<std::uint8_t> const& rgba,
    int imgW,
    int imgH,
    int alphaThreshold,
    int strideHint = 1,
    bool computeWorst = true,
    bool allowCompactBorder = false
) {
    TriFit out;
    float ax = pts[0].x, ay = pts[0].y;
    float bx = pts[1].x, by = pts[1].y;
    float cx = pts[2].x, cy = pts[2].y;
    double const area2 = orient2d(ax, ay, bx, by, cx, cy);
    if (std::abs(area2) < 1e-4) return out;
    double const invArea2 = 1.0 / area2;

    int const xMin = std::max(0, static_cast<int>(std::floor(std::min({ax, bx, cx}))));
    int const xMax = std::min(imgW - 1, static_cast<int>(std::ceil(std::max({ax, bx, cx}))));
    int const yMin = std::max(0, static_cast<int>(std::floor(std::min({ay, by, cy}))));
    int const yMax = std::min(imgH - 1, static_cast<int>(std::ceil(std::max({ay, by, cy}))));
    if (xMin > xMax || yMin > yMax) return out;

    int const step = (strideHint > 1 && (xMax - xMin + 1) * (yMax - yMin + 1) > 900) ? strideHint : 1;
    double const weight = static_cast<double>(step) * static_cast<double>(step);

    if (computeWorst) {
        struct Sample {
            float w0, w1, w2;
            float r, g, b;
            float px, py;
        };
        std::vector<Sample> samples;
        samples.reserve(static_cast<std::size_t>(((xMax - xMin + 1) / step + 1) * ((yMax - yMin + 1) / step + 1)));

        int transCount = 0;
        double transSumX = 0.0, transSumY = 0.0;
        double opqSumX = 0.0, opqSumY = 0.0;

        for (int y = yMin; y <= yMax; y += step) {
            double const py = static_cast<double>(y) + 0.5;
            for (int x = xMin; x <= xMax; x += step) {
                double const px = static_cast<double>(x) + 0.5;
                double const w0 = orient2d(bx, by, cx, cy, px, py) * invArea2;
                double const w1 = orient2d(cx, cy, ax, ay, px, py) * invArea2;
                double const w2 = 1.0 - w0 - w1;
                if (w0 < -1e-4 || w1 < -1e-4 || w2 < -1e-4) continue;
                ++out.totalCount;
                std::size_t const idx = (static_cast<std::size_t>(y) * imgW + x) * 4;
                if (rgba[idx + 3] < alphaThreshold) {
                    ++transCount;
                    transSumX += px;
                    transSumY += py;
                    continue;
                }
                ++out.opaqueCount;
                opqSumX += px;
                opqSumY += py;
                samples.push_back({
                    static_cast<float>(std::clamp(w0, 0.0, 1.0)),
                    static_cast<float>(std::clamp(w1, 0.0, 1.0)),
                    static_cast<float>(std::clamp(w2, 0.0, 1.0)),
                    static_cast<float>(rgba[idx]),
                    static_cast<float>(rgba[idx + 1]),
                    static_cast<float>(rgba[idx + 2]),
                    static_cast<float>(px),
                    static_cast<float>(py)
                });
            }
        }

        if (out.totalCount == 0 || samples.empty()) {
            out.active = false;
            return out;
        }

        double const opqRatio = static_cast<double>(out.opaqueCount) / static_cast<double>(out.totalCount);
        if (opqRatio < 0.25) {
            int const cxPx = std::clamp(static_cast<int>(std::floor((ax + bx + cx) / 3.f)), 0, imgW - 1);
            int const cyPx = std::clamp(static_cast<int>(std::floor((ay + by + cy) / 3.f)), 0, imgH - 1);
            if (rgba[(static_cast<std::size_t>(cyPx) * imgW + cxPx) * 4 + 3] < alphaThreshold) {
                if (out.opaqueCount >= 2) {
                    out.worstX = static_cast<float>(opqSumX / out.opaqueCount);
                    out.worstY = static_cast<float>(opqSumY / out.opaqueCount);
                    out.hasWorst = true;
                    out.sse = static_cast<double>(out.opaqueCount) * weight * 12000.0;
                }
                out.active = false;
                return out;
            }
        }
        out.active = true;

        double const n = static_cast<double>(samples.size());
        std::array<double, 3> sumC{0.0, 0.0, 0.0};
        std::array<double, 3> sumCC{0.0, 0.0, 0.0};
        std::array<double, 3> sumS{0.0, 0.0, 0.0};
        std::array<double, 3> sumSS{0.0, 0.0, 0.0};
        std::array<std::array<double, 3>, 3> sumSC{};

        for (auto const& s : samples) {
            float const ws[3] = {s.w0, s.w1, s.w2};
            float const cs[3] = {s.r, s.g, s.b};
            for (int k = 0; k < 3; ++k) {
                sumC[k] += cs[k];
                sumCC[k] += static_cast<double>(cs[k]) * cs[k];
                double const t = ws[k];
                sumS[k] += t;
                sumSS[k] += t * t;
                sumSC[k][0] += t * s.r;
                sumSC[k][1] += t * s.g;
                sumSC[k][2] += t * s.b;
            }
        }

        double bestSse = std::numeric_limits<double>::max();
        for (int apex = 0; apex < 3; ++apex) {
            RGBf edgeC{}, apexC{};
            double sse = 0.0;
            fit1DRamp(n, sumS[apex], sumSS[apex], sumC, sumSC[apex], sumCC, edgeC, apexC, sse);
            if (sse < bestSse) {
                bestSse = sse;
                out.apexChoice = apex;
                out.apexColor = apexC;
                out.edgeColor = edgeC;
                out.sse = sse * weight;
            }
        }

        if (opqRatio > 0.15 && opqRatio < 0.85 && transCount > 0) {
            out.worstX = static_cast<float>(0.5 * (opqSumX / out.opaqueCount + transSumX / transCount));
            out.worstY = static_cast<float>(0.5 * (opqSumY / out.opaqueCount + transSumY / transCount));
            out.hasWorst = true;
            out.sse += static_cast<double>(transCount) * weight * 3600.0;
            out.maxPixErr = 3600.0;
        } else {
            double wxSum = 0.0, wySum = 0.0, wTotal = 0.0;
            double maxE = 0.0;
            for (auto const& s : samples) {
                float const t = out.apexChoice == 0 ? s.w0 : (out.apexChoice == 1 ? s.w1 : s.w2);
                float const pr = out.apexColor.r * t + out.edgeColor.r * (1.f - t);
                float const pg = out.apexColor.g * t + out.edgeColor.g * (1.f - t);
                float const pb = out.apexColor.b * t + out.edgeColor.b * (1.f - t);
                double const e = (pr - s.r) * (pr - s.r) + (pg - s.g) * (pg - s.g) + (pb - s.b) * (pb - s.b);
                if (e > maxE) maxE = e;
                double const w = e * e;
                wxSum += s.px * w;
                wySum += s.py * w;
                wTotal += w;
            }
            if (wTotal > 1e-6) {
                out.worstX = static_cast<float>(wxSum / wTotal);
                out.worstY = static_cast<float>(wySum / wTotal);
                out.hasWorst = true;
            } else {
                out.worstX = (ax + bx + cx) / 3.f;
                out.worstY = (ay + by + cy) / 3.f;
                out.hasWorst = true;
            }
            out.maxPixErr = maxE;
        }
        return out;
    }

    // Zero-allocation stack path when computeWorst == false.
    std::array<double, 3> sumC{0.0, 0.0, 0.0};
    std::array<double, 3> sumCC{0.0, 0.0, 0.0};
    std::array<double, 3> sumS{0.0, 0.0, 0.0};
    std::array<double, 3> sumSS{0.0, 0.0, 0.0};
    std::array<std::array<double, 3>, 3> sumSC{};

    for (int y = yMin; y <= yMax; y += step) {
        double const py = static_cast<double>(y) + 0.5;
        for (int x = xMin; x <= xMax; x += step) {
            double const px = static_cast<double>(x) + 0.5;
            double const w0 = orient2d(bx, by, cx, cy, px, py) * invArea2;
            double const w1 = orient2d(cx, cy, ax, ay, px, py) * invArea2;
            double const w2 = 1.0 - w0 - w1;
            if (w0 < -1e-4 || w1 < -1e-4 || w2 < -1e-4) continue;
            ++out.totalCount;
            std::size_t const idx = (static_cast<std::size_t>(y) * imgW + x) * 4;
            if (rgba[idx + 3] < alphaThreshold) continue;
            ++out.opaqueCount;

            double const ws[3] = {
                std::clamp(w0, 0.0, 1.0),
                std::clamp(w1, 0.0, 1.0),
                std::clamp(w2, 0.0, 1.0)
            };
            double const r = static_cast<double>(rgba[idx]);
            double const g = static_cast<double>(rgba[idx + 1]);
            double const b = static_cast<double>(rgba[idx + 2]);
            sumC[0] += r; sumC[1] += g; sumC[2] += b;
            sumCC[0] += r * r; sumCC[1] += g * g; sumCC[2] += b * b;
            for (int k = 0; k < 3; ++k) {
                double const t = ws[k];
                sumS[k] += t;
                sumSS[k] += t * t;
                sumSC[k][0] += t * r;
                sumSC[k][1] += t * g;
                sumSC[k][2] += t * b;
            }
        }
    }

    if (out.totalCount == 0 || out.opaqueCount == 0) {
        out.active = false;
        return out;
    }

    double const opqRatio = static_cast<double>(out.opaqueCount) / static_cast<double>(out.totalCount);
    bool const compactOk = allowCompactBorder && out.totalCount <= 20 &&
        out.opaqueCount >= 3 && out.opaqueCount * 100 >= out.totalCount * 18;
    if (opqRatio < 0.25 && !compactOk) {
        int const cxPx = std::clamp(static_cast<int>(std::floor((ax + bx + cx) / 3.f)), 0, imgW - 1);
        int const cyPx = std::clamp(static_cast<int>(std::floor((ay + by + cy) / 3.f)), 0, imgH - 1);
        if (rgba[(static_cast<std::size_t>(cyPx) * imgW + cxPx) * 4 + 3] < alphaThreshold) {
            out.active = false;
            return out;
        }
    }
    out.active = true;

    double const n = static_cast<double>(out.opaqueCount);
    double bestSse = std::numeric_limits<double>::max();
    for (int apex = 0; apex < 3; ++apex) {
        RGBf edgeC{}, apexC{};
        double sse = 0.0;
        fit1DRamp(n, sumS[apex], sumSS[apex], sumC, sumSC[apex], sumCC, edgeC, apexC, sse);
        if (sse < bestSse) {
            bestSse = sse;
            out.apexChoice = apex;
            out.apexColor = apexC;
            out.edgeColor = edgeC;
            out.sse = sse * weight;
        }
    }
    return out;
}

// Compute strip ramp t at pixel (px, py) for quad (BL, BR, TL, TR) split into (BL, BR, TL) and (BR, TR, TL).
inline bool evalQuadStripT(
    GradientVertex const& vBL,
    GradientVertex const& vBR,
    GradientVertex const& vTL,
    GradientVertex const& vTR,
    double px, double py,
    float& outT
) {
    double const a1 = orient2d(vBL.x, vBL.y, vBR.x, vBR.y, vTL.x, vTL.y);
    if (std::abs(a1) >= 1e-4) {
        double const inv = 1.0 / a1;
        double const w0 = orient2d(vBR.x, vBR.y, vTL.x, vTL.y, px, py) * inv;
        double const w1 = orient2d(vTL.x, vTL.y, vBL.x, vBL.y, px, py) * inv;
        double const w2 = 1.0 - w0 - w1;
        if (w0 >= -1e-4 && w1 >= -1e-4 && w2 >= -1e-4) {
            outT = static_cast<float>(std::clamp(w2, 0.0, 1.0));
            return true;
        }
    }
    double const a2 = orient2d(vBR.x, vBR.y, vTR.x, vTR.y, vTL.x, vTL.y);
    if (std::abs(a2) >= 1e-4) {
        double const inv = 1.0 / a2;
        double const w0 = orient2d(vTR.x, vTR.y, vTL.x, vTL.y, px, py) * inv;
        double const w1 = orient2d(vTL.x, vTL.y, vBR.x, vBR.y, px, py) * inv;
        double const w2 = 1.0 - w0 - w1;
        if (w0 >= -1e-4 && w1 >= -1e-4 && w2 >= -1e-4) {
            outT = static_cast<float>(std::clamp(w1 + w2, 0.0, 1.0));
            return true;
        }
    }
    return false;
}

// Evaluate 1D strip gradient over strictly convex quad with cyclic vertices (p0, p1, p2, p3).
// Orientation 0: tl=p0, tr=p1 (top), bl=p3, br=p2 (bottom).
// Orientation 1: tl=p1, tr=p2 (top), bl=p0, br=p3 (bottom).
struct QuadFit {
    bool valid = false;
    int orientation = 0; // 0 or 1
    RGBf topColor{};
    RGBf bottomColor{};
    double sse = 0.0;
    int opaqueCount = 0;
    int totalCount = 0;
};

inline QuadFit evaluateQuad1D(
    std::array<GradientVertex, 4> const& q,
    std::vector<std::uint8_t> const& rgba,
    int imgW,
    int imgH,
    int alphaThreshold,
    float minOpqRatio = 0.25f
) {
    QuadFit out;
    int const xMin = std::max(0, static_cast<int>(std::floor(std::min({q[0].x, q[1].x, q[2].x, q[3].x}))));
    int const xMax = std::min(imgW - 1, static_cast<int>(std::ceil(std::max({q[0].x, q[1].x, q[2].x, q[3].x}))));
    int const yMin = std::max(0, static_cast<int>(std::floor(std::min({q[0].y, q[1].y, q[2].y, q[3].y}))));
    int const yMax = std::min(imgH - 1, static_cast<int>(std::ceil(std::max({q[0].y, q[1].y, q[2].y, q[3].y}))));
    if (xMin > xMax || yMin > yMax) return out;

    std::array<double, 3> sumC{0.0, 0.0, 0.0}, sumCC{0.0, 0.0, 0.0};
    double sumS0 = 0.0, sumSS0 = 0.0, sumS1 = 0.0, sumSS1 = 0.0;
    std::array<double, 3> sumSC0{0.0, 0.0, 0.0}, sumSC1{0.0, 0.0, 0.0};

    for (int y = yMin; y <= yMax; ++y) {
        double const py = static_cast<double>(y) + 0.5;
        for (int x = xMin; x <= xMax; ++x) {
            double const px = static_cast<double>(x) + 0.5;
            float t0 = 0.f, t1 = 0.f;
            bool const in0 = evalQuadStripT(q[3], q[2], q[0], q[1], px, py, t0);
            bool const in1 = evalQuadStripT(q[0], q[3], q[1], q[2], px, py, t1);
            if (!in0 && !in1) continue;
            ++out.totalCount;
            std::size_t const idx = (static_cast<std::size_t>(y) * imgW + x) * 4;
            if (rgba[idx + 3] < alphaThreshold) continue;
            ++out.opaqueCount;
            double const r = static_cast<double>(rgba[idx]);
            double const g = static_cast<double>(rgba[idx + 1]);
            double const b = static_cast<double>(rgba[idx + 2]);
            sumC[0] += r; sumC[1] += g; sumC[2] += b;
            sumCC[0] += r * r; sumCC[1] += g * g; sumCC[2] += b * b;
            sumS0 += t0; sumSS0 += static_cast<double>(t0) * t0;
            sumS1 += t1; sumSS1 += static_cast<double>(t1) * t1;
            sumSC0[0] += t0 * r; sumSC0[1] += t0 * g; sumSC0[2] += t0 * b;
            sumSC1[0] += t1 * r; sumSC1[1] += t1 * g; sumSC1[2] += t1 * b;
        }
    }
    if (out.opaqueCount == 0) return out;
    if (static_cast<double>(out.opaqueCount) / std::max(1, out.totalCount) < static_cast<double>(minOpqRatio)) return out;

    out.valid = true;
    double const n = static_cast<double>(out.opaqueCount);

    RGBf b0{}, t0c{}, b1{}, t1c{};
    double sse0 = 0.0, sse1 = 0.0;
    fit1DRamp(n, sumS0, sumSS0, sumC, sumSC0, sumCC, b0, t0c, sse0);
    fit1DRamp(n, sumS1, sumSS1, sumC, sumSC1, sumCC, b1, t1c, sse1);
    if (sse1 + 1e-3 < sse0) {
        out.orientation = 1;
        out.topColor = t1c;
        out.bottomColor = b1;
        out.sse = sse1;
    } else {
        out.orientation = 0;
        out.topColor = t0c;
        out.bottomColor = b0;
        out.sse = sse0;
    }
    return out;
}

// Solve weighted 1D ramp min_{bot,top} sum_i (w_{i,k} * (bot_k * (1 - t_i) + top_k * t_i) - c_{i,k})^2.
struct WeightedRampSample {
    float t;
    std::array<float, 3> w;
    std::array<float, 3> c;
};

inline void fitWeighted1DRamp(
    std::vector<WeightedRampSample> const& samples,
    RGBf& outBot,
    RGBf& outTop
) {
    double m00[3]{}, m01[3]{}, m11[3]{}, r0[3]{}, r1[3]{};
    for (auto const& s : samples) {
        double const a = 1.0 - s.t;
        double const b = s.t;
        for (int k = 0; k < 3; ++k) {
            double const wk = s.w[k];
            double const u0 = wk * a;
            double const u1 = wk * b;
            m00[k] += u0 * u0;
            m01[k] += u0 * u1;
            m11[k] += u1 * u1;
            r0[k] += u0 * s.c[k];
            r1[k] += u1 * s.c[k];
        }
    }
    double bot[3]{}, top[3]{};
    for (int k = 0; k < 3; ++k) {
        double const det = m00[k] * m11[k] - m01[k] * m01[k];
        if (det > 1e-7) {
            bot[k] = std::clamp((r0[k] * m11[k] - m01[k] * r1[k]) / det, 0.0, 255.0);
            top[k] = std::clamp((m00[k] * r1[k] - r0[k] * m01[k]) / det, 0.0, 255.0);
        } else {
            double const den = m00[k] + 2.0 * m01[k] + m11[k];
            double const v = den > 1e-7 ? std::clamp((r0[k] + r1[k]) / den, 0.0, 255.0) : 128.0;
            bot[k] = v;
            top[k] = v;
        }
    }
    outBot = {static_cast<float>(bot[0]), static_cast<float>(bot[1]), static_cast<float>(bot[2])};
    outTop = {static_cast<float>(top[0]), static_cast<float>(top[1]), static_cast<float>(top[2])};
}

// Fit 2D Normal + Secondary (Additive or Multiply) on a convex quad (p0, p1, p2, p3).
struct Quad2DFit {
    bool valid = false;
    int normOrient = 0;
    int addOrient = 1;
    GradientBlendMode secondBlend = GradientBlendMode::Additive;
    RGBf normTop{}, normBot{};
    RGBf addTop{}, addBot{};
    double sse = 0.0;
};

inline Quad2DFit evaluateQuad2D(
    std::array<GradientVertex, 4> const& q,
    std::vector<std::uint8_t> const& rgba,
    int imgW,
    int imgH,
    int alphaThreshold
) {
    Quad2DFit out;
    int const xMin = std::max(0, static_cast<int>(std::floor(std::min({q[0].x, q[1].x, q[2].x, q[3].x}))));
    int const xMax = std::min(imgW - 1, static_cast<int>(std::ceil(std::max({q[0].x, q[1].x, q[2].x, q[3].x}))));
    int const yMin = std::max(0, static_cast<int>(std::floor(std::min({q[0].y, q[1].y, q[2].y, q[3].y}))));
    int const yMax = std::min(imgH - 1, static_cast<int>(std::ceil(std::max({q[0].y, q[1].y, q[2].y, q[3].y}))));
    if (xMin > xMax || yMin > yMax) return out;

    double n = 0.0, sumT0 = 0.0, sumT1 = 0.0, sum00 = 0.0, sum01 = 0.0, sum11 = 0.0;
    std::array<double, 3> sumC{0.0, 0.0, 0.0}, sumC0{0.0, 0.0, 0.0}, sumC1{0.0, 0.0, 0.0};
    struct S { float t0, t1, r, g, b; };
    std::vector<S> samples;
    samples.reserve(static_cast<std::size_t>((xMax - xMin + 1) * (yMax - yMin + 1)));

    for (int y = yMin; y <= yMax; ++y) {
        double const py = static_cast<double>(y) + 0.5;
        for (int x = xMin; x <= xMax; ++x) {
            double const px = static_cast<double>(x) + 0.5;
            float t0 = 0.f, t1 = 0.f;
            if (!evalQuadStripT(q[3], q[2], q[0], q[1], px, py, t0) ||
                !evalQuadStripT(q[0], q[3], q[1], q[2], px, py, t1)) {
                continue;
            }
            std::size_t const idx = (static_cast<std::size_t>(y) * imgW + x) * 4;
            if (rgba[idx + 3] < alphaThreshold) continue;
            float const r = static_cast<float>(rgba[idx]);
            float const g = static_cast<float>(rgba[idx + 1]);
            float const b = static_cast<float>(rgba[idx + 2]);
            samples.push_back({t0, t1, r, g, b});
            n += 1.0;
            sumT0 += t0; sumT1 += t1;
            sum00 += static_cast<double>(t0) * t0;
            sum01 += static_cast<double>(t0) * t1;
            sum11 += static_cast<double>(t1) * t1;
            sumC[0] += r; sumC[1] += g; sumC[2] += b;
            sumC0[0] += t0 * r; sumC0[1] += t0 * g; sumC0[2] += t0 * b;
            sumC1[0] += t1 * r; sumC1[1] += t1 * g; sumC1[2] += t1 * b;
        }
    }
    if (n < 8.0) return out;

    auto tryOrient = [&](int nOri, int aOri, double sN, double sA, double sNN, double sAA,
                         std::array<double, 3> const& sCN, std::array<double, 3> const& sCA) {
        Quad2DFit cand;
        cand.normOrient = nOri;
        cand.addOrient = aOri;
        cand.secondBlend = GradientBlendMode::Additive;
        double const m[3][3] = {
            {n, sN, sA},
            {sN, sNN, sum01},
            {sA, sum01, sAA}
        };
        double const det =
            m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
            m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
            m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        if (std::abs(det) < 1e-7) return cand;
        double const invDet = 1.0 / det;

        auto solve3 = [&](std::array<double, 3> const& rhs) {
            double const d0 =
                rhs[0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                m[0][1] * (rhs[1] * m[2][2] - m[1][2] * rhs[2]) +
                m[0][2] * (rhs[1] * m[2][1] - m[1][1] * rhs[2]);
            double const d1 =
                m[0][0] * (rhs[1] * m[2][2] - m[1][2] * rhs[2]) -
                rhs[0] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                m[0][2] * (m[1][0] * rhs[2] - rhs[1] * m[2][0]);
            double const d2 =
                m[0][0] * (m[1][1] * rhs[2] - rhs[1] * m[2][1]) -
                m[0][1] * (m[1][0] * rhs[2] - rhs[1] * m[2][0]) +
                rhs[0] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
            return std::array<double, 3>{d0 * invDet, d1 * invDet, d2 * invDet};
        };

        for (int k = 0; k < 3; ++k) {
            auto sol = solve3({sumC[k], sCN[k], sCA[k]});
            double const c0 = sol[0];
            double const g0 = sol[1];
            double const g1 = sol[2];
            double const p = std::max(0.0, -g1);
            double const qv = std::max(0.0, g1);
            double const a = std::clamp(c0 - p, 0.0, 255.0);
            double const b = std::clamp(c0 - p + g0, 0.0, 255.0);
            double const maxAdd = std::max(0.0, 255.0 - std::max(a, b));
            double const cp = std::min(p, maxAdd);
            double const cq = std::min(qv, maxAdd);
            if (k == 0) {
                cand.normBot.r = static_cast<float>(a); cand.normTop.r = static_cast<float>(b);
                cand.addBot.r = static_cast<float>(cp); cand.addTop.r = static_cast<float>(cq);
            } else if (k == 1) {
                cand.normBot.g = static_cast<float>(a); cand.normTop.g = static_cast<float>(b);
                cand.addBot.g = static_cast<float>(cp); cand.addTop.g = static_cast<float>(cq);
            } else {
                cand.normBot.b = static_cast<float>(a); cand.normTop.b = static_cast<float>(b);
                cand.addBot.b = static_cast<float>(cp); cand.addTop.b = static_cast<float>(cq);
            }
        }

        double sse = 0.0;
        for (auto const& s : samples) {
            float const tn = nOri == 0 ? s.t0 : s.t1;
            float const ta = aOri == 1 ? s.t1 : s.t0;
            float const pr = std::min(255.f,
                cand.normBot.r * (1.f - tn) + cand.normTop.r * tn +
                cand.addBot.r * (1.f - ta) + cand.addTop.r * ta);
            float const pg = std::min(255.f,
                cand.normBot.g * (1.f - tn) + cand.normTop.g * tn +
                cand.addBot.g * (1.f - ta) + cand.addTop.g * ta);
            float const pb = std::min(255.f,
                cand.normBot.b * (1.f - tn) + cand.normTop.b * tn +
                cand.addBot.b * (1.f - ta) + cand.addTop.b * ta);
            sse += (pr - s.r) * (pr - s.r) + (pg - s.g) * (pg - s.g) + (pb - s.b) * (pb - s.b);
        }
        float const maxAdd = std::max({
            cand.addTop.r, cand.addTop.g, cand.addTop.b,
            cand.addBot.r, cand.addBot.g, cand.addBot.b});
        if (maxAdd < 6.f) return cand;
        cand.valid = true;
        cand.sse = sse;
        return cand;
    };

    Quad2DFit const f01 = tryOrient(0, 1, sumT0, sumT1, sum00, sum11, sumC0, sumC1);
    Quad2DFit const f10 = tryOrient(1, 0, sumT1, sumT0, sum11, sum00, sumC1, sumC0);
    if (f01.valid && (!f10.valid || f01.sse <= f10.sse)) return f01;
    if (f10.valid) return f10;
    return out;
}

inline Quad2DFit evaluateQuad2DMultiply(
    std::array<GradientVertex, 4> const& q,
    std::vector<std::uint8_t> const& rgba,
    int imgW,
    int imgH,
    int alphaThreshold
) {
    Quad2DFit out;
    int const xMin = std::max(0, static_cast<int>(std::floor(std::min({q[0].x, q[1].x, q[2].x, q[3].x}))));
    int const xMax = std::min(imgW - 1, static_cast<int>(std::ceil(std::max({q[0].x, q[1].x, q[2].x, q[3].x}))));
    int const yMin = std::max(0, static_cast<int>(std::floor(std::min({q[0].y, q[1].y, q[2].y, q[3].y}))));
    int const yMax = std::min(imgH - 1, static_cast<int>(std::ceil(std::max({q[0].y, q[1].y, q[2].y, q[3].y}))));
    if (xMin > xMax || yMin > yMax) return out;

    struct S { float t0, t1, r, g, b; };
    std::vector<S> samples;
    samples.reserve(static_cast<std::size_t>((xMax - xMin + 1) * (yMax - yMin + 1)));

    std::array<double, 3> sumC{0.0, 0.0, 0.0}, sumCC{0.0, 0.0, 0.0};
    double sumS0 = 0.0, sumSS0 = 0.0, sumS1 = 0.0, sumSS1 = 0.0;
    std::array<double, 3> sumSC0{0.0, 0.0, 0.0}, sumSC1{0.0, 0.0, 0.0};

    for (int y = yMin; y <= yMax; ++y) {
        double const py = static_cast<double>(y) + 0.5;
        for (int x = xMin; x <= xMax; ++x) {
            double const px = static_cast<double>(x) + 0.5;
            float t0 = 0.f, t1 = 0.f;
            if (!evalQuadStripT(q[3], q[2], q[0], q[1], px, py, t0) ||
                !evalQuadStripT(q[0], q[3], q[1], q[2], px, py, t1)) {
                continue;
            }
            std::size_t const idx = (static_cast<std::size_t>(y) * imgW + x) * 4;
            if (rgba[idx + 3] < alphaThreshold) continue;
            float const r = static_cast<float>(rgba[idx]);
            float const g = static_cast<float>(rgba[idx + 1]);
            float const b = static_cast<float>(rgba[idx + 2]);
            samples.push_back({t0, t1, r, g, b});
            sumC[0] += r; sumC[1] += g; sumC[2] += b;
            sumCC[0] += r * r; sumCC[1] += g * g; sumCC[2] += b * b;
            sumS0 += t0; sumSS0 += static_cast<double>(t0) * t0;
            sumS1 += t1; sumSS1 += static_cast<double>(t1) * t1;
            sumSC0[0] += t0 * r; sumSC0[1] += t0 * g; sumSC0[2] += t0 * b;
            sumSC1[0] += t1 * r; sumSC1[1] += t1 * g; sumSC1[2] += t1 * b;
        }
    }
    if (samples.size() < 8) return out;

    double const n = static_cast<double>(samples.size());
    std::vector<WeightedRampSample> ws(samples.size());

    auto tryOrient = [&](int nOri, int mOri, double sN, double sNN, std::array<double, 3> const& sCN) {
        Quad2DFit cand;
        cand.normOrient = nOri;
        cand.addOrient = mOri;
        cand.secondBlend = GradientBlendMode::Multiply;

        RGBf nBot{}, nTop{};
        double initSse = 0.0;
        fit1DRamp(n, sN, sNN, sumC, sCN, sumCC, nBot, nTop, initSse);
        nBot = {std::max(16.f, nBot.r), std::max(16.f, nBot.g), std::max(16.f, nBot.b)};
        nTop = {std::max(16.f, nTop.r), std::max(16.f, nTop.g), std::max(16.f, nTop.b)};
        RGBf mBot{255.f, 255.f, 255.f}, mTop{255.f, 255.f, 255.f};

        for (int it = 0; it < 3; ++it) {
            for (std::size_t i = 0; i < samples.size(); ++i) {
                float const tn = nOri == 0 ? samples[i].t0 : samples[i].t1;
                float const tm = mOri == 1 ? samples[i].t1 : samples[i].t0;
                ws[i].t = tm;
                ws[i].w = {
                    std::max(1.f / 255.f, (nBot.r * (1.f - tn) + nTop.r * tn) / 255.f),
                    std::max(1.f / 255.f, (nBot.g * (1.f - tn) + nTop.g * tn) / 255.f),
                    std::max(1.f / 255.f, (nBot.b * (1.f - tn) + nTop.b * tn) / 255.f)
                };
                ws[i].c = {samples[i].r, samples[i].g, samples[i].b};
            }
            fitWeighted1DRamp(ws, mBot, mTop);

            for (std::size_t i = 0; i < samples.size(); ++i) {
                float const tn = nOri == 0 ? samples[i].t0 : samples[i].t1;
                float const tm = mOri == 1 ? samples[i].t1 : samples[i].t0;
                ws[i].t = tn;
                ws[i].w = {
                    std::max(1.f / 255.f, (mBot.r * (1.f - tm) + mTop.r * tm) / 255.f),
                    std::max(1.f / 255.f, (mBot.g * (1.f - tm) + mTop.g * tm) / 255.f),
                    std::max(1.f / 255.f, (mBot.b * (1.f - tm) + mTop.b * tm) / 255.f)
                };
            }
            fitWeighted1DRamp(ws, nBot, nTop);
        }

        float const minMul = std::min({mBot.r, mBot.g, mBot.b, mTop.r, mTop.g, mTop.b});
        if (minMul > 245.f) return cand;

        double sse = 0.0;
        for (auto const& s : samples) {
            float const tn = nOri == 0 ? s.t0 : s.t1;
            float const tm = mOri == 1 ? s.t1 : s.t0;
            float const nr = nBot.r * (1.f - tn) + nTop.r * tn;
            float const ng = nBot.g * (1.f - tn) + nTop.g * tn;
            float const nb = nBot.b * (1.f - tn) + nTop.b * tn;
            float const mr = (mBot.r * (1.f - tm) + mTop.r * tm) / 255.f;
            float const mg = (mBot.g * (1.f - tm) + mTop.g * tm) / 255.f;
            float const mb = (mBot.b * (1.f - tm) + mTop.b * tm) / 255.f;
            float const pr = std::clamp(nr * mr, 0.f, 255.f);
            float const pg = std::clamp(ng * mg, 0.f, 255.f);
            float const pb = std::clamp(nb * mb, 0.f, 255.f);
            sse += (pr - s.r) * (pr - s.r) + (pg - s.g) * (pg - s.g) + (pb - s.b) * (pb - s.b);
        }
        cand.valid = true;
        cand.normTop = nTop;
        cand.normBot = nBot;
        cand.addTop = mTop;
        cand.addBot = mBot;
        cand.sse = sse;
        return cand;
    };

    Quad2DFit const f01 = tryOrient(0, 1, sumS0, sumSS0, sumSC0);
    Quad2DFit const f10 = tryOrient(1, 0, sumS1, sumSS1, sumSC1);
    if (f01.valid && (!f10.valid || f01.sse <= f10.sse)) return f01;
    if (f10.valid) return f10;
    return out;
}

// Fit 3-corner Gouraud decomposition on triangle (v0, v1, v2):
// Normal (B3): apex A -> opposite edge BC; Secondary (B2): Additive or Multiply from apex B -> edge AC.
struct TriGouraudFit {
    bool valid = false;
    int apexNorm = 0;
    int apexAdd = 1;
    GradientBlendMode secondBlend = GradientBlendMode::Additive;
    RGBf normTop{}, normBot{};
    RGBf addTop{};
    RGBf secondBot{0.f, 0.f, 0.f};
    double sse = 0.0;
};

inline TriGouraudFit evaluateTriGouraud(
    std::array<GradientVertex, 3> const& pts,
    std::vector<std::uint8_t> const& rgba,
    int imgW,
    int imgH,
    int alphaThreshold
) {
    TriGouraudFit out;
    double const area2 = orient2d(pts[0].x, pts[0].y, pts[1].x, pts[1].y, pts[2].x, pts[2].y);
    if (std::abs(area2) < 1e-4) return out;
    double const invArea2 = 1.0 / area2;

    int const xMin = std::max(0, static_cast<int>(std::floor(std::min({pts[0].x, pts[1].x, pts[2].x}))));
    int const xMax = std::min(imgW - 1, static_cast<int>(std::ceil(std::max({pts[0].x, pts[1].x, pts[2].x}))));
    int const yMin = std::max(0, static_cast<int>(std::floor(std::min({pts[0].y, pts[1].y, pts[2].y}))));
    int const yMax = std::min(imgH - 1, static_cast<int>(std::ceil(std::max({pts[0].y, pts[1].y, pts[2].y}))));
    if (xMin > xMax || yMin > yMax) return out;

    struct S { float w[3]; float r, g, b; };
    std::vector<S> samples;
    samples.reserve(static_cast<std::size_t>((xMax - xMin + 1) * (yMax - yMin + 1)));

    double m[3][3]{};
    std::array<std::array<double, 3>, 3> rhs{};

    for (int y = yMin; y <= yMax; ++y) {
        double const py = static_cast<double>(y) + 0.5;
        for (int x = xMin; x <= xMax; ++x) {
            double const px = static_cast<double>(x) + 0.5;
            double const w0 = orient2d(pts[1].x, pts[1].y, pts[2].x, pts[2].y, px, py) * invArea2;
            double const w1 = orient2d(pts[2].x, pts[2].y, pts[0].x, pts[0].y, px, py) * invArea2;
            double const w2 = 1.0 - w0 - w1;
            if (w0 < -1e-4 || w1 < -1e-4 || w2 < -1e-4) continue;
            std::size_t const idx = (static_cast<std::size_t>(y) * imgW + x) * 4;
            if (rgba[idx + 3] < alphaThreshold) continue;
            float const wf[3] = {
                static_cast<float>(std::clamp(w0, 0.0, 1.0)),
                static_cast<float>(std::clamp(w1, 0.0, 1.0)),
                static_cast<float>(std::clamp(w2, 0.0, 1.0))
            };
            float const cs[3] = {
                static_cast<float>(rgba[idx]),
                static_cast<float>(rgba[idx + 1]),
                static_cast<float>(rgba[idx + 2])
            };
            samples.push_back({{wf[0], wf[1], wf[2]}, cs[0], cs[1], cs[2]});
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) m[r][c] += static_cast<double>(wf[r]) * wf[c];
                for (int k = 0; k < 3; ++k) rhs[k][r] += static_cast<double>(wf[r]) * cs[k];
            }
        }
    }
    if (samples.size() < 8) return out;

    double const det =
        m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
        m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
        m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (std::abs(det) < 1e-7) return out;
    double const invDet = 1.0 / det;

    auto solve3 = [&](std::array<double, 3> const& r) {
        double const d0 =
            r[0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
            m[0][1] * (r[1] * m[2][2] - m[1][2] * r[2]) +
            m[0][2] * (r[1] * m[2][1] - m[1][1] * r[2]);
        double const d1 =
            m[0][0] * (r[1] * m[2][2] - m[1][2] * r[2]) -
            r[0] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
            m[0][2] * (m[1][0] * r[2] - r[1] * m[2][0]);
        double const d2 =
            m[0][0] * (m[1][1] * r[2] - r[1] * m[2][1]) -
            m[0][1] * (m[1][0] * r[2] - r[1] * m[2][0]) +
            r[0] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        return std::array<double, 3>{d0 * invDet, d1 * invDet, d2 * invDet};
    };

    RGBf cornerC[3]{};
    for (int k = 0; k < 3; ++k) {
        auto sol = solve3(rhs[k]);
        for (int v = 0; v < 3; ++v) {
            float const val = static_cast<float>(std::clamp(sol[v], 0.0, 255.0));
            if (k == 0) cornerC[v].r = val;
            else if (k == 1) cornerC[v].g = val;
            else cornerC[v].b = val;
        }
    }

    double bestSse = std::numeric_limits<double>::max();
    for (int a = 0; a < 3; ++a) {
        for (int b = 0; b < 3; ++b) {
            if (a == b) continue;
            int const c = 3 - a - b;
            RGBf const nTop = cornerC[a];
            RGBf const nBot = cornerC[c];
            RGBf const addB = clampRgb({
                std::max(0.f, cornerC[b].r - nBot.r),
                std::max(0.f, cornerC[b].g - nBot.g),
                std::max(0.f, cornerC[b].b - nBot.b)
            });
            if (std::max({addB.r, addB.g, addB.b}) < 6.f) continue;

            double sse = 0.0;
            for (auto const& s : samples) {
                float const wa = s.w[a];
                float const wb = s.w[b];
                float const pr = std::min(255.f, nTop.r * wa + nBot.r * (1.f - wa) + addB.r * wb);
                float const pg = std::min(255.f, nTop.g * wa + nBot.g * (1.f - wa) + addB.g * wb);
                float const pb = std::min(255.f, nTop.b * wa + nBot.b * (1.f - wa) + addB.b * wb);
                sse += (pr - s.r) * (pr - s.r) + (pg - s.g) * (pg - s.g) + (pb - s.b) * (pb - s.b);
            }
            if (sse < bestSse) {
                bestSse = sse;
                out.valid = true;
                out.apexNorm = a;
                out.apexAdd = b;
                out.secondBlend = GradientBlendMode::Additive;
                out.normTop = nTop;
                out.normBot = nBot;
                out.addTop = addB;
                out.secondBot = {0.f, 0.f, 0.f};
                out.sse = sse;
            }
        }
    }
    return out;
}

inline TriGouraudFit evaluateTriGouraudMultiply(
    std::array<GradientVertex, 3> const& pts,
    std::vector<std::uint8_t> const& rgba,
    int imgW,
    int imgH,
    int alphaThreshold
) {
    TriGouraudFit out;
    double const area2 = orient2d(pts[0].x, pts[0].y, pts[1].x, pts[1].y, pts[2].x, pts[2].y);
    if (std::abs(area2) < 1e-4) return out;
    double const invArea2 = 1.0 / area2;

    int const xMin = std::max(0, static_cast<int>(std::floor(std::min({pts[0].x, pts[1].x, pts[2].x}))));
    int const xMax = std::min(imgW - 1, static_cast<int>(std::ceil(std::max({pts[0].x, pts[1].x, pts[2].x}))));
    int const yMin = std::max(0, static_cast<int>(std::floor(std::min({pts[0].y, pts[1].y, pts[2].y}))));
    int const yMax = std::min(imgH - 1, static_cast<int>(std::ceil(std::max({pts[0].y, pts[1].y, pts[2].y}))));
    if (xMin > xMax || yMin > yMax) return out;

    struct S { float w[3]; float r, g, b; };
    std::vector<S> samples;
    samples.reserve(static_cast<std::size_t>((xMax - xMin + 1) * (yMax - yMin + 1)));

    std::array<double, 3> sumC{0.0, 0.0, 0.0}, sumCC{0.0, 0.0, 0.0};
    std::array<double, 3> sumS{0.0, 0.0, 0.0}, sumSS{0.0, 0.0, 0.0};
    std::array<std::array<double, 3>, 3> sumSC{};

    for (int y = yMin; y <= yMax; ++y) {
        double const py = static_cast<double>(y) + 0.5;
        for (int x = xMin; x <= xMax; ++x) {
            double const px = static_cast<double>(x) + 0.5;
            double const w0 = orient2d(pts[1].x, pts[1].y, pts[2].x, pts[2].y, px, py) * invArea2;
            double const w1 = orient2d(pts[2].x, pts[2].y, pts[0].x, pts[0].y, px, py) * invArea2;
            double const w2 = 1.0 - w0 - w1;
            if (w0 < -1e-4 || w1 < -1e-4 || w2 < -1e-4) continue;
            std::size_t const idx = (static_cast<std::size_t>(y) * imgW + x) * 4;
            if (rgba[idx + 3] < alphaThreshold) continue;
            float const wf[3] = {
                static_cast<float>(std::clamp(w0, 0.0, 1.0)),
                static_cast<float>(std::clamp(w1, 0.0, 1.0)),
                static_cast<float>(std::clamp(w2, 0.0, 1.0))
            };
            float const cs[3] = {
                static_cast<float>(rgba[idx]),
                static_cast<float>(rgba[idx + 1]),
                static_cast<float>(rgba[idx + 2])
            };
            samples.push_back({{wf[0], wf[1], wf[2]}, cs[0], cs[1], cs[2]});
            for (int k = 0; k < 3; ++k) {
                sumC[k] += cs[k];
                sumCC[k] += static_cast<double>(cs[k]) * cs[k];
                double const t = wf[k];
                sumS[k] += t;
                sumSS[k] += t * t;
                sumSC[k][0] += t * cs[0];
                sumSC[k][1] += t * cs[1];
                sumSC[k][2] += t * cs[2];
            }
        }
    }
    if (samples.size() < 8) return out;

    double const n = static_cast<double>(samples.size());
    std::vector<WeightedRampSample> ws(samples.size());
    double bestSse = std::numeric_limits<double>::max();

    for (int a = 0; a < 3; ++a) {
        RGBf initBot{}, initTop{};
        double initSse = 0.0;
        fit1DRamp(n, sumS[a], sumSS[a], sumC, sumSC[a], sumCC, initBot, initTop, initSse);
        initBot = {std::max(16.f, initBot.r), std::max(16.f, initBot.g), std::max(16.f, initBot.b)};
        initTop = {std::max(16.f, initTop.r), std::max(16.f, initTop.g), std::max(16.f, initTop.b)};

        for (int b = 0; b < 3; ++b) {
            if (a == b) continue;
            RGBf nBot = initBot;
            RGBf nTop = initTop;
            RGBf mTop{255.f, 255.f, 255.f};

            for (int it = 0; it < 3; ++it) {
                double mNum[3]{}, mDen[3]{};
                for (auto const& s : samples) {
                    float const wa = s.w[a];
                    float const wb = s.w[b];
                    double const ur = std::max(1.0 / 255.0, (nBot.r * (1.f - wa) + nTop.r * wa) / 255.0);
                    double const ug = std::max(1.0 / 255.0, (nBot.g * (1.f - wa) + nTop.g * wa) / 255.0);
                    double const ub = std::max(1.0 / 255.0, (nBot.b * (1.f - wa) + nTop.b * wa) / 255.0);
                    double const kr = ur * wb, kg = ug * wb, kb = ub * wb;
                    mNum[0] += kr * (s.r - ur * 255.0 * (1.0 - wb));
                    mNum[1] += kg * (s.g - ug * 255.0 * (1.0 - wb));
                    mNum[2] += kb * (s.b - ub * 255.0 * (1.0 - wb));
                    mDen[0] += kr * kr;
                    mDen[1] += kg * kg;
                    mDen[2] += kb * kb;
                }
                mTop = {
                    mDen[0] > 1e-7 ? static_cast<float>(std::clamp(mNum[0] / mDen[0], 0.0, 255.0)) : 255.f,
                    mDen[1] > 1e-7 ? static_cast<float>(std::clamp(mNum[1] / mDen[1], 0.0, 255.0)) : 255.f,
                    mDen[2] > 1e-7 ? static_cast<float>(std::clamp(mNum[2] / mDen[2], 0.0, 255.0)) : 255.f
                };

                for (std::size_t i = 0; i < samples.size(); ++i) {
                    float const wa = samples[i].w[a];
                    float const wb = samples[i].w[b];
                    ws[i].t = wa;
                    ws[i].w = {
                        std::max(1.f / 255.f, (255.f * (1.f - wb) + mTop.r * wb) / 255.f),
                        std::max(1.f / 255.f, (255.f * (1.f - wb) + mTop.g * wb) / 255.f),
                        std::max(1.f / 255.f, (255.f * (1.f - wb) + mTop.b * wb) / 255.f)
                    };
                    ws[i].c = {samples[i].r, samples[i].g, samples[i].b};
                }
                fitWeighted1DRamp(ws, nBot, nTop);
            }

            if (std::min({mTop.r, mTop.g, mTop.b}) > 245.f) continue;

            double sse = 0.0;
            for (auto const& s : samples) {
                float const wa = s.w[a];
                float const wb = s.w[b];
                float const nr = nBot.r * (1.f - wa) + nTop.r * wa;
                float const ng = nBot.g * (1.f - wa) + nTop.g * wa;
                float const nb = nBot.b * (1.f - wa) + nTop.b * wa;
                float const mr = (255.f * (1.f - wb) + mTop.r * wb) / 255.f;
                float const mg = (255.f * (1.f - wb) + mTop.g * wb) / 255.f;
                float const mb = (255.f * (1.f - wb) + mTop.b * wb) / 255.f;
                float const pr = std::clamp(nr * mr, 0.f, 255.f);
                float const pg = std::clamp(ng * mg, 0.f, 255.f);
                float const pb = std::clamp(nb * mb, 0.f, 255.f);
                sse += (pr - s.r) * (pr - s.r) + (pg - s.g) * (pg - s.g) + (pb - s.b) * (pb - s.b);
            }
            if (sse < bestSse) {
                bestSse = sse;
                out.valid = true;
                out.apexNorm = a;
                out.apexAdd = b;
                out.secondBlend = GradientBlendMode::Multiply;
                out.normTop = nTop;
                out.normBot = nBot;
                out.addTop = mTop;
                out.secondBot = {255.f, 255.f, 255.f};
                out.sse = sse;
            }
        }
    }
    return out;
}

// Douglas-Peucker polyline simplification.
inline void douglasPeuckerRec(
    std::vector<GradientVertex> const& pts,
    std::size_t first,
    std::size_t last,
    float eps,
    std::vector<std::uint8_t>& keep
) {
    if (last <= first + 1) return;
    float const ax = pts[first].x, ay = pts[first].y;
    float const bx = pts[last].x, by = pts[last].y;
    float const dx = bx - ax, dy = by - ay;
    float const len = std::hypot(dx, dy);

    float maxD = -1.f;
    std::size_t maxIdx = first;
    for (std::size_t i = first + 1; i < last; ++i) {
        float d = 0.f;
        if (len > 1e-4f) {
            d = std::abs(dx * (pts[i].y - ay) - dy * (pts[i].x - ax)) / len;
        } else {
            d = std::hypot(pts[i].x - ax, pts[i].y - ay);
        }
        if (d > maxD) {
            maxD = d;
            maxIdx = i;
        }
    }
    if (maxD > eps) {
        keep[maxIdx] = 1;
        douglasPeuckerRec(pts, first, maxIdx, eps, keep);
        douglasPeuckerRec(pts, maxIdx, last, eps, keep);
    }
}

// Trace closed contour loops separating opaque mask from transparent/outside, then simplify.
inline std::vector<GradientVertex> traceSilhouetteContours(
    std::vector<std::uint8_t> const& mask,
    int W,
    int H,
    float eps,
    float minSpacing
) {
    // Directed half-edges on grid vertices [0..W] x [0..H].
    // Pack point (x, y) as (x << 16) | y.
    auto pack = [](int x, int y) -> std::uint32_t {
        return (static_cast<std::uint32_t>(x) << 16) | static_cast<std::uint32_t>(y);
    };
    auto unpackX = [](std::uint32_t k) -> int { return static_cast<int>(k >> 16); };
    auto unpackY = [](std::uint32_t k) -> int { return static_cast<int>(k & 0xFFFFu); };

    auto opaqueAt = [&](int x, int y) -> bool {
        if (x < 0 || y < 0 || x >= W || y >= H) return false;
        return mask[static_cast<std::size_t>(y) * W + x] != 0;
    };

    struct DirEdge {
        std::uint32_t from;
        std::uint32_t to;
        bool used = false;
    };
    std::vector<DirEdge> edges;
    std::unordered_map<std::uint32_t, std::vector<std::size_t>> outEdges;

    auto addEdge = [&](int x0, int y0, int x1, int y1) {
        std::uint32_t const f = pack(x0, y0);
        std::uint32_t const t = pack(x1, y1);
        std::size_t const idx = edges.size();
        edges.push_back({f, t, false});
        outEdges[f].push_back(idx);
    };

    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            if (!opaqueAt(x, y)) continue;
            if (!opaqueAt(x, y - 1)) addEdge(x, y, x + 1, y);         // top
            if (!opaqueAt(x + 1, y)) addEdge(x + 1, y, x + 1, y + 1); // right
            if (!opaqueAt(x, y + 1)) addEdge(x + 1, y + 1, x, y + 1); // bottom
            if (!opaqueAt(x - 1, y)) addEdge(x, y + 1, x, y);         // left
        }
    }

    std::vector<GradientVertex> result;
    for (std::size_t start = 0; start < edges.size(); ++start) {
        if (edges[start].used) continue;
        std::vector<GradientVertex> loop;
        std::size_t cur = start;
        while (!edges[cur].used) {
            edges[cur].used = true;
            loop.push_back({static_cast<float>(unpackX(edges[cur].from)),
                            static_cast<float>(unpackY(edges[cur].from))});
            std::uint32_t const nextV = edges[cur].to;
            auto it = outEdges.find(nextV);
            if (it == outEdges.end()) break;
            std::size_t nextEdge = std::numeric_limits<std::size_t>::max();
            for (std::size_t cand : it->second) {
                if (!edges[cand].used) {
                    nextEdge = cand;
                    break;
                }
            }
            if (nextEdge == std::numeric_limits<std::size_t>::max()) break;
            cur = nextEdge;
        }
        if (loop.size() < 4) continue;

        // Find farthest point from loop[0] to split closed loop into 2 open chains for Douglas-Peucker.
        std::size_t split = 0;
        float bestD2 = -1.f;
        for (std::size_t i = 1; i < loop.size(); ++i) {
            float const dx = loop[i].x - loop[0].x;
            float const dy = loop[i].y - loop[0].y;
            float const d2 = dx * dx + dy * dy;
            if (d2 > bestD2) {
                bestD2 = d2;
                split = i;
            }
        }
        if (split == 0 || bestD2 < minSpacing * minSpacing) continue;

        std::vector<GradientVertex> closed = loop;
        closed.push_back(loop[0]);
        std::vector<std::uint8_t> keep(closed.size(), 0);
        keep[0] = 1;
        keep[split] = 1;
        keep[closed.size() - 1] = 1;
        douglasPeuckerRec(closed, 0, split, eps, keep);
        douglasPeuckerRec(closed, split, closed.size() - 1, eps, keep);

        for (std::size_t i = 0; i + 1 < closed.size(); ++i) {
            if (!keep[i]) continue;
            bool close = false;
            for (auto const& r : result) {
                if (std::hypot(r.x - closed[i].x, r.y - closed[i].y) < minSpacing) {
                    close = true;
                    break;
                }
            }
            if (!close) result.push_back(closed[i]);
        }
    }
    return result;
}

// Incremental Bowyer-Watson Delaunay Triangulation.
struct DelaunayMesh {
    struct Tri {
        int v[3]{0, 0, 0};
        bool alive = true;
    };

    std::vector<GradientVertex> verts;
    std::vector<Tri> tris;
    int superStart = 0; // first 3 vertices are super-triangle
    int deadCount = 0;
    std::uint8_t transparentFrameMask = 0;

    void init(int minX, int minY, int maxX, int maxY) {
        verts.clear();
        tris.clear();
        deadCount = 0;
        transparentFrameMask = 0;
        float const w = static_cast<float>(std::max(1, maxX - minX));
        float const h = static_cast<float>(std::max(1, maxY - minY));
        float const m = std::max(w, h) * 8.f + 128.f;
        verts.push_back({static_cast<float>(minX) - m, static_cast<float>(minY) - m});
        verts.push_back({static_cast<float>(maxX) + 4.f * m, static_cast<float>(minY) - m});
        verts.push_back({static_cast<float>(minX) - m, static_cast<float>(maxY) + 4.f * m});
        superStart = 0;
        tris.push_back({{0, 1, 2}, true});
    }

    bool hasCloseVertex(float x, float y, float minDist) const {
        float const d2 = minDist * minDist;
        for (std::size_t i = 3; i < verts.size(); ++i) {
            float const dx = verts[i].x - x;
            float const dy = verts[i].y - y;
            if (dx * dx + dy * dy < d2) return true;
        }
        return false;
    }

    int insertVertex(float x, float y, float minAlt = 1.45f) {
        int const pIdx = static_cast<int>(verts.size());
        std::vector<std::size_t> bad;
        for (std::size_t i = 0; i < tris.size(); ++i) {
            auto const& t = tris[i];
            if (!t.alive) continue;
            auto const& a = verts[t.v[0]];
            auto const& b = verts[t.v[1]];
            auto const& c = verts[t.v[2]];
            if (inCircumcircle(a.x, a.y, b.x, b.y, c.x, c.y, x, y)) {
                bad.push_back(i);
            }
        }
        if (bad.empty()) return -1;

        struct Edge { int a, b; int count; };
        std::vector<Edge> cavityEdges;
        auto addCavityEdge = [&](int u, int v) {
            for (auto& e : cavityEdges) {
                if ((e.a == u && e.b == v) || (e.a == v && e.b == u)) {
                    ++e.count;
                    return;
                }
            }
            cavityEdges.push_back({u, v, 1});
        };
        for (std::size_t bi : bad) {
            auto const& t = tris[bi];
            addCavityEdge(t.v[0], t.v[1]);
            addCavityEdge(t.v[1], t.v[2]);
            addCavityEdge(t.v[2], t.v[0]);
        }

        // Verify all new triangles have non-degenerate orientation before committing.
        auto isTransFrame = [&](int idx) {
            return idx < 3 || (idx >= 3 && idx < 7 && ((transparentFrameMask >> (idx - 3)) & 1u) != 0);
        };
        std::vector<Tri> created;
        for (auto const& e : cavityEdges) {
            if (e.count != 1) continue;
            auto const& va = verts[e.a];
            auto const& vb = verts[e.b];
            double const ori = orient2d(va.x, va.y, vb.x, vb.y, x, y);
            if (ori <= 1e-4) return -1;
            if (!isTransFrame(e.a) && !isTransFrame(e.b) &&
                triMinAltitude(va.x, va.y, vb.x, vb.y, x, y) < minAlt) {
                return -1;
            }
            created.push_back({{e.a, e.b, pIdx}, true});
        }
        if (created.size() < 3) return -1;

        verts.push_back({x, y});
        for (std::size_t bi : bad) {
            tris[bi].alive = false;
            ++deadCount;
        }
        tris.insert(tris.end(), created.begin(), created.end());
        return pIdx;
    }

    void compactDeadTris() {
        if (deadCount < 64) return;
        std::erase_if(tris, [](Tri const& t) { return !t.alive; });
        deadCount = 0;
    }

    // Remove super-triangle vertices and compact real vertices & active triangles.
    void stripSuperTriangle() {
        std::vector<Tri> kept;
        kept.reserve(tris.size());
        for (auto const& t : tris) {
            if (!t.alive) continue;
            if (t.v[0] < 3 || t.v[1] < 3 || t.v[2] < 3) continue;
            Tri nt = t;
            nt.v[0] -= 3;
            nt.v[1] -= 3;
            nt.v[2] -= 3;
            kept.push_back(nt);
        }
        verts.erase(verts.begin(), verts.begin() + 3);
        tris = std::move(kept);
    }
};

struct ContinuousPatch {
    bool isTriangle = false;
    std::uint32_t v[4]{0, 0, 0, 0}; // if triangle: v[0..2]; if quad: cyclic CCW (P0,P1,P2,P3)
    int quadOrient = 0;             // 0: tl=P0,tr=P1,bl=P3,br=P2; 1: tl=P1,tr=P2,bl=P0,br=P3
    int apexNorm = 0;               // triangle apex index (0,1,2) into v[0..2]
    RGBf topRgb{};
    RGBf bottomRgb{};
    GradientBlendMode blend = GradientBlendMode::Normal;
    std::uint8_t triggerLayer = kGradLayerB3;
    int pairedAdditive = -1;
    double areaWeight = 1.0;
    double sse = 0.0;
};

struct ActiveMeshTri {
    int v[3]{0, 0, 0};
    TriFit fit{};
    bool alive = true;
};

inline std::uint64_t meshEdgeKey(int a, int b) {
    int const lo = std::min(a, b);
    int const hi = std::max(a, b);
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(lo)) << 32) |
        static_cast<std::uint64_t>(static_cast<std::uint32_t>(hi));
}

// Given two triangles sharing edge (b, c), return cyclic CCW quad (a, b, d, c) if strictly convex.
inline bool checkConvexQuad(
    std::vector<GradientVertex> const& verts,
    int a, int b, int c, int d,
    std::array<int, 4>& outCycle
) {
    // Ensure (a, b, c) is positively oriented in image coords (orient2d > 0).
    double const oABC = orient2d(verts[a].x, verts[a].y, verts[b].x, verts[b].y, verts[c].x, verts[c].y);
    if (oABC < 0.0) std::swap(b, c);
    // Cyclic order is (a, b, d, c). Check all 4 interior turns have same positive sign.
    std::array<int, 4> cyc{a, b, d, c};
    for (int i = 0; i < 4; ++i) {
        auto const& p0 = verts[cyc[i]];
        auto const& p1 = verts[cyc[(i + 1) % 4]];
        auto const& p2 = verts[cyc[(i + 2) % 4]];
        if (orient2d(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) <= 0.15) return false;
    }
    outCycle = cyc;
    return true;
}

inline void patchStripIndices(
    ContinuousPatch const& cp,
    std::uint32_t& outBl,
    std::uint32_t& outBr,
    std::uint32_t& outTl,
    std::uint32_t& outTr
) {
    if (cp.isTriangle) {
        int const a = cp.apexNorm;
        int const b = (a + 1) % 3;
        int const c = (a + 2) % 3;
        outTl = cp.v[a];
        outTr = cp.v[a];
        outBl = cp.v[b];
        outBr = cp.v[c];
    } else if (cp.quadOrient == 0) {
        outTl = cp.v[0];
        outTr = cp.v[1];
        outBl = cp.v[3];
        outBr = cp.v[2];
    } else {
        outTl = cp.v[1];
        outTr = cp.v[2];
        outBl = cp.v[0];
        outBr = cp.v[3];
    }
}

inline std::vector<Color> quantizeEndpointsOkLab(
    std::vector<std::pair<RGBf, double>> const& samples,
    int maxColors,
    bool forcePureBlack,
    bool forcePureWhite = false
) {
    if (samples.empty()) return {{0, 0, 0}};
    int const fixedCount = (forcePureBlack ? 1 : 0) + (forcePureWhite ? 1 : 0);
    int const targetCount = std::clamp(maxColors, std::max(1, fixedCount), 990);

    struct WeightedSample {
        RGBf rgb;
        OkLab lab;
        double weight;
    };
    std::unordered_map<std::uint32_t, std::size_t> dedup;
    std::vector<WeightedSample> unique;
    unique.reserve(samples.size());
    for (auto const& s : samples) {
        Color const c = roundColor(s.first);
        std::uint32_t const key = (static_cast<std::uint32_t>(c.r) << 16) |
            (static_cast<std::uint32_t>(c.g) << 8) | static_cast<std::uint32_t>(c.b);
        auto it = dedup.find(key);
        if (it == dedup.end()) {
            dedup.emplace(key, unique.size());
            unique.push_back({s.first, rgbToOkLab(c), std::max(0.1, s.second)});
        } else {
            auto& u = unique[it->second];
            double const w = std::max(0.1, s.second);
            double const totalW = u.weight + w;
            u.rgb.r = static_cast<float>((u.rgb.r * u.weight + s.first.r * w) / totalW);
            u.rgb.g = static_cast<float>((u.rgb.g * u.weight + s.first.g * w) / totalW);
            u.rgb.b = static_cast<float>((u.rgb.b * u.weight + s.first.b * w) / totalW);
            u.weight = totalW;
            u.lab = rgbToOkLab(roundColor(u.rgb));
        }
    }

    if (static_cast<int>(unique.size()) + fixedCount <= targetCount) {
        std::vector<Color> out;
        out.reserve(unique.size() + static_cast<std::size_t>(fixedCount));
        if (forcePureBlack) out.push_back({0, 0, 0});
        if (forcePureWhite && static_cast<int>(out.size()) < targetCount) out.push_back({255, 255, 255});
        for (auto const& u : unique) {
            if (static_cast<int>(out.size()) >= targetCount) break;
            Color const c = roundColor(u.rgb);
            if (forcePureBlack && c.r == 0 && c.g == 0 && c.b == 0) continue;
            if (forcePureWhite && c.r == 255 && c.g == 255 && c.b == 255) continue;
            out.push_back(c);
        }
        return out;
    }

    int const k = targetCount;
    std::vector<OkLab> centers;
    centers.reserve(static_cast<std::size_t>(k));
    if (forcePureBlack) centers.push_back(rgbToOkLab({0, 0, 0}));
    if (forcePureWhite && static_cast<int>(centers.size()) < k) centers.push_back(rgbToOkLab({255, 255, 255}));
    if (centers.empty()) {
        auto bestIt = std::max_element(unique.begin(), unique.end(),
            [](auto const& a, auto const& b) { return a.weight < b.weight; });
        centers.push_back(bestIt->lab);
    }

    std::vector<double> minDist(unique.size(), std::numeric_limits<double>::max());
    while (static_cast<int>(centers.size()) < k) {
        double bestScore = -1.0;
        std::size_t bestIdx = 0;
        for (std::size_t i = 0; i < unique.size(); ++i) {
            float const d = oklabDistance(unique[i].lab, centers.back());
            double const d2 = static_cast<double>(d) * d;
            if (d2 < minDist[i]) minDist[i] = d2;
            double const sc = unique[i].weight * minDist[i];
            if (sc > bestScore) {
                bestScore = sc;
                bestIdx = i;
            }
        }
        if (bestScore <= 0.0) break;
        centers.push_back(unique[bestIdx].lab);
    }

    int const actualK = static_cast<int>(centers.size());
    std::vector<int> assign(unique.size(), 0);
    for (int iter = 0; iter < 14; ++iter) {
        bool changed = false;
        for (std::size_t i = 0; i < unique.size(); ++i) {
            float bestD = std::numeric_limits<float>::max();
            int bestC = 0;
            for (int c = 0; c < actualK; ++c) {
                float const d = oklabDistance(unique[i].lab, centers[static_cast<std::size_t>(c)]);
                if (d < bestD) {
                    bestD = d;
                    bestC = c;
                }
            }
            if (assign[i] != bestC) {
                assign[i] = bestC;
                changed = true;
            }
        }
        std::vector<double> sumL(actualK, 0.0), sumA(actualK, 0.0), sumB(actualK, 0.0), sumW(actualK, 0.0);
        for (std::size_t i = 0; i < unique.size(); ++i) {
            int const c = assign[i];
            double const w = unique[i].weight;
            sumL[c] += unique[i].lab.L * w;
            sumA[c] += unique[i].lab.a * w;
            sumB[c] += unique[i].lab.b * w;
            sumW[c] += w;
        }
        for (int c = fixedCount; c < actualK; ++c) {
            if (sumW[c] > 0.0) {
                centers[static_cast<std::size_t>(c)] = {
                    static_cast<float>(sumL[c] / sumW[c]),
                    static_cast<float>(sumA[c] / sumW[c]),
                    static_cast<float>(sumB[c] / sumW[c])
                };
            }
        }
        if (!changed) break;
    }

    std::vector<double> rSum(actualK, 0.0), gSum(actualK, 0.0), bSum(actualK, 0.0), wSum(actualK, 0.0);
    for (std::size_t i = 0; i < unique.size(); ++i) {
        int const c = assign[i];
        double const w = unique[i].weight;
        rSum[c] += unique[i].rgb.r * w;
        gSum[c] += unique[i].rgb.g * w;
        bSum[c] += unique[i].rgb.b * w;
        wSum[c] += w;
    }
    std::vector<Color> palette;
    palette.reserve(static_cast<std::size_t>(actualK));
    for (int c = 0; c < actualK; ++c) {
        if (forcePureBlack && c == 0) {
            palette.push_back({0, 0, 0});
        } else if (forcePureWhite && c == (forcePureBlack ? 1 : 0)) {
            palette.push_back({255, 255, 255});
        } else if (wSum[c] > 0.0) {
            palette.push_back(roundColor({
                static_cast<float>(rSum[c] / wSum[c]),
                static_cast<float>(gSum[c] / wSum[c]),
                static_cast<float>(bSum[c] / wSum[c])
            }));
        } else {
            palette.push_back(oklabToRgb(centers[static_cast<std::size_t>(c)]));
        }
    }
    return palette;
}

inline std::vector<int> topKNearestPalette(RGBf target, std::vector<Color> const& palette, int maxOpaqueIdx, int maxK) {
    struct Cand { float dist; int idx; };
    std::vector<Cand> cands;
    cands.reserve(static_cast<std::size_t>(maxOpaqueIdx));
    for (int i = 0; i < maxOpaqueIdx; ++i) {
        Color const& c = palette[static_cast<std::size_t>(i)];
        float const d = colorSqDist(target, {static_cast<float>(c.r), static_cast<float>(c.g), static_cast<float>(c.b)});
        cands.push_back({d, i});
    }
    std::size_t const take = std::min<std::size_t>(static_cast<std::size_t>(std::max(1, maxK)), cands.size());
    std::partial_sort(cands.begin(), cands.begin() + static_cast<std::ptrdiff_t>(take), cands.end(),
        [](Cand const& a, Cand const& b) { return a.dist < b.dist; });
    std::vector<int> out;
    out.reserve(take);
    for (std::size_t i = 0; i < take; ++i) out.push_back(cands[i].idx);
    return out;
}

// Fast exact SSE evaluation (including O(1) sufficient stats for 1D ramps).
struct PatchSampleCache {
    struct Pix {
        float tNorm;
        float tAdd;
        std::uint16_t px, py;
        std::uint8_t r, g, b;
        float baseR, baseG, baseB;
    };
    std::vector<Pix> pixels;
    double n = 0.0;
    double sumT = 0.0;
    double sumTT = 0.0;
    std::array<double, 3> sumC{0.0, 0.0, 0.0};
    std::array<double, 3> sumTC{0.0, 0.0, 0.0};
    std::array<double, 3> sumCC{0.0, 0.0, 0.0};
};

inline PatchSampleCache buildPatchSampleCache(
    ContinuousPatch const& normP,
    ContinuousPatch const* addP,
    std::vector<GradientVertex> const& verts,
    std::vector<std::uint8_t> const& rgba,
    int imgW, int imgH, int alphaThreshold,
    std::vector<float> const* underlayBuf = nullptr
) {
    PatchSampleCache cache;
    std::uint32_t bl = 0, br = 0, tl = 0, tr = 0;
    patchStripIndices(normP, bl, br, tl, tr);
    auto const& vBL = verts[bl];
    auto const& vBR = verts[br];
    auto const& vTL = verts[tl];
    auto const& vTR = verts[tr];

    int const xMin = std::max(0, static_cast<int>(std::floor(std::min({vBL.x, vBR.x, vTL.x, vTR.x}))));
    int const xMax = std::min(imgW - 1, static_cast<int>(std::ceil(std::max({vBL.x, vBR.x, vTL.x, vTR.x}))));
    int const yMin = std::max(0, static_cast<int>(std::floor(std::min({vBL.y, vBR.y, vTL.y, vTR.y}))));
    int const yMax = std::min(imgH - 1, static_cast<int>(std::ceil(std::max({vBL.y, vBR.y, vTL.y, vTR.y}))));
    if (xMin > xMax || yMin > yMax) return cache;

    std::uint32_t aBl = 0, aBr = 0, aTl = 0, aTr = 0;
    if (addP != nullptr) patchStripIndices(*addP, aBl, aBr, aTl, aTr);

    cache.pixels.reserve(static_cast<std::size_t>((xMax - xMin + 1) * (yMax - yMin + 1)));
    for (int y = yMin; y <= yMax; ++y) {
        double const py = static_cast<double>(y) + 0.5;
        for (int x = xMin; x <= xMax; ++x) {
            double const px = static_cast<double>(x) + 0.5;
            float tN = 0.f;
            if (!evalQuadStripT(vBL, vBR, vTL, vTR, px, py, tN)) continue;
            std::size_t const pIdx = static_cast<std::size_t>(y) * imgW + x;
            std::size_t const idx = pIdx * 4;
            if (rgba[idx + 3] < alphaThreshold) continue;
            float tA = 0.f;
            if (addP != nullptr) {
                evalQuadStripT(verts[aBl], verts[aBr], verts[aTl], verts[aTr], px, py, tA);
            }
            float bR = 0.f, bG = 0.f, bB = 0.f;
            if (underlayBuf != nullptr) {
                bR = (*underlayBuf)[pIdx * 3];
                bG = (*underlayBuf)[pIdx * 3 + 1];
                bB = (*underlayBuf)[pIdx * 3 + 2];
            }
            std::uint8_t const r = rgba[idx], g = rgba[idx + 1], b = rgba[idx + 2];
            cache.pixels.push_back({
                tN, tA,
                static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y),
                r, g, b, bR, bG, bB});
            cache.n += 1.0;
            cache.sumT += tN;
            cache.sumTT += static_cast<double>(tN) * tN;
            cache.sumC[0] += r; cache.sumC[1] += g; cache.sumC[2] += b;
            cache.sumTC[0] += tN * r; cache.sumTC[1] += tN * g; cache.sumTC[2] += tN * b;
            cache.sumCC[0] += static_cast<double>(r) * r;
            cache.sumCC[1] += static_cast<double>(g) * g;
            cache.sumCC[2] += static_cast<double>(b) * b;
        }
    }
    return cache;
}

inline double eval1DStatsSse(PatchSampleCache const& cache, Color top, Color bot) {
    if (cache.n <= 0.0) return 0.0;
    double const topC[3] = {static_cast<double>(top.r), static_cast<double>(top.g), static_cast<double>(top.b)};
    double const botC[3] = {static_cast<double>(bot.r), static_cast<double>(bot.g), static_cast<double>(bot.b)};
    double sse = 0.0;
    for (int k = 0; k < 3; ++k) {
        double const a = botC[k];
        double const d = topC[k] - a;
        double const err = cache.sumCC[k]
            - 2.0 * a * cache.sumC[k]
            - 2.0 * d * cache.sumTC[k]
            + cache.n * a * a
            + 2.0 * a * d * cache.sumT
            + d * d * cache.sumTT;
        sse += std::max(0.0, err);
    }
    return sse;
}

inline double evalCachedPatchSse(
    PatchSampleCache const& cache,
    Color normTop, Color normBot,
    bool hasSec, GradientBlendMode secBlend, Color secTop, Color secBot
) {
    double sse = 0.0;
    for (auto const& p : cache.pixels) {
        float pr = normTop.r * p.tNorm + normBot.r * (1.f - p.tNorm);
        float pg = normTop.g * p.tNorm + normBot.g * (1.f - p.tNorm);
        float pb = normTop.b * p.tNorm + normBot.b * (1.f - p.tNorm);
        if (hasSec) {
            float const sr = secTop.r * p.tAdd + secBot.r * (1.f - p.tAdd);
            float const sg = secTop.g * p.tAdd + secBot.g * (1.f - p.tAdd);
            float const sb = secTop.b * p.tAdd + secBot.b * (1.f - p.tAdd);
            if (secBlend == GradientBlendMode::Multiply) {
                pr = std::clamp(pr * (sr / 255.f), 0.f, 255.f);
                pg = std::clamp(pg * (sg / 255.f), 0.f, 255.f);
                pb = std::clamp(pb * (sb / 255.f), 0.f, 255.f);
            } else {
                pr = std::min(255.f, pr + sr);
                pg = std::min(255.f, pg + sg);
                pb = std::min(255.f, pb + sb);
            }
        }
        double const dr = pr - p.r;
        double const dg = pg - p.g;
        double const db = pb - p.b;
        sse += dr * dr + dg * dg + db * db;
    }
    return sse;
}

inline double evalB1UnderlaySse(
    PatchSampleCache const& cache,
    GradientBlendMode blend,
    Color top, Color bot
) {
    double sse = 0.0;
    for (auto const& p : cache.pixels) {
        float const sr = top.r * p.tNorm + bot.r * (1.f - p.tNorm);
        float const sg = top.g * p.tNorm + bot.g * (1.f - p.tNorm);
        float const sb = top.b * p.tNorm + bot.b * (1.f - p.tNorm);
        float pr = p.baseR, pg = p.baseG, pb = p.baseB;
        if (blend == GradientBlendMode::Multiply) {
            pr = std::clamp(pr * (sr / 255.f), 0.f, 255.f);
            pg = std::clamp(pg * (sg / 255.f), 0.f, 255.f);
            pb = std::clamp(pb * (sb / 255.f), 0.f, 255.f);
        } else {
            pr = std::min(255.f, pr + sr);
            pg = std::min(255.f, pg + sg);
            pb = std::min(255.f, pb + sb);
        }
        double const dr = pr - p.r;
        double const dg = pg - p.g;
        double const db = pb - p.b;
        sse += dr * dr + dg * dg + db * db;
    }
    return sse;
}

inline double evalB1BaseSse(PatchSampleCache const& cache) {
    double sse = 0.0;
    for (auto const& p : cache.pixels) {
        double const dr = p.baseR - p.r;
        double const dg = p.baseG - p.g;
        double const db = p.baseB - p.b;
        sse += dr * dr + dg * dg + db * db;
    }
    return sse;
}

inline std::pair<bool, double> evalQuantizedPatchDirectSse(
    ContinuousPatch const& cp,
    ContinuousPatch const* secP,
    std::vector<GradientVertex> const& verts,
    std::vector<std::uint8_t> const& rgba,
    int imgW,
    int imgH,
    int alphaThreshold,
    Color normTop,
    Color normBot,
    Color secTop,
    Color secBot
) {
    std::uint32_t bl = 0, br = 0, tl = 0, tr = 0;
    patchStripIndices(cp, bl, br, tl, tr);
    auto const& vBL = verts[bl];
    auto const& vBR = verts[br];
    auto const& vTL = verts[tl];
    auto const& vTR = verts[tr];

    int const xMin = std::max(0, static_cast<int>(std::floor(std::min({vBL.x, vBR.x, vTL.x, vTR.x}))));
    int const xMax = std::min(imgW - 1, static_cast<int>(std::ceil(std::max({vBL.x, vBR.x, vTL.x, vTR.x}))));
    int const yMin = std::max(0, static_cast<int>(std::floor(std::min({vBL.y, vBR.y, vTL.y, vTR.y}))));
    int const yMax = std::min(imgH - 1, static_cast<int>(std::ceil(std::max({vBL.y, vBR.y, vTL.y, vTR.y}))));
    if (xMin > xMax || yMin > yMax) return {false, 0.0};

    std::uint32_t aBl = 0, aBr = 0, aTl = 0, aTr = 0;
    if (secP != nullptr) patchStripIndices(*secP, aBl, aBr, aTl, aTr);

    int opq = 0, tot = 0;
    double sse = 0.0;
    for (int y = yMin; y <= yMax; ++y) {
        double const py = static_cast<double>(y) + 0.5;
        for (int x = xMin; x <= xMax; ++x) {
            double const px = static_cast<double>(x) + 0.5;
            float tN = 0.f;
            if (!evalQuadStripT(vBL, vBR, vTL, vTR, px, py, tN)) continue;
            ++tot;
            std::size_t const idx = (static_cast<std::size_t>(y) * imgW + x) * 4;
            if (rgba[idx + 3] < alphaThreshold) continue;
            ++opq;

            float pr = normTop.r * tN + normBot.r * (1.f - tN);
            float pg = normTop.g * tN + normBot.g * (1.f - tN);
            float pb = normTop.b * tN + normBot.b * (1.f - tN);
            if (secP != nullptr) {
                float tA = 0.f;
                evalQuadStripT(verts[aBl], verts[aBr], verts[aTl], verts[aTr], px, py, tA);
                float const sr = secTop.r * tA + secBot.r * (1.f - tA);
                float const sg = secTop.g * tA + secBot.g * (1.f - tA);
                float const sb = secTop.b * tA + secBot.b * (1.f - tA);
                if (secP->blend == GradientBlendMode::Multiply) {
                    pr = std::clamp(pr * (sr / 255.f), 0.f, 255.f);
                    pg = std::clamp(pg * (sg / 255.f), 0.f, 255.f);
                    pb = std::clamp(pb * (sb / 255.f), 0.f, 255.f);
                } else {
                    pr = std::min(255.f, pr + sr);
                    pg = std::min(255.f, pg + sg);
                    pb = std::min(255.f, pb + sb);
                }
            }
            double const dr = pr - rgba[idx];
            double const dg = pg - rgba[idx + 1];
            double const db = pb - rgba[idx + 2];
            sse += dr * dr + dg * dg + db * db;
        }
    }
    if (opq == 0 || tot == 0) return {false, 0.0};
    return {true, sse};
}

} // namespace vertxvec

inline VertXBuildOutput buildVertXGeometry(VertXBuildInput const& input) {
    using namespace vertxvec;

    VertXBuildOutput out;
    if (input.width <= 0 || input.height <= 0 || input.frames.empty()) return out;

    int const W = input.width;
    int const H = input.height;
    std::size_t const frameCount = input.frames.size();
    bool const animated = frameCount > 1;
    std::size_t const animSpawnTriggers = animated
        ? (input.loop ? (frameCount + 1) : (frameCount - 1))
        : 0;

    int const budget = std::max(16, input.objectBudget);
    int const maxGroups = 8500;
    int const maxSimultaneousGradients = std::min(3500, std::max(16, budget / 2));

    // Build unified alpha mask & edge magnitude across all frames so animated frames share 1 mesh.
    std::vector<std::uint8_t> opaqueMask(static_cast<std::size_t>(W) * H, 0);
    std::vector<float> edgeMap(static_cast<std::size_t>(W) * H, 0.f);
    int minX = W, minY = H, maxX = -1, maxY = -1;
    std::size_t unionOpaque = 0;

    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            std::size_t const p = static_cast<std::size_t>(y) * W + x;
            bool isOpq = false;
            for (std::size_t f = 0; f < frameCount; ++f) {
                if (input.frames[f].rgba[p * 4 + 3] >= input.alphaThreshold) {
                    isOpq = true;
                    break;
                }
            }
            if (isOpq) {
                opaqueMask[p] = 1;
                ++unionOpaque;
                minX = std::min(minX, x);
                minY = std::min(minY, y);
                maxX = std::max(maxX, x + 1);
                maxY = std::max(maxY, y + 1);
            }
        }
    }
    if (unionOpaque == 0 || minX >= maxX || minY >= maxY) return out;

    bool const fullyOpaqueFrame0 = [&]() {
        if (minX != 0 || minY != 0 || maxX != W || maxY != H) return false;
        for (std::size_t p = 0; p < static_cast<std::size_t>(W) * H; ++p) {
            if (input.frames[0].rgba[p * 4 + 3] < input.alphaThreshold) return false;
        }
        return true;
    }();

    // Compute 3-channel RGB Sobel edge magnitude and Noble structure-tensor cornerness.
    std::vector<float> cornerMap(static_cast<std::size_t>(W) * H, 0.f);
    {
        auto rgbAt = [&](std::size_t f, int x, int y) -> RGBf {
            x = std::clamp(x, 0, W - 1);
            y = std::clamp(y, 0, H - 1);
            std::size_t const i = (static_cast<std::size_t>(y) * W + x) * 4;
            auto const& px = input.frames[f].rgba;
            return {static_cast<float>(px[i]), static_cast<float>(px[i + 1]), static_cast<float>(px[i + 2])};
        };
        std::vector<float> gxx(static_cast<std::size_t>(W) * H, 0.f);
        std::vector<float> gyy(static_cast<std::size_t>(W) * H, 0.f);
        std::vector<float> gxy(static_cast<std::size_t>(W) * H, 0.f);

        for (int y = minY; y < maxY; ++y) {
            for (int x = minX; x < maxX; ++x) {
                std::size_t const p = static_cast<std::size_t>(y) * W + x;
                if (!opaqueMask[p]) continue;
                float eMax = 0.f;
                double xxMax = 0.0, yyMax = 0.0, xyBest = 0.0;
                for (std::size_t f = 0; f < std::min<std::size_t>(frameCount, 4); ++f) {
                    RGBf const centerC = rgbAt(f, x, y);
                    auto sampleC = [&](int sx, int sy) -> RGBf {
                        if (sx < 0 || sy < 0 || sx >= W || sy >= H) return centerC;
                        auto const& px = input.frames[f].rgba;
                        if (px[(static_cast<std::size_t>(sy) * W + sx) * 4 + 3] < input.alphaThreshold) {
                            return centerC;
                        }
                        return rgbAt(f, sx, sy);
                    };
                    RGBf const tl = sampleC(x - 1, y - 1), tc = sampleC(x, y - 1), tr = sampleC(x + 1, y - 1);
                    RGBf const ml = sampleC(x - 1, y),                             mr = sampleC(x + 1, y);
                    RGBf const bl = sampleC(x - 1, y + 1), bc = sampleC(x, y + 1), br = sampleC(x + 1, y + 1);

                    float const gxR = (tr.r + 2.f * mr.r + br.r) - (tl.r + 2.f * ml.r + bl.r);
                    float const gyR = (bl.r + 2.f * bc.r + br.r) - (tl.r + 2.f * tc.r + tr.r);
                    float const gxG = (tr.g + 2.f * mr.g + br.g) - (tl.g + 2.f * ml.g + bl.g);
                    float const gyG = (bl.g + 2.f * bc.g + br.g) - (tl.g + 2.f * tc.g + tr.g);
                    float const gxB = (tr.b + 2.f * mr.b + br.b) - (tl.b + 2.f * ml.b + bl.b);
                    float const gyB = (bl.b + 2.f * bc.b + br.b) - (tl.b + 2.f * tc.b + tr.b);

                    double const xx = static_cast<double>(gxR) * gxR + static_cast<double>(gxG) * gxG + static_cast<double>(gxB) * gxB;
                    double const yy = static_cast<double>(gyR) * gyR + static_cast<double>(gyG) * gyG + static_cast<double>(gyB) * gyB;
                    double const xy = static_cast<double>(gxR) * gyR + static_cast<double>(gxG) * gyG + static_cast<double>(gxB) * gyB;
                    float const mag = std::sqrt(static_cast<float>((xx + yy) / 3.0));
                    if (mag > eMax) {
                        eMax = mag;
                        xxMax = xx; yyMax = yy; xyBest = xy;
                    }
                }
                edgeMap[p] = eMax;
                gxx[p] = static_cast<float>(xxMax);
                gyy[p] = static_cast<float>(yyMax);
                gxy[p] = static_cast<float>(xyBest);
            }
        }

        for (int y = minY + 1; y + 1 < maxY; ++y) {
            for (int x = minX + 1; x + 1 < maxX; ++x) {
                std::size_t const p = static_cast<std::size_t>(y) * W + x;
                if (!opaqueMask[p]) continue;
                double sxx = 0.0, syy = 0.0, sxy = 0.0;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        std::size_t const np = static_cast<std::size_t>(y + dy) * W + (x + dx);
                        sxx += gxx[np];
                        syy += gyy[np];
                        sxy += gxy[np];
                    }
                }
                double const det = sxx * syy - sxy * sxy;
                double const tr = sxx + syy + 1e-3;
                cornerMap[p] = static_cast<float>(std::max(0.0, det / tr));
            }
        }
    }

    // -----------------------------------------------------------------------
    // PASS 1: Contour Tracing + Feature Corners + Initial Delaunay Mesh
    // -----------------------------------------------------------------------
    DelaunayMesh mesh;
    mesh.init(minX, minY, maxX, maxY);

    // Budget for initial + refined vertices: leaner mesh allows Pass 4B + Pass 5 to build large quads.
    int const maxMeshVertices = std::clamp(
        (budget - static_cast<int>(animSpawnTriggers)) * 32 / 100,
        16,
        std::min(maxGroups - static_cast<int>(animSpawnTriggers),
            budget >= 8000 ? 1100 : (budget >= 3500 ? 740 : 440)));

    int const spanMax = std::max(maxX - minX, maxY - minY);
    float const minFeatureSpacing = input.sharpEdges
        ? std::max(2.3f, std::min(W, H) / 62.f)
        : std::max(2.9f, std::min(W, H) / 52.f);

    // Trace silhouette contour first so transparent sprites don't suffer edge collinearity rejections.
    float const contourEps = (spanMax <= 48)
        ? 0.90f
        : (input.sharpEdges ? 0.42f : 0.48f);
    float const contourSpacing = std::max(2.6f, std::min(W, H) / 48.f);
    auto contourPts = traceSilhouetteContours(opaqueMask, W, H, contourEps, contourSpacing);

    // Always insert the 4 outer bounding-box corners so super-triangle stripping
    // never discards concave exterior pockets. Mark transparent corners so contour
    // points near bbox edges aren't blocked by transparent exterior triangle checks.
    mesh.insertVertex(static_cast<float>(minX), static_cast<float>(minY));
    mesh.insertVertex(static_cast<float>(maxX), static_cast<float>(minY));
    mesh.insertVertex(static_cast<float>(maxX), static_cast<float>(maxY));
    mesh.insertVertex(static_cast<float>(minX), static_cast<float>(maxY));
    if (!opaqueMask[static_cast<std::size_t>(minY) * W + minX]) mesh.transparentFrameMask |= 1u;
    if (!opaqueMask[static_cast<std::size_t>(minY) * W + (maxX - 1)]) mesh.transparentFrameMask |= 2u;
    if (!opaqueMask[static_cast<std::size_t>(maxY - 1) * W + (maxX - 1)]) mesh.transparentFrameMask |= 4u;
    if (!opaqueMask[static_cast<std::size_t>(maxY - 1) * W + minX]) mesh.transparentFrameMask |= 8u;

    int const contourCap = std::max(12, maxMeshVertices * 42 / 100);
    for (std::size_t i = 0; i < contourPts.size() && static_cast<int>(mesh.verts.size()) - 3 < contourCap; ++i) {
        float const cx = fullyOpaqueFrame0
            ? contourPts[i].x
            : std::clamp(contourPts[i].x, static_cast<float>(minX) + 0.02f, static_cast<float>(maxX) - 0.02f);
        float const cy = fullyOpaqueFrame0
            ? contourPts[i].y
            : std::clamp(contourPts[i].y, static_cast<float>(minY) + 0.02f, static_cast<float>(maxY) - 0.02f);
        if (!mesh.hasCloseVertex(cx, cy, contourSpacing)) {
            mesh.insertVertex(cx, cy, 1.15f);
        }
    }

    // Sparse interior grid anchors only when spanMax >= 64.
    if (spanMax >= 64 && static_cast<int>(mesh.verts.size()) - 3 < maxMeshVertices / 2) {
        int const step = std::max(24, spanMax / 3);
        for (int y = minY + step; y <= maxY - step / 2; y += step) {
            for (int x = minX + step; x <= maxX - step / 2; x += step) {
                if (static_cast<int>(mesh.verts.size()) - 3 >= maxMeshVertices / 2) break;
                if (opaqueMask[static_cast<std::size_t>(y) * W + x] &&
                    !mesh.hasCloseVertex(static_cast<float>(x), static_cast<float>(y), contourSpacing)) {
                    mesh.insertVertex(static_cast<float>(x), static_cast<float>(y));
                }
            }
        }
    }

    // Structural corner seeds from Noble structure-tensor maxima (fallback to RGB edge maxima if sparse).
    {
        struct EdgeCand { float x, y, mag; };
        std::vector<EdgeCand> cornerCands;
        std::vector<EdgeCand> edgeCands;
        for (int y = minY + 1; y + 1 < maxY; ++y) {
            for (int x = minX + 1; x + 1 < maxX; ++x) {
                std::size_t const p = static_cast<std::size_t>(y) * W + x;
                float const em = edgeMap[p];
                float const cm = cornerMap[p];
                if (cm > 4500.f && em > 65.f) {
                    bool isMax = true;
                    int strictlySmaller = 0;
                    for (int dy = -1; dy <= 1 && isMax; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0) continue;
                            float const ncm = cornerMap[static_cast<std::size_t>(y + dy) * W + (x + dx)];
                            if (ncm > cm) isMax = false;
                            else if (ncm < cm * 0.99f) ++strictlySmaller;
                        }
                    }
                    if (isMax && strictlySmaller >= 1) cornerCands.push_back({x + 0.5f, y + 0.5f, cm});
                }
                if (em > 110.f) {
                    bool isMax = true;
                    int strictlySmaller = 0;
                    for (int dy = -1; dy <= 1 && isMax; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0) continue;
                            float const nem = edgeMap[static_cast<std::size_t>(y + dy) * W + (x + dx)];
                            if (nem > em) isMax = false;
                            else if (nem < em * 0.99f) ++strictlySmaller;
                        }
                    }
                    if (isMax && strictlySmaller >= 1) edgeCands.push_back({x + 0.5f, y + 0.5f, em});
                }
            }
        }
        std::sort(cornerCands.begin(), cornerCands.end(), [](auto const& a, auto const& b) { return a.mag > b.mag; });
        std::sort(edgeCands.begin(), edgeCands.end(), [](auto const& a, auto const& b) { return a.mag > b.mag; });

        int const edgeSeedCap = std::max(4, maxMeshVertices * 14 / 100);
        float const edgeMinDist = std::max(5.0f, static_cast<float>(spanMax) / 26.f);
        int insertedEdge = 0;
        for (auto const& c : cornerCands) {
            if (insertedEdge >= edgeSeedCap ||
                static_cast<int>(mesh.verts.size()) - 3 >= maxMeshVertices * 55 / 100) {
                break;
            }
            if (!mesh.hasCloseVertex(c.x, c.y, edgeMinDist)) {
                if (mesh.insertVertex(c.x, c.y) >= 0) ++insertedEdge;
            }
        }
        if (insertedEdge < 4) {
            for (auto const& c : edgeCands) {
                if (insertedEdge >= edgeSeedCap ||
                    static_cast<int>(mesh.verts.size()) - 3 >= maxMeshVertices * 55 / 100) {
                    break;
                }
                if (!mesh.hasCloseVertex(c.x, c.y, edgeMinDist)) {
                    if (mesh.insertVertex(c.x, c.y) >= 0) ++insertedEdge;
                }
            }
        }
    }

    // Silhouette-separating tie-break flip helper (when strictlyDelaunayOnly is true,
    // only flips co-circular pairs so Pass 2 Bowyer-Watson stays strictly Delaunay).
    auto runSilhouetteFlip = [&](bool strictlyDelaunayOnly) {
        auto triAlphaImpurity = [&](int i0, int i1, int i2) -> int {
            auto const& p0 = mesh.verts[i0];
            auto const& p1 = mesh.verts[i1];
            auto const& p2 = mesh.verts[i2];
            double const area2 = orient2d(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y);
            if (std::abs(area2) < 1e-4) return 0;
            double const invA = 1.0 / area2;
            int const x0 = std::max(0, static_cast<int>(std::floor(std::min({p0.x, p1.x, p2.x}))));
            int const x1 = std::min(W - 1, static_cast<int>(std::ceil(std::max({p0.x, p1.x, p2.x}))));
            int const y0 = std::max(0, static_cast<int>(std::floor(std::min({p0.y, p1.y, p2.y}))));
            int const y1 = std::min(H - 1, static_cast<int>(std::ceil(std::max({p0.y, p1.y, p2.y}))));
            int opq = 0, tot = 0;
            int const step = (x1 - x0 + 1) * (y1 - y0 + 1) > 900 ? 2 : 1;
            for (int y = y0; y <= y1; y += step) {
                double const py = y + 0.5;
                for (int x = x0; x <= x1; x += step) {
                    double const px = x + 0.5;
                    double const w0 = orient2d(p1.x, p1.y, p2.x, p2.y, px, py) * invA;
                    double const w1 = orient2d(p2.x, p2.y, p0.x, p0.y, px, py) * invA;
                    double const w2 = 1.0 - w0 - w1;
                    if (w0 < -1e-4 || w1 < -1e-4 || w2 < -1e-4) continue;
                    ++tot;
                    if (opaqueMask[static_cast<std::size_t>(y) * W + x]) ++opq;
                }
            }
            return std::min(opq, tot - opq) * step * step;
        };

        std::unordered_map<std::uint64_t, std::vector<std::size_t>> preEdges;
        for (std::size_t i = 0; i < mesh.tris.size(); ++i) {
            auto const& t = mesh.tris[i];
            if (!t.alive || t.v[0] < 3 || t.v[1] < 3 || t.v[2] < 3) continue;
            preEdges[meshEdgeKey(t.v[0], t.v[1])].push_back(i);
            preEdges[meshEdgeKey(t.v[1], t.v[2])].push_back(i);
            preEdges[meshEdgeKey(t.v[2], t.v[0])].push_back(i);
        }
        std::vector<std::uint8_t> touched(mesh.tris.size(), 0);
        for (auto const& [ek, list] : preEdges) {
            if (list.size() != 2) continue;
            if (touched[list[0]] || touched[list[1]]) continue;
            auto& t1 = mesh.tris[list[0]];
            auto& t2 = mesh.tris[list[1]];
            if (!t1.alive || !t2.alive) continue;
            int a = -1, b = -1, c = -1, d = -1;
            for (int k = 0; k < 3; ++k) {
                int const vk = t1.v[k];
                if (vk == t2.v[0] || vk == t2.v[1] || vk == t2.v[2]) {
                    if (b < 0) b = vk; else c = vk;
                } else a = vk;
            }
            for (int k = 0; k < 3; ++k) {
                if (t2.v[k] != b && t2.v[k] != c) { d = t2.v[k]; break; }
            }
            if (a < 0 || b < 0 || c < 0 || d < 0 || a == d) continue;
            std::array<int, 4> cyc{};
            if (!checkConvexQuad(mesh.verts, a, b, c, d, cyc)) continue;
            int const qA = cyc[0], qB = cyc[1], qD = cyc[2], qC = cyc[3];
            auto const& vA = mesh.verts[qA];
            auto const& vB = mesh.verts[qB];
            auto const& vD = mesh.verts[qD];
            auto const& vC = mesh.verts[qC];
            if (strictlyDelaunayOnly &&
                (inCircumcircle(vA.x, vA.y, vB.x, vB.y, vD.x, vD.y, vC.x, vC.y) ||
                 inCircumcircle(vA.x, vA.y, vD.x, vD.y, vC.x, vC.y, vB.x, vB.y))) {
                continue;
            }
            if (triMinAltitude(vA.x, vA.y, vB.x, vB.y, vD.x, vD.y) < 1.5f ||
                triMinAltitude(vA.x, vA.y, vD.x, vD.y, vC.x, vC.y) < 1.5f) {
                continue;
            }
            int const oldImp = triAlphaImpurity(t1.v[0], t1.v[1], t1.v[2]) +
                               triAlphaImpurity(t2.v[0], t2.v[1], t2.v[2]);
            int const newImp = triAlphaImpurity(qA, qB, qD) +
                               triAlphaImpurity(qA, qD, qC);
            if (newImp + 8 < oldImp) {
                t1.v[0] = qA; t1.v[1] = qB; t1.v[2] = qD;
                t2.v[0] = qA; t2.v[1] = qD; t2.v[2] = qC;
                touched[list[0]] = 1;
                touched[list[1]] = 1;
            }
        }
    };
    runSilhouetteFlip(true);

    // -----------------------------------------------------------------------
    // PASS 2: Iterative Coarse-to-Fine Error-Driven Delaunay Refinement
    // -----------------------------------------------------------------------
    auto const& refRgba = input.frames[0].rgba;
    std::unordered_map<std::uint64_t, TriFit> triFitCache;
    auto triKey = [](int a, int b, int c) -> std::uint64_t {
        std::array<int, 3> s{a, b, c};
        std::sort(s.begin(), s.end());
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(s[0])) << 42) |
               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(s[1])) << 21) |
               static_cast<std::uint64_t>(static_cast<std::uint32_t>(s[2]));
    };

    std::vector<TriFit> triFits;
    auto recomputeFits = [&](int strideHint, bool computeWorst) {
        triFits.resize(mesh.tris.size());
        for (std::size_t i = 0; i < mesh.tris.size(); ++i) {
            auto const& t = mesh.tris[i];
            if (!t.alive || t.v[0] < 3 || t.v[1] < 3 || t.v[2] < 3) {
                triFits[i] = {};
                continue;
            }
            std::uint64_t const tk = triKey(t.v[0], t.v[1], t.v[2]);
            auto it = triFitCache.find(tk);
            if (it != triFitCache.end()) {
                triFits[i] = it->second;
                continue;
            }
            std::array<GradientVertex, 3> pts{mesh.verts[t.v[0]], mesh.verts[t.v[1]], mesh.verts[t.v[2]]};
            TriFit tf = evaluateTri1D(pts, refRgba, W, H, input.alphaThreshold, strideHint, computeWorst);
            triFitCache.emplace(tk, tf);
            triFits[i] = tf;
        }
    };

    double const targetGlobalSim = input.sharpEdges ? 98.2 : 97.5;
    for (int round = 0; round < 36; ++round) {
        if (static_cast<int>(mesh.verts.size()) - 3 >= maxMeshVertices) break;
        float roundSpacing = minFeatureSpacing;
        float roundMinAlt = 2.0f;
        int maxPerRound = 28;
        if (round < 8) {
            roundSpacing = std::max(5.2f, static_cast<float>(spanMax) / 24.f);
            roundMinAlt = 2.6f;
            maxPerRound = 24;
        } else if (round < 20) {
            roundSpacing = std::max(3.6f, static_cast<float>(spanMax) / 38.f);
            roundMinAlt = 2.1f;
            maxPerRound = 28;
        }

        mesh.compactDeadTris();
        recomputeFits(2, true);

        double totalSse = 0.0;
        double totalOpq = 0.0;
        int mixedTris = 0;
        int activeTris = 0;
        struct ErrTri { double err; std::size_t idx; };
        std::vector<ErrTri> highErr;

        for (std::size_t i = 0; i < mesh.tris.size(); ++i) {
            auto const& tf = triFits[i];
            if (!tf.active) {
                if (tf.opaqueCount >= 2 && tf.hasWorst) {
                    auto const& t = mesh.tris[i];
                    auto const& v0 = mesh.verts[t.v[0]];
                    auto const& v1 = mesh.verts[t.v[1]];
                    auto const& v2 = mesh.verts[t.v[2]];
                    if (triMinAltitude(v0.x, v0.y, v1.x, v1.y, v2.x, v2.y) >= 1.4f) {
                        highErr.push_back({tf.sse, i});
                        ++mixedTris;
                    }
                }
                continue;
            }
            ++activeTris;
            totalSse += tf.sse;
            totalOpq += tf.opaqueCount;
            if (tf.opaqueCount < tf.totalCount * 0.85) ++mixedTris;

            auto const& t = mesh.tris[i];
            auto const& v0 = mesh.verts[t.v[0]];
            auto const& v1 = mesh.verts[t.v[1]];
            auto const& v2 = mesh.verts[t.v[2]];
            float const alt = triMinAltitude(v0.x, v0.y, v1.x, v1.y, v2.x, v2.y);
            float const bw = std::max({v0.x, v1.x, v2.x}) - std::min({v0.x, v1.x, v2.x});
            float const bh = std::max({v0.y, v1.y, v2.y}) - std::min({v0.y, v1.y, v2.y});
            if (alt < roundMinAlt || std::max(bw, bh) < roundSpacing * 0.95f) continue;

            double const rms = std::sqrt(tf.sse / std::max(1.0, 3.0 * tf.opaqueCount));
            if (tf.opaqueCount >= tf.totalCount * 0.90 &&
                (rms < (input.sharpEdges ? 2.8 : 3.6) || tf.sse < (input.sharpEdges ? 220.0 : 340.0))) {
                continue;
            }
            if (input.enable2DAdditive && tf.opaqueCount >= tf.totalCount * 0.90 && tf.opaqueCount >= 16) {
                auto const g2 = evaluateTriGouraud(
                    {v0, v1, v2}, refRgba, W, H, input.alphaThreshold);
                if (g2.valid) {
                    double const gRms = std::sqrt(g2.sse / std::max(1.0, 3.0 * tf.opaqueCount));
                    if (gRms < 4.0) continue;
                }
                auto const gm = evaluateTriGouraudMultiply(
                    {v0, v1, v2}, refRgba, W, H, input.alphaThreshold);
                if (gm.valid) {
                    double const mRms = std::sqrt(gm.sse / std::max(1.0, 3.0 * tf.opaqueCount));
                    if (mRms < 4.0) continue;
                }
            }
            if (tf.hasWorst) highErr.push_back({tf.sse, i});
        }

        if (totalOpq > 0.0) {
            double const globalRms = std::sqrt(totalSse / (3.0 * totalOpq));
            double const globalSim = 100.0 * (1.0 - globalRms / 255.0);
            if (globalSim >= targetGlobalSim && mixedTris * 60 <= std::max(1, activeTris)) {
                break;
            }
        }
        if (highErr.empty()) {
            if (round < 8) { round = 7; continue; }
            if (round < 20) { round = 19; continue; }
            break;
        }

        std::sort(highErr.begin(), highErr.end(), [](auto const& a, auto const& b) { return a.err > b.err; });
        int inserted = 0;
        for (auto const& he : highErr) {
            if (inserted >= maxPerRound || static_cast<int>(mesh.verts.size()) - 3 >= maxMeshVertices) break;
            auto const& tf = triFits[he.idx];
            auto const& t = mesh.tris[he.idx];
            auto const& p0 = mesh.verts[t.v[0]];
            auto const& p1 = mesh.verts[t.v[1]];
            auto const& p2 = mesh.verts[t.v[2]];

            float const centX = (p0.x + p1.x + p2.x) / 3.f;
            float const centY = (p0.y + p1.y + p2.y) / 3.f;

            // Try centroid-nudged worst-error point first, then centroid, then longest-edge midpoint.
            std::array<GradientVertex, 3> cands{};
            float const clampMinX = fullyOpaqueFrame0 ? static_cast<float>(minX) : static_cast<float>(minX) + 0.02f;
            float const clampMaxX = fullyOpaqueFrame0 ? static_cast<float>(maxX) : static_cast<float>(maxX) - 0.02f;
            float const clampMinY = fullyOpaqueFrame0 ? static_cast<float>(minY) : static_cast<float>(minY) + 0.02f;
            float const clampMaxY = fullyOpaqueFrame0 ? static_cast<float>(maxY) : static_cast<float>(maxY) - 0.02f;
            cands[0] = {
                std::clamp(0.9f * tf.worstX + 0.1f * centX, clampMinX, clampMaxX),
                std::clamp(0.9f * tf.worstY + 0.1f * centY, clampMinY, clampMaxY)
            };
            cands[1] = {centX, centY};
            float const d01 = std::hypot(p1.x - p0.x, p1.y - p0.y);
            float const d12 = std::hypot(p2.x - p1.x, p2.y - p1.y);
            float const d20 = std::hypot(p0.x - p2.x, p0.y - p2.y);
            if (d01 >= d12 && d01 >= d20) cands[2] = {0.5f * (p0.x + p1.x), 0.5f * (p0.y + p1.y)};
            else if (d12 >= d20) cands[2] = {0.5f * (p1.x + p2.x), 0.5f * (p1.y + p2.y)};
            else cands[2] = {0.5f * (p2.x + p0.x), 0.5f * (p2.y + p0.y)};

            for (auto const& cand : cands) {
                if (!mesh.hasCloseVertex(cand.x, cand.y, roundSpacing)) {
                    if (mesh.insertVertex(cand.x, cand.y) >= 0) {
                        ++inserted;
                        break;
                    }
                }
            }
        }
        if (inserted == 0) {
            if (round < 8) { round = 7; continue; }
            if (round < 20) { round = 19; continue; }
            break;
        }
    }

    runSilhouetteFlip(false);
    mesh.stripSuperTriangle();
    if (mesh.tris.empty()) return out;

    // Build ActiveMeshTri list of active triangles touching opaque content.
    // Track vertices touching any inactive (transparent) triangle so Pass 4 never shrinks silhouettes inward.
    std::vector<std::uint8_t> pinnedBoundary(mesh.verts.size(), 0);
    for (std::size_t vi = 0; vi < mesh.verts.size(); ++vi) {
        auto const& v = mesh.verts[vi];
        if (v.x < minX - 0.01f || v.x > maxX + 0.01f || v.y < minY - 0.01f || v.y > maxY + 0.01f) {
            pinnedBoundary[vi] = 1;
        }
    }
    std::vector<ActiveMeshTri> activeMesh;
    activeMesh.reserve(mesh.tris.size());
    for (auto const& t : mesh.tris) {
        std::array<GradientVertex, 3> pts{mesh.verts[t.v[0]], mesh.verts[t.v[1]], mesh.verts[t.v[2]]};
        float const bw = std::max({pts[0].x, pts[1].x, pts[2].x}) - std::min({pts[0].x, pts[1].x, pts[2].x});
        float const bh = std::max({pts[0].y, pts[1].y, pts[2].y}) - std::min({pts[0].y, pts[1].y, pts[2].y});
        if (bw <= 1.15f || bh <= 1.15f) {
            pinnedBoundary[t.v[0]] = 1;
            pinnedBoundary[t.v[1]] = 1;
            pinnedBoundary[t.v[2]] = 1;
            continue;
        }
        auto tf = evaluateTri1D(pts, refRgba, W, H, input.alphaThreshold, 1, false, true);
        if (!tf.active) {
            pinnedBoundary[t.v[0]] = 1;
            pinnedBoundary[t.v[1]] = 1;
            pinnedBoundary[t.v[2]] = 1;
            continue;
        }
        // Ensure positive orientation.
        if (orient2d(pts[0].x, pts[0].y, pts[1].x, pts[1].y, pts[2].x, pts[2].y) < 0.0) {
            ActiveMeshTri amt{{t.v[0], t.v[2], t.v[1]}, tf, true};
            activeMesh.push_back(amt);
        } else {
            ActiveMeshTri amt{{t.v[0], t.v[1], t.v[2]}, tf, true};
            activeMesh.push_back(amt);
        }
    }
    if (activeMesh.empty()) return out;

    // Also pin vertices on outer bounding-box edges when they have fewer than 4 active incident tris
    // or sit directly on the alpha boundary.
    {
        std::unordered_map<std::uint64_t, int> edgeIncident;
        edgeIncident.reserve(activeMesh.size() * 2);
        for (auto const& t : activeMesh) {
            edgeIncident[meshEdgeKey(t.v[0], t.v[1])] += 1;
            edgeIncident[meshEdgeKey(t.v[1], t.v[2])] += 1;
            edgeIncident[meshEdgeKey(t.v[2], t.v[0])] += 1;
        }
        for (auto const& [ek, cnt] : edgeIncident) {
            if (cnt < 2) {
                int const u = static_cast<int>(ek >> 32);
                int const v = static_cast<int>(ek & 0xFFFFFFFFu);
                pinnedBoundary[u] = 1;
                pinnedBoundary[v] = 1;
            }
        }
    }

    // -----------------------------------------------------------------------
    // PASS 3: Data-Dependent Edge Flipping
    // -----------------------------------------------------------------------
    auto runEdgeFlipSweep = [&](int sweeps) {
        for (int sweep = 0; sweep < sweeps; ++sweep) {
            std::unordered_map<std::uint64_t, std::vector<std::size_t>> edgeTris;
            edgeTris.reserve(activeMesh.size() * 2);
            for (std::size_t i = 0; i < activeMesh.size(); ++i) {
                if (!activeMesh[i].alive) continue;
                auto const& v = activeMesh[i].v;
                edgeTris[meshEdgeKey(v[0], v[1])].push_back(i);
                edgeTris[meshEdgeKey(v[1], v[2])].push_back(i);
                edgeTris[meshEdgeKey(v[2], v[0])].push_back(i);
            }

            std::vector<std::uint8_t> touched(activeMesh.size(), 0);
            int flips = 0;
            for (auto const& [ek, list] : edgeTris) {
                if (list.size() != 2) continue;
                std::size_t const i1 = list[0], i2 = list[1];
                if (touched[i1] || touched[i2]) continue;
                auto& t1 = activeMesh[i1];
                auto& t2 = activeMesh[i2];
                if (!t1.alive || !t2.alive) continue;

                // Find shared edge (b, c) and opposite vertices a (in t1), d (in t2).
                int a = -1, b = -1, c = -1, d = -1;
                for (int k = 0; k < 3; ++k) {
                    int const vk = t1.v[k];
                    if (vk == t2.v[0] || vk == t2.v[1] || vk == t2.v[2]) {
                        if (b < 0) b = vk; else c = vk;
                    } else {
                        a = vk;
                    }
                }
                for (int k = 0; k < 3; ++k) {
                    if (t2.v[k] != b && t2.v[k] != c) { d = t2.v[k]; break; }
                }
                if (a < 0 || b < 0 || c < 0 || d < 0 || a == d) continue;

                std::array<int, 4> cyc{};
                if (!checkConvexQuad(mesh.verts, a, b, c, d, cyc)) continue;
                // cyc = {A, B, D, C}; flipped edge is A-D -> triangles (A, B, D) and (A, D, C).
                int const qA = cyc[0], qB = cyc[1], qD = cyc[2], qC = cyc[3];
                auto const& vA = mesh.verts[qA];
                auto const& vB = mesh.verts[qB];
                auto const& vD = mesh.verts[qD];
                auto const& vC = mesh.verts[qC];
                if (triMinAltitude(vA.x, vA.y, vB.x, vB.y, vD.x, vD.y) < 1.6f ||
                    triMinAltitude(vA.x, vA.y, vD.x, vD.y, vC.x, vC.y) < 1.6f) {
                    continue;
                }

                auto f1 = evaluateTri1D({vA, vB, vD}, refRgba, W, H, input.alphaThreshold, 1, false);
                auto f2 = evaluateTri1D({vA, vD, vC}, refRgba, W, H, input.alphaThreshold, 1, false);
                if (!f1.active || !f2.active) continue;

                double const oldSse = t1.fit.sse + t2.fit.sse;
                double const newSse = f1.sse + f2.sse;
                if (newSse + 25.0 < oldSse) {
                    t1.v[0] = qA; t1.v[1] = qB; t1.v[2] = qD; t1.fit = f1;
                    t2.v[0] = qA; t2.v[1] = qD; t2.v[2] = qC; t2.fit = f2;
                    touched[i1] = 1;
                    touched[i2] = 1;
                    ++flips;
                }
            }
            if (flips == 0) break;
        }
    };
    runEdgeFlipSweep(4);

    // -----------------------------------------------------------------------
    // PASS 4: Iterative Multi-Scale Vertex Position Relaxation + Cleanup Flips
    // -----------------------------------------------------------------------
    auto isCorner = [&](GradientVertex const& v) {
        bool const onX = std::abs(v.x - minX) < 0.05f || std::abs(v.x - maxX) < 0.05f;
        bool const onY = std::abs(v.y - minY) < 0.05f || std::abs(v.y - maxY) < 0.05f;
        return onX && onY;
    };
    float const relaxSpacing = spanMax < 48 ? 1.8f : 2.2f;
    auto pointToSegDist = [](GradientVertex p, GradientVertex a, GradientVertex b) -> float {
        double const vx = b.x - a.x, vy = b.y - a.y;
        double const wx = p.x - a.x, wy = p.y - a.y;
        double const len2 = vx * vx + vy * vy;
        if (len2 < 1e-6) return std::hypot(static_cast<float>(wx), static_cast<float>(wy));
        double const proj = wx * vx + wy * vy;
        if (proj < -0.05 * len2 || proj > 1.05 * len2) return 1e6f;
        return static_cast<float>(std::abs(orient2d(a.x, a.y, b.x, b.y, p.x, p.y)) / std::sqrt(len2));
    };

    auto runRelaxation = [&](std::initializer_list<float> scales, int postFlipSweeps) {
        std::vector<std::vector<std::size_t>> vTris(mesh.verts.size());

        for (float step : scales) {
            vTris.assign(mesh.verts.size(), {});
            for (std::size_t i = 0; i < activeMesh.size(); ++i) {
                if (!activeMesh[i].alive) continue;
                for (int k = 0; k < 3; ++k) vTris[activeMesh[i].v[k]].push_back(i);
            }
            for (std::size_t vi = 0; vi < mesh.verts.size(); ++vi) {
                auto const& star = vTris[vi];
                if (star.empty()) continue;
                GradientVertex const orig = mesh.verts[vi];
                if (isCorner(orig) || pinnedBoundary[vi]) continue;

                bool const pinX = std::abs(orig.x - minX) < 0.05f || std::abs(orig.x - maxX) < 0.05f;
                bool const pinY = std::abs(orig.y - minY) < 0.05f || std::abs(orig.y - maxY) < 0.05f;

                double curSse = 0.0;
                for (std::size_t ti : star) curSse += activeMesh[ti].fit.sse;
                if (curSse < 80.0) continue;

                constexpr int dx8[8] = {-1, 1, 0, 0, -1, 1, -1, 1};
                constexpr int dy8[8] = {0, 0, -1, 1, -1, -1, 1, 1};
                double bestSse = curSse * 0.99;
                GradientVertex bestPos = orig;
                std::vector<TriFit> bestFits(star.size());
                bool moved = false;

                for (int dir = 0; dir < 8; ++dir) {
                    if (pinX && dx8[dir] != 0) continue;
                    if (pinY && dy8[dir] != 0) continue;
                    float const nx = std::clamp(orig.x + dx8[dir] * step, static_cast<float>(minX), static_cast<float>(maxX));
                    float const ny = std::clamp(orig.y + dy8[dir] * step, static_cast<float>(minY), static_cast<float>(maxY));
                    if (std::abs(nx - orig.x) < 1e-3f && std::abs(ny - orig.y) < 1e-3f) continue;

                    mesh.verts[vi] = {nx, ny};
                    bool validStar = true;
                    double candSse = 0.0;
                    std::vector<TriFit> candFits(star.size());
                    for (std::size_t si = 0; si < star.size(); ++si) {
                        auto const& t = activeMesh[star[si]];
                        auto const& p0 = mesh.verts[t.v[0]];
                        auto const& p1 = mesh.verts[t.v[1]];
                        auto const& p2 = mesh.verts[t.v[2]];
                        if (orient2d(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) <= 1.0) {
                            validStar = false;
                            break;
                        }
                        if (triMinAltitude(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) < 1.6f) {
                            validStar = false;
                            break;
                        }
                        for (int k = 0; k < 3; ++k) {
                            if (static_cast<std::size_t>(t.v[k]) == vi) continue;
                            auto const& nb = mesh.verts[t.v[k]];
                            if (std::hypot(nb.x - nx, nb.y - ny) < relaxSpacing) {
                                validStar = false;
                                break;
                            }
                        }
                        if (!validStar) break;
                        candFits[si] = evaluateTri1D({p0, p1, p2}, refRgba, W, H, input.alphaThreshold, 1, false);
                        if (!candFits[si].active) {
                            validStar = false;
                            break;
                        }
                        candSse += candFits[si].sse;
                    }
                    if (validStar && candSse < bestSse) {
                        bestSse = candSse;
                        bestPos = {nx, ny};
                        bestFits = std::move(candFits);
                        moved = true;
                    }
                }
                if (moved) {
                    mesh.verts[vi] = bestPos;
                    for (std::size_t si = 0; si < star.size(); ++si) {
                        activeMesh[star[si]].fit = bestFits[si];
                    }
                } else {
                    mesh.verts[vi] = orig;
                }
            }
            if (postFlipSweeps > 0) runEdgeFlipSweep(postFlipSweeps);
        }
    };
    runRelaxation({3.0f, 1.5f, 0.75f, 0.35f}, 2);

    // -----------------------------------------------------------------------
    // PASS 4B: 3-Stage Multi-Pass Mesh Decimator (Edge Collapse + DP Star + Boundary)
    // -----------------------------------------------------------------------
    {
        auto buildVertexRing = [&](
            std::size_t vi,
            std::vector<std::size_t> const& star,
            std::vector<int>& outRing
        ) -> bool {
            outRing.clear();
            if (vi >= mesh.verts.size() || pinnedBoundary[vi]) return false;
            if (star.size() < 3 || star.size() > 10) return false;

            std::unordered_map<int, int> nextVert;
            int startV = -1;
            for (std::size_t ti : star) {
                auto const& t = activeMesh[ti];
                if (!t.alive) return false;
                int pos = -1;
                for (int k = 0; k < 3; ++k) {
                    if (t.v[k] == static_cast<int>(vi)) { pos = k; break; }
                }
                if (pos < 0) return false;
                int const u = t.v[(pos + 1) % 3];
                int const w = t.v[(pos + 2) % 3];
                if (nextVert.count(u)) return false;
                nextVert.emplace(u, w);
                if (startV < 0) startV = u;
            }
            int cur = startV;
            for (std::size_t step = 0; step < star.size(); ++step) {
                outRing.push_back(cur);
                auto it = nextVert.find(cur);
                if (it == nextVert.end()) return false;
                cur = it->second;
                if (step + 1 < star.size() && cur == startV) return false;
            }
            if (cur != startV) return false;

            double signedArea2 = 0.0;
            for (std::size_t i = 0; i < outRing.size(); ++i) {
                auto const& p0 = mesh.verts[outRing[i]];
                auto const& p1 = mesh.verts[outRing[(i + 1) % outRing.size()]];
                signedArea2 += static_cast<double>(p0.x) * p1.y - static_cast<double>(p1.x) * p0.y;
            }
            return signedArea2 > 1.0;
        };

        auto segProperIntersect = [](GradientVertex a, GradientVertex b, GradientVertex c, GradientVertex d) {
            double const o1 = orient2d(a.x, a.y, b.x, b.y, c.x, c.y);
            double const o2 = orient2d(a.x, a.y, b.x, b.y, d.x, d.y);
            double const o3 = orient2d(c.x, c.y, d.x, d.y, a.x, a.y);
            double const o4 = orient2d(c.x, c.y, d.x, d.y, b.x, b.y);
            return ((o1 > 1e-5 && o2 < -1e-5) || (o1 < -1e-5 && o2 > 1e-5)) &&
                   ((o3 > 1e-5 && o4 < -1e-5) || (o3 < -1e-5 && o4 > 1e-5));
        };

        auto pointInSimplePoly = [&](double px, double py, std::vector<int> const& ring) {
            bool inside = false;
            std::size_t const k = ring.size();
            for (std::size_t i = 0, j = k - 1; i < k; j = i++) {
                double const xi = mesh.verts[ring[i]].x, yi = mesh.verts[ring[i]].y;
                double const xj = mesh.verts[ring[j]].x, yj = mesh.verts[ring[j]].y;
                bool const intersect = ((yi > py) != (yj > py)) &&
                    (px < (xj - xi) * (py - yi) / ((yj - yi) + 1e-12) + xi);
                if (intersect) inside = !inside;
            }
            return inside;
        };

        auto triangulateStarOptimalDP = [&](
            std::vector<int> const& ring,
            std::vector<ActiveMeshTri>& outTris,
            double& outSse
        ) -> bool {
            int const k = static_cast<int>(ring.size());
            if (k < 3 || k > 10) return false;

            bool validChord[10][10]{};
            for (int a = 0; a < k; ++a) {
                for (int b = a + 2; b < k; ++b) {
                    if (a == 0 && b == k - 1) continue;
                    auto const& pa = mesh.verts[ring[a]];
                    auto const& pb = mesh.verts[ring[b]];
                    double const mx = 0.5 * (pa.x + pb.x);
                    double const my = 0.5 * (pa.y + pb.y);
                    if (!pointInSimplePoly(mx, my, ring)) continue;

                    bool hits = false;
                    for (int e = 0; e < k; ++e) {
                        int const e2 = (e + 1) % k;
                        if (e == a || e == b || e2 == a || e2 == b) continue;
                        if (segProperIntersect(pa, pb, mesh.verts[ring[e]], mesh.verts[ring[e2]])) {
                            hits = true;
                            break;
                        }
                    }
                    if (hits) continue;

                    double const len = std::hypot(pb.x - pa.x, pb.y - pa.y);
                    if (len < 1e-4) continue;
                    for (int r = 0; r < k; ++r) {
                        if (r == a || r == b) continue;
                        auto const& pr = mesh.verts[ring[r]];
                        double const cross = std::abs(orient2d(pa.x, pa.y, pb.x, pb.y, pr.x, pr.y)) / len;
                        double const dot = (pr.x - pa.x) * (pb.x - pa.x) + (pr.y - pa.y) * (pb.y - pa.y);
                        if (cross < 0.05 && dot >= -0.05 * len * len && dot <= 1.05 * len * len) {
                            hits = true;
                            break;
                        }
                    }
                    validChord[a][b] = !hits;
                    validChord[b][a] = !hits;
                }
            }

            double dp[10][10]{};
            int split[10][10]{};
            bool fitValid[10][10][10]{};
            TriFit fitCache[10][10][10]{};
            for (int i = 0; i < k; ++i) {
                for (int j = 0; j < k; ++j) {
                    dp[i][j] = std::numeric_limits<double>::infinity();
                    split[i][j] = -1;
                }
                if (i + 1 < k) dp[i][i + 1] = 0.0;
            }

            for (int gap = 2; gap < k; ++gap) {
                for (int i = 0; i + gap < k; ++i) {
                    int const j = i + gap;
                    bool const outerEdge = (i == 0 && j == k - 1);
                    if (!outerEdge && !validChord[i][j]) continue;

                    auto const& pi = mesh.verts[ring[i]];
                    auto const& pj = mesh.verts[ring[j]];
                    for (int m = i + 1; m < j; ++m) {
                        if (m > i + 1 && !validChord[i][m]) continue;
                        if (j > m + 1 && !validChord[m][j]) continue;
                        if (!std::isfinite(dp[i][m]) || !std::isfinite(dp[m][j])) continue;

                        auto const& pm = mesh.verts[ring[m]];
                        double const area2 = orient2d(pi.x, pi.y, pm.x, pm.y, pj.x, pj.y);
                        if (area2 <= 0.5) continue;
                        if (triMinAltitude(pi.x, pi.y, pm.x, pm.y, pj.x, pj.y) < 1.6f) continue;

                        double const invA = 1.0 / area2;
                        bool emptyTri = true;
                        for (int r = 0; r < k; ++r) {
                            if (r == i || r == m || r == j) continue;
                            auto const& pr = mesh.verts[ring[r]];
                            double const w0 = orient2d(pm.x, pm.y, pj.x, pj.y, pr.x, pr.y) * invA;
                            double const w1 = orient2d(pj.x, pj.y, pi.x, pi.y, pr.x, pr.y) * invA;
                            double const w2 = 1.0 - w0 - w1;
                            if (w0 >= -1e-4 && w1 >= -1e-4 && w2 >= -1e-4) {
                                emptyTri = false;
                                break;
                            }
                        }
                        if (!emptyTri) continue;

                        TriFit tf = evaluateTri1D({pi, pm, pj}, refRgba, W, H, input.alphaThreshold, 1, false);
                        if (!tf.active) continue;

                        double const cand = dp[i][m] + dp[m][j] + tf.sse;
                        if (cand < dp[i][j]) {
                            dp[i][j] = cand;
                            split[i][j] = m;
                            fitValid[i][m][j] = true;
                            fitCache[i][m][j] = tf;
                        }
                    }
                }
            }

            if (!std::isfinite(dp[0][k - 1])) return false;
            outSse = dp[0][k - 1];
            outTris.clear();
            auto reconstruct = [&](auto& self, int i, int j) -> void {
                if (j <= i + 1) return;
                int const m = split[i][j];
                if (m < 0 || !fitValid[i][m][j]) return;
                ActiveMeshTri nt;
                nt.v[0] = ring[i];
                nt.v[1] = ring[m];
                nt.v[2] = ring[j];
                nt.fit = fitCache[i][m][j];
                nt.alive = true;
                outTris.push_back(nt);
                self(self, i, m);
                self(self, m, j);
            };
            reconstruct(reconstruct, 0, k - 1);
            return static_cast<int>(outTris.size()) == k - 2;
        };

        auto buildVTris = [&](std::vector<std::vector<std::size_t>>& vTris) {
            vTris.assign(mesh.verts.size(), {});
            for (std::size_t i = 0; i < activeMesh.size(); ++i) {
                if (!activeMesh[i].alive) continue;
                for (int k = 0; k < 3; ++k) vTris[activeMesh[i].v[k]].push_back(i);
            }
        };

        for (int decSweep = 0; decSweep < 3; ++decSweep) {
            int totalCollapsed = 0;

            // --- Stage A: Interior Half-Edge Collapse (u + v -> p*) ---
            {
                std::vector<std::vector<std::size_t>> vTris;
                buildVTris(vTris);
                std::unordered_map<std::uint64_t, std::vector<std::size_t>> edgeTris;
                edgeTris.reserve(activeMesh.size() * 2);
                for (std::size_t i = 0; i < activeMesh.size(); ++i) {
                    if (!activeMesh[i].alive) continue;
                    auto const& v = activeMesh[i].v;
                    edgeTris[meshEdgeKey(v[0], v[1])].push_back(i);
                    edgeTris[meshEdgeKey(v[1], v[2])].push_back(i);
                    edgeTris[meshEdgeKey(v[2], v[0])].push_back(i);
                }

                struct EdgeCollapseCand {
                    int u, v;
                    std::size_t tL, tR;
                    double deltaSse;
                    GradientVertex bestPos;
                    std::vector<std::size_t> unionStar;
                    std::vector<std::size_t> surviving;
                    std::vector<TriFit> newFits;
                    std::vector<int> starVerts;
                };
                std::vector<EdgeCollapseCand> eCands;

                auto collectNeighbors = [&](int center, std::vector<std::size_t> const& trisList) {
                    std::vector<int> nbs;
                    for (std::size_t ti : trisList) {
                        for (int k = 0; k < 3; ++k) {
                            int const vk = activeMesh[ti].v[k];
                            if (vk != center) nbs.push_back(vk);
                        }
                    }
                    std::sort(nbs.begin(), nbs.end());
                    nbs.erase(std::unique(nbs.begin(), nbs.end()), nbs.end());
                    return nbs;
                };

                for (auto const& [ek, list] : edgeTris) {
                    if (list.size() != 2) continue;
                    std::size_t const tL = list[0], tR = list[1];
                    int const u = static_cast<int>(ek >> 32);
                    int const v = static_cast<int>(ek & 0xFFFFFFFFu);
                    if (pinnedBoundary[u] || pinnedBoundary[v]) continue;
                    if (isCorner(mesh.verts[u]) || isCorner(mesh.verts[v])) continue;

                    auto const nu = collectNeighbors(u, vTris[u]);
                    auto const nv = collectNeighbors(v, vTris[v]);
                    int commonCount = 0;
                    for (int wu : nu) {
                        if (wu == v) continue;
                        if (std::binary_search(nv.begin(), nv.end(), wu)) ++commonCount;
                    }
                    if (commonCount != 2) continue;

                    std::vector<std::size_t> unionStar = vTris[u];
                    unionStar.insert(unionStar.end(), vTris[v].begin(), vTris[v].end());
                    std::sort(unionStar.begin(), unionStar.end());
                    unionStar.erase(std::unique(unionStar.begin(), unionStar.end()), unionStar.end());
                    if (unionStar.size() < 3) continue;

                    bool badAlpha = false;
                    double oldSse = 0.0, starOpq = 0.0;
                    for (std::size_t ti : unionStar) {
                        auto const& tf = activeMesh[ti].fit;
                        if (tf.opaqueCount * 10 < tf.totalCount * 9) { badAlpha = true; break; }
                        oldSse += tf.sse;
                        starOpq += tf.opaqueCount;
                    }
                    if (badAlpha) continue;

                    std::vector<std::size_t> surviving;
                    surviving.reserve(unionStar.size() - 2);
                    for (std::size_t ti : unionStar) {
                        if (ti != tL && ti != tR) surviving.push_back(ti);
                    }
                    if (surviving.empty()) continue;

                    std::vector<int> starVerts;
                    for (int w : nu) if (w != v) starVerts.push_back(w);
                    for (int w : nv) if (w != u) starVerts.push_back(w);
                    std::sort(starVerts.begin(), starVerts.end());
                    starVerts.erase(std::unique(starVerts.begin(), starVerts.end()), starVerts.end());

                    GradientVertex const origU = mesh.verts[u];
                    GradientVertex const origV = mesh.verts[v];
                    std::array<GradientVertex, 3> posCands{
                        GradientVertex{0.5f * (origU.x + origV.x), 0.5f * (origU.y + origV.y)},
                        origU,
                        origV
                    };

                    double bestDelta = std::numeric_limits<double>::infinity();
                    GradientVertex bestPos = posCands[0];
                    std::vector<TriFit> bestFits;

                    for (auto const& candPos : posCands) {
                        bool tooClose = false;
                        for (int w : starVerts) {
                            if (std::hypot(mesh.verts[w].x - candPos.x, mesh.verts[w].y - candPos.y) < relaxSpacing) {
                                tooClose = true;
                                break;
                            }
                        }
                        if (tooClose) continue;

                        mesh.verts[u] = candPos;
                        mesh.verts[v] = candPos;
                        bool valid = true;
                        double newSse = 0.0;
                        std::vector<TriFit> candFits(surviving.size());
                        for (std::size_t si = 0; si < surviving.size(); ++si) {
                            auto const& t = activeMesh[surviving[si]];
                            auto const& p0 = mesh.verts[t.v[0]];
                            auto const& p1 = mesh.verts[t.v[1]];
                            auto const& p2 = mesh.verts[t.v[2]];
                            if (orient2d(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) <= 0.5 ||
                                triMinAltitude(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) < 1.6f) {
                                valid = false;
                                break;
                            }
                            candFits[si] = evaluateTri1D({p0, p1, p2}, refRgba, W, H, input.alphaThreshold, 1, false);
                            if (!candFits[si].active) {
                                valid = false;
                                break;
                            }
                            newSse += candFits[si].sse;
                        }
                        if (valid && (newSse - oldSse) < bestDelta) {
                            bestDelta = newSse - oldSse;
                            bestPos = candPos;
                            bestFits = std::move(candFits);
                        }
                    }
                    mesh.verts[u] = origU;
                    mesh.verts[v] = origV;

                    double const rdEdge = input.sharpEdges
                        ? std::max(220.0, starOpq * 11.0)
                        : std::max(420.0, starOpq * 20.0);
                    if (std::isfinite(bestDelta) && bestDelta <= rdEdge) {
                        eCands.push_back({u, v, tL, tR, bestDelta, bestPos,
                            std::move(unionStar), std::move(surviving), std::move(bestFits), std::move(starVerts)});
                    }
                }

                if (!eCands.empty()) {
                    std::sort(eCands.begin(), eCands.end(), [](auto const& a, auto const& b) {
                        return a.deltaSse < b.deltaSse;
                    });
                    std::vector<std::uint8_t> triTouched(activeMesh.size(), 0);
                    std::vector<std::uint8_t> vertTouched(mesh.verts.size(), 0);
                    int edgeCollapsed = 0;
                    for (auto const& c : eCands) {
                        if (vertTouched[c.u] || vertTouched[c.v]) continue;
                        bool conflict = false;
                        for (int w : c.starVerts) {
                            if (vertTouched[w]) { conflict = true; break; }
                        }
                        for (std::size_t ti : c.unionStar) {
                            if (triTouched[ti] || !activeMesh[ti].alive) { conflict = true; break; }
                        }
                        if (conflict) continue;

                        vertTouched[c.u] = 1;
                        vertTouched[c.v] = 1;
                        for (int w : c.starVerts) vertTouched[w] = 1;
                        for (std::size_t ti : c.unionStar) triTouched[ti] = 1;

                        mesh.verts[c.u] = c.bestPos;
                        activeMesh[c.tL].alive = false;
                        activeMesh[c.tR].alive = false;
                        for (std::size_t si = 0; si < c.surviving.size(); ++si) {
                            auto& st = activeMesh[c.surviving[si]];
                            for (int k = 0; k < 3; ++k) {
                                if (st.v[k] == c.v) st.v[k] = c.u;
                            }
                            st.fit = c.newFits[si];
                        }
                        ++edgeCollapsed;
                    }
                    if (edgeCollapsed > 0) {
                        std::erase_if(activeMesh, [](ActiveMeshTri const& t) { return !t.alive; });
                        totalCollapsed += edgeCollapsed;
                    }
                }
            }

            // --- Stage B: Interior Exact DP Star Ear-Clipping ---
            {
                std::vector<std::vector<std::size_t>> vTris;
                buildVTris(vTris);

                struct CollapseCand {
                    std::size_t vi;
                    double deltaSse;
                    std::vector<int> ring;
                    std::vector<std::size_t> oldTris;
                    std::vector<ActiveMeshTri> newTris;
                };
                std::vector<CollapseCand> cands;
                std::vector<int> ring;
                std::vector<ActiveMeshTri> newTris;

                for (std::size_t vi = 0; vi < mesh.verts.size(); ++vi) {
                    auto const& star = vTris[vi];
                    if (star.empty()) continue;
                    bool boundaryAlphaStar = false;
                    for (std::size_t ti : star) {
                        if (activeMesh[ti].fit.opaqueCount * 10 < activeMesh[ti].fit.totalCount * 9) {
                            boundaryAlphaStar = true;
                            break;
                        }
                    }
                    if (boundaryAlphaStar) continue;
                    if (!buildVertexRing(vi, star, ring)) continue;

                    double oldSse = 0.0, starOpq = 0.0;
                    for (std::size_t ti : star) {
                        oldSse += activeMesh[ti].fit.sse;
                        starOpq += activeMesh[ti].fit.opaqueCount;
                    }
                    double newSse = 0.0;
                    if (!triangulateStarOptimalDP(ring, newTris, newSse)) continue;

                    double const rdStar = input.sharpEdges
                        ? std::max(220.0, starOpq * 11.0)
                        : std::max(420.0, starOpq * 20.0);
                    double const deltaSse = newSse - oldSse;
                    if (deltaSse <= rdStar) {
                        cands.push_back({vi, deltaSse, ring, star, newTris});
                    }
                }

                if (!cands.empty()) {
                    std::sort(cands.begin(), cands.end(), [](auto const& a, auto const& b) {
                        return a.deltaSse < b.deltaSse;
                    });
                    std::vector<std::uint8_t> triTouched(activeMesh.size(), 0);
                    std::vector<std::uint8_t> vertTouched(mesh.verts.size(), 0);
                    int starCollapsed = 0;
                    for (auto& c : cands) {
                        if (vertTouched[c.vi]) continue;
                        bool conflict = false;
                        for (int rv : c.ring) {
                            if (vertTouched[rv]) { conflict = true; break; }
                        }
                        for (std::size_t ti : c.oldTris) {
                            if (ti >= triTouched.size() || triTouched[ti] || !activeMesh[ti].alive) {
                                conflict = true;
                                break;
                            }
                        }
                        if (conflict) continue;

                        vertTouched[c.vi] = 1;
                        for (int rv : c.ring) vertTouched[rv] = 1;
                        for (std::size_t ti : c.oldTris) {
                            triTouched[ti] = 1;
                            activeMesh[ti].alive = false;
                        }
                        activeMesh.insert(activeMesh.end(), c.newTris.begin(), c.newTris.end());
                        ++starCollapsed;
                    }
                    if (starCollapsed > 0) {
                        std::erase_if(activeMesh, [](ActiveMeshTri const& t) { return !t.alive; });
                        totalCollapsed += starCollapsed;
                    }
                }
            }

            // --- Stage C: Collinear Boundary Vertex Simplification ---
            {
                std::vector<std::vector<std::size_t>> vTris;
                buildVTris(vTris);
                std::unordered_map<std::uint64_t, int> edgeIncident;
                edgeIncident.reserve(activeMesh.size() * 2);
                for (auto const& t : activeMesh) {
                    if (!t.alive) continue;
                    edgeIncident[meshEdgeKey(t.v[0], t.v[1])] += 1;
                    edgeIncident[meshEdgeKey(t.v[1], t.v[2])] += 1;
                    edgeIncident[meshEdgeKey(t.v[2], t.v[0])] += 1;
                }

                struct BoundaryCand {
                    std::size_t vi;
                    double deltaSse;
                    std::vector<int> ring;
                    std::vector<std::size_t> oldTris;
                    std::vector<ActiveMeshTri> newTris;
                };
                std::vector<BoundaryCand> bCands;
                std::vector<int> ring;
                std::vector<ActiveMeshTri> newTris;

                for (std::size_t vi = 0; vi < mesh.verts.size(); ++vi) {
                    if (!pinnedBoundary[vi] || isCorner(mesh.verts[vi])) continue;
                    auto const& star = vTris[vi];
                    if (star.size() < 2 || star.size() > 7) continue;

                    std::unordered_map<int, int> nextVert;
                    std::unordered_map<int, int> inDeg;
                    bool fanOk = true;
                    for (std::size_t ti : star) {
                        auto const& t = activeMesh[ti];
                        if (!t.alive) { fanOk = false; break; }
                        int pos = -1;
                        for (int k = 0; k < 3; ++k) {
                            if (t.v[k] == static_cast<int>(vi)) { pos = k; break; }
                        }
                        if (pos < 0) { fanOk = false; break; }
                        int const u = t.v[(pos + 1) % 3];
                        int const w = t.v[(pos + 2) % 3];
                        if (nextVert.count(u)) { fanOk = false; break; }
                        nextVert.emplace(u, w);
                        inDeg[w] += 1;
                        inDeg.try_emplace(u, 0);
                    }
                    if (!fanOk) continue;

                    int startV = -1;
                    for (auto const& [vtx, deg] : inDeg) {
                        if (deg == 0) {
                            if (startV >= 0) { fanOk = false; break; }
                            startV = vtx;
                        } else if (deg != 1) {
                            fanOk = false;
                            break;
                        }
                    }
                    if (!fanOk || startV < 0) continue;

                    ring.clear();
                    int cur = startV;
                    ring.push_back(cur);
                    while (true) {
                        auto it = nextVert.find(cur);
                        if (it == nextVert.end()) break;
                        cur = it->second;
                        ring.push_back(cur);
                        if (ring.size() > star.size() + 1) { fanOk = false; break; }
                    }
                    if (!fanOk || ring.size() != star.size() + 1) continue;
                    int const endV = ring.back();
                    if (startV == endV) continue;

                    if (edgeIncident[meshEdgeKey(startV, static_cast<int>(vi))] != 1 ||
                        edgeIncident[meshEdgeKey(static_cast<int>(vi), endV)] != 1) {
                        continue;
                    }
                    if (pointToSegDist(mesh.verts[vi], mesh.verts[startV], mesh.verts[endV]) > 0.30f) continue;

                    double signedArea2 = 0.0;
                    for (std::size_t i = 0; i < ring.size(); ++i) {
                        auto const& p0 = mesh.verts[ring[i]];
                        auto const& p1 = mesh.verts[ring[(i + 1) % ring.size()]];
                        signedArea2 += static_cast<double>(p0.x) * p1.y - static_cast<double>(p1.x) * p0.y;
                    }
                    if (signedArea2 <= 1.0) continue;

                    double newSse = 0.0;
                    if (!triangulateStarOptimalDP(ring, newTris, newSse)) continue;

                    double oldSse = 0.0, starOpq = 0.0;
                    for (std::size_t ti : star) {
                        oldSse += activeMesh[ti].fit.sse;
                        starOpq += activeMesh[ti].fit.opaqueCount;
                    }
                    double const rdBnd = input.sharpEdges
                        ? std::max(140.0, starOpq * 8.0)
                        : std::max(260.0, starOpq * 14.0);
                    double const deltaSse = newSse - oldSse;
                    if (deltaSse <= rdBnd) {
                        bCands.push_back({vi, deltaSse, ring, star, newTris});
                    }
                }

                if (!bCands.empty()) {
                    std::sort(bCands.begin(), bCands.end(), [](auto const& a, auto const& b) {
                        return a.deltaSse < b.deltaSse;
                    });
                    std::vector<std::uint8_t> triTouched(activeMesh.size(), 0);
                    std::vector<std::uint8_t> vertTouched(mesh.verts.size(), 0);
                    int bndCollapsed = 0;
                    for (auto& c : bCands) {
                        if (vertTouched[c.vi]) continue;
                        bool conflict = false;
                        for (int rv : c.ring) {
                            if (vertTouched[rv]) { conflict = true; break; }
                        }
                        for (std::size_t ti : c.oldTris) {
                            if (ti >= triTouched.size() || triTouched[ti] || !activeMesh[ti].alive) {
                                conflict = true;
                                break;
                            }
                        }
                        if (conflict) continue;

                        vertTouched[c.vi] = 1;
                        for (int rv : c.ring) vertTouched[rv] = 1;
                        for (std::size_t ti : c.oldTris) {
                            triTouched[ti] = 1;
                            activeMesh[ti].alive = false;
                        }
                        activeMesh.insert(activeMesh.end(), c.newTris.begin(), c.newTris.end());
                        ++bndCollapsed;
                    }
                    if (bndCollapsed > 0) {
                        std::erase_if(activeMesh, [](ActiveMeshTri const& t) { return !t.alive; });
                        totalCollapsed += bndCollapsed;
                    }
                }
            }

            if (totalCollapsed == 0) break;
            runEdgeFlipSweep(2);
            runRelaxation({0.75f, 0.35f}, 1);
        }
    }

    auto isStrictConvexQuad = [&](std::array<int, 4> const& cyc) -> bool {
        for (int s = 0; s < 4; ++s) {
            for (int r = s + 1; r < 4; ++r) {
                if (cyc[s] == cyc[r]) return false;
            }
        }
        for (int i = 0; i < 4; ++i) {
            auto const& p0 = mesh.verts[cyc[i]];
            auto const& p1 = mesh.verts[cyc[(i + 1) % 4]];
            auto const& p2 = mesh.verts[cyc[(i + 2) % 4]];
            if (orient2d(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) <= 0.20) return false;
        }
        return true;
    };

    auto findDirEdge = [](ContinuousPatch const& p, int x, int y) -> int {
        int const nv = p.isTriangle ? 3 : 4;
        for (int k = 0; k < nv; ++k) {
            if (static_cast<int>(p.v[k]) == x && static_cast<int>(p.v[(k + 1) % nv]) == y) {
                return k;
            }
        }
        return -1;
    };

    // -----------------------------------------------------------------------
    // PASS 5: Greedy Convex Quad Merging + 2D Normal+Additive Upgrades (per frame)
    // -----------------------------------------------------------------------
    auto buildPatchesForFrame = [&](
        std::size_t frameIdx,
        int triggerCap,
        std::vector<ContinuousPatch>& outPatches
    ) {
        auto const& rgba = input.frames[frameIdx].rgba;
        std::vector<TriFit> fFits(activeMesh.size());
        for (std::size_t i = 0; i < activeMesh.size(); ++i) {
            auto const& t = activeMesh[i];
            fFits[i] = evaluateTri1D(
                {mesh.verts[t.v[0]], mesh.verts[t.v[1]], mesh.verts[t.v[2]]},
                rgba, W, H, input.alphaThreshold, 1, false, true);
        }

        // Candidate convex quad merges across shared edges of two active opaque triangles.
        struct QuadMergeCand {
            std::size_t t1 = 0, t2 = 0;
            std::array<int, 4> cyc{};
            bool isDirect2D = false;
            QuadFit qfit{};
            Quad2DFit q2d{};
            double weight = 0.0;
        };
        std::unordered_map<std::uint64_t, std::vector<std::size_t>> edgeTris;
        edgeTris.reserve(activeMesh.size() * 2);
        for (std::size_t i = 0; i < activeMesh.size(); ++i) {
            if (!fFits[i].active) continue;
            auto const& v = activeMesh[i].v;
            edgeTris[meshEdgeKey(v[0], v[1])].push_back(i);
            edgeTris[meshEdgeKey(v[1], v[2])].push_back(i);
            edgeTris[meshEdgeKey(v[2], v[0])].push_back(i);
        }

        std::vector<QuadMergeCand> cands;
        for (auto const& [ek, list] : edgeTris) {
            if (list.size() != 2) continue;
            std::size_t const i1 = list[0], i2 = list[1];
            auto const& t1 = activeMesh[i1];
            auto const& t2 = activeMesh[i2];
            int a = -1, b = -1, c = -1, d = -1;
            for (int k = 0; k < 3; ++k) {
                int const vk = t1.v[k];
                if (vk == t2.v[0] || vk == t2.v[1] || vk == t2.v[2]) {
                    if (b < 0) b = vk; else c = vk;
                } else {
                    a = vk;
                }
            }
            for (int k = 0; k < 3; ++k) {
                if (t2.v[k] != b && t2.v[k] != c) { d = t2.v[k]; break; }
            }
            if (a < 0 || b < 0 || c < 0 || d < 0 || a == d) continue;

            std::array<int, 4> cyc{};
            if (!checkConvexQuad(mesh.verts, a, b, c, d, cyc)) continue;
            std::array<GradientVertex, 4> const qPts{
                mesh.verts[cyc[0]], mesh.verts[cyc[1]], mesh.verts[cyc[2]], mesh.verts[cyc[3]]};
            auto const qfit = evaluateQuad1D(qPts, rgba, W, H, input.alphaThreshold);
            if (!qfit.valid) continue;

            double const triSse = fFits[i1].sse + fFits[i2].sse;
            double const maxAllowedSse = triSse * 1.38 + 82.0 * std::max(1, qfit.opaqueCount);
            if (qfit.sse <= maxAllowedSse) {
                double const w = 10000.0 - std::max(0.0, qfit.sse - triSse);
                cands.push_back({i1, i2, cyc, false, qfit, {}, w});
            } else if (input.enable2DAdditive && qfit.opaqueCount >= 8) {
                auto const q2a = evaluateQuad2D(qPts, rgba, W, H, input.alphaThreshold);
                auto const q2m = evaluateQuad2DMultiply(qPts, rgba, W, H, input.alphaThreshold);
                Quad2DFit best2 = q2a;
                if (q2m.valid && (!best2.valid || q2m.sse < best2.sse)) best2 = q2m;
                if (best2.valid && best2.sse <= std::max(
                        triSse * 1.45 + 90.0 * qfit.opaqueCount,
                        (qfit.opaqueCount >= 12 ? 160.0 : 0.0) * qfit.opaqueCount)) {
                    double const w = 6500.0 + std::clamp(triSse - best2.sse, -1000.0, 3000.0);
                    cands.push_back({i1, i2, cyc, true, qfit, best2, w});
                }
            }
        }

        // Step 5B: Maximum-Weight Matching with Augmenting Paths (up to length 7).
        std::size_t const nTri = activeMesh.size();
        struct AdjEdge { std::size_t candIdx; std::size_t other; };
        std::vector<std::vector<AdjEdge>> adj(nTri);
        std::vector<std::size_t> candOrder(cands.size());
        std::iota(candOrder.begin(), candOrder.end(), 0);
        std::sort(candOrder.begin(), candOrder.end(), [&](std::size_t a, std::size_t b) {
            return cands[a].weight > cands[b].weight;
        });
        for (std::size_t ci = 0; ci < cands.size(); ++ci) {
            adj[cands[ci].t1].push_back({ci, cands[ci].t2});
            adj[cands[ci].t2].push_back({ci, cands[ci].t1});
        }

        std::vector<int> partner(nTri, -1);
        std::vector<int> matchCand(nTri, -1);
        for (std::size_t ci : candOrder) {
            std::size_t const u = cands[ci].t1;
            std::size_t const v = cands[ci].t2;
            if (partner[u] < 0 && partner[v] < 0) {
                partner[u] = static_cast<int>(v);
                partner[v] = static_cast<int>(u);
                matchCand[u] = static_cast<int>(ci);
                matchCand[v] = static_cast<int>(ci);
            }
        }

        for (int augPass = 0; augPass < 4; ++augPass) {
            bool improved = false;
            std::vector<std::uint8_t> inStack(nTri, 0);
            for (std::size_t startU = 0; startU < nTri; ++startU) {
                if (!fFits[startU].active || partner[startU] >= 0 || adj[startU].empty()) continue;

                struct AugStep { std::size_t u, v, ci; };
                std::vector<AugStep> curPath;
                std::vector<AugStep> bestPath;
                double bestGain = 1e-3;

                auto dfs = [&](auto& self, std::size_t u, int depth, double gainSoFar) -> void {
                    for (auto const& e : adj[u]) {
                        std::size_t const v = e.other;
                        if (inStack[v]) continue;
                        double const wEdge = cands[e.candIdx].weight;
                        if (partner[v] < 0) {
                            double const totalGain = gainSoFar + wEdge;
                            if (totalGain > bestGain) {
                                bestGain = totalGain;
                                bestPath = curPath;
                                bestPath.push_back({u, v, e.candIdx});
                            }
                            continue;
                        }
                        if (depth >= 3) continue;
                        std::size_t const w = static_cast<std::size_t>(partner[v]);
                        if (inStack[w]) continue;
                        double const droppedW = cands[static_cast<std::size_t>(matchCand[v])].weight;
                        inStack[v] = 1;
                        inStack[w] = 1;
                        curPath.push_back({u, v, e.candIdx});
                        self(self, w, depth + 1, gainSoFar + wEdge - droppedW);
                        curPath.pop_back();
                        inStack[v] = 0;
                        inStack[w] = 0;
                    }
                };

                inStack[startU] = 1;
                dfs(dfs, startU, 0, 0.0);
                inStack[startU] = 0;

                if (!bestPath.empty()) {
                    for (auto const& st : bestPath) {
                        if (partner[st.v] >= 0) {
                            int const oldW = partner[st.v];
                            partner[oldW] = -1;
                            matchCand[oldW] = -1;
                        }
                    }
                    for (auto const& st : bestPath) {
                        partner[st.u] = static_cast<int>(st.v);
                        partner[st.v] = static_cast<int>(st.u);
                        matchCand[st.u] = static_cast<int>(st.ci);
                        matchCand[st.v] = static_cast<int>(st.ci);
                    }
                    improved = true;
                }
            }
            if (!improved) break;
        }

        // Emit unpaired B3 patches first so Step 5C can coalesce them cleanly,
        // holding direct-2D matches aside until Step 5C completes.
        std::vector<std::uint8_t> triConsumed(nTri, 0);
        std::vector<std::pair<ContinuousPatch, ContinuousPatch>> direct2D;
        for (std::size_t i = 0; i < nTri; ++i) {
            if (partner[i] < 0 || static_cast<int>(i) > partner[i]) continue;
            auto const& mc = cands[static_cast<std::size_t>(matchCand[i])];
            triConsumed[mc.t1] = 1;
            triConsumed[mc.t2] = 1;

            ContinuousPatch qp;
            qp.isTriangle = false;
            qp.v[0] = static_cast<std::uint32_t>(mc.cyc[0]);
            qp.v[1] = static_cast<std::uint32_t>(mc.cyc[1]);
            qp.v[2] = static_cast<std::uint32_t>(mc.cyc[2]);
            qp.v[3] = static_cast<std::uint32_t>(mc.cyc[3]);
            qp.blend = GradientBlendMode::Normal;
            qp.triggerLayer = kGradLayerB3;

            if (mc.isDirect2D) {
                qp.quadOrient = mc.q2d.normOrient;
                qp.topRgb = mc.q2d.normTop;
                qp.bottomRgb = mc.q2d.normBot;
                qp.areaWeight = std::max(1, mc.qfit.opaqueCount);
                qp.sse = mc.q2d.sse;

                ContinuousPatch sp = qp;
                sp.quadOrient = mc.q2d.addOrient;
                sp.topRgb = mc.q2d.addTop;
                sp.bottomRgb = mc.q2d.addBot;
                sp.blend = mc.q2d.secondBlend;
                sp.triggerLayer = kGradLayerB2;
                direct2D.push_back({qp, sp});
            } else {
                qp.quadOrient = mc.qfit.orientation;
                qp.topRgb = mc.qfit.topColor;
                qp.bottomRgb = mc.qfit.bottomColor;
                qp.areaWeight = std::max(1, mc.qfit.opaqueCount);
                qp.sse = mc.qfit.sse;
                outPatches.push_back(qp);
            }
        }

        for (std::size_t i = 0; i < nTri; ++i) {
            if (triConsumed[i] || !fFits[i].active) continue;
            ContinuousPatch tp;
            tp.isTriangle = true;
            tp.v[0] = static_cast<std::uint32_t>(activeMesh[i].v[0]);
            tp.v[1] = static_cast<std::uint32_t>(activeMesh[i].v[1]);
            tp.v[2] = static_cast<std::uint32_t>(activeMesh[i].v[2]);
            tp.apexNorm = fFits[i].apexChoice;
            tp.topRgb = fFits[i].apexColor;
            tp.bottomRgb = fFits[i].edgeColor;
            tp.blend = GradientBlendMode::Normal;
            tp.triggerLayer = kGradLayerB3;
            tp.areaWeight = std::max(1, fFits[i].opaqueCount);
            tp.sse = fFits[i].sse;
            outPatches.push_back(tp);
        }

        // Step 5C: Multi-Pass Quad-to-Quad & Quad+Tri Coalescing (zero cracks).
        for (int coalSweep = 0; coalSweep < 4; ++coalSweep) {
            std::unordered_map<std::uint64_t, std::vector<std::size_t>> pEdges;
            std::vector<int> vertDeg(mesh.verts.size(), 0);
            pEdges.reserve(outPatches.size() * 4);

            for (std::size_t i = 0; i < outPatches.size(); ++i) {
                auto const& cp = outPatches[i];
                int const nv = cp.isTriangle ? 3 : 4;
                for (int k = 0; k < nv; ++k) {
                    int const a = static_cast<int>(cp.v[k]);
                    int const b = static_cast<int>(cp.v[(k + 1) % nv]);
                    vertDeg[a] += 1;
                    pEdges[meshEdgeKey(a, b)].push_back(i);
                }
            }

            std::vector<std::uint8_t> alive(outPatches.size(), 1);
            std::vector<std::uint8_t> touched(outPatches.size(), 0);
            int merged = 0;

            for (auto const& [ek, list] : pEdges) {
                if (list.size() != 2) continue;
                std::size_t const i1 = list[0], i2 = list[1];
                if (!alive[i1] || !alive[i2] || touched[i1] || touched[i2]) continue;

                auto& p1 = outPatches[i1];
                auto& p2 = outPatches[i2];
                int const uEdge = static_cast<int>(ek >> 32);
                int const vEdge = static_cast<int>(ek & 0xFFFFFFFFu);

                if (!p1.isTriangle && !p2.isTriangle) {
                    int k1 = findDirEdge(p1, uEdge, vEdge);
                    int k2 = findDirEdge(p2, vEdge, uEdge);
                    if (k1 < 0 || k2 < 0) {
                        k1 = findDirEdge(p1, vEdge, uEdge);
                        k2 = findDirEdge(p2, uEdge, vEdge);
                    }
                    if (k1 < 0 || k2 < 0) continue;

                    int const u = static_cast<int>(p1.v[k1]);
                    int const v = static_cast<int>(p1.v[(k1 + 1) % 4]);
                    int const p1_0 = static_cast<int>(p1.v[(k1 + 2) % 4]);
                    int const p1_1 = static_cast<int>(p1.v[(k1 + 3) % 4]);
                    int const p2_2 = static_cast<int>(p2.v[(k2 + 2) % 4]);
                    int const p2_3 = static_cast<int>(p2.v[(k2 + 3) % 4]);

                    float const dU = pointToSegDist(mesh.verts[u], mesh.verts[p1_1], mesh.verts[p2_2]);
                    float const dV = pointToSegDist(mesh.verts[v], mesh.verts[p2_3], mesh.verts[p1_0]);
                    bool const crackSafe = (dU <= 0.05f && dV <= 0.05f);
                    if (!crackSafe) continue;

                    std::array<int, 4> const candCyc{p1_0, p1_1, p2_2, p2_3};
                    if (!isStrictConvexQuad(candCyc)) continue;
                    auto const qf = evaluateQuad1D(
                        {mesh.verts[candCyc[0]], mesh.verts[candCyc[1]], mesh.verts[candCyc[2]], mesh.verts[candCyc[3]]},
                        rgba, W, H, input.alphaThreshold);
                    if (!qf.valid) continue;

                    double const maxSse = (p1.sse + p2.sse) * 1.20 + 48.0 * std::max(1, qf.opaqueCount);
                    if (qf.sse <= maxSse) {
                        for (int s = 0; s < 4; ++s) p1.v[s] = static_cast<std::uint32_t>(candCyc[s]);
                        p1.quadOrient = qf.orientation;
                        p1.topRgb = qf.topColor;
                        p1.bottomRgb = qf.bottomColor;
                        p1.areaWeight = std::max(1, qf.opaqueCount);
                        p1.sse = qf.sse;
                        pinnedBoundary[u] = 1;
                        pinnedBoundary[v] = 1;
                        pinnedBoundary[p1_0] = 1;
                        pinnedBoundary[p1_1] = 1;
                        pinnedBoundary[p2_2] = 1;
                        pinnedBoundary[p2_3] = 1;
                        alive[i2] = 0;
                        touched[i1] = 1;
                        touched[i2] = 1;
                        ++merged;
                    }
                } else if (p1.isTriangle != p2.isTriangle) {
                    std::size_t qIdx = p1.isTriangle ? i2 : i1;
                    std::size_t tIdx = p1.isTriangle ? i1 : i2;
                    auto& pq = outPatches[qIdx];
                    auto& pt = outPatches[tIdx];

                    int k1 = findDirEdge(pq, uEdge, vEdge);
                    int k2 = findDirEdge(pt, vEdge, uEdge);
                    if (k1 < 0 || k2 < 0) {
                        k1 = findDirEdge(pq, vEdge, uEdge);
                        k2 = findDirEdge(pt, uEdge, vEdge);
                    }
                    if (k1 < 0 || k2 < 0) continue;

                    int const u = static_cast<int>(pq.v[k1]);
                    int const v = static_cast<int>(pq.v[(k1 + 1) % 4]);
                    int const p1_0 = static_cast<int>(pq.v[(k1 + 2) % 4]);
                    int const p1_1 = static_cast<int>(pq.v[(k1 + 3) % 4]);
                    int const cVert = static_cast<int>(pt.v[(k2 + 2) % 3]);

                    QuadFit bestQf{};
                    std::array<int, 4> bestCyc{};
                    int bestDropV = -1, bestSegA = -1, bestSegB = -1;

                    auto tryCandidate = [&](int dropV, int segA, int segB, std::array<int, 4> const& cyc) {
                        float const d = pointToSegDist(mesh.verts[dropV], mesh.verts[segA], mesh.verts[segB]);
                        bool const ok = d <= 0.05f;
                        if (!ok || !isStrictConvexQuad(cyc)) return;
                        auto const qf = evaluateQuad1D(
                            {mesh.verts[cyc[0]], mesh.verts[cyc[1]], mesh.verts[cyc[2]], mesh.verts[cyc[3]]},
                            rgba, W, H, input.alphaThreshold);
                        if (!qf.valid) return;
                        if (!bestQf.valid || qf.sse < bestQf.sse) {
                            bestQf = qf;
                            bestCyc = cyc;
                            bestDropV = dropV;
                            bestSegA = segA;
                            bestSegB = segB;
                        }
                    };
                    tryCandidate(u, p1_1, cVert, {p1_0, p1_1, cVert, v});
                    tryCandidate(v, cVert, p1_0, {p1_0, p1_1, u, cVert});
                    if (!bestQf.valid) continue;

                    double const maxSse = (pq.sse + pt.sse) * 1.20 + 48.0 * std::max(1, bestQf.opaqueCount);
                    if (bestQf.sse <= maxSse) {
                        for (int s = 0; s < 4; ++s) pq.v[s] = static_cast<std::uint32_t>(bestCyc[s]);
                        pq.quadOrient = bestQf.orientation;
                        pq.topRgb = bestQf.topColor;
                        pq.bottomRgb = bestQf.bottomColor;
                        pq.areaWeight = std::max(1, bestQf.opaqueCount);
                        pq.sse = bestQf.sse;
                        if (bestDropV >= 0) pinnedBoundary[bestDropV] = 1;
                        if (bestSegA >= 0) pinnedBoundary[bestSegA] = 1;
                        if (bestSegB >= 0) pinnedBoundary[bestSegB] = 1;
                        alive[tIdx] = 0;
                        touched[qIdx] = 1;
                        touched[tIdx] = 1;
                        ++merged;
                    }
                }
            }
            if (merged == 0) break;
            std::vector<ContinuousPatch> next;
            next.reserve(outPatches.size() - merged);
            for (std::size_t i = 0; i < outPatches.size(); ++i) {
                if (alive[i]) next.push_back(outPatches[i]);
            }
            outPatches = std::move(next);
        }

        // Re-append direct-2D quads with valid pairedAdditive indices.
        for (auto& pair : direct2D) {
            pair.first.pairedAdditive = static_cast<int>(outPatches.size() + 1);
            outPatches.push_back(pair.first);
            outPatches.push_back(pair.second);
        }

        // Step 5D: Dual 2D Normal (B3) + Additive/Multiply (B2) upgrades (0 extra anchors!) on high-error patches.
        if (input.enable2DAdditive && static_cast<int>(outPatches.size()) < triggerCap) {
            struct Upgrade2D {
                std::size_t patchIdx = 0;
                double gain = 0.0;
                bool isTri = false;
                Quad2DFit q2d{};
                TriGouraudFit t2d{};
            };
            std::vector<Upgrade2D> ups;
            for (std::size_t i = 0; i < outPatches.size(); ++i) {
                auto const& cp = outPatches[i];
                if (cp.blend != GradientBlendMode::Normal || cp.pairedAdditive >= 0) continue;
                if (cp.sse < 90.0 || cp.areaWeight < 10.0) continue;
                if (!cp.isTriangle) {
                    std::array<GradientVertex, 4> const qPts{
                        mesh.verts[cp.v[0]], mesh.verts[cp.v[1]], mesh.verts[cp.v[2]], mesh.verts[cp.v[3]]};
                    auto const q2a = evaluateQuad2D(qPts, rgba, W, H, input.alphaThreshold);
                    auto const q2m = evaluateQuad2DMultiply(qPts, rgba, W, H, input.alphaThreshold);
                    Quad2DFit best2 = q2a;
                    if (q2m.valid && (!best2.valid || q2m.sse < best2.sse)) best2 = q2m;
                    if (best2.valid && cp.sse - best2.sse > std::max(100.0, cp.sse * 0.16)) {
                        Upgrade2D u;
                        u.patchIdx = i; u.gain = cp.sse - best2.sse; u.isTri = false; u.q2d = best2;
                        ups.push_back(u);
                    }
                } else {
                    std::array<GradientVertex, 3> const tPts{
                        mesh.verts[cp.v[0]], mesh.verts[cp.v[1]], mesh.verts[cp.v[2]]};
                    auto const t2a = evaluateTriGouraud(tPts, rgba, W, H, input.alphaThreshold);
                    auto const t2m = evaluateTriGouraudMultiply(tPts, rgba, W, H, input.alphaThreshold);
                    TriGouraudFit best2 = t2a;
                    if (t2m.valid && (!best2.valid || t2m.sse < best2.sse)) best2 = t2m;
                    if (best2.valid && cp.sse - best2.sse > std::max(100.0, cp.sse * 0.16)) {
                        Upgrade2D u;
                        u.patchIdx = i; u.gain = cp.sse - best2.sse; u.isTri = true; u.t2d = best2;
                        ups.push_back(u);
                    }
                }
            }
            std::sort(ups.begin(), ups.end(), [](auto const& a, auto const& b) { return a.gain > b.gain; });
            for (auto const& u : ups) {
                if (static_cast<int>(outPatches.size()) + 1 > triggerCap) break;
                auto& base = outPatches[u.patchIdx];
                ContinuousPatch addP = base;
                addP.triggerLayer = kGradLayerB2;
                if (!u.isTri) {
                    base.quadOrient = u.q2d.normOrient;
                    base.topRgb = u.q2d.normTop;
                    base.bottomRgb = u.q2d.normBot;
                    base.sse = u.q2d.sse;
                    addP.blend = u.q2d.secondBlend;
                    addP.quadOrient = u.q2d.addOrient;
                    addP.topRgb = u.q2d.addTop;
                    addP.bottomRgb = u.q2d.addBot;
                } else {
                    base.apexNorm = u.t2d.apexNorm;
                    base.topRgb = u.t2d.normTop;
                    base.bottomRgb = u.t2d.normBot;
                    base.sse = u.t2d.sse;
                    addP.blend = u.t2d.secondBlend;
                    addP.apexNorm = u.t2d.apexAdd;
                    addP.topRgb = u.t2d.addTop;
                    addP.bottomRgb = u.t2d.secondBot;
                }
                base.pairedAdditive = static_cast<int>(outPatches.size());
                outPatches.push_back(addP);
            }
        }

        // Step 5E: Post-Merge Quad & 2D Vertex Relaxation (static frame only).
        if (!animated && frameIdx == 0 && !outPatches.empty()) {
            std::vector<std::vector<std::size_t>> vPatches(mesh.verts.size());
            for (std::size_t pi = 0; pi < outPatches.size(); ++pi) {
                auto const& cp = outPatches[pi];
                if (cp.triggerLayer != kGradLayerB3 || cp.blend != GradientBlendMode::Normal) continue;
                int const nv = cp.isTriangle ? 3 : 4;
                for (int k = 0; k < nv; ++k) vPatches[cp.v[k]].push_back(pi);
            }

            for (float step : {1.0f, 0.5f, 0.25f}) {
                for (std::size_t vi = 0; vi < mesh.verts.size(); ++vi) {
                    auto const& pList = vPatches[vi];
                    if (pList.empty() || pinnedBoundary[vi]) continue;
                    GradientVertex const orig = mesh.verts[vi];
                    if (isCorner(orig)) continue;

                    bool hasPaired = false;
                    double curSse = 0.0;
                    for (std::size_t pi : pList) {
                        curSse += outPatches[pi].sse;
                        if (outPatches[pi].pairedAdditive >= 0) hasPaired = true;
                    }
                    if (curSse < 100.0 || (hasPaired && pList.size() > 6)) continue;

                    std::vector<int> nbs;
                    for (std::size_t pi : pList) {
                        auto const& cp = outPatches[pi];
                        int const nv = cp.isTriangle ? 3 : 4;
                        for (int k = 0; k < nv; ++k) {
                            int const vk = static_cast<int>(cp.v[k]);
                            if (vk != static_cast<int>(vi)) nbs.push_back(vk);
                        }
                    }

                    bool const pinX = std::abs(orig.x - minX) < 0.05f || std::abs(orig.x - maxX) < 0.05f;
                    bool const pinY = std::abs(orig.y - minY) < 0.05f || std::abs(orig.y - maxY) < 0.05f;

                    struct CandPatchFit {
                        double sse = 0.0;
                        int orient = 0;
                        int addOrient = 0;
                        RGBf topRgb{}, botRgb{};
                        RGBf secTop{}, secBot{};
                        bool valid = false;
                    };
                    std::vector<CandPatchFit> bestFits(pList.size());
                    double bestSse = curSse * 0.992;
                    GradientVertex bestPos = orig;
                    bool moved = false;

                    constexpr int dx8[8] = {-1, 1, 0, 0, -1, 1, -1, 1};
                    constexpr int dy8[8] = {0, 0, -1, 1, -1, -1, 1, 1};
                    for (int dir = 0; dir < 8; ++dir) {
                        if (pinX && dx8[dir] != 0) continue;
                        if (pinY && dy8[dir] != 0) continue;
                        float const nx = std::clamp(orig.x + dx8[dir] * step, static_cast<float>(minX), static_cast<float>(maxX));
                        float const ny = std::clamp(orig.y + dy8[dir] * step, static_cast<float>(minY), static_cast<float>(maxY));
                        if (std::abs(nx - orig.x) < 1e-3f && std::abs(ny - orig.y) < 1e-3f) continue;

                        bool tooClose = false;
                        for (int nb : nbs) {
                            if (std::hypot(mesh.verts[nb].x - nx, mesh.verts[nb].y - ny) < 2.0f) {
                                tooClose = true;
                                break;
                            }
                        }
                        if (tooClose) continue;

                        mesh.verts[vi] = {nx, ny};
                        bool allValid = true;
                        double candSse = 0.0;
                        std::vector<CandPatchFit> cFits(pList.size());

                        for (std::size_t si = 0; si < pList.size(); ++si) {
                            auto const& cp = outPatches[pList[si]];
                            bool const paired = cp.pairedAdditive >= 0 &&
                                static_cast<std::size_t>(cp.pairedAdditive) < outPatches.size();
                            if (!cp.isTriangle) {
                                auto const& v0 = mesh.verts[cp.v[0]];
                                auto const& v1 = mesh.verts[cp.v[1]];
                                auto const& v2 = mesh.verts[cp.v[2]];
                                auto const& v3 = mesh.verts[cp.v[3]];
                                float const bw = std::max({v0.x, v1.x, v2.x, v3.x}) - std::min({v0.x, v1.x, v2.x, v3.x});
                                float const bh = std::max({v0.y, v1.y, v2.y, v3.y}) - std::min({v0.y, v1.y, v2.y, v3.y});
                                if (bw <= 1.2f || bh <= 1.2f ||
                                    !isStrictConvexQuad({static_cast<int>(cp.v[0]), static_cast<int>(cp.v[1]),
                                                         static_cast<int>(cp.v[2]), static_cast<int>(cp.v[3])})) {
                                    allValid = false;
                                    break;
                                }
                                if (!paired) {
                                    auto const qf = evaluateQuad1D({v0, v1, v2, v3}, rgba, W, H, input.alphaThreshold);
                                    if (!qf.valid) { allValid = false; break; }
                                    cFits[si] = {qf.sse, qf.orientation, 0, qf.topColor, qf.bottomColor, {}, {}, true};
                                } else {
                                    auto const secBlend = outPatches[static_cast<std::size_t>(cp.pairedAdditive)].blend;
                                    auto const q2 = secBlend == GradientBlendMode::Multiply
                                        ? evaluateQuad2DMultiply({v0, v1, v2, v3}, rgba, W, H, input.alphaThreshold)
                                        : evaluateQuad2D({v0, v1, v2, v3}, rgba, W, H, input.alphaThreshold);
                                    if (!q2.valid) { allValid = false; break; }
                                    cFits[si] = {q2.sse, q2.normOrient, q2.addOrient, q2.normTop, q2.normBot, q2.addTop, q2.addBot, true};
                                }
                            } else {
                                auto const& p0 = mesh.verts[cp.v[0]];
                                auto const& p1 = mesh.verts[cp.v[1]];
                                auto const& p2 = mesh.verts[cp.v[2]];
                                float const bw = std::max({p0.x, p1.x, p2.x}) - std::min({p0.x, p1.x, p2.x});
                                float const bh = std::max({p0.y, p1.y, p2.y}) - std::min({p0.y, p1.y, p2.y});
                                if (bw <= 1.2f || bh <= 1.2f ||
                                    orient2d(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) <= 0.5 ||
                                    triMinAltitude(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) < 1.6f) {
                                    allValid = false;
                                    break;
                                }
                                if (!paired) {
                                    auto const tf = evaluateTri1D({p0, p1, p2}, rgba, W, H, input.alphaThreshold, 1, false);
                                    if (!tf.active) { allValid = false; break; }
                                    cFits[si] = {tf.sse, tf.apexChoice, 0, tf.apexColor, tf.edgeColor, {}, {}, true};
                                } else {
                                    auto const secBlend = outPatches[static_cast<std::size_t>(cp.pairedAdditive)].blend;
                                    auto const t2 = secBlend == GradientBlendMode::Multiply
                                        ? evaluateTriGouraudMultiply({p0, p1, p2}, rgba, W, H, input.alphaThreshold)
                                        : evaluateTriGouraud({p0, p1, p2}, rgba, W, H, input.alphaThreshold);
                                    if (!t2.valid) { allValid = false; break; }
                                    cFits[si] = {t2.sse, t2.apexNorm, t2.apexAdd, t2.normTop, t2.normBot, t2.addTop, t2.secondBot, true};
                                }
                            }
                            candSse += cFits[si].sse;
                        }
                        if (allValid && candSse < bestSse) {
                            bestSse = candSse;
                            bestPos = {nx, ny};
                            bestFits = std::move(cFits);
                            moved = true;
                        }
                    }

                    if (moved) {
                        mesh.verts[vi] = bestPos;
                        for (std::size_t si = 0; si < pList.size(); ++si) {
                            auto& cp = outPatches[pList[si]];
                            auto const& bf = bestFits[si];
                            cp.sse = bf.sse;
                            cp.topRgb = bf.topRgb;
                            cp.bottomRgb = bf.botRgb;
                            if (!cp.isTriangle) cp.quadOrient = bf.orient;
                            else cp.apexNorm = bf.orient;
                            if (cp.pairedAdditive >= 0 && static_cast<std::size_t>(cp.pairedAdditive) < outPatches.size()) {
                                auto& sp = outPatches[static_cast<std::size_t>(cp.pairedAdditive)];
                                sp.v[0] = cp.v[0]; sp.v[1] = cp.v[1]; sp.v[2] = cp.v[2]; sp.v[3] = cp.v[3];
                                sp.topRgb = bf.secTop;
                                sp.bottomRgb = bf.secBot;
                                if (!sp.isTriangle) sp.quadOrient = bf.addOrient;
                                else sp.apexNorm = bf.addOrient;
                            }
                        }
                    } else {
                        mesh.verts[vi] = orig;
                    }
                }
            }

            // Step 5F: Post-Relaxation Tri+Tri -> Quad (1D or 2D) Merging.
            {
                std::unordered_map<std::uint64_t, std::vector<std::size_t>> tEdges;
                tEdges.reserve(outPatches.size() * 3);
                for (std::size_t pi = 0; pi < outPatches.size(); ++pi) {
                    auto const& cp = outPatches[pi];
                    if (cp.triggerLayer != kGradLayerB3 || cp.blend != GradientBlendMode::Normal || !cp.isTriangle) continue;
                    tEdges[meshEdgeKey(static_cast<int>(cp.v[0]), static_cast<int>(cp.v[1]))].push_back(pi);
                    tEdges[meshEdgeKey(static_cast<int>(cp.v[1]), static_cast<int>(cp.v[2]))].push_back(pi);
                    tEdges[meshEdgeKey(static_cast<int>(cp.v[2]), static_cast<int>(cp.v[0]))].push_back(pi);
                }

                struct PostTriMerge {
                    std::size_t p1, p2;
                    std::array<int, 4> cyc{};
                    bool is2D = false;
                    QuadFit q1{};
                    Quad2DFit q2{};
                    double gain = 0.0;
                };
                std::vector<PostTriMerge> mCands;
                for (auto const& [ek, list] : tEdges) {
                    if (list.size() != 2) continue;
                    std::size_t const i1 = list[0], i2 = list[1];
                    auto const& t1 = outPatches[i1];
                    auto const& t2 = outPatches[i2];
                    int a = -1, b = -1, c = -1, d = -1;
                    for (int k = 0; k < 3; ++k) {
                        int const vk = static_cast<int>(t1.v[k]);
                        if (vk == static_cast<int>(t2.v[0]) || vk == static_cast<int>(t2.v[1]) || vk == static_cast<int>(t2.v[2])) {
                            if (b < 0) b = vk; else c = vk;
                        } else {
                            a = vk;
                        }
                    }
                    for (int k = 0; k < 3; ++k) {
                        int const vk = static_cast<int>(t2.v[k]);
                        if (vk != b && vk != c) { d = vk; break; }
                    }
                    if (a < 0 || b < 0 || c < 0 || d < 0 || a == d) continue;
                    std::array<int, 4> cyc{};
                    if (!checkConvexQuad(mesh.verts, a, b, c, d, cyc)) continue;
                    std::array<GradientVertex, 4> const qPts{
                        mesh.verts[cyc[0]], mesh.verts[cyc[1]], mesh.verts[cyc[2]], mesh.verts[cyc[3]]};
                    auto const qf = evaluateQuad1D(qPts, rgba, W, H, input.alphaThreshold);
                    if (!qf.valid) continue;

                    double const pairSse = t1.sse + t2.sse;
                    int const trigSavedIf1D = 1 + (t1.pairedAdditive >= 0 ? 1 : 0) + (t2.pairedAdditive >= 0 ? 1 : 0);
                    int const trigSavedIf2D = (t1.pairedAdditive >= 0 ? 1 : 0) + (t2.pairedAdditive >= 0 ? 1 : 0);
                    if (qf.sse <= pairSse * 1.25 + 50.0 * std::max(1, qf.opaqueCount)) {
                        mCands.push_back({i1, i2, cyc, false, qf, {}, trigSavedIf1D * 5000.0 + (pairSse - qf.sse)});
                    } else if (input.enable2DAdditive && qf.opaqueCount >= 8 && trigSavedIf2D >= 1) {
                        auto const q2a = evaluateQuad2D(qPts, rgba, W, H, input.alphaThreshold);
                        auto const q2m = evaluateQuad2DMultiply(qPts, rgba, W, H, input.alphaThreshold);
                        Quad2DFit best2 = q2a;
                        if (q2m.valid && (!best2.valid || q2m.sse < best2.sse)) best2 = q2m;
                        double const allowance = trigSavedIf2D >= 2
                            ? std::max(pairSse * 1.50 + 95.0 * qf.opaqueCount, 175.0 * qf.opaqueCount)
                            : pairSse * 1.25 + 55.0 * qf.opaqueCount;
                        if (best2.valid && best2.sse <= allowance) {
                            mCands.push_back({i1, i2, cyc, true, qf, best2, trigSavedIf2D * 3500.0 + (pairSse - best2.sse)});
                        }
                    }
                }

                if (!mCands.empty()) {
                    std::sort(mCands.begin(), mCands.end(), [](auto const& x, auto const& y) { return x.gain > y.gain; });
                    std::vector<std::uint8_t> dead(outPatches.size(), 0);
                    std::vector<std::uint8_t> used(outPatches.size(), 0);
                    std::vector<std::pair<ContinuousPatch, ContinuousPatch>> new2D;
                    int merged5F = 0;
                    for (auto const& mc : mCands) {
                        if (used[mc.p1] || used[mc.p2]) continue;
                        used[mc.p1] = 1;
                        used[mc.p2] = 1;
                        auto& t1 = outPatches[mc.p1];
                        auto& t2 = outPatches[mc.p2];
                        if (t1.pairedAdditive >= 0 && static_cast<std::size_t>(t1.pairedAdditive) < outPatches.size()) {
                            dead[static_cast<std::size_t>(t1.pairedAdditive)] = 1;
                        }
                        if (t2.pairedAdditive >= 0 && static_cast<std::size_t>(t2.pairedAdditive) < outPatches.size()) {
                            dead[static_cast<std::size_t>(t2.pairedAdditive)] = 1;
                        }
                        dead[mc.p2] = 1;
                        t1.isTriangle = false;
                        for (int s = 0; s < 4; ++s) t1.v[s] = static_cast<std::uint32_t>(mc.cyc[s]);
                        t1.pairedAdditive = -1;
                        t1.areaWeight = std::max(1, mc.q1.opaqueCount);
                        if (!mc.is2D) {
                            t1.quadOrient = mc.q1.orientation;
                            t1.topRgb = mc.q1.topColor;
                            t1.bottomRgb = mc.q1.bottomColor;
                            t1.sse = mc.q1.sse;
                        } else {
                            dead[mc.p1] = 1;
                            ContinuousPatch qp = t1;
                            qp.quadOrient = mc.q2.normOrient;
                            qp.topRgb = mc.q2.normTop;
                            qp.bottomRgb = mc.q2.normBot;
                            qp.sse = mc.q2.sse;
                            ContinuousPatch sp = qp;
                            sp.quadOrient = mc.q2.addOrient;
                            sp.topRgb = mc.q2.addTop;
                            sp.bottomRgb = mc.q2.addBot;
                            sp.blend = mc.q2.secondBlend;
                            sp.triggerLayer = kGradLayerB2;
                            new2D.push_back({qp, sp});
                        }
                        ++merged5F;
                    }
                    if (merged5F > 0) {
                        std::vector<int> oldToNew(outPatches.size(), -1);
                        std::vector<ContinuousPatch> compacted;
                        compacted.reserve(outPatches.size() + new2D.size() * 2);
                        for (std::size_t i = 0; i < outPatches.size(); ++i) {
                            if (dead[i]) continue;
                            oldToNew[i] = static_cast<int>(compacted.size());
                            compacted.push_back(outPatches[i]);
                        }
                        for (auto& cp : compacted) {
                            if (cp.pairedAdditive >= 0 && static_cast<std::size_t>(cp.pairedAdditive) < oldToNew.size()) {
                                cp.pairedAdditive = oldToNew[static_cast<std::size_t>(cp.pairedAdditive)];
                            }
                        }
                        for (auto& pr : new2D) {
                            pr.first.pairedAdditive = static_cast<int>(compacted.size() + 1);
                            compacted.push_back(pr.first);
                            compacted.push_back(pr.second);
                        }
                        outPatches = std::move(compacted);
                    }
                }
            }
        }
    };

    int const perFrameTriggerCap = animated
        ? std::max(1, std::min(maxSimultaneousGradients,
            static_cast<int>(budget - animSpawnTriggers - mesh.verts.size()) /
                static_cast<int>(frameCount + (input.loop ? 1 : 0))))
        : std::min(maxSimultaneousGradients,
            std::max(1, static_cast<int>(budget - mesh.verts.size())));

    std::vector<std::vector<ContinuousPatch>> framePatches(frameCount);
    for (std::size_t f = 0; f < frameCount; ++f) {
        buildPatchesForFrame(f, perFrameTriggerCap, framePatches[f]);
    }

    // -----------------------------------------------------------------------
    // PASS 6: Seamless B4 Base (with Redundant B3 Culling)
    // -----------------------------------------------------------------------
    if (!animated && input.seamlessBackdrop && fullyOpaqueFrame0 &&
        mesh.verts.size() >= 4 &&
        mesh.verts.size() + framePatches[0].size() + 1 <= static_cast<std::size_t>(budget)) {
        // First 4 vertices inserted into mesh.verts are the outer corners:
        // 0=(minX,minY)=TL, 1=(maxX,minY)=TR, 2=(maxX,maxY)=BR, 3=(minX,maxY)=BL.
        auto const qf = evaluateQuad1D(
            {mesh.verts[0], mesh.verts[1], mesh.verts[2], mesh.verts[3]},
            refRgba, W, H, input.alphaThreshold);
        if (qf.valid) {
            ContinuousPatch bg;
            bg.isTriangle = false;
            bg.v[0] = 0; bg.v[1] = 1; bg.v[2] = 2; bg.v[3] = 3;
            bg.quadOrient = qf.orientation;
            bg.topRgb = qf.topColor;
            bg.bottomRgb = qf.bottomColor;
            bg.blend = GradientBlendMode::Normal;
            bg.triggerLayer = kGradLayerB4;
            bg.areaWeight = static_cast<double>(W) * H * 0.25;
            bg.sse = qf.sse;

            std::uint32_t bgBl = 0, bgBr = 0, bgTl = 0, bgTr = 0;
            patchStripIndices(bg, bgBl, bgBr, bgTl, bgTr);
            auto const& vBgBl = mesh.verts[bgBl];
            auto const& vBgBr = mesh.verts[bgBr];
            auto const& vBgTl = mesh.verts[bgTl];
            auto const& vBgTr = mesh.verts[bgTr];

            auto& fp0 = framePatches[0];
            std::vector<std::uint8_t> cull(fp0.size(), 0);
            int b3Count = 0;
            int culledCount = 0;

            for (std::size_t i = 0; i < fp0.size(); ++i) {
                auto const& cp = fp0[i];
                if (cp.triggerLayer != kGradLayerB3) continue;
                ++b3Count;
                if (cp.pairedAdditive >= 0) continue;

                std::uint32_t pBl = 0, pBr = 0, pTl = 0, pTr = 0;
                patchStripIndices(cp, pBl, pBr, pTl, pTr);
                auto const& v0 = mesh.verts[pBl];
                auto const& v1 = mesh.verts[pBr];
                auto const& v2 = mesh.verts[pTl];
                auto const& v3 = mesh.verts[pTr];
                int const x0 = std::max(0, static_cast<int>(std::floor(std::min({v0.x, v1.x, v2.x, v3.x}))));
                int const x1 = std::min(W - 1, static_cast<int>(std::ceil(std::max({v0.x, v1.x, v2.x, v3.x}))));
                int const y0 = std::max(0, static_cast<int>(std::floor(std::min({v0.y, v1.y, v2.y, v3.y}))));
                int const y1 = std::min(H - 1, static_cast<int>(std::ceil(std::max({v0.y, v1.y, v2.y, v3.y}))));
                double b4Sse = 0.0;
                for (int y = y0; y <= y1; ++y) {
                    double const py = y + 0.5;
                    for (int x = x0; x <= x1; ++x) {
                        double const px = x + 0.5;
                        float tp = 0.f;
                        if (!evalQuadStripT(v0, v1, v2, v3, px, py, tp)) continue;
                        std::size_t const idx = (static_cast<std::size_t>(y) * W + x) * 4;
                        if (refRgba[idx + 3] < input.alphaThreshold) continue;
                        float tb = 0.f;
                        if (!evalQuadStripT(vBgBl, vBgBr, vBgTl, vBgTr, px, py, tb)) continue;
                        double const pr = bg.bottomRgb.r * (1.f - tb) + bg.topRgb.r * tb;
                        double const pg = bg.bottomRgb.g * (1.f - tb) + bg.topRgb.g * tb;
                        double const pb = bg.bottomRgb.b * (1.f - tb) + bg.topRgb.b * tb;
                        double const dr = pr - refRgba[idx];
                        double const dg = pg - refRgba[idx + 1];
                        double const db = pb - refRgba[idx + 2];
                        b4Sse += dr * dr + dg * dg + db * db;
                    }
                }
                if (b4Sse <= cp.sse * 1.15 + 36.0 * cp.areaWeight) {
                    cull[i] = 1;
                    ++culledCount;
                }
            }

            if (b3Count > 0 && culledCount == b3Count) {
                // Entire frame is well-modeled by a single B3 full-canvas gradient.
                bg.triggerLayer = kGradLayerB3;
                fp0.clear();
                fp0.push_back(bg);
            } else if (culledCount > 0 && static_cast<int>(fp0.size()) - culledCount + 1 <= perFrameTriggerCap) {
                std::vector<int> oldToNew(fp0.size(), -1);
                std::vector<ContinuousPatch> kept;
                kept.reserve(fp0.size() - culledCount + 1);
                kept.push_back(bg);
                for (std::size_t i = 0; i < fp0.size(); ++i) {
                    if (cull[i]) continue;
                    oldToNew[i] = static_cast<int>(kept.size());
                    kept.push_back(fp0[i]);
                }
                for (auto& p : kept) {
                    if (p.pairedAdditive >= 0 && static_cast<std::size_t>(p.pairedAdditive) < oldToNew.size()) {
                        p.pairedAdditive = oldToNew[static_cast<std::size_t>(p.pairedAdditive)];
                    }
                }
                fp0 = std::move(kept);
            }
        }
    }

    // -----------------------------------------------------------------------
    // PASS 6B: Localized High-Error Residual Overlays on Layer B1
    // -----------------------------------------------------------------------
    std::vector<float> preB1Buf;
    if (!animated && !framePatches[0].empty() &&
        static_cast<int>(budget - mesh.verts.size() - framePatches[0].size()) >= 12 &&
        static_cast<int>(framePatches[0].size()) + 2 <= perFrameTriggerCap) {
        auto& fp0 = framePatches[0];
        std::vector<float> curBuf(static_cast<std::size_t>(W) * H * 3, 0.f);
        std::vector<std::uint8_t> hasCov(static_cast<std::size_t>(W) * H, 0);

        auto drawPatchToBuf = [&](ContinuousPatch const& cp) {
            std::uint32_t bl = 0, br = 0, tl = 0, tr = 0;
            patchStripIndices(cp, bl, br, tl, tr);
            auto const& vBL = mesh.verts[bl];
            auto const& vBR = mesh.verts[br];
            auto const& vTL = mesh.verts[tl];
            auto const& vTR = mesh.verts[tr];
            int const x0 = std::max(0, static_cast<int>(std::floor(std::min({vBL.x, vBR.x, vTL.x, vTR.x}))));
            int const x1 = std::min(W - 1, static_cast<int>(std::ceil(std::max({vBL.x, vBR.x, vTL.x, vTR.x}))));
            int const y0 = std::max(0, static_cast<int>(std::floor(std::min({vBL.y, vBR.y, vTL.y, vTR.y}))));
            int const y1 = std::min(H - 1, static_cast<int>(std::ceil(std::max({vBL.y, vBR.y, vTL.y, vTR.y}))));
            for (int y = y0; y <= y1; ++y) {
                double const py = y + 0.5;
                for (int x = x0; x <= x1; ++x) {
                    double const px = x + 0.5;
                    float t = 0.f;
                    if (!evalQuadStripT(vBL, vBR, vTL, vTR, px, py, t)) continue;
                    float const sr = cp.bottomRgb.r * (1.f - t) + cp.topRgb.r * t;
                    float const sg = cp.bottomRgb.g * (1.f - t) + cp.topRgb.g * t;
                    float const sb = cp.bottomRgb.b * (1.f - t) + cp.topRgb.b * t;
                    std::size_t const idx = (static_cast<std::size_t>(y) * W + x) * 3;
                    if (cp.blend == GradientBlendMode::Additive) {
                        curBuf[idx] = std::min(255.f, curBuf[idx] + sr);
                        curBuf[idx + 1] = std::min(255.f, curBuf[idx + 1] + sg);
                        curBuf[idx + 2] = std::min(255.f, curBuf[idx + 2] + sb);
                    } else if (cp.blend == GradientBlendMode::Multiply) {
                        curBuf[idx] = std::clamp(curBuf[idx] * (sr / 255.f), 0.f, 255.f);
                        curBuf[idx + 1] = std::clamp(curBuf[idx + 1] * (sg / 255.f), 0.f, 255.f);
                        curBuf[idx + 2] = std::clamp(curBuf[idx + 2] * (sb / 255.f), 0.f, 255.f);
                    } else {
                        curBuf[idx] = sr;
                        curBuf[idx + 1] = sg;
                        curBuf[idx + 2] = sb;
                    }
                    hasCov[static_cast<std::size_t>(y) * W + x] = 1;
                }
            }
        };

        for (auto layer : {kGradLayerB4, kGradLayerB3, kGradLayerB2}) {
            for (auto const& cp : fp0) {
                if (cp.triggerLayer == layer) drawPatchToBuf(cp);
            }
        }
        preB1Buf = curBuf;

        std::vector<double> errMap(static_cast<std::size_t>(W) * H, 0.0);
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                std::size_t const p = static_cast<std::size_t>(y) * W + x;
                if (refRgba[p * 4 + 3] < input.alphaThreshold || !hasCov[p]) continue;
                double const dr = curBuf[p * 3] - refRgba[p * 4];
                double const dg = curBuf[p * 3 + 1] - refRgba[p * 4 + 1];
                double const db = curBuf[p * 3 + 2] - refRgba[p * 4 + 2];
                errMap[p] = dr * dr + dg * dg + db * db;
            }
        }

        struct ErrCluster {
            std::vector<int> pixels;
            double totalErr = 0.0;
        };
        std::vector<ErrCluster> clusters;
        std::vector<std::uint8_t> visited(static_cast<std::size_t>(W) * H, 0);
        std::vector<int> bfsQ;
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                int const startP = y * W + x;
                if (visited[startP] || errMap[startP] <= 650.0) continue;
                bfsQ.clear();
                bfsQ.push_back(startP);
                visited[startP] = 1;
                ErrCluster cl;
                for (std::size_t qi = 0; qi < bfsQ.size(); ++qi) {
                    int const cp = bfsQ[qi];
                    cl.pixels.push_back(cp);
                    cl.totalErr += errMap[cp];
                    int const cx = cp % W, cy = cp / W;
                    constexpr int kDx[4] = {-1, 1, 0, 0};
                    constexpr int kDy[4] = {0, 0, -1, 1};
                    for (int d = 0; d < 4; ++d) {
                        int const nx = cx + kDx[d], ny = cy + kDy[d];
                        if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                        int const np = ny * W + nx;
                        if (!visited[np] && errMap[np] > 650.0) {
                            visited[np] = 1;
                            bfsQ.push_back(np);
                        }
                    }
                }
                if (cl.pixels.size() >= 6 && cl.pixels.size() <= static_cast<std::size_t>(W * H / 4)) {
                    clusters.push_back(std::move(cl));
                }
            }
        }
        std::sort(clusters.begin(), clusters.end(), [](auto const& a, auto const& b) {
            return a.totalErr > b.totalErr;
        });

        int const remainingTrigRoom = perFrameTriggerCap - static_cast<int>(fp0.size());
        int const maxB1 = std::min(48, remainingTrigRoom / 3);
        int emittedB1 = 0;
        std::vector<std::uint8_t> b1Claimed(static_cast<std::size_t>(W) * H, 0);

        for (auto const& cl : clusters) {
            if (emittedB1 >= maxB1) break;
            if (mesh.verts.size() + fp0.size() + 5 > static_cast<std::size_t>(budget)) break;

            double sumW = 0.0, mx = 0.0, my = 0.0;
            for (int p : cl.pixels) {
                double const w = errMap[p];
                mx += ((p % W) + 0.5) * w;
                my += ((p / W) + 0.5) * w;
                sumW += w;
            }
            if (sumW <= 1e-6) continue;
            mx /= sumW; my /= sumW;

            double cxx = 0.0, cxy = 0.0, cyy = 0.0;
            for (int p : cl.pixels) {
                double const w = errMap[p];
                double const dx = (p % W) + 0.5 - mx;
                double const dy = (p / W) + 0.5 - my;
                cxx += w * dx * dx;
                cxy += w * dx * dy;
                cyy += w * dy * dy;
            }
            double const diff = cxx - cyy;
            double const rad = std::hypot(diff, 2.0 * cxy);
            double ux = 1.0, uy = 0.0;
            if (rad > 1e-6) {
                double const angle = 0.5 * std::atan2(2.0 * cxy, diff);
                ux = std::cos(angle);
                uy = std::sin(angle);
            }
            double const vx = -uy, vy = ux;

            double uMin = 1e9, uMax = -1e9, vMin = 1e9, vMax = -1e9;
            for (int p : cl.pixels) {
                double const dx = (p % W) + 0.5 - mx;
                double const dy = (p / W) + 0.5 - my;
                double const pu = dx * ux + dy * uy;
                double const pv = dx * vx + dy * vy;
                uMin = std::min(uMin, pu); uMax = std::max(uMax, pu);
                vMin = std::min(vMin, pv); vMax = std::max(vMax, pv);
            }
            uMin -= 0.45; uMax += 0.45;
            vMin -= 0.45; vMax += 0.45;

            auto makePt = [&](double pu, double pv) -> GradientVertex {
                return {
                    std::clamp(static_cast<float>(mx + pu * ux + pv * vx), static_cast<float>(minX), static_cast<float>(maxX)),
                    std::clamp(static_cast<float>(my + pu * uy + pv * vy), static_cast<float>(minY), static_cast<float>(maxY))
                };
            };
            std::array<GradientVertex, 4> corners{
                makePt(uMin, vMin), makePt(uMax, vMin), makePt(uMax, vMax), makePt(uMin, vMax)
            };

            auto checkQuadPts = [&](std::array<GradientVertex, 4> const& qPts) -> bool {
                float const qw = std::max({qPts[0].x, qPts[1].x, qPts[2].x, qPts[3].x}) -
                                 std::min({qPts[0].x, qPts[1].x, qPts[2].x, qPts[3].x});
                float const qh = std::max({qPts[0].y, qPts[1].y, qPts[2].y, qPts[3].y}) -
                                 std::min({qPts[0].y, qPts[1].y, qPts[2].y, qPts[3].y});
                if (qw < 2.2f || qh < 2.2f) return false;
                for (int k = 0; k < 4; ++k) {
                    auto const& a = qPts[k];
                    auto const& b = qPts[(k + 1) % 4];
                    auto const& c = qPts[(k + 2) % 4];
                    if (orient2d(a.x, a.y, b.x, b.y, c.x, c.y) <= 0.25) return false;
                }
                return true;
            };
            if (!checkQuadPts(corners)) continue;

            struct B1Pix {
                int p;
                float t0, t1;
                float curR, curG, curB;
                float refR, refG, refB;
            };
            std::vector<B1Pix> pix;
            int tot = 0;
            bool overlapsClaimed = false;
            int const x0 = std::max(0, static_cast<int>(std::floor(std::min({corners[0].x, corners[1].x, corners[2].x, corners[3].x}))));
            int const x1 = std::min(W - 1, static_cast<int>(std::ceil(std::max({corners[0].x, corners[1].x, corners[2].x, corners[3].x}))));
            int const y0 = std::max(0, static_cast<int>(std::floor(std::min({corners[0].y, corners[1].y, corners[2].y, corners[3].y}))));
            int const y1 = std::min(H - 1, static_cast<int>(std::ceil(std::max({corners[0].y, corners[1].y, corners[2].y, corners[3].y}))));
            for (int y = y0; y <= y1 && !overlapsClaimed; ++y) {
                double const py = y + 0.5;
                for (int x = x0; x <= x1; ++x) {
                    double const px = x + 0.5;
                    float t0 = 0.f, t1 = 0.f;
                    bool const in0 = evalQuadStripT(corners[3], corners[2], corners[0], corners[1], px, py, t0);
                    bool const in1 = evalQuadStripT(corners[0], corners[3], corners[1], corners[2], px, py, t1);
                    if (!in0 && !in1) continue;
                    int const p = y * W + x;
                    if (b1Claimed[p]) { overlapsClaimed = true; break; }
                    ++tot;
                    if (refRgba[static_cast<std::size_t>(p) * 4 + 3] < input.alphaThreshold) continue;
                    pix.push_back({
                        p, t0, t1,
                        curBuf[static_cast<std::size_t>(p) * 3],
                        curBuf[static_cast<std::size_t>(p) * 3 + 1],
                        curBuf[static_cast<std::size_t>(p) * 3 + 2],
                        static_cast<float>(refRgba[static_cast<std::size_t>(p) * 4]),
                        static_cast<float>(refRgba[static_cast<std::size_t>(p) * 4 + 1]),
                        static_cast<float>(refRgba[static_cast<std::size_t>(p) * 4 + 2])
                    });
                }
            }
            if (overlapsClaimed || tot == 0 || pix.size() < 6) continue;
            if (static_cast<double>(pix.size()) / static_cast<double>(tot) < 0.92) continue;

            double curErr = 0.0;
            double const np = static_cast<double>(pix.size());
            std::array<double, 3> sumRef{0.0, 0.0, 0.0}, sumRefSq{0.0, 0.0, 0.0};
            std::array<double, 3> sumRes{0.0, 0.0, 0.0}, sumResSq{0.0, 0.0, 0.0};
            double sumS0 = 0.0, sumSS0 = 0.0, sumS1 = 0.0, sumSS1 = 0.0;
            std::array<double, 3> sumRefS0{0.0, 0.0, 0.0}, sumRefS1{0.0, 0.0, 0.0};
            std::array<double, 3> sumResS0{0.0, 0.0, 0.0}, sumResS1{0.0, 0.0, 0.0};
            std::vector<WeightedRampSample> ws0(pix.size()), ws1(pix.size());

            for (std::size_t pi = 0; pi < pix.size(); ++pi) {
                auto const& px = pix[pi];
                double const dr = px.curR - px.refR;
                double const dg = px.curG - px.refG;
                double const db = px.curB - px.refB;
                curErr += dr * dr + dg * dg + db * db;

                sumRef[0] += px.refR; sumRef[1] += px.refG; sumRef[2] += px.refB;
                sumRefSq[0] += px.refR * px.refR; sumRefSq[1] += px.refG * px.refG; sumRefSq[2] += px.refB * px.refB;

                float const rR = std::max(0.f, px.refR - px.curR);
                float const rG = std::max(0.f, px.refG - px.curG);
                float const rB = std::max(0.f, px.refB - px.curB);
                sumRes[0] += rR; sumRes[1] += rG; sumRes[2] += rB;
                sumResSq[0] += rR * rR; sumResSq[1] += rG * rG; sumResSq[2] += rB * rB;

                sumS0 += px.t0; sumSS0 += static_cast<double>(px.t0) * px.t0;
                sumS1 += px.t1; sumSS1 += static_cast<double>(px.t1) * px.t1;
                sumRefS0[0] += px.t0 * px.refR; sumRefS0[1] += px.t0 * px.refG; sumRefS0[2] += px.t0 * px.refB;
                sumRefS1[0] += px.t1 * px.refR; sumRefS1[1] += px.t1 * px.refG; sumRefS1[2] += px.t1 * px.refB;
                sumResS0[0] += px.t0 * rR; sumResS0[1] += px.t0 * rG; sumResS0[2] += px.t0 * rB;
                sumResS1[0] += px.t1 * rR; sumResS1[1] += px.t1 * rG; sumResS1[2] += px.t1 * rB;

                std::array<float, 3> const wCur{
                    std::max(1.f / 255.f, px.curR / 255.f),
                    std::max(1.f / 255.f, px.curG / 255.f),
                    std::max(1.f / 255.f, px.curB / 255.f)
                };
                ws0[pi] = {px.t0, wCur, {px.refR, px.refG, px.refB}};
                ws1[pi] = {px.t1, wCur, {px.refR, px.refG, px.refB}};
            }

            double bestErr = curErr;
            int bestOri = 0;
            GradientBlendMode bestBlend = GradientBlendMode::Normal;
            RGBf bestTop{}, bestBot{};

            for (int ori = 0; ori < 2; ++ori) {
                RGBf bC{}, tC{};
                double sse = 0.0;
                fit1DRamp(np, ori == 0 ? sumS0 : sumS1, ori == 0 ? sumSS0 : sumSS1,
                    sumRef, ori == 0 ? sumRefS0 : sumRefS1, sumRefSq, bC, tC, sse);
                if (sse < bestErr) {
                    bestErr = sse; bestOri = ori; bestBlend = GradientBlendMode::Normal; bestTop = tC; bestBot = bC;
                }
            }
            for (int ori = 0; ori < 2; ++ori) {
                RGBf bC{}, tC{};
                double dummySse = 0.0;
                fit1DRamp(np, ori == 0 ? sumS0 : sumS1, ori == 0 ? sumSS0 : sumSS1,
                    sumRes, ori == 0 ? sumResS0 : sumResS1, sumResSq, bC, tC, dummySse);
                double err = 0.0;
                for (auto const& px : pix) {
                    float const t = ori == 0 ? px.t0 : px.t1;
                    float const pr = std::min(255.f, px.curR + bC.r * (1.f - t) + tC.r * t);
                    float const pg = std::min(255.f, px.curG + bC.g * (1.f - t) + tC.g * t);
                    float const pb = std::min(255.f, px.curB + bC.b * (1.f - t) + tC.b * t);
                    err += (pr - px.refR) * (pr - px.refR) + (pg - px.refG) * (pg - px.refG) + (pb - px.refB) * (pb - px.refB);
                }
                if (err < bestErr) {
                    bestErr = err; bestOri = ori; bestBlend = GradientBlendMode::Additive; bestTop = tC; bestBot = bC;
                }
            }
            for (int ori = 0; ori < 2; ++ori) {
                RGBf bC{}, tC{};
                fitWeighted1DRamp(ori == 0 ? ws0 : ws1, bC, tC);
                double err = 0.0;
                for (auto const& px : pix) {
                    float const t = ori == 0 ? px.t0 : px.t1;
                    float const pr = std::clamp(px.curR * ((bC.r * (1.f - t) + tC.r * t) / 255.f), 0.f, 255.f);
                    float const pg = std::clamp(px.curG * ((bC.g * (1.f - t) + tC.g * t) / 255.f), 0.f, 255.f);
                    float const pb = std::clamp(px.curB * ((bC.b * (1.f - t) + tC.b * t) / 255.f), 0.f, 255.f);
                    err += (pr - px.refR) * (pr - px.refR) + (pg - px.refG) * (pg - px.refG) + (pb - px.refB) * (pb - px.refB);
                }
                if (err < bestErr) {
                    bestErr = err; bestOri = ori; bestBlend = GradientBlendMode::Multiply; bestTop = tC; bestBot = bC;
                }
            }

            if (curErr - bestErr < 2400.0 || bestErr >= curErr * 0.62) continue;

            std::array<std::uint32_t, 4> cIdx{};
            std::array<GradientVertex, 4> snapped = corners;
            std::vector<int> snapExisting(4, -1);
            for (int k = 0; k < 4; ++k) {
                float bestD = 1.25f;
                int bestV = -1;
                for (std::size_t vi = 0; vi < mesh.verts.size(); ++vi) {
                    float const d = std::hypot(mesh.verts[vi].x - corners[k].x, mesh.verts[vi].y - corners[k].y);
                    if (d <= bestD) { bestD = d; bestV = static_cast<int>(vi); }
                }
                if (bestV >= 0) {
                    bool dup = false;
                    for (int s = 0; s < k; ++s) {
                        if (snapExisting[s] == bestV) { dup = true; break; }
                    }
                    if (!dup) {
                        auto testPts = snapped;
                        testPts[k] = mesh.verts[bestV];
                        if (checkQuadPts(testPts)) {
                            snapped = testPts;
                            snapExisting[k] = bestV;
                        }
                    }
                }
            }
            for (int k = 0; k < 4; ++k) {
                if (snapExisting[k] >= 0) {
                    cIdx[k] = static_cast<std::uint32_t>(snapExisting[k]);
                } else {
                    cIdx[k] = static_cast<std::uint32_t>(mesh.verts.size());
                    mesh.verts.push_back(corners[k]);
                }
            }

            ContinuousPatch b1;
            b1.isTriangle = false;
            b1.v[0] = cIdx[0]; b1.v[1] = cIdx[1]; b1.v[2] = cIdx[2]; b1.v[3] = cIdx[3];
            b1.quadOrient = bestOri;
            b1.topRgb = bestTop;
            b1.bottomRgb = bestBot;
            b1.blend = bestBlend;
            b1.triggerLayer = kGradLayerB1;
            b1.pairedAdditive = -1;
            b1.areaWeight = std::max(1.0, static_cast<double>(pix.size()));
            b1.sse = bestErr;

            fp0.push_back(b1);
            for (auto const& px : pix) b1Claimed[px.p] = 1;
            drawPatchToBuf(b1);
            ++emittedB1;
        }
    }

    // -----------------------------------------------------------------------
    // PASS 7: OkLab Palette Quantization + Global Search + 5-Iter LS + Dedup
    // -----------------------------------------------------------------------
    std::vector<std::pair<RGBf, double>> colorSamples;
    bool hasNearBlackAdditive = false;
    bool hasNearWhiteMultiply = false;
    for (auto const& fp : framePatches) {
        for (auto const& p : fp) {
            colorSamples.push_back({p.topRgb, p.areaWeight});
            colorSamples.push_back({p.bottomRgb, p.areaWeight});
            if (p.blend == GradientBlendMode::Additive &&
                (std::max({p.topRgb.r, p.topRgb.g, p.topRgb.b}) <= 8.f ||
                 std::max({p.bottomRgb.r, p.bottomRgb.g, p.bottomRgb.b}) <= 8.f)) {
                hasNearBlackAdditive = true;
            }
            if (p.blend == GradientBlendMode::Multiply &&
                (std::min({p.topRgb.r, p.topRgb.g, p.topRgb.b}) >= 247.f ||
                 std::min({p.bottomRgb.r, p.bottomRgb.g, p.bottomRgb.b}) >= 247.f)) {
                hasNearWhiteMultiply = true;
            }
        }
    }
    if (colorSamples.empty()) return out;

    int const maxOpaqueColors = std::clamp(input.maxColors, 1, 990);
    auto palette = quantizeEndpointsOkLab(colorSamples, maxOpaqueColors, hasNearBlackAdditive, hasNearWhiteMultiply);
    int const opaqueCount = static_cast<int>(palette.size());
    int const fixedPaletteCount = (hasNearBlackAdditive ? 1 : 0) + (hasNearWhiteMultiply ? 1 : 0);

    int const transparentIdx = static_cast<int>(palette.size());
    palette.push_back({0, 0, 0});
    std::vector<float> opacities(palette.size(), 1.f);
    opacities[static_cast<std::size_t>(transparentIdx)] = 0.f;

    struct QuantPatch {
        ContinuousPatch cp;
        int topIdx = 0;
        int botIdx = 0;
        bool active = true;
        PatchSampleCache cache{};
    };
    std::vector<std::vector<QuantPatch>> qFrames(frameCount);
    for (std::size_t f = 0; f < frameCount; ++f) {
        auto const& fp = framePatches[f];
        auto const& rgba = input.frames[f].rgba;
        std::vector<bool> skip(fp.size(), false);
        for (std::size_t i = 0; i < fp.size(); ++i) {
            if (skip[i]) continue;
            auto const& cp = fp[i];
            if (cp.pairedAdditive >= 0 && static_cast<std::size_t>(cp.pairedAdditive) < fp.size()) {
                std::size_t const addIdx = static_cast<std::size_t>(cp.pairedAdditive);
                skip[addIdx] = true;
                auto const& ap = fp[addIdx];
                QuantPatch nqp{cp, 0, 0, true, buildPatchSampleCache(cp, &ap, mesh.verts, rgba, W, H, input.alphaThreshold, nullptr)};
                nqp.cp.pairedAdditive = static_cast<int>(qFrames[f].size() + 1);
                QuantPatch aqp{ap, 0, 0, true, {}};
                qFrames[f].push_back(std::move(nqp));
                qFrames[f].push_back(std::move(aqp));
            } else {
                std::vector<float> const* underlay =
                    (f == 0 && cp.triggerLayer == kGradLayerB1 && cp.blend != GradientBlendMode::Normal && !preB1Buf.empty())
                    ? &preB1Buf : nullptr;
                QuantPatch nqp{cp, 0, 0, true, buildPatchSampleCache(cp, nullptr, mesh.verts, rgba, W, H, input.alphaThreshold, underlay)};
                nqp.cp.pairedAdditive = -1;
                qFrames[f].push_back(std::move(nqp));
            }
        }
    }

    std::vector<int> allPaletteIdx(static_cast<std::size_t>(opaqueCount));
    std::iota(allPaletteIdx.begin(), allPaletteIdx.end(), 0);

    auto assignPatchColors = [&](bool allowDropRedundant) {
        for (std::size_t f = 0; f < frameCount; ++f) {
            auto& qf = qFrames[f];
            for (std::size_t i = 0; i < qf.size(); ++i) {
                auto& qp = qf[i];
                if (!qp.active) continue;

                // Standalone B1 Additive / Multiply against preB1Buf.
                if (qp.cp.triggerLayer == kGradLayerB1 && qp.cp.blend != GradientBlendMode::Normal) {
                    auto const topC = topKNearestPalette(qp.cp.topRgb, palette, opaqueCount, 8);
                    auto const botC = topKNearestPalette(qp.cp.bottomRgb, palette, opaqueCount, 8);
                    int bestT = topC[0], bestB = botC[0];
                    double bestSse = std::numeric_limits<double>::max();
                    for (int ti : topC) {
                        for (int bi : botC) {
                            double const sse = evalB1UnderlaySse(qp.cache, qp.cp.blend, palette[ti], palette[bi]);
                            if (sse < bestSse) {
                                bestSse = sse; bestT = ti; bestB = bi;
                            }
                        }
                    }
                    if (allowDropRedundant && evalB1BaseSse(qp.cache) - bestSse < 1800.0) {
                        qp.active = false;
                        continue;
                    }
                    qp.topIdx = bestT;
                    qp.botIdx = bestB;
                    continue;
                }

                if (qp.cp.blend != GradientBlendMode::Normal) continue;
                bool const hasSec = qp.cp.pairedAdditive >= 0 &&
                    static_cast<std::size_t>(qp.cp.pairedAdditive) < qf.size() &&
                    qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].active;

                if (!hasSec) {
                    auto const topCands = opaqueCount <= 48 ? allPaletteIdx : topKNearestPalette(qp.cp.topRgb, palette, opaqueCount, 12);
                    auto const botCands = opaqueCount <= 48 ? allPaletteIdx : topKNearestPalette(qp.cp.bottomRgb, palette, opaqueCount, 12);
                    int bestT = topCands[0], bestB = botCands[0];
                    double bestSse = std::numeric_limits<double>::max();
                    for (int ti : topCands) {
                        for (int bi : botCands) {
                            double const sse = eval1DStatsSse(qp.cache, palette[ti], palette[bi]);
                            if (sse < bestSse) {
                                bestSse = sse; bestT = ti; bestB = bi;
                            }
                        }
                    }
                    qp.topIdx = bestT;
                    qp.botIdx = bestB;
                } else {
                    auto& aqp = qf[static_cast<std::size_t>(qp.cp.pairedAdditive)];
                    auto const topCands = topKNearestPalette(qp.cp.topRgb, palette, opaqueCount, 6);
                    auto const botCands = topKNearestPalette(qp.cp.bottomRgb, palette, opaqueCount, 6);
                    auto const secTC = topKNearestPalette(aqp.cp.topRgb, palette, opaqueCount, 4);
                    auto const secBC = topKNearestPalette(aqp.cp.bottomRgb, palette, opaqueCount, 4);

                    int bestT = topCands[0], bestB = botCands[0];
                    int bestST = secTC[0], bestSB = secBC[0];
                    double best2D = std::numeric_limits<double>::max();
                    for (int ti : topCands) {
                        for (int bi : botCands) {
                            for (int sti : secTC) {
                                for (int sbi : secBC) {
                                    double const sse = evalCachedPatchSse(
                                        qp.cache, palette[ti], palette[bi], true,
                                        aqp.cp.blend, palette[sti], palette[sbi]);
                                    if (sse < best2D) {
                                        best2D = sse;
                                        bestT = ti; bestB = bi;
                                        bestST = sti; bestSB = sbi;
                                    }
                                }
                            }
                        }
                    }

                    bool keepSec = true;
                    if (allowDropRedundant) {
                        auto const& top1D = opaqueCount <= 48 ? allPaletteIdx : topKNearestPalette(qp.cp.topRgb, palette, opaqueCount, 12);
                        auto const& bot1D = opaqueCount <= 48 ? allPaletteIdx : topKNearestPalette(qp.cp.bottomRgb, palette, opaqueCount, 12);
                        double best1D = std::numeric_limits<double>::max();
                        int best1T = bestT, best1B = bestB;
                        for (int ti : top1D) {
                            for (int bi : bot1D) {
                                double const sse = eval1DStatsSse(qp.cache, palette[ti], palette[bi]);
                                if (sse < best1D) {
                                    best1D = sse; best1T = ti; best1B = bi;
                                }
                            }
                        }
                        if (best1D <= best2D + 140.0) {
                            keepSec = false;
                            bestT = best1T; bestB = best1B;
                        }
                    }

                    qp.topIdx = bestT;
                    qp.botIdx = bestB;
                    if (!keepSec) {
                        aqp.active = false;
                        qp.cp.pairedAdditive = -1;
                    } else {
                        aqp.topIdx = bestST;
                        aqp.botIdx = bestSB;
                    }
                }
            }
        }
    };

    assignPatchColors(true);

    // Post-quantization B4 culling: deactivate B3 patches well-represented by quantized B4.
    if (!animated && !qFrames[0].empty() &&
        qFrames[0][0].cp.triggerLayer == kGradLayerB4 && qFrames[0][0].active) {
        auto& qf = qFrames[0];
        auto const& bg = qf[0];
        std::uint32_t bgBl = 0, bgBr = 0, bgTl = 0, bgTr = 0;
        patchStripIndices(bg.cp, bgBl, bgBr, bgTl, bgTr);
        auto const& vBgBl = mesh.verts[bgBl];
        auto const& vBgBr = mesh.verts[bgBr];
        auto const& vBgTl = mesh.verts[bgTl];
        auto const& vBgTr = mesh.verts[bgTr];
        Color const bgTop = palette[bg.topIdx];
        Color const bgBot = palette[bg.botIdx];

        int activeB3 = 0;
        for (std::size_t i = 1; i < qf.size(); ++i) {
            if (qf[i].active && qf[i].cp.triggerLayer == kGradLayerB3) ++activeB3;
        }
        for (std::size_t i = 1; i < qf.size() && activeB3 > 1; ++i) {
            auto& qp = qf[i];
            if (!qp.active || qp.cp.triggerLayer != kGradLayerB3 || qp.cp.pairedAdditive >= 0) continue;
            double const b3Sse = eval1DStatsSse(qp.cache, palette[qp.topIdx], palette[qp.botIdx]);
            double b4Sse = 0.0;
            for (auto const& px : qp.cache.pixels) {
                float tb = 0.f;
                evalQuadStripT(vBgBl, vBgBr, vBgTl, vBgTr, px.px + 0.5, px.py + 0.5, tb);
                double const pr = bgBot.r * (1.f - tb) + bgTop.r * tb;
                double const pg = bgBot.g * (1.f - tb) + bgTop.g * tb;
                double const pb = bgBot.b * (1.f - tb) + bgTop.b * tb;
                double const dr = pr - px.r, dg = pg - px.g, db = pb - px.b;
                b4Sse += dr * dr + dg * dg + db * db;
            }
            if (b4Sse <= b3Sse * 1.12 + 30.0 * qp.cache.n) {
                qp.active = false;
                --activeB3;
            }
        }
    }

    auto runLeastSquaresRefinement = [&](int iters) {
        for (int refineIter = 0; refineIter < iters; ++refineIter) {
            std::vector<std::array<double, 3>> num(static_cast<std::size_t>(opaqueCount), {0.0, 0.0, 0.0});
            std::vector<std::array<double, 3>> den(static_cast<std::size_t>(opaqueCount), {0.0, 0.0, 0.0});

            auto addLinearTerm = [&](int idx, int ch, double coeff, double target, double weight) {
                num[idx][ch] += weight * coeff * target;
                den[idx][ch] += weight * coeff * coeff;
            };

            for (std::size_t f = 0; f < frameCount; ++f) {
                auto const& qf = qFrames[f];
                for (std::size_t i = 0; i < qf.size(); ++i) {
                    auto const& qp = qf[i];
                    if (!qp.active) continue;

                    // Standalone B1 Additive / Multiply
                    if (qp.cp.triggerLayer == kGradLayerB1 && qp.cp.blend != GradientBlendMode::Normal) {
                        Color const topC = palette[qp.topIdx];
                        Color const botC = palette[qp.botIdx];
                        for (auto const& px : qp.cache.pixels) {
                            double const t = px.tNorm;
                            double const u = 1.0 - t;
                            double const tgt[3] = {static_cast<double>(px.r), static_cast<double>(px.g), static_cast<double>(px.b)};
                            double const base[3] = {px.baseR, px.baseG, px.baseB};
                            double const topF[3] = {static_cast<double>(topC.r), static_cast<double>(topC.g), static_cast<double>(topC.b)};
                            double const botF[3] = {static_cast<double>(botC.r), static_cast<double>(botC.g), static_cast<double>(botC.b)};
                            for (int k = 0; k < 3; ++k) {
                                if (qp.cp.blend == GradientBlendMode::Multiply) {
                                    double const b = std::max(1.0 / 255.0, base[k] / 255.0);
                                    if (qp.topIdx != qp.botIdx) {
                                        addLinearTerm(qp.topIdx, k, b * t, tgt[k] - b * u * botF[k], 1.0);
                                        addLinearTerm(qp.botIdx, k, b * u, tgt[k] - b * t * topF[k], 1.0);
                                    } else {
                                        addLinearTerm(qp.topIdx, k, b, tgt[k], 1.0);
                                    }
                                } else {
                                    if (qp.topIdx != qp.botIdx) {
                                        addLinearTerm(qp.topIdx, k, t, tgt[k] - base[k] - u * botF[k], 1.0);
                                        addLinearTerm(qp.botIdx, k, u, tgt[k] - base[k] - t * topF[k], 1.0);
                                    } else {
                                        addLinearTerm(qp.topIdx, k, 1.0, tgt[k] - base[k], 1.0);
                                    }
                                }
                            }
                        }
                        continue;
                    }

                    if (qp.cp.blend != GradientBlendMode::Normal) continue;
                    double const pw = (qp.cp.triggerLayer == kGradLayerB4) ? 0.05 : 1.0;
                    bool const hasSec = qp.cp.pairedAdditive >= 0 &&
                        static_cast<std::size_t>(qp.cp.pairedAdditive) < qf.size() &&
                        qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].active;
                    Color const nTop = palette[qp.topIdx];
                    Color const nBot = palette[qp.botIdx];
                    Color sTop{}, sBot{};
                    int sTopIdx = 0, sBotIdx = 0;
                    GradientBlendMode sBlend = GradientBlendMode::Additive;
                    if (hasSec) {
                        auto const& aqp = qf[static_cast<std::size_t>(qp.cp.pairedAdditive)];
                        sTopIdx = aqp.topIdx;
                        sBotIdx = aqp.botIdx;
                        sTop = palette[sTopIdx];
                        sBot = palette[sBotIdx];
                        sBlend = aqp.cp.blend;
                    }

                    for (auto const& px : qp.cache.pixels) {
                        double const tN = px.tNorm, uN = 1.0 - tN;
                        double const tS = px.tAdd, uS = 1.0 - tS;
                        double const tgt[3] = {static_cast<double>(px.r), static_cast<double>(px.g), static_cast<double>(px.b)};
                        double const nt[3] = {static_cast<double>(nTop.r), static_cast<double>(nTop.g), static_cast<double>(nTop.b)};
                        double const nb[3] = {static_cast<double>(nBot.r), static_cast<double>(nBot.g), static_cast<double>(nBot.b)};
                        double const st[3] = {static_cast<double>(sTop.r), static_cast<double>(sTop.g), static_cast<double>(sTop.b)};
                        double const sb[3] = {static_cast<double>(sBot.r), static_cast<double>(sBot.g), static_cast<double>(sBot.b)};

                        for (int k = 0; k < 3; ++k) {
                            if (!hasSec) {
                                if (qp.topIdx != qp.botIdx) {
                                    addLinearTerm(qp.topIdx, k, tN, tgt[k] - uN * nb[k], pw);
                                    addLinearTerm(qp.botIdx, k, uN, tgt[k] - tN * nt[k], pw);
                                } else {
                                    addLinearTerm(qp.topIdx, k, 1.0, tgt[k], pw);
                                }
                            } else if (sBlend == GradientBlendMode::Multiply) {
                                double const mFac = std::clamp((st[k] * tS + sb[k] * uS) / 255.0, 0.01, 1.0);
                                double const nFac = std::clamp((nt[k] * tN + nb[k] * uN) / 255.0, 0.01, 1.0);
                                if (qp.topIdx != qp.botIdx) {
                                    addLinearTerm(qp.topIdx, k, mFac * tN, tgt[k] - mFac * uN * nb[k], pw);
                                    addLinearTerm(qp.botIdx, k, mFac * uN, tgt[k] - mFac * tN * nt[k], pw);
                                } else {
                                    addLinearTerm(qp.topIdx, k, mFac, tgt[k], pw);
                                }
                                if (sTopIdx != sBotIdx) {
                                    addLinearTerm(sTopIdx, k, nFac * tS, tgt[k] - nFac * uS * sb[k], pw);
                                    addLinearTerm(sBotIdx, k, nFac * uS, tgt[k] - nFac * tS * st[k], pw);
                                } else {
                                    addLinearTerm(sTopIdx, k, nFac, tgt[k], pw);
                                }
                            } else {
                                double const addV = st[k] * tS + sb[k] * uS;
                                double const normV = nt[k] * tN + nb[k] * uN;
                                if (qp.topIdx != qp.botIdx) {
                                    addLinearTerm(qp.topIdx, k, tN, tgt[k] - addV - uN * nb[k], pw);
                                    addLinearTerm(qp.botIdx, k, uN, tgt[k] - addV - tN * nt[k], pw);
                                } else {
                                    addLinearTerm(qp.topIdx, k, 1.0, tgt[k] - addV, pw);
                                }
                                if (sTopIdx != sBotIdx) {
                                    addLinearTerm(sTopIdx, k, tS, tgt[k] - normV - uS * sb[k], pw);
                                    addLinearTerm(sBotIdx, k, uS, tgt[k] - normV - tS * st[k], pw);
                                } else {
                                    addLinearTerm(sTopIdx, k, 1.0, tgt[k] - normV, pw);
                                }
                            }
                        }
                    }
                }
            }

            for (int c = fixedPaletteCount; c < opaqueCount; ++c) {
                RGBf updated{
                    static_cast<float>(palette[c].r),
                    static_cast<float>(palette[c].g),
                    static_cast<float>(palette[c].b)
                };
                if (den[c][0] > 1.0) updated.r = static_cast<float>(num[c][0] / den[c][0]);
                if (den[c][1] > 1.0) updated.g = static_cast<float>(num[c][1] / den[c][1]);
                if (den[c][2] > 1.0) updated.b = static_cast<float>(num[c][2] / den[c][2]);
                palette[c] = roundColor(updated);
            }
            assignPatchColors(false);
        }
    };

    runLeastSquaresRefinement(4);

    // -----------------------------------------------------------------------
    // PASS 7B: Quantized-Aware Vertex Polish (static frame)
    // -----------------------------------------------------------------------
    if (!animated && !qFrames[0].empty()) {
        auto& qf = qFrames[0];
        std::vector<std::uint8_t> qPinned = pinnedBoundary;
        qPinned.resize(mesh.verts.size(), 0);
        std::vector<std::vector<std::size_t>> vQPatches(mesh.verts.size());

        for (std::size_t pi = 0; pi < qf.size(); ++pi) {
            auto const& qp = qf[pi];
            if (!qp.active) continue;
            int const nv = qp.cp.isTriangle ? 3 : 4;
            if (qp.cp.triggerLayer == kGradLayerB4 || qp.cp.triggerLayer == kGradLayerB1) {
                for (int k = 0; k < nv; ++k) qPinned[qp.cp.v[k]] = 1;
            } else if (qp.cp.triggerLayer == kGradLayerB3 && qp.cp.blend == GradientBlendMode::Normal) {
                for (int k = 0; k < nv; ++k) vQPatches[qp.cp.v[k]].push_back(pi);
            }
        }

        std::vector<std::uint8_t> dirty(qf.size(), 0);
        for (float step : {0.5f, 0.25f}) {
            for (std::size_t vi = 0; vi < mesh.verts.size(); ++vi) {
                auto const& pList = vQPatches[vi];
                if (pList.empty() || qPinned[vi]) continue;
                GradientVertex const orig = mesh.verts[vi];
                if (isCorner(orig)) continue;

                double curSse = 0.0;
                std::vector<int> nbs;
                for (std::size_t pi : pList) {
                    auto const& qp = qf[pi];
                    bool const hasSec = qp.cp.pairedAdditive >= 0 &&
                        static_cast<std::size_t>(qp.cp.pairedAdditive) < qf.size() &&
                        qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].active;
                    ContinuousPatch const* secP = hasSec ? &qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].cp : nullptr;
                    Color const sTop = hasSec ? palette[qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].topIdx] : Color{};
                    Color const sBot = hasSec ? palette[qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].botIdx] : Color{};
                    if (dirty[pi]) {
                        auto const ev = evalQuantizedPatchDirectSse(
                            qp.cp, secP, mesh.verts, refRgba, W, H, input.alphaThreshold,
                            palette[qp.topIdx], palette[qp.botIdx], sTop, sBot);
                        curSse += ev.second;
                    } else {
                        curSse += evalCachedPatchSse(
                            qp.cache, palette[qp.topIdx], palette[qp.botIdx],
                            hasSec, hasSec ? secP->blend : GradientBlendMode::Additive, sTop, sBot);
                    }
                    int const nv = qp.cp.isTriangle ? 3 : 4;
                    for (int k = 0; k < nv; ++k) {
                        int const vk = static_cast<int>(qp.cp.v[k]);
                        if (vk != static_cast<int>(vi)) nbs.push_back(vk);
                    }
                }
                if (curSse < 120.0) continue;

                bool const pinX = std::abs(orig.x - minX) < 0.05f || std::abs(orig.x - maxX) < 0.05f;
                bool const pinY = std::abs(orig.y - minY) < 0.05f || std::abs(orig.y - maxY) < 0.05f;
                double bestSse = curSse * 0.995;
                GradientVertex bestPos = orig;
                bool moved = false;

                constexpr int dx8[8] = {-1, 1, 0, 0, -1, 1, -1, 1};
                constexpr int dy8[8] = {0, 0, -1, 1, -1, -1, 1, 1};
                for (int dir = 0; dir < 8; ++dir) {
                    if (pinX && dx8[dir] != 0) continue;
                    if (pinY && dy8[dir] != 0) continue;
                    float const nx = std::clamp(orig.x + dx8[dir] * step, static_cast<float>(minX), static_cast<float>(maxX));
                    float const ny = std::clamp(orig.y + dy8[dir] * step, static_cast<float>(minY), static_cast<float>(maxY));
                    if (std::abs(nx - orig.x) < 1e-3f && std::abs(ny - orig.y) < 1e-3f) continue;

                    bool tooClose = false;
                    for (int nb : nbs) {
                        if (std::hypot(mesh.verts[nb].x - nx, mesh.verts[nb].y - ny) < 2.0f) {
                            tooClose = true;
                            break;
                        }
                    }
                    if (tooClose) continue;

                    mesh.verts[vi] = {nx, ny};
                    bool validAll = true;
                    double candSse = 0.0;
                    for (std::size_t pi : pList) {
                        auto const& qp = qf[pi];
                        if (!qp.cp.isTriangle) {
                            auto const& v0 = mesh.verts[qp.cp.v[0]];
                            auto const& v1 = mesh.verts[qp.cp.v[1]];
                            auto const& v2 = mesh.verts[qp.cp.v[2]];
                            auto const& v3 = mesh.verts[qp.cp.v[3]];
                            float const bw = std::max({v0.x, v1.x, v2.x, v3.x}) - std::min({v0.x, v1.x, v2.x, v3.x});
                            float const bh = std::max({v0.y, v1.y, v2.y, v3.y}) - std::min({v0.y, v1.y, v2.y, v3.y});
                            if (bw <= 1.2f || bh <= 1.2f ||
                                !isStrictConvexQuad({static_cast<int>(qp.cp.v[0]), static_cast<int>(qp.cp.v[1]),
                                                     static_cast<int>(qp.cp.v[2]), static_cast<int>(qp.cp.v[3])})) {
                                validAll = false;
                                break;
                            }
                        } else {
                            auto const& p0 = mesh.verts[qp.cp.v[0]];
                            auto const& p1 = mesh.verts[qp.cp.v[1]];
                            auto const& p2 = mesh.verts[qp.cp.v[2]];
                            float const bw = std::max({p0.x, p1.x, p2.x}) - std::min({p0.x, p1.x, p2.x});
                            float const bh = std::max({p0.y, p1.y, p2.y}) - std::min({p0.y, p1.y, p2.y});
                            if (bw <= 1.2f || bh <= 1.2f ||
                                orient2d(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) <= 0.5 ||
                                triMinAltitude(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y) < 1.6f) {
                                validAll = false;
                                break;
                            }
                        }

                        bool const hasSec = qp.cp.pairedAdditive >= 0 &&
                            static_cast<std::size_t>(qp.cp.pairedAdditive) < qf.size() &&
                            qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].active;
                        ContinuousPatch const* secP = hasSec ? &qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].cp : nullptr;
                        Color const sTop = hasSec ? palette[qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].topIdx] : Color{};
                        Color const sBot = hasSec ? palette[qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].botIdx] : Color{};
                        auto const ev = evalQuantizedPatchDirectSse(
                            qp.cp, secP, mesh.verts, refRgba, W, H, input.alphaThreshold,
                            palette[qp.topIdx], palette[qp.botIdx], sTop, sBot);
                        if (!ev.first) { validAll = false; break; }
                        candSse += ev.second;
                    }
                    if (validAll && candSse < bestSse) {
                        bestSse = candSse;
                        bestPos = {nx, ny};
                        moved = true;
                    }
                }
                if (moved) {
                    mesh.verts[vi] = bestPos;
                    for (std::size_t pi : pList) dirty[pi] = 1;
                } else {
                    mesh.verts[vi] = orig;
                }
            }
        }

        bool anyDirty = false;
        for (std::size_t pi = 0; pi < qf.size(); ++pi) {
            if (!dirty[pi] || !qf[pi].active) continue;
            anyDirty = true;
            auto& qp = qf[pi];
            bool const hasSec = qp.cp.pairedAdditive >= 0 &&
                static_cast<std::size_t>(qp.cp.pairedAdditive) < qf.size() &&
                qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].active;
            ContinuousPatch const* secP = hasSec ? &qf[static_cast<std::size_t>(qp.cp.pairedAdditive)].cp : nullptr;
            qf[pi].cache = buildPatchSampleCache(qp.cp, secP, mesh.verts, refRgba, W, H, input.alphaThreshold, nullptr);
        }
        if (anyDirty) runLeastSquaresRefinement(2);
    }

    // -----------------------------------------------------------------------
    // PASS 7C: Post-Quantization Same-Color & Low-Loss Patch Coalescing
    // -----------------------------------------------------------------------
    for (std::size_t f = 0; f < frameCount; ++f) {
        auto& qf = qFrames[f];
        auto const& rgba = input.frames[f].rgba;

        auto fitBestQuantizedQuad = [&](
            std::array<int, 4> const& cyc,
            int& outOri,
            int& outTopIdx,
            int& outBotIdx,
            double& outSse,
            PatchSampleCache& outCache
        ) -> bool {
            ContinuousPatch testCp;
            testCp.isTriangle = false;
            testCp.v[0] = static_cast<std::uint32_t>(cyc[0]);
            testCp.v[1] = static_cast<std::uint32_t>(cyc[1]);
            testCp.v[2] = static_cast<std::uint32_t>(cyc[2]);
            testCp.v[3] = static_cast<std::uint32_t>(cyc[3]);
            testCp.blend = GradientBlendMode::Normal;
            testCp.triggerLayer = kGradLayerB3;

            double bestSse = std::numeric_limits<double>::max();
            bool found = false;
            for (int ori = 0; ori < 2; ++ori) {
                testCp.quadOrient = ori;
                auto cache = buildPatchSampleCache(testCp, nullptr, mesh.verts, rgba, W, H, input.alphaThreshold, nullptr);
                if (cache.n <= 0.5) continue;

                RGBf meanRgb{
                    static_cast<float>(cache.sumC[0] / cache.n),
                    static_cast<float>(cache.sumC[1] / cache.n),
                    static_cast<float>(cache.sumC[2] / cache.n)
                };
                auto const cands = opaqueCount <= 48 ? allPaletteIdx : topKNearestPalette(meanRgb, palette, opaqueCount, 12);
                int bT = cands[0], bB = cands[0];
                double bSse = std::numeric_limits<double>::max();
                for (int ti : cands) {
                    for (int bi : cands) {
                        double const sse = eval1DStatsSse(cache, palette[ti], palette[bi]);
                        if (sse < bSse) { bSse = sse; bT = ti; bB = bi; }
                    }
                }
                if (bSse < bestSse) {
                    bestSse = bSse;
                    outOri = ori;
                    outTopIdx = bT;
                    outBotIdx = bB;
                    outSse = bSse;
                    outCache = std::move(cache);
                    found = true;
                }
            }
            return found;
        };

        auto isBoundaryPinned = [&](int vi) {
            return vi >= 0 && static_cast<std::size_t>(vi) < pinnedBoundary.size() && pinnedBoundary[vi] != 0;
        };

        for (int sweep = 0; sweep < 2; ++sweep) {
            std::unordered_map<std::uint64_t, std::vector<std::size_t>> pEdges;
            std::vector<int> vertDeg(mesh.verts.size(), 0);
            pEdges.reserve(qf.size() * 4);
            for (std::size_t i = 0; i < qf.size(); ++i) {
                auto const& qp = qf[i];
                if (!qp.active || qp.cp.triggerLayer != kGradLayerB3 ||
                    qp.cp.blend != GradientBlendMode::Normal || qp.cp.pairedAdditive >= 0) {
                    continue;
                }
                int const nv = qp.cp.isTriangle ? 3 : 4;
                for (int k = 0; k < nv; ++k) {
                    int const a = static_cast<int>(qp.cp.v[k]);
                    int const b = static_cast<int>(qp.cp.v[(k + 1) % nv]);
                    vertDeg[a] += 1;
                    pEdges[meshEdgeKey(a, b)].push_back(i);
                }
            }

            std::vector<std::uint8_t> touched(qf.size(), 0);
            int merged = 0;
            for (auto const& [ek, list] : pEdges) {
                if (list.size() != 2) continue;
                std::size_t const i1 = list[0], i2 = list[1];
                if (touched[i1] || touched[i2] || !qf[i1].active || !qf[i2].active) continue;

                auto& q1 = qf[i1];
                auto& q2 = qf[i2];
                bool const bothSolidSame = (q1.topIdx == q1.botIdx) && (q2.topIdx == q2.botIdx) && (q1.topIdx == q2.topIdx);
                double const sse1 = eval1DStatsSse(q1.cache, palette[q1.topIdx], palette[q1.botIdx]);
                double const sse2 = eval1DStatsSse(q2.cache, palette[q2.topIdx], palette[q2.botIdx]);

                auto tryCommitCyc = [&](std::size_t keepIdx, std::size_t dropIdx, std::array<int, 4> const& cyc) -> bool {
                    if (!isStrictConvexQuad(cyc)) return false;
                    if (bothSolidSame) {
                        ContinuousPatch mCp;
                        mCp.isTriangle = false;
                        for (int s = 0; s < 4; ++s) mCp.v[s] = static_cast<std::uint32_t>(cyc[s]);
                        mCp.quadOrient = 0;
                        mCp.blend = GradientBlendMode::Normal;
                        mCp.triggerLayer = kGradLayerB3;
                        auto cache = buildPatchSampleCache(mCp, nullptr, mesh.verts, rgba, W, H, input.alphaThreshold, nullptr);
                        if (cache.n <= 0.5) return false;
                        qf[keepIdx].cp = mCp;
                        qf[keepIdx].cp.areaWeight = cache.n;
                        qf[keepIdx].cache = std::move(cache);
                        qf[dropIdx].active = false;
                        touched[keepIdx] = 1;
                        touched[dropIdx] = 1;
                        ++merged;
                        return true;
                    }
                    int ori = 0, topI = 0, botI = 0;
                    double mSse = 0.0;
                    PatchSampleCache mCache;
                    if (!fitBestQuantizedQuad(cyc, ori, topI, botI, mSse, mCache)) return false;
                    if (mSse <= (sse1 + sse2) * 1.08 + 28.0 * mCache.n) {
                        ContinuousPatch mCp;
                        mCp.isTriangle = false;
                        for (int s = 0; s < 4; ++s) mCp.v[s] = static_cast<std::uint32_t>(cyc[s]);
                        mCp.quadOrient = ori;
                        mCp.blend = GradientBlendMode::Normal;
                        mCp.triggerLayer = kGradLayerB3;
                        mCp.areaWeight = mCache.n;
                        qf[keepIdx].cp = mCp;
                        qf[keepIdx].topIdx = topI;
                        qf[keepIdx].botIdx = botI;
                        qf[keepIdx].cache = std::move(mCache);
                        qf[dropIdx].active = false;
                        touched[keepIdx] = 1;
                        touched[dropIdx] = 1;
                        ++merged;
                        return true;
                    }
                    return false;
                };

                int const uEdge = static_cast<int>(ek >> 32);
                int const vEdge = static_cast<int>(ek & 0xFFFFFFFFu);

                if (q1.cp.isTriangle && q2.cp.isTriangle) {
                    int a = -1, b = -1, c = -1, d = -1;
                    for (int k = 0; k < 3; ++k) {
                        int const vk = static_cast<int>(q1.cp.v[k]);
                        if (vk == static_cast<int>(q2.cp.v[0]) ||
                            vk == static_cast<int>(q2.cp.v[1]) ||
                            vk == static_cast<int>(q2.cp.v[2])) {
                            if (b < 0) b = vk; else c = vk;
                        } else {
                            a = vk;
                        }
                    }
                    for (int k = 0; k < 3; ++k) {
                        int const vk = static_cast<int>(q2.cp.v[k]);
                        if (vk != b && vk != c) { d = vk; break; }
                    }
                    if (a < 0 || b < 0 || c < 0 || d < 0 || a == d) continue;
                    std::array<int, 4> cyc{};
                    if (!checkConvexQuad(mesh.verts, a, b, c, d, cyc)) continue;
                    tryCommitCyc(i1, i2, cyc);
                } else if (!q1.cp.isTriangle && !q2.cp.isTriangle) {
                    int k1 = findDirEdge(q1.cp, uEdge, vEdge);
                    int k2 = findDirEdge(q2.cp, vEdge, uEdge);
                    if (k1 < 0 || k2 < 0) {
                        k1 = findDirEdge(q1.cp, vEdge, uEdge);
                        k2 = findDirEdge(q2.cp, uEdge, vEdge);
                    }
                    if (k1 < 0 || k2 < 0) continue;
                    int const u = static_cast<int>(q1.cp.v[k1]);
                    int const v = static_cast<int>(q1.cp.v[(k1 + 1) % 4]);
                    int const p1_0 = static_cast<int>(q1.cp.v[(k1 + 2) % 4]);
                    int const p1_1 = static_cast<int>(q1.cp.v[(k1 + 3) % 4]);
                    int const p2_2 = static_cast<int>(q2.cp.v[(k2 + 2) % 4]);
                    int const p2_3 = static_cast<int>(q2.cp.v[(k2 + 3) % 4]);
                    float const dU = pointToSegDist(mesh.verts[u], mesh.verts[p1_1], mesh.verts[p2_2]);
                    float const dV = pointToSegDist(mesh.verts[v], mesh.verts[p2_3], mesh.verts[p1_0]);
                    bool const crackSafe = (dU <= 0.05f && dV <= 0.05f);
                    if (!crackSafe) continue;
                    tryCommitCyc(i1, i2, {p1_0, p1_1, p2_2, p2_3});
                } else {
                    std::size_t const qIdx = q1.cp.isTriangle ? i2 : i1;
                    std::size_t const tIdx = q1.cp.isTriangle ? i1 : i2;
                    auto const& pq = qf[qIdx].cp;
                    auto const& pt = qf[tIdx].cp;
                    int k1 = findDirEdge(pq, uEdge, vEdge);
                    int k2 = findDirEdge(pt, vEdge, uEdge);
                    if (k1 < 0 || k2 < 0) {
                        k1 = findDirEdge(pq, vEdge, uEdge);
                        k2 = findDirEdge(pt, uEdge, vEdge);
                    }
                    if (k1 < 0 || k2 < 0) continue;
                    int const u = static_cast<int>(pq.v[k1]);
                    int const v = static_cast<int>(pq.v[(k1 + 1) % 4]);
                    int const p1_0 = static_cast<int>(pq.v[(k1 + 2) % 4]);
                    int const p1_1 = static_cast<int>(pq.v[(k1 + 3) % 4]);
                    int const cVert = static_cast<int>(pt.v[(k2 + 2) % 3]);

                    auto canDrop = [&](int dropV, int segA, int segB) {
                        float const d = pointToSegDist(mesh.verts[dropV], mesh.verts[segA], mesh.verts[segB]);
                        return d <= 0.05f;
                    };
                    if (!(canDrop(u, p1_1, cVert) && tryCommitCyc(qIdx, tIdx, {p1_0, p1_1, cVert, v}))) {
                        if (canDrop(v, cVert, p1_0)) {
                            tryCommitCyc(qIdx, tIdx, {p1_0, p1_1, u, cVert});
                        }
                    }
                }
            }
            if (merged == 0) break;
        }
    }

    runLeastSquaresRefinement(1);

    // Build final GradientPatch list with static deduplication and slot reuse for animations.
    std::vector<GradientPatch> finalPatches;
    std::size_t emittedGradients = 0;

    auto toGradientPatch = [&](QuantPatch const& qp, std::uint32_t slot, std::int32_t frame) {
        GradientPatch gp;
        patchStripIndices(qp.cp, gp.bl, gp.br, gp.tl, gp.tr);
        gp.topColor = static_cast<std::uint16_t>(qp.topIdx);
        gp.bottomColor = static_cast<std::uint16_t>(qp.botIdx);
        gp.blend = qp.cp.blend;
        gp.triggerLayer = qp.cp.triggerLayer;
        gp.slot = slot;
        gp.frame = frame;
        return gp;
    };

    if (!animated) {
        std::uint32_t slot = 0;
        for (auto const& qp : qFrames[0]) {
            if (!qp.active) continue;
            finalPatches.push_back(toGradientPatch(qp, slot++, -1));
            ++emittedGradients;
        }
    } else {
        auto patchKey = [](GradientPatch const& g) -> std::string {
            std::string s;
            s.reserve(48);
            s += std::to_string(g.bl) + ',' + std::to_string(g.br) + ',' +
                 std::to_string(g.tl) + ',' + std::to_string(g.tr) + ',' +
                 std::to_string(g.topColor) + ',' + std::to_string(g.bottomColor) + ',' +
                 std::to_string(static_cast<int>(g.blend)) + ',' +
                 std::to_string(static_cast<int>(g.triggerLayer));
            return s;
        };

        std::vector<std::vector<GradientPatch>> perFrame(frameCount);
        std::unordered_map<std::string, int> presenceCount;
        for (std::size_t f = 0; f < frameCount; ++f) {
            std::unordered_map<std::string, int> seenInFrame;
            for (auto const& qp : qFrames[f]) {
                if (!qp.active) continue;
                GradientPatch gp = toGradientPatch(qp, 0, static_cast<std::int32_t>(f));
                std::string const k = patchKey(gp);
                int const nth = ++seenInFrame[k];
                presenceCount[k + '#' + std::to_string(nth)] += 1;
                perFrame[f].push_back(gp);
            }
        }

        std::vector<GradientPatch> staticPatches;
        std::unordered_map<std::string, int> emitStaticIdx;
        std::vector<std::vector<GradientPatch>> dynPerFrame(frameCount);
        for (std::size_t f = 0; f < frameCount; ++f) {
            std::unordered_map<std::string, int> seenInFrame;
            for (auto p : perFrame[f]) {
                std::string const occKey = patchKey(p) + '#' + std::to_string(++seenInFrame[patchKey(p)]);
                if (presenceCount[occKey] == static_cast<int>(frameCount)) {
                    if (f == 0) {
                        p.frame = -1;
                        p.slot = static_cast<std::uint32_t>(staticPatches.size());
                        staticPatches.push_back(p);
                        ++emittedGradients;
                    }
                } else {
                    dynPerFrame[f].push_back(p);
                }
            }
        }
        finalPatches.insert(finalPatches.end(), staticPatches.begin(), staticPatches.end());

        std::size_t const staticCount = staticPatches.size();
        std::size_t maxDynSlots = 0;
        for (auto const& pf : dynPerFrame) maxDynSlots = std::max(maxDynSlots, pf.size());
        std::size_t prevActive = 0;
        for (std::size_t f = 0; f < frameCount; ++f) {
            std::size_t const curCount = dynPerFrame[f].size();
            for (std::size_t i = 0; i < curCount; ++i) {
                auto p = dynPerFrame[f][i];
                p.slot = static_cast<std::uint32_t>(staticCount + i);
                finalPatches.push_back(p);
                emittedGradients += (f == 0 && input.loop) ? 2 : 1;
            }
            std::size_t const disableEnd = f == 0 ? (input.loop ? maxDynSlots : 0) : prevActive;
            for (std::size_t s = curCount; s < disableEnd; ++s) {
                GradientPatch dp;
                dp.slot = static_cast<std::uint32_t>(staticCount + s);
                dp.frame = static_cast<std::int32_t>(f);
                dp.disable = true;
                finalPatches.push_back(dp);
                emittedGradients += (f == 0 && input.loop) ? 2 : 1;
            }
            prevActive = curCount;
        }
    }

    auto compactVertices = [&](std::vector<GradientVertex> const& srcVerts) {
        std::vector<std::uint8_t> usedVert(srcVerts.size(), 0);
        for (auto const& p : finalPatches) {
            if (p.disable) continue;
            usedVert[p.bl] = 1;
            usedVert[p.br] = 1;
            usedVert[p.tl] = 1;
            usedVert[p.tr] = 1;
        }
        std::vector<std::uint32_t> remap(srcVerts.size(), 0);
        std::vector<GradientVertex> compact;
        compact.reserve(srcVerts.size());
        for (std::size_t i = 0; i < srcVerts.size(); ++i) {
            if (!usedVert[i]) continue;
            remap[i] = static_cast<std::uint32_t>(compact.size());
            compact.push_back(srcVerts[i]);
        }
        for (auto& p : finalPatches) {
            if (p.disable) continue;
            p.bl = remap[p.bl];
            p.br = remap[p.br];
            p.tl = remap[p.tl];
            p.tr = remap[p.tr];
        }
        return compact;
    };

    auto compactVerts = compactVertices(mesh.verts);

    // Strict budget guard: drop B1 overlays first, then B2 passes, then trailing patches,
    // and re-compact vertices if any patches were dropped.
    auto totalObjs = [&]() {
        return compactVerts.size() + emittedGradients + animSpawnTriggers;
    };
    bool trimmed = false;
    if (totalObjs() > static_cast<std::size_t>(budget)) {
        std::vector<GradientPatch> pruned;
        pruned.reserve(finalPatches.size());
        std::size_t droppedCost = 0;
        std::size_t const excess = totalObjs() - static_cast<std::size_t>(budget);
        for (auto const& p : finalPatches) {
            if (droppedCost < excess && !p.disable && p.triggerLayer == kGradLayerB1) {
                droppedCost += (p.frame == 0 && input.loop) ? 2 : 1;
                trimmed = true;
                continue;
            }
            pruned.push_back(p);
        }
        finalPatches = std::move(pruned);
        emittedGradients -= std::min(emittedGradients, droppedCost);
    }
    if (totalObjs() > static_cast<std::size_t>(budget)) {
        std::vector<GradientPatch> pruned;
        pruned.reserve(finalPatches.size());
        std::size_t droppedCost = 0;
        std::size_t const excess = totalObjs() - static_cast<std::size_t>(budget);
        for (auto const& p : finalPatches) {
            if (droppedCost < excess && !p.disable && p.triggerLayer == kGradLayerB2) {
                droppedCost += (p.frame == 0 && input.loop) ? 2 : 1;
                trimmed = true;
                continue;
            }
            pruned.push_back(p);
        }
        finalPatches = std::move(pruned);
        emittedGradients -= std::min(emittedGradients, droppedCost);
    }
    while (!finalPatches.empty() && totalObjs() > static_cast<std::size_t>(budget)) {
        auto const& back = finalPatches.back();
        std::size_t const cost = (back.frame == 0 && input.loop) ? 2 : 1;
        emittedGradients -= std::min(emittedGradients, cost);
        finalPatches.pop_back();
        trimmed = true;
    }
    if (trimmed) {
        compactVerts = compactVertices(compactVerts);
    }

    out.palette = std::move(palette);
    out.paletteOpacities = std::move(opacities);
    out.transparentPaletteIndex = transparentIdx;
    out.vertices = std::move(compactVerts);
    out.patches = std::move(finalPatches);
    out.anchorObjects = out.vertices.size();
    out.gradientObjects = emittedGradients;
    out.animSpawnTriggers = animSpawnTriggers;

    int triCount = 0;
    int quadCount = 0;
    int addCount = 0;
    int mulCount = 0;
    int b1Count = 0;
    for (auto const& p : out.patches) {
        if (p.disable) continue;
        if (p.triggerLayer == kGradLayerB1) ++b1Count;
        if (p.blend == GradientBlendMode::Additive) {
            ++addCount;
        } else if (p.blend == GradientBlendMode::Multiply) {
            ++mulCount;
        } else if (p.tl == p.tr || p.bl == p.br) {
            ++triCount;
        } else {
            ++quadCount;
        }
    }
    out.strategy = "vertx/2903";
    if (quadCount > 0) out.strategy += "+quad";
    if (triCount > 0) out.strategy += "+tri";
    if (addCount > 0) out.strategy += "+add";
    if (mulCount > 0) out.strategy += "+mul";
    if (b1Count > 0) out.strategy += "+b1";
    if (animated) out.strategy += input.loop ? "+loop" : "+once";
    return out;
}

} // namespace paimon::gifimport
