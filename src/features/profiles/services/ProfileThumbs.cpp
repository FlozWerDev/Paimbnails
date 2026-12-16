#include "../../../utils/FilesystemPath.hpp"
#include "ProfileThumbs.hpp"
#include "../../../managers/ThumbnailAPI.hpp"
#include "../../../core/Settings.hpp"
#include "../../../utils/AnimatedGIFSprite.hpp"
#include "../../../core/QualityConfig.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../../utils/HttpClient.hpp"
#include "ProfileImageService.hpp"
#include <Geode/utils/file.hpp>
#include <Geode/utils/string.hpp>
#include <filesystem>
#include <Geode/loader/Mod.hpp>
#include <algorithm>
#include <deque>

#include "../../../utils/Shaders.hpp"
#include "../../../utils/GLSLLoader.hpp"
#include "../../../blur/BlurSystem.hpp"

using namespace geode::prelude;
using namespace cocos2d;
using namespace Shaders;




namespace {
    using ProfileThumbCallback = geode::CopyableFunction<void(bool, cocos2d::CCTexture2D*)>;

    bool profileThumbsShouldAbort() {
        return ProfileThumbs::s_shutdownMode.load(std::memory_order_acquire);
    }

    void dispatchProfileThumbCallbacks(std::vector<ProfileThumbCallback> callbacks,
                                       bool success,
                                       cocos2d::CCTexture2D* texture) {
        if (callbacks.empty() || profileThumbsShouldAbort()) return;
        Ref<CCTexture2D> texRef = texture;
        Loader::get()->queueInMainThread([callbacks = std::move(callbacks), success, texRef]() mutable {
            if (profileThumbsShouldAbort()) return;
            for (auto& cb : callbacks) {
                if (cb) cb(success, texRef);
            }
        });
    }

    std::mutex& getProfileThumbsPruneMutex() {
        static std::mutex mutex;
        return mutex;
    }

    std::filesystem::path getProfileThumbsDir() {
        return paimon::quality::cacheDir() / "profiles";
    }

    size_t getProfileThumbsMaxBytes() {
        return std::clamp<size_t>(
            paimon::settings::quality::diskCacheBytes() / 2,
            128ull * 1024ull * 1024ull,
            512ull * 1024ull * 1024ull
        );
    }

    void pruneProfileThumbsDiskCache() {
        std::lock_guard<std::mutex> lock(getProfileThumbsPruneMutex());

        auto dir = getProfileThumbsDir();
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec)) {
            return;
        }

        struct CacheEntry {
            std::filesystem::path path;
            std::filesystem::file_time_type mtime;
            uintmax_t size = 0;
        };

        std::vector<CacheEntry> entries;
        uintmax_t totalBytes = 0;
        auto now = std::filesystem::file_time_type::clock::now();
        auto maxAge = std::chrono::hours(24 * 14);

        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            auto const& entry = *it;
            std::error_code fileEc;
            if (!entry.is_regular_file(fileEc) || fileEc) continue;

            std::error_code sizeEc;
            auto fileSize = entry.file_size(sizeEc);
            if (sizeEc) continue;

            std::error_code timeEc;
            auto mtime = entry.last_write_time(timeEc);
            if (timeEc) continue;

            if (now - mtime > maxAge) {
                std::filesystem::remove(entry.path(), timeEc);
                continue;
            }

            totalBytes += fileSize;
            entries.push_back({entry.path(), mtime, fileSize});
        }

        auto maxBytes = getProfileThumbsMaxBytes();
        if (totalBytes <= maxBytes) {
            return;
        }

        std::sort(entries.begin(), entries.end(), [](CacheEntry const& lhs, CacheEntry const& rhs) {
            return lhs.mtime < rhs.mtime;
        });

        for (auto const& entry : entries) {
            if (totalBytes <= maxBytes) {
                break;
            }

            std::error_code rmEc;
            std::filesystem::remove(entry.path, rmEc);
            if (!rmEc) {
                totalBytes = (entry.size > totalBytes) ? 0 : (totalBytes - entry.size);
            }
        }
    }
}

ProfileThumbs& ProfileThumbs::get() {
    // Heap-leaked so cached Ref<CCTexture2D> never runs in atexit after OpenGL teardown.
    static auto* inst = new ProfileThumbs();
    static bool initialized = false;
    if (!initialized) {
        initialized = true;
        pruneProfileThumbsDiskCache();
    }
    return *inst;
}

std::string ProfileThumbs::makePath(int accountID) const {
    auto dir = getProfileThumbsDir();
    (void)geode::utils::file::createDirectoryAll(paimon::paths::toSdkPath(dir));
    return paimon::paths::toUtf8(dir / fmt::format("{}.webp", accountID));
}

