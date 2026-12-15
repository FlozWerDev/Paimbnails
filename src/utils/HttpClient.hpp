#pragma once

#include <Geode/Geode.hpp>
#include <Geode/utils/web.hpp>
#include "ThumbnailTypes.hpp"
#include "AccountVerifier.hpp"
#include <string>
#include <vector>
#include <memory>
#include <unordered_map>
#include <mutex>
#include <optional>
#include <atomic>

class HttpClient {
public:
    // geode v5 uses copyablefunction for abi compatibility.
    using UploadCallback = geode::CopyableFunction<void(bool success, std::string const& message)>;
    using DownloadCallback = geode::CopyableFunction<void(bool success, std::vector<uint8_t> const& data, int width, int height)>;
    using CheckCallback = geode::CopyableFunction<void(bool exists)>;
    using ModeratorCallback = geode::CopyableFunction<void(bool isModerator, bool isAdmin)>;
    using GenericCallback = geode::CopyableFunction<void(bool success, std::string const& response)>;
    using BanListCallback = geode::CopyableFunction<void(bool success, std::string const& jsonData)>;
    using BanUserCallback = geode::CopyableFunction<void(bool success, std::string const& message)>;
    using ModeratorsListCallback = geode::CopyableFunction<void(bool success, std::vector<std::string> const& moderators)>;

    // full role set; newer flags default false on older servers.
    struct UserRoleFlags {
        bool isMod = false;
        bool isAdmin = false;
        bool isDev = false;
        bool isVip = false;
        bool isHelper = false;
        bool isIdea = false;
    };
    using UserRolesCallback = geode::CopyableFunction<void(UserRoleFlags const& flags, bool ok)>;

    // every role member at once (lowercase usernames), from /api/roles.
    struct RoleDirectory {
        std::vector<std::string> admin;
        std::vector<std::string> mod;
        std::vector<std::string> dev;
        std::vector<std::string> vip;
        std::vector<std::string> helper;
        std::vector<std::string> idea;
    };
    using RoleDirectoryCallback = geode::CopyableFunction<void(bool ok, RoleDirectory const& directory)>;

    static HttpClient& get() {
        // Heap-leaked: never destroy mutexes/state under Windows DllMain loader lock.
        static auto* instance = []() {
            auto* client = new HttpClient();
            s_initialized.store(true, std::memory_order_release);
            return client;
        }();
        return *instance;
    }

    static bool isInitialized() {
        return s_initialized.load(std::memory_order_acquire);
    }

    std::string getServerURL() const { return m_serverURL; }
    void setServerURL(std::string const& url);
    std::string buildAssetURL(std::string const& path, std::string const& defaultFolder = "") const;
    std::string getApiKey() const { return m_apiKey; }

    std::string getCDNBaseURL() const { return m_cdnBaseURL; }

    std::string getForumServerURL() const { return m_forumServerURL; }
    void setForumServerURL(std::string const& url);

    static std::string encodeQueryParam(std::string const& value);
    // same encoding but with space as `+` (application/x-www-form-urlencoded).
    static std::string encodeQueryParamForm(std::string const& value);

    std::string getModCode() const;
    void setModCode(std::string const& code);
    void startModCodeSetup(std::string const& username, int accountID, GenericCallback callback);
    void completeModCodeSetup(std::string const& challengeToken, GenericCallback callback);

    // Unified v3 session token (works for all users: regular, VIP, helper, idea, mod, admin).
    // Bound to the exact Geometry Dash accountID that authenticated; never sent for another account.
    std::string getSessionToken() const;
    void setSessionToken(std::string const& token, std::string const& username, int accountID, int64_t expiresAt);
    bool hasSessionToken() const;
    void clearAllAuthTokens();
    void startUnifiedAuth(std::string const& username, int accountID, GenericCallback callback);
    void completeUnifiedAuth(std::string const& challengeToken, GenericCallback callback);
    void fetchAuthSession(GenericCallback callback);
    void logoutAuthSession(GenericCallback callback);

