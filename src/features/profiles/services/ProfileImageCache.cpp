#include "../../../utils/FilesystemPath.hpp"

#include "ProfileImageCache.hpp"
#include "ProfileImageService.hpp"

#include <Geode/Geode.hpp>
#include <atomic>
#include <filesystem>
#include <list>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "../../../utils/FormatDetect.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/BoundedFileRead.hpp"
#include "../../../utils/AtomicFileWrite.hpp"

using namespace geode::prelude;

static std::mutex& s_profileImgMutex = *new std::mutex();
static std::unordered_map<int, geode::Ref<CCTexture2D>>& s_profileImgCache =
    *new std::unordered_map<int, geode::Ref<CCTexture2D>>();
static std::list<int>& s_profileImgLru = *new std::list<int>();
static std::unordered_map<int, std::list<int>::iterator>& s_profileImgLruMap =
    *new std::unordered_map<int, std::list<int>::iterator>();
static constexpr size_t MAX_PROFILEIMG_CACHE_SIZE = 64;
static constexpr size_t MAX_PROFILEIMG_CACHE_BYTES = 64ull * 1024 * 1024;
static constexpr std::streamoff MAX_PROFILEIMG_FILE_BYTES = 64ll * 1024 * 1024;
static size_t s_profileImgCacheBytes = 0;
static std::atomic<bool> s_profileImgShutdown{false};

static size_t estimateTextureBytes(CCTexture2D* tex) {
    if (!tex) return 0;
    return static_cast<size_t>(tex->getPixelsWide()) * static_cast<size_t>(tex->getPixelsHigh()) * 4;
}

static void touchProfileImgCache(int accountID) {
    auto it = s_profileImgLruMap.find(accountID);
    if (it != s_profileImgLruMap.end()) {
        s_profileImgLru.erase(it->second);
    }
    s_profileImgLru.push_back(accountID);
    s_profileImgLruMap[accountID] = std::prev(s_profileImgLru.end());
}