static std::string makeLegacyPath(int accountID) {
    auto dir = getProfileThumbsDir();
    return paimon::paths::toUtf8(dir / fmt::format("{}.rgb", accountID));
}

void ProfileThumbs::deleteProfile(int accountID) {
    clearCache(accountID);
    std::error_code ec;
    auto path = makePath(accountID);
    if (std::filesystem::exists(path, ec)) {
        std::filesystem::remove(path, ec);
        log::debug("[ProfileThumbs] Deleted profile WebP for account {}", accountID);
    }
    auto legacy = makeLegacyPath(accountID);
    if (std::filesystem::exists(legacy, ec)) {
        std::filesystem::remove(legacy, ec);
        log::debug("[ProfileThumbs] Deleted legacy .rgb for account {}", accountID);
    }
}
void ProfileThumbs::noteInsertLocked() {
    m_insertsSinceCleanup++;
    if (m_insertsSinceCleanup >= CLEANUP_INTERVAL) {
        clearOldCache();
        m_insertsSinceCleanup = 0;
    }
}

void ProfileThumbs::storeEntryLocked(int accountID, ProfileCacheEntry entry) {
    auto entryBytes = [](ProfileCacheEntry const& e) -> size_t {
        auto* tex = e.texture.data();
        if (!tex || tex->getPixelsWide() <= 0 || tex->getPixelsHigh() <= 0) return 0;
        return static_cast<size_t>(tex->getPixelsWide()) * static_cast<size_t>(tex->getPixelsHigh()) * 4;
    };
    if (auto it = m_profileCache.find(accountID); it != m_profileCache.end()) {
        entry.config = it->second.config;
        m_cacheBytes -= std::min(m_cacheBytes, entryBytes(it->second));
    }
    m_cacheBytes += entryBytes(entry);
    m_profileCache[accountID] = std::move(entry);
    touchCacheEntry(accountID);
}

void ProfileThumbs::cacheProfile(int accountID, CCTexture2D* texture,
                                 ccColor3B colorA, ccColor3B colorB, float widthFactor) {
    if (!texture) return;

    std::lock_guard<std::mutex> lock(m_cacheMutex);
    noteInsertLocked();

    log::debug("[ProfileThumbs] Caching profile for account {} with colors RGB({},{},{}) -> RGB({},{},{}), width: {}",
               accountID, colorA.r, colorA.g, colorA.b, colorB.r, colorB.g, colorB.b, widthFactor);

    ProfileCacheEntry entry(texture, colorA, colorB, widthFactor);
    if (auto it = m_profileCache.find(accountID); it != m_profileCache.end() && !it->second.gifKey.empty()) {
        entry.gifKey = it->second.gifKey;
        log::debug("[ProfileThumbs] Preserved existing gifKey: {} for account {}", entry.gifKey, accountID);
    }

    storeEntryLocked(accountID, std::move(entry));
}

void ProfileThumbs::cacheProfileGIF(int accountID, std::string const& gifKey,
                                    cocos2d::ccColor3B colorA, cocos2d::ccColor3B colorB, float widthFactor) {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    noteInsertLocked();

    log::debug("[ProfileThumbs] Caching GIF profile for account {} with key {}", accountID, gifKey);

    if (auto it = m_profileCache.find(accountID);
        it != m_profileCache.end() && !it->second.gifKey.empty() && it->second.gifKey != gifKey) {
        AnimatedGIFSprite::unpinGIF(it->second.gifKey);
    }

    AnimatedGIFSprite::pinGIF(gifKey);
    storeEntryLocked(accountID, ProfileCacheEntry(gifKey, colorA, colorB, widthFactor));
}

void ProfileThumbs::cacheProfileConfig(int accountID, ProfileConfig const& config) {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    auto it = m_profileCache.find(accountID);
    if (it != m_profileCache.end()) {
        it->second.config = config;
    } else {
        ProfileCacheEntry entry;
        entry.config = config;
        m_profileCache[accountID] = std::move(entry);
    }
    touchCacheEntry(accountID);
}

ProfileConfig ProfileThumbs::getProfileConfig(int accountID) {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    auto it = m_profileCache.find(accountID);
    if (it != m_profileCache.end()) {
        ProfileConfig config = it->second.config;
        if (!it->second.gifKey.empty()) {
            config.gifKey = it->second.gifKey;
        }
        return config;
    }
    return ProfileConfig();
}