    // ownership proof for non-moderators: the signed token proves the account
    // is yours; a public gd server lookup proves nothing.
    std::string getViewerToken() const;
    void setViewerToken(std::string const& token, int accountID = 0);
    bool hasViewerToken() const;
    void startAccountVerification(std::string const& username, GenericCallback callback);
    void checkAccountVerification(std::string const& username, std::string const& challengeToken, GenericCallback callback);

    void cleanTasks(bool allowNewRequests = true);

    void uploadThumbnail(int levelId, std::vector<uint8_t> const& pngData, std::string const& username, UploadCallback callback, std::string const& levelMeta = "");

    void uploadGIF(int levelId, std::vector<uint8_t> const& gifData, std::string const& username, UploadCallback callback, std::string const& levelMeta = "");

    void uploadVideo(int levelId, std::vector<uint8_t> const& mp4Data, std::string const& username, UploadCallback callback, std::string const& levelMeta = "");

    void getThumbnails(int levelId, GenericCallback callback);

    using BatchListCallback = geode::CopyableFunction<void(bool success, std::unordered_map<int, std::string> const& itemsJson)>;
    void getThumbnailsBatch(std::vector<int> const& levelIds, BatchListCallback callback);
    // single-request worker; getThumbnailsBatch fans out to one chunk per call.
    void getThumbnailsBatchChunk(std::vector<int> const& levelIds, BatchListCallback callback);
    void reorderThumbnails(int levelId, std::vector<std::string> const& thumbnailIds, GenericCallback callback);

    void getThumbnailInfo(int levelId, GenericCallback callback);

    void uploadSuggestion(int levelId, std::vector<uint8_t> const& pngData, std::string const& username, UploadCallback callback, std::string const& levelMeta = "");
    void uploadUpdate(int levelId, std::vector<uint8_t> const& pngData, std::string const& username, UploadCallback callback, std::string const& levelMeta = "");
    void downloadSuggestion(int levelId, DownloadCallback callback);
    void downloadUpdate(int levelId, DownloadCallback callback);
    void downloadReported(int levelId, DownloadCallback callback);

    void uploadProfile(int accountID, std::vector<uint8_t> const& pngData, std::string const& username, UploadCallback callback);
    void uploadProfileGIF(int accountID, std::vector<uint8_t> const& gifData, std::string const& username, UploadCallback callback);
    void uploadProfileVideo(int accountID, std::vector<uint8_t> const& mp4Data, std::string const& username, UploadCallback callback);
    void downloadProfile(int accountID, std::string const& username, DownloadCallback callback);
    void batchCheckProfiles(std::vector<int> const& accountIDs, GenericCallback callback);
    // image download with signature validation.
    void downloadFromUrl(std::string const& url, DownloadCallback callback);
    void downloadFromUrlRaw(std::string const& url, DownloadCallback callback);

    static bool isUrlSafe(std::string const& url);

    void uploadProfileImg(int accountID, std::vector<uint8_t> const& imgData, std::string const& username, std::string const& contentType, UploadCallback callback);
    void uploadProfileImgGIF(int accountID, std::vector<uint8_t> const& gifData, std::string const& username, UploadCallback callback);
    void downloadProfileImg(int accountID, DownloadCallback callback, bool isSelf = false);

    void uploadProfileConfig(int accountID, std::string const& jsonConfig, GenericCallback callback);
    void downloadProfileConfig(int accountID, GenericCallback callback);

    void uploadCustomBadge(int accountID, std::string const& emoteName, GenericCallback callback);
    void downloadCustomBadge(int accountID, GenericCallback callback);
    void deleteCustomBadge(int accountID, GenericCallback callback);
    void downloadCustomBadgeBatch(std::vector<int> const& accountIDs, GenericCallback callback);

    void downloadThumbnail(int levelId, DownloadCallback callback);
    void downloadThumbnail(int levelId, bool isGif, DownloadCallback callback);

    // batch result keyed by level/account id; data empty on failure.
    struct BatchItem {
        bool ok = false;
        std::string format;
        std::vector<uint8_t> data;
    };
    using BatchDownloadCallback = geode::CopyableFunction<void(bool success, std::unordered_map<int, BatchItem> const& items)>;

