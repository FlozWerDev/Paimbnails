#include "GPUEngineBridge.hpp"
#include "AtlasDiffCore.hpp"

#include "../../core/GLContextReload.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <string_view>

namespace paimon::engineopt {

GPUEngineBridge& GPUEngineBridge::get() {
    // Heap-leaked so no destructor touches GL after context/Cocos teardown.
    static auto* instance = new GPUEngineBridge();
    return *instance;
}

void GPUEngineBridge::refreshCapsIfNeeded() {
    uint64_t const epoch = paimon::glreload::contextEpoch();
    if (m_capsInitialized && m_cachedEpoch == epoch) return;

    m_cachedEpoch = epoch;
    m_capsInitialized = true;

    auto const* verStr = reinterpret_cast<char const*>(glGetString(GL_VERSION));
    if (verStr) {
        char const* p = verStr;
        while (*p && (*p < '0' || *p > '9')) ++p;
        m_glMajorVersion = static_cast<int>(std::strtol(p, nullptr, 10));
    } else {
        m_glMajorVersion = 0;
    }

    GLint maxTex = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
    m_maxTextureSize = maxTex > 0 ? maxTex : 2048;

    auto const* extStr = reinterpret_cast<char const*>(glGetString(GL_EXTENSIONS));
    std::string_view const exts = extStr ? extStr : "";
#if defined(GEODE_IS_MOBILE)
    m_halfFloat = (m_glMajorVersion >= 3)
        || (exts.find("GL_OES_texture_half_float") != std::string_view::npos
            && exts.find("GL_OES_texture_half_float_linear") != std::string_view::npos);
#else
    m_halfFloat = (m_glMajorVersion >= 3)
        || (exts.find("GL_ARB_texture_float") != std::string_view::npos);
#endif
}

int GPUEngineBridge::cachedContextMajorVersion() {
    refreshCapsIfNeeded();
    return m_glMajorVersion;
}

int GPUEngineBridge::cachedMaxTextureSize() {
    refreshCapsIfNeeded();
    return m_maxTextureSize;
}

bool GPUEngineBridge::supportsHalfFloat() {
    refreshCapsIfNeeded();
    return m_halfFloat;
}

AtlasStreamResult GPUEngineBridge::streamAtlasIfOptimized(void const* atlasKey,
                                                          uint32_t vbo,
                                                          uint32_t texName,
                                                          void const* quadsPtr,
                                                          size_t quadStride,
                                                          size_t totalQuads,
                                                          size_t capacity,
                                                          uint64_t frameIndex,
                                                          EngineWorkPool* pool,
                                                          size_t parallelThresholdQuads) {
    AtlasStreamResult result;
    if (!atlasKey || totalQuads < 64 || vbo == 0 || !quadsPtr
        || quadStride == 0 || capacity == 0 || totalQuads > capacity) {
        return result;
    }
    if (quadStride > std::numeric_limits<size_t>::max() / capacity) {
        return result;
    }

    uint64_t const epoch = paimon::glreload::contextEpoch();
    if (m_shadowEpoch != epoch) {
        clearAtlasShadows();
        m_shadowEpoch = epoch;
    }

    size_t const capBytes  = capacity * quadStride;
    size_t const liveBytes = totalQuads * quadStride;
    auto const* currentBytes = static_cast<uint8_t const*>(quadsPtr);

    auto it = m_shadows.find(atlasKey);
    bool const validMatch = (it != m_shadows.end())
        && (it->second.vbo == vbo)
        && (it->second.capacity == capacity)
        && (it->second.texName == texName)
        && (it->second.quadsPtr == quadsPtr)
        && (it->second.quadStride == quadStride)
        && (it->second.shadowBytes.size() == capBytes);

    if (!validMatch) {
        size_t oldBytes = 0;
        if (it != m_shadows.end()) {
            oldBytes = it->second.shadowBytes.size();
        } else if (m_shadows.size() >= kMaxTrackedAtlases) {
            return result;
        }

        size_t const baseBytes = (m_totalShadowBytes >= oldBytes)
            ? (m_totalShadowBytes - oldBytes)
            : 0;
        if (capBytes > kMaxShadowBytes || baseBytes + capBytes > kMaxShadowBytes) {
            if (it != m_shadows.end()) {
                m_totalShadowBytes = baseBytes;
                m_shadows.erase(it);
            }
            return result;
        }

        AtlasShadow& entry = (it != m_shadows.end()) ? it->second : m_shadows[atlasKey];
        m_totalShadowBytes = baseBytes + capBytes;
        entry.vbo        = vbo;
        entry.texName    = texName;
        entry.quadsPtr   = quadsPtr;
        entry.quadStride = quadStride;
        entry.capacity   = capacity;
        entry.validQuads = totalQuads;
        entry.lastFrame  = frameIndex;
        entry.shadowBytes.resize(capBytes);
        std::memcpy(entry.shadowBytes.data(), currentBytes, liveBytes);
        // Let Cocos perform the initial VBO sync natively.
        return result;
    }

    AtlasShadow& entry = it->second;
    entry.lastFrame = frameIndex;

    auto const plan = planAndSyncAtlasDiff(
        pool,
        currentBytes,
        entry.shadowBytes.data(),
        m_scratchDirty,
        totalQuads,
        quadStride,
        entry.validQuads,
        parallelThresholdQuads);

    entry.validQuads = totalQuads;

    if (plan.strategy == AtlasUploadStrategy::Skip) {
        result.handled    = true;
        result.skipped    = true;
        result.bytesSaved = liveBytes;
        return result;
    }

    // Never call ccGL* state-cache mutation helpers; save/restore GL_ARRAY_BUFFER directly.
    GLint prevArrayBuf = 0;
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevArrayBuf);
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(vbo));

    if (plan.strategy == AtlasUploadStrategy::PartialSpans) {
        for (size_t i = 0; i < plan.spanCount; ++i) {
            auto const& sp = plan.spans[i];
            size_t const byteOffset = sp.startQuad * quadStride;
            size_t const byteLen    = sp.quadCount * quadStride;
            glBufferSubData(GL_ARRAY_BUFFER,
                            static_cast<GLintptr>(byteOffset),
                            static_cast<GLsizeiptr>(byteLen),
                            currentBytes + byteOffset);
        }
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prevArrayBuf));

        size_t const savedQuads = (totalQuads > plan.dirtyQuads) ? (totalQuads - plan.dirtyQuads) : 0;
        result.handled    = true;
        result.partial    = true;
        result.bytesSaved = savedQuads * quadStride;
        return result;
    }

    // OrphanFull: discard old backing store to avoid implicit GPU/CPU stall while in-flight.
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(capBytes),
                 nullptr,
                 GL_DYNAMIC_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER,
                    0,
                    static_cast<GLsizeiptr>(liveBytes),
                    currentBytes);
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prevArrayBuf));

    result.handled  = true;
    result.orphaned = true;
    return result;
}

