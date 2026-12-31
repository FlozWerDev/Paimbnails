#include "ObsCapturePipeline.hpp"
#include "ObsUiFilter.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/ShaderLayer.hpp>
#include <Geode/loader/Log.hpp>

#ifdef GEODE_IS_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <excpt.h>
#elif defined(GEODE_IS_ANDROID)
#include <EGL/egl.h>
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
#include "../platform/ObsAppleBridge.hpp"
#include <dlfcn.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <unordered_set>

#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
#ifndef GL_PIXEL_PACK_BUFFER
#define GL_PIXEL_PACK_BUFFER 0x88EB
#endif
#ifndef GL_PIXEL_PACK_BUFFER_BINDING
#define GL_PIXEL_PACK_BUFFER_BINDING 0x88ED
#endif
#ifndef GL_STREAM_READ
#define GL_STREAM_READ 0x88E1
#endif
#ifndef GL_READ_ONLY
#define GL_READ_ONLY 0x88B8
#endif
#ifndef GL_MAP_READ_BIT
#define GL_MAP_READ_BIT 0x0001
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_VERTEX_ARRAY_BINDING
#define GL_VERTEX_ARRAY_BINDING 0x85B5
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8 0x88F0
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#endif
#ifndef GL_DEPTH_COMPONENT16
#define GL_DEPTH_COMPONENT16 0x81A5
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT 0x8D00
#endif
#ifndef GL_BLEND_SRC_RGB
#define GL_BLEND_SRC_RGB 0x80C9
#define GL_BLEND_DST_RGB 0x80C8
#endif
#if defined(GEODE_IS_WINDOWS)
#define OBS_GL_APIENTRY APIENTRY
#else
#define OBS_GL_APIENTRY
#endif

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::obs {

namespace {

using PFN_ObsMapBufferRange = void* (OBS_GL_APIENTRY*)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
using PFN_ObsMapBuffer = void* (OBS_GL_APIENTRY*)(GLenum, GLenum);
using PFN_ObsUnmapBuffer = GLboolean (OBS_GL_APIENTRY*)(GLenum);

PFN_ObsMapBufferRange pObsMapBufferRange = nullptr;
PFN_ObsMapBuffer pObsMapBuffer = nullptr;
PFN_ObsUnmapBuffer pObsUnmapBuffer = nullptr;

void loadPboProcs(bool isGles, int majorVer) {
    pObsMapBufferRange = nullptr;
    pObsMapBuffer = nullptr;
    pObsUnmapBuffer = nullptr;

#if defined(GEODE_IS_WINDOWS)
    (void)isGles;
    (void)majorVer;
    auto load = []<typename Fn>(char const* name) -> Fn {
        auto addr = wglGetProcAddress(name);
        auto val = reinterpret_cast<std::uintptr_t>(addr);
        if (val <= 3 || val == std::numeric_limits<std::uintptr_t>::max()) return nullptr;
        return reinterpret_cast<Fn>(addr);
    };
    pObsMapBufferRange = load.operator()<PFN_ObsMapBufferRange>("glMapBufferRange");
    pObsMapBuffer = load.operator()<PFN_ObsMapBuffer>("glMapBuffer");
    pObsUnmapBuffer = load.operator()<PFN_ObsUnmapBuffer>("glUnmapBuffer");
#elif defined(GEODE_IS_ANDROID)
    if (isGles && majorVer >= 3) {
        pObsMapBufferRange = reinterpret_cast<PFN_ObsMapBufferRange>(eglGetProcAddress("glMapBufferRange"));
        pObsUnmapBuffer = reinterpret_cast<PFN_ObsUnmapBuffer>(eglGetProcAddress("glUnmapBuffer"));
    }
#elif defined(GEODE_IS_MACOS)
    (void)isGles;
    (void)majorVer;
    pObsMapBufferRange = reinterpret_cast<PFN_ObsMapBufferRange>(dlsym(RTLD_DEFAULT, "glMapBufferRange"));
    pObsMapBuffer = reinterpret_cast<PFN_ObsMapBuffer>(dlsym(RTLD_DEFAULT, "glMapBuffer"));
    pObsUnmapBuffer = reinterpret_cast<PFN_ObsUnmapBuffer>(dlsym(RTLD_DEFAULT, "glUnmapBuffer"));
#elif defined(GEODE_IS_IOS)
    if (isGles && majorVer >= 3) {
        pObsMapBufferRange = reinterpret_cast<PFN_ObsMapBufferRange>(dlsym(RTLD_DEFAULT, "glMapBufferRange"));
        pObsUnmapBuffer = reinterpret_cast<PFN_ObsUnmapBuffer>(dlsym(RTLD_DEFAULT, "glUnmapBuffer"));
    }
#else
    (void)isGles;
    (void)majorVer;
#endif
}

void const* currentGlContextToken() {
#ifdef GEODE_IS_WINDOWS
    return reinterpret_cast<void const*>(wglGetCurrentContext());
#elif defined(GEODE_IS_ANDROID)
    return reinterpret_cast<void const*>(eglGetCurrentContext());
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    return appleCurrentGlContextToken();
#else
    return reinterpret_cast<void const*>(static_cast<uintptr_t>(1));
#endif
}

#ifdef GEODE_IS_WINDOWS
bool sehVisit(void (*fn)(void*), void* ctx) noexcept {
    __try {
        fn(ctx);
        return true;
    } __except (GetExceptionCode() == 0xC0000005L
                    ? EXCEPTION_EXECUTE_HANDLER
                    : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}
#else
bool sehVisit(void (*fn)(void*), void* ctx) {
    fn(ctx);
    return true;
}
#endif

struct SavedGlState {
    struct AttribState {
        GLint enabled = 0;
        GLint size = 4;
        GLint type = GL_FLOAT;
        GLint normalized = GL_FALSE;
        GLint stride = 0;
        GLint buffer = 0;
        void* pointer = nullptr;
    };

    GLint prevFbo = 0;
    GLint prevReadFbo = 0;
    bool trackReadFbo = false;
    GLint viewport[4] = {};
    GLint prevProg = 0;
    GLint prevVbo = 0;
    GLint prevPbo = 0;
    bool trackPbo = false;
    GLint prevPackAlign = 4;
    GLint prevActiveTex = GL_TEXTURE0;
    GLint prevTex0 = 0;
    GLint prevTex1 = 0;
    GLboolean blend = GL_FALSE;
    GLint blendSrcRgb = GL_ONE;
    GLint blendDstRgb = GL_ZERO;
    GLboolean scissor = GL_FALSE;
    GLboolean depth = GL_FALSE;
    GLboolean stencil = GL_FALSE;
    GLboolean cull = GL_FALSE;
    GLboolean colorMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLfloat clearColor[4] = {};
    AttribState attribs[3]{};
#if CC_TEXTURE_ATLAS_USE_VAO
    GLint prevVao = 0;
#endif

    void capture(bool hasPbo, bool hasReadFbo) {
        trackPbo = hasPbo;
        trackReadFbo = hasReadFbo;

        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
        if (trackReadFbo) glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevVbo);
        if (trackPbo) glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPbo);
        glGetIntegerv(GL_PACK_ALIGNMENT, &prevPackAlign);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
        glActiveTexture(GL_TEXTURE1);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex1);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex0);

        blend = glIsEnabled(GL_BLEND);
        glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRgb);

        scissor = glIsEnabled(GL_SCISSOR_TEST);
        depth = glIsEnabled(GL_DEPTH_TEST);
        stencil = glIsEnabled(GL_STENCIL_TEST);
        cull = glIsEnabled(GL_CULL_FACE);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
