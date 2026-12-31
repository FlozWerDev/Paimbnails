#include "../../../utils/FilesystemPath.hpp"
#include <algorithm>
#include <condition_variable>
#include "ThumbnailLoader.hpp"
#include "ThumbnailTransportClient.hpp"
#include "CacheImagePolicy.hpp"
#include "LocalThumbs.hpp"
#include "LevelColors.hpp"
#include "../../level-thumbs/services/LevelThumbsClient.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/QualityConfig.hpp"
#include "../../../core/MainLevels.hpp"
#include "../../../core/Settings.hpp"
#include "../../../utils/Constants.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/DominantColors.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/VideoThumbnailSprite.hpp"
#include "../../../utils/AnimatedGIFSprite.hpp"
#include "../../../utils/Debug.hpp"
#include "../../../utils/FormatDetect.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/FrameBudget.hpp"
#include "../../../utils/UrlKeyNormalize.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/stb_image.h"
#include <Geode/loader/Log.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/utils/string.hpp>
#include <Geode/cocos/base_nodes/CCNode.h>
#include <Geode/cocos/cocoa/CCGeometry.h>
#include <filesystem>
#include <fstream>
#include <atomic>
#include <new>
#include <thread>
#include <cmath>
#include <algorithm>
#include <tuple>
#include <chrono>
#include <string_view>

using namespace geode::prelude;

namespace {

// read a cache file in one pass; empty means missing or invalid.
bool readCacheFile(std::filesystem::path const& path, std::vector<uint8_t>& out) {
    out.clear();
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;

    auto const size = file.tellg();
    if (size <= 0 || static_cast<uint64_t>(size) > 64ull * 1024 * 1024) return false;
    file.seekg(0, std::ios::beg);

    out.resize(static_cast<size_t>(size));
    file.read(reinterpret_cast<char*>(out.data()), size);
    if (!file) {
        out.clear();
        return false;
    }
    return true;
}

}

namespace {
std::mutex g_decodeBudgetMutex;
std::condition_variable g_decodeBudgetCv;
size_t g_decodeBytesInFlight = 0;
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
constexpr size_t kDecodeBudgetBytes = 64ull * 1024ull * 1024ull;
#else
constexpr size_t kDecodeBudgetBytes = 256ull * 1024ull * 1024ull;
#endif

struct DecodeBudgetGuard {
    size_t bytes = 0;
    explicit DecodeBudgetGuard(size_t n) {
        if (n == 0) return;
        std::unique_lock lock(g_decodeBudgetMutex);
        size_t const limit = std::max(kDecodeBudgetBytes, n);
        g_decodeBudgetCv.wait(lock, [&] { return g_decodeBytesInFlight + n <= limit; });
        g_decodeBytesInFlight += n;
        bytes = n;
    }
    ~DecodeBudgetGuard() {
        if (bytes == 0) return;
        {
            std::lock_guard lock(g_decodeBudgetMutex);
            g_decodeBytesInFlight -= std::min(g_decodeBytesInFlight, bytes);
        }
        g_decodeBudgetCv.notify_all();
    }
};

std::atomic<bool> s_thumbnailLoaderInitialized{false};
} // namespace

bool ThumbnailLoader::isInitialized() {
    return s_thumbnailLoaderInitialized.load(std::memory_order_acquire);
}

ThumbnailLoader& ThumbnailLoader::get() {
    // leaked: late worker callbacks must not race teardown.
    static auto* instance = []() {
        auto* loader = new ThumbnailLoader();
        s_thumbnailLoaderInitialized.store(true, std::memory_order_release);
        return loader;
    }();
    return *instance;
}

ThumbnailLoader::ThumbnailLoader() {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    m_maxConcurrentTasks = 4;
    m_diskPool = std::make_unique<paimon::ThreadPool>(2, "PaimonDiskIO");
    m_cpuPool  = std::make_unique<paimon::ThreadPool>(2, "PaimonCPU");
#else
    unsigned hw = std::thread::hardware_concurrency();
    // decode at ~40% of cores.
    int cpuThreads  = static_cast<int>(std::clamp<unsigned>(hw ? hw * 2u / 5u : 2u, 2u, 6u));
    // extra disk workers keep storage busy during decode.
    int diskThreads = static_cast<int>(std::clamp<unsigned>(hw ? hw / 4u : 2u, 2u, 4u));
    m_maxConcurrentTasks = std::min(4, std::max(2, cpuThreads / 3));
    m_diskPool = std::make_unique<paimon::ThreadPool>(diskThreads, "PaimonDiskIO");
    m_cpuPool  = std::make_unique<paimon::ThreadPool>(cpuThreads,  "PaimonCPU");
#endif
    log::info("[ThumbnailLoader] constructor: maxConcurrent={}", m_maxConcurrentTasks);
    initDiskCache();
}

ThumbnailLoader::~ThumbnailLoader() {
    log::info("[ThumbnailLoader] destructor: shutting down");
    if (m_cleanupFinished.load(std::memory_order_acquire)) {
        log::info("[ThumbnailLoader] cleanup already completed during runtime shutdown");
        return;
    }
    m_shuttingDown = true;
    waitBackgroundWorkers(std::chrono::steady_clock::now() + std::chrono::milliseconds(1500));

    if (paimon::cache::ThumbnailCache::isAlive()) {
        paimon::cache::ThumbnailCache::get().takeAllTextures();
    }

    // clear callbacks first; cell cleanup may touch the pool manager.
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        m_pendingCallbacks.clear();
    }
    {
        std::lock_guard<std::mutex> lock(m_uploadMutex);
        m_pendingUploads.clear();
    }
    for (auto& [id, task] : m_tasks) {
        if (task) task->callbacks.clear();
    }
    m_tasks.clear();
    for (auto& [url, task] : m_urlTasks) {
        if (task) task->callbacks.clear();
    }
    m_urlTasks.clear();
    m_invalidationListeners.clear();
}

bool ThumbnailLoader::beginCleanup(char const* reason) {
    bool expected = false;
    if (!m_cleanupStarted.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        log::info("[ThumbnailLoader] beginCleanup: already started ({})", reason);
        return false;
    }
    return true;
}

void ThumbnailLoader::logShutdownSnapshot(char const* reason) {
    auto& cache = paimon::cache::ThumbnailCache::get();
    log::info("[ThumbnailLoader] shutdown snapshot ({}): ram={} disk={} tasks={} urlTasks={} active={}",
        reason, cache.ramEntryCount(), cache.diskEntryCount(),
        m_tasks.size(), m_urlTasks.size(), m_activeTaskCount.load());
}

void ThumbnailLoader::initDiskCache() {
    matjson::Value legacySavedCache;
    if (Mod::get()) {
        legacySavedCache = Mod::get()->getSavedValue<matjson::Value>("thumbnail-disk-cache");
    }
    spawnDisk([this, legacySavedCache = std::move(legacySavedCache)]() {
        if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
            PaimonDebug::log("[ThumbnailLoader] shutdown durante init cache, abortando");
            return;
        }
        if (!paimon::settings::general::enableDiskCache()) {
            PaimonDebug::log("[ThumbnailLoader] disk cache disabled; skipping index load");
            return;
        }

        paimon::quality::migrateLegacyCache();

        auto path = paimon::quality::cacheDir();
        PaimonDebug::log("[ThumbnailLoader] iniciando cache de disco en: {}", paimon::paths::toUtf8(path));
        
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            std::filesystem::create_directories(path, ec);
            PaimonDebug::log("[ThumbnailLoader] carpeta de cache creada");
        }

        if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
            PaimonDebug::log("[ThumbnailLoader] shutdown durante init cache, abortando");
            return;
        }

        auto& cache = paimon::cache::ThumbnailCache::get();
        cache.loadDiskIndex(&legacySavedCache);
        if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
            PaimonDebug::log("[ThumbnailLoader] shutdown durante init cache, abortando");
            return;
        }
        // reclaim quota/age overflow from previous sessions with the same
        // lru order the download path uses.
        cache.evictDiskIfNeeded(paimon::settings::quality::diskCacheBytes(),
            std::chrono::hours(24 * 30));

        PaimonDebug::log("[ThumbnailLoader] cache de disco lista. entradas: {}",
            cache.diskEntryCount());
    });
}

void ThumbnailLoader::enqueuePendingCallback(LoadCallback cb, cocos2d::CCTexture2D* tex, bool success, int levelID,
                                             int capturedVersion) {
    if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
        return;
    }
    // null callbacks die in the drain.
    if (!cb) {
        return;
    }
    int version = 0;
    if (levelID > 0) {
        version = capturedVersion >= 0
            ? capturedVersion
            : paimon::cache::ThumbnailCache::get().getInvalidationVersion(levelID);
    }
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        m_pendingCallbacks.emplace_back(PendingCallback{std::move(cb), tex, success, levelID, version});
    }
    scheduleDrain();
}

void ThumbnailLoader::scheduleDrain() {
    int64_t nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    bool expected = false;
    if (!m_drainScheduled.compare_exchange_strong(expected, true)) {
        // re-arm drains stalled over 100ms.
        int64_t scheduledAt = m_drainScheduledAtUs.load(std::memory_order_relaxed);
        if (scheduledAt > 0 && (nowUs - scheduledAt) > 100'000) {
            bool stillScheduled = true;
            if (m_drainScheduled.compare_exchange_strong(stillScheduled, false)) {
                log::warn("[ThumbnailLoader] drain stall detectado tras {}us - re-armando", nowUs - scheduledAt);
                scheduleDrain();
            }
        }
        return;
    }

    if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
        m_drainScheduled.store(false, std::memory_order_release);
        m_drainScheduledAtUs.store(0, std::memory_order_relaxed);
        return;
    }

    m_drainScheduledAtUs.store(nowUs, std::memory_order_relaxed);
    Loader::get()->queueInMainThread([this]() {
        drainPendingCallbacks();
    });
}

