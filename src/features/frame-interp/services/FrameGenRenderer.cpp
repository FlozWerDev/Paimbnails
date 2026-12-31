#include "FrameGenRenderer.hpp"

#include "FrameInterpolator.hpp"
#include "../../engine-optimizer/EngineOptimizer.hpp"
#include "../../engine-optimizer/GPUEngineBridge.hpp"
#include "../../capture/services/FramebufferCapture.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/GLSLLoader.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/cocos/CCDirector.h>
#include <Geode/cocos/layers_scenes_transitions_nodes/CCTransition.h>
#include <Geode/ui/OverlayManager.hpp>
#include <fmt/format.h>

#if defined(GEODE_IS_ANDROID)
#include <EGL/egl.h>
#endif

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

#ifndef GL_RGBA16F
    #define GL_RGBA16F 0x881A
#endif
#ifndef GL_HALF_FLOAT
    #define GL_HALF_FLOAT 0x140B
#endif
#ifndef GL_HALF_FLOAT_OES
    #define GL_HALF_FLOAT_OES 0x8D61
#endif
#ifndef GL_VERTEX_ARRAY_BINDING
    #define GL_VERTEX_ARRAY_BINDING 0x85B5
#endif
#ifndef GL_READ_FRAMEBUFFER
    #define GL_READ_FRAMEBUFFER 0x8CA8
    #define GL_DRAW_FRAMEBUFFER 0x8CA9
    #define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif

using namespace cocos2d;
using namespace geode::prelude;

namespace paimon::frameinterp {

namespace {

constexpr unsigned kIdleReleaseFrames = 240;
constexpr double kMaxCycleMs = 200.0;

constexpr GLfloat kQuad[] = {
    -1.f,  1.f,  0.f, 1.f,
    -1.f, -1.f,  0.f, 0.f,
     1.f, -1.f,  1.f, 0.f,

    -1.f,  1.f,  0.f, 1.f,
     1.f, -1.f,  1.f, 0.f,
     1.f,  1.f,  1.f, 1.f,
};

int contextMajorVersion() {
    return paimon::engineopt::GPUEngineBridge::get().cachedContextMajorVersion();
}

void bindTexture(GLuint unit, GLuint texture) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
}

class FrameState {
    struct Attribute {
        GLint enabled = 0, size = 4, type = GL_FLOAT, normalized = GL_FALSE;
        GLint stride = 0, buffer = 0;
        void* pointer = nullptr;
    };

    static constexpr GLenum kCaps[] = {
        GL_BLEND, GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE
    };
    static constexpr GLuint kSavedTextureUnits = 3; // fi_* shaders only bind units 0..2
    GLint m_program = 0, m_arrayBuffer = 0, m_activeTexture = GL_TEXTURE0;
    GLint m_textures[kSavedTextureUnits] = {};
    GLboolean m_caps[5] = {}, m_colorMask[4] = {};
    Attribute m_posAttrib{};
    Attribute m_texAttrib{};
    GLint m_colorAttribEnabled = 0;
    bool m_separateFramebuffers = false;
    bool m_usedVao = false;
    GLint m_readFbo = 0;
#if CC_TEXTURE_ATLAS_USE_VAO
    GLint m_vao = 0;
#endif

    static void saveAttrib(GLuint idx, Attribute& a) {
        glGetVertexAttribiv(idx, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a.enabled);
        glGetVertexAttribiv(idx, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a.size);
        glGetVertexAttribiv(idx, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a.type);
        glGetVertexAttribiv(idx, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &a.normalized);
        glGetVertexAttribiv(idx, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a.stride);
        glGetVertexAttribiv(idx, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a.buffer);
        glGetVertexAttribPointerv(idx, GL_VERTEX_ATTRIB_ARRAY_POINTER, &a.pointer);
    }

    static void restoreAttrib(GLuint idx, Attribute const& a) {
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(a.buffer));
        glVertexAttribPointer(idx, a.size, static_cast<GLenum>(a.type),
                              static_cast<GLboolean>(a.normalized), a.stride, a.pointer);
        if (a.enabled) glEnableVertexAttribArray(idx);
        else glDisableVertexAttribArray(idx);
    }

public:
    GLint fbo = 0;
    GLint viewport[4] = {};

    bool usedVao() const { return m_usedVao; }

    explicit FrameState(bool saveReadFbo = true, GLuint activeVao = 0) {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
        glGetIntegerv(GL_VIEWPORT, viewport);
        m_separateFramebuffers = saveReadFbo && contextMajorVersion() >= 3;
        if (m_separateFramebuffers) glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &m_readFbo);
        glGetIntegerv(GL_CURRENT_PROGRAM, &m_program);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &m_arrayBuffer);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &m_activeTexture);
        glGetBooleanv(GL_COLOR_WRITEMASK, m_colorMask);
        for (GLuint i = 0; i < kSavedTextureUnits; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_textures[i]);
        }
        for (int i = 0; i < 5; ++i) {
            m_caps[i] = glIsEnabled(kCaps[i]);
            glDisable(kCaps[i]);
        }
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
#if CC_TEXTURE_ATLAS_USE_VAO
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &m_vao);
        if (activeVao != 0) {
            m_usedVao = true;
            glBindVertexArray(activeVao);
        } else {
            glBindVertexArray(0);
        }
#else
        (void)activeVao;
