#include "SnowContourCache.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#ifndef GL_VERTEX_ARRAY_BINDING
    #define GL_VERTEX_ARRAY_BINDING 0x85B5
#endif
#ifndef GL_READ_FRAMEBUFFER
    #define GL_READ_FRAMEBUFFER 0x8CA8
    #define GL_DRAW_FRAMEBUFFER 0x8CA9
    #define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::snow {

namespace {

constexpr int kFboWidth = 96;
constexpr int kFboHeight = 32;
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
constexpr int kMaxSamplesPerFrame = 1;
#else
constexpr int kMaxSamplesPerFrame = 2;
#endif

struct SampleVertex {
    float x;
    float y;
    float u;
    float v;
};

int contextMajorVersion() {
    auto const* version = reinterpret_cast<char const*>(glGetString(GL_VERSION));
    if (!version) return 0;
    while (*version && (*version < '0' || *version > '9')) ++version;
    return static_cast<int>(std::strtol(version, nullptr, 10));
}

void drainGlErrors() {
    for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {}
}

// Completely preserves Cocos2d's GL state and never calls ccGLInvalidateStateCache().
class RawGLStateGuard {
    struct Attribute {
        GLint enabled = 0;
        GLint size = 4;
        GLenum type = GL_FLOAT;
        GLboolean normalized = GL_FALSE;
        GLint stride = 0;
        GLint buffer = 0;
        void* pointer = nullptr;
    };

    static constexpr GLenum kCaps[] = {
        GL_BLEND, GL_SCISSOR_TEST, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE
    };

    GLint m_fbo = 0;
    GLint m_readFbo = 0;
    bool m_separateFramebuffers = false;
    GLint m_vp[4] = {};
    GLint m_prog = 0;
    GLint m_arrayBuf = 0;
    GLint m_activeTex = GL_TEXTURE0;
    GLint m_tex0 = 0;
    GLint m_packAlign = 4;
    GLboolean m_colorMask[4] = {};
    GLfloat m_clearCol[4] = {};
    GLboolean m_caps[5] = {};
    Attribute m_attrs[3]{};
#if CC_TEXTURE_ATLAS_USE_VAO
    GLint m_vao = 0;
#endif

public:
    RawGLStateGuard() {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &m_fbo);
        m_separateFramebuffers = contextMajorVersion() >= 3;
        if (m_separateFramebuffers) {
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &m_readFbo);
        }
        glGetIntegerv(GL_VIEWPORT, m_vp);
        glGetIntegerv(GL_CURRENT_PROGRAM, &m_prog);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &m_arrayBuf);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &m_activeTex);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_tex0);
        glGetIntegerv(GL_PACK_ALIGNMENT, &m_packAlign);
        glGetBooleanv(GL_COLOR_WRITEMASK, m_colorMask);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, m_clearCol);
        for (int i = 0; i < 5; ++i) {
            m_caps[i] = glIsEnabled(kCaps[i]);
            glDisable(kCaps[i]);
        }
#if CC_TEXTURE_ATLAS_USE_VAO
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &m_vao);
        glBindVertexArray(0);
#endif
        for (GLuint i = 0; i < 3; ++i) {
            auto& a = m_attrs[i];
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a.enabled);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a.size);
            GLint rawType = GL_FLOAT;
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &rawType);
            a.type = static_cast<GLenum>(rawType);
            GLint rawNorm = GL_FALSE;
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &rawNorm);
            a.normalized = static_cast<GLboolean>(rawNorm);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a.stride);
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a.buffer);
            glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &a.pointer);
        }
    }

    ~RawGLStateGuard() {
        for (GLuint i = 0; i < 3; ++i) {
            auto const& a = m_attrs[i];
            glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(a.buffer));
            glVertexAttribPointer(i, a.size, a.type, a.normalized, a.stride, a.pointer);
            if (a.enabled) glEnableVertexAttribArray(i);
            else glDisableVertexAttribArray(i);
        }
#if CC_TEXTURE_ATLAS_USE_VAO
        glBindVertexArray(static_cast<GLuint>(m_vao));
#endif
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(m_arrayBuf));
        glUseProgram(static_cast<GLuint>(m_prog));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(m_tex0));
        glActiveTexture(static_cast<GLenum>(m_activeTex));
        if (m_separateFramebuffers) {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(m_fbo));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(m_readFbo));
        } else {
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(m_fbo));
        }
        glViewport(m_vp[0], m_vp[1], m_vp[2], m_vp[3]);
        glPixelStorei(GL_PACK_ALIGNMENT, m_packAlign);
        glColorMask(m_colorMask[0], m_colorMask[1], m_colorMask[2], m_colorMask[3]);
        glClearColor(m_clearCol[0], m_clearCol[1], m_clearCol[2], m_clearCol[3]);
        for (int i = 0; i < 5; ++i) {
            if (m_caps[i]) glEnable(kCaps[i]);
            else glDisable(kCaps[i]);
        }
    }
};