void ThumbnailLoader::drainPendingCallbacks() {
    m_drainScheduled.store(false, std::memory_order_release);
    m_drainScheduledAtUs.store(0, std::memory_order_relaxed);
    if (m_shuttingDown.load(std::memory_order_acquire)) return;

    auto* director = cocos2d::CCDirector::get();
    if (!director) return;
    float dt = director->getDeltaTime();
    bool isFrameLag = dt > 0.016f;
    int frameLagSkip = isFrameLag ? 2 : 0;

    std::vector<PendingCallback> batch;
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        
        // separate requests: several cells may show one level.
        
        size_t pendingSize = m_pendingCallbacks.size();
        if (pendingSize == 0) {
            return;
        }

        size_t count = static_cast<size_t>(std::min<int>(MAX_CALLBACKS_PER_FRAME,
                                                          static_cast<int>(pendingSize)));
        if (isFrameLag && count > 0) {
            size_t reduced = count > static_cast<size_t>(frameLagSkip)
                                ? count - static_cast<size_t>(frameLagSkip)
                                : 1;
            count = std::max<size_t>(1, reduced);
        }
        if (count > pendingSize) count = pendingSize;
        if (count == 0) return;

        batch.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            batch.push_back(std::move(m_pendingCallbacks[i]));
        }
        m_pendingCallbacks.erase(
            m_pendingCallbacks.begin(),
            m_pendingCallbacks.begin() + static_cast<std::ptrdiff_t>(count));
    }

    constexpr int64_t CALLBACK_FRAME_BUDGET_US = 2000;
    
    int64_t effectiveBudgetUs = isFrameLag ? 1500 : CALLBACK_FRAME_BUDGET_US;
    effectiveBudgetUs = std::min<int64_t>(effectiveBudgetUs,
        std::max<int64_t>(1, paimon::framebudget::remainingUs(
            paimon::framebudget::Stage::Callback)));

    auto frameStart = std::chrono::steady_clock::now();
    std::vector<PendingCallback> deferred;

    for (size_t idx = 0; idx < batch.size(); ++idx) {
        auto& pc = batch[idx];
        // invalidation resets the cell for retry.
        bool versionStale = pc.levelID > 0 &&
            pc.capturedVersion != paimon::cache::ThumbnailCache::get().getInvalidationVersion(pc.levelID);

        if (idx > 0) {
            auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - frameStart).count();
            if (elapsed >= effectiveBudgetUs) {
                for (size_t j = idx; j < batch.size(); ++j) {
                    deferred.push_back(std::move(batch[j]));
                }
                break;
            }
        }

        if (pc.callback) {
            // local copies: fire outside queue state.
            LoadCallback localCb = std::move(pc.callback);
            geode::Ref<cocos2d::CCTexture2D> localTex = pc.texture;
            bool localSuccess = pc.success;
            try {
                if (versionStale) {
                    localCb(nullptr, false);
                } else {
                    localCb(localTex.data(), localSuccess);
                }
            } catch (std::exception const& e) {
                log::warn("[ThumbnailLoader] callback throwed: {}", e.what());
            } catch (...) {
                log::warn("[ThumbnailLoader] callback throwed unknown exception");
            }
        }
    }

    paimon::framebudget::consume(paimon::framebudget::Stage::Callback,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - frameStart).count());

    // reinsert deferred work and re-arm under one lock.
    size_t pendingLeft = 0;
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        if (!deferred.empty()) {
            m_pendingCallbacks.insert(m_pendingCallbacks.begin(),
                std::make_move_iterator(deferred.begin()),
                std::make_move_iterator(deferred.end()));
        }
        pendingLeft = m_pendingCallbacks.size();
    }
    if (pendingLeft > 0) {
        scheduleDrain();
    }

    static std::atomic<int64_t> s_lastPurgeTickUs{0};
    if (pendingLeft <= static_cast<size_t>(MAX_CALLBACKS_PER_FRAME * 2)) {
        auto nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        int64_t lastTick = s_lastPurgeTickUs.load(std::memory_order_relaxed);
        if (nowUs - lastTick > 2'000'000 &&
            s_lastPurgeTickUs.compare_exchange_strong(lastTick, nowUs,
                                                       std::memory_order_relaxed)) {
            auto& cache = paimon::cache::ThumbnailCache::get();
            cache.purgeUnusedTextures();
            cache.evictRamIfNeeded();
            cache.purgeExpiredFailed();
        }
    }
}

void ThumbnailLoader::enqueuePendingUpload(PendingUpload upload) {
    {
        std::lock_guard<std::mutex> lock(m_uploadMutex);
        m_pendingUploads.push_back(std::move(upload));
    }
    scheduleUploadDrain();
}

void ThumbnailLoader::scheduleUploadDrain() {
    bool expected = false;
    if (!m_uploadDrainScheduled.compare_exchange_strong(expected, true)) return;
    if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
        m_uploadDrainScheduled.store(false, std::memory_order_release);
        return;
    }
    Loader::get()->queueInMainThread([this]() {
        drainPendingUploads();
    });
}

void ThumbnailLoader::drainPendingUploads() {
    m_uploadDrainScheduled.store(false, std::memory_order_release);
    if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;

    auto const remainingBudgetUs = paimon::framebudget::remainingUs(paimon::framebudget::Stage::Upload);
    if (remainingBudgetUs <= 0) {
        std::lock_guard<std::mutex> lock(m_uploadMutex);
        if (!m_pendingUploads.empty()) scheduleUploadDrain();
        return;
    }

    std::vector<PendingUpload> batch;
    {
        std::lock_guard<std::mutex> lock(m_uploadMutex);
        // visible uploads first, no queue sort.
        int count = std::min(MAX_UPLOADS_PER_FRAME, static_cast<int>(m_pendingUploads.size()));
        if (count > 0 && static_cast<int>(m_pendingUploads.size()) > count) {
            std::partial_sort(
                m_pendingUploads.begin(),
                m_pendingUploads.begin() + count,
                m_pendingUploads.end(),
                [](PendingUpload const& a, PendingUpload const& b) {
                    int pa = a.task ? a.task->priority : 0;
                    int pb = b.task ? b.task->priority : 0;
                    return pa > pb;
                });
        } else if (count > 1) {
            std::sort(m_pendingUploads.begin(), m_pendingUploads.begin() + count,
                [](PendingUpload const& a, PendingUpload const& b) {
                    int pa = a.task ? a.task->priority : 0;
                    int pb = b.task ? b.task->priority : 0;
                    return pa > pb;
                });
        }
        batch.assign(
            std::make_move_iterator(m_pendingUploads.begin()),
            std::make_move_iterator(m_pendingUploads.begin() + count)
        );
        m_pendingUploads.erase(m_pendingUploads.begin(), m_pendingUploads.begin() + count);
    }

    auto frameStart = std::chrono::steady_clock::now();
    int uploaded = 0;
    bool attemptedUpload = false;
    std::vector<PendingUpload> deferred;

    int64_t const uploadBudgetUs = std::min<int64_t>(UPLOAD_FRAME_BUDGET_US, remainingBudgetUs);

    for (auto& pu : batch) {
        if (!pu.task || pu.task->cancelled) {
            if (pu.image) {
                pu.image->release();
                pu.image = nullptr;
            }
            finishTask(pu.task, nullptr, false);
            continue;
        }
        if (!pu.image && pu.pixels.empty()) {
            if (pu.fallbackToDownload) {
                workerDownload(pu.task);
            } else {
                finishTask(pu.task, nullptr, false);
            }
            continue;
        }

        // queue ordering gives visible cells priority; every upload shares
        // the time limit, even where a single upload is expensive.
        if (attemptedUpload) {
            auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - frameStart).count();
            if (elapsed >= uploadBudgetUs) {
                deferred.push_back(std::move(pu));
                continue;
            }
        }

        attemptedUpload = true;
        auto* tex = new (std::nothrow) CCTexture2D();
        if (!tex) {
            if (pu.image) {
                pu.image->release();
                pu.image = nullptr;
            }
            log::warn("[ThumbnailLoader] out of memory allocating CCTexture2D");
            finishTask(pu.task, nullptr, false);
            continue;
        }
        bool ok = false;

        if (pu.image) {
            ok = tex->initWithImage(pu.image);
            pu.image->release();
            pu.image = nullptr;
        } else if (!pu.pixels.empty() && pu.width > 0 && pu.height > 0) {
            ok = tex->initWithData(pu.pixels.data(), kCCTexture2DPixelFormat_RGBA8888,
                                   pu.width, pu.height, CCSize((float)pu.width, (float)pu.height));
        }

        if (ok) {
            tex->autorelease();
            finishTask(pu.task, tex, true, pu.originalWidth, pu.originalHeight);
            uploaded++;
        } else {
            tex->release();
            if (pu.fallbackToDownload) {
                workerDownload(pu.task);
            } else {
                finishTask(pu.task, nullptr, false);
            }
        }
    }

    paimon::framebudget::consume(paimon::framebudget::Stage::Upload,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - frameStart).count());

    if (!deferred.empty()) {
        std::lock_guard<std::mutex> lock(m_uploadMutex);
        m_pendingUploads.insert(m_pendingUploads.begin(),
            std::make_move_iterator(deferred.begin()),
            std::make_move_iterator(deferred.end()));
    }

    if (uploaded > 0) {
        auto totalUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - frameStart).count();
        PaimonDebug::log("[ThumbnailLoader] GPU upload: {} textures in {}us (budget={}us, deferred={})",
            uploaded, totalUs, UPLOAD_FRAME_BUDGET_US, deferred.size());
    }

    {
        std::lock_guard<std::mutex> lock(m_uploadMutex);
        if (!m_pendingUploads.empty()) {
            scheduleUploadDrain();
        }
    }
}

void ThumbnailLoader::recordDownloadFailure() {
    std::lock_guard<std::mutex> lock(m_cooldownMutex);
    auto now = std::chrono::steady_clock::now();

    auto windowElapsed = std::chrono::duration_cast<std::chrono::seconds>(now - m_failureWindowStart).count();
    if (windowElapsed >= FAILURE_WINDOW_SECONDS) {
        m_recentFailureCount.store(0, std::memory_order_relaxed);
        m_failureWindowStart = now;
    }

    int count = m_recentFailureCount.fetch_add(1, std::memory_order_relaxed) + 1;
    if (count >= FAILURE_THRESHOLD) {
        m_globalCooldownUntil = now + std::chrono::seconds(COOLDOWN_SECONDS);
        m_recentFailureCount.store(0, std::memory_order_relaxed);
        m_failureWindowStart = now;
        log::warn("[ThumbnailLoader] {} fallos en {}s - cooldown global de {}s activado",
            count, FAILURE_WINDOW_SECONDS, COOLDOWN_SECONDS);
    }
}

bool ThumbnailLoader::isGlobalCooldownActive() const {
    auto now = std::chrono::steady_clock::now();
    return now < m_globalCooldownUntil;
}

void ThumbnailLoader::triggerBackgroundRevisionCheck(int levelID) {
    // abi stub; staleness now uses manifest revisions.
    (void)levelID;
}

void ThumbnailLoader::setMaxConcurrentTasks(int max) {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    m_maxConcurrentTasks = std::max(1, std::min(24, max));
#else
    m_maxConcurrentTasks = std::max(1, std::min(64, max));
#endif
}

void ThumbnailLoader::applyConcurrentDownloadsSetting() {
    static bool applied = false;
    if (applied) return;
    applied = true;

    auto* mod = Mod::get();
    if (!mod) {
        log::warn("[ThumbnailLoader] applyConcurrentDownloadsSetting: Mod::get() null, keeping default");
        return;
    }

    int const maxDownloads = static_cast<int>(
        mod->getSettingValue<int64_t>("thumbnail-concurrent-downloads")
    );
    setMaxConcurrentTasks(maxDownloads);
    log::info(
        "[ThumbnailLoader] concurrent downloads from settings: {}",
        m_maxConcurrentTasks
    );
}

bool ThumbnailLoader::isLoaded(int levelID, bool isGif) const {
    // loaded = level map hit, or default-url hit promoted into it.
    auto& cache = paimon::cache::ThumbnailCache::get();
    bool const hasLevelKey = cache.hasInRam(levelID, isGif);
    if (hasLevelKey) {
        return paimon::cache::isLevelTextureLoadedInRam(true, isGif, false);
    }
    if (!paimon::cache::isLevelTextureLoadedInRam(false, isGif, /*urlhit=*/true)) {
        return false;
    }
    // level-key miss: probe url ram and promote hits.
    return cache.getFromRam(levelID, isGif).has_value();
}

cocos2d::CCTexture2D* ThumbnailLoader::tryGetCachedTexture(int levelID, bool isGif) {
    // raw ram pointer; callers ref<> it past this frame.
    auto ramTex = paimon::cache::ThumbnailCache::get().getFromRam(levelID, isGif);
    if (!ramTex.has_value()) return nullptr;
    paimon::cache::ThumbnailCache::get().stats().ramHits.fetch_add(
        1, std::memory_order_relaxed);
    return ramTex.value();
}