#if CC_TEXTURE_ATLAS_USE_VAO
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glBindVertexArray(0);
#endif
        for (GLuint i = 0; i < 3; ++i) {
            auto& a = attribs[i];
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a.enabled);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a.size);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a.type);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &a.normalized);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a.stride);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a.buffer);
            glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &a.pointer);
        }
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }

    void restore() const {
        for (GLuint i = 0; i < 3; ++i) {
            auto const& a = attribs[i];
            glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(a.buffer));
            glVertexAttribPointer(i, a.size, static_cast<GLenum>(a.type),
                                  static_cast<GLboolean>(a.normalized), a.stride, a.pointer);
            if (a.enabled) glEnableVertexAttribArray(i);
            else glDisableVertexAttribArray(i);
        }
#if CC_TEXTURE_ATLAS_USE_VAO
        glBindVertexArray(static_cast<GLuint>(prevVao));
#endif
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
        if (trackReadFbo) {
            (void)prevReadFbo;
        }
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glUseProgram(static_cast<GLuint>(prevProg));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prevVbo));
        if (trackPbo) glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(prevPbo));
        glPixelStorei(GL_PACK_ALIGNMENT, prevPackAlign);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex1));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex0));
        glActiveTexture(static_cast<GLenum>(prevActiveTex));

        if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        glBlendFunc(static_cast<GLenum>(blendSrcRgb), static_cast<GLenum>(blendDstRgb));
        if (scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        if (depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (stencil) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
        if (cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
    }
};

GLuint compileShaderProgram(char const* vsSrc, char const* fsSrc) {
    auto compile = [](GLenum type, char const* src) -> GLuint {
        GLuint s = glCreateShader(type);
        if (!s) return 0;
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char buf[512] = {};
            glGetShaderInfoLog(s, sizeof(buf) - 1, nullptr, buf);
            log::error("[ObsPipeline] Shader compile error: {}", buf);
            glDeleteShader(s);
            return 0;
        }
        return s;
    };

    GLuint vs = compile(GL_VERTEX_SHADER, vsSrc);
    GLuint fs = compile(GL_FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "aPos");
    glBindAttribLocation(prog, 1, "aUv");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[512] = {};
        glGetProgramInfoLog(prog, sizeof(buf) - 1, nullptr, buf);
        log::error("[ObsPipeline] Program link error: {}", buf);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

constexpr char const* kQuadVS = R"(
attribute vec2 aPos;
attribute vec2 aUv;
varying vec2 vUv;
void main() {
    vUv = aUv;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

constexpr char const* kCompositeFS = R"(
#ifdef GL_ES
precision mediump float;
#endif
varying vec2 vUv;
uniform sampler2D uTex;
uniform sampler2D uPrevTex;
uniform vec2 uTexel;
uniform int uFlipY;
uniform int uShortsMode;
uniform int uKeepAspect;
uniform float uSrcAspect;
uniform float uDstAspect;
uniform float uBrightness;
uniform float uContrast;
uniform float uSaturation;
uniform float uGamma;
uniform float uVignette;
uniform float uSharpen;
uniform int uTransType;
uniform float uTransT;

vec3 gradeColor(vec3 c, vec2 uv) {
    if (uSharpen > 0.001) {
        vec3 n = texture2D(uTex, clamp(uv + vec2(0.0, uTexel.y), 0.0, 1.0)).rgb;
        vec3 s = texture2D(uTex, clamp(uv - vec2(0.0, uTexel.y), 0.0, 1.0)).rgb;
        vec3 e = texture2D(uTex, clamp(uv + vec2(uTexel.x, 0.0), 0.0, 1.0)).rgb;
        vec3 w = texture2D(uTex, clamp(uv - vec2(uTexel.x, 0.0), 0.0, 1.0)).rgb;
        vec3 lap = 4.0 * c - (n + s + e + w);
        c = clamp(c + lap * (uSharpen * 0.45), 0.0, 1.0);
    }
    c += vec3(uBrightness);
    c = (c - 0.5) * uContrast + 0.5;
    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(lum), c, uSaturation);
    c = clamp(c, 0.0, 1.0);
    if (abs(uGamma - 1.0) > 0.01) {
        c = pow(c, vec3(1.0 / max(uGamma, 0.1)));
    }
    if (uVignette > 0.001) {
        vec2 d = vUv - vec2(0.5);
        float vig = 1.0 - dot(d, d) * (uVignette * 1.9);
        c *= clamp(vig, 0.0, 1.0);
    }
    return clamp(c, 0.0, 1.0);
}

vec4 sampleScene(sampler2D samp, vec2 baseUv) {
    if (uShortsMode == 1) {
        float bandHalf = 0.5 * (uDstAspect / max(uSrcAspect, 0.1));
        float distFromCenter = abs(baseUv.y - 0.5);
        if (distFromCenter <= bandHalf) {
            float gy = (baseUv.y - (0.5 - bandHalf)) / (2.0 * bandHalf);
            float gx = (baseUv.x - 0.5) * 0.62 + 0.5;
            return texture2D(samp, clamp(vec2(gx, gy), 0.0, 1.0));
        } else {
            vec2 bgUv = (baseUv - 0.5) * vec2(0.35, 0.85) + 0.5;
            vec3 acc = vec3(0.0);
            acc += texture2D(samp, clamp(bgUv + vec2(-uTexel.x * 6.0, -uTexel.y * 6.0), 0.0, 1.0)).rgb;
            acc += texture2D(samp, clamp(bgUv + vec2( uTexel.x * 6.0, -uTexel.y * 6.0), 0.0, 1.0)).rgb;
            acc += texture2D(samp, clamp(bgUv + vec2(-uTexel.x * 6.0,  uTexel.y * 6.0), 0.0, 1.0)).rgb;
            acc += texture2D(samp, clamp(bgUv + vec2( uTexel.x * 6.0,  uTexel.y * 6.0), 0.0, 1.0)).rgb;
            return vec4(acc * 0.25 * 0.42, 1.0);
        }
    }
    if (uKeepAspect == 1 && abs(uSrcAspect - uDstAspect) > 0.02) {
        vec2 fitUv = baseUv;
        if (uSrcAspect > uDstAspect) {
            float scaleY = uDstAspect / max(uSrcAspect, 0.01);
            fitUv.y = (baseUv.y - 0.5) / scaleY + 0.5;
        } else {
            float scaleX = uSrcAspect / max(uDstAspect, 0.01);
            fitUv.x = (baseUv.x - 0.5) / scaleX + 0.5;
        }
        if (fitUv.x < 0.0 || fitUv.x > 1.0 || fitUv.y < 0.0 || fitUv.y > 1.0) {
            return vec4(0.0, 0.0, 0.0, 1.0);
        }
        return texture2D(samp, fitUv);
    }
    return texture2D(samp, baseUv);
}

void main() {
    vec2 uv = vUv;
    if (uFlipY == 1) uv.y = 1.0 - uv.y;

    vec4 curr = sampleScene(uTex, uv);
    if (uTransType == 1 && uTransT < 1.0) {
        vec4 prev = sampleScene(uPrevTex, uv);
        curr = mix(prev, curr, uTransT);
    } else if (uTransType == 2 && uTransT < 1.0) {
        float x = uv.x + (1.0 - uTransT);
        if (x > 1.0) {
            curr = sampleScene(uPrevTex, vec2(x - 1.0, uv.y));
        } else {
            curr = sampleScene(uTex, vec2(x, uv.y));
        }
    } else if (uTransType == 3 && uTransT < 1.0) {
        float s = mix(1.25, 1.0, uTransT);
        vec2 zuv = (uv - 0.5) / s + 0.5;
        vec4 prev = sampleScene(uPrevTex, uv);
        curr = mix(prev, sampleScene(uTex, clamp(zuv, 0.0, 1.0)), uTransT);
    }

    vec3 graded = gradeColor(curr.rgb, uv);
    gl_FragColor = vec4(graded, 1.0);
}
)";

