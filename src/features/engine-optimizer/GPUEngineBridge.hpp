#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace paimon::engineopt {

class EngineWorkPool;

struct AtlasStreamResult {
    bool   handled    = false;
    bool   skipped    = false;
    bool   partial    = false;
    bool   orphaned   = false;
    size_t bytesSaved = 0;
};

// Lightweight GL capability cache + HyperCore Delta-Range VBO streaming manager,
// keyed by glreload::contextEpoch().
// Never calls ccGL* state-cache mutation helpers.
class GPUEngineBridge {
public:
    static GPUEngineBridge& get();

    int cachedContextMajorVersion();
    int cachedMaxTextureSize();
    bool supportsHalfFloat();

    // Compares a dirty CCTextureAtlas against its CPU shadow buffer and uploads
    // either nothing (Skip), only coalesced dirty spans (PartialSpans), or an
    // orphaned full buffer (OrphanFull). Returns handled=false on first sync or
    // when budget/guards require native Cocos upload.
    AtlasStreamResult streamAtlasIfOptimized(void const* atlasKey,
                                             uint32_t vbo,
                                             uint32_t texName,
                                             void const* quadsPtr,
                                             size_t quadStride,
                                             size_t totalQuads,
                                             size_t capacity,
                                             uint64_t frameIndex,
                                             EngineWorkPool* pool,
                                             size_t parallelThresholdQuads);

    void invalidateAtlas(void const* atlasKey);
    void sweepStaleAtlases(uint64_t currentFrame);
    void clearAtlasShadows();

    void onGLContextReload(bool deleteHandles = true);
    void shutdown();

private:
    struct AtlasShadow {
        uint32_t             vbo        = 0;
        uint32_t             texName    = 0;
        void const*          quadsPtr   = nullptr;
        size_t               quadStride = 0;
        size_t               capacity   = 0;
        size_t               validQuads = 0;
        uint64_t             lastFrame  = 0;
        std::vector<uint8_t> shadowBytes;
    };

    static constexpr size_t   kMaxTrackedAtlases = 64;
    static constexpr size_t   kMaxShadowBytes    = 32u * 1024u * 1024u;
    static constexpr uint64_t kStaleAtlasFrames  = 180;

    GPUEngineBridge() = default;
    GPUEngineBridge(GPUEngineBridge const&) = delete;
    GPUEngineBridge& operator=(GPUEngineBridge const&) = delete;

    void refreshCapsIfNeeded();

    uint64_t m_cachedEpoch     = 0;
    uint64_t m_shadowEpoch     = 0;
    int      m_glMajorVersion  = 0;
    int      m_maxTextureSize  = 2048;
    bool     m_halfFloat       = false;
    bool     m_capsInitialized = false;

    std::unordered_map<void const*, AtlasShadow> m_shadows;
    std::vector<uint8_t>                         m_scratchDirty;
    size_t                                       m_totalShadowBytes = 0;
};

} // namespace paimon::engineopt