bool ThumbnailLoader::isPending(int levelID, bool isGif) const {
    int key = isGif ? -levelID : levelID;
    std::shared_lock<std::shared_mutex> lock(m_queueMutex);
    return m_tasks.find(key) != m_tasks.end()
        || m_fallbackTasks.find(key) != m_fallbackTasks.end();
}

bool ThumbnailLoader::isFailed(int levelID, bool isGif) const {
    int key = isGif ? -levelID : levelID;
    std::string keyStr = paimon::cache::CacheKey::fromLegacy(key).toString();
    return paimon::cache::ThumbnailCache::get().isFailed(keyStr);
}

bool ThumbnailLoader::isNotFound(int levelID, bool isGif) const {
    int key = isGif ? -levelID : levelID;
    std::string keyStr = paimon::cache::CacheKey::fromLegacy(key).toString();
    return paimon::cache::ThumbnailCache::get().isNotFound(keyStr);
}

bool ThumbnailLoader::hasGIFData(int levelID) const {
    std::shared_lock<std::shared_mutex> lock(m_gifLevelsMutex);
    return m_gifLevels.find(levelID) != m_gifLevels.end();
}

int ThumbnailLoader::decodeMaxDimForQuality(Quality quality) const {
    return quality == Quality::High ? RAM_CACHE_HIGH_MAX_DIM : RAM_CACHE_SMALL_MAX_DIM;
}

std::filesystem::path ThumbnailLoader::getCachePath(int levelID, bool isGif) {
    return paimon::quality::thumbCachePath(levelID, isGif);
}

void ThumbnailLoader::requestLoad(int levelID, std::string fileName, LoadCallback callback, int priority, bool isGif, Quality quality) {
    applyConcurrentDownloadsSetting();

    int key = isGif ? -levelID : levelID;
    PaimonDebug::log("[ThumbnailLoader] requestLoad: levelID={} key={} priority={} isGif={}", levelID, key, priority, isGif);

    auto& cache = paimon::cache::ThumbnailCache::get();
    int requestedMaxDim = decodeMaxDimForQuality(quality);

    auto ramTex = cache.getFromRam(levelID, isGif);
    if (ramTex.has_value() &&
        (requestedMaxDim <= 0 || cache.isRamEntrySuitable(levelID, isGif, requestedMaxDim))) {
        cache.stats().ramHits.fetch_add(1, std::memory_order_relaxed);

        // disk lru touch at most once per minute.
        static thread_local std::unordered_map<int, int64_t> s_lastTouchUs;
        int64_t nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (s_lastTouchUs.size() > 1024) s_lastTouchUs.clear();
        auto& lastTouch = s_lastTouchUs[levelID];
        if (nowUs - lastTouch > 60'000'000) {
            lastTouch = nowUs;
            cache.touchDiskAccess(std::abs(key), isGif);
        }

        PaimonDebug::log("[ThumbnailLoader] requestLoad: RAM cache hit for key={}", key);
        auto tex = ramTex.value();
        if (callback) {
            enqueuePendingCallback(std::move(callback), tex.data(), true, std::abs(key));
        }
        return;
    }
    cache.stats().ramMisses.fetch_add(1, std::memory_order_relaxed);

    std::string keyStr = paimon::cache::CacheKey::fromLegacy(key).toString();
    if (cache.isNotFound(keyStr)) {
        PaimonDebug::log("[ThumbnailLoader] requestLoad: not-found cache hit for key={}", key);
        if (callback) enqueuePendingCallback(callback, nullptr, false, std::abs(key));
        return;
    }

    if (cache.isFailed(keyStr)) {
        PaimonDebug::log("[ThumbnailLoader] requestLoad: failed cache hit for key={}", key);
        if (callback) enqueuePendingCallback(callback, nullptr, false, std::abs(key));
        return;
    }

    std::unique_lock<std::shared_mutex> lock(m_queueMutex);

    int const invalidationVersion = paimon::cache::ThumbnailCache::get().getInvalidationVersion(std::abs(key));
    auto fallbackIt = m_fallbackTasks.find(key);
    if (fallbackIt != m_fallbackTasks.end()) {
        if (fallbackIt->second->invalidationVersion == invalidationVersion) {
            fallbackIt->second->cancelled = false;
            PaimonDebug::log("[ThumbnailLoader] requestLoad: Level Thumbnails fallback in flight for key={}, appending callback", key);
            if (callback) fallbackIt->second->callbacks.push_back(callback);
            return;
        }
        fallbackIt->second->cancelled = true;
        m_fallbackTasks.erase(fallbackIt);
    }

    auto taskIt = m_tasks.find(key);
    if (taskIt != m_tasks.end()) {
        if (taskIt->second->invalidationVersion != invalidationVersion) {
            taskIt->second->cancelled = true;
            m_tasks.erase(taskIt);
        } else {
            if (taskIt->second->cancelled) {
                taskIt->second->cancelled = false;
                PaimonDebug::log("[ThumbnailLoader] requestLoad: un-cancelling task for key={}", key);
                if (!taskIt->second->running) {
                    m_priorityQueue.emplace(priority, key);
                }
            }
            PaimonDebug::log("[ThumbnailLoader] requestLoad: task already queued for key={}, appending callback", key);
            if (callback) taskIt->second->callbacks.push_back(callback);
            if (priority > taskIt->second->priority) {
                taskIt->second->priority = priority;
                if (!taskIt->second->running) {
                    m_priorityQueue.emplace(priority, key);
                }
            }
            if (quality == Quality::High) {
                taskIt->second->quality = Quality::High;
            }
            return;
        }
    }

    if (isGlobalCooldownActive() && priority < PriorityVisiblePrefetch) {
        PaimonDebug::log("[ThumbnailLoader] requestLoad: global cooldown active, deferring key={}", key);
        if (callback) enqueuePendingCallback(callback, nullptr, false, std::abs(key));
        return;
    }

    constexpr int MAX_PENDING_LOW_PRIORITY = 80;
    int pendingCount = static_cast<int>(m_tasks.size()) - m_activeTaskCount.load(std::memory_order_relaxed);
    if (priority <= PriorityVisiblePrefetch && pendingCount >= MAX_PENDING_LOW_PRIORITY) {
        PaimonDebug::log("[ThumbnailLoader] requestLoad: queue saturated ({} pending), dropping low-priority key={}", pendingCount, key);
        if (callback) enqueuePendingCallback(callback, nullptr, false, std::abs(key));
        return;
    }

    PaimonDebug::log("[ThumbnailLoader] requestLoad: creating new task for key={} priority={}", key, priority);
    auto task = std::make_shared<Task>();
    task->levelID = key;
    task->fileName = fileName;
    task->priority = priority;
    task->quality = quality;
    task->invalidationVersion = invalidationVersion;
    if (callback) task->callbacks.push_back(callback);

    m_tasks[key] = task;
    m_priorityQueue.emplace(priority, key);
    
    processQueue();
}

void ThumbnailLoader::prefetchLevelAssets(int levelID, int priority) {
    if (levelID <= 0) {
        return;
    }

    if (isLoaded(levelID) || isPending(levelID) || isFailed(levelID) || isNotFound(levelID)) {
        return;
    }

    this->requestLoad(levelID, fmt::format("{}.png", levelID), nullptr, priority);
}

void ThumbnailLoader::prefetchLevels(std::vector<int> const& levelIDs, int priority) {
    if (levelIDs.empty()) {
        return;
    }

    int const concurrent = std::max(2, m_maxConcurrentTasks);
    int maxPrefetch = (priority >= PriorityVisiblePrefetch)
        ? std::min(concurrent, 12)
        : std::min(std::max(2, concurrent / 2), 6);

    std::unordered_set<int> seen;
    seen.reserve(levelIDs.size());
    std::vector<int> manifestIds;
    manifestIds.reserve(std::min(levelIDs.size(), static_cast<size_t>(maxPrefetch)));
    int queued = 0;

    // missing entries recheck at most every five minutes.
    auto const now = std::chrono::steady_clock::now();
    constexpr auto kManifestRetryTTL = std::chrono::minutes(5);

    for (int levelID : levelIDs) {
        if (queued >= maxPrefetch) break;
        if (levelID <= 0 || !seen.insert(levelID).second) {
            continue;
        }
        if (!HttpClient::get().getManifestEntry(levelID).has_value()) {
            auto it = m_manifestRequestedAt.find(levelID);
            if (it == m_manifestRequestedAt.end() || now - it->second >= kManifestRetryTTL) {
                manifestIds.push_back(levelID);
            }
        }
        this->prefetchLevelAssets(levelID, priority);
        ++queued;
    }

    if (manifestIds.size() > 1) {
        for (int id : manifestIds) {
            m_manifestRequestedAt[id] = now;
        }
        HttpClient::get().fetchManifest(manifestIds, [](bool) { });
    }
}

void ThumbnailLoader::cancelLoad(int levelID, bool isGif) {
    int key = isGif ? -levelID : levelID;
    std::unique_lock<std::shared_mutex> lock(m_queueMutex);
    auto it = m_tasks.find(key);
    if (it != m_tasks.end()) {
        if (it->second->callbacks.size() <= 1) {
            PaimonDebug::log("[ThumbnailLoader] cancelLoad: key={}", key);
            it->second->cancelled = true;
        } else {
            PaimonDebug::log("[ThumbnailLoader] cancelLoad: key={} keeps shared task alive ({} waiters)",
                key, it->second->callbacks.size());
        }
    }
    auto fallbackIt = m_fallbackTasks.find(key);
    if (fallbackIt != m_fallbackTasks.end() && fallbackIt->second->callbacks.size() <= 1) {
        fallbackIt->second->cancelled = true;
    }
}

void ThumbnailLoader::setGameplayPaused(bool paused) {
    bool const prev = m_gameplayPaused.exchange(paused, std::memory_order_acq_rel);
    if (prev && !paused && !m_shuttingDown.load(std::memory_order_acquire)) {
        processQueue();
        processUrlQueue();
    }
}

void ThumbnailLoader::processQueue() {
    if (m_shuttingDown.load(std::memory_order_acquire)) return;
    if (m_gameplayPaused.load(std::memory_order_acquire)) return;

    while (m_activeTaskCount < m_maxConcurrentTasks && !m_priorityQueue.empty()) {
        auto topIt = m_priorityQueue.begin();
        int levelID = topIt->second;
        int entryPriority = topIt->first;
        auto taskIt = m_tasks.find(levelID);

        if (taskIt == m_tasks.end() || !taskIt->second || taskIt->second->running) {
            m_priorityQueue.erase(topIt);
            continue;
        }

        if (entryPriority < taskIt->second->priority) {
            m_priorityQueue.erase(topIt);
            continue;
        }

        if (taskIt->second->cancelled) {
            bool foundNonCancelled = false;
            auto searchIt = std::next(topIt);
            while (searchIt != m_priorityQueue.end() && searchIt->first == entryPriority) {
                auto sTaskIt = m_tasks.find(searchIt->second);
                if (sTaskIt != m_tasks.end() && sTaskIt->second && !sTaskIt->second->running && !sTaskIt->second->cancelled) {
                    levelID = searchIt->second;
                    taskIt = sTaskIt;
                    m_priorityQueue.erase(searchIt);
                    foundNonCancelled = true;
                    break;
                }
                ++searchIt;
            }
            m_priorityQueue.erase(topIt);
            if (!foundNonCancelled) continue;
        } else {
            m_priorityQueue.erase(topIt);
        }

        startTask(taskIt->second);
    }
}