constexpr char const* kBlendFS = R"(
#ifdef GL_ES
precision mediump float;
#endif
varying vec2 vUv;
uniform sampler2D uPrevAccum;
uniform sampler2D uCurrTex;
uniform float uWeight;
void main() {
    vec3 prevC = texture2D(uPrevAccum, vUv).rgb;
    vec3 currC = texture2D(uCurrTex, vUv).rgb;
    gl_FragColor = vec4(mix(currC, prevC, uWeight), 1.0);
}
)";

constexpr char const* kOverlayFS = R"(
#ifdef GL_ES
precision mediump float;
#endif
varying vec2 vUv;
uniform sampler2D uTex;
uniform float uOpacity;
uniform int uCircleMask;
uniform int uChromaKey;
uniform vec3 uChromaColor;
uniform float uChromaTol;

void main() {
    vec4 col = texture2D(uTex, vUv);
    float alpha = col.a * uOpacity;
    if (uCircleMask == 1) {
        float dist = length(vUv - vec2(0.5)) * 2.0;
        alpha *= smoothstep(1.0, 0.94, dist);
    }
    if (uChromaKey == 1) {
        float diff = distance(col.rgb, uChromaColor);
        float keyMask = smoothstep(uChromaTol * 0.65, uChromaTol * 1.15, diff);
        alpha *= keyMask;
    }
    gl_FragColor = vec4(col.rgb, alpha);
}
)";

constexpr char const* kSolidFS = R"(
#ifdef GL_ES
precision mediump float;
#endif
uniform vec4 uColor;
void main() {
    gl_FragColor = uColor;
}
)";

std::string formatHudTemplate(std::string tpl, ObsTelemetry const& tel) {
    auto replaceAll = [&](std::string const& tok, std::string const& val) {
        size_t pos = 0;
        while ((pos = tpl.find(tok, pos)) != std::string::npos) {
            tpl.replace(pos, tok.size(), val);
            pos += val.size();
        }
    };
    replaceAll("{level}", tel.levelName.empty() ? "Menu" : tel.levelName);
    replaceAll("{percent}", std::to_string(tel.currentPercent));
    replaceAll("{best}", std::to_string(tel.bestPercent));
    replaceAll("{attempt}", std::to_string(tel.attempt));
    replaceAll("{clicks}", std::to_string(tel.clicks));
    replaceAll("{deaths}", std::to_string(tel.deathsThisSession));
    replaceAll("{cps}", fmt::format("{:.1f}", tel.currentCps));
    replaceAll("{fps}", fmt::format("{:.0f}", tel.encodedFps > 0.f ? tel.encodedFps : 60.f));
    return tpl;
}

std::mutex& pipelineLiveMutex() {
    static std::mutex mtx;
    return mtx;
}

std::unordered_set<ObsCapturePipeline*>& pipelineLiveSet() {
    static auto* set = new std::unordered_set<ObsCapturePipeline*>();
    return *set;
}

} // namespace

ObsCapturePipeline::ObsCapturePipeline() {
    std::lock_guard<std::mutex> lock(pipelineLiveMutex());
    pipelineLiveSet().insert(this);
}

ObsCapturePipeline::~ObsCapturePipeline() {
    {
        std::lock_guard<std::mutex> lock(pipelineLiveMutex());
        pipelineLiveSet().erase(this);
    }
    releaseGL(false);
}

void ObsCapturePipeline::onGLContextReloadAll(bool deleteHandles) {
    std::vector<ObsCapturePipeline*> live;
    {
        std::lock_guard<std::mutex> lock(pipelineLiveMutex());
        live.reserve(pipelineLiveSet().size());
        for (auto* p : pipelineLiveSet()) {
            if (p) live.push_back(p);
        }
    }
    for (auto* p : live) {
        p->releaseGL(deleteHandles);
        p->m_contextToken = nullptr;
        p->m_broken = false;
    }
}

void ObsCapturePipeline::configure(ObsConfig const& cfg) {
    if (m_dimensionsLocked && m_lockedW > 0 && m_lockedH > 0) {
        m_outW = m_lockedW;
        m_outH = m_lockedH;
        m_targetFps = std::clamp(m_lockedFps > 0 ? m_lockedFps : cfg.video.fps, 15, 240);
        return;
    }

    int w = cfg.video.width;
    int h = cfg.video.height;
    if (cfg.video.useNativeWindowSize) {
        if (auto* glView = CCEGLView::sharedOpenGLView()) {
            auto fs = glView->getFrameSize();
            if (fs.width >= 320.f && fs.height >= 240.f) {
                w = static_cast<int>(fs.width) & ~1;
                h = static_cast<int>(fs.height) & ~1;
            }
        }
    }
    int maxTex = std::max(1024, m_caps.probed ? m_caps.maxTextureSize : 3840);
    m_outW = std::clamp(w, 320, std::min(3840, maxTex)) & ~1;
    m_outH = std::clamp(h, 240, std::min(2160, maxTex)) & ~1;
    m_targetFps = std::clamp(cfg.video.fps, 15, 240);
}

void ObsCapturePipeline::lockSessionDimensions(int w, int h, int fps) {
    m_lockedW = std::clamp(w, 320, 3840) & ~1;
    m_lockedH = std::clamp(h, 240, 2160) & ~1;
    m_lockedFps = fps > 0 ? std::clamp(fps, 15, 240) : 0;
    m_dimensionsLocked = true;
    m_outW = m_lockedW;
    m_outH = m_lockedH;
}

void ObsCapturePipeline::unlockSessionDimensions() {
    m_dimensionsLocked = false;
    m_lockedW = 0;
    m_lockedH = 0;
    m_lockedFps = 0;
}

void ObsCapturePipeline::resetSessionClock() {
    m_sessionClockInit = false;
    m_nextCaptureDueSec = 0.0;
    m_hasBlendHistory = false;
    m_pboArmed.fill(false);
    m_pboCursor = 0;
    m_pboTotalIssued = 0;
}

void ObsCapturePipeline::notifySceneChanged(ObsTransitionType type, int durationMs) {
    if (type == ObsTransitionType::Cut || durationMs <= 0) {
        m_pendingTransitionCapture = false;
        m_transitionActive = false;
        return;
    }
    m_pendingTransitionType = type;
    m_pendingTransitionMs = std::clamp(durationMs, 50, 2000);
    m_pendingTransitionCapture = true;
}

void ObsCapturePipeline::probeGlCaps() {
    m_caps = GlCaps{};
    m_caps.probed = true;

    char const* ver = reinterpret_cast<char const*>(glGetString(GL_VERSION));
    if (ver) {
        std::string_view sv(ver);
        m_caps.isGles = (sv.find("OpenGL ES") != std::string_view::npos);
        char const* p = ver;
        while (*p && (*p < '0' || *p > '9')) ++p;
        if (*p) m_caps.majorVersion = static_cast<int>(std::strtol(p, nullptr, 10));
    }

    GLint maxTex = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
    m_caps.maxTextureSize = std::max(1024, static_cast<int>(maxTex));

    loadPboProcs(m_caps.isGles, m_caps.majorVersion);
    m_caps.hasMapBufferRange = (pObsMapBufferRange != nullptr && pObsUnmapBuffer != nullptr);
    m_caps.hasMapBuffer = (pObsMapBuffer != nullptr && pObsUnmapBuffer != nullptr);
    m_caps.hasPbo = (m_caps.hasMapBufferRange || m_caps.hasMapBuffer) &&
                    (!m_caps.isGles || m_caps.majorVersion >= 3);

    if (!m_caps.isGles || m_caps.majorVersion >= 3) {
        m_caps.hasPackedDepthStencil = true;
    } else {
        char const* exts = reinterpret_cast<char const*>(glGetString(GL_EXTENSIONS));
        m_caps.hasPackedDepthStencil = (exts && std::strstr(exts, "GL_OES_packed_depth_stencil") != nullptr);
    }
}