    void downloadThumbnailsBatch(std::vector<int> const& levelIds, BatchDownloadCallback callback);
    void downloadProfileBackgroundsBatch(std::vector<int> const& accountIDs, BatchDownloadCallback callback);
    void downloadProfileImgsBatch(std::vector<int> const& accountIDs, BatchDownloadCallback callback);

    void checkThumbnailExists(int levelId, CheckCallback callback);

    bool isThumbnailNotFound(int levelId) const;
    void markThumbnailNotFound(int levelId) const;
    void clearThumbnailNotFound(int levelId);

    void checkModerator(std::string const& username, ModeratorCallback callback);
    void checkModeratorAccount(std::string const& username, int accountID, ModeratorCallback callback);
    void checkUserRoles(std::string const& username, int accountID, UserRolesCallback callback);
    void getRoleDirectory(RoleDirectoryCallback callback);

    void submitReport(int levelId, std::string const& username, std::string const& note, GenericCallback callback);

    struct CrashReport {
        std::string crashedAt;
        std::string crashlogName;
        std::string geodeVersion;
        std::string gameVersion;
        std::string crashlog;
        std::string geodeLog;
    };
    void uploadCrashLog(CrashReport const& report, GenericCallback callback);

    void getBanList(BanListCallback callback);

    using BanCheckCallback = geode::CopyableFunction<void(bool ok, bool banned, std::string const& reason)>;
    void checkBanned(BanCheckCallback callback);

    void banUser(std::string const& username, std::string const& reason, BanUserCallback callback);
    void unbanUser(std::string const& username, BanUserCallback callback);

    void getModerators(ModeratorsListCallback callback);

    void addRoleMember(std::string const& role, std::string const& username, int accountID, GenericCallback callback);
    void removeRoleMember(std::string const& role, std::string const& username, int accountID, GenericCallback callback);
    void getRoleMembers(std::string const& role, GenericCallback callback);

    void getTopCreators(GenericCallback callback);
    void getTopThumbnails(GenericCallback callback);
    void getUserUploads(std::string const& username, GenericCallback callback);

    void getRating(int levelId, std::string const& username, std::string const& thumbnailId, GenericCallback callback);
    void submitVote(int levelId, int stars, std::string const& username, std::string const& thumbnailId, GenericCallback callback);

    void get(std::string const& endpoint, GenericCallback callback);
    void getFresh(std::string const& endpoint, GenericCallback callback);
    void invalidateCachePrefix(std::string const& prefix);
    void clearGetCache();
    void post(std::string const& endpoint, std::string const& data, GenericCallback callback);
    void postWithAuth(std::string const& endpoint, std::string const& data, GenericCallback callback, int timeoutSeconds = 10);
    void postWithoutModCode(std::string const& endpoint, std::string const& data, GenericCallback callback, int timeoutSeconds = 10);
    // multipart post with x-api-key, viewer token and the stored mod code.
    void uploadMultipart(std::string const& endpoint,
        std::vector<std::pair<std::string, std::string>> const& fields,
        std::string const& fileField, std::string const& filename,
        std::vector<uint8_t> const& data, std::string const& contentType,
        GenericCallback callback);
    // binary get with x-api-key and the stored mod code (moderation media).
    void getBinaryWithAuth(std::string const& endpoint,
        geode::CopyableFunction<void(bool, std::vector<uint8_t> const&)> callback);
    void getRawBinaryWithAuth(std::string const& endpoint,
        geode::CopyableFunction<void(bool, std::vector<uint8_t> const&, int)> callback);

    void getWhitelist(std::string const& type, GenericCallback callback);
    void addToWhitelist(std::string const& targetUsername, std::string const& type, GenericCallback callback);
    void removeFromWhitelist(std::string const& targetUsername, std::string const& type, GenericCallback callback);

    void getPetShopList(GenericCallback callback);
    void downloadPetShopItem(std::string const& itemId, std::string const& format,
        geode::CopyableFunction<void(bool, std::vector<uint8_t> const&)> callback);
    void uploadPetShopItem(std::string const& name, std::string const& creator,
        std::vector<uint8_t> const& imageData, std::string const& format,
        UploadCallback callback);

