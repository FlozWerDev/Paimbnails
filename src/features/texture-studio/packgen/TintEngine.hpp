#pragma once
// packgen v2 tint kernel, bit-exact with tintmath; speed from hoisted invariants, not new math.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace paimon::texture_studio::packgen {

// 0.30/0.59/0.11 rec.601 weights, matching tintmath::luminance601.
inline float luminance601f(float r, float g, float b) {
    return 0.30f * r + 0.59f * g + 0.11f * b;
}

inline std::uint8_t clampByteFast(int v) {
    return static_cast<std::uint8_t>(std::clamp(v, 0, 255));
}

// same expression as per-pixel a/255 once: bit-identical blend via table lookup.
struct AlphaLut {
    float v[256];
    static AlphaLut make() {
        AlphaLut lut{};
        for (int i = 0; i < 256; ++i) {
            lut.v[i] = static_cast<float>(i) / 255.0f;
        }
        return lut;
    }
};

// everything about one tint role resolved once, outside the pixel loop.
struct PrecomputedTint {
    float tintR = 0.0f, tintG = 0.0f, tintB = 0.0f;
    float brightness = 160.0f;
    float saturation = 1.0f;
    float contrast = 0.0f;
    float contrastGain = 1.0f;
    bool applySat = false;
    bool applyContrast = false;

    static PrecomputedTint make(std::uint8_t tr, std::uint8_t tg, std::uint8_t tb,
                                float brightnessF, float sat, float con) {
        PrecomputedTint p;
        p.tintR = static_cast<float>(tr);
        p.tintG = static_cast<float>(tg);
        p.tintB = static_cast<float>(tb);
        p.brightness = std::clamp(brightnessF, 1.0f, 1000.0f);
        p.saturation = std::clamp(sat, 0.0f, 3.0f);
        p.contrast = std::clamp(con, -1.0f, 1.0f);
        p.contrastGain = 1.0f + p.contrast;
        p.applySat = (p.saturation != 1.0f);
        p.applyContrast = (p.contrast != 0.0f);
        return p;
    }
};

// same op order as tintmath::tintbyluminance, including the white rolloff
// above the brightness pivot (live-slot lightFactors).
inline void tintPixelFast(std::uint8_t srcR, std::uint8_t srcG, std::uint8_t srcB,
                          PrecomputedTint const& t,
                          std::uint8_t& outR, std::uint8_t& outG, std::uint8_t& outB) {
    float lum = luminance601f(static_cast<float>(srcR),
                              static_cast<float>(srcG),
                              static_cast<float>(srcB));
    float fR, fG, fB;
    if (lum <= t.brightness) {
        float factor = lum / t.brightness;
        fR = t.tintR * factor;
        fG = t.tintG * factor;
        fB = t.tintB * factor;
    } else {
        float u = std::clamp((lum - t.brightness) / std::max(255.0f - t.brightness, 1.0f), 0.0f, 1.0f);
        u = u * u * (3.0f - 2.0f * u);
        fR = t.tintR + (255.0f - t.tintR) * u;
        fG = t.tintG + (255.0f - t.tintG) * u;
        fB = t.tintB + (255.0f - t.tintB) * u;
    }
    fR = std::clamp(fR, 0.0f, 255.0f);
    fG = std::clamp(fG, 0.0f, 255.0f);
    fB = std::clamp(fB, 0.0f, 255.0f);

    if (t.applySat) {
        float luma = 0.30f * fR + 0.59f * fG + 0.11f * fB;
        fR = luma + (fR - luma) * t.saturation;
        fG = luma + (fG - luma) * t.saturation;
        fB = luma + (fB - luma) * t.saturation;
    }
    if (t.applyContrast) {
        fR = (fR - 127.5f) * t.contrastGain + 127.5f;
        fG = (fG - 127.5f) * t.contrastGain + 127.5f;
        fB = (fB - 127.5f) * t.contrastGain + 127.5f;
    }

    outR = clampByteFast(static_cast<int>(std::lround(fR)));
    outG = clampByteFast(static_cast<int>(std::lround(fG)));
    outB = clampByteFast(static_cast<int>(std::lround(fB)));
}

// same op order as tintmath::overlaypixel / replacepixel. destination alpha
// is preserved (live shader contract): a mask never makes a texel opaque.
inline void blendPixelFast(std::uint8_t& baseR, std::uint8_t& baseG,
                           std::uint8_t& baseB, std::uint8_t& baseA,
                           std::uint8_t ovR, std::uint8_t ovG, std::uint8_t ovB,
                           std::uint8_t ovA, AlphaLut const& lut, bool replace) {
    (void)baseA;
    if (ovA == 0) return;
    if (replace || ovA == 255) {
        baseR = ovR;
        baseG = ovG;
        baseB = ovB;
        return;
    }
    float alpha = lut.v[ovA];
    float invA = 1.0f - alpha;
    baseR = clampByteFast(static_cast<int>(std::lround(ovR * alpha + baseR * invA)));
    baseG = clampByteFast(static_cast<int>(std::lround(ovG * alpha + baseG * invA)));
    baseB = clampByteFast(static_cast<int>(std::lround(ovB * alpha + baseB * invA)));
}