bool ObsCapturePipeline::ensurePrograms() {
    if (!m_caps.probed) probeGlCaps();
    if (m_compositeProg && m_blendProg && m_overlayProg && m_solidProg && m_vbo && m_dynamicVbo) return true;

    if (!m_compositeProg) m_compositeProg = compileShaderProgram(kQuadVS, kCompositeFS);
    if (!m_blendProg) m_blendProg = compileShaderProgram(kQuadVS, kBlendFS);
    if (!m_overlayProg) m_overlayProg = compileShaderProgram(kQuadVS, kOverlayFS);
    if (!m_solidProg) m_solidProg = compileShaderProgram(kQuadVS, kSolidFS);
    if (!m_compositeProg || !m_blendProg || !m_overlayProg || !m_solidProg) return false;

    if (!m_vbo) {
        static constexpr float kQuad[16] = {
            -1.f, -1.f, 0.f, 0.f,
             1.f, -1.f, 1.f, 0.f,
            -1.f,  1.f, 0.f, 1.f,
             1.f,  1.f, 1.f, 1.f,
        };
        glGenBuffers(1, &m_vbo);
        glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    if (!m_dynamicVbo) {
        glGenBuffers(1, &m_dynamicVbo);
        glBindBuffer(GL_ARRAY_BUFFER, m_dynamicVbo);
        glBufferData(GL_ARRAY_BUFFER, 16 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }

    m_compositeUTex = glGetUniformLocation(m_compositeProg, "uTex");
    m_compositeUPrevTex = glGetUniformLocation(m_compositeProg, "uPrevTex");
    m_compositeUTexel = glGetUniformLocation(m_compositeProg, "uTexel");
    m_compositeUFlipY = glGetUniformLocation(m_compositeProg, "uFlipY");
    m_compositeUShortsMode = glGetUniformLocation(m_compositeProg, "uShortsMode");
    m_compositeUKeepAspect = glGetUniformLocation(m_compositeProg, "uKeepAspect");
    m_compositeUSrcAspect = glGetUniformLocation(m_compositeProg, "uSrcAspect");
    m_compositeUDstAspect = glGetUniformLocation(m_compositeProg, "uDstAspect");
    m_compositeUBrightness = glGetUniformLocation(m_compositeProg, "uBrightness");
    m_compositeUContrast = glGetUniformLocation(m_compositeProg, "uContrast");
    m_compositeUSaturation = glGetUniformLocation(m_compositeProg, "uSaturation");
    m_compositeUGamma = glGetUniformLocation(m_compositeProg, "uGamma");
    m_compositeUVignette = glGetUniformLocation(m_compositeProg, "uVignette");
    m_compositeUSharpen = glGetUniformLocation(m_compositeProg, "uSharpen");
    m_compositeUTransType = glGetUniformLocation(m_compositeProg, "uTransType");
    m_compositeUTransT = glGetUniformLocation(m_compositeProg, "uTransT");

    m_blendUPrevAccum = glGetUniformLocation(m_blendProg, "uPrevAccum");
    m_blendUCurrTex = glGetUniformLocation(m_blendProg, "uCurrTex");
    m_blendUWeight = glGetUniformLocation(m_blendProg, "uWeight");

    m_overlayUTex = glGetUniformLocation(m_overlayProg, "uTex");
    m_overlayUOpacity = glGetUniformLocation(m_overlayProg, "uOpacity");
    m_overlayUCircleMask = glGetUniformLocation(m_overlayProg, "uCircleMask");
    m_overlayUChromaKey = glGetUniformLocation(m_overlayProg, "uChromaKey");
    m_overlayUChromaColor = glGetUniformLocation(m_overlayProg, "uChromaColor");
    m_overlayUChromaTol = glGetUniformLocation(m_overlayProg, "uChromaTol");

    m_solidUColor = glGetUniformLocation(m_solidProg, "uColor");

    return m_vbo != 0 && m_dynamicVbo != 0;
}

bool ObsCapturePipeline::ensureTarget(GlTarget& t, int w, int h, bool withDepthStencil, bool copyOnly) {
    if (w <= 0 || h <= 0) return false;
    if (m_caps.maxTextureSize > 0 && (w > m_caps.maxTextureSize || h > m_caps.maxTextureSize)) {
        return false;
    }
    if (t.tex && t.w == w && t.h == h && t.copyOnly == copyOnly &&
        (copyOnly || (t.fbo && (!withDepthStencil || t.depthStencil)))) {
        return true;
    }
    dropTarget(t, true);

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    glGenTextures(1, &t.tex);
    if (!t.tex) return false;
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#if defined(GEODE_IS_ANDROID)
    GLenum const texFmt = (copyOnly && m_caps.isGles && m_caps.majorVersion < 3) ? GL_RGB : GL_RGBA;
#else
    GLenum const texFmt = GL_RGBA;
#endif
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(texFmt), w, h, 0, texFmt, GL_UNSIGNED_BYTE, nullptr);

    if (copyOnly) {
        t.w = w;
        t.h = h;
        t.copyOnly = true;
        return true;
    }

    glGenFramebuffers(1, &t.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);

    if (withDepthStencil) {
        glGenRenderbuffers(1, &t.depthStencil);
        glBindRenderbuffer(GL_RENDERBUFFER, t.depthStencil);
        if (m_caps.hasPackedDepthStencil) {
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
            if (!m_caps.isGles || m_caps.majorVersion >= 3) {
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t.depthStencil);
            } else {
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depthStencil);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t.depthStencil);
            }
        } else {
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depthStencil);
        }
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
    }

    bool const ok = (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));

    if (!ok) {
        dropTarget(t, true);
        return false;
    }
    t.w = w;
    t.h = h;
    t.copyOnly = false;
    return true;
}

void ObsCapturePipeline::dropTarget(GlTarget& t, bool deleteHandles) {
    if (deleteHandles) {
        if (t.depthStencil) glDeleteRenderbuffers(1, &t.depthStencil);
        if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
        if (t.tex) glDeleteTextures(1, &t.tex);
    }
    t = {};
}

