#include "SharedWorkloadBalancer.hpp"

#include <algorithm>
#include <cmath>

namespace paimon::engineopt {

namespace {
constexpr float kEmaAlpha     = 0.12f;
constexpr float kMaxValidMs   = 250.f; // drop alt-tab / pause spikes
constexpr float kGpuHeavyMs   = 4.5f;
constexpr float kGpuLightMs   = 2.0f;
constexpr int   kMinThreshold = 64;
constexpr int   kDefThreshold = 128;
constexpr int   kMaxThreshold = 384;
} // namespace

float SharedWorkloadBalancer::sanitizeMs(float ms) {
    if (!std::isfinite(ms) || ms < 0.f || ms > kMaxValidMs) return -1.f;
    return ms;
}

float SharedWorkloadBalancer::updateEma(float current, float sample) {
    if (sample < 0.f) return current;
    if (current <= 0.0001f) return sample;
    return current + (sample - current) * kEmaAlpha;
}

void SharedWorkloadBalancer::reset() {
    m_mainCpuMs      = 0.f;
    m_visibilityMs   = 0.f;
    m_workerMs       = 0.f;
    m_frameGenFlowMs = 0.f;
    m_totalFrameMs   = 0.f;
    m_gpuOverloadStreak = 0;
    m_gpuHeadroomStreak = 0;

    m_bottleneck.store(static_cast<int>(BottleneckState::Balanced), std::memory_order_relaxed);
    m_parallelThreshold.store(kDefThreshold, std::memory_order_relaxed);
    m_recommendedFlowCap.store(2, std::memory_order_relaxed);

    m_triggerSkipped.store(0, std::memory_order_relaxed);
    m_colorSkipped.store(0, std::memory_order_relaxed);
    m_opacitySkipped.store(0, std::memory_order_relaxed);
    m_emptyMoves.store(0, std::memory_order_relaxed);
    m_shaderBypasses.store(0, std::memory_order_relaxed);
    m_parallelObjs.store(0, std::memory_order_relaxed);
    m_parallelJobs.store(0, std::memory_order_relaxed);
    m_atlasSkipped.store(0, std::memory_order_relaxed);
    m_atlasPartial.store(0, std::memory_order_relaxed);
    m_atlasOrphan.store(0, std::memory_order_relaxed);
    m_atlasBytesSaved.store(0, std::memory_order_relaxed);

    m_pubMainCpuMs.store(0.f, std::memory_order_relaxed);
    m_pubVisibilityMs.store(0.f, std::memory_order_relaxed);
    m_pubWorkerMs.store(0.f, std::memory_order_relaxed);
    m_pubFrameGenFlowMs.store(0.f, std::memory_order_relaxed);
    m_pubTotalFrameMs.store(0.f, std::memory_order_relaxed);
    m_pubRealFps.store(0.f, std::memory_order_relaxed);
    m_pubTriggerSkipped.store(0, std::memory_order_relaxed);
    m_pubColorSkipped.store(0, std::memory_order_relaxed);
    m_pubOpacitySkipped.store(0, std::memory_order_relaxed);
    m_pubEmptyMoves.store(0, std::memory_order_relaxed);
    m_pubShaderBypasses.store(0, std::memory_order_relaxed);
    m_pubParallelObjs.store(0, std::memory_order_relaxed);
    m_pubParallelJobs.store(0, std::memory_order_relaxed);
    m_pubAtlasSkipped.store(0, std::memory_order_relaxed);
    m_pubAtlasPartial.store(0, std::memory_order_relaxed);
    m_pubAtlasOrphan.store(0, std::memory_order_relaxed);
    m_pubAtlasKbSaved.store(0, std::memory_order_relaxed);
}

void SharedWorkloadBalancer::reportMainCpuMs(float ms) {
    m_mainCpuMs = updateEma(m_mainCpuMs, sanitizeMs(ms));
}

void SharedWorkloadBalancer::reportVisibilityMs(float ms) {
    m_visibilityMs = updateEma(m_visibilityMs, sanitizeMs(ms));
}

void SharedWorkloadBalancer::reportWorkerMs(float ms) {
    m_workerMs = updateEma(m_workerMs, sanitizeMs(ms));
}

void SharedWorkloadBalancer::reportFrameGenFlowMs(float ms) {
    m_frameGenFlowMs = updateEma(m_frameGenFlowMs, sanitizeMs(ms));
}

void SharedWorkloadBalancer::reportTotalFrameMs(float ms) {
    m_totalFrameMs = updateEma(m_totalFrameMs, sanitizeMs(ms));
}

void SharedWorkloadBalancer::reportActiveWorkers(int workers) {
    m_activeWorkers = std::clamp(workers, 0, 8);
    m_pubActiveWorkers.store(m_activeWorkers, std::memory_order_relaxed);
}

void SharedWorkloadBalancer::endFrame(bool sharedLoadEnabled) {
    float const gpuCost = m_frameGenFlowMs;
    float const cpuMain = m_mainCpuMs + m_visibilityMs;
    BottleneckState state = BottleneckState::Balanced;

    if (sharedLoadEnabled) {
        if (gpuCost > 1.5f && gpuCost > cpuMain * 1.35f) {
            state = BottleneckState::GpuBound;
        } else if (cpuMain > 1.5f && cpuMain > gpuCost * 1.35f) {
            state = BottleneckState::CpuBound;
        }

        int threshold = kDefThreshold;
        if (state == BottleneckState::CpuBound) {
            threshold = kMinThreshold;
        } else if (cpuMain > 0.f && cpuMain < 2.0f) {
            threshold = kMaxThreshold;
        }
        m_parallelThreshold.store(threshold, std::memory_order_relaxed);

        // Hysteresis for FrameGen flow quality cap so targets never thrash.
        int curCap = m_recommendedFlowCap.load(std::memory_order_relaxed);
        if (gpuCost > kGpuHeavyMs) {
            ++m_gpuOverloadStreak;
            m_gpuHeadroomStreak = 0;
            if (m_gpuOverloadStreak >= 12 && curCap > 0) {
                --curCap;
                m_gpuOverloadStreak = 0;
            }
        } else if (gpuCost > 0.f && gpuCost < kGpuLightMs) {
            ++m_gpuHeadroomStreak;
            m_gpuOverloadStreak = 0;
            if (m_gpuHeadroomStreak >= 60 && curCap < 2) {
                ++curCap;
                m_gpuHeadroomStreak = 0;
            }
        } else {
            m_gpuOverloadStreak = 0;
            m_gpuHeadroomStreak = 0;
        }
        m_recommendedFlowCap.store(curCap, std::memory_order_relaxed);
    } else {
        m_parallelThreshold.store(kDefThreshold, std::memory_order_relaxed);
        m_recommendedFlowCap.store(2, std::memory_order_relaxed);
    }

    m_bottleneck.store(static_cast<int>(state), std::memory_order_relaxed);

    float const fps = (m_totalFrameMs > 0.2f && std::isfinite(m_totalFrameMs))
        ? std::clamp(1000.f / m_totalFrameMs, 0.f, 2400.f)
        : 0.f;

    m_pubMainCpuMs.store(m_mainCpuMs, std::memory_order_relaxed);
    m_pubVisibilityMs.store(m_visibilityMs, std::memory_order_relaxed);
    m_pubWorkerMs.store(m_workerMs, std::memory_order_relaxed);
    m_pubFrameGenFlowMs.store(m_frameGenFlowMs, std::memory_order_relaxed);
    m_pubTotalFrameMs.store(m_totalFrameMs, std::memory_order_relaxed);
    m_pubRealFps.store(fps, std::memory_order_relaxed);

    m_pubTriggerSkipped.store(m_triggerSkipped.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    m_pubColorSkipped.store(m_colorSkipped.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    m_pubOpacitySkipped.store(m_opacitySkipped.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    m_pubEmptyMoves.store(m_emptyMoves.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    m_pubShaderBypasses.store(m_shaderBypasses.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    m_pubParallelObjs.store(m_parallelObjs.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    m_pubParallelJobs.store(m_parallelJobs.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    m_pubAtlasSkipped.store(m_atlasSkipped.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    m_pubAtlasPartial.store(m_atlasPartial.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    m_pubAtlasOrphan.store(m_atlasOrphan.exchange(0, std::memory_order_relaxed), std::memory_order_relaxed);
    uint64_t const bytesSaved = m_atlasBytesSaved.exchange(0, std::memory_order_relaxed);
    m_pubAtlasKbSaved.store(static_cast<uint32_t>(std::min<uint64_t>(bytesSaved / 1024u, UINT32_MAX)), std::memory_order_relaxed);
}

FrameTelemetrySnapshot SharedWorkloadBalancer::snapshot() const {
    FrameTelemetrySnapshot s;
    s.mainCpuMs                = m_pubMainCpuMs.load(std::memory_order_relaxed);
    s.visibilityMs             = m_pubVisibilityMs.load(std::memory_order_relaxed);
    s.workerParallelMs         = m_pubWorkerMs.load(std::memory_order_relaxed);
    s.frameGenFlowMs           = m_pubFrameGenFlowMs.load(std::memory_order_relaxed);
    s.totalFrameMs             = m_pubTotalFrameMs.load(std::memory_order_relaxed);
    s.realFps                  = m_pubRealFps.load(std::memory_order_relaxed);
    s.bottleneck               = m_bottleneck.load(std::memory_order_relaxed);
    s.activeWorkers            = m_pubActiveWorkers.load(std::memory_order_relaxed);
    s.parallelThreshold        = m_parallelThreshold.load(std::memory_order_relaxed);
    s.recommendedFlowCap       = m_recommendedFlowCap.load(std::memory_order_relaxed);
    s.triggerOpsSkipped        = m_pubTriggerSkipped.load(std::memory_order_relaxed);
    s.colorUpdatesSkipped      = m_pubColorSkipped.load(std::memory_order_relaxed);
    s.opacityUpdatesSkipped    = m_pubOpacitySkipped.load(std::memory_order_relaxed);
    s.emptyMovesSkipped        = m_pubEmptyMoves.load(std::memory_order_relaxed);
    s.neutralShaderBypasses    = m_pubShaderBypasses.load(std::memory_order_relaxed);
    s.parallelObjectsProcessed = m_pubParallelObjs.load(std::memory_order_relaxed);
    s.parallelJobsRun          = m_pubParallelJobs.load(std::memory_order_relaxed);
    s.atlasUploadsSkipped      = m_pubAtlasSkipped.load(std::memory_order_relaxed);
    s.atlasPartialUploads      = m_pubAtlasPartial.load(std::memory_order_relaxed);
    s.atlasOrphanUploads       = m_pubAtlasOrphan.load(std::memory_order_relaxed);
    s.atlasKbSaved             = m_pubAtlasKbSaved.load(std::memory_order_relaxed);
    return s;
}

} // namespace paimon::engineopt