#endif
        if (!m_usedVao) {
            saveAttrib(kCCVertexAttrib_Position, m_posAttrib);
            saveAttrib(kCCVertexAttrib_TexCoords, m_texAttrib);
            glGetVertexAttribiv(kCCVertexAttrib_Color, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &m_colorAttribEnabled);
        }
    }

    ~FrameState() {
        if (!m_usedVao) {
            restoreAttrib(kCCVertexAttrib_Position, m_posAttrib);
            restoreAttrib(kCCVertexAttrib_TexCoords, m_texAttrib);
            if (m_colorAttribEnabled) glEnableVertexAttribArray(kCCVertexAttrib_Color);
            else glDisableVertexAttribArray(kCCVertexAttrib_Color);
        }
#if CC_TEXTURE_ATLAS_USE_VAO
        glBindVertexArray(static_cast<GLuint>(m_vao));
#endif
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(m_arrayBuffer));
        glUseProgram(static_cast<GLuint>(m_program));
        for (GLuint i = 0; i < kSavedTextureUnits; ++i) bindTexture(i, static_cast<GLuint>(m_textures[i]));
        glActiveTexture(static_cast<GLenum>(m_activeTexture));
        if (m_separateFramebuffers) {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(fbo));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(m_readFbo));
        } else {
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(fbo));
        }
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glColorMask(m_colorMask[0], m_colorMask[1], m_colorMask[2], m_colorMask[3]);
        for (int i = 0; i < 5; ++i) {
            if (m_caps[i]) glEnable(kCaps[i]);
            else glDisable(kCaps[i]);
        }
    }
};

GLuint compilePart(GLenum type, std::string const& src) {
    GLuint id = glCreateShader(type);
    if (!id) return 0;

    char const* ptr = src.c_str();
    glShaderSource(id, 1, &ptr, nullptr);
    glCompileShader(id);

    GLint ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char infoLog[1024] = {};
        glGetShaderInfoLog(id, sizeof(infoLog) - 1, nullptr, infoLog);
        log::warn("[PaimonFrameGen] fallo al compilar {}: {}",
                  type == GL_VERTEX_SHADER ? "vertex" : "fragment", infoLog);
        glDeleteShader(id);
        return 0;
    }
    return id;
}

GLuint linkProgram(char const* tag, std::string const& vert, std::string const& frag) {
    GLuint vs = compilePart(GL_VERTEX_SHADER, vert);
    if (!vs) return 0;
    GLuint fs = compilePart(GL_FRAGMENT_SHADER, frag);
    if (!fs) {
        glDeleteShader(vs);
        return 0;
    }

    GLuint prog = glCreateProgram();
    if (!prog) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        return 0;
    }
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, kCCVertexAttrib_Position, "aPosition");
    glBindAttribLocation(prog, kCCVertexAttrib_TexCoords, "aTexCoord");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char infoLog[1024] = {};
        glGetProgramInfoLog(prog, sizeof(infoLog) - 1, nullptr, infoLog);
        log::warn("[PaimonFrameGen] fallo al enlazar {}: {}", tag, infoLog);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

void bindSampler(GLuint prog, char const* name, int unit) {
    GLint loc = glGetUniformLocation(prog, name);
    if (loc != -1) glUniform1i(loc, unit);
}

bool probeHdrTargets(GLint& format, GLenum& type) {
    format = GL_RGBA16F;
    type = GL_HALF_FLOAT;
#if defined(GEODE_IS_MOBILE)
    if (contextMajorVersion() < 3) {
        auto const* raw = reinterpret_cast<char const*>(glGetString(GL_EXTENSIONS));
        std::string_view const extensions = raw ? raw : "";
        if (extensions.find("GL_OES_texture_half_float") == std::string_view::npos
            || extensions.find("GL_OES_texture_half_float_linear") == std::string_view::npos) {
            return false;
        }
        format = GL_RGBA;
        type = GL_HALF_FLOAT_OES;
    }
#endif
    GLuint tex = 0;
    GLuint fbo = 0;
    glGenTextures(1, &tex);
    bindTexture(0, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, format, 4, 4, 0, GL_RGBA, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    bool const ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE
                 && glGetError() == GL_NO_ERROR;

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    bindTexture(0, 0);
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {}
    return ok;
}

void basePyramidDims(int srcW, int srcH, Quality q, int& outW, int& outH) {
    float divisor = 3.f;
    int maxLongEdge = 960;
#if defined(GEODE_IS_MOBILE)
    switch (q) {
        case Quality::Performance: divisor = 4.f; maxLongEdge = 360; break;
        case Quality::Balanced:    divisor = 3.f; maxLongEdge = 480; break;
        case Quality::Ultra:       divisor = 2.f; maxLongEdge = 640; break;
    }
#else
    switch (q) {
        case Quality::Performance: divisor = 4.f; maxLongEdge = 640; break;
        case Quality::Balanced:    divisor = 3.f; maxLongEdge = 960; break;
        case Quality::Ultra:       divisor = 2.f; maxLongEdge = 1280; break;
    }
#endif
    float const scale = std::min(1.f / divisor,
                                 static_cast<float>(maxLongEdge) / static_cast<float>(std::max(1, std::max(srcW, srcH))));
    outW = std::max(16, static_cast<int>(std::lround(srcW * scale)));
    outH = std::max(16, static_cast<int>(std::lround(srcH * scale)));
}

} // namespace

FrameGenRenderer& FrameGenRenderer::get() {
    // Heap-leaked so no destructor runs after GL/Cocos/WeakRefPool teardown.
    static auto* instance = new FrameGenRenderer();
    return *instance;
}

bool FrameGenRenderer::shouldGenerate(CCDirector* director) const {
    if (m_broken || paimon::isRuntimeShuttingDown() || !director) return false;
    auto const& cfg = FrameInterpolator::get().config();
    if (!cfg.enabled) return false;
    if (static_cast<GenMode>(cfg.genMode) == GenMode::Off) return false;
    if (director->isPaused() || director->getNextScene() != nullptr) return false;

    auto* scene = director->getRunningScene();
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene) != nullptr) return false;

    auto* play = paimon::getLivePlayLayer();
    if (play) {
        if (play->m_isPaused) return false;
        return cfg.inGameplay;
    }

    auto* game = GJBaseGameLayer::get();
    if (game && game->isRunning()) {
        return cfg.inEditor;
    }

    return cfg.inMenus;
}