GLuint compileShader(GLenum type, char const* src) {
    GLuint id = glCreateShader(type);
    if (!id) return 0;
    glShaderSource(id, 1, &src, nullptr);
    glCompileShader(id);
    GLint ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glDeleteShader(id);
        return 0;
    }
    return id;
}

} // namespace

size_t SnowContourCache::FrameKeyHash::operator()(FrameKey const& k) const noexcept {
    size_t h = reinterpret_cast<uintptr_t>(k.tex);
    auto mix = [&h](size_t v) {
        h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    };
    mix(static_cast<size_t>(k.rx));
    mix(static_cast<size_t>(k.ry));
    mix(static_cast<size_t>(k.rw));
    mix(static_cast<size_t>(k.rh));
    mix(static_cast<size_t>(k.flags));
    return h;
}

SnowContourCache& SnowContourCache::get() {
    static auto* inst = new SnowContourCache();
    return *inst;
}

SnowContourCache::SnowContourCache() {
    m_readback.resize(static_cast<size_t>(kFboWidth) * kFboHeight * 4u, 0u);
}

void SnowContourCache::beginFrame() {
    m_samplesThisFrame = 0;
}

void SnowContourCache::onGLContextReload(bool oldContextStillAlive) {
    if (oldContextStillAlive) {
        if (m_fbo) glDeleteFramebuffers(1, &m_fbo);
        if (m_fboTex) glDeleteTextures(1, &m_fboTex);
        if (m_program) glDeleteProgram(m_program);
    }
    m_fbo = 0;
    m_fboTex = 0;
    m_program = 0;
    m_uTextureLoc = -1;
    m_glFailed = false;
    m_cache.clear();
}

bool SnowContourCache::ensureProgram() {
    if (m_program) return true;
    if (m_glFailed) return false;

    static constexpr char const* kVert =
        "attribute vec2 aPosition;\n"
        "attribute vec2 aTexCoord;\n"
        "varying vec2 vTexCoord;\n"
        "void main() {\n"
        "    vTexCoord = aTexCoord;\n"
        "    gl_Position = vec4(aPosition, 0.0, 1.0);\n"
        "}\n";

    static constexpr char const* kFrag =
        "#ifdef GL_ES\n"
        "precision mediump float;\n"
        "#endif\n"
        "varying vec2 vTexCoord;\n"
        "uniform sampler2D uTexture;\n"
        "void main() {\n"
        "    gl_FragColor = texture2D(uTexture, vTexCoord);\n"
        "}\n";

    GLuint const vs = compileShader(GL_VERTEX_SHADER, kVert);
    if (!vs) {
        drainGlErrors();
        m_glFailed = true;
        return false;
    }
    GLuint const fs = compileShader(GL_FRAGMENT_SHADER, kFrag);
    if (!fs) {
        glDeleteShader(vs);
        drainGlErrors();
        m_glFailed = true;
        return false;
    }

    GLuint const prog = glCreateProgram();
    if (!prog) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        drainGlErrors();
        m_glFailed = true;
        return false;
    }

    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "aPosition");
    glBindAttribLocation(prog, 2, "aTexCoord");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        glDeleteProgram(prog);
        drainGlErrors();
        m_glFailed = true;
        return false;
    }

    m_program = prog;
    m_uTextureLoc = glGetUniformLocation(prog, "uTexture");
    return true;
}

bool SnowContourCache::ensureFbo() {
    if (m_fbo && m_fboTex) return true;
    if (m_glFailed) return false;

    glGenTextures(1, &m_fboTex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_fboTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kFboWidth, kFboHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_fboTex, 0);

    GLenum const status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE || m_fbo == 0 || m_fboTex == 0) {
        if (m_fbo) glDeleteFramebuffers(1, &m_fbo);
        if (m_fboTex) glDeleteTextures(1, &m_fboTex);
        m_fbo = 0;
        m_fboTex = 0;
        m_glFailed = true;
        drainGlErrors();
        return false;
    }
    return true;
}