std::optional<ProfileCacheEntry> ProfileThumbs::getCachedProfile(int accountID) {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    auto it = m_profileCache.find(accountID);
    if (it == m_profileCache.end()) {
        return std::nullopt;
    }

    auto now = std::chrono::steady_clock::now();
    if (now - it->second.timestamp > CACHE_DURATION) {
        log::debug("[ProfileThumbs] Cache expired for account {}", accountID);
        auto lruIt = m_lruMap.find(accountID);
        if (lruIt != m_lruMap.end()) {
            m_lruOrder.erase(lruIt->second);
            m_lruMap.erase(lruIt);
        }
        if (!it->second.gifKey.empty()) {
            AnimatedGIFSprite::unpinGIF(it->second.gifKey);
        }
        if (it->second.texture) {
            auto* tex = it->second.texture.data();
            size_t bytes = (tex && tex->getPixelsWide() > 0 && tex->getPixelsHigh() > 0)
                ? static_cast<size_t>(tex->getPixelsWide()) * static_cast<size_t>(tex->getPixelsHigh()) * 4 : 0;
            m_cacheBytes -= std::min(m_cacheBytes, bytes);
        }
        m_profileCache.erase(it);
        return std::nullopt;
    }

    touchCacheEntry(accountID);

    log::debug("[ProfileThumbs] Cache found for account {}", accountID);
    return it->second;
}

void ProfileThumbs::clearCache(int accountID) {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    auto it = m_profileCache.find(accountID);
    if (it != m_profileCache.end()) {
        log::debug("[ProfileThumbs] Clearing cache for account {}", accountID);
        if (!it->second.gifKey.empty()) {
            AnimatedGIFSprite::unpinGIF(it->second.gifKey);
        }
        if (it->second.texture) {
            auto* tex = it->second.texture.data();
            size_t bytes = (tex && tex->getPixelsWide() > 0 && tex->getPixelsHigh() > 0)
                ? static_cast<size_t>(tex->getPixelsWide()) * static_cast<size_t>(tex->getPixelsHigh()) * 4 : 0;
            m_cacheBytes -= std::min(m_cacheBytes, bytes);
        }
        m_profileCache.erase(it);
        auto lruIt = m_lruMap.find(accountID);
        if (lruIt != m_lruMap.end()) {
            m_lruOrder.erase(lruIt->second);
            m_lruMap.erase(lruIt);
        }
    }
    removeFromNoProfileCache(accountID);
}

void ProfileThumbs::touchCacheEntry(int accountID) {
    auto lruIt = m_lruMap.find(accountID);
    if (lruIt != m_lruMap.end()) {
        m_lruOrder.erase(lruIt->second);
    }
    m_lruOrder.push_back(accountID);
    m_lruMap[accountID] = std::prev(m_lruOrder.end());

    while (!m_lruOrder.empty() &&
           (m_profileCache.size() > MAX_PROFILE_CACHE_SIZE || m_cacheBytes > MAX_PROFILE_CACHE_BYTES)) {
        int removeID = m_lruOrder.front();
        m_lruOrder.pop_front();
        m_lruMap.erase(removeID);
        auto evictIt = m_profileCache.find(removeID);
        if (evictIt != m_profileCache.end()) {
            if (!evictIt->second.gifKey.empty()) {
                AnimatedGIFSprite::unpinGIF(evictIt->second.gifKey);
            }
            if (evictIt->second.texture) {
                auto* tex = evictIt->second.texture.data();
                size_t bytes = (tex && tex->getPixelsWide() > 0 && tex->getPixelsHigh() > 0)
                    ? static_cast<size_t>(tex->getPixelsWide()) * static_cast<size_t>(tex->getPixelsHigh()) * 4 : 0;
                m_cacheBytes -= std::min(m_cacheBytes, bytes);
            }
            m_profileCache.erase(evictIt);
        }
    }
}

void ProfileThumbs::clearOldCache() {
    auto now = std::chrono::steady_clock::now();
    
    for (auto it = m_profileCache.begin(); it != m_profileCache.end();) {
        if (now - it->second.timestamp > CACHE_DURATION) {
            log::debug("[ProfileThumbs] Removing old cache for account {}", it->first);
            if (!it->second.gifKey.empty()) {
                AnimatedGIFSprite::unpinGIF(it->second.gifKey);
            }
            auto lruIt = m_lruMap.find(it->first);
            if (lruIt != m_lruMap.end()) {
                m_lruOrder.erase(lruIt->second);
                m_lruMap.erase(lruIt);
            }
            if (it->second.texture) {
                auto* tex = it->second.texture.data();
                size_t bytes = (tex && tex->getPixelsWide() > 0 && tex->getPixelsHigh() > 0)
                    ? static_cast<size_t>(tex->getPixelsWide()) * static_cast<size_t>(tex->getPixelsHigh()) * 4 : 0;
                m_cacheBytes -= std::min(m_cacheBytes, bytes);
            }
            it = m_profileCache.erase(it);
        } else {
            ++it;
        }
    }
}

