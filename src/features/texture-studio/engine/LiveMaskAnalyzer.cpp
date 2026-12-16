#include "LiveMaskAnalyzer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <mutex>
#include <thread>
#include <tuple>

namespace paimon::texture_studio {
namespace {

enum PixelClass : std::uint8_t {
    kTrans = 0,
    kDark = 1,
    kWhite = 2,
    kGray = 3,
    kChroma = 4,
};

enum SourceFamily : std::uint8_t {
    kFamNone = 0,
    kFamGreen,
    kFamCyan,
    kFamBlue,
    kFamPink,
    kFamRed,
    kFamBrown,
    kFamGold,
    kFamGray,
    kFamCount,
};

inline float smoothstepf(float e0, float e1, float x) {
    float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

bool overlaps(LiveFrameRect const& a, LiveFrameRect const& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

}  // namespace

LiveTone liveToneFamily(float hueDeg, float sat, float val) {
    if (val < 0.10f || sat < 0.15f) return LiveTone::Neutral;
    float h = std::fmod(hueDeg, 360.0f);
    if (h < 0.0f) h += 360.0f;
    if (h < 12.0f || h >= 342.0f) return LiveTone::Red;
    // Vivid orange-red (delete crosses) reads as Red.
    if (h < 25.0f && sat >= 0.76f && val >= 0.78f) return LiveTone::Red;
    // Bright gold/yellow maps to Secondary; warm brown stays Surface (lists/frames).
    if (h < 39.0f) {
        return (h >= 27.0f && val >= 0.80f && sat >= 0.70f)
            ? LiveTone::Secondary : LiveTone::Surface;
    }
    if (h < 68.0f) {
        return (val >= 0.55f && sat >= 0.32f)
            ? LiveTone::Secondary : LiveTone::Surface;
    }
    if (h < 158.0f) return LiveTone::Primary;
    if (h < 208.0f) return LiveTone::Secondary;
    if (h < 258.0f) return LiveTone::Blue;
    return LiveTone::Pink;
}

void LiveMaskAnalyzer::analyzeFrame(std::uint8_t const* atlas, int atlasW, int atlasH,
                                    LiveFrameRect rect, LiveMaskOptions const& options,
                                    std::uint8_t* outRgba, int outW, int outH,
                                    int outOffX, int outOffY, int downscaleShift) {
    if (!atlas || !outRgba || rect.w <= 0 || rect.h <= 0) return;
    if (rect.x < 0 || rect.y < 0 || rect.x + rect.w > atlasW || rect.y + rect.h > atlasH) return;

    int const shift = std::clamp(downscaleShift, 0, 2);
    int const step = 1 << shift;
    int const W = std::max(1, (rect.w + step - 1) >> shift);
    int const H = std::max(1, (rect.h + step - 1) >> shift);
    std::size_t const total = static_cast<std::size_t>(W) * static_cast<std::size_t>(H);

    m_cls.assign(total, kTrans);
    m_fam.assign(total, kFamNone);
    m_bodyW.assign(total, 0);
    m_whiteW.assign(total, 0);
    m_extReach.assign(total, 0);

    float const soft = std::clamp(options.softness, 0.f, 1.f);
    float const darkLo = 0.14f - 0.03f * soft;
    float const darkHi = 0.22f + 0.06f * soft;
    float const satLo  = 0.09f - 0.03f * soft;
    float const satHi  = 0.21f + 0.05f * soft;
    int const cutoff = std::clamp(options.alphaCutoff, 1, 255);

    std::array<int, kFamCount> famCounts{};
    int brightGoldCount = 0;
    int limeGoldCount = 0;
    int darkBrownCount = 0;
    int chromaCount = 0;
    int grayCount = 0;
    int darkCount = 0;
    int nonDarkCount = 0;
    int opaqueCount = 0;
    int cyanBlueTransition = 0;
    int pinkRedTransition = 0;
    int bluePinkTransition = 0;
    int warmBridgeCount = 0;

    // Pass 1: Fast pixel classification & chromatic profile.
    for (int y = 0; y < H; ++y) {
        int const sy0 = rect.y + (y << shift);
        int const sy1 = std::min(rect.y + rect.h, sy0 + step);
        for (int x = 0; x < W; ++x) {
            int const sx0 = rect.x + (x << shift);
            int const sx1 = std::min(rect.x + rect.w, sx0 + step);
            int rSum = 0, gSum = 0, bSum = 0, aSum = 0, wSum = 0, nPx = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                auto const* row = atlas + (static_cast<std::size_t>(sy) * atlasW + sx0) * 4;
                for (int sx = sx0; sx < sx1; ++sx, row += 4) {
                    int const a = row[3];
                    aSum += a;
                    ++nPx;
                    if (a >= cutoff) {
                        rSum += row[0] * a;
                        gSum += row[1] * a;
                        bSum += row[2] * a;
                        wSum += a;
                    }
                }
            }
            int const a = nPx > 0 ? (aSum / nPx) : 0;
            std::size_t const i = static_cast<std::size_t>(y) * W + x;
            if (a < cutoff || wSum == 0) {
                m_cls[i] = kTrans;
                continue;
            }
            ++opaqueCount;
            int const r = rSum / wSum;
            int const g = gSum / wSum;
            int const b = bSum / wSum;
            int const mx = std::max({r, g, b});
            int const mn = std::min({r, g, b});
            int const delta = mx - mn;
            float const v = static_cast<float>(mx) * (1.f / 255.f);
            float const s = mx > 0 ? static_cast<float>(delta) / static_cast<float>(mx) : 0.f;

            if (v < darkLo) {
                m_cls[i] = kDark;
                ++darkCount;
                continue;
            }

            float const vGate = smoothstepf(darkLo, darkHi, v);
            ++nonDarkCount;

            // Pure white candidate (rim or interior glyph; light-gray bevels stay Neutral).
            if (s < 0.12f && v > 0.90f) {
                float const wGate = smoothstepf(0.89f, 0.96f, v) * (1.f - smoothstepf(0.06f, 0.13f, s));
                m_cls[i] = kWhite;
                m_whiteW[i] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(wGate * 255.f)), 0, 255));
                if (wGate < 0.99f) {
                    m_bodyW[i] = static_cast<std::uint8_t>(
                        std::clamp(static_cast<int>(std::lround((1.f - wGate) * vGate * 255.f)), 0, 255));
                }
                continue;
            }

