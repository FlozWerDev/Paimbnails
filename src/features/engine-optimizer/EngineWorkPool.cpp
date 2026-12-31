#include "EngineWorkPool.hpp"

#include <algorithm>
#include <chrono>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#define PAIM_CPU_PAUSE() _mm_pause()
#elif defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
#if defined(_MSC_VER)
#define PAIM_CPU_PAUSE() __yield()
#else
#define PAIM_CPU_PAUSE() __asm__ volatile("yield" ::: "memory")
#endif
#else
#define PAIM_CPU_PAUSE() std::this_thread::yield()
#endif

namespace paimon::engineopt {

namespace {
thread_local bool t_inPoolExecution = false;

struct ScopedExecFlag {
    bool prev;
    ScopedExecFlag() : prev(t_inPoolExecution) { t_inPoolExecution = true; }
    ~ScopedExecFlag() { t_inPoolExecution = prev; }
};

struct ScopedDispatchLock {
    std::atomic<bool>& flag;
    explicit ScopedDispatchLock(std::atomic<bool>& f) : flag(f) {}
    ~ScopedDispatchLock() { flag.store(false, std::memory_order_release); }
};

struct ScopedSleepCount {
    std::atomic<int>& count;
    explicit ScopedSleepCount(std::atomic<int>& c) : count(c) {
        count.fetch_add(1, std::memory_order_seq_cst);
    }
    ~ScopedSleepCount() {
        count.fetch_sub(1, std::memory_order_relaxed);
    }
};

constexpr int kHotSpinIters = 128;
constexpr int kMaxWorkers   = 8;
} // namespace

EngineWorkPool::~EngineWorkPool() {
    shutdown();
}

void EngineWorkPool::configure(int requested) {
    int const target = std::clamp(requested, 0, kMaxWorkers);
    std::lock_guard<std::mutex> lock(m_lifecycleMutex);

    if (static_cast<int>(m_workers.size()) == target && !m_stopping.load(std::memory_order_acquire)) {
        return;
    }

    // Stop existing workers first under lifecycle lock.
    if (!m_workers.empty()) {
        m_stopping.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> wakeLock(m_wakeMutex);
            m_job.epoch.fetch_add(1, std::memory_order_seq_cst);
        }
        m_wakeCv.notify_all();
        for (auto& t : m_workers) {
            if (t.joinable()) t.join();
        }
        m_workers.clear();
    }

    m_workerCount.store(0, std::memory_order_release);
    m_sleepingWorkers.store(0, std::memory_order_release);
    m_stopping.store(false, std::memory_order_release);
    m_job.remainingWorkers.store(0, std::memory_order_release);
    m_job.fn = nullptr;
    m_job.ctx = nullptr;

    if (target == 0) return;

    uint64_t const startEpoch = m_job.epoch.load(std::memory_order_acquire);
    m_workers.reserve(static_cast<size_t>(target));
    for (int i = 0; i < target; ++i) {
        size_t const workerIndex = static_cast<size_t>(i + 1);
        m_workers.emplace_back([this, workerIndex, startEpoch]() {
            workerLoop(workerIndex, startEpoch);
        });
    }
    m_workerCount.store(target, std::memory_order_release);
}

void EngineWorkPool::shutdown() {
    configure(0);
}

void EngineWorkPool::markHot() {
    m_hot.store(true, std::memory_order_release);
}

void EngineWorkPool::runChunks(size_t workerIndex, uint64_t) {
    auto const fn    = m_job.fn;
    auto* const ctx  = m_job.ctx;
    auto const total = m_job.totalCount;
    auto const chunk = m_job.chunkSize;
    if (!fn || total == 0) return;

    while (true) {
        size_t const begin = m_job.nextIndex.fetch_add(chunk, std::memory_order_relaxed);
        if (begin >= total) break;
        size_t const end = std::min(begin + chunk, total);
        fn(ctx, begin, end, workerIndex);
    }
}

