#pragma once
#include <Geode/DefaultInclude.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/utils/function.hpp>
#include <deque>
#include <list>
#include <optional>
#include <unordered_map>
#include <chrono>
#include <string>
#include <mutex>
#include <atomic>
#include <cstdint>
#include <vector>

#include <unordered_set>

struct ProfileConfig {
    std::string backgroundType = "gradient";
    float blurIntensity = 3.0f;
    float darkness = 0.2f;
    bool useGradient = false;
    cocos2d::ccColor3B colorA = {255,255,255};
    cocos2d::ccColor3B colorB = {255,255,255};
    cocos2d::ccColor3B separatorColor = {0,0,0};
    int separatorOpacity = 50;
    float widthFactor = 0.60f;
    bool hasConfig = false;
    std::string gifKey = "";

    std::string gradientEffect = "none";
    float gradientSpeed = 1.0f;

    bool useVideoAudio = false;

    std::string commentBgType = "none";
    std::string commentBgThumbnailId = "";
    int commentBgThumbnailPos = 1;
    std::string commentBgBannerMode = "background";
    cocos2d::ccColor3B commentBgSolidColor = {30, 30, 30};
    int commentBgSolidOpacity = 128;
    std::string commentBgBlurType = "gaussian";
    float commentBgBlur = 5.0f;
    float commentBgDarkness = 0.35f;
    // approved paimon base background used when commentBgType == "community".
    std::string commentBgCommunityId = "";
};

struct ProfileCacheEntry {
    geode::Ref<cocos2d::CCTexture2D> texture;
    std::string gifKey;
    cocos2d::ccColor3B colorA;
    cocos2d::ccColor3B colorB;
    float widthFactor;
    std::chrono::steady_clock::time_point timestamp;
    ProfileConfig config;
    
    ProfileCacheEntry() : texture(nullptr), gifKey(""), colorA({255,255,255}), colorB({255,255,255}), 
                         widthFactor(0.5f), timestamp(std::chrono::steady_clock::now()) {}
    
    ProfileCacheEntry(cocos2d::CCTexture2D* tex, cocos2d::ccColor3B ca, cocos2d::ccColor3B cb, float w) 
        : texture(tex), gifKey(""), colorA(ca), colorB(cb), widthFactor(w), 
          timestamp(std::chrono::steady_clock::now()) {}

    ProfileCacheEntry(std::string const& key, cocos2d::ccColor3B ca, cocos2d::ccColor3B cb, float w) 
        : texture(nullptr), gifKey(key), colorA(ca), colorB(cb), widthFactor(w), 
          timestamp(std::chrono::steady_clock::now()) {}
};

class ProfileThumbs {
public:
    static ProfileThumbs& get();
    
    static inline std::atomic<bool> s_shutdownMode{false};

    ~ProfileThumbs() {
        if (s_shutdownMode.load(std::memory_order_acquire)) {
            m_pendingCallbacks.clear();
            m_downloadQueue.clear();
            for (auto& [id, entry] : m_profileCache) {
                (void)entry.texture.take();
            }
            m_lruOrder.clear();
            m_lruMap.clear();
        }
    }

    void deleteProfile(int accountID);

    void cacheProfile(int accountID, cocos2d::CCTexture2D* texture, 
                     cocos2d::ccColor3B colorA, cocos2d::ccColor3B colorB, float widthFactor);
    
    void cacheProfileGIF(int accountID, std::string const& gifKey, 
                     cocos2d::ccColor3B colorA, cocos2d::ccColor3B colorB, float widthFactor);
    
    void cacheProfileConfig(int accountID, ProfileConfig const& config);
    ProfileConfig getProfileConfig(int accountID);

    std::optional<ProfileCacheEntry> getCachedProfile(int accountID);
    void clearCache(int accountID);
    void clearAllCache();

    cocos2d::CCNode* createProfileNode(cocos2d::CCTexture2D* texture, ProfileConfig const& config, cocos2d::CCSize size, bool onlyBackground = false);

    void queueLoad(int accountID, std::string const& username, geode::CopyableFunction<void(bool, cocos2d::CCTexture2D*)> callback);

    void notifyVisible(int accountID);

    void markNoProfile(int accountID);
    bool isNoProfile(int accountID) const;
    void clearNoProfileCache();

    void clearPendingDownloads();

private:
    ProfileThumbs() = default;
    std::string makePath(int accountID) const;
    void processQueue();
    void processBinaryQueue();
    void processBinaryQueueIndividual();
    void touchCacheEntry(int accountID);
    void clearOldCache();
    // periodic cleanup tick; call with m_cacheMutex held.
    void noteInsertLocked();
    // insert preserving the previous entry's config, then touch; mutex held.
    void storeEntryLocked(int accountID, ProfileCacheEntry entry);
    void removeFromNoProfileCache(int accountID);
    
    std::unordered_map<int, ProfileCacheEntry> m_profileCache;
    std::list<int> m_lruOrder;
    std::unordered_map<int, std::list<int>::iterator> m_lruMap;
    mutable std::mutex m_cacheMutex;
    std::atomic<std::uint64_t> m_pendingGeneration{0};
    std::unordered_map<int, std::chrono::steady_clock::time_point> m_visibilityMap;
    std::unordered_map<int, std::chrono::steady_clock::time_point> m_noProfileCache;
    std::unordered_map<int, std::string> m_usernameMap;
    static constexpr auto CACHE_DURATION = std::chrono::hours(24 * 14);
    static constexpr size_t MAX_PROFILE_CACHE_SIZE = 100;
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    static constexpr size_t MAX_PROFILE_CACHE_BYTES = 32ull * 1024ull * 1024ull;
#else
    static constexpr size_t MAX_PROFILE_CACHE_BYTES = 64ull * 1024ull * 1024ull;
#endif
    size_t m_cacheBytes = 0;
    static constexpr size_t MAX_NO_PROFILE_CACHE_SIZE = 1024;
    static constexpr auto NO_PROFILE_CACHE_DURATION = std::chrono::minutes(5);
    static constexpr auto VISIBILITY_DURATION = std::chrono::seconds(30);
    static constexpr size_t MAX_VISIBILITY_ENTRIES = 1024;
    int m_insertsSinceCleanup = 0;
    static constexpr int CLEANUP_INTERVAL = 20;

    std::deque<int> m_downloadQueue;
    std::unordered_map<int, std::vector<geode::CopyableFunction<void(bool, cocos2d::CCTexture2D*)>>> m_pendingCallbacks;
    int m_activeDownloads = 0;
    const int MAX_CONCURRENT_DOWNLOADS = 10;
    bool m_batchInFlight = false;
    bool m_queueFlushScheduled = false;
    std::deque<int> m_binaryQueue;
    std::unordered_map<int, ProfileConfig> m_batchConfigs;

};