            if (s < satLo) {
                m_cls[i] = kGray;
                m_fam[i] = kFamGray;
                m_bodyW[i] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(vGate * 255.f)), 0, 255));
                ++grayCount;
                ++famCounts[kFamGray];
                continue;
            }

            float h = 0.f;
            if (delta > 0) {
                if (mx == r) h = 60.f * (static_cast<float>(g - b) / delta + (g < b ? 6.f : 0.f));
                else if (mx == g) h = 60.f * (static_cast<float>(b - r) / delta + 2.f);
                else h = 60.f * (static_cast<float>(r - g) / delta + 4.f);
            }

            std::uint8_t f = kFamPink;
            if (h < 12.f || h >= 342.f) {
                f = kFamRed;
                if (h >= 335.f && h <= 355.f) ++pinkRedTransition;
            }
            else if (h < 25.f && s >= 0.76f && v >= 0.78f) {
                f = kFamRed;
                if (h >= 19.f) ++warmBridgeCount;
            }
            else if (h < 39.f) {
                if (h <= 34.f) ++warmBridgeCount;
                if (h >= 27.f && v >= 0.80f && s >= 0.70f) { f = kFamGold; ++brightGoldCount; }
                else { f = kFamBrown; ++darkBrownCount; }
            }
            else if (h < 68.f) {
                if (v >= 0.55f && s >= 0.32f) {
                    f = kFamGold;
                    if (v >= 0.72f) ++brightGoldCount;
                    if (h >= 58.f) ++limeGoldCount;
                } else {
                    f = kFamBrown;
                    ++darkBrownCount;
                }
            }
            else if (h < 158.f) f = kFamGreen;
            else if (h < 208.f) { f = kFamCyan; if (h >= 198.f) ++cyanBlueTransition; }
            else if (h < 258.f) {
                f = kFamBlue;
                if (h <= 218.f) ++cyanBlueTransition;
                if (h >= 248.f) ++bluePinkTransition;
            }
            else {
                f = kFamPink;
                if (h <= 268.f) ++bluePinkTransition;
                if (h >= 335.f) ++pinkRedTransition;
            }

            float const sGate = smoothstepf(satLo, satHi, s);
            float const bw = (v > 0.85f && s >= 0.12f) ? 1.f : (sGate * vGate);
            m_cls[i] = kChroma;
            m_fam[i] = f;
            m_bodyW[i] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(bw * 255.f)), 0, 255));
            if (s >= 0.16f) {
                ++chromaCount;
                ++famCounts[f];
            } else {
                ++grayCount;
                ++famCounts[kFamGray];
            }
        }
    }

    if (opaqueCount == 0) return;

    bool const isChromatic = chromaCount >= std::max(8, nonDarkCount / 7);

    // Pure white tintable shapes with no dark outline (e.g. smallDot, square02b, square04):
    // full neutral body coverage so setColor() and Neutral tone apply uniformly.
    bool const isPureWhiteShape = !isChromatic && (darkCount == 0) && (grayCount * 10 < opaqueCount);
    if (isPureWhiteShape) {
        auto const codeByte = static_cast<std::uint8_t>(static_cast<int>(LiveTone::Neutral) * 17);
        for (int y = 0; y < H; ++y) {
            int const dy = outOffY + y;
            if (dy < 0 || dy >= outH) continue;
            auto* dstRow = outRgba + (static_cast<std::size_t>(dy) * outW + outOffX) * 4;
            for (int x = 0; x < W; ++x) {
                int const dx = outOffX + x;
                if (dx < 0 || dx >= outW) continue;
                std::size_t const i = static_cast<std::size_t>(y) * W + x;
                auto* d = dstRow + static_cast<std::size_t>(x) * 4;
                if (m_cls[i] == kTrans) {
                    d[0] = d[1] = d[2] = d[3] = 0;
                } else {
                    d[0] = 255;
                    d[1] = 0;
                    d[2] = 0;
                    d[3] = codeByte;
                }
            }
        }
        return;
    }

    // Unify continuous warm orange-gold-brown gradients (e.g. wooden doors, fire labels)
    // while leaving isolated red icons on green buttons (GJ_deleteBtn, warmBridgeCount == 0) as Red.
    int const warmGoldBrown = famCounts[kFamGold] + famCounts[kFamBrown];
    if (famCounts[kFamRed] > 0 && warmGoldBrown > 0 &&
        warmBridgeCount * 6 >= std::min(famCounts[kFamRed], warmGoldBrown)) {
        std::uint8_t const warmTarget = (brightGoldCount >= darkBrownCount * 2) ? kFamGold : kFamBrown;
        for (std::size_t i = 0; i < total; ++i) {
            if (m_fam[i] == kFamRed || m_fam[i] == kFamGold || m_fam[i] == kFamBrown) {
                m_fam[i] = warmTarget;
            }
        }
        famCounts[warmTarget] += famCounts[kFamRed] +
            (warmTarget == kFamGold ? famCounts[kFamBrown] : famCounts[kFamGold]);
        famCounts[kFamRed] = 0;
        if (warmTarget == kFamGold) famCounts[kFamBrown] = 0;
        else famCounts[kFamGold] = 0;
    }

    // Fold darker gold-brown shading into Gold on bright gold sprites (sliderthumb, GJ_lock, etc.)
    bool const isGoldDominant = brightGoldCount > 0 && brightGoldCount * 3 >= darkBrownCount;
    if (isGoldDominant && famCounts[kFamBrown] > 0) {
        for (std::size_t i = 0; i < total; ++i) {
            if (m_fam[i] == kFamBrown) m_fam[i] = kFamGold;
        }
        famCounts[kFamGold] += famCounts[kFamBrown];
        famCounts[kFamBrown] = 0;
    }

    // Fold bright lime-yellow gradient highlights (h in [58, 68), e.g. GJ_logo_001)
    // into Green when a green sprite has no substantial true-gold (< 58 deg) region.
    if (famCounts[kFamGreen] > famCounts[kFamGold] && famCounts[kFamGold] > 0 &&
        limeGoldCount * 2 >= famCounts[kFamGold]) {
        for (std::size_t i = 0; i < total; ++i) {
            if (m_fam[i] == kFamGold) m_fam[i] = kFamGreen;
        }
        famCounts[kFamGreen] += famCounts[kFamGold];
        famCounts[kFamGold] = 0;
    }

    // Unify smooth Cyan-to-Blue single-button gradients (GJ_infoIcon, GJ_profileButton, accountBtn_*)
    int const mergeFactor = std::clamp(11 - options.clusterPrecision, 2, 10);
    auto unifyPair = [&](std::uint8_t a, std::uint8_t b, int bridgeCount) {
        if (famCounts[a] <= 0 || famCounts[b] <= 0) return;
        if (bridgeCount * mergeFactor < std::min(famCounts[a], famCounts[b])) return;
        std::uint8_t const winner = famCounts[a] >= famCounts[b] ? a : b;
        std::uint8_t const loser  = winner == a ? b : a;
        for (std::size_t i = 0; i < total; ++i) {
            if (m_fam[i] == loser) m_fam[i] = winner;
        }
        famCounts[winner] += famCounts[loser];
        famCounts[loser] = 0;
    };
    unifyPair(kFamCyan, kFamBlue, cyanBlueTransition);
    unifyPair(kFamPink, kFamRed, pinkRedTransition);
    unifyPair(kFamBlue, kFamPink, bluePinkTransition);

    SourceFamily domBody = kFamGreen;
    int domCount = 0;
    for (std::uint8_t f : {kFamGreen, kFamCyan, kFamBlue, kFamPink, kFamRed, kFamBrown}) {
        if (famCounts[f] > domCount) {
            domCount = famCounts[f];
            domBody = static_cast<SourceFamily>(f);
        }
    }

    std::array<std::uint8_t, kFamCount> famToTone{};
    famToTone[kFamNone]  = static_cast<std::uint8_t>(LiveTone::Neutral);
    famToTone[kFamGreen] = static_cast<std::uint8_t>(LiveTone::Primary);
    famToTone[kFamCyan]  = static_cast<std::uint8_t>(LiveTone::Secondary);
    famToTone[kFamBlue]  = static_cast<std::uint8_t>(LiveTone::Blue);
    famToTone[kFamPink]  = static_cast<std::uint8_t>(LiveTone::Pink);
    famToTone[kFamRed]   = static_cast<std::uint8_t>(LiveTone::Red);
    famToTone[kFamBrown] = static_cast<std::uint8_t>(LiveTone::Surface);
    famToTone[kFamGray]  = static_cast<std::uint8_t>(LiveTone::Neutral);
    // Gold flips to Primary when the dominant button body is Cyan so glyphs pop cleanly.
    famToTone[kFamGold]  = (domBody == kFamCyan && domCount > famCounts[kFamGold] / 2)
        ? static_cast<std::uint8_t>(LiveTone::Primary)
        : static_cast<std::uint8_t>(LiveTone::Secondary);

    // Pass 2: Exterior flood-fill to separate Outer White Rim (Glow) from Interior White Glyph (Detail).
    m_queue.clear();
    m_glowSeeds.clear();
    m_darkDist.assign(total, 255);
    int const maxDarkSteps = shift > 0 ? 5 : 9;
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            std::size_t const i = static_cast<std::size_t>(y) * W + x;
            if (m_cls[i] == kTrans) {
                m_extReach[i] = 1;
                m_darkDist[i] = 0;
                m_queue.push_back(static_cast<int>(i));
            } else if (x == 0 || y == 0 || x == W - 1 || y == H - 1) {
                if (m_cls[i] == kDark) {
                    m_extReach[i] = 1;
                    m_darkDist[i] = 1;
                    m_queue.push_back(static_cast<int>(i));
                } else if (m_cls[i] == kWhite) {
                    m_extReach[i] = 2;
                    m_glowSeeds.push_back(static_cast<int>(i));
                }
            }
        }
    }

    constexpr int dx4[4] = {1, -1, 0, 0};
    constexpr int dy4[4] = {0, 0, 1, -1};
    constexpr int dx8[8] = {1, -1, 0, 0, 1, -1, 1, -1};
    constexpr int dy8[8] = {0, 0, 1, -1, 1, 1, -1, -1};

    std::size_t head = 0;
    while (head < m_queue.size()) {
        int const idx = m_queue[head++];
        int const x = idx % W;
        int const y = idx / W;
        std::uint8_t const d = m_darkDist[idx];
        for (int k = 0; k < 4; ++k) {
            int const nx = x + dx4[k];
            int const ny = y + dy4[k];
            if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
            std::size_t const ni = static_cast<std::size_t>(ny) * W + nx;
            if (m_extReach[ni]) continue;
            std::uint8_t const nc = m_cls[ni];
            if ((nc == kDark || (nc == kGray && isChromatic)) && d < maxDarkSteps) {
                m_extReach[ni] = 1;
                m_darkDist[ni] = static_cast<std::uint8_t>(d + 1);
                m_queue.push_back(static_cast<int>(ni));
            } else if (nc == kWhite) {
                m_extReach[ni] = 2;
                m_glowSeeds.push_back(static_cast<int>(ni));
            }
        }
    }

    // 8-connected propagation along outer white rim so diagonal corners stay intact.
    head = 0;
    while (head < m_glowSeeds.size()) {
        int const idx = m_glowSeeds[head++];
        int const x = idx % W;
        int const y = idx / W;
        for (int k = 0; k < 8; ++k) {
            int const nx = x + dx8[k];
            int const ny = y + dy8[k];
            if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
            std::size_t const ni = static_cast<std::size_t>(ny) * W + nx;
            if (m_extReach[ni] == 2) continue;
            if (m_cls[ni] == kWhite) {
                m_extReach[ni] = 2;
                m_glowSeeds.push_back(static_cast<int>(ni));
            }
        }
    }

    // Pass 3: Resolve per-pixel role weights and tone codes.
    m_toneMap.assign(total, 0);
    bool const suppressSmallGrayFringe = isChromatic && (grayCount * 15 < chromaCount);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            std::size_t const i = static_cast<std::size_t>(y) * W + x;
            std::uint8_t const c = m_cls[i];
            if (c == kTrans || c == kDark) {
                m_bodyW[i] = 0;
                continue;
            }
            if (c == kWhite) {
                m_toneMap[i] = isChromatic ? famToTone[domBody] : static_cast<std::uint8_t>(LiveTone::Neutral);
                continue;
            }
            if (c == kGray) {
                if (isChromatic) {
                    if (m_extReach[i] != 0 || suppressSmallGrayFringe) {
                        m_bodyW[i] = 0;
                        continue;
                    }
                    bool nearWhite = false;
                    for (int k = 0; k < 4; ++k) {
                        int const nx = x + dx4[k];
                        int const ny = y + dy4[k];
                        if (nx >= 0 && ny >= 0 && nx < W && ny < H &&
                            m_cls[static_cast<std::size_t>(ny) * W + nx] == kWhite) {
                            nearWhite = true;
                            break;
                        }
                    }
                    if (nearWhite) {
                        m_bodyW[i] = 0;
                        continue;
                    }
                }
                m_toneMap[i] = static_cast<std::uint8_t>(LiveTone::Neutral);
                continue;
            }
            m_toneMap[i] = famToTone[m_fam[i]];
        }
    }

    // Pass 4 (optional sparse edge cleanup): smooth only soft body transition ramps
    // (0 < bodyW < 255) across matching-tone neighbors, skipping flat interiors/glyphs.
    int const cleanupPasses = std::clamp(options.edgeCleanup, 0, 4);
    for (int pass = 0; pass < cleanupPasses; ++pass) {
        m_edgeScratch = m_bodyW;
        for (int y = 1; y + 1 < H; ++y) {
            for (int x = 1; x + 1 < W; ++x) {
                std::size_t const i = static_cast<std::size_t>(y) * W + x;
                std::uint8_t const bw = m_bodyW[i];
                if (bw == 0 || bw == 255 || m_cls[i] == kWhite) continue;
                std::uint8_t const tone = m_toneMap[i];
                int sum = bw * 2;
                int wSum = 2;
                for (int k = 0; k < 4; ++k) {
                    std::size_t const ni = static_cast<std::size_t>(y + dy4[k]) * W + (x + dx4[k]);
                    std::uint8_t const nc = m_cls[ni];
                    if (nc == kTrans || nc == kWhite) continue;
                    if (nc == kDark || m_toneMap[ni] == tone) {
                        sum += m_bodyW[ni];
                        wSum += 1;
                    }
                }
                m_edgeScratch[i] = static_cast<std::uint8_t>((sum + wSum / 2) / wSum);
            }
        }
        m_bodyW.swap(m_edgeScratch);
    }

    // Write final 8-bit RGBA8888 output texels.
    for (int y = 0; y < H; ++y) {
        int const dy = outOffY + y;
        if (dy < 0 || dy >= outH) continue;
        auto* dstRow = outRgba + (static_cast<std::size_t>(dy) * outW + outOffX) * 4;
        for (int x = 0; x < W; ++x) {
            int const dx = outOffX + x;
            if (dx < 0 || dx >= outW) continue;
            std::size_t const i = static_cast<std::size_t>(y) * W + x;
            auto* d = dstRow + static_cast<std::size_t>(x) * 4;
            std::uint8_t rBody = 0;
            std::uint8_t gDet = 0;
            std::uint8_t bGlow = 0;
            if (m_cls[i] == kWhite) {
                if (m_extReach[i] == 2) bGlow = m_whiteW[i];
                else gDet = m_whiteW[i];
            } else {
                rBody = m_bodyW[i];
            }
            if ((rBody | gDet | bGlow) == 0) {
                d[0] = d[1] = d[2] = d[3] = 0;
            } else {
                d[0] = rBody;
                d[1] = gDet;
                d[2] = bGlow;
                d[3] = static_cast<std::uint8_t>(m_toneMap[i] * 17);
            }
        }
    }
}