SnowContourCache::FrameKey SnowContourCache::makeKey(CCSprite* sprite, bool isWideAsset) {
    auto const rect = sprite->getTextureRect();
    uint8_t flags = 0;
    if (sprite->isTextureRectRotated()) flags |= 1u;
    if (sprite->isFlipX()) flags |= 2u;
    if (sprite->isFlipY()) flags |= 4u;
    if (isWideAsset) flags |= 8u;
    return {
        sprite->getTexture(),
        static_cast<int>(std::lround(rect.origin.x * 10.f)),
        static_cast<int>(std::lround(rect.origin.y * 10.f)),
        static_cast<int>(std::lround(rect.size.width * 10.f)),
        static_cast<int>(std::lround(rect.size.height * 10.f)),
        flags
    };
}

ContourProfile SnowContourCache::sampleSpriteOnGpu(CCSprite* sprite, bool isWideAsset) {
    auto const sz = sprite->getContentSize();
    float const aspect = (sz.height > 1e-3f) ? (sz.width / sz.height) : 1.f;
    ContourProfile fallback = makeRoundedRectProfile();

    auto* tex = sprite->getTexture();
    if (!tex || sz.width <= 1.f || sz.height <= 1.f) return fallback;

    int const sampleW = (isWideAsset || aspect > 2.0f) ? kFboWidth : 48;
    int const sampleH = kFboHeight;

    ccV3F_C4B_T2F_Quad const quad = sprite->getQuad();
    auto toNdcX = [w = sz.width](float x) { return (x / w) * 2.f - 1.f; };
    auto toNdcY = [h = sz.height](float y) { return (y / h) * 2.f - 1.f; };

    SampleVertex const bl{toNdcX(quad.bl.vertices.x), toNdcY(quad.bl.vertices.y), quad.bl.texCoords.u, quad.bl.texCoords.v};
    SampleVertex const br{toNdcX(quad.br.vertices.x), toNdcY(quad.br.vertices.y), quad.br.texCoords.u, quad.br.texCoords.v};
    SampleVertex const tl{toNdcX(quad.tl.vertices.x), toNdcY(quad.tl.vertices.y), quad.tl.texCoords.u, quad.tl.texCoords.v};
    SampleVertex const tr{toNdcX(quad.tr.vertices.x), toNdcY(quad.tr.vertices.y), quad.tr.texCoords.u, quad.tr.texCoords.v};
    SampleVertex const verts[6] = {bl, br, tr, bl, tr, tl};

    {
        RawGLStateGuard guard;
        if (!ensureProgram() || !ensureFbo()) {
            return fallback;
        }

        glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
        glViewport(0, 0, sampleW, sampleH);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0.f, 0.f, 0.f, 0.f);
        glClear(GL_COLOR_BUFFER_BIT);

        glUseProgram(m_program);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex->getName());
        if (m_uTextureLoc >= 0) {
            glUniform1i(m_uTextureLoc, 0);
        }

        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glDisableVertexAttribArray(1);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(SampleVertex), &verts[0].x);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(SampleVertex), &verts[0].u);

        glDrawArrays(GL_TRIANGLES, 0, 6);

        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, sampleW, sampleH, GL_RGBA, GL_UNSIGNED_BYTE, m_readback.data());
        drainGlErrors();
    }

    ContourProfile prof = buildProfileFromAlphaMask(
        m_readback.data(), sampleW, sampleH, aspect, isWideAsset || aspect > 2.0f);
    if (!prof.valid) return fallback;
    return prof;
}

bool SnowContourCache::tryGetCachedContour(
    CCSprite* sprite,
    bool isWideAsset,
    ContourProfile& outProfile
) const {
    if (!sprite || !sprite->getTexture()) {
        outProfile = makeRoundedRectProfile();
        return true;
    }
    if (m_glFailed) {
        outProfile = makeRoundedRectProfile();
        return true;
    }
    FrameKey const key = makeKey(sprite, isWideAsset);
    if (auto it = m_cache.find(key); it != m_cache.end()) {
        outProfile = it->second;
        return true;
    }
    return false;
}

bool SnowContourCache::sampleSpriteContourOnGL(CCSprite* sprite, bool isWideAsset) {
    if (!sprite || !sprite->getTexture()) return true;
    FrameKey const key = makeKey(sprite, isWideAsset);
    if (m_cache.find(key) != m_cache.end()) return true;
    if (m_samplesThisFrame >= kMaxSamplesPerFrame) return false;

    ++m_samplesThisFrame;
    ContourProfile sampled = sampleSpriteOnGpu(sprite, isWideAsset);
    if (m_cache.size() > 512) m_cache.clear();
    m_cache.emplace(key, sampled);
    return true;
}

} // namespace paimon::snow