void ProfileThumbs::clearAllCache() {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    log::info("[ProfileThumbs] Clearing all profile cache ({} entries)", m_profileCache.size());
    for (auto const& [id, entry] : m_profileCache) {
        if (!entry.gifKey.empty()) {
            AnimatedGIFSprite::unpinGIF(entry.gifKey);
        }
    }
    m_profileCache.clear();
    m_lruOrder.clear();
    m_lruMap.clear();
    m_cacheBytes = 0;
    m_noProfileCache.clear();
}

void ProfileThumbs::markNoProfile(int accountID) {
    if (accountID <= 0) return;
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    auto now = std::chrono::steady_clock::now();
    std::erase_if(m_noProfileCache, [&](auto const& entry) { return now - entry.second >= NO_PROFILE_CACHE_DURATION; });
    m_noProfileCache[accountID] = now;
    if (m_noProfileCache.size() > MAX_NO_PROFILE_CACHE_SIZE) {
        auto oldest = std::min_element(m_noProfileCache.begin(), m_noProfileCache.end(), [](auto const& a, auto const& b) {
            return a.second < b.second;
        });
        m_noProfileCache.erase(oldest);
    }
}

void ProfileThumbs::removeFromNoProfileCache(int accountID) {
    m_noProfileCache.erase(accountID);
}

bool ProfileThumbs::isNoProfile(int accountID) const {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    auto found = m_noProfileCache.find(accountID);
    return found != m_noProfileCache.end() &&
        std::chrono::steady_clock::now() - found->second < NO_PROFILE_CACHE_DURATION;
}

void ProfileThumbs::clearNoProfileCache() {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    m_noProfileCache.clear();
}

void ProfileThumbs::clearPendingDownloads() {
    m_pendingGeneration.fetch_add(1, std::memory_order_acq_rel);
    m_pendingCallbacks.clear();
    m_downloadQueue.clear();
    m_binaryQueue.clear();
    m_batchConfigs.clear();
    m_batchInFlight = false;
    m_queueFlushScheduled = false;
    m_usernameMap.clear();
    m_visibilityMap.clear();
    m_activeDownloads = 0;
}

namespace {

// clip an already cover-scaled backdrop sprite to the node rect; also adds
// the darkness overlay to the container when requested.
CCNode* makeClippedBackdrop(CCNode* bgSprite, CCSize const& cs, CCNode* container, float darkness) {
    if (!bgSprite || !container || cs.width <= 0.f || cs.height <= 0.f) return nullptr;
    auto stencil = PaimonDrawNode::create();
    if (!stencil) return nullptr;
    CCPoint rect[4];
    rect[0] = ccp(0, 0);
    rect[1] = ccp(cs.width, 0);
    rect[2] = ccp(cs.width, cs.height);
    rect[3] = ccp(0, cs.height);
    ccColor4F white = {1, 1, 1, 1};
    stencil->drawPolygon(rect, 4, white, 0, white);

    auto clipper = CCClippingNode::create(stencil);
    if (!clipper) return nullptr;
    clipper->setContentSize(cs);
    clipper->setPosition({0, 0});
    clipper->setZOrder(-10);
    clipper->addChild(bgSprite);

    if (darkness > 0.0f) {
        if (auto overlay = CCLayerColor::create({0, 0, 0, static_cast<GLubyte>(std::clamp(darkness, 0.f, 1.f) * 255.f)})) {
            overlay->setContentSize(cs);
            overlay->setPosition({0, 0});
            overlay->setZOrder(-5);
            container->addChild(overlay);
        }
    }
    return clipper;
}

} // namespace