void ThumbnailLoader::startTask(std::shared_ptr<Task> task) {
    task->running = true;
    task->startedAt = std::chrono::steady_clock::now();
    m_activeTaskCount.fetch_add(1, std::memory_order_relaxed);
    PaimonDebug::log("[ThumbnailLoader] startTask: key={} active={}", task->levelID, m_activeTaskCount.load());
    auto diskJob = [this, task]() {
        if (m_shuttingDown.load(std::memory_order_acquire)) {
            return;
        }
        workerLoadFromDisk(task);
    };
    if (task->priority >= PriorityVisibleCell) {
        m_diskPool->enqueueFront(std::move(diskJob));
    } else {
        m_diskPool->enqueue(std::move(diskJob));
    }
}

void ThumbnailLoader::workerLoadFromDisk(std::shared_ptr<Task> task) {
    PaimonDebug::log("[ThumbnailLoader] workerLoadFromDisk: key={} cancelled={}", task->levelID, task->cancelled.load());

    // cancelled cells skip both disk i/o and network.
    if (task->cancelled) {
        if (!m_shuttingDown.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
            Loader::get()->queueInMainThread([this, task]() {
                finishTask(task, nullptr, false);
            });
        }
        return;
    }

    if (!paimon::settings::general::enableDiskCache()) {
        workerDownload(task);
        return;
    }

    bool isGif = task->levelID < 0;
    int realID = std::abs(task->levelID);
    auto& cache = paimon::cache::ThumbnailCache::get();

    std::filesystem::path diskPath;
    // probe candidates directly, no stat-first.
    std::vector<std::filesystem::path> candidates;
    bool wasInManifest = false;
    bool staleRevision = false;
    {
        auto diskEntry = cache.getDiskEntry(realID, isGif);
        if (diskEntry) {
            diskPath = getCachePath(realID, isGif);
            wasInManifest = true;
        } else if (!isGif) {
            diskEntry = cache.getDiskEntry(realID, true);
            if (diskEntry) {
                diskPath = getCachePath(realID, true);
                wasInManifest = true;
            }
        }

        if (diskEntry) {
            auto remote = HttpClient::get().getManifestEntry(realID);
            staleRevision = paimon::isMainLevelID(realID)
                && remote && !remote->revisionToken.empty()
                && diskEntry->revisionToken != remote->revisionToken;
            if (staleRevision) {
                PaimonDebug::log(
                    "[ThumbnailLoader] revision changed for cached level {}",
                    realID
                );
                std::error_code ec;
                std::filesystem::remove(diskPath, ec);
                cache.removeDisk(realID, diskEntry->isGif);
                diskPath.clear();
            }
        }

        if (diskPath.empty() && !staleRevision) {
            candidates.push_back(getCachePath(realID, isGif));
            if (!isGif) {
                candidates.push_back(getCachePath(realID, true));
            }
        } else if (!diskPath.empty()) {
            candidates.push_back(diskPath);
        }
    }

    std::vector<uint8_t> data;
    if (!candidates.empty()) {
        auto readStart = std::chrono::steady_clock::now();
        for (auto const& candidate : candidates) {
            if (readCacheFile(candidate, data)) {
                diskPath = candidate;
                break;
            }
        }
        auto readEnd = std::chrono::steady_clock::now();
        auto readUs = std::chrono::duration_cast<std::chrono::microseconds>(readEnd - readStart).count();
        cache.stats().diskReadTimeUsTotal.fetch_add(static_cast<uint64_t>(readUs), std::memory_order_relaxed);
        if (!data.empty()) {
            PaimonDebug::log("[ThumbnailLoader] disk read: {} bytes in {}us for level {}", data.size(), readUs, realID);
        }
    }

    bool fromLocalRgb = false;
    std::vector<uint8_t> localPixels;
    int localW = 0, localH = 0;

    if (data.empty()) {
        auto localResult = LocalThumbs::get().loadAsRGBA(realID);
        if (!localResult.pixels.empty()) {
            PaimonDebug::log("[ThumbnailLoader] fallback LocalThumbs pal nivel {}", realID);
            if (localResult.isRgb) {
                fromLocalRgb = true;
                localPixels = std::move(localResult.pixels);
                localW = localResult.width;
                localH = localResult.height;
            } else {
                data = std::move(localResult.pixels);
            }
        }
    }

    if (fromLocalRgb && !localPixels.empty()) {
        size_t pixelCount = static_cast<size_t>(localW) * localH;
        std::vector<uint8_t> rgbaBuf(pixelCount * 4);
        ImageConverter::rgbToRgbaFast(localPixels.data(), rgbaBuf.data(), pixelCount);

        if (!LevelColors::get().getPair(realID)) {
            LevelColors::get().extractFromRawData(realID, rgbaBuf.data(), localW, localH, true);
        }

        int maxDim = decodeMaxDimForQuality(task->quality);
        int origW = localW, origH = localH;
        int imgW = localW, imgH = localH;
        if (localW > maxDim || localH > maxDim) {
            auto ds = ImageLoadHelper::downsampleForCache(rgbaBuf.data(), localW, localH, maxDim);
            if (!ds.pixels.empty() && ds.width > 0 && ds.height > 0) {
                rgbaBuf = std::move(ds.pixels);
                imgW = ds.width;
                imgH = ds.height;
            }
        }

        enqueuePendingUpload({task, nullptr, std::move(rgbaBuf), imgW, imgH, realID,
            true/*fallbacktodownload*/, origW, origH});
        return;
    }

    if (data.empty()) {
        cache.stats().diskMisses.fetch_add(1, std::memory_order_relaxed);
        workerDownload(task);
        return;
    }

    cache.stats().diskHits.fetch_add(1, std::memory_order_relaxed);
    {
        bool actualIsGif = (!diskPath.empty() &&
            geode::utils::string::toLower(
                paimon::paths::toUtf8(diskPath.extension())) == ".gif");
        if (!wasInManifest) {
            paimon::cache::ThumbnailCache::DiskEntry de;
            de.levelID = realID;
            de.format = actualIsGif ? "gif" : "png";
            de.byteSize = data.size();
            de.isGif = actualIsGif;
            if (auto remote = HttpClient::get().getManifestEntry(realID)) {
                de.revisionToken = remote->revisionToken;
            }
            de.touchAccess();
            de.touchValidated();
            cache.upsertDisk(std::move(de));
            PaimonDebug::log("[ThumbnailLoader] workerLoadFromDisk: upserted FS-fallback entry for {} ({})",
                realID, actualIsGif ? "gif" : "png");
        } else {
            cache.touchDiskAccess(realID, actualIsGif);
        }
    }

    if (task->cancelled) {
        PaimonDebug::log("[ThumbnailLoader] workerLoadFromDisk: disk hit + cancelled - skip decode for {}", realID);
        if (!m_shuttingDown.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
            Loader::get()->queueInMainThread([this, task]() {
                finishTask(task, nullptr, false);
            });
        }
        return;
    }

    auto cacheData = std::make_shared<std::vector<uint8_t>>(std::move(data));
    maybeCompactDiskImage(diskPath, realID, isGif, cacheData);

    spawnCpu([this, task, data = std::move(cacheData), realID, isGif, diskPath]() {
        auto decoded = decodeImageData(*data, realID, decodeMaxDimForQuality(task->quality));

        if (decoded.success && (decoded.image || !decoded.pixels.empty())) {
            if (decoded.isGif) {
                { std::unique_lock<std::shared_mutex> lock(m_gifLevelsMutex); m_gifLevels.insert(realID); }
            }
            if (!decoded.pixels.empty()) {
                enqueuePendingUpload({task, nullptr, std::move(decoded.pixels), decoded.width, decoded.height, realID,
                    true/*fallbacktodownload*/, decoded.originalWidth, decoded.originalHeight});
            } else {
                enqueuePendingUpload({task, decoded.image, {}, 0, 0, realID,
                    true/*fallbacktodownload*/, decoded.originalWidth, decoded.originalHeight});
            }
        } else {
            PaimonDebug::warn("[ThumbnailLoader] fallo decode pal nivel {} - purgando entrada corrupta del disco", realID);
            spawnDisk([this, task, realID, isGif, diskPath]() {
                std::error_code ec;
                if (!diskPath.empty()) std::filesystem::remove(diskPath, ec);
                auto& cache = paimon::cache::ThumbnailCache::get();
                cache.removeDisk(realID, isGif);
                if (!isGif) cache.removeDisk(realID, true);
                workerDownload(task);
            });
        }
    });
}

void ThumbnailLoader::workerDownload(std::shared_ptr<Task> task) {
    int realID = std::abs(task->levelID);
    bool isGif = task->levelID < 0;
    PaimonDebug::log("[ThumbnailLoader] workerDownload: levelID={} isGif={} cancelled={}", realID, isGif, task->cancelled.load());

    // server already said nothing this session: re-batching would only park
    // the fallback image another round trip.
    if (!task->externalFallback && HttpClient::get().isThumbnailNotFound(realID)
        && paimon::levelthumbs::shouldFallback(task->levelID)) {
        task->wasNotFound = true;
        if (!m_shuttingDown.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
            Loader::get()->queueInMainThread([this, task]() {
                finishTask(task, nullptr, false);
            });
        }
        return;
    }

    paimon::cache::ThumbnailCache::get().stats().downloads.fetch_add(1, std::memory_order_relaxed);

    auto retryCount = std::make_shared<std::atomic<int>>(0);
    enqueueBatchDownload(task, retryCount);
}

void ThumbnailLoader::startLevelThumbsFallback(std::shared_ptr<Task> task) {
    int realID = std::abs(task->levelID);
    PaimonDebug::log("[ThumbnailLoader] startLevelThumbsFallback: no Paimbnails thumbnail for {}", realID);

    paimon::levelthumbs::LevelThumbsClient::get().fetchThumbnail(
        realID,
        paimon::levelthumbs::qualityForThumbnail(task->quality.load() == Quality::High),
        [this, task, realID](bool success, std::vector<uint8_t> const& data) {
            if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
                return;
            }
            if (success && !data.empty()) {
                processDownloadedData(task, data, realID);
                return;
            }
            finishTask(task, nullptr, false);
        }
    );
}

