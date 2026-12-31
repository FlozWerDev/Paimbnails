#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <vector>

namespace paimon::engineopt {

// Persistent low-latency work-stealing pool for pure-POD SoA engine tasks.
// ZERO Cocos2d-x / OpenGL / FMOD calls are permitted inside job callbacks.
//
// Design:
// - Main thread participates as worker 0 (zero wasted core, deadlock-free).
// - Zero heap allocations per parallelFor() dispatch.
// - Atomic dynamic chunk claiming balances P-cores / E-cores automatically.
// - Hybrid wake: short spin while hot, condition_variable park when idle.
class EngineWorkPool {
public:
    using RangeFn = void (*)(void* ctx, size_t begin, size_t end, size_t workerIndex);

    EngineWorkPool() = default;
    ~EngineWorkPool();

    EngineWorkPool(EngineWorkPool const&) = delete;
    EngineWorkPool& operator=(EngineWorkPool const&) = delete;

    // Configures worker thread count (0 = single-threaded inline execution).
    // Safe to call repeatedly; idempotent when count is unchanged.
    void configure(int workerCount);

    // Joins all workers cleanly. Must be called before process/static teardown.
    void shutdown();

    int workerCount() const {
        return m_workerCount.load(std::memory_order_acquire);
    }

    bool isActive() const {
        return m_workerCount.load(std::memory_order_acquire) > 0
            && !m_stopping.load(std::memory_order_acquire);
    }

    // Executes fn(begin, end, workerIndex) over [0, count) using workers + main.
    // Re-entrant calls (or small counts) execute inline with zero overhead.
    template <typename Fn>
    void parallelFor(size_t count, size_t minChunk, Fn&& fn) {
        if (count == 0) return;
        size_t const chunk = (minChunk == 0) ? 1 : minChunk;

        using FnObj = std::remove_reference_t<Fn>;
        auto thunk = +[](void* ctx, size_t b, size_t e, size_t w) {
            (*static_cast<FnObj*>(ctx))(b, e, w);
        };
        if (count <= chunk || !isActive()) {
            fn(size_t{0}, count, size_t{0});
            return;
        }
        dispatchParallelFor(count, chunk, thunk, static_cast<void*>(std::addressof(fn)));
    }

    // Optional single fire-and-wait background task on worker 1 (used for
    // level index prebuilds without stalling main thread).
    using VoidFn = void (*)(void* ctx);

    void markHot();

    uint64_t totalDispatches() const {
        return m_totalDispatches.load(std::memory_order_relaxed);
    }

private:
    struct alignas(64) JobState {
        std::atomic<uint64_t> epoch{0};
        std::atomic<size_t>   nextIndex{0};
        std::atomic<int>      remainingWorkers{0};
        size_t                totalCount = 0;
        size_t                chunkSize  = 64;
        RangeFn               fn         = nullptr;
        void*                 ctx        = nullptr;
    };

    void dispatchParallelFor(size_t count, size_t chunkSize, RangeFn fn, void* ctx);
    void workerLoop(size_t workerIndex, uint64_t startEpoch);
    void runChunks(size_t workerIndex, uint64_t observedEpoch);

    alignas(64) JobState m_job;
    alignas(64) std::atomic<bool>     m_dispatchBusy{false};
    alignas(64) std::atomic<bool>     m_stopping{false};
    alignas(64) std::atomic<int>      m_workerCount{0};
    alignas(64) std::atomic<int>      m_sleepingWorkers{0};
    alignas(64) std::atomic<bool>     m_hot{false};
    alignas(64) std::atomic<uint64_t> m_totalDispatches{0};

    std::mutex              m_lifecycleMutex;
    std::mutex              m_wakeMutex;
    std::condition_variable m_wakeCv;
    std::mutex              m_doneMutex;
    std::condition_variable m_doneCv;
    std::vector<std::thread> m_workers;
};

} // namespace paimon::engineopt