    void getProfileStats(int accountID, GenericCallback callback);

    void downloadProfileBundle(int accountID, std::string const& username, GenericCallback callback);

    // cached cdn urls from /api/manifest, bypassing the worker.
    struct ManifestEntry {
        std::string format;
        std::string cdnUrl;
        std::string version;
        std::string id;
        std::string revisionToken;
        int64_t cachedAt = 0;
    };

    struct InitResult {
        bool isModerator = false;
        bool isAdmin = false;
        bool isVip = false;
        std::string newModCode;
        bool gdVerificationFailed = false;
        std::string dailyJson;
        std::string weeklyJson;
        std::string cdnBaseUrl;
    };
    using InitCallback = geode::CopyableFunction<void(bool success, InitResult const& result)>;
    void fetchInit(std::string const& username, int accountID, std::vector<int> const& levelIds, InitCallback callback);

    struct BatchRatingEntry {
        float average = 0.f;
        int count = 0;
        int userVote = 0;
    };
    using BatchRatingsCallback = geode::CopyableFunction<void(bool success, std::unordered_map<int, BatchRatingEntry> const& ratings)>;
    void fetchBatchRatings(std::vector<int> const& levelIds, std::string const& username,
        std::unordered_map<int, std::string> const& thumbnailIds, BatchRatingsCallback callback);

    using DiscoveryCallback = geode::CopyableFunction<void(bool success, std::string const& json)>;
    void fetchDiscovery(int creatorsLimit, int thumbnailsLimit, int uploadsLimit, DiscoveryCallback callback);

    using QueueSummaryCallback = geode::CopyableFunction<void(bool success, std::string const& json)>;
    void fetchQueueSummary(std::string const& username, int accountID, int previewCount, QueueSummaryCallback callback);

    using BatchBundleCallback = geode::CopyableFunction<void(bool success, std::string const& json)>;
    void fetchBatchProfileBundle(std::vector<std::pair<int, std::string>> const& accounts, BatchBundleCallback callback);

    // public cdn pull zone used when the worker is exhausted.
    std::string m_cdnBaseURL;

    // after repeated 503/429s, reads route through the cdn for 30 seconds.
    std::atomic<bool> m_workerExhausted{false};
    std::atomic<int64_t> m_exhaustedAt{0};
    std::atomic<int> m_consecutiveWorkerFailures{0};
    static constexpr int64_t EXHAUSTED_RECOVERY_SECONDS = 30;
    static constexpr int EXHAUSTION_THRESHOLD = 3;

    void fetchManifest(std::vector<int> const& levelIds, std::function<void(bool)> callback);
    std::optional<ManifestEntry> getManifestEntry(int levelId);
    void removeManifestEntry(int levelId);
    void removeExistsEntry(int levelId);
    std::vector<int> updateManifestFromJson(std::string const& json);

    void saveManifestToDisk();
    void loadManifestFromDisk();

    // like performbinaryrequest plus http status: 404 caches negative,
    // transient failures retry. maxBytes caps the buffered body (default 8MiB).
    using BinaryStatusCallback = geode::CopyableFunction<void(bool, std::vector<uint8_t> const&, int status)>;
    static constexpr size_t MAX_BINARY_BYTES = 8 * 1024 * 1024;
    void performBinaryRequestEx(
        std::string const& url,
        std::vector<std::string> const& headers,
        BinaryStatusCallback callback,
        int timeoutSeconds = 15,
        bool includeModCode = false,
        bool validateImage = true,
        unsigned redirectsLeft = 5,
        size_t maxBytes = MAX_BINARY_BYTES
    );

private:
    HttpClient();
    ~HttpClient() = default;

    HttpClient(HttpClient const&) = delete;
    HttpClient& operator=(HttpClient const&) = delete;

    std::string m_serverURL;
    std::string m_forumServerURL;
    std::string m_apiKey;
    std::string m_modCode;
    std::string m_viewerToken;
    int m_viewerTokenAccountID = 0;
    std::string m_sessionToken;
    std::string m_sessionUsername;
    int m_sessionAccountID = 0;
    int64_t m_sessionExpiresAt = 0;