void ThumbnailLoader::processDownloadedData(std::shared_ptr<Task> task, std::vector<uint8_t> data, int realID) {
    bool taskCancelled = task->cancelled;
    auto self = this;

    spawnDisk([self, task, data = std::move(data), realID, taskCancelled]() {
        auto cacheData = std::make_shared<std::vector<uint8_t>>(std::move(data));
        bool dataIsGif = paimon::format::isGif(cacheData->data(), cacheData->size());
        auto& cache = paimon::cache::ThumbnailCache::get();
        bool const stale = task->invalidationVersion != cache.getInvalidationVersion(realID);
        // level thumbnails owns its cache: writing it into ours would shadow
        // a later real upload.
        bool diskCacheEnabled = paimon::settings::general::enableDiskCache() && !task->externalFallback && !stale;

        if (diskCacheEnabled) {
            auto path = self->getCachePath(realID, dataIsGif);
            std::error_code dirEc;
            std::filesystem::create_directories(path.parent_path(), dirEc);
            if (dirEc) {
                log::error("[ThumbnailLoader] create_directories fallo para {}: {}",
                    paimon::paths::toUtf8(path.parent_path()), dirEc.message());
            }

            if (paimon::file::writeAtomically(path, std::span<uint8_t const>(cacheData->data(), cacheData->size()))) {
                PaimonDebug::log("[ThumbnailLoader] guardado en disco: {} ({} bytes)",
                    paimon::paths::toUtf8(path), cacheData->size());

                paimon::cache::ThumbnailCache::DiskEntry de;
                de.levelID = realID;
                de.format = dataIsGif ? "gif"
                    : (paimon::format::isJpeg(cacheData->data(), cacheData->size()) ? "jpg"
                    : (paimon::format::isWebp(cacheData->data(), cacheData->size()) ? "webp" : "png"));
                de.byteSize = cacheData->size();
                de.isGif = dataIsGif;
                if (auto remote = HttpClient::get().getManifestEntry(realID)) {
                    de.revisionToken = remote->revisionToken;
                }
                de.touchAccess();
                de.touchValidated();
                cache.upsertDisk(std::move(de));

                self->maybeCompactDiskImage(path, realID, dataIsGif, cacheData);
            } else {
                log::error("[ThumbnailLoader] no se pudo guardar la miniatura: {}",
                    paimon::paths::toUtf8(path));
            }

            {
                static std::atomic<int64_t> s_lastEvictCheck{0};
                auto nowEvict = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                auto lastEv = s_lastEvictCheck.load(std::memory_order_relaxed);
                if (nowEvict - lastEv >= 30) {
                    if (s_lastEvictCheck.compare_exchange_strong(lastEv, nowEvict, std::memory_order_acq_rel)) {
                        paimon::cache::ThumbnailCache::get().evictDiskIfNeeded(
                            paimon::settings::quality::diskCacheBytes(),
                            std::chrono::hours(24 * 30));
                    }
                }
            }

            // debounced index saves: mod::savedata() hitches scrolling.
            {
                static std::atomic<int64_t> s_lastDiskSave{0};
                auto now = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                auto last = s_lastDiskSave.load(std::memory_order_relaxed);
                if (now - last >= 10) {
                    if (s_lastDiskSave.compare_exchange_strong(last, now, std::memory_order_acq_rel)) {
                        paimon::cache::ThumbnailCache::get().saveDiskIndex();
                    }
                }
            }
        }

        if (taskCancelled || task->cancelled ||
            task->invalidationVersion != cache.getInvalidationVersion(realID)) {
            PaimonDebug::log("[ThumbnailLoader] processDownloadedData: task cancelada para {} - disco guardado, skip decode/upload", realID);
            if (!self->m_shuttingDown.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
                Loader::get()->queueInMainThread([self, task]() {
                    self->finishTask(task, nullptr, false);
                });
            }
            return;
        }

        self->spawnCpu([self, task, data = std::move(cacheData), realID]() {
            auto decoded = self->decodeImageData(*data, realID, self->decodeMaxDimForQuality(task->quality));

            if (decoded.success && (decoded.image || !decoded.pixels.empty())) {
                if (decoded.isGif) {
                    { std::unique_lock<std::shared_mutex> lock(self->m_gifLevelsMutex); self->m_gifLevels.insert(realID); }
                }
                {
                    auto& cache = paimon::cache::ThumbnailCache::get();
                    auto existingEntry = cache.getDiskEntry(realID, decoded.isGif);
                    if (existingEntry.has_value()) {
                        auto updated = existingEntry.value();
                        // manifest describes the file on disk, not the
                        // downsampled texture handed to the UI.
                        updated.width = decoded.originalWidth;
                        updated.height = decoded.originalHeight;
                        cache.upsertDisk(std::move(updated));
                    }
                }

                if (!decoded.pixels.empty()) {
                    self->enqueuePendingUpload({task, nullptr, std::move(decoded.pixels), decoded.width, decoded.height, realID,
                        false/*fallbacktodownload*/, decoded.originalWidth, decoded.originalHeight});
                } else {
                    self->enqueuePendingUpload({task, decoded.image, {}, 0, 0, realID,
                        false/*fallbacktodownload*/, decoded.originalWidth, decoded.originalHeight});
                }
            } else {
                if (!self->m_shuttingDown.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
                    Loader::get()->queueInMainThread([self, task]() {
                        self->finishTask(task, nullptr, false);
                    });
                }
            }
        });
    });
}

void ThumbnailLoader::maybeCompactDiskImage(std::filesystem::path const& path, int realID, bool isGif,
                                            std::shared_ptr<std::vector<uint8_t>> data) {
    if (isGif || !data || data->empty()) return;
    if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;

    int w = 0, h = 0, channels = 0;
    if (!stbi_info_from_memory(data->data(), static_cast<int>(data->size()), &w, &h, &channels)) return;
    bool const alreadyJpeg = paimon::format::isJpeg(data->data(), data->size());
    if (!paimon::cache::shouldCompactDiskImage(w, h, DISK_CACHE_MAX_DIM,
            data->size(), isGif, alreadyJpeg)) return;

    // remember which file produced this data: a cache eviction or fresh
    // download can replace the path while the compaction job is queued, and
    // the old bytes must not overwrite the new thumbnail.
    std::error_code statEc;
    auto const expectedSize = std::filesystem::file_size(path, statEc);
    if (statEc) return;
    auto const expectedMtime = std::filesystem::last_write_time(path, statEc);
    if (statEc) return;

    // one compaction at a time and at most one every few seconds: a burst of
    // oversized cache files must not become a new write spike.
    static std::atomic<int64_t> s_lastCompactUs{0};
    auto const nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    auto last = s_lastCompactUs.load(std::memory_order_relaxed);
    if (nowUs - last < 5'000'000) return;
    if (!s_lastCompactUs.compare_exchange_strong(last, nowUs, std::memory_order_acq_rel)) return;

    spawnDisk([this, path, realID, isGif, data, w, h, expectedSize, expectedMtime]() {
        if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;

        auto unchanged = [&path, expectedSize, expectedMtime]() {
            std::error_code ec;
            auto const size = std::filesystem::file_size(path, ec);
            if (ec) return false;
            auto const mtime = std::filesystem::last_write_time(path, ec);
            if (ec) return false;
            return size == expectedSize && mtime == expectedMtime;
        };
        if (!unchanged()) return;

        auto decoded = decodeImageData(*data, realID, DISK_CACHE_MAX_DIM);
        if (!decoded.success || decoded.pixels.empty() || decoded.width <= 0 || decoded.height <= 0) return;

        // opaque thumbnails store far smaller as jpeg at the same size;
        // anything with real alpha keeps the lossless png path. the file name
        // and decode path stay unchanged: readers sniff the bytes.
        std::vector<uint8_t> encoded;
        char const* outFormat = "png";
        auto const pixelCount = static_cast<size_t>(decoded.width) * static_cast<size_t>(decoded.height);
        if (paimon::cache::isFullyOpaqueRgba(decoded.pixels.data(), pixelCount)
            && ImageConverter::rgbaToJpegBuffer(decoded.pixels.data(),
                static_cast<uint32_t>(decoded.width), static_cast<uint32_t>(decoded.height),
                encoded, paimon::cache::kCompactJpegQuality)
            && paimon::cache::transcodeSavesEnough(data->size(), encoded.size())) {
            outFormat = "jpg";
        } else {
            encoded.clear();
            if (!ImageConverter::rgbaToPngBuffer(decoded.pixels.data(),
                    static_cast<uint32_t>(decoded.width), static_cast<uint32_t>(decoded.height), encoded)) {
                return;
            }
            if (encoded.empty() || encoded.size() >= data->size()) return;
        }
        // encoding can take long enough for another writer to replace the
        // file; re-check right before the atomic rename.
        if (!unchanged()) return;
        if (!paimon::file::writeAtomically(path, std::span<uint8_t const>(encoded.data(), encoded.size()))) {
            return;
        }

        auto& cache = paimon::cache::ThumbnailCache::get();
        if (auto entry = cache.getDiskEntry(realID, isGif)) {
            auto updated = *entry;
            updated.format = outFormat;
            updated.width = decoded.width;
            updated.height = decoded.height;
            updated.byteSize = encoded.size();
            cache.upsertDisk(std::move(updated));
        }

        log::info("[ThumbnailLoader] cache compactada {}: {}x{} {} KB -> {}x{} {} KB ({})",
            paimon::paths::toUtf8(path.filename()),
            w, h, data->size() / 1024,
            decoded.width, decoded.height, encoded.size() / 1024, outFormat);
    });
}

bool ThumbnailLoader::finishUrlTaskLocked(std::shared_ptr<Task> const& task, cocos2d::CCTexture2D* texture,
                                           bool success, bool shuttingDown, bool shouldNotify,
                                           std::vector<LoadCallback>& callbacks) {
    auto& cache = paimon::cache::ThumbnailCache::get();
    if (!shuttingDown && success && texture) {
        cache.addUrlToRam(task->urlCacheKey, texture);
    } else if (!shuttingDown && !task->cancelled) {
        cache.markFailed("url_" + task->urlCacheKey);
    }
    if (shouldNotify) callbacks = task->callbacks;
    m_urlTasks.erase(task->urlCacheKey);

    m_activeUrlTaskCount.fetch_sub(1, std::memory_order_relaxed);

    if (!shuttingDown) {
        processUrlQueue();
    }
    return false;
}

bool ThumbnailLoader::finishLevelTaskLocked(std::shared_ptr<Task> const& task, cocos2d::CCTexture2D* texture,
                                            bool success, int origW, int origH, bool shuttingDown,
                                            bool shouldNotify, std::vector<LoadCallback>& callbacks) {
    auto& cache = paimon::cache::ThumbnailCache::get();
    bool startFallback = false;
    int rid = std::abs(task->levelID);
    // fallback reuses the task post-slot-release: second pass must not free
    // the slot twice.
    bool const fallbackPass = task->externalFallback;
    bool const stale = task->invalidationVersion != cache.getInvalidationVersion(rid);

    if (!shuttingDown && !stale && success && texture) {
        bool gf = task->levelID < 0;
        cache.addToRam(rid, gf, texture, -1, origW, origH);
    } else if (!shuttingDown && !stale && !task->cancelled) {
        if (!fallbackPass && paimon::levelthumbs::shouldFallback(task->levelID)) {
            // missing only once level thumbnails also has nothing.
            task->externalFallback = true;
            startFallback = true;
        } else {
            std::string keyStr = paimon::cache::CacheKey::fromLegacy(task->levelID).toString();
            if (task->wasNotFound || HttpClient::get().isThumbnailNotFound(rid)) {
                cache.markNotFound(keyStr);
            } else {
                cache.markFailed(keyStr);
            }
        }
        // levels with no own upload don't count: they'd trip global cooldown and kill list prefetch.
        if (!task->wasNotFound) {
            recordDownloadFailure();
        }
    }

    if (startFallback) {
        m_fallbackTasks[task->levelID] = task;
    } else {
        auto fbIt = m_fallbackTasks.find(task->levelID);
        if (fbIt != m_fallbackTasks.end() && fbIt->second == task) {
            m_fallbackTasks.erase(fbIt);
        }
        if (shouldNotify && !stale) callbacks = task->callbacks;
    }
    {
        auto it = m_tasks.find(task->levelID);
        if (it != m_tasks.end() && it->second == task) {
            m_tasks.erase(it);
        }
    }

    if (!fallbackPass) {
        m_activeTaskCount.fetch_sub(1, std::memory_order_relaxed);
    }

    if (!shuttingDown) {
        processQueue();
    }
    return startFallback;
}