void cacheProfileImgTexture(int accountID, CCTexture2D* texture) {
    if (!texture) return;
    if (s_profileImgShutdown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(s_profileImgMutex);
    if (s_profileImgShutdown.load(std::memory_order_acquire)) return;

    size_t incomingBytes = estimateTextureBytes(texture);

    auto oldIt = s_profileImgCache.find(accountID);
    if (oldIt != s_profileImgCache.end()) {
        size_t oldBytes = estimateTextureBytes(oldIt->second);
        if (s_profileImgCacheBytes >= oldBytes) s_profileImgCacheBytes -= oldBytes;
    }

    s_profileImgCache[accountID] = texture;
    s_profileImgCacheBytes += incomingBytes;
    touchProfileImgCache(accountID);

    while ((s_profileImgCache.size() > MAX_PROFILEIMG_CACHE_SIZE ||
            s_profileImgCacheBytes > MAX_PROFILEIMG_CACHE_BYTES) &&
           !s_profileImgLru.empty()) {
        int removeID = s_profileImgLru.front();
        s_profileImgLru.pop_front();
        s_profileImgLruMap.erase(removeID);
        auto removeIt = s_profileImgCache.find(removeID);
        if (removeIt != s_profileImgCache.end()) {
            size_t removedBytes = estimateTextureBytes(removeIt->second);
            if (s_profileImgCacheBytes >= removedBytes) s_profileImgCacheBytes -= removedBytes;
            s_profileImgCache.erase(removeIt);
        }
    }
}

void shutdownProfileImgCache() {
    s_profileImgShutdown.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(s_profileImgMutex);
    s_profileImgCache.clear();
    s_profileImgCacheBytes = 0;
    s_profileImgLru.clear();
    s_profileImgLruMap.clear();
}

CCTexture2D* getProfileImgCachedTexture(int accountID) {
    if (s_profileImgShutdown.load(std::memory_order_acquire)) return nullptr;
    std::lock_guard<std::mutex> lock(s_profileImgMutex);
    auto it = s_profileImgCache.find(accountID);
    if (it != s_profileImgCache.end()) {
        touchProfileImgCache(accountID);
        return it->second;
    }
    return nullptr;
}

std::filesystem::path getProfileImgCacheDir() {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "profileimg_cache";
}

std::mutex& profileImgDiskMutex() {
    static std::mutex mutex;
    return mutex;
}

void invalidateProfileImgDiskCache(int accountID) {
    std::lock_guard lock(profileImgDiskMutex());
    std::error_code ec;
    std::filesystem::remove(getProfileImgCachePath(accountID), ec);
}

std::filesystem::path getProfileImgCachePath(int accountID) {
    return getProfileImgCacheDir() / fmt::format("{}.dat", accountID);
}

std::string getProfileImgGifCacheKey(int accountID) {
    auto key = ProfileImageService::get().getProfileImgGifKey(accountID);
    if (!key.empty()) {
        return key;
    }
    return fmt::format("profileimg_gif_{}", accountID);
}

void clearProfileImgCache() {
    {
        std::lock_guard<std::mutex> lock(s_profileImgMutex);
        s_profileImgCache.clear();
        s_profileImgCacheBytes = 0;
        s_profileImgLru.clear();
        s_profileImgLruMap.clear();
    }
    std::lock_guard diskLock(profileImgDiskMutex());
    std::error_code ec;
    auto dir = getProfileImgCacheDir();
    if (std::filesystem::exists(dir, ec)) {
        std::filesystem::remove_all(dir, ec);
    }
}

void invalidateProfileImgCache(int accountID) {
    if (s_profileImgShutdown.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(s_profileImgMutex);
    
    auto it = s_profileImgCache.find(accountID);
    if (it != s_profileImgCache.end()) {
        size_t removedBytes = estimateTextureBytes(it->second);
        if (s_profileImgCacheBytes >= removedBytes) {
            s_profileImgCacheBytes -= removedBytes;
        }
        s_profileImgCache.erase(it);
        
        auto lruIt = s_profileImgLruMap.find(accountID);
        if (lruIt != s_profileImgLruMap.end()) {
            s_profileImgLru.erase(lruIt->second);
            s_profileImgLruMap.erase(lruIt);
        }
        
        log::info("[ProfileImageCache] Invalidated RAM cache for accountID={}", accountID);
    }
}

CCTexture2D* decodeProfileImgBytes(uint8_t const* data, size_t size) {
    if (!data || size == 0) return nullptr;

    if (paimon::format::isGif(data, size)) {
        return nullptr;
    }

    if (paimon::format::isMp4(data, size)) return nullptr;

    int w = 0, h = 0;
    auto pixels = ImageLoadHelper::decodeRGBAFromMemory(data, size, w, h);
    if (!pixels || w <= 0 || h <= 0) {
        return nullptr;
    }

#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    constexpr int kMaxDim = 768;
#else
    constexpr int kMaxDim = 1024;
#endif
    ImageLoadHelper::LoadedImage loaded;
    if (w > kMaxDim || h > kMaxDim) {
        auto smaller = ImageLoadHelper::downsampleForCache(pixels.get(), w, h, kMaxDim);
        if (smaller.pixels.empty() || smaller.width <= 0 || smaller.height <= 0) {
            return nullptr;
        }
        loaded = ImageLoadHelper::createFromRGBA(smaller.pixels.data(), smaller.width, smaller.height, false);
    } else {
        loaded = ImageLoadHelper::createFromRGBA(pixels.get(), w, h, false);
    }
    if (!loaded.success || !loaded.texture) {
        return nullptr;
    }
    loaded.texture->autorelease();
    return loaded.texture;
}

CCTexture2D* loadProfileImgFromDisk(int accountID) {
    if (s_profileImgShutdown.load(std::memory_order_acquire)) return nullptr;
    std::vector<uint8_t> data;
    {
        std::lock_guard lock(profileImgDiskMutex());
        data = paimon::file::readBytes(getProfileImgCachePath(accountID), MAX_PROFILEIMG_FILE_BYTES);
    }
    return decodeProfileImgBytes(data.data(), data.size());
}

void saveProfileImgToDisk(int accountID, std::vector<uint8_t> const& data) {
    if (accountID <= 0 || data.empty() || data.size() > static_cast<size_t>(MAX_PROFILEIMG_FILE_BYTES)) return;
    std::lock_guard lock(profileImgDiskMutex());
    if (s_profileImgShutdown.load(std::memory_order_acquire)) return;
    (void)paimon::file::writeAtomically(getProfileImgCachePath(accountID), data);
}