CCNode* ProfileThumbs::createProfileNode(CCTexture2D* texture, ProfileConfig const& config, CCSize cs, bool onlyBackground) {
    AnimatedGIFSprite* gifSprite = nullptr;
    if (!config.gifKey.empty()) {
        if (AnimatedGIFSprite::isCached(config.gifKey)) {
            gifSprite = AnimatedGIFSprite::createFromCache(config.gifKey);
        }
    }

    if (!texture && !gifSprite) return nullptr;

    auto container = CCNode::create();
    container->setContentSize(cs);

    CCNode* bg = nullptr;

    std::string bgType = config.backgroundType;

    if (bgType == "icon-gradient") {
        bgType = "gradient";
    } else if ((onlyBackground || bgType == "gradient") && (texture || !config.gifKey.empty())) {
        bgType = "thumbnail";
    }

    if (bgType == "thumbnail") {
        if (gifSprite) {
            auto bgSprite = AnimatedGIFSprite::createFromCache(config.gifKey);
            if (bgSprite && gifSprite->getContentSize().width > 0.f && gifSprite->getContentSize().height > 0.f) {
                CCSize targetSize = cs;
                targetSize.width = std::max(targetSize.width, 512.f);
                targetSize.height = std::max(targetSize.height, 256.f);

                float scaleX = targetSize.width / gifSprite->getContentSize().width;
                float scaleY = targetSize.height / gifSprite->getContentSize().height;
                float scale = std::max(scaleX, scaleY);

                bgSprite->setScale(scale);

                auto shader = BlurSystem::getInstance()->getRealtimeBlurShader();
                if (!shader) shader = paimon::shaders::getBlurFastShader();
                if (shader) {
                    bgSprite->setShaderProgram(shader);
                }

                bgSprite->setPosition(cs / 2);
                bg = makeClippedBackdrop(bgSprite, cs, container, config.darkness);
            }
        } else if (texture) {
            CCSize targetSize = cs;
            targetSize.width = std::max(targetSize.width, 512.f);
            targetSize.height = std::max(targetSize.height, 256.f);

            CCSprite* bgSprite = BlurSystem::getInstance()->createBlurredSprite(texture, targetSize, config.blurIntensity);
            if (!bgSprite) bgSprite = CCSprite::createWithTexture(texture);

            if (bgSprite && bgSprite->getContentSize().width > 0.f && bgSprite->getContentSize().height > 0.f) {
                float targetW = cs.width;
                float targetH = cs.height;
                float finalScale = std::max(
                    targetW / bgSprite->getContentSize().width,
                    targetH / bgSprite->getContentSize().height
                );
                bgSprite->setScale(finalScale);
                bgSprite->setPosition(cs / 2);

                bg = makeClippedBackdrop(bgSprite, cs, container, config.darkness);
            }
        }
    } else if (bgType != "none") {
        if (config.useGradient) {
            auto grad = CCLayerGradient::create(
                ccc4(config.colorA.r, config.colorA.g, config.colorA.b, 255),
                ccc4(config.colorB.r, config.colorB.g, config.colorB.b, 255)
            );
            grad->setContentSize(cs);
            grad->setAnchorPoint({0,0});
            grad->setPosition({0,0});
            grad->setVector({1.f, 0.f});
            grad->setZOrder(-10);
            bg = grad;
        } else {
            auto solid = CCLayerColor::create(ccc4(config.colorA.r, config.colorA.g, config.colorA.b, 255));
            solid->setContentSize(cs);
            solid->setAnchorPoint({0,0});
            solid->setPosition({0,0});
            solid->setZOrder(-10);
            bg = solid;
        }
    }

    if (bg) {
        container->addChild(bg);
    }

    if (onlyBackground) {
        return container;
    }

    CCNode* mainSprite = nullptr;
    float contentW = 0, contentH = 0;

    if (gifSprite) {
        mainSprite = gifSprite;
        contentW = gifSprite->getContentSize().width;
        contentH = gifSprite->getContentSize().height;
        gifSprite->scheduleUpdate();
    } else if (texture) {
        auto s = CCSprite::createWithTexture(texture);
        if (s) {
            mainSprite = s;
            contentW = s->getContentWidth();
            contentH = s->getContentHeight();
        }
    }

    if (mainSprite && contentW > 0 && contentH > 0) {
        float factor = 0.60f;
        if (config.hasConfig) {
            factor = config.widthFactor;
        } else {
            factor = Mod::get()->getSavedValue<float>("profile-thumb-width", 0.6f);
        }
        factor = std::max(0.30f, std::min(0.95f, factor));
        float desiredWidth = cs.width * factor;

        float scaleY = cs.height / contentH;
        float scaleX = desiredWidth / contentW;

        mainSprite->setScaleY(scaleY);
        mainSprite->setScaleX(scaleX);
        
        constexpr float angle = 18.f;
        CCSize scaledSize{ desiredWidth, contentH * scaleY };
        auto mask = PaimonDrawNode::create();
        auto clip = mask ? CCClippingNode::create() : nullptr;
        if (mask && clip) {
            CCPoint rect[4] = { ccp(0,0), ccp(scaledSize.width,0), ccp(scaledSize.width,scaledSize.height), ccp(0,scaledSize.height) };
            ccColor4F white = {1,1,1,1};
            mask->drawPolygon(rect, 4, white, 0, white);
            mask->setContentSize(scaledSize);
            mask->setAnchorPoint({1,0});
            mask->ignoreAnchorPointForPosition(true);
            mask->setSkewX(angle);

            clip->setStencil(mask);
            clip->setContentSize(scaledSize);
            clip->setAnchorPoint({1,0});
            
            clip->setPosition({cs.width, 0});
            clip->setZOrder(10);
            
            mainSprite->setAnchorPoint({1,0});
            mainSprite->setPosition({scaledSize.width, 0});
            
            clip->addChild(mainSprite);
            container->addChild(clip);
        }
        
        auto separator = CCLayerColor::create({
            config.separatorColor.r, 
            config.separatorColor.g, 
            config.separatorColor.b, 
            (GLubyte)std::clamp(config.separatorOpacity, 0, 255)
        });
        separator->setContentSize({2.0f, cs.height});
        separator->setAnchorPoint({0.5f, 0});
        separator->setSkewX(angle);
        separator->setPosition({cs.width - desiredWidth, 0});
        separator->setZOrder(15);
        container->addChild(separator);
    }

    return container;
}