// fused multi-role kernel mirroring luminancetinter::apply. dst starts as a src copy; null rows mean role absent.
inline std::size_t tintStackImage(std::uint8_t const* src, std::uint8_t* dst,
                                  int w, int h,
                                  std::uint8_t const* maskC1,
                                  std::uint8_t const* maskC2,
                                  std::uint8_t const* maskDetail,
                                  std::uint8_t const* maskGlow,
                                  PrecomputedTint const& c1,
                                  PrecomputedTint const& c2,
                                  PrecomputedTint const& detail,
                                  PrecomputedTint const& glow,
                                  bool hasDetail, bool glowReplace,
                                  int darkThreshold,
                                  AlphaLut const& lut) {
    if (!src || !dst || w <= 0 || h <= 0) return 0;
    bool hasC1 = (maskC1 != nullptr);
    bool hasC2 = (maskC2 != nullptr);
    bool hasGlow = (maskGlow != nullptr);
    bool hasDet = hasDetail && (maskDetail != nullptr);
    float darkF = static_cast<float>(darkThreshold);
    std::size_t tinted = 0;

    std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    for (std::size_t i = 0; i < n; ++i) {
        std::size_t o = i * 4;
        std::uint8_t srcA = src[o + 3];
        if (srcA == 0) continue;
        std::uint8_t srcR = src[o], srcG = src[o + 1], srcB = src[o + 2];

        if (darkThreshold > 0 &&
            luminance601f(static_cast<float>(srcR),
                          static_cast<float>(srcG),
                          static_cast<float>(srcB)) < darkF) {
            continue;
        }

        // weighted partition like the live shader: role tints are averaged by
        // their mask weights and mixed over the source by total coverage.
        // (sequential blending let overlapping roles double-darken and raised
        // the alpha to the mask weight.)
        float sumR = 0.f, sumG = 0.f, sumB = 0.f, total = 0.f;
        auto addRole = [&](std::uint8_t w, PrecomputedTint const& spec, bool replace) {
            if (w == 0) return;
            std::uint8_t tR, tG, tB;
            tintPixelFast(srcR, srcG, srcB, spec, tR, tG, tB);
            float weight = replace ? 1.0f : lut.v[w];
            sumR += static_cast<float>(tR) * weight;
            sumG += static_cast<float>(tG) * weight;
            sumB += static_cast<float>(tB) * weight;
            total += weight;
        };
        if (hasC1) addRole(maskC1[i], c1, false);
        if (hasC2) addRole(maskC2[i], c2, false);
        if (hasDet) addRole(maskDetail[i], detail, false);
        if (hasGlow) addRole(maskGlow[i], glow, glowReplace);

        if (total > 0.f) {
            float const inv = 1.0f / std::max(total, 1.0f / 255.0f);
            float const cov = std::clamp(total, 0.0f, 1.0f);
            float const keep = 1.0f - cov;
            dst[o]     = clampByteFast(static_cast<int>(std::lround(
                srcR * keep + sumR * inv * cov)));
            dst[o + 1] = clampByteFast(static_cast<int>(std::lround(
                srcG * keep + sumG * inv * cov)));
            dst[o + 2] = clampByteFast(static_cast<int>(std::lround(
                srcB * keep + sumB * inv * cov)));
            dst[o + 3] = srcA;
            ++tinted;
        }
    }
    return tinted;
}

// one overlay pass over row band [y0, y1), mirroring overlaytinter::applyone with the top-left overlap rule.
inline void applyOverlayBand(std::uint8_t* dst, int dstW,
                             std::uint8_t const* ov, int ovW,
                             int y0, int y1, int bandW,
                             PrecomputedTint const& spec,
                             AlphaLut const& lut, bool replace) {
    for (int y = y0; y < y1; ++y) {
        std::uint8_t* dRow = dst + static_cast<std::size_t>(y) * dstW * 4;
        std::uint8_t const* oRow = ov + static_cast<std::size_t>(y) * ovW * 4;
        for (int x = 0; x < bandW; ++x) {
            std::size_t doff = static_cast<std::size_t>(x) * 4;
            std::uint8_t oa = oRow[doff + 3];
            if (oa == 0) continue;
            std::uint8_t tR, tG, tB;
            tintPixelFast(oRow[doff], oRow[doff + 1], oRow[doff + 2], spec, tR, tG, tB);
            blendPixelFast(dRow[doff], dRow[doff + 1], dRow[doff + 2], dRow[doff + 3],
                           tR, tG, tB, oa, lut, replace);
        }
    }
}

}  // namespace paimon::texture_studio::packgen
