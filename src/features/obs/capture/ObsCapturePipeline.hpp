#pragma once

#include "../core/ObsConfig.hpp"
#include <Geode/cocos/platform/CCGL.h>
#include <Geode/Geode.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace paimon::obs {

struct CapturedFrame {
    std::shared_ptr<std::vector<uint8_t>> rgba;
    int width = 0;
    int height = 0;
    double timestampSec = 0.0;
};

using FrameReadyCallback = std::function<void(CapturedFrame&&)>;

// Cross-platform GPU capture + scene compositor + frame blend + async PBO readback ring
// (with automatic direct glReadPixels fallback on GLES2 / restricted drivers).
class ObsCapturePipeline {
public:
    ObsCapturePipeline();
    ~ObsCapturePipeline();

    static void onGLContextReloadAll(bool deleteHandles);

    ObsCapturePipeline(ObsCapturePipeline const&) = delete;
    ObsCapturePipeline& operator=(ObsCapturePipeline const&) = delete;

    // Configure target output dimensions and FPS. Safe to call on main thread.
    void configure(ObsConfig const& cfg);

    // Lock dimensions during an active recording/stream so window resize never breaks the encoder.
    void lockSessionDimensions(int w, int h, int fps = 0);
    void unlockSessionDimensions();
    void resetSessionClock();

    // Called from swapBuffers / drawScene right before present.
    void captureFrameIfDue(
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
    );

    // Update only the lightweight preview texture when idle and OBS Studio popup is open.
    void updateIdlePreview(
        ObsConfig const& cfg,
        ObsTelemetry const& telemetry,
        std::array<float, 32> const& spectrumBins,
        bool p1Pressed,
        bool p2Pressed,
        GLuint webcamTex,
        int webcamW,
        int webcamH
    );

    // Capture a single RGBA frame immediately (used for idle PNG snapshots).
    CapturedFrame captureSingleSnapshot(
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
    );

    // Deferred scene transition request (safe to call outside GL draw).
    void notifySceneChanged(ObsTransitionType type, int durationMs);

    // Returns the live GL preview texture handle + dimensions for UI display.
    GLuint previewTexture() const { return m_previewTex; }
    int previewWidth() const { return m_previewW; }
    int previewHeight() const { return m_previewH; }

    int outputWidth() const { return m_outW; }
    int outputHeight() const { return m_outH; }

    float lastCaptureMs() const { return m_lastCaptureMs.load(std::memory_order_relaxed); }

    void releaseGL(bool deleteHandles = true);

private:
    struct GlCaps {
        bool probed = false;
        bool isGles = false;
        int majorVersion = 2;
        bool hasPbo = false;
        bool hasMapBufferRange = false;
        bool hasMapBuffer = false;
        bool hasPackedDepthStencil = false;
        int maxTextureSize = 2048;
    };

    struct GlTarget {
        GLuint fbo = 0;
        GLuint tex = 0;
        GLuint depthStencil = 0;
        int w = 0;
        int h = 0;
        bool copyOnly = false;
    };

    struct CachedImageAsset {
        geode::Ref<cocos2d::CCTexture2D> texture;
        GLuint glTex = 0;
        int w = 0;
        int h = 0;
        bool attempted = false;
    };

    struct CachedTextHud {
        std::string lastRenderedText;
        std::chrono::steady_clock::time_point lastUpdateTp{};
        geode::Ref<cocos2d::CCRenderTexture> rt;
        GLuint glTex = 0;
        int w = 0;
        int h = 0;
    };

    void probeGlCaps();
    bool ensurePrograms();
    bool ensureTarget(GlTarget& t, int w, int h, bool withDepthStencil, bool copyOnly = false);
    void dropTarget(GlTarget& t, bool deleteHandles);
    bool ensurePboRing(int w, int h);
    void dropPboRing(bool deleteHandles);

    bool acquireSceneTexture(
        ObsConfig const& cfg,
        int vpX, int vpY, int vpW, int vpH,
        GLint defaultFbo,
        bool needCleanRender
    );

    void updateFrameBlendIfEnabled(ObsConfig const& cfg);

    void renderCompositorAndSources(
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
    );