    std::string activeSessionToken() const;
    std::string activeModCode() const;
    std::string activeViewerToken() const;

    // credentials only leave toward our own backends (worker, forum), never
    // toward the cdn or urls from a response.
    bool isTrustedBackendUrl(std::string const& url) const;

    struct ExistsCacheEntry {
        bool exists;
        time_t timestamp;
    };
    std::map<int, ExistsCacheEntry> m_existsCache;
    mutable std::mutex m_existsCacheMutex;
    static constexpr int EXISTS_CACHE_DURATION = 30;

    std::unordered_map<int, ManifestEntry> m_manifestCache;
    std::mutex m_manifestMutex;
    // disk parse finishes off the main thread. saves wait so they cannot
    // replace manifest_cache.json with the still-empty in-memory map.
    std::atomic<bool> m_manifestDiskReady{false};
    static constexpr size_t MAX_MANIFEST_ENTRIES = 5000;
    static constexpr int64_t MANIFEST_ENTRY_TTL = 48 * 60 * 60;
    std::shared_ptr<std::atomic<bool>> m_callbackGate;

    // coalesces manifest fetches and backs off after 429.
    bool m_manifestFetchInFlight = false;
    std::vector<std::function<void(bool)>> m_manifestPendingCallbacks;
    std::mutex m_manifestFetchMutex;
    std::chrono::steady_clock::time_point m_manifestCooldownUntil{};
    static constexpr int MANIFEST_COOLDOWN_SECONDS = 30;
    bool isManifestCooldownActive() const;
    void setManifestCooldown(int retryAfterSeconds);

    bool isWorkerExhausted();
    void markWorkerExhausted();

    // coalesce concurrent downloads for the same level id.
    std::unordered_map<int, std::vector<DownloadCallback>> m_inflightDownloads;
    std::mutex m_inflightMutex;
    void resolveInflight(int levelId, bool success, std::vector<uint8_t> const& data);
    // worker fetch with missing-vs-transient classification; reports via resolveinflight.
    void fetchViaWorker(int levelId, bool dropManifestEntry);
    // cdn attempt with worker fallback; bestEffort picks cold-manifest log
    // lines and keeps the manifest entry on miss.
    void fetchViaCdn(int levelId, std::string const& cdnUrl, bool dropManifestEntry, bool bestEffort);

    // short-lived negative cache for downloads failed on both endpoints;
    // avoids retry loops while transient errors recover.
    mutable std::unordered_map<int, std::chrono::steady_clock::time_point> m_notFoundCache;
    mutable std::mutex m_notFoundMutex;
    inline static std::atomic<bool> s_initialized{false};
    static constexpr int NOT_FOUND_TTL_SECONDS = 5 * 60;

    // coalesce concurrent moderator checks for the same username.
    std::unordered_map<std::string, std::vector<ModeratorCallback>> m_inflightModChecks;
    std::mutex m_inflightModMutex;
    void resolveModCheckInflight(std::string const& key, bool isMod, bool isAdmin);

    struct CachedGetEntry {
        std::string body;
        std::chrono::steady_clock::time_point expiresAt;
    };
    std::unordered_map<std::string, CachedGetEntry> m_getCache;
    std::unordered_map<std::string, std::vector<GenericCallback>> m_inflightGets;
    std::mutex m_getCacheMutex;

    struct CachedBinaryEntry {
        std::vector<uint8_t> data;
        std::chrono::steady_clock::time_point expiresAt;
    };
    std::unordered_map<std::string, CachedBinaryEntry> m_rawDownloadCache;
    size_t m_rawDownloadCacheBytes = 0;
    std::unordered_map<std::string, std::vector<DownloadCallback>> m_inflightRawDownloads;
    std::mutex m_rawCacheMutex;

    void getInternal(std::string const& endpoint, GenericCallback callback, bool forceRefresh);
    void invalidateCacheForMutationEndpoint(std::string const& endpoint);
    static int getCacheTtlSeconds(std::string const& endpoint);