bool ObsCapturePipeline::ensurePboRing(int w, int h) {
    if (!m_caps.hasPbo) return false;
    int const needed = w * h * 4;
    if (needed <= 0) return false;
    if (m_pboSize == needed && m_pbos[0] != 0) return true;

    dropPboRing(true);
    glGenBuffers(kPboCount, m_pbos.data());
    for (int i = 0; i < kPboCount; ++i) {
        if (!m_pbos[i]) {
            dropPboRing(true);
            return false;
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbos[i]);
        glBufferData(GL_PIXEL_PACK_BUFFER, needed, nullptr, GL_STREAM_READ);
        m_pboArmed[i] = false;
        m_pboTimestamps[i] = 0.0;
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    m_pboSize = needed;
    m_pboCursor = 0;
    m_pboTotalIssued = 0;
    return true;
}

void ObsCapturePipeline::dropPboRing(bool deleteHandles) {
    if (deleteHandles && m_pbos[0] != 0) {
        glDeleteBuffers(kPboCount, m_pbos.data());
    }
    m_pbos.fill(0);
    m_pboArmed.fill(false);
    m_pboTimestamps.fill(0.0);
    m_pboSize = 0;
    m_pboCursor = 0;
    m_pboTotalIssued = 0;
}

void ObsCapturePipeline::releaseGL(bool deleteHandles) {
    dropPboRing(deleteHandles);
    dropTarget(m_sceneTarget, deleteHandles);
    dropTarget(m_blendTarget, deleteHandles);
    dropTarget(m_blendScratch, deleteHandles);
    dropTarget(m_prevSceneTarget, deleteHandles);
    dropTarget(m_compositeTarget, deleteHandles);
    dropTarget(m_previewTarget, deleteHandles);
    dropTarget(m_displayHold, deleteHandles);
    m_previewTex = 0;
    m_previewW = 0;
    m_previewH = 0;
    m_hasBlendHistory = false;
    m_pendingTransitionCapture = false;
    m_transitionActive = false;

    if (deleteHandles) {
        if (m_vbo) glDeleteBuffers(1, &m_vbo);
        if (m_dynamicVbo) glDeleteBuffers(1, &m_dynamicVbo);
        if (m_compositeProg) glDeleteProgram(m_compositeProg);
        if (m_blendProg) glDeleteProgram(m_blendProg);
        if (m_overlayProg) glDeleteProgram(m_overlayProg);
        if (m_solidProg) glDeleteProgram(m_solidProg);
    }
    m_vbo = 0;
    m_dynamicVbo = 0;
    m_compositeProg = 0;
    m_blendProg = 0;
    m_overlayProg = 0;
    m_solidProg = 0;

    m_compositeUTex = m_compositeUPrevTex = -1;
    m_compositeUTexel = m_compositeUFlipY = -1;
    m_compositeUShortsMode = m_compositeUKeepAspect = -1;
    m_compositeUSrcAspect = m_compositeUDstAspect = -1;
    m_compositeUBrightness = m_compositeUContrast = -1;
    m_compositeUSaturation = m_compositeUGamma = -1;
    m_compositeUVignette = m_compositeUSharpen = -1;
    m_compositeUTransType = m_compositeUTransT = -1;
    m_blendUPrevAccum = m_blendUCurrTex = m_blendUWeight = -1;
    m_overlayUTex = m_overlayUOpacity = -1;
    m_overlayUCircleMask = m_overlayUChromaKey = -1;
    m_overlayUChromaColor = m_overlayUChromaTol = -1;
    m_solidUColor = -1;
    m_sortedSources.clear();

    m_imageCache.clear();
    m_textCache.clear();
    m_bufferPool.clear();
    m_bufferPoolBytes = 0;
    m_sessionClockInit = false;
    m_caps = GlCaps{};
}

std::shared_ptr<std::vector<uint8_t>> ObsCapturePipeline::acquireFrameBuffer(size_t bytes) {
    constexpr size_t kMaxFrameBufferBytes = 512ull * 1024ull * 1024ull;
    if (bytes == 0 || bytes > kMaxFrameBufferBytes) return nullptr;
    if (m_bufferPoolBytes != bytes) {
        m_bufferPool.clear();
        m_bufferPoolBytes = bytes;
    }
    for (auto& buf : m_bufferPool) {
        if (buf && buf.use_count() == 1) {
            return buf;
        }
    }
    try {
        auto fresh = std::make_shared<std::vector<uint8_t>>(bytes);
        if (m_bufferPool.size() < 8) {
            m_bufferPool.push_back(fresh);
        }
        return fresh;
    } catch (std::bad_alloc const&) {
        m_bufferPool.clear();
        return nullptr;
    }
}

bool ObsCapturePipeline::acquireSceneTexture(
    ObsConfig const& cfg,
    int vpX, int vpY, int vpW, int vpH,
    GLint defaultFbo,
    bool needCleanRender
) {
    if (vpW <= 0 || vpH <= 0) return false;

    // Handle deferred transition capture before overwriting m_sceneTarget.
    if (m_pendingTransitionCapture) {
        m_pendingTransitionCapture = false;
        if (m_sceneTarget.tex && ensureTarget(m_prevSceneTarget, m_sceneTarget.w, m_sceneTarget.h, false)) {
            glBindFramebuffer(GL_FRAMEBUFFER, m_prevSceneTarget.fbo);
            glViewport(0, 0, m_prevSceneTarget.w, m_prevSceneTarget.h);
            glDisable(GL_BLEND);
            glDisable(GL_SCISSOR_TEST);
            drawTexturedQuad(m_sceneTarget.tex, 0.f, 0.f, 1.f, 1.f, 1.f, 0.f, true, false, false, 0, 0.f);
            m_transitionType = m_pendingTransitionType;
            m_transitionDurSec = static_cast<double>(m_pendingTransitionMs) / 1000.0;
            m_transitionStartSec = std::chrono::duration<double>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            m_transitionActive = true;
        }
    }

    if (!needCleanRender) {
        if (!ensureTarget(m_sceneTarget, vpW, vpH, false, true)) return false;
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(defaultFbo));
        glBindTexture(GL_TEXTURE_2D, m_sceneTarget.tex);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vpX, vpY, vpW, vpH);
        return true;
    }

    // Fallback when one-pass UI exclusion did not run: snapshot backbuffer via glCopyTexSubImage2D,
    // redraw scene cleanly into m_sceneTarget, then restore player backbuffer using shader quad!
    if (!ensureTarget(m_sceneTarget, vpW, vpH, true)) return false;

    bool preservedDisplay = false;
    if (ensureTarget(m_displayHold, vpW, vpH, false, true)) {
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(defaultFbo));
        glBindTexture(GL_TEXTURE_2D, m_displayHold.tex);
        for (int errIter = 0; errIter < 16 && glGetError() != GL_NO_ERROR; ++errIter) {}
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vpX, vpY, vpW, vpH);
        preservedDisplay = (glGetError() == GL_NO_ERROR);
    }

    auto* director = CCDirector::get();
    CCNode* rootToRender = director ? paimon::getLivePlayLayer() : nullptr;
    if (!rootToRender && director) rootToRender = director->getRunningScene();
    if (!director || !rootToRender) {
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(defaultFbo));
        return false;
    }

    ScopedUiExclusion exclusionGuard(cfg.uiFilter, true);

    glBindFramebuffer(GL_FRAMEBUFFER, m_sceneTarget.fbo);
    glViewport(0, 0, vpW, vpH);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    struct VisitCtx { CCNode* node; };
    VisitCtx ctx{rootToRender};
    bool ok = sehVisit([](void* p) {
        static_cast<VisitCtx*>(p)->node->visit();
    }, &ctx);

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(defaultFbo));
    if (preservedDisplay) {
        glViewport(vpX, vpY, vpW, vpH);
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        drawTexturedQuad(m_displayHold.tex, 0.f, 0.f, 1.f, 1.f, 1.f, 0.f, true, false, false, 0, 0.f);
    }
    return ok;
}

void ObsCapturePipeline::updateFrameBlendIfEnabled(ObsConfig const& cfg) {
    float const blendAmt = cfg.video.frameBlendAmount;
    if (blendAmt <= 0.01f || !m_sceneTarget.tex) {
        m_hasBlendHistory = false;
        return;
    }

    int const w = m_sceneTarget.w;
    int const h = m_sceneTarget.h;
    if (!ensureTarget(m_blendTarget, w, h, false) || !ensureTarget(m_blendScratch, w, h, false)) {
        m_hasBlendHistory = false;
        return;
    }

    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);

    if (!m_hasBlendHistory) {
        glBindFramebuffer(GL_FRAMEBUFFER, m_blendTarget.fbo);
        glViewport(0, 0, w, h);
        drawTexturedQuad(m_sceneTarget.tex, 0.f, 0.f, 1.f, 1.f, 1.f, 0.f, true, false, false, 0, 0.f);
        m_hasBlendHistory = true;
        return;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, m_blendScratch.fbo);
    glViewport(0, 0, w, h);
    glUseProgram(m_blendProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_blendTarget.tex);
    glUniform1i(m_blendUPrevAccum, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_sceneTarget.tex);
    glUniform1i(m_blendUCurrTex, 1);
    glActiveTexture(GL_TEXTURE0);
    glUniform1f(m_blendUWeight, std::clamp(blendAmt, 0.f, 0.92f));

    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          reinterpret_cast<void const*>(2 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    std::swap(m_blendTarget, m_blendScratch);
}