void ProfileThumbs::queueLoad(int accountID, std::string const& username, geode::CopyableFunction<void(bool, cocos2d::CCTexture2D*)> callback) {
    if (ProfileThumbs::s_shutdownMode.load(std::memory_order_acquire)) {
        if (callback) callback(false, nullptr);
        return;
    }
    if (isNoProfile(accountID)) {
        if (callback) callback(false, nullptr);
        return;
    }

    auto cached = getCachedProfile(accountID);
    if (cached) {
        if (cached->texture) {
            if (callback) callback(true, cached->texture);
            return;
        }
        if (!cached->gifKey.empty() && AnimatedGIFSprite::isCached(cached->gifKey)) {
            if (callback) callback(true, nullptr);
            return;
        }
    }

    if (m_pendingCallbacks.find(accountID) != m_pendingCallbacks.end()) {
        m_pendingCallbacks[accountID].push_back(callback);
        return;
    }

    m_downloadQueue.push_back(accountID);
    m_pendingCallbacks[accountID].push_back(callback);
    
    m_usernameMap[accountID] = username;

    // Coalesce cells created in the same frame into a single batch-check request
    // instead of sending a 1-account request on the very first cell.
    if (!m_queueFlushScheduled) {
        m_queueFlushScheduled = true;
        Loader::get()->queueInMainThread([this]() {
            m_queueFlushScheduled = false;
            if (profileThumbsShouldAbort()) return;
            processQueue();
        });
    }
}

void ProfileThumbs::notifyVisible(int accountID) {
    if (accountID <= 0 || profileThumbsShouldAbort()) return;
    auto now = std::chrono::steady_clock::now();
    std::erase_if(m_visibilityMap, [&](auto const& entry) { return now - entry.second >= VISIBILITY_DURATION; });
    m_visibilityMap[accountID] = now;
    if (m_visibilityMap.size() > MAX_VISIBILITY_ENTRIES) {
        auto oldest = std::min_element(m_visibilityMap.begin(), m_visibilityMap.end(), [](auto const& a, auto const& b) {
            return a.second < b.second;
        });
        m_visibilityMap.erase(oldest);
    }
}

void ProfileThumbs::processQueue() {
    if (ProfileThumbs::s_shutdownMode.load(std::memory_order_acquire)) return;

    if (!m_binaryQueue.empty()) {
        processBinaryQueue();
    }

    if (m_batchInFlight || m_downloadQueue.empty()) return;

    auto now = std::chrono::steady_clock::now();
    std::stable_partition(m_downloadQueue.begin(), m_downloadQueue.end(),
        [this, now](int id) {
            auto found = m_visibilityMap.find(id);
            return found != m_visibilityMap.end() && now - found->second < VISIBILITY_DURATION;
        });

    static constexpr int MAX_BATCH_SIZE = 32;
    std::vector<int> batchIDs;
    while (!m_downloadQueue.empty() && static_cast<int>(batchIDs.size()) < MAX_BATCH_SIZE) {
        batchIDs.push_back(m_downloadQueue.front());
        m_downloadQueue.pop_front();
    }

    m_batchInFlight = true;
    log::info("[ProfileThumbs] Batch check: {} accounts", batchIDs.size());
    auto const generation = m_pendingGeneration.load(std::memory_order_acquire);

    ThumbnailAPI::get().batchCheckProfiles(batchIDs,
        [this, batchIDs, generation](bool success,
                         std::unordered_set<int> const& found,
                         std::unordered_map<int, ProfileConfig> const& configs) {
            if (generation != m_pendingGeneration.load(std::memory_order_acquire)) return;
            m_batchInFlight = false;

            if (ProfileThumbs::s_shutdownMode.load(std::memory_order_acquire)) return;

            if (!success) {
                log::warn("[ProfileThumbs] Batch check failed, fallback to individual downloads");
                for (int id : batchIDs) {
                    m_binaryQueue.push_back(id);
                }
                processBinaryQueue();
                return;
            }

            for (int id : batchIDs) {
                if (found.count(id) == 0) {
                    markNoProfile(id);
                    auto it = m_pendingCallbacks.find(id);
                    if (it != m_pendingCallbacks.end()) {
                        dispatchProfileThumbCallbacks(std::move(it->second), false, nullptr);
                        m_pendingCallbacks.erase(it);
                    }
                }
            }

            for (auto& [id, config] : configs) {
                m_batchConfigs[id] = config;
                cacheProfileConfig(id, config);
            }

            for (int id : batchIDs) {
                if (found.count(id)) {
                    // batch-check already checked profiles/config/<id>.json; avoid redundant GETs
                    // when no custom config exists for this account.
                    if (m_batchConfigs.find(id) == m_batchConfigs.end()) {
                        m_batchConfigs[id] = ProfileConfig{};
                    }
                    m_binaryQueue.push_back(id);
                }
            }

            log::info("[ProfileThumbs] Batch result: {} found, {} not found, saved {} config requests",
                found.size(), batchIDs.size() - found.size(), configs.size());

            processBinaryQueue();

            if (!m_downloadQueue.empty()) {
                Loader::get()->queueInMainThread([this]() {
                    if (profileThumbsShouldAbort()) return;
                    processQueue();
                });
            }
        });
}