bool LiveMaskAnalyzer::buildMask(std::uint8_t const* atlas, int atlasW, int atlasH,
                                 std::vector<LiveFrameRect> rects,
                                 LiveMaskOptions const& options, unsigned threads,
                                 std::function<bool()> const& cancelled,
                                 LiveMaskOutput& out,
                                 std::atomic<int>* framesDone,
                                 std::atomic<int>* framesTotal) {
    out = {};
    if (!atlas || atlasW <= 0 || atlasH <= 0) return !(cancelled && cancelled());

    std::erase_if(rects, [&](LiveFrameRect const& r) {
        return r.w <= 0 || r.h <= 0 || r.x < 0 || r.y < 0 ||
            r.x + r.w > atlasW || r.y + r.h > atlasH;
    });
    std::sort(rects.begin(), rects.end(), [](auto const& a, auto const& b) {
        return std::tie(a.x, a.y, a.w, a.h) < std::tie(b.x, b.y, b.w, b.h);
    });
    rects.erase(std::unique(rects.begin(), rects.end(), [](auto const& a, auto const& b) {
        return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
    }), rects.end());
    if (framesTotal) framesTotal->store(static_cast<int>(rects.size()));
    if (rects.empty()) return !(cancelled && cancelled());

    // Packers never overlap slots, but a malformed plist must not cause a data race.
    bool disjoint = true;
    for (std::size_t i = 0; i < rects.size() && disjoint; ++i) {
        for (std::size_t j = i + 1; j < rects.size(); ++j) {
            if (rects[j].x >= rects[i].x + rects[i].w) break;
            if (overlaps(rects[i], rects[j])) {
                disjoint = false;
                break;
            }
        }
    }

    int const shift = (atlasW >= 2048 || atlasH >= 2048) ? 1 : 0;
    int const scale = 1 << shift;

    int minX = atlasW, minY = atlasH, maxX = 0, maxY = 0;
    for (auto const& r : rects) {
        minX = std::min(minX, r.x);
        minY = std::min(minY, r.y);
        maxX = std::max(maxX, r.x + r.w);
        maxY = std::max(maxY, r.y + r.h);
    }
    minX = (minX / scale) * scale;
    minY = (minY / scale) * scale;
    int const boxW = std::max(1, maxX - minX);
    int const boxH = std::max(1, maxY - minY);

    bool const useSubRect =
        (static_cast<long long>(boxW) * boxH) * 4 <
        (static_cast<long long>(atlasW) * atlasH) * 3;

    int maskW = 0, maskH = 0;
    int originX = 0, originY = 0;
    int border = 0;
    if (useSubRect) {
        border = 1;
        originX = minX;
        originY = minY;
        maskW = ((boxW + scale - 1) >> shift) + 2;
        maskH = ((boxH + scale - 1) >> shift) + 2;
        out.scaleX = static_cast<float>(atlasW) / static_cast<float>(scale * maskW);
        out.scaleY = static_cast<float>(atlasH) / static_cast<float>(scale * maskH);
        out.offsetX = (1.0f - static_cast<float>(minX) / static_cast<float>(scale)) / static_cast<float>(maskW);
        out.offsetY = (1.0f - static_cast<float>(minY) / static_cast<float>(scale)) / static_cast<float>(maskH);
    } else {
        maskW = (atlasW + scale - 1) >> shift;
        maskH = (atlasH + scale - 1) >> shift;
        out.scaleX = static_cast<float>(atlasW) / static_cast<float>(scale * maskW);
        out.scaleY = static_cast<float>(atlasH) / static_cast<float>(scale * maskH);
        out.offsetX = 0.0f;
        out.offsetY = 0.0f;
    }

    out.width = maskW;
    out.height = maskH;
    out.atlasWidth = atlasW;
    out.atlasHeight = atlasH;
    out.rgba.assign(static_cast<std::size_t>(maskW) * static_cast<std::size_t>(maskH) * 4, 0);

    // Largest first keeps workers balanced at the tail of the batch.
    std::sort(rects.begin(), rects.end(), [](auto const& a, auto const& b) {
        return static_cast<long long>(a.w) * a.h > static_cast<long long>(b.w) * b.h;
    });

    unsigned const workers = disjoint ? std::clamp(threads, 1u, static_cast<unsigned>(rects.size())) : 1u;
    std::atomic<std::size_t> next{0};
    std::atomic<bool> stop{false};
    std::atomic<bool> wasCancelled{false};
    std::mutex errorMutex;
    std::exception_ptr error;

    auto work = [&] {
        LiveMaskAnalyzer analyzer;
        try {
            while (!stop.load(std::memory_order_relaxed)) {
                std::size_t const index = next.fetch_add(1, std::memory_order_relaxed);
                if (index >= rects.size()) break;
                if (cancelled && cancelled()) {
                    wasCancelled = true;
                    stop = true;
                    break;
                }
                auto const& r = rects[index];
                int const offX = border + ((r.x - originX) >> shift);
                int const offY = border + ((r.y - originY) >> shift);
                analyzer.analyzeFrame(atlas, atlasW, atlasH, r, options,
                                      out.rgba.data(), maskW, maskH, offX, offY, shift);
                if (framesDone) framesDone->fetch_add(1, std::memory_order_relaxed);
            }
        } catch (...) {
            std::lock_guard lock(errorMutex);
            if (!error) error = std::current_exception();
            stop = true;
        }
    };

    std::vector<std::thread> pool;
    pool.reserve(workers > 1 ? workers - 1 : 0);
    for (unsigned i = 1; i < workers; ++i) {
        try {
            pool.emplace_back(work);
        } catch (...) {
            break;
        }
    }
    work();
    for (auto& thread : pool) thread.join();
    if (error) std::rethrow_exception(error);
    if (wasCancelled.load()) {
        out = {};
        return false;
    }
    return true;
}

}  // namespace paimon::texture_studio