GLuint ObsCapturePipeline::resolveImageAsset(std::string const& path) {
    if (path.empty()) return 0;
    auto& entry = m_imageCache[path];
    if (entry.attempted) return entry.glTex;
    entry.attempted = true;

    auto loaded = ImageLoadHelper::loadStaticImage(path, 12);
    if (loaded.success && loaded.texture) {
        entry.texture = loaded.texture;
        loaded.texture->release();
        entry.glTex = entry.texture ? entry.texture->getName() : 0;
        entry.w = static_cast<int>(loaded.texture->getPixelsWide());
        entry.h = static_cast<int>(loaded.texture->getPixelsHigh());
    }
    return entry.glTex;
}

GLuint ObsCapturePipeline::resolveTextHudTexture(
    std::string const& id,
    std::string const& formattedText,
    int& outW,
    int& outH
) {
    auto& entry = m_textCache[id];
    auto const now = std::chrono::steady_clock::now();
    if (entry.glTex) {
        if (entry.lastRenderedText == formattedText ||
            (now - entry.lastUpdateTp) < std::chrono::milliseconds(100)) {
            outW = entry.w;
            outH = entry.h;
            return entry.glTex;
        }
    }

    auto* lbl = CCLabelBMFont::create(formattedText.c_str(), "bigFont.fnt");
    if (!lbl) return entry.glTex;
    lbl->setScale(0.55f);
    auto sz = lbl->getScaledContentSize();
    float const sf = std::max(1.f, CCDirector::sharedDirector()->getContentScaleFactor());
    int const maxTex = std::max(512, m_caps.maxTextureSize);
    int const maxPtsW = std::max(64, static_cast<int>(std::floor(maxTex / sf)));
    int const maxPtsH = std::max(32, static_cast<int>(std::floor(maxTex / sf)));
    int rw = std::clamp(static_cast<int>(std::ceil(sz.width)) + 18, 64, std::min(1280, maxPtsW));
    int rh = std::clamp(static_cast<int>(std::ceil(sz.height)) + 12, 32, std::min(256, maxPtsH));

    if (!entry.rt || entry.w < rw || entry.h < rh) {
        entry.rt = CCRenderTexture::create(rw, rh);
        entry.w = rw;
        entry.h = rh;
    }
    if (!entry.rt) return 0;

    entry.rt->beginWithClear(0.f, 0.f, 0.f, 0.48f);
    lbl->setPosition({entry.w * 0.5f, entry.h * 0.5f});
    lbl->visit();
    entry.rt->end();

    entry.lastRenderedText = formattedText;
    entry.lastUpdateTp = now;
    if (auto* spr = entry.rt->getSprite(); spr && spr->getTexture()) {
        entry.glTex = spr->getTexture()->getName();
    }
    outW = entry.w;
    outH = entry.h;
    return entry.glTex;
}