    void drawTexturedQuad(
        GLuint tex,
        float xNorm, float yNorm, float wNorm, float hNorm,
        float opacity,
        float rotationDeg,
        bool flipY,
        bool circleMask,
        bool chromaKey,
        uint32_t chromaColorRgba,
        float chromaTolerance
    );
    void drawColoredRect(float xNorm, float yNorm, float wNorm, float hNorm, float r, float g, float b, float a);
    GLuint resolveImageAsset(std::string const& path);
    GLuint resolveTextHudTexture(std::string const& id, std::string const& formattedText, int& outW, int& outH);

    void pumpPboReadback(int w, int h, double timestampSec, FrameReadyCallback const& onFrameReady);
    std::shared_ptr<std::vector<uint8_t>> readbackSync(int w, int h);
    std::shared_ptr<std::vector<uint8_t>> acquireFrameBuffer(size_t bytes);

    void const* m_contextToken = nullptr;
    GlCaps m_caps;
    bool m_broken = false;

    int m_outW = 1920;
    int m_outH = 1080;
    int m_targetFps = 60;
    bool m_dimensionsLocked = false;
    int m_lockedW = 0;
    int m_lockedH = 0;
    int m_lockedFps = 0;

    GLint m_compositeUTex = -1;
    GLint m_compositeUPrevTex = -1;
    GLint m_compositeUTexel = -1;
    GLint m_compositeUFlipY = -1;
    GLint m_compositeUShortsMode = -1;
    GLint m_compositeUKeepAspect = -1;
    GLint m_compositeUSrcAspect = -1;
    GLint m_compositeUDstAspect = -1;
    GLint m_compositeUBrightness = -1;
    GLint m_compositeUContrast = -1;
    GLint m_compositeUSaturation = -1;
    GLint m_compositeUGamma = -1;
    GLint m_compositeUVignette = -1;
    GLint m_compositeUSharpen = -1;
    GLint m_compositeUTransType = -1;
    GLint m_compositeUTransT = -1;

    GLint m_blendUPrevAccum = -1;
    GLint m_blendUCurrTex = -1;
    GLint m_blendUWeight = -1;

    GLint m_overlayUTex = -1;
    GLint m_overlayUOpacity = -1;
    GLint m_overlayUCircleMask = -1;
    GLint m_overlayUChromaKey = -1;
    GLint m_overlayUChromaColor = -1;
    GLint m_overlayUChromaTol = -1;

    GLint m_solidUColor = -1;

    std::vector<ObsSource const*> m_sortedSources;

    std::chrono::steady_clock::time_point m_sessionStart{};
    double m_nextCaptureDueSec = 0.0;
    bool m_sessionClockInit = false;

    GlTarget m_sceneTarget{};
    GlTarget m_blendTarget{};
    GlTarget m_blendScratch{};
    GlTarget m_prevSceneTarget{};
    GlTarget m_compositeTarget{};
    GlTarget m_previewTarget{};
    GlTarget m_displayHold{};
    GLuint m_previewTex = 0;
    int m_previewW = 0;
    int m_previewH = 0;

    // Triple-buffered async PBO ring (zero pipeline stall when supported)
    static constexpr int kPboCount = 3;
    std::array<GLuint, kPboCount> m_pbos{};
    std::array<bool, kPboCount> m_pboArmed{};
    std::array<double, kPboCount> m_pboTimestamps{};
    int m_pboSize = 0;
    int m_pboCursor = 0;
    int m_pboTotalIssued = 0;

    // Pre-allocated CPU ring pool for readback buffers
    std::vector<std::shared_ptr<std::vector<uint8_t>>> m_bufferPool;
    size_t m_bufferPoolBytes = 0;

    // GLSL programs & VBOs
    GLuint m_vbo = 0;
    GLuint m_dynamicVbo = 0;
    GLuint m_compositeProg = 0;
    GLuint m_blendProg = 0;
    GLuint m_overlayProg = 0;
    GLuint m_solidProg = 0;

    // Deferred transition state
    bool m_pendingTransitionCapture = false;
    ObsTransitionType m_pendingTransitionType = ObsTransitionType::Cut;
    int m_pendingTransitionMs = 0;
    bool m_transitionActive = false;
    ObsTransitionType m_transitionType = ObsTransitionType::Cut;
    double m_transitionStartSec = 0.0;
    double m_transitionDurSec = 0.25;

    bool m_hasBlendHistory = false;
    std::atomic<float> m_lastCaptureMs{0.f};

    std::unordered_map<std::string, CachedImageAsset> m_imageCache;
    std::unordered_map<std::string, CachedTextHud> m_textCache;
};

} // namespace paimon::obs
