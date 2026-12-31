#pragma once

#include "FrameInterpConfig.hpp"
#include <Geode/cocos/platform/CCGL.h>

#include <array>
#include <chrono>

namespace cocos2d {
class CCDirector;
class CCScene;
class CCNode;
class CCLabelBMFont;
}

namespace paimon::frameinterp {

// Layer 2: GPU Hybrid Camera + Multi-Scale Optical Flow Multi-Frame Generator.
// Synthesizes up to 19 intermediate frames between consecutive real frames (x2..x20 FPS).
class FrameGenRenderer {
public:
    static FrameGenRenderer& get();

    // Called at CCDirector::drawScene (Priority::First).
    // Returns true if a synthetic subframe was drawn and presented (caller skips original drawScene).
    bool tryPresentSyntheticFrame(cocos2d::CCDirector* director);

    // Called immediately before original CCDirector::drawScene() on real frames.
    void onRealFrameBegin(cocos2d::CCDirector* director);

    // Called inside CCEGLView::swapBuffers() after RTXRenderer::renderFrame()
    // and before ObsManager / CursorManager.
    void onRealFramePostRTX();

    bool isInSyntheticPresent() const { return m_inSyntheticPresent; }

    void notifyDiscontinuity();
    void onConfigChanged();
    void onGLContextReload(bool deleteHandles = true);
    void shutdown();

    bool isGenerating() const { return m_generating; }
    int activeMultiplier() const { return m_effectiveMult; }
    float realFps() const { return m_realFps; }
    float outputFps() const { return m_outputFps; }
    float lastFlowMs() const { return m_lastFlowMs; }
    bool isVsyncCapped() const { return m_vsyncCapped; }
    bool isBroken() const { return m_broken; }

private:
    FrameGenRenderer() = default;
    FrameGenRenderer(FrameGenRenderer const&) = delete;
    FrameGenRenderer& operator=(FrameGenRenderer const&) = delete;

    struct Target {
        GLuint fbo = 0;
        GLuint tex = 0;
        int w = 0;
        int h = 0;
    };

    struct PyramidProgram {
        GLuint id = 0;
        GLint texel = -1;
        GLint mode  = -1;
    };

    struct FlowProgram {
        GLuint id = 0;
        GLint texel      = -1;
        GLint searchStep = -1;
        GLint hasPrior   = -1;
        GLint hasCam     = -1;
        GLint useHdr     = -1;
        GLint passMode   = -1;
        GLint camFwdRow0 = -1;
        GLint camFwdRow1 = -1;
        GLint camBwdRow0 = -1;
        GLint camBwdRow1 = -1;
    };

    struct SynthProgram {
        GLuint id = 0;
        GLint texel      = -1;
        GLint t          = -1;
        GLint useHdr     = -1;
        GLint hudProtect = -1;
        GLint sharpness  = -1;
    };

    struct CameraTransform {
        float a = 1.f, b = 0.f, c = 0.f, d = 1.f, tx = 0.f, ty = 0.f;
    };

    static constexpr int kPyramidLevels = 3;

    bool shouldGenerate(cocos2d::CCDirector* director) const;
    int computeTargetMultiplier(FrameInterpConfig const& cfg) const;

    bool ensurePrograms();
    bool ensureTargets(int srcW, int srcH, Quality quality);
    bool makeTarget(Target& t, int w, int h, bool hdrFlow);
    void dropTarget(Target& t, bool deleteHandles = true);
    void releaseTargets(bool deleteHandles = true);
    void releaseAll(bool deleteHandles = true);

    void drawInto(Target const& t);
    void invalidateHistory();
    void cancelCycle();

    void buildPyramid(int idx);
    bool updateCameraMotion(cocos2d::CCDirector* director);
    void estimateFlow(Quality quality);
    void drawSynthesized(float t, GLint const* viewport, GLuint targetFbo);

    void syncAnimationInterval(cocos2d::CCDirector* director, bool wantScale, int mult);
    void restoreAnimationInterval(cocos2d::CCDirector* director);
    void syncFpsOverlay(bool show);
    void removeFpsOverlay();

    PyramidProgram m_pyrProg;
    FlowProgram    m_flowProg;
    SynthProgram   m_synthProg;

    GLuint m_vbo = 0;
    GLuint m_vao = 0;
    GLuint m_frameTex[2] = {0, 0};
    Target m_pyr[2][kPyramidLevels];
    Target m_flow[kPyramidLevels];
    Target m_flowSmooth;

    int m_srcW = 0;
    int m_srcH = 0;
    Quality m_targetQuality = Quality::Balanced;
    Quality m_lastFlowQuality = Quality::Balanced;
    bool m_useHdr = false;
    bool m_targetsReady = false;
    void const* m_contextToken = nullptr;

    std::array<GLint, 4> m_lastViewport{};
    void const* m_lastScene = nullptr;
    void const* m_lastCamLayer = nullptr;
    bool m_lastPaused = false;

    CameraTransform m_camCurr{};
    CameraTransform m_camPrev{};
    bool m_hasCamCurr = false;
    bool m_hasCamPrev = false;
    bool m_hasCamMotion = false;
    std::array<float, 3> m_camFwdRow0{1.f, 0.f, 0.f};
    std::array<float, 3> m_camFwdRow1{0.f, 1.f, 0.f};
    std::array<float, 3> m_camBwdRow0{1.f, 0.f, 0.f};
    std::array<float, 3> m_camBwdRow1{0.f, 1.f, 0.f};

    int m_currIdx = 0;
    bool m_hasHistory = false;
    bool m_hasFlow = false;
    bool m_broken = false;
    bool m_needInitialErrorCheck = true;
    bool m_generating = false;
    bool m_inSyntheticPresent = false;
    unsigned m_idleFrames = 0;

    // Interleaved cycle state: k = 1 drawn on real frame; k = 2..M on synthetic drawScene().
    int m_effectiveMult = 1;
    int m_cycleMult = 1;
    int m_synthNext = 0;
    void const* m_cycleScene = nullptr;
    bool m_cyclePaused = false;
    std::chrono::steady_clock::time_point m_cycleStart{};
    std::chrono::steady_clock::time_point m_realFrameStart{};
    std::chrono::steady_clock::time_point m_lastPresent{};
    std::chrono::steady_clock::time_point m_lastOverlayUpdate{};

    // Telemetry
    float m_realFrameMs = 0.f;
    float m_presentedFrameMs = 0.f;
    float m_realFps = 0.f;
    float m_outputFps = 0.f;
    float m_lastFlowMs = 0.f;
    float m_lastSynthSwapMs = 0.f;
    bool m_vsyncCapped = false;

    // Windows animation interval scaling without hooking setAnimationInterval.
    double m_baseInterval = 0.0;
    double m_lastAppliedInterval = 0.0;
    bool m_intervalScaled = false;

    // Optional OverlayManager live FPS badge (no Ref/WeakRef to avoid static dtor issues).
    cocos2d::CCNode* m_overlayNode = nullptr;
    cocos2d::CCLabelBMFont* m_overlayLabel = nullptr;
};

} // namespace paimon::frameinterp
