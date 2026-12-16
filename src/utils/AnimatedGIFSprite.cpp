#include "FilesystemPath.hpp"
#include "AnimatedGIFSprite.hpp"
#include "DominantColors.hpp"
#include "Debug.hpp"
#include "FrameBudget.hpp"
#include "BoundedFileRead.hpp"
#include "../features/thumbnails/services/ThumbnailCache.hpp"
#include "../core/QualityConfig.hpp"
#include "../core/Settings.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "LocalAssetStore.hpp"
#include <cstdint>
#include <climits>
#include <Geode/loader/Log.hpp>
#include <fstream>
#include <filesystem>
#include <Geode/utils/string.hpp>
#include <algorithm>
#include <cmath>
#include <exception>
#include "JoinWithWarning.hpp"

using namespace geode::prelude;

static void enforceSharedCacheBudget() {
    if (!paimon::isRuntimeShuttingDown() && paimon::cache::ThumbnailCache::isAlive()) {
        paimon::cache::ThumbnailCache::get().evictRamIfNeeded();
    }
}

static float getContentScaleFactorSafe() {
    // point-space; ui containers already scale.
    return 1.0f;
}

static size_t getSharedGIFDataSize(AnimatedGIFSprite::SharedGIFData const& data) {
    size_t entrySize = 0;
    for (auto* tex : data.textures) {
        if (!tex) continue;
        entrySize += tex->getPixelsWide() * tex->getPixelsHigh() * 4;
    }
    return entrySize;
}

static std::vector<uint8_t> readGifFile(std::string const& path) {
    return paimon::file::readBytes(paimon::assets::pathFromUtf8(path), 64ull * 1024 * 1024);
}

std::unordered_map<std::string, AnimatedGIFSprite::SharedGIFData> AnimatedGIFSprite::s_gifCache;
std::list<std::string> AnimatedGIFSprite::s_lruList;
std::unordered_map<std::string, std::list<std::string>::iterator> AnimatedGIFSprite::s_lruMap;
std::unordered_set<std::string> AnimatedGIFSprite::s_pinnedGIFs;
std::shared_mutex AnimatedGIFSprite::s_cacheMutex;
size_t AnimatedGIFSprite::s_currentCacheSize = 0;

size_t AnimatedGIFSprite::getMaxCacheMem() {
    // snapshot settings per version bump; eviction runs often.
    static size_t s_cachedMax = 0;
    static uint64_t s_cachedVer = UINT64_MAX;
    uint64_t ver = paimon::settings::internal::g_settingsVersion.load(std::memory_order_relaxed);
    if (s_cachedMax != 0 && ver == s_cachedVer) return s_cachedMax;
    s_cachedVer = ver;
    bool ramCache = Mod::get()->getSavedValue<bool>("gif-ram-cache", true);
    if (ramCache) {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
        s_cachedMax = 80ull * 1024 * 1024;
#else
        s_cachedMax = 150ull * 1024 * 1024;
#endif
    } else {
        s_cachedMax = 10ull * 1024 * 1024;
    }
    return s_cachedMax;
}

std::shared_ptr<AnimatedGIFSprite::WorkerState>& AnimatedGIFSprite::workerState() {
    // Heap-leaked: detached workers finishing during DllMain still hold their own shared_ptr.
    static auto* holder = new std::shared_ptr<WorkerState>(std::make_shared<WorkerState>());
    return *holder;
}

std::vector<AnimatedGIFSprite::WorkerThread> AnimatedGIFSprite::s_workerThreads;
std::atomic<bool> AnimatedGIFSprite::s_shutdownMode = false;
std::mutex AnimatedGIFSprite::s_workerLifecycleMutex;

size_t AnimatedGIFSprite::currentCacheBytes() {
    std::shared_lock lock(s_cacheMutex);
    return s_currentCacheSize;
}

bool AnimatedGIFSprite::initWorker() {
    if (paimon::isRuntimeShuttingDown()) return false;
    std::lock_guard<std::mutex> lock(s_workerLifecycleMutex);
    if (paimon::isRuntimeShuttingDown()) return false;
    s_shutdownMode.store(false, std::memory_order_release);
    auto state = workerState();
    if (!state->workerRunning.load(std::memory_order_acquire)) {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
        constexpr int NUM_GIF_WORKERS = 1;
#else
        constexpr int NUM_GIF_WORKERS = 3;
#endif
        try {
            s_workerThreads.reserve(NUM_GIF_WORKERS);
            state->workerRunning.store(true, std::memory_order_release);
            for (int i = 0; i < NUM_GIF_WORKERS; ++i) {
                auto exited = std::make_shared<std::atomic<bool>>(false);
                {
                    std::lock_guard<std::mutex> queueLock(state->queueMutex);
                    ++state->aliveWorkers;
                }
                try {
                    std::thread t(&AnimatedGIFSprite::workerLoop, state, exited);
                    s_workerThreads.push_back({std::move(t), std::move(exited)});
                } catch (...) {
                    {
                        std::lock_guard<std::mutex> queueLock(state->queueMutex);
                        if (state->aliveWorkers > 0) --state->aliveWorkers;
                    }
                    state->doneCV.notify_all();
                    throw;
                }
            }
        } catch (...) {
            {
                std::lock_guard<std::mutex> queueLock(state->queueMutex);
                state->workerRunning.store(false, std::memory_order_release);
                state->taskQueue.clear();
            }
            state->queueCV.notify_all();
            auto const fallbackDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            for (auto& w : s_workerThreads) {
                auto const now = std::chrono::steady_clock::now();
                auto const remaining = now < fallbackDeadline
                    ? std::chrono::duration_cast<std::chrono::milliseconds>(fallbackDeadline - now)
                    : std::chrono::milliseconds(0);
#ifdef _WIN32
                paimon::joinOrDetachAfter(w.thread, remaining, "AnimatedGIFSprite");
#else
                paimon::joinOrDetachWithWarning(w.thread, remaining, "AnimatedGIFSprite", [&w]() {
                    return w.exited && w.exited->load(std::memory_order_acquire);
                });
#endif
            }
            s_workerThreads.clear();
            log::error("[AnimatedGIFSprite] Unable to start GIF workers");
            return false;
        }
        PaimonDebug::log("[AnimatedGIFSprite] Worker pool started ({} threads)", NUM_GIF_WORKERS);
    }
    return true;
}