void ThumbnailLoader::finishTask(std::shared_ptr<Task> task, cocos2d::CCTexture2D* texture, bool success, int origW, int origH) {
    if (task->startedAt.time_since_epoch().count() > 0) {
        auto pipelineUs = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - task->startedAt).count();
        PaimonDebug::log("[ThumbnailLoader] finishTask: key={} success={} cancelled={} hasTex={} pipeline={}us",
            task->levelID, success, task->cancelled.load(), texture != nullptr, pipelineUs);
    } else {
        PaimonDebug::log("[ThumbnailLoader] finishTask: key={} url={} success={} cancelled={} hasTex={}",
            task->levelID, task->url, success, task->cancelled.load(), texture != nullptr);
    }
    std::vector<LoadCallback> callbacks;
    bool shuttingDown = m_shuttingDown.load(std::memory_order_acquire);
    bool shouldNotify = !task->cancelled && !shuttingDown;
    bool startFallback = false;
    int const capturedVersion = task->isUrlTask ? -1 : task->invalidationVersion;

    {
        std::unique_lock<std::shared_mutex> lock(m_queueMutex);

        if (task->isUrlTask) {
            startFallback = finishUrlTaskLocked(task, texture, success, shuttingDown, shouldNotify, callbacks);
        } else {
            startFallback = finishLevelTaskLocked(task, texture, success, origW, origH, shuttingDown, shouldNotify, callbacks);
        }
    }

    if (startFallback) {
        startLevelThumbsFallback(task);
        return;
    }

    // callbacks fire outside the lock, capped per frame.
    if (shouldNotify) {
        int realID = std::abs(task->levelID);
        for (auto& cb : callbacks) {
            if (cb) enqueuePendingCallback(std::move(cb), texture, success, realID, capturedVersion);
        }
    }
}

void ThumbnailLoader::clearCache() {
    log::info("[ThumbnailLoader] clearCache: clearing RAM cache");
    paimon::cache::ThumbnailCache::get().clearRam();
    {
        std::unique_lock<std::shared_mutex> lock(m_gifLevelsMutex);
        m_gifLevels.clear();
    }
}

void ThumbnailLoader::onGLContextReload() {
    log::info("[ThumbnailLoader] onGLContextReload: soltando texturas RAM y colas pendientes");

    clearPendingQueue();

    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        m_pendingCallbacks.clear();
    }
    // pending uploads may target old-scene cells: drop them.
    {
        std::lock_guard<std::mutex> lock(m_uploadMutex);
        for (auto& pu : m_pendingUploads) {
            if (pu.image) {
                pu.image->release();
                pu.image = nullptr;
            }
        }
        m_pendingUploads.clear();
    }

    clearCache();
}

void ThumbnailLoader::clearFailedCache() {
    log::info("[ThumbnailLoader] clearFailedCache: clearing all failed entries");
    paimon::cache::ThumbnailCache::get().clearAllFailed();
    paimon::levelthumbs::LevelThumbsClient::get().clearCache();
    {
        std::lock_guard<std::mutex> lock(m_cooldownMutex);
        m_recentFailureCount.store(0, std::memory_order_relaxed);
        m_globalCooldownUntil = std::chrono::steady_clock::time_point{};
    }
}

void ThumbnailLoader::invalidateLevel(int levelID, bool isGif) {
    int key = isGif ? -levelID : levelID;
    log::info("[ThumbnailLoader] invalidateLevel: levelID={} key={}", levelID, key);
    // explicit invalidation permits an immediate manifest refresh.
    m_manifestRequestedAt.erase(levelID);

    auto& cache = paimon::cache::ThumbnailCache::get();
    std::vector<InvalidationCallback> listeners;

    {
        std::unique_lock<std::shared_mutex> lock(m_queueMutex);
        cache.incrementInvalidation(levelID);

        cache.removeFromRam(levelID, false);
        cache.removeFromRam(levelID, true);

        std::string pngKey = paimon::cache::CacheKey::fromLegacy(levelID).toString();
        std::string gifKey = paimon::cache::CacheKey::fromLegacy(-levelID).toString();
        cache.clearFailed(pngKey);
        cache.clearFailed(gifKey);
        cache.clearNotFound(pngKey);
        cache.clearNotFound(gifKey);

        m_revisionCheckedThisSession.erase(levelID);

        cache.clearUrlsForLevel(levelID);

        listeners.reserve(m_invalidationListeners.size());
        for (auto const& [_, cb] : m_invalidationListeners) {
            if (cb) listeners.push_back(cb);
        }
    }

    {
        std::unique_lock<std::shared_mutex> gifLock(m_gifLevelsMutex);
        m_gifLevels.erase(levelID);
    }

    HttpClient::get().removeManifestEntry(levelID);

    HttpClient::get().removeExistsEntry(levelID);

    HttpClient::get().clearThumbnailNotFound(levelID);

    paimon::levelthumbs::LevelThumbsClient::get().clearNotFound(levelID);

    ThumbnailTransportClient::get().invalidateGalleryMetadata(levelID);

    VideoThumbnailSprite::removeForLevel(levelID);

    LocalThumbs::get().invalidateLookup(levelID);

    if (!listeners.empty() && !m_shuttingDown.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
        Loader::get()->queueInMainThread([listeners = std::move(listeners), levelID]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            for (auto& cb : listeners) {
                if (cb) cb(levelID);
            }
        });
    }

    {
        auto gifPathStr = paimon::paths::toUtf8(getCachePath(levelID, true));
        AnimatedGIFSprite::remove(gifPathStr);
    }

    if (paimon::settings::general::enableDiskCache()) {
        spawnDisk([levelID, this]() {
            std::error_code ec;
            auto pngPath = getCachePath(levelID, false);
            auto gifPath = getCachePath(levelID, true);
            if (std::filesystem::exists(pngPath, ec)) {
                std::filesystem::remove(pngPath, ec);
            }
            if (std::filesystem::exists(gifPath, ec)) {
                std::filesystem::remove(gifPath, ec);
            }
            auto gifPathStr = paimon::paths::toUtf8(gifPath);
            auto gifDiskCachePath = AnimatedGIFSprite::getCachePath(gifPathStr);
            std::filesystem::remove(gifDiskCachePath, ec);

            auto& cache = paimon::cache::ThumbnailCache::get();
            cache.removeDisk(levelID, false);
            cache.removeDisk(levelID, true);
        });
    }
}

int ThumbnailLoader::getInvalidationVersion(int levelID) const {
    return paimon::cache::ThumbnailCache::get().getInvalidationVersion(levelID);
}

int ThumbnailLoader::addInvalidationListener(InvalidationCallback callback) {
    if (!callback) return 0;
    std::unique_lock<std::shared_mutex> lock(m_queueMutex);
    int id = m_nextInvalidationListenerId++;
    m_invalidationListeners[id] = std::move(callback);
    return id;
}

void ThumbnailLoader::removeInvalidationListener(int listenerId) {
    if (listenerId <= 0) return;
    std::unique_lock<std::shared_mutex> lock(m_queueMutex);
    m_invalidationListeners.erase(listenerId);
}

void ThumbnailLoader::clearDiskCache() {
    log::info("[ThumbnailLoader] clearDiskCache: clearing disk cache (preserving main levels 1-22)");
    spawnDisk([this]() {
        auto cacheDir = paimon::quality::cacheDir();
        auto [preserved, removed] = paimon::clearCachePreservingMainLevels(
            cacheDir, {"gifs"});
        log::info("[ThumbnailLoader] clearDiskCache: preserved {} entries, removed {}",
            preserved, removed);

        paimon::cache::ThumbnailCache::get().clearDisk();
        initDiskCache();
    });
}

void ThumbnailLoader::clearPendingQueue() {
    std::unique_lock<std::shared_mutex> lock(m_queueMutex);
    for (auto& [id, task] : m_tasks) {
        task->cancelled = true;
    }
    for (auto& [id, task] : m_fallbackTasks) {
        task->cancelled = true;
    }
}

void ThumbnailLoader::updateSessionCache(int levelID, cocos2d::CCTexture2D* texture) {
    if (!texture) return;
    bool isGif = levelID < 0;
    int realID = std::abs(levelID);
    paimon::cache::ThumbnailCache::get().addToRam(realID, isGif, texture);
}

void ThumbnailLoader::requestShutdown() {
    m_shuttingDown.store(true, std::memory_order_release);
    if (m_diskPool) m_diskPool->requestStop();
    if (m_cpuPool) m_cpuPool->requestStop();
}

void ThumbnailLoader::cleanup() {
    cleanupUntil(std::chrono::steady_clock::now() + std::chrono::milliseconds(1500));
}

void ThumbnailLoader::cleanupUntil(std::chrono::steady_clock::time_point deadline) {
    if (!beginCleanup("cleanup")) {
        return;
    }
    logShutdownSnapshot("cleanup begin");

    log::info("[ThumbnailLoader] cleanup: shutting down loader");
    requestShutdown();
    clearPendingQueue();
    waitBackgroundWorkers(deadline);

    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        m_pendingCallbacks.clear();
    }
    {
        std::lock_guard<std::mutex> lock(m_uploadMutex);
        for (auto& pu : m_pendingUploads) {
            if (pu.image) {
                pu.image->release();
                pu.image = nullptr;
            }
        }
        m_pendingUploads.clear();
    }

    // listeners first: cell dtors touch ccpoolmanager.
    {
        std::unique_lock<std::shared_mutex> lock(m_queueMutex);
        m_invalidationListeners.clear();

        for (auto& [id, task] : m_tasks) {
            if (task) task->callbacks.clear();
        }
        m_tasks.clear();
        for (auto& [id, task] : m_fallbackTasks) {
            if (task) task->callbacks.clear();
        }
        m_fallbackTasks.clear();
        for (auto& [url, task] : m_urlTasks) {
            if (task) task->callbacks.clear();
        }
        m_urlTasks.clear();
    }

    clearCache();

    logShutdownSnapshot("cleanup end");
    m_cleanupFinished.store(true, std::memory_order_release);
}

void ThumbnailLoader::spawnDisk(std::function<void()> job) {
    if (m_shuttingDown.load(std::memory_order_acquire)) return;
    if (m_diskPool) m_diskPool->enqueue(std::move(job));
}

void ThumbnailLoader::spawnCpu(std::function<void()> job) {
    if (m_shuttingDown.load(std::memory_order_acquire)) return;
    if (m_cpuPool) m_cpuPool->enqueue(std::move(job));
}

void ThumbnailLoader::waitBackgroundWorkers(std::chrono::steady_clock::time_point deadline) {
    if (m_diskPool) m_diskPool->waitShutdown(deadline);
    if (m_cpuPool) m_cpuPool->waitShutdown(deadline);
}

bool ThumbnailLoader::isTextureSane(cocos2d::CCTexture2D* tex) {
    if (!tex) return false;
    uintptr_t addr = reinterpret_cast<uintptr_t>(tex);
    if (addr < 0x10000) return false;

    auto sz = tex->getContentSize();
    if (std::isnan(sz.width) || std::isnan(sz.height)) return false;
    return sz.width > 0.f && sz.height > 0.f;
}