int FrameGenRenderer::computeTargetMultiplier(FrameInterpConfig const& cfg) const {
    auto const mode = static_cast<GenMode>(cfg.genMode);
    if (mode == GenMode::Off) return 1;
    if (mode == GenMode::Fixed) {
        return std::clamp(cfg.multiplier, kMinMultiplier, kMaxMultiplier);
    }

    // Adaptive mode: choose 1..20 to approach cfg.targetFps.
    float const baseFps = m_realFps > 5.f ? m_realFps : 60.f;
    int desired = static_cast<int>(std::lround(static_cast<double>(cfg.targetFps) / static_cast<double>(baseFps)));
    desired = std::clamp(desired, kMinMultiplier, kMaxMultiplier);

    if (m_vsyncCapped && m_lastSynthSwapMs > 5.f) {
        float const maxBudgetMs = std::max(m_realFrameMs * 2.f, 33.3f);
        int const maxAllowed = std::max(1, static_cast<int>(maxBudgetMs / m_lastSynthSwapMs));
        desired = std::min(desired, maxAllowed);
    }
    return desired;
}

bool FrameGenRenderer::ensurePrograms() {
    if (m_pyrProg.id && glIsProgram(m_pyrProg.id) == GL_TRUE) return true;

    auto vert = paimon::shaders::readShaderFile("fi_fullscreen.vert");
    auto common = paimon::shaders::readShaderFile("fi_common.glsl");
    auto pyrSrc = paimon::shaders::readShaderFile("fi_pyramid.glsl");
    auto flowSrc = paimon::shaders::readShaderFile("fi_flow.glsl");
    auto synthSrc = paimon::shaders::readShaderFile("fi_synthesize.glsl");

    if (vert.empty() || common.empty() || pyrSrc.empty() || flowSrc.empty() || synthSrc.empty()) {
        log::warn("[PaimonFrameGen] faltan shaders fi_*.glsl en resources/shaders");
        return false;
    }

    GLuint pyr = linkProgram("fi_pyramid", vert, common + pyrSrc);
    GLuint flow = linkProgram("fi_flow", vert, common + flowSrc);
    GLuint synth = linkProgram("fi_synthesize", vert, common + synthSrc);
    if (!pyr || !flow || !synth) {
        if (pyr) glDeleteProgram(pyr);
        if (flow) glDeleteProgram(flow);
        if (synth) glDeleteProgram(synth);
        return false;
    }

    m_pyrProg = PyramidProgram{};
    m_pyrProg.id    = pyr;
    m_pyrProg.texel = glGetUniformLocation(pyr, "u_texel");
    m_pyrProg.mode  = glGetUniformLocation(pyr, "u_mode");
    glUseProgram(pyr);
    bindSampler(pyr, "u_src", 0);

    m_flowProg = FlowProgram{};
    m_flowProg.id         = flow;
    m_flowProg.texel      = glGetUniformLocation(flow, "u_texel");
    m_flowProg.searchStep = glGetUniformLocation(flow, "u_searchStep");
    m_flowProg.hasPrior   = glGetUniformLocation(flow, "u_hasPrior");
    m_flowProg.hasCam     = glGetUniformLocation(flow, "u_hasCam");
    m_flowProg.useHdr     = glGetUniformLocation(flow, "u_useHdr");
    m_flowProg.passMode   = glGetUniformLocation(flow, "u_passMode");
    m_flowProg.camFwdRow0 = glGetUniformLocation(flow, "u_camFwdRow0");
    m_flowProg.camFwdRow1 = glGetUniformLocation(flow, "u_camFwdRow1");
    m_flowProg.camBwdRow0 = glGetUniformLocation(flow, "u_camBwdRow0");
    m_flowProg.camBwdRow1 = glGetUniformLocation(flow, "u_camBwdRow1");
    glUseProgram(flow);
    bindSampler(flow, "u_pyrPrev", 0);
    bindSampler(flow, "u_pyrCurr", 1);
    bindSampler(flow, "u_priorFlow", 2);

    m_synthProg = SynthProgram{};
    m_synthProg.id         = synth;
    m_synthProg.texel      = glGetUniformLocation(synth, "u_texel");
    m_synthProg.t          = glGetUniformLocation(synth, "u_t");
    m_synthProg.useHdr     = glGetUniformLocation(synth, "u_useHdr");
    m_synthProg.hudProtect = glGetUniformLocation(synth, "u_hudProtect");
    m_synthProg.sharpness  = glGetUniformLocation(synth, "u_sharpness");
    glUseProgram(synth);
    bindSampler(synth, "u_prevFrame", 0);
    bindSampler(synth, "u_currFrame", 1);
    bindSampler(synth, "u_flow", 2);

    if (!m_vbo) {
        glGenBuffers(1, &m_vbo);
        if (!m_vbo) return false;
        glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }

#if CC_TEXTURE_ATLAS_USE_VAO
    if (!m_vao) {
        glGenVertexArrays(1, &m_vao);
        if (m_vao) {
            glBindVertexArray(m_vao);
            glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
            glEnableVertexAttribArray(kCCVertexAttrib_Position);
            glDisableVertexAttribArray(kCCVertexAttrib_Color);
            glEnableVertexAttribArray(kCCVertexAttrib_TexCoords);
            glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE,
                                  4 * sizeof(GLfloat), reinterpret_cast<void*>(0));
            glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE,
                                  4 * sizeof(GLfloat), reinterpret_cast<void*>(2 * sizeof(GLfloat)));
            glBindVertexArray(0);
            glBindBuffer(GL_ARRAY_BUFFER, 0);
        }
    }
#endif

    GLint fmt = GL_RGBA16F;
    GLenum type = GL_HALF_FLOAT;
    m_useHdr = probeHdrTargets(fmt, type);
    log::info("[PaimonFrameGen] shaders listos (flow HDR={})", m_useHdr);
    return true;
}