void AnimatedGIFSprite::requestStopWorker() {
    s_shutdownMode.store(true, std::memory_order_release);
    auto state = workerState();
    {
        std::lock_guard<std::mutex> queueLock(state->queueMutex);
        state->workerRunning.store(false, std::memory_order_release);
        state->taskQueue.clear();
    }
    state->queueCV.notify_all();
}

void AnimatedGIFSprite::waitShutdownWorker(std::chrono::steady_clock::time_point deadline) {
    requestStopWorker();
    std::vector<WorkerThread> threads;
    {
        std::lock_guard<std::mutex> lock(s_workerLifecycleMutex);
        if (s_workerThreads.empty()) return;
        threads.swap(s_workerThreads);
    }
    auto state = workerState();
    {
        std::unique_lock<std::mutex> queueLock(state->queueMutex);
        state->doneCV.wait_until(queueLock, deadline, [s = state.get()]() {
            return s->aliveWorkers == 0;
        });
    }
    for (auto& w : threads) {
        if (!w.thread.joinable()) continue;
        auto const now = std::chrono::steady_clock::now();
        auto const remaining = now < deadline
            ? std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
            : std::chrono::milliseconds(0);
#ifdef _WIN32
        paimon::joinOrDetachAfter(w.thread, remaining, "AnimatedGIFSprite");
#else
        paimon::joinOrDetachWithWarning(w.thread, remaining, "AnimatedGIFSprite", [&w]() {
            return w.exited && w.exited->load(std::memory_order_acquire);
        });
#endif
    }
}

void AnimatedGIFSprite::shutdownWorker() {
    waitShutdownWorker(std::chrono::steady_clock::now() + std::chrono::milliseconds(1500));
}

static constexpr uint32_t DISK_CACHE_VERSION = 2;

void AnimatedGIFSprite::evictIfNeeded() {
    size_t maxMem = getMaxCacheMem();
    // evict to 90% for headroom.
    size_t targetMem = maxMem * 9 / 10;
    trimCacheLocked(targetMem);
}

void AnimatedGIFSprite::trimCacheToBudget(size_t byteLimit) {
    std::unique_lock lock(s_cacheMutex);
    trimCacheLocked(byteLimit);
}

void AnimatedGIFSprite::trimCacheLocked(size_t targetMem) {
    while (s_currentCacheSize > targetMem && !s_lruList.empty()) {
        std::string toRemove = s_lruList.front();
        s_lruList.pop_front();
        s_lruMap.erase(toRemove);
        auto it = s_gifCache.find(toRemove);
        if (it != s_gifCache.end()) {
            size_t removeSize = 0;
            for (auto* tex : it->second.textures) {
                if (!tex) continue;
                removeSize += tex->getPixelsWide() * tex->getPixelsHigh() * 4;
                tex->release();
            }
            if (s_currentCacheSize >= removeSize) s_currentCacheSize -= removeSize;
            else s_currentCacheSize = 0;
            s_gifCache.erase(it);
        }
    }
}

void AnimatedGIFSprite::pinGIF(std::string const& key) {
    std::unique_lock<std::shared_mutex> lock(s_cacheMutex);
    s_pinnedGIFs.insert(key);
    auto lruIt = s_lruMap.find(key);
    if (lruIt != s_lruMap.end()) {
        s_lruList.erase(lruIt->second);
        s_lruMap.erase(lruIt);
    }
}

void AnimatedGIFSprite::unpinGIF(std::string const& key) {
    std::unique_lock<std::shared_mutex> lock(s_cacheMutex);
    if (s_pinnedGIFs.erase(key)) {
        if (s_gifCache.find(key) != s_gifCache.end()) {
            s_lruList.push_back(key);
            s_lruMap[key] = std::prev(s_lruList.end());
            evictIfNeeded();
        }
    }
}

