#pragma once

#include <atomic>
#include <cstdint>

namespace paimon::engineopt {

enum class BottleneckState : int {
    Balanced = 0,
    CpuBound = 1,
    GpuBound = 2,
};

struct FrameTelemetrySnapshot {
    float mainCpuMs         = 0.f;
    float visibilityMs      = 0.f;
    float workerParallelMs  = 0.f;
    float frameGenFlowMs    = 0.f;
    float totalFrameMs      = 0.f;
    float realFps           = 0.f;
    int   bottleneck        = static_cast<int>(BottleneckState::Balanced);
    int   activeWorkers     = 0;
    int   parallelThreshold = 128;
    int   recommendedFlowCap = 2; // max Quality enum allowed (0=Perf, 1=Bal, 2=Ultra)

    uint32_t triggerOpsSkipped        = 0;
    uint32_t colorUpdatesSkipped      = 0;
    uint32_t opacityUpdatesSkipped    = 0;
    uint32_t emptyMovesSkipped        = 0;
    uint32_t neutralShaderBypasses    = 0;
    uint32_t parallelObjectsProcessed = 0;
    uint32_t parallelJobsRun          = 0;
    uint32_t atlasUploadsSkipped      = 0;
    uint32_t atlasPartialUploads      = 0;
    uint32_t atlasOrphanUploads       = 0;
    uint32_t atlasKbSaved             = 0;
};

// Pure-C++ rolling EMA balancer coordinating Main CPU, Worker Pool, and GPU
// (including FrameGen optical flow budget) so neither side starves the other.
class SharedWorkloadBalancer {
public:
    SharedWorkloadBalancer() = default;

    void reset();

    void reportMainCpuMs(float ms);
    void reportVisibilityMs(float ms);
    void reportWorkerMs(float ms);
    void reportFrameGenFlowMs(float ms);
    void reportTotalFrameMs(float ms);
    void reportActiveWorkers(int workers);

    // Per-frame optimization counters (accumulated on main/hook threads).
    void addTriggerOpsSkipped(uint32_t n = 1)     { m_triggerSkipped.fetch_add(n, std::memory_order_relaxed); }
    void addColorUpdatesSkipped(uint32_t n = 1)   { m_colorSkipped.fetch_add(n, std::memory_order_relaxed); }
    void addOpacityUpdatesSkipped(uint32_t n = 1) { m_opacitySkipped.fetch_add(n, std::memory_order_relaxed); }
    void addEmptyMovesSkipped(uint32_t n = 1)     { m_emptyMoves.fetch_add(n, std::memory_order_relaxed); }
    void addNeutralShaderBypasses(uint32_t n = 1) { m_shaderBypasses.fetch_add(n, std::memory_order_relaxed); }
    void addParallelObjects(uint32_t n = 1)       { m_parallelObjs.fetch_add(n, std::memory_order_relaxed); }
    void addParallelJobsRun(uint32_t n = 1)       { m_parallelJobs.fetch_add(n, std::memory_order_relaxed); }
    void addAtlasUploadSkipped(size_t bytesSaved) {
        m_atlasSkipped.fetch_add(1, std::memory_order_relaxed);
        m_atlasBytesSaved.fetch_add(static_cast<uint64_t>(bytesSaved), std::memory_order_relaxed);
    }
    void addAtlasPartialUpload(size_t bytesSaved) {
        m_atlasPartial.fetch_add(1, std::memory_order_relaxed);
        m_atlasBytesSaved.fetch_add(static_cast<uint64_t>(bytesSaved), std::memory_order_relaxed);
    }
    void addAtlasOrphanUpload() {
        m_atlasOrphan.fetch_add(1, std::memory_order_relaxed);
    }

    // Call once per rendered frame to update bottleneck state, publish
    // lock-free snapshot for UI/overlay, and roll per-frame counters.
    void endFrame(bool sharedLoadEnabled);

    BottleneckState bottleneck() const {
        return static_cast<BottleneckState>(m_bottleneck.load(std::memory_order_relaxed));
    }

    int parallelThreshold() const {
        return m_parallelThreshold.load(std::memory_order_relaxed);
    }

    // Advises FrameGenRenderer (0=Performance, 1=Balanced, 2=Ultra) when GPU is saturated.
    int recommendedFlowQualityCap() const {
        return m_recommendedFlowCap.load(std::memory_order_relaxed);
    }

    FrameTelemetrySnapshot snapshot() const;

private:
    static float sanitizeMs(float ms);
    static float updateEma(float current, float sample);

    float m_mainCpuMs      = 0.f;
    float m_visibilityMs   = 0.f;
    float m_workerMs       = 0.f;
    float m_frameGenFlowMs = 0.f;
    float m_totalFrameMs   = 0.f;
    int   m_activeWorkers  = 0;

    std::atomic<int> m_bottleneck{static_cast<int>(BottleneckState::Balanced)};
    std::atomic<int> m_parallelThreshold{128};
    std::atomic<int> m_recommendedFlowCap{2};

    std::atomic<uint32_t> m_triggerSkipped{0};
    std::atomic<uint32_t> m_colorSkipped{0};
    std::atomic<uint32_t> m_opacitySkipped{0};
    std::atomic<uint32_t> m_emptyMoves{0};
    std::atomic<uint32_t> m_shaderBypasses{0};
    std::atomic<uint32_t> m_parallelObjs{0};
    std::atomic<uint32_t> m_parallelJobs{0};
    std::atomic<uint32_t> m_atlasSkipped{0};
    std::atomic<uint32_t> m_atlasPartial{0};
    std::atomic<uint32_t> m_atlasOrphan{0};
    std::atomic<uint64_t> m_atlasBytesSaved{0};

    // Published snapshot fields (single writer on main thread, readers atomic).
    std::atomic<float>    m_pubMainCpuMs{0.f};
    std::atomic<float>    m_pubVisibilityMs{0.f};
    std::atomic<float>    m_pubWorkerMs{0.f};
    std::atomic<float>    m_pubFrameGenFlowMs{0.f};
    std::atomic<float>    m_pubTotalFrameMs{0.f};
    std::atomic<float>    m_pubRealFps{0.f};
    std::atomic<uint32_t> m_pubTriggerSkipped{0};
    std::atomic<uint32_t> m_pubColorSkipped{0};
    std::atomic<uint32_t> m_pubOpacitySkipped{0};
    std::atomic<uint32_t> m_pubEmptyMoves{0};
    std::atomic<uint32_t> m_pubShaderBypasses{0};
    std::atomic<uint32_t> m_pubParallelObjs{0};
    std::atomic<uint32_t> m_pubParallelJobs{0};
    std::atomic<uint32_t> m_pubAtlasSkipped{0};
    std::atomic<uint32_t> m_pubAtlasPartial{0};
    std::atomic<uint32_t> m_pubAtlasOrphan{0};
    std::atomic<uint32_t> m_pubAtlasKbSaved{0};
    std::atomic<int>      m_pubActiveWorkers{0};

    int m_gpuOverloadStreak = 0;
    int m_gpuHeadroomStreak = 0;
};

} // namespace paimon::engineopt
