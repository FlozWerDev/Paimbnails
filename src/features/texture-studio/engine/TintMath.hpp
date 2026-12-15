#pragma once
// luminance tinting after packgen (independent rec.601 implementation, no code copied).

#include <Geode/cocos/include/ccTypes.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace paimon::texture_studio::tintmath {

inline std::uint8_t clampByte(int v) {
    return static_cast<std::uint8_t>(std::clamp(v, 0, 255));
}

// rec.601 luminance in 0..255 space.
inline float luminance601(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    return 0.30f * static_cast<float>(r)
         + 0.59f * static_cast<float>(g)
         + 0.11f * static_cast<float>(b);
}

// tint by luminance. above the brightness pivot the tint rolls off toward
// white (smoothstep), mirroring lightFactors in the live-slot shader: the
// old clamp formula only reached the tint color and washed highlights out.
inline void tintByLuminance(std::uint8_t srcR, std::uint8_t srcG, std::uint8_t srcB,
                            cocos2d::ccColor3B tint, float brightnessF,
                            float saturation, float contrast,
                            std::uint8_t& outR, std::uint8_t& outG, std::uint8_t& outB) {
    float lum = luminance601(srcR, srcG, srcB);
    float b = std::max(brightnessF, 1.0f);
    float fR, fG, fB;
    if (lum <= b) {
        float factor = lum / b;
        fR = tint.r * factor;
        fG = tint.g * factor;
        fB = tint.b * factor;
    } else {
        float t = std::clamp((lum - b) / std::max(255.0f - b, 1.0f), 0.0f, 1.0f);
        t = t * t * (3.0f - 2.0f * t);
        fR = tint.r + (255.0f - tint.r) * t;
        fG = tint.g + (255.0f - tint.g) * t;
        fB = tint.b + (255.0f - tint.b) * t;
    }
    fR = std::clamp(fR, 0.0f, 255.0f);
    fG = std::clamp(fG, 0.0f, 255.0f);
    fB = std::clamp(fB, 0.0f, 255.0f);

    if (saturation != 1.0f) {
        float luma = 0.30f * fR + 0.59f * fG + 0.11f * fB;
        fR = luma + (fR - luma) * saturation;
        fG = luma + (fG - luma) * saturation;
        fB = luma + (fB - luma) * saturation;
    }
    if (contrast != 0.0f) {
        float gain = 1.0f + contrast;
        fR = (fR - 127.5f) * gain + 127.5f;
        fG = (fG - 127.5f) * gain + 127.5f;
        fB = (fB - 127.5f) * gain + 127.5f;
    }

    outR = clampByte(static_cast<int>(std::lround(fR)));
    outG = clampByte(static_cast<int>(std::lround(fG)));
    outB = clampByte(static_cast<int>(std::lround(fB)));
}

// straight-alpha overlay; 255 = hard replace. the destination alpha is
// preserved (like the live shader): a mask must never make a texel opaque.
inline void overlayPixel(std::uint8_t& baseR, std::uint8_t& baseG, std::uint8_t& baseB, std::uint8_t& baseA,
                         std::uint8_t overlayR, std::uint8_t overlayG, std::uint8_t overlayB,
                         std::uint8_t overlayA) {
    (void)baseA;
    if (overlayA == 0) return;
    if (overlayA == 255) {
        baseR = overlayR;
        baseG = overlayG;
        baseB = overlayB;
        return;
    }
    float alpha = overlayA / 255.0f;
    float invA  = 1.0f - alpha;
    baseR = clampByte(static_cast<int>(std::lround(overlayR * alpha + baseR * invA)));
    baseG = clampByte(static_cast<int>(std::lround(overlayG * alpha + baseG * invA)));
    baseB = clampByte(static_cast<int>(std::lround(overlayB * alpha + baseB * invA)));
}

// alternative glow: full replace where mask > 0. alpha preserved, as above.
inline void replacePixel(std::uint8_t& baseR, std::uint8_t& baseG, std::uint8_t& baseB, std::uint8_t& baseA,
                         std::uint8_t overlayR, std::uint8_t overlayG, std::uint8_t overlayB,
                         std::uint8_t overlayA) {
    (void)baseA;
    if (overlayA == 0) return;
    baseR = overlayR;
    baseG = overlayG;
    baseB = overlayB;
}

}  // namespace paimon::texture_studio::tintmath
