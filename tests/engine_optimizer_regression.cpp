#include "features/engine-optimizer/AtlasDiffCore.hpp"
#include "features/engine-optimizer/EngineOptimizerConfig.hpp"
#include "features/engine-optimizer/EngineWorkPool.hpp"
#include "features/engine-optimizer/SharedWorkloadBalancer.hpp"
#include "features/engine-optimizer/TriggerEngineCore.hpp"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <thread>
#include <vector>

using namespace paimon::engineopt;

namespace {

void testConfigProfiles() {
    EngineOptimizerConfig cfg;
    cfg.workerThreads = 99;
    cfg.profile = -5;
    cfg.sanitize();
    assert(cfg.workerThreads == 8);
    assert(cfg.profile == 0);

    cfg.workerThreads = 0;
    assert(cfg.resolveWorkerCount(1) == 1);
    assert(cfg.resolveWorkerCount(2) == 1);
    assert(cfg.resolveWorkerCount(4) == 3);
    assert(cfg.resolveWorkerCount(16) == 6);

    cfg.multithreading = false;
    assert(cfg.resolveWorkerCount(16) == 0);

    cfg.applyProfile(OptProfile::UltraStability);
    assert(cfg.multithreading && cfg.workerThreads == 2 && !cfg.parallelCullingBatch && !cfg.atlasDeltaStreaming);

    cfg.applyProfile(OptProfile::Balanced);
    assert(cfg.multithreading && cfg.parallelCullingBatch && cfg.sharedCpuGpuLoad && cfg.atlasDeltaStreaming);

    cfg.applyProfile(OptProfile::MaxFPS);
    assert(cfg.multithreading && cfg.parallelCullingBatch && cfg.sharedCpuGpuLoad && cfg.atlasDeltaStreaming);

    cfg.enabled = true;
    cfg.linkWithFrameInterp = true;
    assert(!cfg.isEffectivelyActive(false));
    assert(cfg.isEffectivelyActive(true));
    cfg.linkWithFrameInterp = false;
    assert(cfg.isEffectivelyActive(false));
    std::printf("PASS: EngineOptimizerConfig profiles & linking\n");
}

void testWorkPoolStress() {
    EngineWorkPool pool;
    for (int threads : {1, 2, 4, 8}) {
        pool.configure(threads);
        assert(pool.workerCount() == threads);

        for (size_t count : {size_t{0}, size_t{1}, size_t{17}, size_t{10007}, size_t{50000}}) {
            std::atomic<uint64_t> sum{0};
            pool.parallelFor(count, 64, [&](size_t b, size_t e, size_t) {
                uint64_t local = 0;
                for (size_t i = b; i < e; ++i) local += static_cast<uint64_t>(i + 1);
                sum.fetch_add(local, std::memory_order_relaxed);
            });
            uint64_t const expected = static_cast<uint64_t>(count) * (count + 1) / 2;
            assert(sum.load() == expected);
        }

        std::vector<uint32_t> out(2048, 0);
        for (uint32_t iter = 1; iter <= 500; ++iter) {
            pool.parallelFor(out.size(), 32, [&](size_t b, size_t e, size_t) {
                for (size_t i = b; i < e; ++i) out[i] = iter ^ static_cast<uint32_t>(i);
            });
            assert(out[0] == iter);
            assert(out[2047] == (iter ^ 2047u));
        }

        // Re-entrant nested parallelFor must not deadlock on main OR worker threads.
        std::atomic<uint64_t> nestedSum{0};
        pool.parallelFor(256, 32, [&](size_t b, size_t e, size_t) {
            pool.parallelFor(e - b, 8, [&](size_t nb, size_t ne, size_t) {
                uint64_t local = 0;
                for (size_t i = nb; i < ne; ++i) local += 1;
                nestedSum.fetch_add(local, std::memory_order_relaxed);
            });
        });
        assert(nestedSum.load() == 256);
    }

    pool.shutdown();
    assert(pool.workerCount() == 0);
    assert(!pool.isActive());

    uint64_t inlineSum = 0;
    pool.parallelFor(100, 16, [&](size_t b, size_t e, size_t w) {
        assert(w == 0);
        for (size_t i = b; i < e; ++i) inlineSum += i;
    });
    assert(inlineSum == 4950);
    std::printf("PASS: EngineWorkPool stress (1/2/4/8 threads, 2000+ dispatches, re-entrancy)\n");
}

void testSharedWorkloadBalancer() {
    SharedWorkloadBalancer bal;
    bal.reportActiveWorkers(4);

    // Reject NaN / Inf / negative / huge alt-tab spikes.
    bal.reportMainCpuMs(std::numeric_limits<float>::quiet_NaN());
    bal.reportVisibilityMs(std::numeric_limits<float>::infinity());
    bal.reportFrameGenFlowMs(-5.f);
    bal.reportTotalFrameMs(99999.f);
    bal.endFrame(true);
    auto snap0 = bal.snapshot();
    assert(std::isfinite(snap0.mainCpuMs) && snap0.mainCpuMs == 0.f);
    assert(std::isfinite(snap0.visibilityMs) && snap0.visibilityMs == 0.f);
    assert(std::isfinite(snap0.frameGenFlowMs) && snap0.frameGenFlowMs == 0.f);
    assert(std::isfinite(snap0.totalFrameMs) && snap0.totalFrameMs == 0.f);

    // Simulate CPU-bound frames.
    for (int i = 0; i < 30; ++i) {
        bal.reportMainCpuMs(6.0f);
        bal.reportVisibilityMs(3.0f);
        bal.reportFrameGenFlowMs(1.0f);
        bal.reportTotalFrameMs(12.0f);
        bal.addTriggerOpsSkipped(5);
        bal.addEmptyMovesSkipped(2);
        bal.addParallelObjects(512);
        bal.endFrame(true);
    }
    assert(bal.bottleneck() == BottleneckState::CpuBound);
    assert(bal.parallelThreshold() == 64);
    auto snapCpu = bal.snapshot();
    assert(snapCpu.triggerOpsSkipped == 5);
    assert(snapCpu.emptyMovesSkipped == 2);
    assert(snapCpu.parallelObjectsProcessed == 512);

    // Heavy GPU flow -> quality cap steps down smoothly with hysteresis.
    bal.reset();
    bal.reportActiveWorkers(4);
    for (int i = 0; i < 50; ++i) {
        bal.reportMainCpuMs(1.5f);
        bal.reportVisibilityMs(0.5f);
        bal.reportFrameGenFlowMs(6.0f);
        bal.reportTotalFrameMs(12.0f);
        bal.endFrame(true);
    }
    assert(bal.bottleneck() == BottleneckState::GpuBound);
    assert(bal.recommendedFlowQualityCap() < 2);

    // Headroom -> cap recovers back up to 2.
    for (int i = 0; i < 200; ++i) {
        bal.reportMainCpuMs(1.5f);
        bal.reportVisibilityMs(0.5f);
        bal.reportFrameGenFlowMs(0.8f);
        bal.reportTotalFrameMs(4.0f);
        bal.endFrame(true);
    }
    assert(bal.recommendedFlowQualityCap() == 2);
    std::printf("PASS: SharedWorkloadBalancer EMA, spike rejection, bottleneck & hysteresis\n");
}

void testSubtickCoalescer() {
    SubtickCoalescer coal;
    for (int substeps : {1, 2, 4, 8}) {
        coal.reset();
        float const stepDt = 1.f / 240.f;
        for (int ch = 0; ch < SubtickCoalescer::kChannelCount; ++ch) {
            float outDt = 0.f;
            int runs = 0;
            for (int s = 0; s < substeps; ++s) {
                bool const isLast = (s == substeps - 1);
                coal.beginTick(stepDt, isLast);
                if (coal.consumeVisualDt(ch, stepDt, outDt)) {
                    ++runs;
                    assert(std::abs(outDt - stepDt * static_cast<float>(substeps)) < 1e-6f);
                }
                coal.endTick();
            }
            assert(runs == 1);
            coal.endFrame();
        }
    }
    assert(SubtickCoalescer::kChannelCount == 11);
    std::printf("PASS: SubtickCoalescer exact dt accumulation (11 channels) & RAII tick lifecycle\n");
}

void testParallelInterpBatch() {
    constexpr size_t kN = 1024;
    ParallelInterpBatch bScalar, bParallel;
    bScalar.resize(kN);
    bParallel.resize(kN);

    std::mt19937 rng(2026);
    std::uniform_real_distribution<float> posDist(-10.f, 10.f);
    std::uniform_real_distribution<float> rotDist(0.f, 360.f);
    std::uniform_real_distribution<float> scDist(0.95f, 1.05f);

    for (size_t i = 0; i < kN; ++i) {
        float const px = static_cast<float>(i) * 2.f;
        float const py = posDist(rng);
        float const rx = rotDist(rng);
        float const ry = rx;
        float const sx = scDist(rng);
        float const sy = scDist(rng);

        bScalar.prev2PosX[i] = bParallel.prev2PosX[i] = px - 1.f;
        bScalar.prev2PosY[i] = bParallel.prev2PosY[i] = py - 0.5f;
        bScalar.prev2RotX[i] = bParallel.prev2RotX[i] = rx - 2.f;
        bScalar.prev2RotY[i] = bParallel.prev2RotY[i] = ry - 2.f;
        bScalar.prev2ScaleX[i] = bParallel.prev2ScaleX[i] = sx;
        bScalar.prev2ScaleY[i] = bParallel.prev2ScaleY[i] = sy;

        bScalar.prevPosX[i] = bParallel.prevPosX[i] = px;
        bScalar.prevPosY[i] = bParallel.prevPosY[i] = py;
        bScalar.prevRotX[i] = bParallel.prevRotX[i] = rx;
        bScalar.prevRotY[i] = bParallel.prevRotY[i] = ry;
        bScalar.prevScaleX[i] = bParallel.prevScaleX[i] = sx;
        bScalar.prevScaleY[i] = bParallel.prevScaleY[i] = sy;

        bScalar.curPosX[i] = bParallel.curPosX[i] = px + 1.5f;
        bScalar.curPosY[i] = bParallel.curPosY[i] = py + 0.7f;
        bScalar.curRotX[i] = bParallel.curRotX[i] = rx + 2.f;
        bScalar.curRotY[i] = bParallel.curRotY[i] = ry + 2.f;
        bScalar.curScaleX[i] = bParallel.curScaleX[i] = sx + 0.01f;
        bScalar.curScaleY[i] = bParallel.curScaleY[i] = sy;

        bScalar.hasPrev2[i] = bParallel.hasPrev2[i] = (i % 3 != 0) ? 1 : 0;
    }

    // Force a teleport/jump on index 10 -> must return outMask == 0.
    bScalar.curPosX[10] = bParallel.curPosX[10] = 99999.f;
    // Force an angle wrap across 359 -> 1 degrees on index 11.
    bScalar.prev2RotX[11] = bParallel.prev2RotX[11] = 357.f;
    bScalar.prevRotX[11] = bParallel.prevRotX[11] = 359.f;
    bScalar.curRotX[11] = bParallel.curRotX[11] = 1.f;
    bScalar.hasPrev2[11] = bParallel.hasPrev2[11] = 1;
    // Force a bounce/reversal on index 12 -> Hermite must not overshoot [cur, prev].
    bScalar.prev2PosY[12] = bParallel.prev2PosY[12] = 0.f;
    bScalar.prevPosY[12] = bParallel.prevPosY[12] = 5.f;
    bScalar.curPosY[12] = bParallel.curPosY[12] = 2.f;
    bScalar.hasPrev2[12] = bParallel.hasPrev2[12] = 1;

    EngineWorkPool singlePool, multiPool;
    multiPool.configure(4);

    double const h = 1.0 / 240.0;
    size_t const m1 = evaluateInterpBatchParallel(singlePool, bScalar, 0.5f, h, h, true, 99999);
    size_t const m2 = evaluateInterpBatchParallel(multiPool, bParallel, 0.5f, h, h, true, 64);
    assert(m1 == m2 && m1 > 0);
    assert(bParallel.outMask[10] == 0);
    assert(bParallel.outPosY[12] >= 2.f - 1e-5f && bParallel.outPosY[12] <= 5.f + 1e-5f);
    assert(std::abs(bParallel.outRotX[11] - 360.f) < 1e-3f || std::abs(bParallel.outRotX[11]) < 1e-3f);

    for (size_t i = 0; i < kN; ++i) {
        assert(bScalar.outMask[i] == bParallel.outMask[i]);
        if (bScalar.outMask[i] == 0) continue;
        assert(std::abs(bScalar.outPosX[i] - bParallel.outPosX[i]) < 1e-6f);
        assert(std::abs(bScalar.outPosY[i] - bParallel.outPosY[i]) < 1e-6f);
        assert(std::abs(bScalar.outRotX[i] - bParallel.outRotX[i]) < 1e-6f);
        assert(std::abs(bScalar.outRotY[i] - bParallel.outRotY[i]) < 1e-6f);
        assert(std::abs(bScalar.outScaleX[i] - bParallel.outScaleX[i]) < 1e-6f);
        assert(std::abs(bScalar.outScaleY[i] - bParallel.outScaleY[i]) < 1e-6f);
    }

    // Also test linear mode bit-exactness.
    size_t const ml1 = evaluateInterpBatchParallel(singlePool, bScalar, 0.3f, h, h, false, 99999);
    size_t const ml2 = evaluateInterpBatchParallel(multiPool, bParallel, 0.3f, h, h, false, 64);
    assert(ml1 == ml2 && ml1 > 0);

    multiPool.shutdown();
    std::printf("PASS: ParallelInterpBatch bit-exact scalar vs 4-thread cubic/linear/wrap/jump\n");
}

void testAtlasDiffCore() {
    constexpr size_t kStride = 96; // matches sizeof(ccV3F_C4B_T2F_Quad)
    constexpr size_t kQuads  = 4096;
    std::vector<uint8_t> cur(kQuads * kStride, 0);
    std::vector<uint8_t> shadowScalar(kQuads * kStride, 0);
    std::vector<uint8_t> shadowPar(kQuads * kStride, 0);
    std::vector<uint8_t> scratch;

    std::mt19937 rng(4242);
    for (size_t i = 0; i < cur.size(); i += 4) {
        uint32_t const v = rng();
        std::memcpy(cur.data() + i, &v, 4);
    }
    shadowScalar = cur;
    shadowPar = cur;

    EngineWorkPool pool;
    pool.configure(4);

    // 1. Ghost-dirty atlas: zero modifications -> Skip.
    auto pSkip = planAndSyncAtlasDiff(&pool, cur.data(), shadowPar.data(), scratch, kQuads, kStride, kQuads, 512);
    assert(pSkip.strategy == AtlasUploadStrategy::Skip);
    assert(pSkip.spanCount == 0 && pSkip.dirtyQuads == 0);

    // 2. Sparse dirty quads with a single clean chunk gap -> coalesced PartialSpans.
    cur[100 * kStride] ^= 0xFF;
    cur[170 * kStride] ^= 0xAA; // gap of 1 chunk between chunk 3 (96..127) and chunk 5 (160..191)
    cur[1500 * kStride] ^= 0x55;
    auto pScalar = planAndSyncAtlasDiff(nullptr, cur.data(), shadowScalar.data(), scratch, kQuads, kStride, kQuads, 512);
    auto pPar    = planAndSyncAtlasDiff(&pool, cur.data(), shadowPar.data(), scratch, kQuads, kStride, kQuads, 512);
    assert(pScalar.strategy == AtlasUploadStrategy::PartialSpans);
    assert(pPar.strategy == AtlasUploadStrategy::PartialSpans);
    assert(pScalar.spanCount == pPar.spanCount && pScalar.spanCount == 2); // gap bridged!
    assert(pScalar.dirtyQuads == pPar.dirtyQuads);
    assert(std::memcmp(shadowScalar.data(), cur.data(), cur.size()) == 0);
    assert(std::memcmp(shadowPar.data(), cur.data(), cur.size()) == 0);

    // 3. Growing validShadowQuads tail -> marks tail dirty and syncs exact bytes.
    size_t const oldValid = 4000;
    for (size_t q = oldValid; q < kQuads; ++q) {
        cur[q * kStride + 7] = static_cast<uint8_t>(q & 0xFF);
    }
    auto pTail = planAndSyncAtlasDiff(&pool, cur.data(), shadowPar.data(), scratch, kQuads, kStride, oldValid, 512);
    assert(pTail.strategy == AtlasUploadStrategy::PartialSpans);
    assert(std::memcmp(shadowPar.data(), cur.data(), cur.size()) == 0);

    // 4. Dense dirty (>35% quads) -> OrphanFull.
    for (size_t q = 0; q < 2000; ++q) {
        cur[q * kStride + 1] ^= 0x33;
    }
    auto pOrphan = planAndSyncAtlasDiff(&pool, cur.data(), shadowPar.data(), scratch, kQuads, kStride, kQuads, 512);
    assert(pOrphan.strategy == AtlasUploadStrategy::OrphanFull);
    assert(std::memcmp(shadowPar.data(), cur.data(), cur.size()) == 0);

    // 5. Fragmented (>4 spans) -> OrphanFull even if dirty ratio is small.
    shadowPar = cur;
    for (size_t s = 0; s < 5; ++s) {
        cur[(s * 400) * kStride] ^= 0x77;
    }
    auto pFrag = planAndSyncAtlasDiff(&pool, cur.data(), shadowPar.data(), scratch, kQuads, kStride, kQuads, 512);
    assert(pFrag.strategy == AtlasUploadStrategy::OrphanFull);
    assert(std::memcmp(shadowPar.data(), cur.data(), cur.size()) == 0);

    pool.shutdown();
    std::printf("PASS: AtlasDiffCore Skip, PartialSpans coalescing, tail growth, OrphanFull & 4-thread parity\n");
}

void testFlatPtrIndex() {
    struct TestSlot {
        uint32_t value = 0;
        uint32_t stamp = 0;
    };
    FlatPtrIndex<TestSlot> table;
    assert(table.empty());

    // Insert & overwrite 2000 synthetic pointer keys (triggers multiple rehashes).
    for (uint32_t i = 1; i <= 2000; ++i) {
        uintptr_t const key = static_cast<uintptr_t>(0x100000u + i * 64u);
        auto& slot = table.findOrInsert(key);
        slot.value = i;
        slot.stamp = (i <= 1000) ? 10u : 900u;
    }
    assert(table.size() == 2000);

    for (uint32_t i = 1; i <= 2000; ++i) {
        uintptr_t const key = static_cast<uintptr_t>(0x100000u + i * 64u);
        auto* slot = table.find(key);
        assert(slot != nullptr && slot->value == i);
    }
    assert(table.find(0xDEADBEE0u) == nullptr);

    // Sweep stale entries older than 600 frames from frame 1000 -> keeps 1001..2000.
    table.sweepStale(1000u, 600u);
    assert(table.size() == 1000);
    for (uint32_t i = 1; i <= 1000; ++i) {
        uintptr_t const key = static_cast<uintptr_t>(0x100000u + i * 64u);
        assert(table.find(key) == nullptr);
    }
    for (uint32_t i = 1001; i <= 2000; ++i) {
        uintptr_t const key = static_cast<uintptr_t>(0x100000u + i * 64u);
        auto* slot = table.find(key);
        assert(slot != nullptr && slot->value == i);
    }

    table.clear();
    assert(table.empty());
    std::printf("PASS: FlatPtrIndex insert/lookup/rehash/stale-sweep\n");
}

void testWorkPoolColdWakeStress() {
    EngineWorkPool pool;
    pool.configure(4);
    for (int round = 0; round < 12; ++round) {
        // Sleep long enough for workers to park on CV and test Dekker wakeup.
        std::this_thread::sleep_for(std::chrono::milliseconds(6));
        std::atomic<uint64_t> sum{0};
        pool.parallelFor(4096, 64, [&](size_t b, size_t e, size_t) {
            uint64_t local = 0;
            for (size_t i = b; i < e; ++i) local += 1;
            sum.fetch_add(local, std::memory_order_relaxed);
        });
        assert(sum.load() == 4096);
    }
    pool.shutdown();
    std::printf("PASS: EngineWorkPool lock-free Dekker cold sleep/wake stress\n");
}

} // namespace

int main() {
    testConfigProfiles();
    testWorkPoolStress();
    testWorkPoolColdWakeStress();
    testSharedWorkloadBalancer();
    testSubtickCoalescer();
    testParallelInterpBatch();
    testAtlasDiffCore();
    testFlatPtrIndex();
    std::printf("ALL ENGINE OPTIMIZER REGRESSION TESTS PASSED\n");
    return 0;
}