void ProfileThumbs::processBinaryQueue() {
    if (ProfileThumbs::s_shutdownMode.load(std::memory_order_acquire)) return;
    if (m_binaryQueue.empty() || m_activeDownloads >= MAX_CONCURRENT_DOWNLOADS) return;

    if (m_binaryQueue.size() >= 2) {
        static constexpr size_t BATCH_CAP = 40;
        std::vector<int> batchIDs;
        std::vector<std::string> batchUsernames;
        size_t take = std::min<size_t>(m_binaryQueue.size(), BATCH_CAP);
        batchIDs.reserve(take);
        batchUsernames.reserve(take);
        for (size_t i = 0; i < take; ++i) {
            int id = m_binaryQueue.front();
            m_binaryQueue.pop_front();
            batchIDs.push_back(id);
            std::string uname;
            auto uit = m_usernameMap.find(id);
            if (uit != m_usernameMap.end()) {
                uname = uit->second;
                m_usernameMap.erase(uit);
            }
            batchUsernames.push_back(std::move(uname));
        }

        m_activeDownloads++;
        auto const generation = m_pendingGeneration.load(std::memory_order_acquire);
        log::info("[ProfileThumbs] batch background download: {} ids", batchIDs.size());

        std::unordered_map<int, ProfileConfig> snappedConfigs;
        for (int id : batchIDs) {
            auto it = m_batchConfigs.find(id);
            if (it != m_batchConfigs.end()) {
                snappedConfigs.emplace(id, it->second);
                m_batchConfigs.erase(it);
            }
        }

        HttpClient::get().downloadProfileBackgroundsBatch(batchIDs,
            [this, batchIDs, snappedConfigs = std::move(snappedConfigs), generation]
            (bool success, std::unordered_map<int, HttpClient::BatchItem> const& items) {
                if (generation != m_pendingGeneration.load(std::memory_order_acquire)) return;
                if (ProfileThumbs::s_shutdownMode.load(std::memory_order_acquire)) {
                    m_activeDownloads = std::max(0, m_activeDownloads - 1);
                    return;
                }

                std::vector<int> fallbackIds;
                fallbackIds.reserve(4);

                for (int accountID : batchIDs) {
                    auto itItem = items.find(accountID);
                    bool itemOk = (itItem != items.end()) && itItem->second.ok && !itItem->second.data.empty();

                    if (!success || !itemOk) {
                        fallbackIds.push_back(accountID);
                        continue;
                    }

                    ProfileConfig cfg;
                    bool hasCfg = false;
                    auto cit = snappedConfigs.find(accountID);
                    if (cit != snappedConfigs.end()) {
                        cfg = cit->second;
                        hasCfg = true;
                    }

                    ProfileImageService::processProfileBackgroundBytes(accountID, itItem->second.data,
                        [this, accountID, cfg, hasCfg, generation](bool decodeOk, CCTexture2D* texture) {
                            if (generation != m_pendingGeneration.load(std::memory_order_acquire)) return;
                            if (ProfileThumbs::s_shutdownMode.load(std::memory_order_acquire)) return;

                            Ref<CCTexture2D> texRef = texture;

                            auto finalize = [this, accountID, decodeOk, texRef, generation]
                                (bool configSuccess, ProfileConfig const& finalConfig) {
                                if (generation != m_pendingGeneration.load(std::memory_order_acquire)) return;
                                if (profileThumbsShouldAbort()) return;
                                if (decodeOk && texRef) {
                                    this->cacheProfile(accountID, texRef, finalConfig.colorA,
                                        finalConfig.colorB, finalConfig.widthFactor);
                                }
                                if (configSuccess) {
                                    this->cacheProfileConfig(accountID, finalConfig);
                                }
                                if (!decodeOk && !configSuccess) {
                                    markNoProfile(accountID);
                                }
                                auto it = m_pendingCallbacks.find(accountID);
                                if (it != m_pendingCallbacks.end()) {
                                    dispatchProfileThumbCallbacks(std::move(it->second), decodeOk, texRef);
                                    m_pendingCallbacks.erase(it);
                                }
                            };

                            if (hasCfg) {
                                finalize(true, cfg);
                            } else {
                                ThumbnailAPI::get().downloadProfileConfig(accountID,
                                    [finalize](bool cs, ProfileConfig const& dlc) {
                                        finalize(cs, dlc);
                                    });
                            }
                        });
                }

                m_activeDownloads = std::max(0, m_activeDownloads - 1);

                if (!fallbackIds.empty()) {
                    Loader::get()->queueInMainThread([this, fallbackIds]() {
                        if (profileThumbsShouldAbort()) return;
                        for (int id : fallbackIds) {
                            m_binaryQueue.push_back(id);
                        }
                        processBinaryQueueIndividual();
                    });
                }

                if (!profileThumbsShouldAbort()) {
                    Loader::get()->queueInMainThread([this]() {
                        if (profileThumbsShouldAbort()) return;
                        if (!m_binaryQueue.empty()) processBinaryQueue();
                        if (!m_downloadQueue.empty()) processQueue();
                    });
                }
            });

        return;
    }

    processBinaryQueueIndividual();
}