void EngineWorkPool::workerLoop(size_t workerIndex, uint64_t startEpoch) {
    ScopedExecFlag const execGuard;
    uint64_t seenEpoch = startEpoch;

    while (!m_stopping.load(std::memory_order_acquire)) {
        uint64_t curEpoch = m_job.epoch.load(std::memory_order_acquire);
        if (curEpoch == seenEpoch) {
            // Hybrid spin: ultra-low latency while gameplay is active, 0% CPU when idle.
            if (m_hot.load(std::memory_order_relaxed)) {
                for (int i = 0; i < kHotSpinIters; ++i) {
                    PAIM_CPU_PAUSE();
                    curEpoch = m_job.epoch.load(std::memory_order_acquire);
                    if (curEpoch != seenEpoch || m_stopping.load(std::memory_order_acquire)) {
                        break;
                    }
                }
            }
            if (curEpoch == seenEpoch && !m_stopping.load(std::memory_order_acquire)) {
                ScopedSleepCount const sleepGuard(m_sleepingWorkers);
                std::unique_lock<std::mutex> wakeLock(m_wakeMutex);
                m_wakeCv.wait_for(wakeLock, std::chrono::milliseconds(4), [this, seenEpoch]() {
                    return m_stopping.load(std::memory_order_acquire)
                        || m_job.epoch.load(std::memory_order_seq_cst) != seenEpoch;
                });
                curEpoch = m_job.epoch.load(std::memory_order_acquire);
            }
        }

        if (m_stopping.load(std::memory_order_acquire)) break;
        if (curEpoch == seenEpoch) {
            // Timed out without work: cool down to avoid burning CPU during menus/pause.
            m_hot.store(false, std::memory_order_relaxed);
            continue;
        }

        seenEpoch = curEpoch;
        runChunks(workerIndex, curEpoch);

        if (m_job.remainingWorkers.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            std::lock_guard<std::mutex> doneLock(m_doneMutex);
            m_doneCv.notify_one();
        }
    }
}

void EngineWorkPool::dispatchParallelFor(size_t count, size_t chunkSize, RangeFn fn, void* ctx) {
    // Prevent deadlock on nested calls (main OR worker) and races across external callers.
    if (t_inPoolExecution) {
        fn(ctx, 0, count, 0);
        return;
    }
    bool expected = false;
    if (!m_dispatchBusy.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        fn(ctx, 0, count, 0);
        return;
    }
    ScopedDispatchLock const dispatchGuard(m_dispatchBusy);

    int const activeWorkers = m_workerCount.load(std::memory_order_acquire);
    if (activeWorkers <= 0 || m_stopping.load(std::memory_order_acquire)) {
        fn(ctx, 0, count, 0);
        return;
    }

    // Clamp worker participation so tiny arrays don't wake idle threads for nothing.
    size_t const maxUsefulChunks = (count + chunkSize - 1) / chunkSize;
    if (maxUsefulChunks <= 1) {
        fn(ctx, 0, count, 0);
        return;
    }

    size_t const maxChunk = std::max(chunkSize, size_t{256});
    size_t const dynamicChunk = std::clamp(
        count / static_cast<size_t>(std::max(1, activeWorkers) * 4),
        chunkSize,
        maxChunk);

    m_hot.store(true, std::memory_order_relaxed);
    m_totalDispatches.fetch_add(1, std::memory_order_relaxed);

    m_job.totalCount = count;
    m_job.chunkSize  = dynamicChunk;
    m_job.fn         = fn;
    m_job.ctx        = ctx;
    m_job.nextIndex.store(0, std::memory_order_relaxed);
    m_job.remainingWorkers.store(activeWorkers, std::memory_order_release);

    // Dekker seq_cst fence: lock-free 0-syscall hot path when workers are awake/spinning,
    // guaranteed wakeup with zero lost notifications when any worker is parked.
    uint64_t const newEpoch = m_job.epoch.fetch_add(1, std::memory_order_seq_cst) + 1;
    if (m_sleepingWorkers.load(std::memory_order_seq_cst) > 0) {
        {
            std::lock_guard<std::mutex> wakeLock(m_wakeMutex);
        }
        m_wakeCv.notify_all();
    }

    // Main thread executes chunks as worker 0 with re-entrancy guard active.
    {
        ScopedExecFlag const execGuard;
        runChunks(0, newEpoch);
    }

    // Brief spin before sleeping for stragglers.
    for (int i = 0; i < kHotSpinIters; ++i) {
        if (m_job.remainingWorkers.load(std::memory_order_acquire) == 0) return;
        PAIM_CPU_PAUSE();
    }
    if (m_job.remainingWorkers.load(std::memory_order_acquire) != 0) {
        std::unique_lock<std::mutex> doneLock(m_doneMutex);
        m_doneCv.wait(doneLock, [this]() {
            return m_job.remainingWorkers.load(std::memory_order_acquire) == 0;
        });
    }
}

} // namespace paimon::engineopt