void GPUEngineBridge::invalidateAtlas(void const* atlasKey) {
    if (!atlasKey) return;
    auto it = m_shadows.find(atlasKey);
    if (it == m_shadows.end()) return;
    size_t const sz = it->second.shadowBytes.size();
    m_totalShadowBytes = (m_totalShadowBytes >= sz) ? (m_totalShadowBytes - sz) : 0;
    m_shadows.erase(it);
}

void GPUEngineBridge::sweepStaleAtlases(uint64_t currentFrame) {
    if (m_shadows.empty()) return;
    for (auto it = m_shadows.begin(); it != m_shadows.end();) {
        if (currentFrame > it->second.lastFrame
            && (currentFrame - it->second.lastFrame) > kStaleAtlasFrames) {
            size_t const sz = it->second.shadowBytes.size();
            m_totalShadowBytes = (m_totalShadowBytes >= sz) ? (m_totalShadowBytes - sz) : 0;
            it = m_shadows.erase(it);
        } else {
            it = std::next(it);
        }
    }
}

void GPUEngineBridge::clearAtlasShadows() {
    m_shadows.clear();
    m_scratchDirty.clear();
    m_totalShadowBytes = 0;
}

void GPUEngineBridge::onGLContextReload(bool) {
    m_capsInitialized = false;
    m_glMajorVersion  = 0;
    clearAtlasShadows();
}

void GPUEngineBridge::shutdown() {
    m_capsInitialized = false;
    m_glMajorVersion  = 0;
    clearAtlasShadows();
}

} // namespace paimon::engineopt