void ProfileThumbs::processBinaryQueueIndividual() {
    while (m_activeDownloads < MAX_CONCURRENT_DOWNLOADS && !m_binaryQueue.empty()) {
        m_activeDownloads++;
        auto const generation = m_pendingGeneration.load(std::memory_order_acquire);

        int accountID = m_binaryQueue.front();
        m_binaryQueue.pop_front();

        log::debug("[ProfileThumbs] Binary download (individual): AccountID {}", accountID);

        std::string username;
        if (m_usernameMap.find(accountID) != m_usernameMap.end()) {
            username = m_usernameMap[accountID];
            m_usernameMap.erase(accountID);
        }

        ProfileConfig config;
        bool hasConfig = false;
        auto cfgIt = m_batchConfigs.find(accountID);
        if (cfgIt != m_batchConfigs.end()) {
            config = cfgIt->second;
            hasConfig = true;
            m_batchConfigs.erase(cfgIt);
        }

        ThumbnailAPI::get().downloadProfile(accountID, username,
            [this, accountID, config, hasConfig, generation](bool success, CCTexture2D* texture) {
                if (generation != m_pendingGeneration.load(std::memory_order_acquire)) return;
                if (ProfileThumbs::s_shutdownMode.load(std::memory_order_acquire)) {
                    m_activeDownloads = std::max(0, m_activeDownloads - 1);
                    return;
                }

                Ref<CCTexture2D> texRef = texture;

                auto finalize = [this, accountID, success, texRef, generation](bool configSuccess, ProfileConfig const& finalConfig) {
                    if (generation != m_pendingGeneration.load(std::memory_order_acquire)) return;
                    if (profileThumbsShouldAbort()) {
                        m_activeDownloads = std::max(0, m_activeDownloads - 1);
                        return;
                    }
                    if (success && texRef) {
                        this->cacheProfile(accountID, texRef, finalConfig.colorA, finalConfig.colorB, finalConfig.widthFactor);
                    }
                    if (configSuccess) {
                        this->cacheProfileConfig(accountID, finalConfig);
                    }
                    if (!success && !configSuccess) {
                        markNoProfile(accountID);
                    }

                    auto it = m_pendingCallbacks.find(accountID);
                    if (it != m_pendingCallbacks.end()) {
                        dispatchProfileThumbCallbacks(std::move(it->second), success, texRef);
                        m_pendingCallbacks.erase(it);
                    }

                    m_activeDownloads--;

                    if (!profileThumbsShouldAbort()) {
                        Loader::get()->queueInMainThread([this]() {
                            if (profileThumbsShouldAbort()) return;
                            processBinaryQueue();
                            if (!m_downloadQueue.empty()) processQueue();
                        });
                    }
                };

                if (hasConfig) {
                    finalize(true, config);
                } else {
                    ThumbnailAPI::get().downloadProfileConfig(accountID,
                        [finalize](bool configSuccess, ProfileConfig const& dlConfig) {
                            finalize(configSuccess, dlConfig);
                        });
                }
            });
    }
}