void ThumbnailLoader::requestUrlLoad(std::string const& url, LoadCallback callback, int priority) {
    if (url.empty()) {
        if (callback) callback(nullptr, false);
        return;
    }

    auto& cache = paimon::cache::ThumbnailCache::get();
    std::string cacheKey = paimon::cache::normalizeUrlKey(url);

    std::unique_lock<std::shared_mutex> lock(m_queueMutex);

    auto urlTex = cache.getUrlFromRam(cacheKey);
    if (urlTex.has_value()) {
        cache.stats().ramHits.fetch_add(1, std::memory_order_relaxed);
        auto tex = urlTex.value();
        if (callback) enqueuePendingCallback(std::move(callback), tex.data(), true);
        return;
    }
    cache.stats().ramMisses.fetch_add(1, std::memory_order_relaxed);

    std::string failKey = "url_" + cacheKey;
    if (cache.isFailed(failKey)) {
        if (callback) enqueuePendingCallback(std::move(callback), nullptr, false);
        return;
    }

    auto taskIt = m_urlTasks.find(cacheKey);
    if (taskIt != m_urlTasks.end()) {
        if (callback) taskIt->second->callbacks.push_back(callback);
        if (priority > taskIt->second->priority) {
            taskIt->second->priority = priority;
        }
        return;
    }

    auto task = std::make_shared<Task>();
    task->levelID = 0;
    task->url = url;
    task->urlCacheKey = cacheKey;
    task->priority = priority;
    task->isUrlTask = true;
    if (callback) task->callbacks.push_back(callback);

    m_urlTasks[cacheKey] = task;

    if (m_activeUrlTaskCount < m_maxConcurrentUrlTasks) {
        task->running = true;
        m_activeUrlTaskCount.fetch_add(1, std::memory_order_relaxed);
        spawnDisk([this, task]() {
            if (m_shuttingDown.load(std::memory_order_acquire)) {
                return;
            }
            workerUrlDownload(task);
        });
    }
}

void ThumbnailLoader::processUrlQueue() {
    if (m_shuttingDown.load(std::memory_order_acquire)) return;
    if (m_gameplayPaused.load(std::memory_order_acquire)) return;
    while (m_activeUrlTaskCount < m_maxConcurrentUrlTasks) {
        std::shared_ptr<Task> bestTask = nullptr;
        for (auto& [_, task] : m_urlTasks) {
            if (!task || task->running || task->cancelled) continue;
            if (!bestTask || task->priority > bestTask->priority) {
                bestTask = task;
            }
        }
        if (!bestTask) break;

        bestTask->running = true;
        m_activeUrlTaskCount.fetch_add(1, std::memory_order_relaxed);
        spawnDisk([this, task = bestTask]() {
            if (m_shuttingDown.load(std::memory_order_acquire)) {
                return;
            }
            workerUrlDownload(task);
        });
    }
}

bool ThumbnailLoader::isUrlLoaded(std::string const& url) const {
    return paimon::cache::ThumbnailCache::get().getUrlFromRam(paimon::cache::normalizeUrlKey(url)).has_value();
}

void ThumbnailLoader::workerUrlDownload(std::shared_ptr<Task> task) {
    if (task->cancelled || m_shuttingDown.load(std::memory_order_acquire)) {
        if (!paimon::isRuntimeShuttingDown()) {
            Loader::get()->queueInMainThread([this, task]() { finishTask(task, nullptr, false); });
        }
        return;
    }

    std::string url = task->url;
    paimon::cache::ThumbnailCache::get().stats().downloads.fetch_add(1, std::memory_order_relaxed);

    auto retryCount = std::make_shared<std::atomic<int>>(0);
    static constexpr int MAX_URL_DOWNLOAD_RETRIES = 1;

    auto attemptDownload = std::make_shared<std::function<void()>>(nullptr);
    // weak retry closure; the in-flight callback holds the only strong ref.
    std::weak_ptr<std::function<void()>> weakAttempt = attemptDownload;
    *attemptDownload = [this, task, url, retryCount, weakAttempt]() {
        auto strongAttempt = weakAttempt.lock();
        if (!strongAttempt) return;
        ThumbnailTransportClient::get().downloadFromUrlData(url,
            [this, task, url, retryCount, strongAttempt](bool success, std::vector<uint8_t> const& data) {
                if (task->cancelled || m_shuttingDown.load(std::memory_order_acquire)) {
                    if (!paimon::isRuntimeShuttingDown()) {
                        Loader::get()->queueInMainThread([this, task]() {
                            finishTask(task, nullptr, false);
                        });
                    }
                    return;
                }
                if (success && !data.empty()) {
                    spawnCpu([this, task, data]() {
                        auto decoded = decodeImageData(data, 0, URL_CACHE_MAX_DIM);
                        if (decoded.success && (decoded.image || !decoded.pixels.empty())) {
                            if (!decoded.pixels.empty()) {
                                enqueuePendingUpload({task, nullptr, std::move(decoded.pixels), decoded.width, decoded.height, 0,
                                    false/*fallbacktodownload*/, decoded.originalWidth, decoded.originalHeight});
                            } else {
                                enqueuePendingUpload({task, decoded.image, {}, 0, 0, 0,
                                    false/*fallbacktodownload*/, decoded.originalWidth, decoded.originalHeight});
                            }
                        } else {
                            if (!m_shuttingDown.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
                                Loader::get()->queueInMainThread([this, task]() {
                                    finishTask(task, nullptr, false);
                                });
                            }
                        }
                    });
                    return;
                }

                // empty success: cctexturecache already owns the texture.
                if (success && data.empty()) {
                    if (!m_shuttingDown.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
                        Loader::get()->queueInMainThread([this, task, url]() {
                            if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
                                return;
                            }
                            if (auto* tex = CCTextureCache::sharedTextureCache()->textureForKey(url.c_str())) {
                                finishTask(task, tex, true);
                            } else {
                                finishTask(task, nullptr, false);
                            }
                        });
                    }
                    return;
                }

                int attempt = retryCount->fetch_add(1);
                if (attempt < MAX_URL_DOWNLOAD_RETRIES) {
                    log::warn("[ThumbnailLoader] workerUrlDownload: download failed for {} (attempt {}), retrying...", url, attempt + 1);
                    paimon::cache::ThumbnailCache::get().stats().downloadErrors.fetch_add(1, std::memory_order_relaxed);
                    (*strongAttempt)();
                } else {
                    log::warn("[ThumbnailLoader] workerUrlDownload: download failed for {} after retries", url);
                    paimon::cache::ThumbnailCache::get().stats().downloadErrors.fetch_add(1, std::memory_order_relaxed);
                    if (!paimon::isRuntimeShuttingDown()) {
                        Loader::get()->queueInMainThread([this, task]() {
                            finishTask(task, nullptr, false);
                        });
                    }
                }
            }
        );
    };
    (*attemptDownload)();
}

ThumbnailLoader::DecodeResult ThumbnailLoader::decodeImageData(std::vector<uint8_t> const& data, int realID, int maxDim) {
    DecodeResult result;
    auto t0 = std::chrono::steady_clock::now();

    // the old 4096px guard sent anything larger to CCImage, which then uploaded
    // the full-resolution texture on the main thread (a 5120x2880 cache entry
    // meant a ~59 MB upload). Decode larger sources with stb and always
    // downsample before the texture reaches the main thread.
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    constexpr int kMaxSourceDim = 4096;
    constexpr uint64_t kMaxSourcePixels = 8ull * 1024 * 1024;
#else
    constexpr int kMaxSourceDim = 8192;
    constexpr uint64_t kMaxSourcePixels = 24ull * 1024 * 1024;
#endif

    {
        int infoW = 0, infoH = 0, infoChannels = 0;
        bool const hasInfo = stbi_info_from_memory(
            data.data(), static_cast<int>(data.size()), &infoW, &infoH, &infoChannels) != 0;
        bool const sourceFits =
            hasInfo && infoW > 0 && infoH > 0 &&
            infoW <= kMaxSourceDim && infoH <= kMaxSourceDim &&
            static_cast<uint64_t>(infoW) * static_cast<uint64_t>(infoH) <= kMaxSourcePixels;

        if (sourceFits) {
            DecodeBudgetGuard budget(
                static_cast<size_t>(infoW) * static_cast<size_t>(infoH) * 4);
            int w = 0, h = 0, channels = 0;
            unsigned char* pixelData = stbi_load_from_memory(
                data.data(), static_cast<int>(data.size()), &w, &h, &channels, 4);
            if (pixelData && w > 0 && h > 0) {
                bool isAnim = paimon::format::isGif(data.data(), data.size());

                result.width = w;
                result.height = h;
                result.originalWidth = w;
                result.originalHeight = h;
                result.isGif = isAnim;

                if (realID > 0 && !LevelColors::get().getPair(realID)) {
                    LevelColors::get().extractFromRawData(realID, pixelData, w, h, true);
                }

                bool downsampleRejected = false;
                if (maxDim > 0 && (w > maxDim || h > maxDim)) {
                    auto ds = ImageLoadHelper::downsampleForCache(pixelData, w, h, maxDim);
                    if (!ds.pixels.empty() && ds.width > 0 && ds.height > 0) {
                        result.pixels = std::move(ds.pixels);
                        result.width = ds.width;
                        result.height = ds.height;
                        result.success = true;
                    } else {
                        downsampleRejected = true;
                        log::warn("[ThumbnailLoader] no se pudo reducir imagen {}x{} a {}px (nivel {})",
                            w, h, maxDim, realID);
                    }
                }

                if (!result.success && !downsampleRejected) {
                    size_t byteCount = static_cast<size_t>(w) * h * 4;
                    result.pixels.assign(pixelData, pixelData + byteCount);
                    result.success = true;
                }

                stbi_image_free(pixelData);
                if (downsampleRejected) {
                    auto t1 = std::chrono::steady_clock::now();
                    result.decodeTimeUs = std::chrono::duration_cast<std::chrono::microseconds>(
                        t1 - t0).count();
                    paimon::cache::ThumbnailCache::get().stats().decodeTimeUsTotal.fetch_add(
                        static_cast<uint64_t>(result.decodeTimeUs), std::memory_order_relaxed);
                    return result;
                }
            } else if (pixelData) {
                stbi_image_free(pixelData);
            }
        } else if (hasInfo) {
            log::warn("[ThumbnailLoader] rechazando imagen {}x{} para nivel {} (limite {}px/{}MP)",
                infoW, infoH, realID, kMaxSourceDim, kMaxSourcePixels / (1024 * 1024));
            return result;
        }
    }

    if (!result.success && !data.empty()) {
        auto* img = new (std::nothrow) CCImage();
        if (img && img->initWithImageData(const_cast<uint8_t*>(data.data()), data.size())) {
            int const w = img->getWidth();
            int const h = img->getHeight();
            uint64_t const pixels = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
            uint8_t const* src = img->getData();
            // never hand a full-size CCImage to the main thread: convert it to
            // RGBA and downsample here, on the worker.
            if (src && w > 0 && h > 0 && w <= kMaxSourceDim && h <= kMaxSourceDim &&
                pixels > 0 && pixels <= kMaxSourcePixels) {
                try {
                    int const components = img->hasAlpha() ? 4 : 3;
                    std::vector<uint8_t> rgba;
                    if (components == 4) {
                        rgba.assign(src, src + static_cast<size_t>(pixels) * 4);
                    } else {
                        rgba.resize(static_cast<size_t>(pixels) * 4);
                        ImageConverter::rgbToRgbaFast(src, rgba.data(), static_cast<size_t>(pixels));
                    }

                    result.originalWidth = w;
                    result.originalHeight = h;
                    result.width = w;
                    result.height = h;
                    if (maxDim > 0 && (w > maxDim || h > maxDim)) {
                        auto ds = ImageLoadHelper::downsampleForCache(rgba.data(), w, h, maxDim);
                        if (!ds.pixels.empty() && ds.width > 0 && ds.height > 0) {
                            result.pixels = std::move(ds.pixels);
                            result.width = ds.width;
                            result.height = ds.height;
                        }
                    } else {
                        result.pixels = std::move(rgba);
                    }
                    result.success = !result.pixels.empty();
                } catch (std::bad_alloc const&) {
                    log::warn("[ThumbnailLoader] out of memory decoding CCImage {}x{} (nivel {})", w, h, realID);
                    result.pixels.clear();
                    result.success = false;
                }
            } else {
                log::warn("[ThumbnailLoader] CCImage demasiado grande para subir: {}x{} (nivel {})", w, h, realID);
            }
            img->release();
        } else if (img) {
            img->release();
        } else {
            log::warn("[ThumbnailLoader] out of memory allocating CCImage (nivel {})", realID);
        }
    }

    auto t1 = std::chrono::steady_clock::now();
    result.decodeTimeUs = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
    paimon::cache::ThumbnailCache::get().stats().decodeTimeUsTotal.fetch_add(static_cast<uint64_t>(result.decodeTimeUs), std::memory_order_relaxed);

    return result;
}