AnimatedGIFSprite* AnimatedGIFSprite::create(std::string const& filename) {
    auto ret = new AnimatedGIFSprite();
    if (ret && ret->init()) {
        ret->autorelease();
        ret->m_filename = filename;

        if (ret->initFromCache(filename)) {
            return ret;
        }

        auto data = readGifFile(filename);
        if (!GIFDecoder::isGIF(data.data(), data.size())) return nullptr;

        auto gifData = GIFDecoder::decode(data.data(), data.size());
        if (gifData.frames.empty()) return nullptr;

        float sf = getContentScaleFactorSafe();

        SharedGIFData sharedData;
        sharedData.width = gifData.width;
        sharedData.height = gifData.height;

        for (auto const& frame : gifData.frames) {
            auto texture = new CCTexture2D();
            if (!texture->initWithData(
                frame.pixels.data(),
                kCCTexture2DPixelFormat_RGBA8888,
                frame.width,
                frame.height,
                CCSize(frame.width / sf, frame.height / sf)
            )) {
                texture->release();
                continue;
            }
            texture->setAntiAliasTexParameters();

            sharedData.textures.push_back(texture);
            sharedData.delays.push_back(frame.delayMs / 1000.0f);
            sharedData.frameRects.push_back(CCRect(0, 0, gifData.width, gifData.height));
        }
        if (sharedData.textures.empty()) return nullptr;

        {
            std::unique_lock<std::shared_mutex> lock(s_cacheMutex);
            auto existingIt = s_gifCache.find(filename);
            if (existingIt != s_gifCache.end()) {
                size_t oldSize = getSharedGIFDataSize(existingIt->second);
                for (auto* tex : existingIt->second.textures) {
                    if (tex) tex->release();
                }
                if (s_currentCacheSize >= oldSize) s_currentCacheSize -= oldSize;
                else s_currentCacheSize = 0;
            }

            s_gifCache[filename] = sharedData;

            s_currentCacheSize += getSharedGIFDataSize(sharedData);

            if (!s_pinnedGIFs.contains(filename)) {
                auto lruIt = s_lruMap.find(filename);
                if (lruIt != s_lruMap.end()) s_lruList.erase(lruIt->second);
                s_lruList.push_back(filename);
                s_lruMap[filename] = std::prev(s_lruList.end());
            }
        }

        bool initialized = ret->initFromCache(filename);
        {
            std::unique_lock<std::shared_mutex> lock(s_cacheMutex);
            evictIfNeeded();
        }
        enforceSharedCacheBudget();
        return initialized ? ret : nullptr;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

AnimatedGIFSprite* AnimatedGIFSprite::create(const void* data, size_t size) {
    auto ret = new AnimatedGIFSprite();
    if (ret && ret->init()) {
        ret->autorelease();
        ret->m_filename = "memory";

        if (!GIFDecoder::isGIF(static_cast<uint8_t const*>(data), size)) return nullptr;

        auto gifData = GIFDecoder::decode(static_cast<uint8_t const*>(data), size);
        if (gifData.frames.empty()) return nullptr;


        ret->m_canvasWidth = gifData.width;
        ret->m_canvasHeight = gifData.height;

        float sf = getContentScaleFactorSafe();

        for (auto const& frame : gifData.frames) {
            auto texture = new CCTexture2D();
            if (!texture->initWithData(
                frame.pixels.data(),
                kCCTexture2DPixelFormat_RGBA8888,
                frame.width,
                frame.height,
                CCSize(frame.width / sf, frame.height / sf)
            )) {
                texture->release();
                continue;
            }
            texture->setAntiAliasTexParameters();

            auto* gifFrame = new GIFFrame();
            gifFrame->texture = texture;
            gifFrame->delay = frame.delayMs / 1000.0f;
            gifFrame->rect = CCRect(0, 0, gifData.width, gifData.height);
            ret->m_frames.push_back(gifFrame);

            ret->m_frameColors.push_back({ {0,0,0}, {255,255,255} });
        }

        ret->setContentSize(CCSize(ret->m_canvasWidth / sf, ret->m_canvasHeight / sf));
        ret->setCurrentFrame(0);
        ret->scheduleUpdate();

        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void AnimatedGIFSprite::updateTextureLoading(float) {
    if (m_pendingFrames.empty()) {
        this->unschedule(schedule_selector(AnimatedGIFSprite::updateTextureLoading));

        SharedGIFData cacheEntry;
        cacheEntry.width = m_canvasWidth;
        cacheEntry.height = m_canvasHeight;

        for (auto* frame : m_frames) {
            if (frame->texture) frame->texture->retain();
            cacheEntry.textures.push_back(frame->texture);
            cacheEntry.delays.push_back(frame->delay);
            cacheEntry.frameRects.push_back(frame->rect);
        }

        {
            std::unique_lock<std::shared_mutex> lock(s_cacheMutex);
            auto existingIt = s_gifCache.find(m_filename);
            if (existingIt != s_gifCache.end()) {
                size_t oldSize = getSharedGIFDataSize(existingIt->second);
                for (auto* tex : existingIt->second.textures) {
                    if (tex) tex->release();
                }
                if (s_currentCacheSize >= oldSize) s_currentCacheSize -= oldSize;
                else s_currentCacheSize = 0;
            }
            s_gifCache[m_filename] = cacheEntry;

            s_currentCacheSize += getSharedGIFDataSize(cacheEntry);

            if (!s_pinnedGIFs.contains(m_filename)) {
                auto lruIt = s_lruMap.find(m_filename);
                if (lruIt != s_lruMap.end()) {
                    s_lruList.erase(lruIt->second);
                }
                s_lruList.push_back(m_filename);
                s_lruMap[m_filename] = std::prev(s_lruList.end());
            }
            evictIfNeeded();
        }

        enforceSharedCacheBudget();
        this->scheduleUpdate();
        return;
    }

    // bounded uploads per tick; always one to progress.
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    int framesToProcess = 1;
#else
    int framesToProcess = 3;
#endif
    float sf = getContentScaleFactorSafe();
    auto uploadStart = std::chrono::steady_clock::now();
    int64_t uploadBudgetUs = std::max<int64_t>(1, paimon::framebudget::remainingUs(
        paimon::framebudget::Stage::GifFrame));
    int uploadedThisTick = 0;

    while (framesToProcess > 0 && !m_pendingFrames.empty()) {
        if (uploadedThisTick > 0) {
            auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - uploadStart).count();
            if (elapsedUs >= uploadBudgetUs) break;
        }
        auto frameData = std::move(m_pendingFrames.front());

        auto* gifFrame = new GIFFrame();
        auto* texture = new CCTexture2D();

        bool success = texture->initWithData(
            frameData.pixels.data(),
            kCCTexture2DPixelFormat_RGBA8888,
            frameData.width,
            frameData.height,
            CCSize(frameData.width / sf, frameData.height / sf)
        );

        if (success) {
            texture->setAntiAliasTexParameters();
            gifFrame->texture = texture;
            gifFrame->delay = frameData.delayMs / 1000.0f;
            gifFrame->rect = CCRect(frameData.left, frameData.top, frameData.width, frameData.height);

            m_frames.push_back(gifFrame);
            m_frameColors.push_back({ {0,0,0}, {255,255,255} });
        } else {
            delete gifFrame;
            texture->release();
        }

        m_pendingFrames.pop_front();
        framesToProcess--;
        uploadedThisTick++;
    }

    paimon::framebudget::consume(paimon::framebudget::Stage::GifFrame,
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - uploadStart).count());

    if (m_frames.size() == 1) {
        this->setCurrentFrame(0);
    }

    // start once two valid frames are ready.
    if (m_frames.size() == 2 && m_isPlaying &&
        m_frames[0] && m_frames[0]->texture &&
        m_frames[1] && m_frames[1]->texture) {
        this->scheduleUpdate();
    }
}

bool AnimatedGIFSprite::processNextPendingFrame() {
    if (m_pendingFrames.empty()) return false;

    float sf = getContentScaleFactorSafe();
    auto frameData = std::move(m_pendingFrames.front());

    auto* gifFrame = new GIFFrame();
    auto* texture = new CCTexture2D();

    bool success = false;
    {
        success = texture->initWithData(
            frameData.pixels.data(),
            kCCTexture2DPixelFormat_RGBA8888,
            frameData.width,
            frameData.height,
            CCSize(frameData.width / sf, frameData.height / sf)
        );
    }

    if (success) {
        texture->setAntiAliasTexParameters();
        gifFrame->texture = texture;
        gifFrame->delay = frameData.delayMs / 1000.0f;
        gifFrame->rect = CCRect(frameData.left, frameData.top, frameData.width, frameData.height);

        m_frames.push_back(gifFrame);
        m_frameColors.push_back({ {0,0,0}, {255,255,255} });
    } else {
        delete gifFrame;
        texture->release();
    }

    m_pendingFrames.pop_front();

    if (success && m_frames.size() == 1) {
        this->setCurrentFrame(0);
    }

    return success;
}

std::string AnimatedGIFSprite::getCachePath(std::string const& path) {
    auto cacheDir = getDiskCacheDir();
    std::error_code ec;
    if (!std::filesystem::exists(cacheDir, ec)) {
        std::filesystem::create_directories(cacheDir, ec);
    }

    std::hash<std::string> hasher;
    auto hash = hasher(path);
    return paimon::paths::toUtf8(cacheDir / (std::to_string(hash) + ".bin"));
}

std::filesystem::path AnimatedGIFSprite::getDiskCacheDir() {
    return paimon::quality::cacheDir() / "gifs";
}

void AnimatedGIFSprite::pruneDiskCache() {
    auto cacheDir = getDiskCacheDir();
    std::error_code ec;
    if (!std::filesystem::exists(cacheDir, ec)) return;

    struct CacheEntry {
        std::filesystem::path path;
        std::filesystem::file_time_type mtime;
        size_t bytes;
    };
    std::vector<CacheEntry> entries;
    size_t totalBytes = 0;

    for (std::filesystem::directory_iterator it(cacheDir, ec), end; !ec && it != end; it.increment(ec)) {
        auto const& entry = *it;
        std::error_code fileEc;
        if (!entry.is_regular_file(fileEc) || fileEc) continue;
        if (geode::utils::string::toLower(paimon::paths::toUtf8(entry.path().extension())) != ".bin") continue;
        size_t bytes = static_cast<size_t>(entry.file_size(fileEc));
        if (fileEc) continue;
        auto mtime = std::filesystem::last_write_time(entry.path(), fileEc);
        if (fileEc) continue;
        entries.push_back({entry.path(), mtime, bytes});
        totalBytes += bytes;
    }

    auto now = std::filesystem::file_time_type::clock::now();
    for (auto const& e : entries) {
        auto age = std::chrono::duration_cast<std::chrono::hours>(now - e.mtime);
        if (age > MAX_DISK_CACHE_AGE) {
            bool removed = std::filesystem::remove(e.path, ec);
            if (!ec && removed) totalBytes = (totalBytes >= e.bytes) ? (totalBytes - e.bytes) : 0;
        }
    }

    if (totalBytes <= paimon::settings::quality::diskCacheBytes()) return;
    std::sort(entries.begin(), entries.end(), [](CacheEntry const& a, CacheEntry const& b) {
        return a.mtime < b.mtime;
    });
    for (auto const& e : entries) {
        if (totalBytes <= paimon::settings::quality::diskCacheBytes()) break;
        bool removed = std::filesystem::remove(e.path, ec);
        if (!ec && removed) totalBytes = (totalBytes >= e.bytes) ? (totalBytes - e.bytes) : 0;
    }
}

bool AnimatedGIFSprite::loadFromDiskCache(std::string const& path, DiskCacheEntry& outEntry) {
    auto cachePath = getCachePath(path);
    std::error_code existsEc;
    if (!std::filesystem::exists(cachePath, existsEc) || existsEc) return false;

    std::error_code ec;
    auto cacheTime = std::filesystem::last_write_time(cachePath, ec);
    if (ec) return false;
    auto sourceTime = std::filesystem::last_write_time(paimon::assets::pathFromUtf8(path), ec);
    if (ec) return false;

    if (sourceTime > cacheTime) return false;

    std::ifstream file(cachePath, std::ios::binary);
    if (!file) return false;

    auto read = [&](auto& value) {
        return static_cast<bool>(file.read(reinterpret_cast<char*>(&value), sizeof(value)));
    };
    uint32_t version = 0;
    if (!read(version) || version != DISK_CACHE_VERSION) return false;
    if (!read(outEntry.width) || !read(outEntry.height)) return false;
    uint32_t frameCount = 0;
    if (!read(frameCount)) return false;

    // reject corrupt cache dims before allocating.
    constexpr uint32_t kMaxFrames = 1024;
    constexpr uint32_t kMaxDim = 8192;
    constexpr uint32_t kMaxFrameBytes = 64 * 1024 * 1024;
    constexpr uint64_t kMaxDecodedBytes = 256ull * 1024 * 1024;

    if (frameCount == 0 || frameCount > kMaxFrames) return false;
    if (outEntry.width <= 0 || outEntry.width > static_cast<int>(kMaxDim)) return false;
    if (outEntry.height <= 0 || outEntry.height > static_cast<int>(kMaxDim)) return false;

    uint64_t totalBytes = 0;
    outEntry.frames.resize(frameCount);
    for (uint32_t i = 0; i < frameCount; ++i) {
        auto& frame = outEntry.frames[i];
        uint32_t dataSize = 0;
        if (!read(frame.delay) || !read(frame.width) || !read(frame.height) || !read(dataSize)) return false;

        if (!std::isfinite(frame.delay) || frame.delay < 0.f || frame.delay > 655.35f) return false;
        if (frame.width <= 0 || frame.width > static_cast<int>(kMaxDim)) return false;
        if (frame.height <= 0 || frame.height > static_cast<int>(kMaxDim)) return false;
        if (dataSize > kMaxFrameBytes) return false;
        uint64_t expected = static_cast<uint64_t>(frame.width)
            * static_cast<uint64_t>(frame.height) * 4u;
        if (static_cast<uint64_t>(dataSize) != expected) return false;
        totalBytes += expected;
        if (totalBytes > kMaxDecodedBytes) return false;

        frame.pixels.resize(dataSize);
        if (!file.read(reinterpret_cast<char*>(frame.pixels.data()), dataSize)) return false;
    }

    return true;
}

void AnimatedGIFSprite::saveToDiskCache(std::string const& path, DiskCacheEntry const& entry) {
    auto cachePath = getCachePath(path);
    std::ofstream file(cachePath, std::ios::binary);
    if (!file) return;

    uint32_t version = DISK_CACHE_VERSION;
    file.write(reinterpret_cast<char const*>(&version), sizeof(version));
    file.write(reinterpret_cast<char const*>(&entry.width), sizeof(entry.width));
    file.write(reinterpret_cast<char const*>(&entry.height), sizeof(entry.height));

    uint32_t frameCount = entry.frames.size();
    file.write(reinterpret_cast<char const*>(&frameCount), sizeof(frameCount));

    for (auto const& frame : entry.frames) {
        file.write(reinterpret_cast<char const*>(&frame.delay), sizeof(frame.delay));
        file.write(reinterpret_cast<char const*>(&frame.width), sizeof(frame.width));
        file.write(reinterpret_cast<char const*>(&frame.height), sizeof(frame.height));

        uint32_t dataSize = frame.pixels.size();
        file.write(reinterpret_cast<char const*>(&dataSize), sizeof(dataSize));
        file.write(reinterpret_cast<char const*>(frame.pixels.data()), dataSize);
    }
    file.flush();
    pruneDiskCache();
}

void AnimatedGIFSprite::workerLoop(std::shared_ptr<WorkerState> state,
                                   std::shared_ptr<std::atomic<bool>> exited) {
    struct WorkerExitGuard {
        std::shared_ptr<WorkerState> state;
        std::shared_ptr<std::atomic<bool>> exited;
        ~WorkerExitGuard() {
            if (exited) exited->store(true, std::memory_order_release);
            if (state) {
                {
                    std::lock_guard<std::mutex> lock(state->queueMutex);
                    if (state->aliveWorkers > 0) --state->aliveWorkers;
                }
                state->doneCV.notify_all();
            }
        }
    } exitGuard{state, exited};
    if (!state) return;

    geode::utils::thread::setName("PaimonGIFWorker");
    auto decode = [](uint8_t const* data, size_t size) {
        try {
            return GIFDecoder::decode(data, size);
        } catch (std::exception const& e) {
            log::warn("[AnimatedGIFSprite] GIF decode failed: {}", e.what());
            return GIFDecoder::GIFData{};
        }
    };
    while (true) {
        // no static-queue touches during shutdown.
        if (paimon::isRuntimeShuttingDown()) {
            state->workerRunning.store(false, std::memory_order_release);
            return;
        }

        GIFTask task;
        {
            std::unique_lock<std::mutex> lock(state->queueMutex);
            state->queueCV.wait_for(lock, std::chrono::milliseconds(500), [s = state.get()]{
                return !s->taskQueue.empty()
                    || !s->workerRunning.load(std::memory_order_acquire)
                    || paimon::isRuntimeShuttingDown();
            });

            if (paimon::isRuntimeShuttingDown()) {
                state->workerRunning.store(false, std::memory_order_release);
                return;
            }
            if (!state->workerRunning.load(std::memory_order_acquire) && state->taskQueue.empty()) break;
            if (state->taskQueue.empty()) continue;

            task = std::move(state->taskQueue.front());
            state->taskQueue.pop_front();
        }

        try {
            if (task.isData) {
                if (!GIFDecoder::isGIF(task.data.data(), task.data.size())) {
                    if (!s_shutdownMode.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
                        Loader::get()->queueInMainThread([cb = std::move(task.callback)]() {
                            if (s_shutdownMode.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;
                            if (cb) cb(nullptr);
                        });
                    }
                    continue;
                }

                auto gifResult = decode(task.data.data(), task.data.size());
                if (gifResult.frames.empty()) {
                    if (!s_shutdownMode.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
                        Loader::get()->queueInMainThread([cb = std::move(task.callback)]() {
                            if (s_shutdownMode.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;
                            if (cb) cb(nullptr);
                        });
                    }
                    continue;
                }

                std::deque<PendingFrame> pendingFrames;
                for (auto& frame : gifResult.frames) {
                    PendingFrame pf;
                    pf.pixels = std::move(frame.pixels);
                    pf.width = frame.width;
                    pf.height = frame.height;
                    pf.delayMs = frame.delayMs;
                    pendingFrames.push_back(std::move(pf));
                }

                Loader::get()->queueInMainThread([key = task.key,
                                                  pendingFrames = std::move(pendingFrames),
                                                  canvasW = static_cast<int>(gifResult.width),
                                                  canvasH = static_cast<int>(gifResult.height),
                                                  cb = std::move(task.callback)]() mutable {
                    if (s_shutdownMode.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
                        return;
                    }
                    if (pendingFrames.empty()) {
                        if (cb) cb(nullptr);
                        return;
                    }

                    auto ret = new AnimatedGIFSprite();
                    if (!ret) {
                        if (cb) cb(nullptr);
                        return;
                    }
                    ret->m_filename = key;
                    ret->m_canvasWidth = canvasW;
                    ret->m_canvasHeight = canvasH;
                    ret->m_pendingFrames = std::move(pendingFrames);

                    if (!ret->init()) {
                        CC_SAFE_DELETE(ret);
                        if (cb) cb(nullptr);
                        return;
                    }

                    float sf = getContentScaleFactorSafe();
                    ret->setContentSize(CCSize(ret->m_canvasWidth / sf, ret->m_canvasHeight / sf));

                    ret->processNextPendingFrame();

                    if (!ret->m_pendingFrames.empty()) {
                        ret->schedule(schedule_selector(AnimatedGIFSprite::updateTextureLoading));
                    } else {
                        ret->scheduleUpdate();
                    }
                    ret->autorelease();

                    if (cb) cb(ret);
                });

            } else {
                DiskCacheEntry cachedEntry;
                if (loadFromDiskCache(task.path, cachedEntry)) {
                    Loader::get()->queueInMainThread([path = task.path, cachedEntry = std::move(cachedEntry), cb = std::move(task.callback)]() mutable {
                        if (s_shutdownMode.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
                            return;
                        }
                        auto ret = new AnimatedGIFSprite();
                        if (ret) {
                            ret->m_filename = path;
                            ret->m_canvasWidth = cachedEntry.width;
                            ret->m_canvasHeight = cachedEntry.height;

                            if (!ret->init()) {
                                CC_SAFE_DELETE(ret);
                                if (cb) cb(nullptr);
                                return;
                            }

                            float sf = getContentScaleFactorSafe();
                            ret->setContentSize(CCSize(ret->m_canvasWidth / sf, ret->m_canvasHeight / sf));

                            // stream cached frames too; never a whole gif per callback.
                            for (auto& frame : cachedEntry.frames) {
                                PendingFrame pf;
                                pf.pixels = std::move(frame.pixels);
                                pf.width = frame.width;
                                pf.height = frame.height;
                                pf.delayMs = static_cast<int>(frame.delay * 1000.0f + 0.5f);
                                ret->m_pendingFrames.push_back(std::move(pf));
                            }

                            ret->processNextPendingFrame();

                            if (!ret->m_pendingFrames.empty()) {
                                ret->schedule(schedule_selector(AnimatedGIFSprite::updateTextureLoading));
                            } else {
                                ret->scheduleUpdate();
                            }

                            ret->autorelease();
                            if (cb) cb(ret);
                        } else {
                            if (cb) cb(nullptr);
                        }
                    });
                    continue;
                }

                auto data = readGifFile(task.path);
                if (data.empty()) {
                    if (!s_shutdownMode.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
                        Loader::get()->queueInMainThread([cb = std::move(task.callback)]() {
                            if (s_shutdownMode.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;
                            if (cb) cb(nullptr);
                        });
                    }
                    continue;
                }

                if (!GIFDecoder::isGIF(data.data(), data.size())) {
                    if (!s_shutdownMode.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
                        Loader::get()->queueInMainThread([cb = std::move(task.callback)]() {
                            if (s_shutdownMode.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;
                            if (cb) cb(nullptr);
                        });
                    }
                    continue;
                }

                auto gifResult = decode(data.data(), data.size());
                if (gifResult.frames.empty()) {
                    if (!s_shutdownMode.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
                        Loader::get()->queueInMainThread([cb = std::move(task.callback)]() {
                            if (s_shutdownMode.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;
                            if (cb) cb(nullptr);
                        });
                    }
                    continue;
                }

                DiskCacheEntry newCacheEntry;
                newCacheEntry.width = gifResult.width;
                newCacheEntry.height = gifResult.height;
                for (auto& frame : gifResult.frames) {
                    DiskCacheEntry::Frame cacheFrame;
                    cacheFrame.pixels = std::move(frame.pixels);
                    cacheFrame.delay = frame.delayMs / 1000.0f;
                    cacheFrame.width = frame.width;
                    cacheFrame.height = frame.height;
                    newCacheEntry.frames.push_back(std::move(cacheFrame));
                }
                saveToDiskCache(task.path, newCacheEntry);

                std::deque<PendingFrame> pendingFrames;
                for (auto& frame : newCacheEntry.frames) {
                    PendingFrame pf;
                    pf.pixels = std::move(frame.pixels);
                    pf.width = frame.width;
                    pf.height = frame.height;
                    pf.delayMs = static_cast<int>(frame.delay * 1000.0f + 0.5f);
                    pendingFrames.push_back(std::move(pf));
                }

                Loader::get()->queueInMainThread([path = task.path, pendingFrames = std::move(pendingFrames),
                                                  canvasW = static_cast<int>(gifResult.width),
                                                  canvasH = static_cast<int>(gifResult.height),
                                                  cb = std::move(task.callback)]() mutable {
                    if (s_shutdownMode.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
                        return;
                    }
                    if (pendingFrames.empty()) {
                        if (cb) cb(nullptr);
                        return;
                    }

                    auto ret = new AnimatedGIFSprite();
                    if (ret) {
                        ret->m_filename = path;
                        ret->m_canvasWidth = canvasW;
                        ret->m_canvasHeight = canvasH;
                        ret->m_pendingFrames = std::move(pendingFrames);

                        if (!ret->init()) {
                            CC_SAFE_DELETE(ret);
                            if (cb) cb(nullptr);
                            return;
                        }

                        float sf = getContentScaleFactorSafe();
                        ret->setContentSize(CCSize(ret->m_canvasWidth / sf, ret->m_canvasHeight / sf));

                        ret->processNextPendingFrame();

                        if (!ret->m_pendingFrames.empty()) {
                            ret->schedule(schedule_selector(AnimatedGIFSprite::updateTextureLoading));
                        } else {
                            ret->scheduleUpdate();
                        }
                        ret->autorelease();

                        if (cb) cb(ret);
                    } else {
                        if (cb) cb(nullptr);
                    }
                });
            }
            continue;
        } catch (std::exception const& error) {
            log::warn("[AnimatedGIFSprite] Worker job failed: {}", error.what());
        } catch (...) {
            log::warn("[AnimatedGIFSprite] Worker job failed with an unknown exception");
        }
        if (!paimon::isRuntimeShuttingDown() && task.callback) {
            Loader::get()->queueInMainThread([cb = std::move(task.callback)]() {
                if (!paimon::isRuntimeShuttingDown() && cb) cb(nullptr);
            });
        }
    }
}

void AnimatedGIFSprite::clearCache() {
    s_shutdownMode.store(true, std::memory_order_release);
    shutdownWorker();
    std::unique_lock<std::shared_mutex> lock(s_cacheMutex);
    for (auto& [key, data] : s_gifCache) {
        for (auto* tex : data.textures) {
            if (tex) tex->release();
        }
    }
    s_gifCache.clear();
    s_lruList.clear();
    s_lruMap.clear();
    s_pinnedGIFs.clear();
    s_currentCacheSize = 0;
    PaimonDebug::log("[AnimatedGIFSprite] Cache cleared");
}

void AnimatedGIFSprite::clearCacheForReload() {
    std::unique_lock<std::shared_mutex> lock(s_cacheMutex);
    for (auto& [key, data] : s_gifCache) {
        for (auto* tex : data.textures) {
            if (tex) tex->release();
        }
    }
    s_gifCache.clear();
    s_lruList.clear();
    s_lruMap.clear();
    s_pinnedGIFs.clear();
    s_currentCacheSize = 0;
    PaimonDebug::log("[AnimatedGIFSprite] Cache cleared for GL context reload");
}

void AnimatedGIFSprite::remove(std::string const& filename) {
    std::unique_lock<std::shared_mutex> lock(s_cacheMutex);
    auto it = s_gifCache.find(filename);
    if (it != s_gifCache.end()) {
        size_t removeSize = 0;
        for (auto* tex : it->second.textures) {
            if (tex) {
                removeSize += tex->getPixelsWide() * tex->getPixelsHigh() * 4;
                tex->release();
            }
        }
        if (s_currentCacheSize >= removeSize) s_currentCacheSize -= removeSize;
        else s_currentCacheSize = 0;
        s_gifCache.erase(it);
        auto lruIt = s_lruMap.find(filename);
        if (lruIt != s_lruMap.end()) {
            s_lruList.erase(lruIt->second);
            s_lruMap.erase(lruIt);
        }
        PaimonDebug::log("[AnimatedGIFSprite] Removed from cache: {}", filename);
    }
}

bool AnimatedGIFSprite::isCached(std::string const& filename) {
    std::shared_lock<std::shared_mutex> lock(s_cacheMutex);
    return s_gifCache.find(filename) != s_gifCache.end();
}

AnimatedGIFSprite::~AnimatedGIFSprite() {
    PaimonDebug::log("[AnimatedGIFSprite] Destroying sprite for file: {}", m_filename);
    this->unscheduleUpdate();
    this->setTexture(nullptr);

    for (auto* frame : m_frames) {
        if (frame) {
            if (frame->texture) {
                frame->texture->release();
                frame->texture = nullptr;
            }
            delete frame;
        }
    }
    m_frames.clear();
}

bool AnimatedGIFSprite::initFromCache(std::string const& cacheKey) {
    m_filename = cacheKey;

    SharedGIFData cachedData;
    {
        // shared read lock; retain while the cache entry is guaranteed alive
        // so a concurrent eviction cannot release the textures first.
        std::shared_lock<std::shared_mutex> rlock(s_cacheMutex);
        auto it = s_gifCache.find(cacheKey);
        if (it == s_gifCache.end()) {
            return false;
        }
        cachedData = it->second;
        for (auto* texture : cachedData.textures) {
            if (texture) texture->retain();
        }
    }

    {
        std::unique_lock<std::shared_mutex> wlock(s_cacheMutex);
        if (s_gifCache.find(cacheKey) != s_gifCache.end() && !s_pinnedGIFs.contains(cacheKey)) {
            auto lruIt = s_lruMap.find(cacheKey);
            if (lruIt != s_lruMap.end()) {
                s_lruList.erase(lruIt->second);
            }
            s_lruList.push_back(cacheKey);
            s_lruMap[cacheKey] = std::prev(s_lruList.end());
        }
    }
    m_canvasWidth = cachedData.width;
    m_canvasHeight = cachedData.height;

    PaimonDebug::log("[AnimatedGIFSprite] Cache hit for: {}, size: {}x{}, frames: {}",
        cacheKey, m_canvasWidth, m_canvasHeight, cachedData.textures.size());

    for (size_t i = 0; i < cachedData.textures.size(); ++i) {
        auto* gifFrame = new GIFFrame();
        gifFrame->texture = cachedData.textures[i];
        if (!gifFrame->texture) {
            delete gifFrame;
            continue;
        }
        gifFrame->delay = (i < cachedData.delays.size()) ? cachedData.delays[i] : 0.1f;
        gifFrame->rect = (i < cachedData.frameRects.size()) ? cachedData.frameRects[i] : CCRect(0, 0, m_canvasWidth, m_canvasHeight);
        m_frames.push_back(gifFrame);

        m_frameColors.push_back({ {0,0,0}, {255,255,255} });
    }

    if (m_frames.empty()) {
        log::error("[AnimatedGIFSprite] Cached frames empty for: {}", cacheKey);
        return false;
    }

    if (!CCSprite::init()) {
        log::error("[AnimatedGIFSprite] CCSprite::init failed");
        return false;
    }

    float sf = getContentScaleFactorSafe();
    this->setContentSize(CCSize(m_canvasWidth / sf, m_canvasHeight / sf));
    this->setCurrentFrame(0);
    this->scheduleUpdate();

    return true;
}

AnimatedGIFSprite* AnimatedGIFSprite::createFromCache(std::string const& key) {
    auto ret = new (std::nothrow) AnimatedGIFSprite();
    if (ret && ret->initFromCache(key)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void AnimatedGIFSprite::createAsync(std::vector<uint8_t> const& data, std::string const& key, AsyncCallback callback) {
    if (data.empty()) {
        if (callback) callback(nullptr);
        return;
    }

    if (isCached(key)) {
        auto ret = createFromCache(key);
        if (callback) callback(ret);
        return;
    }

    if (!initWorker()) {
        if (callback && !paimon::isRuntimeShuttingDown()) callback(nullptr);
        return;
    }

    auto state = workerState();
    bool stopped = false;
    {
        std::lock_guard<std::mutex> lock(state->queueMutex);
        if (!state->workerRunning.load(std::memory_order_acquire)) {
            stopped = true;
        } else if (paimon::isRuntimeShuttingDown()) {
            return;
        } else {
            GIFTask task;
            task.data = data;
            task.key = key;
            task.callback = std::move(callback);
            task.isData = true;
            state->taskQueue.push_back(std::move(task));
        }
    }
    if (stopped) {
        if (callback && !paimon::isRuntimeShuttingDown()) callback(nullptr);
        return;
    }
    state->queueCV.notify_one();
}



void AnimatedGIFSprite::createAsync(std::string const& path, AsyncCallback callback) {
    if (!paimon::assets::exists(path)) {
        if (callback) callback(nullptr);
        return;
    }

    if (isCached(path)) {
        auto ret = createFromCache(path);
        if (callback) callback(ret);
        return;
    }

    if (!initWorker()) {
        if (callback && !paimon::isRuntimeShuttingDown()) callback(nullptr);
        return;
    }

    auto state = workerState();
    bool stopped = false;
    {
        std::lock_guard<std::mutex> lock(state->queueMutex);
        if (!state->workerRunning.load(std::memory_order_acquire)) {
            stopped = true;
        } else if (paimon::isRuntimeShuttingDown()) {
            return;
        } else {
            GIFTask task;
            task.path = path;
            task.callback = std::move(callback);
            task.isData = false;
            state->taskQueue.push_back(std::move(task));
        }
    }
    if (stopped) {
        if (callback && !paimon::isRuntimeShuttingDown()) callback(nullptr);
        return;
    }
    state->queueCV.notify_one();
}

void AnimatedGIFSprite::update(float dt) {
    CCSprite::update(dt);
    updateAnimation(dt);
}

void AnimatedGIFSprite::updateAnimation(float dt) {
    if (!m_isPlaying || m_frames.empty()) {
        if (!m_isPlaying && m_pendingFrames.empty()) {
            this->unscheduleUpdate();
        }
        return;
    }

    m_frameTimer += dt;

    // carry leftover time across delays, incl. lag spikes.
    bool frameChanged = false;
    int maxIterations = static_cast<int>(m_frames.size()) + 1;

    while (maxIterations-- > 0) {
        float currentDelay = 0.1f;
        if (m_currentFrame < m_frames.size() && m_frames[m_currentFrame]) {
            currentDelay = m_frames[m_currentFrame]->delay;
        }
        if (currentDelay <= 0.0f) {
            currentDelay = 0.1f;
        }

        if (m_frameTimer < currentDelay) {
            break;
        }

        m_frameTimer -= currentDelay;

        m_currentFrame++;

        if (m_currentFrame >= m_frames.size()) {
            if (m_loop) {
                m_currentFrame = 0;
            } else {
                m_currentFrame = m_frames.size() - 1;
                m_isPlaying = false;
                m_frameTimer = 0.0f;
                frameChanged = true;
                break;
            }
        }
        frameChanged = true;
    }

    if (frameChanged) {
        setCurrentFrame(m_currentFrame);
    }
}

void AnimatedGIFSprite::setCurrentFrame(unsigned int frame) {
    if (frame >= m_frames.size()) {
        log::warn("[AnimatedGIFSprite] Invalid frame index: {}", frame);
        return;
    }

    m_currentFrame = frame;
    m_frameTimer = 0.0f;

    if (m_frames[m_currentFrame] && m_frames[m_currentFrame]->texture) {
        auto* gifFrame = m_frames[m_currentFrame];

        float sf = getContentScaleFactorSafe();

        float left = gifFrame->rect.origin.x;
        float top = gifFrame->rect.origin.y;
        float w = gifFrame->rect.size.width;
        float h = gifFrame->rect.size.height;

        float centerX = left + w / 2.0f;
        float centerY = (m_canvasHeight - top) - h / 2.0f;

        float canvasCenterX = m_canvasWidth / 2.0f;
        float canvasCenterY = m_canvasHeight / 2.0f;

        CCPoint offset((centerX - canvasCenterX) / sf, (centerY - canvasCenterY) / sf);

        auto texPx = gifFrame->texture->getContentSizeInPixels();
        bool isPlaceholder = (texPx.width < w || texPx.height < h);

        CCRect rectToUse = CCRect(0, 0, w, h);
        CCPoint offsetToUse = offset;

        if (isPlaceholder) {
            rectToUse = CCRect(0, 0, texPx.width, texPx.height);
            offsetToUse = CCPoint(0, 0);
        }

        auto spriteFrame = CCSpriteFrame::createWithTexture(
            gifFrame->texture,
            rectToUse,
            false,
            offsetToUse,
            CCSize(m_canvasWidth / sf, m_canvasHeight / sf)
        );

        this->setDisplayFrame(spriteFrame);
    }
}

void AnimatedGIFSprite::draw() {
    auto* prog = getShaderProgram();
    if (prog) {
        prog->use();
        prog->setUniformsForBuiltins();

        if (prog != m_cachedShaderProgram) {
            m_cachedShaderProgram = prog;
            m_locIntensity = prog->getUniformLocationForName("u_intensity");
            m_locTime = prog->getUniformLocationForName("u_time");
            m_locBrightness = prog->getUniformLocationForName("u_brightness");
            m_locTexSize = prog->getUniformLocationForName("u_texSize");
            m_locScreenSize = prog->getUniformLocationForName("u_screenSize");
        }

        if (m_locIntensity != -1) {
            prog->setUniformLocationWith1f(m_locIntensity, m_intensity);
        }

        if (m_locTime != -1) {
            prog->setUniformLocationWith1f(m_locTime, m_time);
        }

        if (m_locBrightness != -1) {
            prog->setUniformLocationWith1f(m_locBrightness, m_brightness);
        }

        if (m_locTexSize != -1) {
            if (getTexture()) {
                m_texSize = getTexture()->getContentSizeInPixels();
            }
            float w = m_texSize.width > 0 ? m_texSize.width : 1.0f;
            float h = m_texSize.height > 0 ? m_texSize.height : 1.0f;
            prog->setUniformLocationWith2f(m_locTexSize, w, h);
        }

        if (m_locScreenSize != -1 && m_screenSize.width > 0.0f && m_screenSize.height > 0.0f) {
            prog->setUniformLocationWith2f(m_locScreenSize, m_screenSize.width, m_screenSize.height);
        }
    }

    if (paimon::drawSoftEdgeFade(this, m_softEdgeFade)) return;

    CCSprite::draw();
}