    void performRequest(
        std::string const& url,
        std::string const& method,
        std::string const& postData,
        std::vector<std::string> const& headers,
        geode::CopyableFunction<void(bool, std::string const&)> callback,
        bool includeStoredModCode = true,
        int timeoutSeconds = 10
    );

    void performBinaryRequest(
        std::string const& url,
        std::vector<std::string> const& headers,
        geode::CopyableFunction<void(bool, std::vector<uint8_t> const&)> callback,
        int timeoutSeconds = 15,
        bool includeModCode = false
    );

    void performUpload(
        std::string const& url,
        std::string const& fieldName,
        std::string const& filename,
        std::vector<uint8_t> const& data,
        std::vector<std::pair<std::string, std::string>> const& formFields,
        std::vector<std::string> const& headers,
        geode::CopyableFunction<void(bool, std::string const&)> callback,
        std::string const& contentType = "image/png"
    );

    // shared body for the profile background uploads; kindLabel is "" / "GIF " / "video ".
    void uploadProfileMedia(
        int accountID,
        std::vector<uint8_t> const& data,
        std::string const& username,
        UploadCallback callback,
        char const* endpoint,
        char const* ext,
        char const* contentType,
        char const* kindLabel,
        bool checkPendingVerification
    );

    struct LevelMediaSpec {
        char const* endpoint;
        char const* ext;
        char const* contentType;
        char const* pathField;
        char const* kindLabel; // "thumbnail as PNG" / "GIF" / "video"
        char const* failLogLabel; // "Upload" / "GIF upload" / "Video upload"
        char const* failPrefix; // "Upload failed: " / "GIF Upload failed: " / ...
        bool logSuccess;
    };
    // shared body for the level thumbnail/gif/video uploads.
    void uploadLevelMedia(
        int levelId,
        std::vector<uint8_t> const& data,
        std::string const& username,
        UploadCallback callback,
        std::string const& levelMeta,
        LevelMediaSpec const& spec
    );

    // shared body for suggestion/update uploads ("suggestion" / "update").
    void uploadLevelExtra(
        int levelId,
        std::vector<uint8_t> const& pngData,
        std::string const& username,
        UploadCallback callback,
        std::string const& levelMeta,
        char const* kind,
        char const* kindLabel
    );
    // shared body for suggestion/update downloads.
    void downloadLevelExtra(
        int levelId,
        DownloadCallback callback,
        char const* kind,
        char const* kindLabel
    );
    // shared body for admin add-role/remove-role posts.
    void postRoleChange(
        char const* endpoint,
        std::string const& role,
        std::string const& username,
        int targetAccountID,
        GenericCallback callback
    );
    // shared body for the top-creators/top-thumbnails feeds.
    void getTopList(char const* name, GenericCallback callback);
    // shared guard + headers for arbitrary-url downloads.
    bool guardUrlSafe(std::string const& url, DownloadCallback const& callback);
    std::vector<std::string> urlDownloadHeaders(std::string const& url);
    // shared body for whitelist add/remove posts.
    void postWhitelist(
        char const* endpoint,
        std::string const& targetUsername,
        std::string const& type,
        GenericCallback callback
    );
    // shared multipart post used by the custom-badge endpoints.
    void postBadgeForm(std::string const& url, geode::utils::web::MultipartForm form, GenericCallback callback);
    // validates a manifest object key and fills the entry; stampNow=true
    // stamps cachedAt with now (server payloads), false reads it from the
    // object (disk cache). false = skip the entry.
    static bool parseManifestEntry(std::string const& key, matjson::Value& val,
        int& levelIdOut, ManifestEntry& entryOut, bool stampNow);
    // shared body for the binary batch downloads (thumbnails, profile
    // backgrounds, profile images); warnExhausted keeps the thumbnails path
    // logging its "skipped" warning.
    void downloadBatchAssets(
        std::vector<int> const& ids,
        char const* idsKey,
        size_t maxBatch,
        char const* endpoint,
        char const* logLabel,
        bool warnExhausted,
        BatchDownloadCallback callback
    );
};