bool FrameGenRenderer::makeTarget(Target& t, int w, int h, bool hdrFlow) {
    dropTarget(t, true);

    GLint internalFmt = GL_RGBA;
    GLenum type = GL_UNSIGNED_BYTE;
    if (hdrFlow && m_useHdr) {
        internalFmt = GL_RGBA16F;
        type = GL_HALF_FLOAT;
#if defined(GEODE_IS_MOBILE)
        if (contextMajorVersion() < 3) {
            internalFmt = GL_RGBA;
            type = GL_HALF_FLOAT_OES;
        }
#endif
    }

    glGenTextures(1, &t.tex);
    if (!t.tex) return false;
    bindTexture(0, t.tex);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFmt, w, h, 0, GL_RGBA, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &t.fbo);
    if (!t.fbo) {
        dropTarget(t, true);
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        dropTarget(t, true);
        return false;
    }

    t.w = w;
    t.h = h;
    return true;
}

void FrameGenRenderer::dropTarget(Target& t, bool deleteHandles) {
    if (deleteHandles) {
        if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
        if (t.tex) glDeleteTextures(1, &t.tex);
    }
    t = Target{};
}

bool FrameGenRenderer::ensureTargets(int srcW, int srcH, Quality quality) {
    if (m_targetsReady && m_srcW == srcW && m_srcH == srcH && m_targetQuality == quality) {
        return true;
    }

    releaseTargets(true);

    for (int i = 0; i < 2; ++i) {
        glGenTextures(1, &m_frameTex[i]);
        if (!m_frameTex[i]) return false;
        bindTexture(0, m_frameTex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, srcW, srcH, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    int baseW = 0, baseH = 0;
    basePyramidDims(srcW, srcH, quality, baseW, baseH);

    for (int lvl = 0; lvl < kPyramidLevels; ++lvl) {
        int const w = std::max(8, baseW >> lvl);
        int const h = std::max(8, baseH >> lvl);
        if (!makeTarget(m_pyr[0][lvl], w, h, false)) return false;
        if (!makeTarget(m_pyr[1][lvl], w, h, false)) return false;
        if (!makeTarget(m_flow[lvl], w, h, true)) return false;
    }
    if (!makeTarget(m_flowSmooth, baseW, baseH, true)) return false;

    m_srcW = srcW;
    m_srcH = srcH;
    m_targetQuality = quality;
    m_targetsReady = true;
    m_needInitialErrorCheck = true;
    invalidateHistory();
    log::debug("[PaimonFrameGen] targets {}x{} (pyr0 {}x{}, hdr={})",
               srcW, srcH, baseW, baseH, m_useHdr);
    return true;
}

void FrameGenRenderer::releaseTargets(bool deleteHandles) {
    for (int i = 0; i < 2; ++i) {
        if (m_frameTex[i]) {
            if (deleteHandles) glDeleteTextures(1, &m_frameTex[i]);
            m_frameTex[i] = 0;
        }
        for (int lvl = 0; lvl < kPyramidLevels; ++lvl) {
            dropTarget(m_pyr[i][lvl], deleteHandles);
        }
    }
    for (int lvl = 0; lvl < kPyramidLevels; ++lvl) {
        dropTarget(m_flow[lvl], deleteHandles);
    }
    dropTarget(m_flowSmooth, deleteHandles);

    m_srcW = 0;
    m_srcH = 0;
    m_targetsReady = false;
    invalidateHistory();
}

void FrameGenRenderer::releaseAll(bool deleteHandles) {
    releaseTargets(deleteHandles);
#if CC_TEXTURE_ATLAS_USE_VAO
    if (m_vao) {
        if (deleteHandles) glDeleteVertexArrays(1, &m_vao);
        m_vao = 0;
    }
#endif
    if (m_vbo) {
        if (deleteHandles) glDeleteBuffers(1, &m_vbo);
        m_vbo = 0;
    }
    if (deleteHandles) {
        if (m_pyrProg.id) glDeleteProgram(m_pyrProg.id);
        if (m_flowProg.id) glDeleteProgram(m_flowProg.id);
        if (m_synthProg.id) glDeleteProgram(m_synthProg.id);
    }
    m_pyrProg = PyramidProgram{};
    m_flowProg = FlowProgram{};
    m_synthProg = SynthProgram{};
    m_broken = false;
}

void FrameGenRenderer::drawInto(Target const& t) {
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glViewport(0, 0, t.w, t.h);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

void FrameGenRenderer::invalidateHistory() {
    m_hasHistory = false;
    m_hasFlow = false;
    m_hasCamCurr = false;
    m_hasCamPrev = false;
    m_hasCamMotion = false;
    m_camFwdRow0 = {1.f, 0.f, 0.f};
    m_camFwdRow1 = {0.f, 1.f, 0.f};
    m_camBwdRow0 = {1.f, 0.f, 0.f};
    m_camBwdRow1 = {0.f, 1.f, 0.f};
    cancelCycle();
}

void FrameGenRenderer::cancelCycle() {
    m_synthNext = 0;
    m_cycleMult = 1;
    m_cycleScene = nullptr;
}

void FrameGenRenderer::notifyDiscontinuity() {
    invalidateHistory();
    m_generating = false;
}

void FrameGenRenderer::onConfigChanged() {
    auto* director = CCDirector::get();
    auto const& cfg = FrameInterpolator::get().config();
    if (!cfg.enabled || static_cast<GenMode>(cfg.genMode) == GenMode::Off) {
        notifyDiscontinuity();
        m_effectiveMult = 1;
        m_vsyncCapped = false;
        restoreAnimationInterval(director);
    }
    if (!cfg.enabled || !cfg.showFpsOverlay) {
        removeFpsOverlay();
    }
}

void FrameGenRenderer::onGLContextReload(bool deleteHandles) {
    cancelCycle();
    m_generating = false;
    m_inSyntheticPresent = false;
    removeFpsOverlay();
    restoreAnimationInterval(CCDirector::get());
    releaseAll(deleteHandles);
    m_needInitialErrorCheck = true;
    m_contextToken = nullptr;
}

void FrameGenRenderer::shutdown() {
    cancelCycle();
    m_generating = false;
    m_inSyntheticPresent = false;
    restoreAnimationInterval(CCDirector::get());
    removeFpsOverlay();
    // Do not issue GL deletes during teardown when the context may already be dead.
    m_targetsReady = false;
    m_hasHistory = false;
    m_hasFlow = false;
}

void FrameGenRenderer::buildPyramid(int idx) {
    glUseProgram(m_pyrProg.id);

    // Level 0: extract (luma, gradX, gradY, chroma) from full-resolution RGB frame.
    bindTexture(0, m_frameTex[idx]);
    glUniform2f(m_pyrProg.texel, 1.f / static_cast<float>(m_srcW), 1.f / static_cast<float>(m_srcH));
    glUniform1f(m_pyrProg.mode, 0.f);
    drawInto(m_pyr[idx][0]);

    // Levels 1..kPyramidLevels-1: 4-tap bilinear downsample.
    for (int lvl = 1; lvl < kPyramidLevels; ++lvl) {
        auto const& prevLvl = m_pyr[idx][lvl - 1];
        bindTexture(0, prevLvl.tex);
        glUniform2f(m_pyrProg.texel, 1.f / static_cast<float>(prevLvl.w), 1.f / static_cast<float>(prevLvl.h));
        glUniform1f(m_pyrProg.mode, 1.f);
        drawInto(m_pyr[idx][lvl]);
    }
}

bool FrameGenRenderer::updateCameraMotion(CCDirector* director) {
    m_hasCamMotion = false;
    auto* scene = director ? director->getRunningScene() : nullptr;
    auto* game = GJBaseGameLayer::get();
    auto* layer = game ? game->m_objectLayer : nullptr;
    bool const paused = PlayLayer::get() ? PlayLayer::get()->m_isPaused : false;

    if (scene != m_lastScene || layer != m_lastCamLayer || paused != m_lastPaused) {
        m_lastScene = scene;
        m_lastCamLayer = layer;
        m_lastPaused = paused;
        m_hasCamCurr = false;
        m_hasCamPrev = false;
        return false;
    }

    if (!layer) {
        m_hasCamCurr = false;
        m_hasCamPrev = false;
        return true;
    }

    auto const win = director->getWinSize();
    if (win.width <= 0.f || win.height <= 0.f) {
        m_hasCamCurr = false;
        m_hasCamPrev = false;
        return false;
    }

    m_camPrev = m_camCurr;
    m_hasCamPrev = m_hasCamCurr;

    auto const xf = layer->nodeToWorldTransform();
    m_camCurr = {xf.a / win.width, xf.b / win.height,
                 xf.c / win.width, xf.d / win.height,
                 xf.tx / win.width, xf.ty / win.height};
    m_hasCamCurr = true;

    if (!m_hasCamPrev) return true;

    auto const& n = m_camCurr;
    auto const& p = m_camPrev;
    float const detN = n.a * n.d - n.b * n.c;
    float const detP = p.a * p.d - p.b * p.c;
    if (!std::isfinite(detN) || !std::isfinite(detP)
        || std::abs(detN) < 1e-12f || std::abs(detP) < 1e-12f) {
        return false;
    }

    // Backward affine: curr UV -> prev UV = P * N^{-1}
    float const ba = (p.a * n.d - p.c * n.b) / detN;
    float const bc = (p.c * n.a - p.a * n.c) / detN;
    float const bb = (p.b * n.d - p.d * n.b) / detN;
    float const bd = (p.d * n.a - p.b * n.c) / detN;
    m_camBwdRow0 = {ba, bc, p.tx - ba * n.tx - bc * n.ty};
    m_camBwdRow1 = {bb, bd, p.ty - bb * n.tx - bd * n.ty};

    // Forward affine: prev UV -> curr UV = N * P^{-1}
    float const fa = (n.a * p.d - n.c * p.b) / detP;
    float const fc = (n.c * p.a - n.a * p.c) / detP;
    float const fb = (n.b * p.d - n.d * p.b) / detP;
    float const fd = (n.d * p.a - n.b * p.c) / detP;
    m_camFwdRow0 = {fa, fc, n.tx - fa * p.tx - fc * p.ty};
    m_camFwdRow1 = {fb, fd, n.ty - fb * p.tx - fd * p.ty};

    for (auto const& row : {m_camFwdRow0, m_camFwdRow1, m_camBwdRow0, m_camBwdRow1}) {
        for (float v : row) {
            if (!std::isfinite(v)) return false;
        }
    }

    float const bwdDet = ba * bd - bb * bc;
    if (std::abs(m_camBwdRow0[2]) > 0.25f || std::abs(m_camBwdRow1[2]) > 0.25f
        || std::abs(bwdDet) < 0.25f || std::abs(bwdDet) > 4.f) {
        return false;
    }

    m_hasCamMotion = true;
    return true;
}

void FrameGenRenderer::estimateFlow(Quality quality) {
    int const prevIdx = 1 - m_currIdx;
    float const useHdr = m_useHdr ? 1.f : 0.f;

    glUseProgram(m_flowProg.id);
    glUniform1f(m_flowProg.useHdr, useHdr);
    glUniform1f(m_flowProg.hasCam, m_hasCamMotion ? 1.f : 0.f);
    glUniform3f(m_flowProg.camFwdRow0, m_camFwdRow0[0], m_camFwdRow0[1], m_camFwdRow0[2]);
    glUniform3f(m_flowProg.camFwdRow1, m_camFwdRow1[0], m_camFwdRow1[1], m_camFwdRow1[2]);
    glUniform3f(m_flowProg.camBwdRow0, m_camBwdRow0[0], m_camBwdRow0[1], m_camBwdRow0[2]);
    glUniform3f(m_flowProg.camBwdRow1, m_camBwdRow1[0], m_camBwdRow1[1], m_camBwdRow1[2]);

    // Coarse-to-fine estimation across 3 pyramid levels.
    glUniform1f(m_flowProg.passMode, 0.f);
    for (int lvl = kPyramidLevels - 1; lvl >= 0; --lvl) {
        auto const& dst = m_flow[lvl];
        bool const hasPrior = (lvl < kPyramidLevels - 1);
        bindTexture(0, m_pyr[prevIdx][lvl].tex);
        bindTexture(1, m_pyr[m_currIdx][lvl].tex);
        bindTexture(2, hasPrior ? m_flow[lvl + 1].tex : m_flow[lvl].tex);
        glUniform2f(m_flowProg.texel, 1.f / static_cast<float>(dst.w), 1.f / static_cast<float>(dst.h));
        glUniform1f(m_flowProg.hasPrior, hasPrior ? 1.f : 0.f);
        float searchStep = 1.f;
        if (lvl == kPyramidLevels - 1) {
            searchStep = (quality == Quality::Ultra) ? 2.5f : 2.f;
        } else if (lvl == 1) {
            searchStep = 1.5f;
        } else {
            searchStep = (quality == Quality::Performance) ? 1.25f : 1.f;
        }
        glUniform1f(m_flowProg.searchStep, searchStep);
        drawInto(dst);
    }

    // Edge-preserving bilateral flow smoothing (Balanced & Ultra).
    if (quality != Quality::Performance) {
        glUniform1f(m_flowProg.passMode, 1.f);
        glUniform1f(m_flowProg.hasPrior, 1.f);
        glUniform2f(m_flowProg.texel, 1.f / static_cast<float>(m_flowSmooth.w), 1.f / static_cast<float>(m_flowSmooth.h));
        bindTexture(0, m_pyr[prevIdx][0].tex);
        bindTexture(1, m_pyr[m_currIdx][0].tex);
        bindTexture(2, m_flow[0].tex);
        drawInto(m_flowSmooth);

        if (quality == Quality::Ultra) {
            bindTexture(2, m_flowSmooth.tex);
            drawInto(m_flow[0]);
            bindTexture(2, m_flow[0].tex);
            drawInto(m_flowSmooth);
        }
    }

    m_lastFlowQuality = quality;
    m_hasFlow = true;
}

void FrameGenRenderer::drawSynthesized(float t, GLint const* viewport, GLuint targetFbo) {
    auto const& cfg = FrameInterpolator::get().config();
    int const prevIdx = 1 - m_currIdx;
    // Match the quality actually used when producing the current flow buffer
    // so dynamic workload capping never binds a stale m_flowSmooth texture.
    GLuint const flowTex = (m_lastFlowQuality != Quality::Performance && m_flowSmooth.tex)
        ? m_flowSmooth.tex : m_flow[0].tex;

    glUseProgram(m_synthProg.id);
    glUniform2f(m_synthProg.texel, 1.f / static_cast<float>(m_srcW), 1.f / static_cast<float>(m_srcH));
    glUniform1f(m_synthProg.t, std::clamp(t, 0.f, 1.f));
    glUniform1f(m_synthProg.useHdr, m_useHdr ? 1.f : 0.f);
    glUniform1f(m_synthProg.hudProtect, cfg.hudProtection ? 1.f : 0.f);
    glUniform1f(m_synthProg.sharpness, cfg.sharpness);

    bindTexture(0, m_frameTex[prevIdx]);
    bindTexture(1, m_frameTex[m_currIdx]);
    bindTexture(2, flowTex);

    glBindFramebuffer(GL_FRAMEBUFFER, targetFbo);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

void FrameGenRenderer::syncAnimationInterval(CCDirector* director, bool wantScale, int mult) {
#if defined(GEODE_IS_WINDOWS)
    if (!director) return;
    double const cur = director->m_dAnimationInterval;
    if (!m_intervalScaled) {
        if (cur > 0.0 && cur < 1.0) m_baseInterval = cur;
    } else if (std::abs(cur - m_lastAppliedInterval) > 1e-6 && cur > 0.0 && cur < 1.0) {
        // User or another mod changed GD's FPS cap externally: adopt it as the new base.
        m_baseInterval = cur;
    }

    auto const& cfg = FrameInterpolator::get().config();
    if (wantScale && cfg.unlockFpsCap && mult >= 2 && m_baseInterval > 0.0) {
        double const scaled = std::max(1.0 / 2400.0, m_baseInterval / static_cast<double>(mult));
        director->m_dAnimationInterval = scaled;
        m_lastAppliedInterval = scaled;
        m_intervalScaled = true;
    } else {
        restoreAnimationInterval(director);
    }
#else
    (void)director;
    (void)wantScale;
    (void)mult;
#endif
}

void FrameGenRenderer::restoreAnimationInterval(CCDirector* director) {
#if defined(GEODE_IS_WINDOWS)
    if (!m_intervalScaled || !director) return;
    if (m_baseInterval > 0.0 && std::abs(director->m_dAnimationInterval - m_lastAppliedInterval) < 1e-6) {
        director->m_dAnimationInterval = m_baseInterval;
    }
    m_intervalScaled = false;
    m_lastAppliedInterval = 0.0;
#else
    (void)director;
#endif
}

void FrameGenRenderer::syncFpsOverlay(bool show) {
    if (!show) {
        removeFpsOverlay();
        return;
    }
    auto* overlay = OverlayManager::get();
    if (!overlay) return;

    if (!m_overlayNode || !paimon::isDirectChildOf(overlay, m_overlayNode)) {
        m_overlayNode = nullptr;
        m_overlayLabel = nullptr;

        auto* pill = CCNode::create();
        pill->setID("paimon-frameinterp-fps-overlay"_spr);
        pill->setAnchorPoint({0.f, 1.f});
        pill->setContentSize({150.f, 20.f});
        pill->setZOrder(9999);

        auto* bg = CCLayerColor::create({12, 16, 26, 175}, 150.f, 20.f);
        bg->ignoreAnchorPointForPosition(false);
        bg->setAnchorPoint({0.f, 0.f});
        bg->setPosition({0.f, 0.f});
        pill->addChild(bg, 0);

        auto* label = CCLabelBMFont::create("", "chatFont.fnt");
        label->setAnchorPoint({0.f, 0.5f});
        label->setScale(0.45f);
        label->setColor({120, 235, 255});
        label->setPosition({6.f, 10.f});
        pill->addChild(label, 1);

        auto* dir = CCDirector::get();
        auto const win = dir ? dir->getWinSize() : CCSize{569.f, 320.f};
        pill->setPosition({8.f, win.height - 8.f});

        overlay->addChild(pill);
        m_overlayNode = pill;
        m_overlayLabel = label;
    }

    auto const now = std::chrono::steady_clock::now();
    if (m_lastOverlayUpdate.time_since_epoch().count() != 0
        && now - m_lastOverlayUpdate < std::chrono::milliseconds(250)) {
        return;
    }
    m_lastOverlayUpdate = now;

    if (m_overlayLabel) {
        std::string txt;
        auto& eng = paimon::engineopt::EngineOptimizer::get();
        char const* engTag = eng.isActive() ? " | OPT" : "";
        if (m_generating && m_effectiveMult >= 2) {
            txt = fmt::format("{:.0f} -> {:.0f} FPS (x{}){}{}",
                              m_realFps, m_outputFps, m_effectiveMult,
                              m_vsyncCapped ? " [VSync]" : "", engTag);
        } else {
            txt = fmt::format("{:.0f} FPS (1x){}", m_realFps, engTag);
        }
        m_overlayLabel->setString(txt.c_str());
    }
}

void FrameGenRenderer::removeFpsOverlay() {
    if (m_overlayNode) {
        if (auto* overlay = OverlayManager::get(); overlay && paimon::isDirectChildOf(overlay, m_overlayNode)) {
            m_overlayNode->removeFromParent();
        }
        m_overlayNode = nullptr;
        m_overlayLabel = nullptr;
    }
}

bool FrameGenRenderer::tryPresentSyntheticFrame(CCDirector* director) {
    if (m_synthNext <= 0 || m_synthNext > m_cycleMult) {
        return false;
    }

    auto const now = std::chrono::steady_clock::now();
    double const cycleElapsedMs = std::chrono::duration<double, std::milli>(now - m_cycleStart).count();

    auto* scene = director ? director->getRunningScene() : nullptr;
    auto* play = paimon::getLivePlayLayer();
    bool const paused = play ? play->m_isPaused : false;

    if (paimon::isRuntimeShuttingDown()
        || !director
        || !m_targetsReady
        || !m_hasHistory
        || !m_hasFlow
        || m_broken
        || director->isPaused()
        || director->getNextScene() != nullptr
        || scene != m_cycleScene
        || paused != m_cyclePaused
        || FramebufferCapture::hasPendingCapture()
        || !shouldGenerate(director)
        || cycleElapsedMs > kMaxCycleMs) {
        cancelCycle();
        return false;
    }

    auto* glView = director->getOpenGLView();
    if (!glView) {
        cancelCycle();
        return false;
    }

    int const k = m_synthNext++;
    if (m_synthNext > m_cycleMult) {
        cancelCycle();
    }

    float const t = static_cast<float>(k) / static_cast<float>(std::max(1, m_cycleMult));

    {
        FrameState const state(false, m_vao);
        if (!state.usedVao()) {
            glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
            glEnableVertexAttribArray(kCCVertexAttrib_Position);
            glDisableVertexAttribArray(kCCVertexAttrib_Color);
            glEnableVertexAttribArray(kCCVertexAttrib_TexCoords);
            glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE,
                                  4 * sizeof(GLfloat), reinterpret_cast<void*>(0));
            glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE,
                                  4 * sizeof(GLfloat), reinterpret_cast<void*>(2 * sizeof(GLfloat)));
        }

        drawSynthesized(t, m_lastViewport.data(), static_cast<GLuint>(state.fbo));
    }

    director->m_uTotalFrames++;
    director->m_uFrames++;

    auto const swapStart = std::chrono::steady_clock::now();
    m_inSyntheticPresent = true;
    glView->swapBuffers();
    m_inSyntheticPresent = false;
    auto const swapEnd = std::chrono::steady_clock::now();

    m_lastSynthSwapMs = std::chrono::duration<float, std::milli>(swapEnd - swapStart).count();
    m_vsyncCapped = (m_lastSynthSwapMs > 5.0f && m_effectiveMult >= 2);

    if (m_lastPresent.time_since_epoch().count() != 0) {
        float const pMs = std::chrono::duration<float, std::milli>(swapEnd - m_lastPresent).count();
        if (pMs > 0.05f && pMs < 500.f) {
            m_presentedFrameMs = m_presentedFrameMs > 0.f ? (m_presentedFrameMs * 0.90f + pMs * 0.10f) : pMs;
            m_outputFps = 1000.f / m_presentedFrameMs;
        }
    }
    m_lastPresent = swapEnd;
    return true;
}

void FrameGenRenderer::onRealFrameBegin(CCDirector* director) {
    auto const now = std::chrono::steady_clock::now();
    if (m_realFrameStart.time_since_epoch().count() != 0) {
        float const ms = std::chrono::duration<float, std::milli>(now - m_realFrameStart).count();
        if (ms > 0.5f && ms < 500.f) {
            m_realFrameMs = m_realFrameMs > 0.f ? (m_realFrameMs * 0.85f + ms * 0.15f) : ms;
            m_realFps = 1000.f / m_realFrameMs;
            paimon::engineopt::EngineOptimizer::get().balancer().reportTotalFrameMs(ms);
        }
    }
    m_realFrameStart = now;

    auto const& cfg = FrameInterpolator::get().config();
    bool const active = shouldGenerate(director);
    int const targetM = active ? computeTargetMultiplier(cfg) : 1;
    syncAnimationInterval(director, active, targetM);
    syncFpsOverlay(cfg.enabled && cfg.showFpsOverlay);
}

void FrameGenRenderer::onRealFramePostRTX() {
    auto* director = CCDirector::get();
    if (paimon::isRuntimeShuttingDown() || m_broken || !director) return;

#if defined(GEODE_IS_ANDROID)
    if (void const* curCtx = eglGetCurrentContext()) {
        if (m_contextToken && m_contextToken != curCtx) {
            onGLContextReload(false);
        }
        m_contextToken = curCtx;
    }
#endif

    auto const& cfg = FrameInterpolator::get().config();
    if (!shouldGenerate(director)) {
        m_generating = false;
        m_effectiveMult = 1;
        cancelCycle();
        invalidateHistory();
        if (m_targetsReady && ++m_idleFrames > kIdleReleaseFrames) {
            releaseTargets(true);
            m_idleFrames = 0;
        }
        return;
    }
    m_idleFrames = 0;

    FrameState const state(true, m_vao);
    auto const* viewport = state.viewport;
    if (viewport[2] <= 0 || viewport[3] <= 0) return;

    std::array<GLint, 4> const curVp{viewport[0], viewport[1], viewport[2], viewport[3]};
    if (curVp != m_lastViewport) {
        invalidateHistory();
        m_lastViewport = curVp;
    }

    if (!ensurePrograms()) {
        m_broken = true;
        log::warn("[PaimonFrameGen] no se pudieron preparar los shaders - desactivado esta sesion");
        return;
    }

    auto quality = static_cast<Quality>(cfg.quality);
    auto& eng = paimon::engineopt::EngineOptimizer::get();
    if (eng.isActive() && eng.config().sharedCpuGpuLoad) {
        int const cap = eng.balancer().recommendedFlowQualityCap();
        if (static_cast<int>(quality) > cap) {
            quality = static_cast<Quality>(cap);
        }
    }
    if (!ensureTargets(viewport[2], viewport[3], quality)) {
        m_broken = true;
        log::warn("[PaimonFrameGen] no se pudieron crear render targets - desactivado esta sesion");
        releaseTargets(true);
        return;
    }

    // Drain prior GL errors only when targets were newly allocated or reloaded,
    // avoiding synchronous GPU pipeline flushes on every steady-state frame.
    if (m_needInitialErrorCheck) {
        for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {}
    }

    // Restore original FBO before capturing the post-RTX backbuffer.
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(state.fbo));

    m_currIdx = 1 - m_currIdx;
    bindTexture(0, m_frameTex[m_currIdx]);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, viewport[0], viewport[1], m_srcW, m_srcH);
    if (m_needInitialErrorCheck && glGetError() != GL_NO_ERROR) {
        m_broken = true;
        log::warn("[PaimonFrameGen] fallo glCopyTexSubImage2D - desactivado esta sesion");
        releaseTargets(true);
        return;
    }

    if (!state.usedVao()) {
        glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
        glEnableVertexAttribArray(kCCVertexAttrib_Position);
        glDisableVertexAttribArray(kCCVertexAttrib_Color);
        glEnableVertexAttribArray(kCCVertexAttrib_TexCoords);
        glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE,
                              4 * sizeof(GLfloat), reinterpret_cast<void*>(0));
        glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE,
                              4 * sizeof(GLfloat), reinterpret_cast<void*>(2 * sizeof(GLfloat)));
    }

    bool const camOk = updateCameraMotion(director);
    if (!camOk) {
        invalidateHistory();
    }

    buildPyramid(m_currIdx);

    if (!m_hasHistory) {
        m_hasHistory = true;
        m_hasFlow = false;
        m_generating = false;
        m_effectiveMult = 1;
        cancelCycle();
        return;
    }

    int const mult = computeTargetMultiplier(cfg);
    m_effectiveMult = mult;

    if (mult < 2) {
        m_generating = false;
        cancelCycle();
        return;
    }

    auto const flowStart = std::chrono::steady_clock::now();
    estimateFlow(quality);
    auto const flowEnd = std::chrono::steady_clock::now();
    m_lastFlowMs = std::chrono::duration<float, std::milli>(flowEnd - flowStart).count();
    eng.balancer().reportFrameGenFlowMs(m_lastFlowMs);

    if (m_needInitialErrorCheck) {
        GLenum const err = glGetError();
        if (err != GL_NO_ERROR) {
            m_broken = true;
            log::warn("[PaimonFrameGen] error GL 0x{:X} - desactivado esta sesion", static_cast<unsigned>(err));
            releaseTargets(true);
            return;
        }
        m_needInitialErrorCheck = false;
    }

    // Draw subframe k = 1 (t = 1/M) onto the backbuffer of this real frame,
    // and queue synthetic drawScene() calls for k = 2..M.
    float const t1 = 1.f / static_cast<float>(mult);
    drawSynthesized(t1, viewport, static_cast<GLuint>(state.fbo));

    m_generating = true;
    m_cycleMult = mult;
    m_synthNext = 2;
    m_cycleScene = director->getRunningScene();
    m_cyclePaused = PlayLayer::get() ? PlayLayer::get()->m_isPaused : false;
    m_cycleStart = std::chrono::steady_clock::now();

    if (m_lastPresent.time_since_epoch().count() != 0) {
        float const pMs = std::chrono::duration<float, std::milli>(m_cycleStart - m_lastPresent).count();
        if (pMs > 0.05f && pMs < 500.f) {
            m_presentedFrameMs = m_presentedFrameMs > 0.f ? (m_presentedFrameMs * 0.90f + pMs * 0.10f) : pMs;
            m_outputFps = 1000.f / m_presentedFrameMs;
        }
    }
    m_lastPresent = m_cycleStart;
}

} // namespace paimon::frameinterp
