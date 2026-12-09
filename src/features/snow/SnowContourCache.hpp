#pragma once

#include "SnowSimulation.hpp"
#include <Geode/Geode.hpp>
#include <Geode/cocos/platform/CCGL.h>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace paimon::snow {

class SnowContourCache final {
public:
    static SnowContourCache& get();

    void beginFrame();

    // Pure CPU lookup (never touches OpenGL). Returns true if already cached.
    bool tryGetCachedContour(
        cocos2d::CCSprite* sprite,
        bool isWideAsset,
        ContourProfile& outProfile
    ) const;

    // Samples a sprite on the currently active GL context (called only during draw).
    // Returns false if the per-frame GPU sample budget is exhausted.
    bool sampleSpriteContourOnGL(
        cocos2d::CCSprite* sprite,
        bool isWideAsset
    );

    void onGLContextReload(bool oldContextStillAlive);

private:
    SnowContourCache();
    ~SnowContourCache() = default;

    struct FrameKey {
        cocos2d::CCTexture2D const* tex = nullptr;
        int rx = 0;
        int ry = 0;
        int rw = 0;
        int rh = 0;
        uint8_t flags = 0;

        bool operator==(FrameKey const& o) const = default;
    };

    struct FrameKeyHash {
        size_t operator()(FrameKey const& k) const noexcept;
    };

    std::unordered_map<FrameKey, ContourProfile, FrameKeyHash> m_cache;
    GLuint m_fbo = 0;
    GLuint m_fboTex = 0;
    GLuint m_program = 0;
    GLint m_uTextureLoc = -1;
    bool m_glFailed = false;
    int m_samplesThisFrame = 0;
    std::vector<uint8_t> m_readback;

    static FrameKey makeKey(cocos2d::CCSprite* sprite, bool isWideAsset);
    bool ensureProgram();
    bool ensureFbo();
    ContourProfile sampleSpriteOnGpu(cocos2d::CCSprite* sprite, bool isWideAsset);
};

} // namespace paimon::snow