void ThumbnailLoader::updateRemoteRevision(int levelID, std::string const& revisionToken) {
    if (levelID <= 0 || revisionToken.empty()) return;

    std::unique_lock<std::shared_mutex> lock(m_queueMutex);
    auto it = m_remoteRevisions.find(levelID);
    if (it != m_remoteRevisions.end() && it->second == revisionToken) {
        return;
    }

    bool hadPrevious = (it != m_remoteRevisions.end());
    m_remoteRevisions[levelID] = revisionToken;

    if (hadPrevious) {
        log::info("[ThumbnailLoader] remote revision changed for level {}, invalidating", levelID);
        if (!m_shuttingDown.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
            Loader::get()->queueInMainThread([this, levelID]() {
                invalidateLevel(levelID, false);
                invalidateLevel(levelID, true);
            });
        }
    }
}

void ThumbnailLoader::enqueueBatchDownload(std::shared_ptr<Task> task,
                                           std::shared_ptr<std::atomic<int>> retryCount) {
    bool shouldFlushNow = false;
    {
        std::lock_guard<std::mutex> lock(m_batchPendingMutex);
        m_batchPendingDownloads.push_back({task, retryCount});
        if (m_batchPendingDownloads.size() >= BATCH_FLUSH_THRESHOLD) {
            shouldFlushNow = true;
        }
    }
    if (shouldFlushNow) {
        if (!paimon::isRuntimeShuttingDown()) {
            Loader::get()->queueInMainThread([this]() { flushBatchDownloads(); });
        }
        return;
    }
    scheduleBatchFlush();
}

void ThumbnailLoader::scheduleBatchFlush() {
    bool expected = false;
    if (!m_batchFlushScheduled.compare_exchange_strong(expected, true,
            std::memory_order_acq_rel, std::memory_order_acquire)) {
        return;
    }
    if (paimon::isRuntimeShuttingDown() || m_shuttingDown.load(std::memory_order_acquire)) {
        m_batchFlushScheduled.store(false, std::memory_order_release);
        return;
    }
    Loader::get()->queueInMainThread([this]() {
        if (paimon::isRuntimeShuttingDown() || m_shuttingDown.load(std::memory_order_acquire)) {
            m_batchFlushScheduled.store(false, std::memory_order_release);
            return;
        }
        float delay = static_cast<float>(BATCH_FLUSH_DELAY_MS) / 1000.f;
        paimon::scheduleMainThreadDelay(delay, [this]() {
            if (paimon::isRuntimeShuttingDown() || m_shuttingDown.load(std::memory_order_acquire)) {
                m_batchFlushScheduled.store(false, std::memory_order_release);
                return;
            }
            flushBatchDownloads();
        });
    });
}

void ThumbnailLoader::flushBatchDownloads() {
    static constexpr int MAX_DOWNLOAD_RETRIES = 1;

    std::vector<BatchPending> drained;
    bool moreLeft = false;
    {
        std::lock_guard<std::mutex> lock(m_batchPendingMutex);
        if (m_batchPendingDownloads.empty()) {
            m_batchFlushScheduled.store(false, std::memory_order_release);
            return;
        }
        size_t take = std::min<size_t>(m_batchPendingDownloads.size(), BATCH_FLUSH_THRESHOLD);
        drained.assign(m_batchPendingDownloads.begin(), m_batchPendingDownloads.begin() + take);
        m_batchPendingDownloads.erase(m_batchPendingDownloads.begin(), m_batchPendingDownloads.begin() + take);
        moreLeft = !m_batchPendingDownloads.empty();
        if (!moreLeft) {
            m_batchFlushScheduled.store(false, std::memory_order_release);
        }
    }

    if (moreLeft) {
        float delay = static_cast<float>(BATCH_FLUSH_DELAY_MS) / 1000.f;
        paimon::scheduleMainThreadDelay(delay, [this]() {
            if (paimon::isRuntimeShuttingDown() || m_shuttingDown.load(std::memory_order_acquire)) {
                m_batchFlushScheduled.store(false, std::memory_order_release);
                return;
            }
            flushBatchDownloads();
        });
    }

    if (drained.empty()) return;

    std::vector<BatchPending> gifTasks;
    std::vector<BatchPending> staticTasks;
    gifTasks.reserve(drained.size());
    staticTasks.reserve(drained.size());
    for (auto& pending : drained) {
        if (!pending.task) continue;
        if (pending.task->levelID < 0) gifTasks.push_back(std::move(pending));
        else staticTasks.push_back(std::move(pending));
    }

    auto dispatchSingleDownload = [this](BatchPending pending, bool isGif) {
        if (!pending.task) return;
        int realID = std::abs(pending.task->levelID);
        if (realID <= 0) return;

        int attempt = pending.retryCount ? pending.retryCount->fetch_add(1) : MAX_DOWNLOAD_RETRIES;
        if (attempt < MAX_DOWNLOAD_RETRIES && !isGlobalCooldownActive()) {
            std::shared_ptr<Task> task = pending.task;
            HttpClient::get().downloadThumbnail(realID, isGif,
                [this, task, realID](bool retrySuccess, std::vector<uint8_t> const& retryData, int, int) {
                    if (m_shuttingDown.load(std::memory_order_acquire)) {
                        if (!paimon::isRuntimeShuttingDown()) {
                            Loader::get()->queueInMainThread([this, task]() {
                                finishTask(task, nullptr, false);
                            });
                        }
                        return;
                    }
                    if (retrySuccess && !retryData.empty()) {
                        processDownloadedData(task, retryData, realID);
                    } else if (!paimon::isRuntimeShuttingDown()) {
                        Loader::get()->queueInMainThread([this, task]() {
                            finishTask(task, nullptr, false);
                        });
                    }
                });
        } else if (!paimon::isRuntimeShuttingDown()) {
            Loader::get()->queueInMainThread([this, pending]() {
                finishTask(pending.task, nullptr, false);
            });
        }
    };

    for (auto& pending : gifTasks) {
        dispatchSingleDownload(std::move(pending), true);
    }

    std::unordered_map<int, std::vector<BatchPending>> idToTasks;
    std::vector<int> ids;
    ids.reserve(staticTasks.size());
    for (auto& pending : staticTasks) {
        if (!pending.task) continue;
        int realID = std::abs(pending.task->levelID);
        if (realID <= 0) continue;
        if (idToTasks.find(realID) == idToTasks.end()) {
            ids.push_back(realID);
        }
        idToTasks[realID].push_back(std::move(pending));
    }

    if (ids.empty()) return;

    PaimonDebug::log("[ThumbnailLoader] flushBatchDownloads: dispatching {} unique ids ({} tasks)",
        ids.size(), drained.size());

    auto self = this;

    HttpClient::get().downloadThumbnailsBatch(ids,
        [self, idToTasks = std::move(idToTasks)]
        (bool success, std::unordered_map<int, HttpClient::BatchItem> const& items) {
            if (self->m_shuttingDown.load(std::memory_order_acquire)) {
                for (auto& [id, pendings] : idToTasks) {
                    for (auto& pending : pendings) {
                        if (pending.task && !paimon::isRuntimeShuttingDown()) {
                            Loader::get()->queueInMainThread([self, pending]() {
                                self->finishTask(pending.task, nullptr, false);
                            });
                        }
                    }
                }
                return;
            }

            for (auto& [realID, pendings] : idToTasks) {
                auto it = items.find(realID);
                bool itemOk = (it != items.end()) && it->second.ok && !it->second.data.empty();

                if (success && itemOk) {
                    for (auto& pending : pendings) {
                        if (!pending.task) continue;
                        std::vector<uint8_t> data = it->second.data;
                        self->processDownloadedData(pending.task, std::move(data), realID);
                    }
                    continue;
                }

                // manifest-less retry burns two round trips (one 4s cdn timeout) pre-fallback: retry only with a known copy.
                if (success && !HttpClient::get().getManifestEntry(realID).has_value()) {
                    HttpClient::get().markThumbnailNotFound(realID);
                    for (auto& pending : pendings) {
                        if (!pending.task) continue;
                        pending.task->wasNotFound = true;
                        if (!paimon::isRuntimeShuttingDown()) {
                            Loader::get()->queueInMainThread([self, pending]() {
                                self->finishTask(pending.task, nullptr, false);
                            });
                        }
                    }
                    continue;
                }

                for (auto& pending : pendings) {
                    if (!pending.task) continue;
                    int attempt = pending.retryCount ? pending.retryCount->fetch_add(1) : MAX_DOWNLOAD_RETRIES;
                    if (attempt < MAX_DOWNLOAD_RETRIES && !self->isGlobalCooldownActive()) {
                        bool isGif = pending.task->levelID < 0;
                        log::warn("[ThumbnailLoader] flushBatch: item missing for level {}, falling back to single download", realID);
                        paimon::cache::ThumbnailCache::get().stats().downloadErrors.fetch_add(1, std::memory_order_relaxed);
                        std::shared_ptr<Task> task = pending.task;
                        HttpClient::get().downloadThumbnail(realID, isGif,
                            [self, task, realID](bool retrySuccess, std::vector<uint8_t> const& retryData, int, int) {
                                if (self->m_shuttingDown.load(std::memory_order_acquire)) {
                                    if (!paimon::isRuntimeShuttingDown()) {
                                        Loader::get()->queueInMainThread([self, task]() {
                                            self->finishTask(task, nullptr, false);
                                        });
                                    }
                                    return;
                                }
                                if (retrySuccess && !retryData.empty()) {
                                    self->processDownloadedData(task, retryData, realID);
                                } else {
                                    log::warn("[ThumbnailLoader] flushBatch: single fallback also failed for level {}", realID);
                                    paimon::cache::ThumbnailCache::get().stats().downloadErrors.fetch_add(1, std::memory_order_relaxed);
                                    if (!paimon::isRuntimeShuttingDown()) {
                                        Loader::get()->queueInMainThread([self, task]() {
                                            self->finishTask(task, nullptr, false);
                                        });
                                    }
                                }
                            });
                    } else {
                        log::warn("[ThumbnailLoader] flushBatch: download failed for level {} after retries", realID);
                        paimon::cache::ThumbnailCache::get().stats().downloadErrors.fetch_add(1, std::memory_order_relaxed);
                        if (!paimon::isRuntimeShuttingDown()) {
                            Loader::get()->queueInMainThread([self, pending]() {
                                self->finishTask(pending.task, nullptr, false);
                            });
                        }
                    }
                }
            }
        });
}