void ObsCapturePipeline::drawTexturedQuad(
    GLuint tex,
    float xNorm, float yNorm, float wNorm, float hNorm,
    float opacity,
    float rotationDeg,
    bool flipY,
    bool circleMask,
    bool chromaKey,
    uint32_t chromaColorRgba,
    float chromaTolerance
) {
    if (!tex || !m_overlayProg || !m_dynamicVbo) return;

    float x0 = xNorm * 2.f - 1.f;
    float y0 = (1.f - yNorm - hNorm) * 2.f - 1.f;
    float x1 = (xNorm + wNorm) * 2.f - 1.f;
    float y1 = (1.f - yNorm) * 2.f - 1.f;

    float cx = 0.5f * (x0 + x1);
    float cy = 0.5f * (y0 + y1);
    float hx = 0.5f * (x1 - x0);
    float hy = 0.5f * (y1 - y0);

    float cosR = 1.f;
    float sinR = 0.f;
    if (std::abs(rotationDeg) > 0.1f) {
        float rad = rotationDeg * 0.0174532925f;
        cosR = std::cos(rad);
        sinR = std::sin(rad);
    }
    auto rotPt = [&](float lx, float ly) -> std::pair<float, float> {
        return {cx + lx * cosR - ly * sinR, cy + lx * sinR + ly * cosR};
    };

    auto [px0, py0] = rotPt(-hx, -hy);
    auto [px1, py1] = rotPt( hx, -hy);
    auto [px2, py2] = rotPt(-hx,  hy);
    auto [px3, py3] = rotPt( hx,  hy);

    float v0 = flipY ? 1.f : 0.f;
    float v1 = flipY ? 0.f : 1.f;
    float verts[16] = {
        px0, py0, 0.f, v0,
        px1, py1, 1.f, v0,
        px2, py2, 0.f, v1,
        px3, py3, 1.f, v1,
    };

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(m_overlayProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(m_overlayUTex, 0);
    glUniform1f(m_overlayUOpacity, opacity);
    glUniform1i(m_overlayUCircleMask, circleMask ? 1 : 0);
    glUniform1i(m_overlayUChromaKey, chromaKey ? 1 : 0);

    float cr = ((chromaColorRgba >> 24) & 0xFF) / 255.f;
    float cg = ((chromaColorRgba >> 16) & 0xFF) / 255.f;
    float cb = ((chromaColorRgba >> 8) & 0xFF) / 255.f;
    glUniform3f(m_overlayUChromaColor, cr, cg, cb);
    glUniform1f(m_overlayUChromaTol, chromaTolerance);

    glBindBuffer(GL_ARRAY_BUFFER, m_dynamicVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          reinterpret_cast<void const*>(2 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void ObsCapturePipeline::drawColoredRect(
    float xNorm, float yNorm, float wNorm, float hNorm,
    float r, float g, float b, float a
) {
    if (!m_solidProg || !m_dynamicVbo) return;
    float x0 = xNorm * 2.f - 1.f;
    float y0 = (1.f - yNorm - hNorm) * 2.f - 1.f;
    float x1 = (xNorm + wNorm) * 2.f - 1.f;
    float y1 = (1.f - yNorm) * 2.f - 1.f;
    float verts[8] = { x0, y0, x1, y0, x0, y1, x1, y1 };

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(m_solidProg);
    glUniform4f(m_solidUColor, r, g, b, a);
    glBindBuffer(GL_ARRAY_BUFFER, m_dynamicVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void ObsCapturePipeline::renderCompositorAndSources(
    ObsConfig const& cfg,
    ObsTelemetry const& telemetry,
    std::array<float, 32> const& spectrumBins,
    bool p1Pressed,
    bool p2Pressed,
    GLuint webcamTex,
    int webcamW,
    int webcamH,
    bool useBlendedScene,
    bool renderPreview
) {
    if (!ensureTarget(m_compositeTarget, m_outW, m_outH, false)) return;

    glBindFramebuffer(GL_FRAMEBUFFER, m_compositeTarget.fbo);
    GLint boundDraw = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &boundDraw);
    if (boundDraw != static_cast<GLint>(m_compositeTarget.fbo)) return;

    glViewport(0, 0, m_outW, m_outH);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);

    double const nowSec = std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    float transT = 1.f;
    if (m_transitionActive) {
        transT = static_cast<float>((nowSec - m_transitionStartSec) / std::max(0.01, m_transitionDurSec));
        if (transT >= 1.f) {
            transT = 1.f;
            m_transitionActive = false;
        }
    }

    GLuint const mainTex = (useBlendedScene && m_hasBlendHistory && m_blendTarget.tex)
        ? m_blendTarget.tex
        : m_sceneTarget.tex;

    glUseProgram(m_compositeProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mainTex);
    glUniform1i(m_compositeUTex, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_prevSceneTarget.tex ? m_prevSceneTarget.tex : mainTex);
    glUniform1i(m_compositeUPrevTex, 1);
    glActiveTexture(GL_TEXTURE0);

    glUniform2f(m_compositeUTexel,
                1.f / std::max(1, m_sceneTarget.w), 1.f / std::max(1, m_sceneTarget.h));
    glUniform1i(m_compositeUFlipY, 1);
    glUniform1i(m_compositeUShortsMode, cfg.video.verticalShortsMode ? 1 : 0);
    glUniform1i(m_compositeUKeepAspect, cfg.video.keepAspectRatio ? 1 : 0);
    glUniform1f(m_compositeUSrcAspect,
                static_cast<float>(m_sceneTarget.w) / std::max(1, m_sceneTarget.h));
    glUniform1f(m_compositeUDstAspect,
                static_cast<float>(m_outW) / std::max(1, m_outH));
    glUniform1f(m_compositeUBrightness, cfg.video.brightness);
    glUniform1f(m_compositeUContrast, cfg.video.contrast);
    glUniform1f(m_compositeUSaturation, cfg.video.saturation);
    glUniform1f(m_compositeUGamma, cfg.video.gamma);
    glUniform1f(m_compositeUVignette, cfg.video.vignette);
    glUniform1f(m_compositeUSharpen, cfg.video.sharpen);
    glUniform1i(m_compositeUTransType,
                m_transitionActive ? static_cast<int>(m_transitionType) : 0);
    glUniform1f(m_compositeUTransT, transT);

    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          reinterpret_cast<void const*>(2 * sizeof(float)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    // Composite active OBS Scene Sources in Z-order
    if (auto const* scene = cfg.scenes.findScene(cfg.scenes.activeSceneId)) {
        m_sortedSources.clear();
        m_sortedSources.reserve(std::max(m_sortedSources.capacity(), scene->sources.size()));
        for (auto const& src : scene->sources) {
            if (src.visible && src.type != ObsSourceType::GameCapture) {
                m_sortedSources.push_back(&src);
            }
        }
        std::stable_sort(m_sortedSources.begin(), m_sortedSources.end(),
                         [](ObsSource const* a, ObsSource const* b) { return a->zOrder < b->zOrder; });

        for (auto const* src : m_sortedSources) {
            switch (src->type) {
                case ObsSourceType::ColorBackdrop: {
                    float r = ((src->colorRgba >> 24) & 0xFF) / 255.f;
                    float g = ((src->colorRgba >> 16) & 0xFF) / 255.f;
                    float b = ((src->colorRgba >> 8) & 0xFF) / 255.f;
                    float a = ((src->colorRgba) & 0xFF) / 255.f * src->opacity;
                    drawColoredRect(src->x, src->y, src->width, src->height, r, g, b, a);
                    break;
                }
                case ObsSourceType::ImageOverlay: {
                    GLuint tex = resolveImageAsset(src->assetPath);
                    if (tex) {
                        drawTexturedQuad(tex, src->x, src->y, src->width, src->height,
                                         src->opacity, src->rotation, true, src->circleMask,
                                         src->chromaKey, src->chromaColorRgba, src->chromaTolerance);
                    }
                    break;
                }
                case ObsSourceType::Webcam: {
                    if (webcamTex && webcamW > 0 && webcamH > 0) {
                        drawTexturedQuad(webcamTex, src->x, src->y, src->width, src->height,
                                         src->opacity, src->rotation, true, src->circleMask,
                                         src->chromaKey, src->chromaColorRgba, src->chromaTolerance);
                    }
                    break;
                }
                case ObsSourceType::TextHud: {
                    int tw = 0, th = 0;
                    std::string formatted = formatHudTemplate(src->textTemplate, telemetry);
                    GLuint tex = resolveTextHudTexture(src->id, formatted, tw, th);
                    glBindFramebuffer(GL_FRAMEBUFFER, m_compositeTarget.fbo);
                    glViewport(0, 0, m_outW, m_outH);
                    glDisable(GL_SCISSOR_TEST);
                    if (tex) {
                        drawTexturedQuad(tex, src->x, src->y, src->width, src->height,
                                         src->opacity, src->rotation, false, false, false, 0, 0.f);
                    }
                    break;
                }
                case ObsSourceType::InputDisplay: {
                    drawColoredRect(src->x, src->y, src->width, src->height, 0.05f, 0.06f, 0.09f, 0.65f * src->opacity);
                    float pad = src->width * 0.06f;
                    float boxW = (src->width - pad * 3.f) * 0.5f;
                    float boxH = src->height - pad * 2.f;
                    drawColoredRect(src->x + pad, src->y + pad, boxW, boxH,
                                    p1Pressed ? 0.2f : 0.25f, p1Pressed ? 0.9f : 0.27f, p1Pressed ? 1.0f : 0.32f,
                                    (p1Pressed ? 0.95f : 0.65f) * src->opacity);
                    drawColoredRect(src->x + pad * 2.f + boxW, src->y + pad, boxW, boxH,
                                    p2Pressed ? 1.0f : 0.25f, p2Pressed ? 0.55f : 0.27f, p2Pressed ? 0.2f : 0.32f,
                                    (p2Pressed ? 0.95f : 0.65f) * src->opacity);
                    break;
                }
                case ObsSourceType::AudioVisualizer: {
                    drawColoredRect(src->x, src->y, src->width, src->height, 0.04f, 0.05f, 0.08f, 0.45f * src->opacity);
                    constexpr int kBars = 24;
                    float gap = src->width / static_cast<float>(kBars * 4);
                    float barW = (src->width - gap * (kBars + 1)) / static_cast<float>(kBars);
                    for (int b = 0; b < kBars; ++b) {
                        float mag = std::clamp(spectrumBins[static_cast<size_t>(b)], 0.05f, 1.0f);
                        float bh = src->height * 0.85f * mag;
                        float bx = src->x + gap + b * (barW + gap);
                        float by = src->y + src->height - bh - src->height * 0.05f;
                        float t = static_cast<float>(b) / static_cast<float>(kBars - 1);
                        drawColoredRect(bx, by, barW, bh,
                                        0.2f + 0.7f * t, 0.85f - 0.35f * t, 1.0f, 0.9f * src->opacity);
                    }
                    break;
                }
                case ObsSourceType::GameCapture:
                    break;
            }
        }
    }

    // Update lightweight GPU preview texture (upright for UI on all GL/GLES drivers!)
    if (!renderPreview) return;
    int const pw = cfg.video.verticalShortsMode ? 180 : 320;
    int const ph = cfg.video.verticalShortsMode ? 320 : 180;
    if (ensureTarget(m_previewTarget, pw, ph, false)) {
        m_previewTex = m_previewTarget.tex;
        m_previewW = pw;
        m_previewH = ph;
        glBindFramebuffer(GL_FRAMEBUFFER, m_previewTarget.fbo);
        glViewport(0, 0, pw, ph);
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        drawTexturedQuad(m_compositeTarget.tex, 0.f, 0.f, 1.f, 1.f, 1.f, 0.f, true, false, false, 0, 0.f);
    }
}

std::shared_ptr<std::vector<uint8_t>> ObsCapturePipeline::readbackSync(int w, int h) {
    if (w <= 0 || h <= 0) return nullptr;
    constexpr uint64_t kMaxPixels = (512ull * 1024ull * 1024ull) / 4ull;
    if (static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > kMaxPixels) return nullptr;
    size_t const bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
    if (bytes == 0) return nullptr;
    auto buf = acquireFrameBuffer(bytes);
    if (!buf) return nullptr;
    glBindFramebuffer(GL_FRAMEBUFFER, m_compositeTarget.fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf->data());
    return buf;
}

void ObsCapturePipeline::pumpPboReadback(
    int w, int h,
    double timestampSec,
    FrameReadyCallback const& onFrameReady
) {
    if (!m_caps.hasPbo || !ensurePboRing(w, h)) {
        // Direct synchronous readback fallback (GLES2 / no PBO support)
        if (onFrameReady) {
            if (auto buf = readbackSync(w, h)) {
                CapturedFrame frame;
                frame.rgba = std::move(buf);
                frame.width = w;
                frame.height = h;
                frame.timestampSec = timestampSec;
                onFrameReady(std::move(frame));
            }
        }
        return;
    }

    int const writeIdx = m_pboCursor;
    int const readIdx = (m_pboCursor + 1) % kPboCount;

    if (m_pboTotalIssued >= kPboCount - 1 && m_pboArmed[readIdx]) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbos[readIdx]);
        void const* mapped = nullptr;
        if (m_caps.hasMapBufferRange && pObsMapBufferRange) {
            mapped = pObsMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, m_pboSize, GL_MAP_READ_BIT);
        } else if (m_caps.hasMapBuffer && pObsMapBuffer) {
            mapped = pObsMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
        }
        if (mapped) {
            std::shared_ptr<std::vector<uint8_t>> buf;
            if (m_pboSize > 0) {
                buf = acquireFrameBuffer(static_cast<size_t>(m_pboSize));
                if (buf) {
                    std::memcpy(buf->data(), mapped, static_cast<size_t>(m_pboSize));
                }
            }
            if (pObsUnmapBuffer) pObsUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            m_pboArmed[readIdx] = false;

            if (buf && onFrameReady) {
                CapturedFrame frame;
                frame.rgba = std::move(buf);
                frame.width = w;
                frame.height = h;
                frame.timestampSec = m_pboTimestamps[readIdx];
                onFrameReady(std::move(frame));
            }
        } else {
            m_pboArmed[readIdx] = false;
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, m_compositeTarget.fbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbos[writeIdx]);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

    m_pboArmed[writeIdx] = true;
    m_pboTimestamps[writeIdx] = timestampSec;
    m_pboCursor = (m_pboCursor + 1) % kPboCount;
    ++m_pboTotalIssued;
}

void ObsCapturePipeline::captureFrameIfDue(
    ObsConfig const& cfg,
    ObsTelemetry const& telemetry,
    std::array<float, 32> const& spectrumBins,
    bool p1Pressed,
    bool p2Pressed,
    GLuint webcamTex,
    int webcamW,
    int webcamH,
    bool backbufferAlreadyClean,
    bool renderPreview,
    FrameReadyCallback const& onFrameReady
) {
    void const* tok = currentGlContextToken();
    if (tok != m_contextToken) {
        if (m_contextToken) releaseGL(false);
        m_contextToken = tok;
        m_broken = false;
    }
    if (m_broken) return;

    if (!m_caps.probed) probeGlCaps();
    configure(cfg);

    auto const nowTp = std::chrono::steady_clock::now();
    if (!m_sessionClockInit) {
        m_sessionStart = nowTp;
        m_nextCaptureDueSec = 0.0;
        m_sessionClockInit = true;
    }
    double const elapsedSec = std::chrono::duration<double>(nowTp - m_sessionStart).count();
    double const framePeriod = 1.0 / static_cast<double>(std::max(15, m_targetFps));
    bool const isDue = (elapsedSec + 0.0005 >= m_nextCaptureDueSec);
    bool const needFrameBlend = (cfg.video.frameBlendAmount > 0.01f);

    if (!isDue && !needFrameBlend) {
        return;
    }

    auto* glView = CCEGLView::sharedOpenGLView();
    if (!glView) return;
    auto frameSz = glView->getFrameSize();
    int vpW = static_cast<int>(frameSz.width);
    int vpH = static_cast<int>(frameSz.height);
    if (vpW <= 0 || vpH <= 0) return;

    auto const t0 = std::chrono::steady_clock::now();
    SavedGlState glState;
    glState.capture(m_caps.hasPbo, (!m_caps.isGles || m_caps.majorVersion >= 3));

    if (!ensurePrograms()) {
        m_broken = true;
        glState.restore();
        return;
    }

    bool const needClean = !backbufferAlreadyClean && needsCleanSceneRender(cfg.uiFilter);
    if (acquireSceneTexture(cfg, 0, 0, vpW, vpH, glState.prevFbo, needClean)) {
        if (needFrameBlend) {
            updateFrameBlendIfEnabled(cfg);
        }
        if (isDue) {
            m_nextCaptureDueSec += framePeriod;
            if (elapsedSec - m_nextCaptureDueSec > framePeriod * 3.0) {
                m_nextCaptureDueSec = elapsedSec + framePeriod;
            }
            renderCompositorAndSources(
                cfg, telemetry, spectrumBins, p1Pressed, p2Pressed,
                webcamTex, webcamW, webcamH, needFrameBlend, renderPreview
            );
            pumpPboReadback(m_outW, m_outH, elapsedSec, onFrameReady);
        }
    }

    glState.restore();

    if (isDue) {
        float const ms = std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        float prev = m_lastCaptureMs.load(std::memory_order_relaxed);
        m_lastCaptureMs.store(prev <= 0.f ? ms : (prev * 0.85f + ms * 0.15f), std::memory_order_relaxed);
    }
}

void ObsCapturePipeline::updateIdlePreview(
    ObsConfig const& cfg,
    ObsTelemetry const& telemetry,
    std::array<float, 32> const& spectrumBins,
    bool p1Pressed,
    bool p2Pressed,
    GLuint webcamTex,
    int webcamW,
    int webcamH
) {
    void const* tok = currentGlContextToken();
    if (tok != m_contextToken) {
        if (m_contextToken) releaseGL(false);
        m_contextToken = tok;
        m_broken = false;
    }
    if (m_broken) return;

    if (!m_caps.probed) probeGlCaps();
    configure(cfg);
    auto* glView = CCEGLView::sharedOpenGLView();
    if (!glView) return;
    auto frameSz = glView->getFrameSize();
    int vpW = static_cast<int>(frameSz.width);
    int vpH = static_cast<int>(frameSz.height);
    if (vpW <= 0 || vpH <= 0) return;

    SavedGlState glState;
    glState.capture(m_caps.hasPbo, (!m_caps.isGles || m_caps.majorVersion >= 3));
    if (!ensurePrograms()) {
        m_broken = true;
        glState.restore();
        return;
    }

    if (acquireSceneTexture(cfg, 0, 0, vpW, vpH, glState.prevFbo, false)) {
        renderCompositorAndSources(
            cfg, telemetry, spectrumBins, p1Pressed, p2Pressed,
            webcamTex, webcamW, webcamH, false, true
        );
    }
    glState.restore();
}

CapturedFrame ObsCapturePipeline::captureSingleSnapshot(
    ObsConfig const& cfg,
    ObsTelemetry const& telemetry,
    std::array<float, 32> const& spectrumBins,
    bool p1Pressed,
    bool p2Pressed,
    GLuint webcamTex,
    int webcamW,
    int webcamH,
    bool backbufferAlreadyClean,
    bool renderPreview
) {
    CapturedFrame out;
    void const* tok = currentGlContextToken();
    if (tok != m_contextToken) {
        if (m_contextToken) releaseGL(false);
        m_contextToken = tok;
        m_broken = false;
    }
    if (m_broken) return out;

    if (!m_caps.probed) probeGlCaps();
    configure(cfg);
    auto* glView = CCEGLView::sharedOpenGLView();
    if (!glView) return out;
    auto frameSz = glView->getFrameSize();
    int vpW = static_cast<int>(frameSz.width);
    int vpH = static_cast<int>(frameSz.height);
    if (vpW <= 0 || vpH <= 0) return out;

    SavedGlState glState;
    glState.capture(m_caps.hasPbo, (!m_caps.isGles || m_caps.majorVersion >= 3));
    if (!ensurePrograms()) {
        m_broken = true;
        glState.restore();
        return out;
    }

    bool const needClean = !backbufferAlreadyClean && needsCleanSceneRender(cfg.uiFilter);
    if (acquireSceneTexture(cfg, 0, 0, vpW, vpH, glState.prevFbo, needClean)) {
        renderCompositorAndSources(
            cfg, telemetry, spectrumBins, p1Pressed, p2Pressed,
            webcamTex, webcamW, webcamH, false, renderPreview
        );
        out.rgba = readbackSync(m_outW, m_outH);
        if (out.rgba) {
            out.width = m_outW;
            out.height = m_outH;
        }
    }
    glState.restore();
    return out;
}

} // namespace paimon::obs
