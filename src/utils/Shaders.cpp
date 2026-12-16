#include "Shaders.hpp"
#include "GLSLLoader.hpp"
#include "../features/audio/services/PaimonAudio.hpp"
#include "../features/backgrounds/services/LayerBackgroundManager.hpp"
#include "../features/cursor/services/CursorManager.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "../core/BackgroundPreload.hpp"
#include "../utils/MainThreadDelay.hpp"
#include <Geode/Geode.hpp>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

#include <atomic>

using namespace geode::prelude;
using namespace cocos2d;

namespace Shaders {

CCSize clampBlurPointSize(CCSize size) {
    float const sf = std::max(1.f, CCDirector::sharedDirector()->getContentScaleFactor());
    GLint maxTex = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
#if defined(GEODE_IS_MOBILE)
    int const maxAllowedPx = std::max(256, std::min<int>(maxTex, 2048));
#else
    int const maxAllowedPx = std::max(256, std::min<int>(maxTex, 4096));
#endif
    float const maxPts = std::max(32.f, std::floor(static_cast<float>(maxAllowedPx) / sf));
    if (size.width > maxPts || size.height > maxPts) {
        float const down = maxPts / std::max(size.width, size.height);
        size.width = std::max(4.f, std::round(size.width * down));
        size.height = std::max(4.f, std::round(size.height * down));
    }
    return size;
}

void applyBlurPass(CCSprite* input, CCRenderTexture* output, CCGLProgram* program, CCSize const& size, float radius) {
    if (!input || !output || !program) return;
    input->setShaderProgram(program);
    input->setPosition(size * 0.5f);

    program->use();
    program->setUniformsForBuiltins();
    GLint locScreen = program->getUniformLocationForName("u_screenSize");
    if (locScreen != -1) {
        program->setUniformLocationWith2f(locScreen, size.width, size.height);
    }
    GLint locRadius = program->getUniformLocationForName("u_radius");
    if (locRadius != -1) {
        program->setUniformLocationWith1f(locRadius, radius);
    }

    // begin() does not clear the fbo: transparent sources would blend with
    // garbage and produce driver-dependent artifacts.
    output->beginWithClear(0.f, 0.f, 0.f, 0.f);
    input->visit();
    output->end();
}

float intensityToBlurRadius(float intensity) {
    float normalized = std::clamp((intensity - 1.0f) / 9.0f, 0.0f, 1.0f);
    // smoothstep: no abrupt jump at low intensity.
    float curved = normalized * normalized * (3.0f - 2.0f * normalized);
    return 0.03f + (curved * 0.27f);
}

// sprite feeding the next blur pass: flipped sample of a render texture,
// optionally stretched to the blur size and centered.
CCSprite* makeBlurPassSprite(CCRenderTexture* from, CCSize const& blurSize,
                             ccTexParams& params, bool stretch, bool center) {
    if (!from || !from->getSprite() || !from->getSprite()->getTexture()) return nullptr;
    auto sprite = CCSprite::createWithTexture(from->getSprite()->getTexture());
    if (!sprite || !sprite->getTexture()) return nullptr;
    if (stretch) {
        float texW = std::max(1.0f, sprite->getContentSize().width);
        float texH = std::max(1.0f, sprite->getContentSize().height);
        sprite->setScaleX(blurSize.width / texW);
        sprite->setScaleY(blurSize.height / texH);
    }
    sprite->setFlipY(true);
    sprite->setAnchorPoint({0.5f, 0.5f});
    if (center) sprite->setPosition(blurSize * 0.5f);
    sprite->getTexture()->setTexParameters(&params);
    return sprite;
}

CCSprite* createBlurredSprite(CCTexture2D* texture, CCSize const& targetSize, float intensity, bool useDirectRadius) {
    if (!texture) return nullptr;
    if (targetSize.width <= 0.f || targetSize.height <= 0.f ||
        targetSize.width > 4096.f || targetSize.height > 4096.f) return nullptr;

    auto srcSprite = CCSprite::createWithTexture(texture);
    if (!srcSprite) return nullptr;

    ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    texture->setTexParameters(&params);

    // blur is low-frequency, so cap the working texture at 1024px.
    constexpr float kMaxBlurDim = 1024.f;
    CCSize blurSize = targetSize;
    float downFactor = 1.f;
    if (blurSize.width > kMaxBlurDim || blurSize.height > kMaxBlurDim) {
        downFactor = kMaxBlurDim / std::max(blurSize.width, blurSize.height);
        blurSize.width  = std::max(4.f, std::round(blurSize.width  * downFactor));
        blurSize.height = std::max(4.f, std::round(blurSize.height * downFactor));
    }
    blurSize = clampBlurPointSize(blurSize);
    if (blurSize.width < targetSize.width || blurSize.height < targetSize.height) {
        downFactor = std::min(downFactor, std::min(blurSize.width / targetSize.width, blurSize.height / targetSize.height));
    }

    float scaleX = blurSize.width / texture->getContentSize().width;
    float scaleY = blurSize.height / texture->getContentSize().height;
    float scale = std::max(scaleX, scaleY);

    srcSprite->setScale(scale);
    srcSprite->setAnchorPoint({0.5f, 0.5f});
    srcSprite->setPosition(blurSize * 0.5f);
    // no flipY here: each rt read below flips its own sprite, so pre-flipping
    // would invert the whole chain.

    auto blurH = paimon::shaders::getBlurHorizontalShader();
    auto blurV = paimon::shaders::getBlurVerticalShader();

    if (!blurH || !blurV) {
        srcSprite->setScale(std::max(targetSize.width / texture->getContentSize().width,
                                     targetSize.height / texture->getContentSize().height));
        srcSprite->setPosition(targetSize * 0.5f);
        return srcSprite;
    }

    auto rtA = CCRenderTexture::create(static_cast<int>(blurSize.width), static_cast<int>(blurSize.height));
    auto rtB = CCRenderTexture::create(static_cast<int>(blurSize.width), static_cast<int>(blurSize.height));

    if (!rtA || !rtB) {
        srcSprite->setScale(std::max(targetSize.width / texture->getContentSize().width,
                                     targetSize.height / texture->getContentSize().height));
        srcSprite->setPosition(targetSize * 0.5f);
        return srcSprite;
    }

    float radius = useDirectRadius ? intensity : intensityToBlurRadius(intensity);
    if (downFactor < 1.f) radius *= 1.f / downFactor * 0.6f;

    applyBlurPass(srcSprite, rtA, blurH, blurSize, radius);

    auto midSprite = makeBlurPassSprite(rtA, blurSize, params, false, true);
    if (!midSprite) return srcSprite;

    applyBlurPass(midSprite, rtB, blurV, blurSize, radius);

    if (!useDirectRadius && intensity >= 4.0f) {
        auto mid2 = makeBlurPassSprite(rtB, blurSize, params, false, true);
        if (!mid2) return makeBlurPassSprite(rtB, blurSize, params, false, false);

        applyBlurPass(mid2, rtA, blurH, blurSize, radius * 0.8f);

        auto mid3 = makeBlurPassSprite(rtA, blurSize, params, false, true);
        if (!mid3) return makeBlurPassSprite(rtB, blurSize, params, false, false);

        applyBlurPass(mid3, rtB, blurV, blurSize, radius * 0.8f);
    }

    auto result = makeBlurPassSprite(rtB, blurSize, params, false, false);
    return result ? result : srcSprite;
}

CCSprite* createPopupBlurredSprite(CCTexture2D* texture, CCSize const& targetSize, float intensity) {
    // blur at reduced resolution; restore target size with bilinear sampling.
    if (!texture) return nullptr;
    if (targetSize.width <= 0.f || targetSize.height <= 0.f ||
        targetSize.width > 4096.f || targetSize.height > 4096.f) return nullptr;

    auto srcSprite = CCSprite::createWithTexture(texture);
    if (!srcSprite) return nullptr;

    ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    texture->setTexParameters(&params);

    // bound the internal target; the blur hides downsample aliasing.
    constexpr float kInternalBlurDim = 960.f;
    CCSize blurSize = targetSize;
    if (blurSize.width > kInternalBlurDim || blurSize.height > kInternalBlurDim) {
        float scale = std::min(kInternalBlurDim / blurSize.width,
                                kInternalBlurDim / blurSize.height);
        blurSize.width = std::round(blurSize.width * scale);
        blurSize.height = std::round(blurSize.height * scale);
        if (blurSize.width < 16.f) blurSize.width = 16.f;
        if (blurSize.height < 16.f) blurSize.height = 16.f;
    }

    // scale x/y independently to keep edge coverage.
    {
        float texW = std::max(1.0f, srcSprite->getContentSize().width);
        float texH = std::max(1.0f, srcSprite->getContentSize().height);
        srcSprite->setScaleX(blurSize.width / texW);
        srcSprite->setScaleY(blurSize.height / texH);
    }
    srcSprite->setAnchorPoint({0.5f, 0.5f});
    srcSprite->setPosition(blurSize * 0.5f);
    srcSprite->setFlipY(true);

    auto blurH = paimon::shaders::getBlurHorizontalShader();
    auto blurV = paimon::shaders::getBlurVerticalShader();
    if (!blurH || !blurV) {
        srcSprite->setScaleX(targetSize.width / std::max(1.0f, srcSprite->getContentSize().width));
        srcSprite->setScaleY(targetSize.height / std::max(1.0f, srcSprite->getContentSize().height));
        srcSprite->setPosition(targetSize * 0.5f);
        return srcSprite;
    }

    auto rtA = CCRenderTexture::create(static_cast<int>(blurSize.width), static_cast<int>(blurSize.height));
    auto rtB = CCRenderTexture::create(static_cast<int>(blurSize.width), static_cast<int>(blurSize.height));
    if (!rtA || !rtB) {
        srcSprite->setScaleX(targetSize.width / std::max(1.0f, srcSprite->getContentSize().width));
        srcSprite->setScaleY(targetSize.height / std::max(1.0f, srcSprite->getContentSize().height));
        srcSprite->setPosition(targetSize * 0.5f);
        return srcSprite;
    }

    rtA->getSprite()->getTexture()->setTexParameters(&params);
    rtB->getSprite()->getTexture()->setTexParameters(&params);

    float radius = intensityToBlurRadius(std::clamp(intensity, 1.0f, 10.0f));
    radius = std::min(radius, 0.55f);

    applyBlurPass(srcSprite, rtA, blurH, blurSize, radius);

    auto mid1 = makeBlurPassSprite(rtA, blurSize, params, true, true);
    if (!mid1) return nullptr;
    applyBlurPass(mid1, rtB, blurV, blurSize, radius);

    if (intensity >= 4.0f) {
        // deferred mobile renderers need a barrier between passes.
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
        glFlush();
#endif

        auto mid2 = makeBlurPassSprite(rtB, blurSize, params, true, true);
        if (!mid2) return nullptr;
        applyBlurPass(mid2, rtA, blurH, blurSize, radius * 0.8f);

        auto mid3 = makeBlurPassSprite(rtA, blurSize, params, true, true);
        if (!mid3) return nullptr;
        applyBlurPass(mid3, rtB, blurV, blurSize, radius * 0.8f);
    }

    auto finalSprite = makeBlurPassSprite(rtB, blurSize, params, false, false);
    if (!finalSprite) return nullptr;
    return finalSprite;
}

CCSprite* createPopupPaimonBlurredSprite(CCTexture2D* texture, CCSize const& targetSize, float intensity) {
    // popups need the exact target size, so blit through a target fbo.
    auto* base = createPaimonBlurSprite(texture, targetSize, intensity);
    if (!base) return nullptr;

    auto baseSize = base->getContentSize();

    CCSize const rtSize = clampBlurPointSize({
        std::round(targetSize.width),
        std::round(targetSize.height)
    });

    // one bilinear pass to restore the exact target size.
    auto rt = CCRenderTexture::create(
        static_cast<int>(rtSize.width),
        static_cast<int>(rtSize.height));
    if (!rt || !rt->getSprite() || !rt->getSprite()->getTexture()) {
        return base;
    }

    ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    rt->getSprite()->getTexture()->setTexParameters(&params);

    // base is already upright; only the readback sprite flips below.
    base->setAnchorPoint({0.5f, 0.5f});
    base->setPosition(rtSize * 0.5f);
    {
        float bw = std::max(1.0f, baseSize.width);
        float bh = std::max(1.0f, baseSize.height);
        base->setScaleX(rtSize.width / bw);
        base->setScaleY(rtSize.height / bh);
    }

    rt->beginWithClear(0.f, 0.f, 0.f, 0.f);
    base->visit();
    rt->end();

    auto finalSprite = CCSprite::createWithTexture(rt->getSprite()->getTexture());
    if (!finalSprite || !finalSprite->getTexture()) {
        return base;
    }
    finalSprite->setAnchorPoint({0.5f, 0.5f});
    finalSprite->setFlipY(true);  // rt textures come back y-inverted.
    finalSprite->setContentSize(targetSize);
    if (rtSize.width > 0.f && rtSize.height > 0.f) {
        finalSprite->setScaleX(targetSize.width / rtSize.width);
        finalSprite->setScaleY(targetSize.height / rtSize.height);
    }
    finalSprite->getTexture()->setTexParameters(&params);
    return finalSprite;
}

CCGLProgram* getBlurCellShader() {
    return paimon::shaders::getBlurCellShader();
}

CCGLProgram* getBlurSinglePassShader() {
    return paimon::shaders::getBlurSinglePassShader();
}

CCGLProgram* getPaimonBlurShader() {
    return paimon::shaders::getKawaseRealtimeShader();
}

CCSprite* createPaimonBlurSprite(CCTexture2D* texture, CCSize const& targetSize, float intensity) {
    if (!texture) return nullptr;
    if (targetSize.width <= 0.f || targetSize.height <= 0.f ||
        targetSize.width > 4096.f || targetSize.height > 4096.f) return nullptr;

    auto srcSprite = CCSprite::createWithTexture(texture);
    if (!srcSprite) return nullptr;

    ccTexParams linearParams{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    texture->setTexParameters(&linearParams);

    // blur is low-frequency, so cap the working texture at 1024px.
    constexpr float kMaxBlurDim = 1024.f;
    CCSize blurSize = targetSize;
    float downFactor = 1.f;
    if (blurSize.width > kMaxBlurDim || blurSize.height > kMaxBlurDim) {
        downFactor = kMaxBlurDim / std::max(blurSize.width, blurSize.height);
        blurSize.width  = std::max(8.f, std::round(blurSize.width  * downFactor));
        blurSize.height = std::max(8.f, std::round(blurSize.height * downFactor));
    } else {
        blurSize.width  = std::round(blurSize.width);
        blurSize.height = std::round(blurSize.height);
    }
    blurSize = clampBlurPointSize(blurSize);

    float scaleX = blurSize.width / texture->getContentSize().width;
    float scaleY = blurSize.height / texture->getContentSize().height;
    float scale = std::max(scaleX, scaleY);
    srcSprite->setScale(scale);
    srcSprite->setAnchorPoint({0.5f, 0.5f});
    srcSprite->setPosition(blurSize * 0.5f);

    auto blurDown = paimon::shaders::getKawaseDownShader();
    auto blurUp   = paimon::shaders::getKawaseUpShader();
    if (!blurDown || !blurUp) {
        srcSprite->setScale(std::max(
            targetSize.width / texture->getContentSize().width,
            targetSize.height / texture->getContentSize().height));
        srcSprite->setPosition(targetSize * 0.5f);
        return srcSprite;
    }

    int passes = std::clamp(static_cast<int>(intensity * 0.8f), 3, 7);

    struct MipLevel {
        CCRenderTexture* rt;
        CCSize size;
    };
    std::vector<MipLevel> mips;
    mips.reserve(passes);

    CCSize currentSize = blurSize;
    CCSprite* currentSprite = srcSprite;

    for (int i = 0; i < passes; ++i) {
        CCSize nextSize = {
            std::max(std::round(currentSize.width * 0.7f), 32.f),
            std::max(std::round(currentSize.height * 0.7f), 32.f)
        };

        auto rt = CCRenderTexture::create(
            static_cast<int>(nextSize.width),
            static_cast<int>(nextSize.height)
        );
        if (!rt || !rt->getSprite() || !rt->getSprite()->getTexture()) break;

        currentSprite->setShaderProgram(blurDown);
        blurDown->use();
        blurDown->setUniformsForBuiltins();
        blurDown->setUniformLocationWith2f(
            blurDown->getUniformLocationForName("u_halfpixel"),
            0.5f / currentSize.width,
            0.5f / currentSize.height
        );

        if (i == 0) {
            float downScale = std::max(
                nextSize.width / texture->getContentSize().width,
                nextSize.height / texture->getContentSize().height
            );
            currentSprite->setScale(downScale);
            currentSprite->setPosition(nextSize * 0.5f);
        } else {
            currentSprite->setPosition(nextSize * 0.5f);
            float prevW = currentSprite->getContentSize().width;
            float prevH = currentSprite->getContentSize().height;
            float sx = nextSize.width / prevW;
            float sy = nextSize.height / prevH;
            currentSprite->setScale(std::max(sx, sy));
        }

        rt->beginWithClear(0.f, 0.f, 0.f, 0.f);
        currentSprite->visit();
        rt->end();

        auto* rtTex = rt->getSprite() ? rt->getSprite()->getTexture() : nullptr;
        if (!rtTex) break;
        rtTex->setTexParameters(&linearParams);
        auto* nextSpr = CCSprite::createWithTexture(rtTex);
        if (!nextSpr) break;
        mips.push_back({rt, nextSize});

        currentSprite = nextSpr;
        currentSprite->setAnchorPoint({0.5f, 0.5f});
        currentSize = nextSize;
    }

    if (mips.empty()) return srcSprite;

    for (int i = static_cast<int>(mips.size()) - 1; i >= 0; --i) {
        CCSize upSize = (i > 0) ? mips[i - 1].size : blurSize;

        auto rt = CCRenderTexture::create(
            static_cast<int>(upSize.width),
            static_cast<int>(upSize.height)
        );
        if (!rt || !rt->getSprite() || !rt->getSprite()->getTexture()) break;

        currentSprite->setShaderProgram(blurUp);
        blurUp->use();
        blurUp->setUniformsForBuiltins();
        blurUp->setUniformLocationWith2f(
            blurUp->getUniformLocationForName("u_halfpixel"),
            0.5f / currentSize.width,
            0.5f / currentSize.height
        );

        float sx = upSize.width / currentSprite->getContentSize().width;
        float sy = upSize.height / currentSprite->getContentSize().height;
        currentSprite->setScale(std::max(sx, sy));
        currentSprite->setPosition(upSize * 0.5f);

        rt->beginWithClear(0.f, 0.f, 0.f, 0.f);
        currentSprite->visit();
        rt->end();

        auto* upTex = rt->getSprite() ? rt->getSprite()->getTexture() : nullptr;
        if (!upTex) break;
        upTex->setTexParameters(&linearParams);

        auto* upSpr = CCSprite::createWithTexture(upTex);
        if (!upSpr) break;
        currentSprite = upSpr;
        currentSprite->setAnchorPoint({0.5f, 0.5f});
        currentSize = upSize;
    }

    auto finalSprite = currentSprite;
    if (finalSprite && finalSprite->getTexture()) {
        finalSprite->getTexture()->setTexParameters(&linearParams);
    }
    return finalSprite;
}

CCGLProgram* getBgShaderProgram(std::string const& shaderName) {
    if (shaderName.empty() || shaderName == "none") return nullptr;
    if (shaderName == "grayscale") return paimon::shaders::loadShader("layerbg-gray"_spr, "cell_vertex.glsl", "grayscale.glsl", nullptr, nullptr);
    if (shaderName == "sepia") return paimon::shaders::loadShader("layerbg-sepia"_spr, "cell_vertex.glsl", "sepia.glsl", nullptr, nullptr);
    if (shaderName == "vignette") return paimon::shaders::loadShader("layerbg-vignette"_spr, "cell_vertex.glsl", "vignette.glsl", nullptr, nullptr);
    if (shaderName == "bloom") return paimon::shaders::loadShader("layerbg-bloom"_spr, "cell_vertex.glsl", "bloom.glsl", nullptr, nullptr);
    if (shaderName == "chromatic") return paimon::shaders::loadShader("layerbg-chromatic"_spr, "cell_vertex.glsl", "chromatic.glsl", nullptr, nullptr);
    if (shaderName == "pixelate") return paimon::shaders::loadShader("layerbg-pixelate"_spr, "cell_vertex.glsl", "pixelate.glsl", nullptr, nullptr);
    if (shaderName == "posterize") return paimon::shaders::loadShader("layerbg-posterize"_spr, "cell_vertex.glsl", "posterize.glsl", nullptr, nullptr);
    if (shaderName == "scanlines") return paimon::shaders::loadShader("layerbg-scanlines"_spr, "cell_vertex.glsl", "scanlines.glsl", nullptr, nullptr);
    if (shaderName == "rain") return paimon::shaders::loadShader("layerbg-rain-dyn"_spr, "cell_vertex.glsl", "rain_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "matrix") return paimon::shaders::loadShader("layerbg-matrix-dyn"_spr, "cell_vertex.glsl", "matrix_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "neon-pulse") return paimon::shaders::loadShader("layerbg-neon-pulse-dyn"_spr, "cell_vertex.glsl", "neon_pulse_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "wave-distortion") return paimon::shaders::loadShader("layerbg-wave-dyn"_spr, "cell_vertex.glsl", "wave_distortion_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "crt") return paimon::shaders::loadShader("layerbg-crt-dyn"_spr, "cell_vertex.glsl", "crt_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "glitch") return paimon::shaders::loadShader("layerbg-glitch-dyn"_spr, "cell_vertex.glsl", "glitch_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "radial-blur") return paimon::shaders::loadShader("layerbg-radial-dyn"_spr, "cell_vertex.glsl", "radial_blur_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "shockwave") return paimon::shaders::loadShader("layerbg-shockwave-dyn"_spr, "cell_vertex.glsl", "shockwave_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "vortex") return paimon::shaders::loadShader("layerbg-vortex-dyn"_spr, "cell_vertex.glsl", "vortex_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "magnetic") return paimon::shaders::loadShader("layerbg-magnetic-dyn"_spr, "cell_vertex.glsl", "magnetic_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "spotlight") return paimon::shaders::loadShader("layerbg-spotlight-dyn"_spr, "cell_vertex.glsl", "spotlight_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "ripple") return paimon::shaders::loadShader("layerbg-ripple-dyn"_spr, "cell_vertex.glsl", "ripple_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "plasma-cursor") return paimon::shaders::loadShader("layerbg-plasma-cursor-dyn"_spr, "cell_vertex.glsl", "plasma_cursor_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "freeze") return paimon::shaders::loadShader("layerbg-freeze-dyn"_spr, "cell_vertex.glsl", "freeze_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "pixelate-cursor") return paimon::shaders::loadShader("layerbg-pixelate-cursor-dyn"_spr, "cell_vertex.glsl", "pixelate_cursor_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "kaleidoscope") return paimon::shaders::loadShader("layerbg-kaleidoscope-dyn"_spr, "cell_vertex.glsl", "kaleidoscope_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "sonar") return paimon::shaders::loadShader("layerbg-sonar-dyn"_spr, "cell_vertex.glsl", "sonar_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "electric-arc") return paimon::shaders::loadShader("layerbg-electric-arc-dyn"_spr, "cell_vertex.glsl", "electric_arc_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "prism-split") return paimon::shaders::loadShader("layerbg-prism-split-dyn"_spr, "cell_vertex.glsl", "prism_split_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "gravity-well") return paimon::shaders::loadShader("layerbg-gravity-well-dyn"_spr, "cell_vertex.glsl", "gravity_well_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "shatter") return paimon::shaders::loadShader("layerbg-shatter-dyn"_spr, "cell_vertex.glsl", "shatter_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "heat-haze") return paimon::shaders::loadShader("layerbg-heat-haze-dyn"_spr, "cell_vertex.glsl", "heat_haze_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "liquify") return paimon::shaders::loadShader("layerbg-liquify-dyn"_spr, "cell_vertex.glsl", "liquify_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "ink-spread") return paimon::shaders::loadShader("layerbg-ink-spread-dyn"_spr, "cell_vertex.glsl", "ink_spread_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "hologram") return paimon::shaders::loadShader("layerbg-hologram-dyn"_spr, "cell_vertex.glsl", "hologram_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "time-warp") return paimon::shaders::loadShader("layerbg-time-warp-dyn"_spr, "cell_vertex.glsl", "time_warp_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "underwater") return paimon::shaders::loadShader("layerbg-underwater-dyn"_spr, "cell_vertex.glsl", "underwater_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "neon-trail") return paimon::shaders::loadShader("layerbg-neon-trail-dyn"_spr, "cell_vertex.glsl", "neon_trail_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "chromatic-ripple") return paimon::shaders::loadShader("layerbg-chromatic-ripple-dyn"_spr, "cell_vertex.glsl", "chromatic_ripple_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "black-hole") return paimon::shaders::loadShader("layerbg-black-hole-dyn"_spr, "cell_vertex.glsl", "black_hole_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "aurora-cursor") return paimon::shaders::loadShader("layerbg-aurora-cursor-dyn"_spr, "cell_vertex.glsl", "aurora_cursor_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "starwarp") return paimon::shaders::loadShader("layerbg-starwarp-dyn"_spr, "cell_vertex.glsl", "starwarp_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "liquid-glass") return paimon::shaders::loadShader("layerbg-liquid-glass-dyn"_spr, "cell_vertex.glsl", "liquid_glass_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "fisheye") return paimon::shaders::loadShader("layerbg-fisheye-dyn"_spr, "cell_vertex.glsl", "fisheye_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "swirl-galaxy") return paimon::shaders::loadShader("layerbg-swirl-galaxy-dyn"_spr, "cell_vertex.glsl", "swirl_galaxy_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "embers-trail") return paimon::shaders::loadShader("layerbg-embers-trail-dyn"_spr, "cell_vertex.glsl", "embers_trail_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "crystal-glass") return paimon::shaders::loadShader("layerbg-crystal-glass-dyn"_spr, "cell_vertex.glsl", "crystal_glass_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "bokeh") return paimon::shaders::loadShader("layerbg-bokeh-dyn"_spr, "cell_vertex.glsl", "bokeh_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "caustics") return paimon::shaders::loadShader("layerbg-caustics-dyn"_spr, "cell_vertex.glsl", "caustics_dynamic.glsl", nullptr, nullptr);
    if (shaderName == "glitch-scan") return paimon::shaders::loadShader("layerbg-glitch-scan-dyn"_spr, "cell_vertex.glsl", "glitch_scan_dynamic.glsl", nullptr, nullptr);

    // beat shaders read fft uniforms; zeroed keeps them static when off.
    if (shaderName == "glitch-beat")      return paimon::shaders::loadShader("beat-glitch"_spr,      "cell_vertex.glsl", "glitch_beat.glsl",      nullptr, nullptr);
    if (shaderName == "wave-beat")        return paimon::shaders::loadShader("beat-wave"_spr,        "cell_vertex.glsl", "wave_beat.glsl",        nullptr, nullptr);
    if (shaderName == "chromatic-beat")   return paimon::shaders::loadShader("beat-chromatic"_spr,   "cell_vertex.glsl", "chromatic_beat.glsl",   nullptr, nullptr);
    if (shaderName == "pixelate-beat")    return paimon::shaders::loadShader("beat-pixelate"_spr,    "cell_vertex.glsl", "pixelate_beat.glsl",    nullptr, nullptr);
    if (shaderName == "shockwave-beat")   return paimon::shaders::loadShader("beat-shockwave"_spr,   "cell_vertex.glsl", "shockwave_beat.glsl",   nullptr, nullptr);
    if (shaderName == "rgb-split-beat")   return paimon::shaders::loadShader("beat-rgb-split"_spr,   "cell_vertex.glsl", "rgb_split_beat.glsl",   nullptr, nullptr);
    if (shaderName == "kaleidoscope-beat")return paimon::shaders::loadShader("beat-kaleidoscope"_spr,"cell_vertex.glsl", "kaleidoscope_beat.glsl",nullptr, nullptr);
    if (shaderName == "zoom-pulse-beat")  return paimon::shaders::loadShader("beat-zoom-pulse"_spr,  "cell_vertex.glsl", "zoom_pulse_beat.glsl",  nullptr, nullptr);
    if (shaderName == "scanlines-beat")   return paimon::shaders::loadShader("beat-scanlines"_spr,   "cell_vertex.glsl", "scanlines_beat.glsl",   nullptr, nullptr);
    if (shaderName == "vortex-beat")      return paimon::shaders::loadShader("beat-vortex"_spr,      "cell_vertex.glsl", "vortex_beat.glsl",      nullptr, nullptr);
    if (shaderName == "edge-pulse-beat")  return paimon::shaders::loadShader("beat-edge-pulse"_spr,  "cell_vertex.glsl", "edge_pulse_beat.glsl",  nullptr, nullptr);
    if (shaderName == "hue-shift-beat")   return paimon::shaders::loadShader("beat-hue-shift"_spr,   "cell_vertex.glsl", "hue_shift_beat.glsl",   nullptr, nullptr);
    if (shaderName == "liquid-beat")      return paimon::shaders::loadShader("beat-liquid"_spr,      "cell_vertex.glsl", "liquid_beat.glsl",      nullptr, nullptr);
    if (shaderName == "mosaic-beat")      return paimon::shaders::loadShader("beat-mosaic"_spr,      "cell_vertex.glsl", "mosaic_beat.glsl",      nullptr, nullptr);
    if (shaderName == "dream-beat")       return paimon::shaders::loadShader("beat-dream"_spr,       "cell_vertex.glsl", "dream_beat.glsl",       nullptr, nullptr);

    return nullptr;
}

CCGLProgram* getProceduralBgShaderProgram(std::string const& shaderName) {
    if (shaderName == "aurora") return paimon::shaders::loadShader("layerbg-proc-aurora"_spr, "cell_vertex.glsl", "aurora_bg.glsl", nullptr, nullptr);
    if (shaderName == "nebula") return paimon::shaders::loadShader("layerbg-proc-nebula"_spr, "cell_vertex.glsl", "nebula_bg.glsl", nullptr, nullptr);
    if (shaderName == "plasma") return paimon::shaders::loadShader("layerbg-proc-plasma"_spr, "cell_vertex.glsl", "plasma_bg.glsl", nullptr, nullptr);
    if (shaderName == "grid") return paimon::shaders::loadShader("layerbg-proc-grid"_spr, "cell_vertex.glsl", "grid_bg.glsl", nullptr, nullptr);
    if (shaderName == "spiral") return paimon::shaders::loadShader("layerbg-proc-spiral"_spr, "cell_vertex.glsl", "spiral_bg.glsl", nullptr, nullptr);
    if (shaderName == "warp") return paimon::shaders::loadShader("layerbg-proc-warp"_spr, "cell_vertex.glsl", "warp_bg.glsl", nullptr, nullptr);
    if (shaderName == "lava") return paimon::shaders::loadShader("layerbg-proc-lava"_spr, "cell_vertex.glsl", "lava_bg.glsl", nullptr, nullptr);
    if (shaderName == "clouds") return paimon::shaders::loadShader("layerbg-proc-clouds"_spr, "cell_vertex.glsl", "clouds_bg.glsl", nullptr, nullptr);
    if (shaderName == "rings") return paimon::shaders::loadShader("layerbg-proc-rings"_spr, "cell_vertex.glsl", "rings_bg.glsl", nullptr, nullptr);
    if (shaderName == "waves") return paimon::shaders::loadShader("layerbg-proc-waves"_spr, "cell_vertex.glsl", "waves_bg.glsl", nullptr, nullptr);
    if (shaderName == "hex") return paimon::shaders::loadShader("layerbg-proc-hex"_spr, "cell_vertex.glsl", "hex_bg.glsl", nullptr, nullptr);
    if (shaderName == "fireflies") return paimon::shaders::loadShader("layerbg-proc-fireflies"_spr, "cell_vertex.glsl", "fireflies_bg.glsl", nullptr, nullptr);
    if (shaderName == "ripple") return paimon::shaders::loadShader("layerbg-proc-ripple"_spr, "cell_vertex.glsl", "ripple_bg.glsl", nullptr, nullptr);
    if (shaderName == "starfield") return paimon::shaders::loadShader("layerbg-proc-starfield"_spr, "cell_vertex.glsl", "starfield_bg.glsl", nullptr, nullptr);
    if (shaderName == "tunnel") return paimon::shaders::loadShader("layerbg-proc-tunnel"_spr, "cell_vertex.glsl", "tunnel_bg.glsl", nullptr, nullptr);
    if (shaderName == "checker") return paimon::shaders::loadShader("layerbg-proc-checker"_spr, "cell_vertex.glsl", "checker_bg.glsl", nullptr, nullptr);
    if (shaderName == "digital-rain") return paimon::shaders::loadShader("layerbg-proc-digital-rain"_spr, "cell_vertex.glsl", "digital_rain_bg.glsl", nullptr, nullptr);
    if (shaderName == "horizon") return paimon::shaders::loadShader("layerbg-proc-horizon"_spr, "cell_vertex.glsl", "horizon_bg.glsl", nullptr, nullptr);
    if (shaderName == "fractal") return paimon::shaders::loadShader("layerbg-proc-fractal"_spr, "cell_vertex.glsl", "fractal_bg.glsl", nullptr, nullptr);
    if (shaderName == "gradient-flow") return paimon::shaders::loadShader("layerbg-proc-gradient-flow"_spr, "cell_vertex.glsl", "gradient_flow_bg.glsl", nullptr, nullptr);
    if (shaderName == "bubbles") return paimon::shaders::loadShader("layerbg-proc-bubbles"_spr, "cell_vertex.glsl", "bubbles_bg.glsl", nullptr, nullptr);
    if (shaderName == "lightning") return paimon::shaders::loadShader("layerbg-proc-lightning"_spr, "cell_vertex.glsl", "lightning_bg.glsl", nullptr, nullptr);
    if (shaderName == "moire") return paimon::shaders::loadShader("layerbg-proc-moire"_spr, "cell_vertex.glsl", "moire_bg.glsl", nullptr, nullptr);
    if (shaderName == "crystal") return paimon::shaders::loadShader("layerbg-proc-crystal"_spr, "cell_vertex.glsl", "crystal_bg.glsl", nullptr, nullptr);
    if (shaderName == "embers") return paimon::shaders::loadShader("layerbg-proc-embers"_spr, "cell_vertex.glsl", "embers_bg.glsl", nullptr, nullptr);
    if (shaderName == "prism") return paimon::shaders::loadShader("layerbg-proc-prism"_spr, "cell_vertex.glsl", "prism_bg.glsl", nullptr, nullptr);
    if (shaderName == "soft-noise") return paimon::shaders::loadShader("layerbg-proc-soft-noise"_spr, "cell_vertex.glsl", "soft_noise_bg.glsl", nullptr, nullptr);
    if (shaderName == "pulse") return paimon::shaders::loadShader("layerbg-proc-pulse"_spr, "cell_vertex.glsl", "pulse_bg.glsl", nullptr, nullptr);
    if (shaderName == "topo") return paimon::shaders::loadShader("layerbg-proc-topo"_spr, "cell_vertex.glsl", "topo_bg.glsl", nullptr, nullptr);
    if (shaderName == "bloom-field") return paimon::shaders::loadShader("layerbg-proc-bloom-field"_spr, "cell_vertex.glsl", "bloom_field_bg.glsl", nullptr, nullptr);
    if (shaderName == "synthwave") return paimon::shaders::loadShader("layerbg-proc-synthwave"_spr, "cell_vertex.glsl", "synthwave_bg.glsl", nullptr, nullptr);
    if (shaderName == "neon-city") return paimon::shaders::loadShader("layerbg-proc-neon-city"_spr, "cell_vertex.glsl", "neon_city_bg.glsl", nullptr, nullptr);
    if (shaderName == "vortex") return paimon::shaders::loadShader("layerbg-proc-vortex"_spr, "cell_vertex.glsl", "vortex_bg.glsl", nullptr, nullptr);
    if (shaderName == "ocean") return paimon::shaders::loadShader("layerbg-proc-ocean"_spr, "cell_vertex.glsl", "ocean_bg.glsl", nullptr, nullptr);
    if (shaderName == "galaxy") return paimon::shaders::loadShader("layerbg-proc-galaxy"_spr, "cell_vertex.glsl", "galaxy_bg.glsl", nullptr, nullptr);
    return nullptr;
}

CCGLProgram* getBeatShaderProgram(std::string const& shaderName) {
    if (shaderName.empty() || shaderName == "none") return nullptr;
    if (shaderName == "beat-bars")     return paimon::shaders::loadShader("beat-bars"_spr,     "cell_vertex.glsl", "beat_bars.glsl",     nullptr, nullptr);
    if (shaderName == "beat-circles")  return paimon::shaders::loadShader("beat-circles"_spr,  "cell_vertex.glsl", "beat_circles.glsl",  nullptr, nullptr);
    if (shaderName == "beat-grid")     return paimon::shaders::loadShader("beat-grid"_spr,     "cell_vertex.glsl", "beat_grid.glsl",     nullptr, nullptr);
    if (shaderName == "freq-spectrum") return paimon::shaders::loadShader("freq-spectrum"_spr, "cell_vertex.glsl", "freq_spectrum.glsl", nullptr, nullptr);
    if (shaderName == "beat-tunnel")   return paimon::shaders::loadShader("beat-tunnel"_spr,   "cell_vertex.glsl", "beat_tunnel.glsl",   nullptr, nullptr);
    if (shaderName == "audio-aurora")  return paimon::shaders::loadShader("audio-aurora"_spr,  "cell_vertex.glsl", "audio_aurora.glsl",  nullptr, nullptr);
    return nullptr;
}

namespace {

void runStaggeredPrewarm(
    char const* label,
    std::vector<std::function<void()>> steps,
    float delaySec,
    size_t stepsPerTick
) {
    if (steps.empty()) return;

    struct State {
        std::vector<std::function<void()>> steps;
        size_t index = 0;
        size_t perTick = 2;
        float delay = 0.08f;
    };

    auto state = std::make_shared<State>(State{
        std::move(steps),
        0,
        std::max<size_t>(1, stepsPerTick),
        std::max(0.05f, delaySec),
    });

    geode::log::info("[Shaders] Stagger prewarm '{}' ({} steps, {} per tick)",
        label, state->steps.size(), state->perTick);

    auto tick = std::make_shared<std::function<void()>>();
    std::weak_ptr<std::function<void()>> weakTick = tick;
    *tick = [state, label, weakTick]() {
        if (paimon::isRuntimeShuttingDown()) return;

        if (!paimon::preload::canRunBackgroundPreload()) {
            if (auto strong = weakTick.lock()) {
                paimon::scheduleMainThreadDelay(0.5f, [strong]() { (*strong)(); });
            }
            return;
        }

        size_t done = 0;
        while (state->index < state->steps.size() && done < state->perTick) {
            if (state->steps[state->index]) state->steps[state->index]();
            ++state->index;
            ++done;
        }

        if (state->index < state->steps.size()) {
            // strong ref only here; the closure keeps a weak self-ref to
            // avoid a self-owning shared_ptr cycle.
            if (auto strong = weakTick.lock()) {
                paimon::scheduleMainThreadDelay(state->delay, [strong]() { (*strong)(); });
            }
        } else {
            geode::log::info("[Shaders] Stagger prewarm '{}' complete", label);
        }
    };

    (*tick)();
}

}

void prewarmLevelInfoShaders() {
    prewarmLevelInfoShadersStaggered();
}

void prewarmLevelInfoShadersStaggered() {
    static bool started = false;
    if (started) return;
    started = true;

    std::vector<std::function<void()>> steps;
    steps.push_back([] { paimon::shaders::loadShader("grayscale"_spr, "cell_vertex.glsl", "grayscale.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("sepia"_spr, "cell_vertex.glsl", "sepia.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("vignette"_spr, "cell_vertex.glsl", "vignette.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("scanlines"_spr, "cell_vertex.glsl", "scanlines.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("bloom"_spr, "cell_vertex.glsl", "bloom.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("chromatic-v2"_spr, "cell_vertex.glsl", "chromatic.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("radial-blur-v2"_spr, "cell_vertex.glsl", "radial_blur.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("glitch-v2"_spr, "cell_vertex.glsl", "glitch.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("posterize"_spr, "cell_vertex.glsl", "posterize.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("rain"_spr, "cell_vertex.glsl", "rain.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("matrix"_spr, "cell_vertex.glsl", "matrix.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("neon-pulse"_spr, "cell_vertex.glsl", "neon_pulse.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("wave-distortion"_spr, "cell_vertex.glsl", "wave_distortion.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("crt"_spr, "cell_vertex.glsl", "crt.glsl", nullptr, nullptr); });
    steps.push_back([] { paimon::shaders::loadShader("pixelate"_spr, "cell_vertex.glsl", "pixelate.glsl", nullptr, nullptr); });
    steps.push_back([] { (void)paimon::shaders::getBlurHorizontalShader(); });
    steps.push_back([] { (void)paimon::shaders::getBlurVerticalShader(); });
    steps.push_back([] { (void)paimon::shaders::getBlurSinglePassShader(); });
    steps.push_back([] { (void)paimon::shaders::getKawaseDownShader(); });
    steps.push_back([] { (void)paimon::shaders::getKawaseUpShader(); });
    steps.push_back([] { (void)paimon::shaders::getKawaseRealtimeShader(); });
    steps.push_back([] { (void)paimon::shaders::getBlurCellShader(); });
    steps.push_back([] { (void)paimon::shaders::getBlurFastShader(); });
    steps.push_back([] { (void)paimon::shaders::getYUVShader(); });
    steps.push_back([] { (void)paimon::shaders::getYUVBlitShader(); });
    steps.push_back([] { (void)paimon::shaders::getDominantColorsDownsampleShader(); });

    runStaggeredPrewarm("LevelInfo", std::move(steps), 0.08f, 2);
}

void prewarmConfiguredBackgroundShaders() {
    prewarmConfiguredBackgroundShadersStaggered();
}

void prewarmConfiguredBackgroundShadersStaggered() {
    static bool started = false;
    if (started) return;
    started = true;

    std::vector<std::string> shaderNames;
    for (auto const& [key, _name] : LayerBackgroundManager::LAYER_OPTIONS) {
        auto cfg = LayerBackgroundManager::get().resolveConfig(key);
        if (cfg.shader.empty() || cfg.shader == "none") continue;
        if (std::find(shaderNames.begin(), shaderNames.end(), cfg.shader) != shaderNames.end()) {
            continue;
        }
        shaderNames.push_back(cfg.shader);
    }

    if (shaderNames.empty()) return;

    std::vector<std::function<void()>> steps;
    steps.reserve(shaderNames.size());
    for (auto const& name : shaderNames) {
        steps.push_back([name]() { (void)getBgShaderProgram(name); });
    }

    runStaggeredPrewarm("configured-bg", std::move(steps), 0.1f, 1);
}

ProgressiveBlurJob::~ProgressiveBlurJob() {
    cancel();
}

CCSprite* ProgressiveBlurJob::capSourceTexture(CCTexture2D* texture, CCSize const& targetSize) {
    float texW = texture->getContentSize().width;
    float texH = texture->getContentSize().height;

    if (texW <= targetSize.width && texH <= targetSize.height) {
        auto spr = CCSprite::createWithTexture(texture);
        if (!spr) return nullptr;
        float sx = targetSize.width / texW;
        float sy = targetSize.height / texH;
        spr->setScale(std::max(sx, sy));
        spr->setAnchorPoint({0.5f, 0.5f});
        spr->setPosition(targetSize * 0.5f);
        spr->setFlipY(true);
        return spr;
    }

    auto srcSprite = CCSprite::createWithTexture(texture);
    if (!srcSprite) return nullptr;
    CCSize const cappedSize = clampBlurPointSize(targetSize);
    float sx = cappedSize.width / texW;
    float sy = cappedSize.height / texH;
    srcSprite->setScale(std::max(sx, sy));
    srcSprite->setAnchorPoint({0.5f, 0.5f});
    srcSprite->setPosition(cappedSize * 0.5f);
    srcSprite->setFlipY(true);

    ccTexParams linearParams{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    texture->setTexParameters(&linearParams);

    auto rt = CCRenderTexture::create(
        static_cast<int>(cappedSize.width),
        static_cast<int>(cappedSize.height));
    if (!rt || !rt->getSprite() || !rt->getSprite()->getTexture()) return srcSprite;

    rt->beginWithClear(0.f, 0.f, 0.f, 0.f);
    srcSprite->visit();
    rt->end();

    auto* rtTex = rt->getSprite()->getTexture();
    rtTex->setTexParameters(&linearParams);

    auto capped = CCSprite::createWithTexture(rtTex);
    if (!capped) return srcSprite;
    capped->setFlipY(true);
    capped->setAnchorPoint({0.5f, 0.5f});
    capped->setPosition(cappedSize * 0.5f);
    return capped;
}

ProgressiveBlurJob* ProgressiveBlurJob::createGaussian(
    CCTexture2D* texture, CCSize const& targetSize,
    float intensity, CompletionCallback onComplete)
{
    auto job = new ProgressiveBlurJob();
    if (job && job->initGaussian(texture, targetSize, intensity, std::move(onComplete))) {
        job->autorelease();
        return job;
    }
    delete job;
    return nullptr;
}

bool ProgressiveBlurJob::initGaussian(
    CCTexture2D* texture, CCSize const& targetSize,
    float intensity, CompletionCallback onComplete)
{
    if (!texture || targetSize.width <= 0 || targetSize.height <= 0) return false;

    m_blurType = BlurType::Gaussian;
    m_targetSize = targetSize;
    m_intensity = intensity;
    m_onComplete = std::move(onComplete);
    m_sourceTexture = texture;
    m_phase = Phase::Setup;

    return true;
}

ProgressiveBlurJob* ProgressiveBlurJob::createPaimonBlur(
    CCTexture2D* texture, CCSize const& targetSize,
    float intensity, CompletionCallback onComplete)
{
    auto job = new ProgressiveBlurJob();
    if (job && job->initPaimonBlur(texture, targetSize, intensity, std::move(onComplete))) {
        job->autorelease();
        return job;
    }
    delete job;
    return nullptr;
}

bool ProgressiveBlurJob::initPaimonBlur(
    CCTexture2D* texture, CCSize const& targetSize,
    float intensity, CompletionCallback onComplete)
{
    if (!texture || targetSize.width <= 0 || targetSize.height <= 0) return false;

    m_blurType = BlurType::PaimonBlur;
    m_targetSize = targetSize;
    m_intensity = intensity;
    m_onComplete = std::move(onComplete);
    m_sourceTexture = texture;
    m_phase = Phase::Setup;

    return true;
}

void ProgressiveBlurJob::start() {
    if (m_started || m_cancelled || m_done) return;
    auto* director = CCDirector::get();
    if (!director || !director->getScheduler()) return;
    m_started = true;
    retain();
    director->getScheduler()->scheduleSelector(
        schedule_selector(ProgressiveBlurJob::tick), this, 0.0f, false);

    // fast jobs get their first tick immediately; batch jobs stay frame-budgeted.
    if (m_fastMode && !m_cancelled && !m_done) {
        tick(0.0f);
    }
}

void ProgressiveBlurJob::cancel() {
    if (m_cancelled) return;
    m_cancelled = true;
    if (m_started && !m_done) {
        if (auto* director = CCDirector::get()) {
            if (auto* scheduler = director->getScheduler()) {
                scheduler->unscheduleSelector(
                    schedule_selector(ProgressiveBlurJob::tick), this);
            }
        }
        release();
    }
    m_onComplete = nullptr;
    m_currentSprite = nullptr;
    m_rtA = nullptr;
    m_rtB = nullptr;
    m_mips.clear();
    m_sourceTexture = nullptr;
}

void ProgressiveBlurJob::finish(CCSprite* result) {
    m_done = true;
    if (auto* director = CCDirector::get()) {
        if (auto* scheduler = director->getScheduler()) {
            scheduler->unscheduleSelector(
                schedule_selector(ProgressiveBlurJob::tick), this);
        }
    }

    if (m_onComplete) {
        auto cb = std::move(m_onComplete);
        m_onComplete = nullptr;
        cb(result);
    }

    m_currentSprite = nullptr;
    m_rtA = nullptr;
    m_rtB = nullptr;
    m_mips.clear();
    m_sourceTexture = nullptr;

    release();
}

void ProgressiveBlurJob::tick(float) {
    if (m_cancelled || m_done) return;

    if (m_blurType == BlurType::PaimonBlur)
        tickPaimonBlur();
    else
        tickGaussian();
}

void ProgressiveBlurJob::tickGaussian() {
    ccTexParams linearParams{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};

    if (m_phase == Phase::Setup) {
        m_blurH = paimon::shaders::getBlurHorizontalShader();
        m_blurV = paimon::shaders::getBlurVerticalShader();
        if (!m_blurH || !m_blurV) {
            auto fallback = capSourceTexture(m_sourceTexture, m_targetSize);
            finish(fallback);
            return;
        }

        m_targetSize = clampBlurPointSize(m_targetSize);
        m_rtA = CCRenderTexture::create(static_cast<int>(m_targetSize.width), static_cast<int>(m_targetSize.height));
        m_rtB = CCRenderTexture::create(static_cast<int>(m_targetSize.width), static_cast<int>(m_targetSize.height));
        if (!m_rtA || !m_rtB) {
            auto fallback = capSourceTexture(m_sourceTexture, m_targetSize);
            finish(fallback);
            return;
        }

        m_targetSize = clampBlurPointSize(m_targetSize);
        m_currentSprite = capSourceTexture(m_sourceTexture, m_targetSize);
        if (!m_currentSprite) {
            finish(nullptr);
            return;
        }
        m_sourceTexture->setTexParameters(&linearParams);

        m_radius = intensityToBlurRadius(m_intensity);
        m_phase = Phase::GaussianH1;
        if (!m_fastMode) return;
    }

    if (m_phase == Phase::GaussianH1) {
        applyBlurPass(m_currentSprite, m_rtA, m_blurH, m_targetSize, m_radius);

        auto* rtSpriteA = (m_rtA) ? m_rtA->getSprite() : nullptr;
        auto* midTexA = (rtSpriteA) ? rtSpriteA->getTexture() : nullptr;
        if (!midTexA) {
            finish(m_currentSprite);
            return;
        }
        auto midSprite = CCSprite::createWithTexture(midTexA);
        if (!midSprite || !midSprite->getTexture()) {
            finish(m_currentSprite);
            return;
        }
        midSprite->setFlipY(true);
        midSprite->setAnchorPoint({0.5f, 0.5f});
        midSprite->setPosition(m_targetSize * 0.5f);
        midSprite->getTexture()->setTexParameters(&linearParams);
        m_currentSprite = midSprite;

        m_phase = Phase::GaussianV1;
        return;
    }

    if (m_phase == Phase::GaussianV1) {
        applyBlurPass(m_currentSprite, m_rtB, m_blurV, m_targetSize, m_radius);

        if (m_intensity < 4.0f) {
            auto* rtSpriteB0 = (m_rtB) ? m_rtB->getSprite() : nullptr;
            auto* finalTex0 = (rtSpriteB0) ? rtSpriteB0->getTexture() : nullptr;
            if (!finalTex0) {
                finish(m_currentSprite);
                return;
            }
            auto finalSprite = CCSprite::createWithTexture(finalTex0);
            if (!finalSprite || !finalSprite->getTexture()) {
                finish(m_currentSprite);
                return;
            }
            finalSprite->setAnchorPoint({0.5f, 0.5f});
            finalSprite->setFlipY(true);
            finalSprite->getTexture()->setTexParameters(&linearParams);
            finish(finalSprite);
            return;
        }

        auto* rtSpriteB1 = (m_rtB) ? m_rtB->getSprite() : nullptr;
        auto* midTexB1 = (rtSpriteB1) ? rtSpriteB1->getTexture() : nullptr;
        if (!midTexB1) {
            finish(m_currentSprite);
            return;
        }
        auto mid2 = CCSprite::createWithTexture(midTexB1);
        if (!mid2 || !mid2->getTexture()) {
            finish(m_currentSprite);
            return;
        }
        mid2->setFlipY(true);
        mid2->setAnchorPoint({0.5f, 0.5f});
        mid2->setPosition(m_targetSize * 0.5f);
        mid2->getTexture()->setTexParameters(&linearParams);
        m_currentSprite = mid2;

        m_phase = Phase::GaussianH2;
        return;
    }

    if (m_phase == Phase::GaussianH2) {
        applyBlurPass(m_currentSprite, m_rtA, m_blurH, m_targetSize, m_radius * 0.8f);

        auto* rtSpriteA2 = (m_rtA) ? m_rtA->getSprite() : nullptr;
        auto* midTexA2 = (rtSpriteA2) ? rtSpriteA2->getTexture() : nullptr;
        if (!midTexA2) {
            finish(m_currentSprite);
            return;
        }
        auto mid3 = CCSprite::createWithTexture(midTexA2);
        if (!mid3 || !mid3->getTexture()) {
            finish(m_currentSprite);
            return;
        }
        mid3->setFlipY(true);
        mid3->setAnchorPoint({0.5f, 0.5f});
        mid3->setPosition(m_targetSize * 0.5f);
        mid3->getTexture()->setTexParameters(&linearParams);
        m_currentSprite = mid3;

        m_phase = Phase::GaussianV2;
        return;
    }

    if (m_phase == Phase::GaussianV2) {
        applyBlurPass(m_currentSprite, m_rtB, m_blurV, m_targetSize, m_radius * 0.8f);

        auto* rtSpriteB2 = (m_rtB) ? m_rtB->getSprite() : nullptr;
        auto* finalTex = (rtSpriteB2) ? rtSpriteB2->getTexture() : nullptr;
        if (!finalTex) {
            finish(m_currentSprite);
            return;
        }
        auto finalSprite = CCSprite::createWithTexture(finalTex);
        if (!finalSprite || !finalSprite->getTexture()) {
            finish(m_currentSprite);
            return;
        }
        finalSprite->setAnchorPoint({0.5f, 0.5f});
        finalSprite->setFlipY(true);
        finalSprite->getTexture()->setTexParameters(&linearParams);
        finish(finalSprite);
        return;
    }
}

void ProgressiveBlurJob::tickPaimonBlur() {
    ccTexParams linearParams{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};

    if (m_phase == Phase::Setup) {
        m_blurDown = paimon::shaders::getKawaseDownShader();
        m_blurUp = paimon::shaders::getKawaseUpShader();
        if (!m_blurDown || !m_blurUp) {
            auto fallback = capSourceTexture(m_sourceTexture, m_targetSize);
            finish(fallback);
            return;
        }

        m_totalPasses = std::clamp(static_cast<int>(m_intensity * 0.55f), 3, 7);
        m_currentPass = 0;
        m_mips.clear();
        m_mips.reserve(m_totalPasses);

        m_targetSize = clampBlurPointSize(m_targetSize);
        m_currentSprite = capSourceTexture(m_sourceTexture, m_targetSize);
        if (!m_currentSprite) {
            finish(nullptr);
            return;
        }
        m_sourceTexture->setTexParameters(&linearParams);
        m_currentSize = CCSize{std::round(m_targetSize.width), std::round(m_targetSize.height)};

        m_phase = Phase::Downsample;
        if (!m_fastMode) return; // batch mode yields after setup.
    }

    if (m_phase == Phase::Downsample) {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
        const int kOpsBudget = m_fastMode ? 2 : 1;
#else
        const int kOpsBudget = m_fastMode ? 3 : 1;
#endif
        int opsThisTick = 0;
        while (m_currentPass < m_totalPasses && opsThisTick < kOpsBudget) {
            CCSize nextSize = {
                std::max(std::round(m_currentSize.width * 0.7f), 32.f),
                std::max(std::round(m_currentSize.height * 0.7f), 32.f)
            };

            auto rt = CCRenderTexture::create(
                static_cast<int>(nextSize.width),
                static_cast<int>(nextSize.height));
            if (!rt || !rt->getSprite() || !rt->getSprite()->getTexture()) break;

            m_currentSprite->setShaderProgram(m_blurDown);
            m_blurDown->use();
            m_blurDown->setUniformsForBuiltins();
            m_blurDown->setUniformLocationWith2f(
                m_blurDown->getUniformLocationForName("u_halfpixel"),
                0.5f / m_currentSize.width,
                0.5f / m_currentSize.height);

            if (m_currentPass == 0) {
                float downScale = std::max(
                    nextSize.width / m_currentSprite->getContentSize().width,
                    nextSize.height / m_currentSprite->getContentSize().height);
                m_currentSprite->setScale(downScale);
                m_currentSprite->setPosition(nextSize * 0.5f);
            } else {
                float prevW = m_currentSprite->getContentSize().width;
                float prevH = m_currentSprite->getContentSize().height;
                float ssx = nextSize.width / prevW;
                float ssy = nextSize.height / prevH;
                m_currentSprite->setScale(std::max(ssx, ssy));
                m_currentSprite->setPosition(nextSize * 0.5f);
            }

            rt->beginWithClear(0.f, 0.f, 0.f, 0.f);
            m_currentSprite->visit();
            rt->end();

            auto* rtTex = rt->getSprite() ? rt->getSprite()->getTexture() : nullptr;
            if (!rtTex) break;
            rtTex->setTexParameters(&linearParams);
            auto nextSprite = CCSprite::createWithTexture(rtTex);
            if (!nextSprite) break;
            m_mips.push_back({rt, nextSize});

            nextSprite->setFlipY(true);
            nextSprite->setAnchorPoint({0.5f, 0.5f});

            m_currentSprite = nextSprite;
            m_currentSize = nextSize;
            m_currentPass++;
            opsThisTick++;

        }

        if (m_currentPass >= m_totalPasses || m_mips.empty()) {
            m_currentPass = static_cast<int>(m_mips.size()) - 1;
            m_phase = Phase::Upsample;
            // yield before the fbo burst in batch mode.
            if (!m_fastMode) return;
        } else {
            return;
        }
    }

    if (m_phase == Phase::Upsample) {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
        const int kUpOpsBudget = m_fastMode ? 2 : 1;
#else
        const int kUpOpsBudget = m_fastMode ? 3 : 1;
#endif
        int opsThisTick = 0;
        while (m_currentPass >= 0 && opsThisTick < kUpOpsBudget) {
            CCSize upSize = (m_currentPass > 0) ? m_mips[m_currentPass - 1].size : CCSize{std::round(m_targetSize.width), std::round(m_targetSize.height)};

            auto rt = CCRenderTexture::create(
                static_cast<int>(upSize.width),
                static_cast<int>(upSize.height));
            if (!rt || !rt->getSprite() || !rt->getSprite()->getTexture()) {
                finish(m_currentSprite.data());
                return;
            }

            m_currentSprite->setShaderProgram(m_blurUp);
            m_blurUp->use();
            m_blurUp->setUniformsForBuiltins();
            m_blurUp->setUniformLocationWith2f(
                m_blurUp->getUniformLocationForName("u_halfpixel"),
                0.5f / m_currentSize.width,
                0.5f / m_currentSize.height);

            float ssx = upSize.width / m_currentSprite->getContentSize().width;
            float ssy = upSize.height / m_currentSprite->getContentSize().height;
            m_currentSprite->setScale(std::max(ssx, ssy));
            m_currentSprite->setPosition(upSize * 0.5f);

            rt->beginWithClear(0.f, 0.f, 0.f, 0.f);
            m_currentSprite->visit();
            rt->end();

            auto* upTex = rt->getSprite() ? rt->getSprite()->getTexture() : nullptr;
            if (!upTex) {
                finish(m_currentSprite.data());
                return;
            }
            upTex->setTexParameters(&linearParams);

            auto upSprite = CCSprite::createWithTexture(upTex);
            if (!upSprite) {
                finish(m_currentSprite.data());
                return;
            }
            upSprite->setFlipY(true);
            upSprite->setAnchorPoint({0.5f, 0.5f});

            m_currentSprite = upSprite;
            m_currentSize = upSize;
            m_currentPass--;
            opsThisTick++;

        }

        if (m_currentPass < 0) {
            auto finalSprite = m_currentSprite.data();
            if (finalSprite && finalSprite->getTexture()) {
                finalSprite->getTexture()->setTexParameters(&linearParams);
            }
            finish(finalSprite);
        }
    }
}

namespace {
    // audio analysis runs once per frame across all sprites.
    uint64_t g_lastShaderAudioFrame = 0;

    std::atomic<bool> g_beatShadersGloballyEnabled{false};

    uint64_t currentFrameForAudio() {
        auto* dir = CCDirector::get();
        return dir ? static_cast<uint64_t>(dir->getTotalFrames()) : 0;
    }
}

namespace ShaderBgSpriteAudioGate {
    void setEnabled(bool e) { g_beatShadersGloballyEnabled.store(e, std::memory_order_relaxed); }
    bool isEnabled()        { return g_beatShadersGloballyEnabled.load(std::memory_order_relaxed); }
}

void ShaderBgSprite::draw() {
    auto* shader = getShaderProgram();
    if (shader) {
        shader->use();
        shader->setUniformsForBuiltins();

        GLint loc;
        loc = shader->getUniformLocationForName("u_intensity");
        if (loc != -1) shader->setUniformLocationWith1f(loc, m_shaderIntensity);

        loc = shader->getUniformLocationForName("u_screenSize");
        if (loc != -1) shader->setUniformLocationWith2f(loc, m_screenW, m_screenH);

        loc = shader->getUniformLocationForName("u_time");
        if (loc != -1) shader->setUniformLocationWith1f(loc, m_shaderTime);

        loc = shader->getUniformLocationForName("u_texSize");
        if (loc != -1) {
            auto* t = getTexture();
            float tw = t ? static_cast<float>(t->getPixelsWide()) : 1.f;
            float th = t ? static_cast<float>(t->getPixelsHigh()) : 1.f;
            shader->setUniformLocationWith2f(loc, tw, th);
        }

        loc = shader->getUniformLocationForName("u_cursor");
        if (loc != -1) shader->setUniformLocationWith2f(loc, m_cursorX, 1.0f - m_cursorY);

        loc = shader->getUniformLocationForName("u_click");
        if (loc != -1) shader->setUniformLocationWith1f(loc, m_clickState);

        // disabled beat shaders get zeroed audio uniforms.
        bool audioGate = g_beatShadersGloballyEnabled.load(std::memory_order_relaxed);
        float bass = 0.f, mid = 0.f, treble = 0.f, beat = 0.f, energy = 0.f;
        if (audioGate) {
            auto& audio = PaimonAudio::get();
            bass   = audio.bass()      * m_bassMult;
            mid    = audio.mid()       * m_midMult;
            treble = audio.treble()    * m_trebleMult;
            beat   = audio.beatPulse() * m_beatMult;
            energy = audio.energy()    * m_energyMult;
            // clamp peaks to the shader's stable range.
            if (bass   > 2.f) bass   = 2.f;
            if (mid    > 2.f) mid    = 2.f;
            if (treble > 2.f) treble = 2.f;
            if (beat   > 1.f) beat   = 1.f;
            if (energy > 2.f) energy = 2.f;
        }

        loc = shader->getUniformLocationForName("u_bass");
        if (loc != -1) shader->setUniformLocationWith1f(loc, bass);

        loc = shader->getUniformLocationForName("u_mid");
        if (loc != -1) shader->setUniformLocationWith1f(loc, mid);

        loc = shader->getUniformLocationForName("u_treble");
        if (loc != -1) shader->setUniformLocationWith1f(loc, treble);

        loc = shader->getUniformLocationForName("u_beat");
        if (loc != -1) shader->setUniformLocationWith1f(loc, beat);

        loc = shader->getUniformLocationForName("u_energy");
        if (loc != -1) shader->setUniformLocationWith1f(loc, energy);
    }
    CCSprite::draw();
}

void ShaderBgSprite::updateShaderTime(float dt) {
    m_shaderTime += dt;

    // cocos does not expose mouse coordinates consistently on mobile.
#if defined(GEODE_IS_DESKTOP)
    auto* director = CCDirector::get();
    auto* glView = director ? director->getOpenGLView() : nullptr;
    if (glView) {
        auto mousePos = glView->getMousePosition();
        auto winSize = director->getWinSize();
        if (winSize.width > 0.f && winSize.height > 0.f) {
            float nx = mousePos.x / winSize.width;
            float ny = mousePos.y / winSize.height;
            m_cursorX = nx < 0.f ? 0.f : (nx > 1.f ? 1.f : nx);
            m_cursorY = ny < 0.f ? 0.f : (ny > 1.f ? 1.f : ny);
        }
    }
#elif defined(GEODE_IS_MOBILE)
    auto* director = CCDirector::get();
    auto ptr = CursorManager::get().pointerPos();
    if (director && ptr.x >= 0.f && ptr.y >= 0.f) {
        auto winSize = director->getWinSize();
        if (winSize.width > 0.f && winSize.height > 0.f) {
            m_cursorX = std::clamp(ptr.x / winSize.width, 0.f, 1.f);
            m_cursorY = std::clamp(ptr.y / winSize.height, 0.f, 1.f);
        }
    }
#endif

    // several sprites can coexist during transitions; update audio once per frame.
    if (g_beatShadersGloballyEnabled.load(std::memory_order_relaxed)) {
        uint64_t frame = currentFrameForAudio();
        if (frame != g_lastShaderAudioFrame) {
            g_lastShaderAudioFrame = frame;
            PaimonAudio::get().update(dt);
        }
    }
}

}
