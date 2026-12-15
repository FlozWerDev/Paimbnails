#include "../../../utils/FilesystemPath.hpp"
#include "SongCoverCache.hpp"
#include "MenuMusicCoverLog.hpp"

#include "../../thumbnails/services/ThumbnailLoader.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/JsonHelper.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/LocalAssetStore.hpp"
#include "../../../utils/ThreadTracker.hpp"

#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/LevelManagerDelegate.hpp>
#include <Geode/binding/MusicDownloadManager.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/string.hpp>

#include <matjson.hpp>
#include <fmt/format.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <system_error>

using namespace geode::prelude;

namespace paimon::menumusic {

namespace {

constexpr int kMaxSearchAttempts = 2;
constexpr float kDebounceSec = 2.5f;
constexpr float kMinSearchGapSec = 4.0f;
constexpr float kRateLimitCooldownSec = 300.0f;
// a song with no popular leveled thumbnail stays negative for a day.
constexpr double kNegativeTtlSec = 60.0 * 60.0 * 24.0;
// gd level browser: 0=relevance, 1=downloads, 2=most liked (approx).
constexpr int kSearchModeMostLiked = 2;

GJSearchObject* makeSongSearchObject(int songID, bool customSong) {
    auto obj = GJSearchObject::create(SearchType::Search, "");
    if (!obj) return nullptr;

    obj->m_difficulty = "-1";
    obj->m_length = "-1";
    obj->m_page = 0;
    obj->m_starFilter = false;
    obj->m_uncompletedFilter = false;
    obj->m_featuredFilter = false;
    obj->m_songID = songID;
    obj->m_originalFilter = false;
    obj->m_twoPlayerFilter = false;
    obj->m_customSongFilter = customSong;
    obj->m_songFilter = true;
    obj->m_noStarFilter = false;
    obj->m_coinsFilter = false;
    obj->m_epicFilter = false;
    obj->m_legendaryFilter = false;
    obj->m_mythicFilter = false;
    obj->m_completedFilter = false;
    obj->m_demonFilter = static_cast<GJDifficulty>(0);
    obj->m_folder = 0;
    obj->m_searchMode = kSearchModeMostLiked;
    return obj;
}

bool shouldUseCustomSongFilter(int songID, int searchAttempt) {
    if (searchAttempt != 0) return false;
    if (auto* mdm = MusicDownloadManager::sharedState()) {
        if (mdm->isResourceSong(songID)) return false;
    }
    return true;
}

bool copyThumbnailFileToSongCover(int songID, int levelID) {
    std::error_code ec;
    auto dstDir = SongCoverCache::get().getSongDir(songID);
    std::filesystem::create_directories(dstDir, ec);

    bool isGif = ThumbnailLoader::get().hasGIFData(levelID);
    auto src = ThumbnailLoader::get().getCachePath(levelID, isGif);
    if (!std::filesystem::exists(src, ec) || ec) {
        isGif = false;
        src = ThumbnailLoader::get().getCachePath(levelID, false);
        if (!std::filesystem::exists(src, ec) || ec) {
            coverlog::warn("[SongCoverCache] no thumbnail file for levelID={} songID={} (gifPath={}, pngPath={})",
                levelID, songID,
                paimon::paths::toUtf8(ThumbnailLoader::get().getCachePath(levelID, true)),
                paimon::paths::toUtf8(ThumbnailLoader::get().getCachePath(levelID, false)));
            return false;
        }
    }

    auto ext = isGif ? ".gif" : ".png";
    auto dst = dstDir / fmt::format("{}{}", levelID, ext);
    std::filesystem::copy_file(
        src, dst,
        std::filesystem::copy_options::overwrite_existing,
        ec
    );
    if (ec) {
        coverlog::warn("[SongCoverCache] copy failed levelID={} songID={}: {} -> {} ({})",
            levelID, songID,
            paimon::paths::toUtf8(src),
            paimon::paths::toUtf8(dst),
            ec.message());
        return false;
    }
    return std::filesystem::exists(dst, ec) && !ec;
}

bool persistLevelCover(int songID, int levelID, CCTexture2D* tex) {
    if (copyThumbnailFileToSongCover(songID, levelID)) {
        return true;
    }
    if (!tex) return false;
    auto dst = SongCoverCache::get().getSongDir(songID) / fmt::format("{}.png", levelID);
    return ImageLoadHelper::saveTextureToPng(tex, dst);
}

std::vector<int> collectTopLevelIds(cocos2d::CCArray* levels, int songID, int maxCount,
    std::unordered_map<int, std::string>& namesOut) {
    std::vector<GJGameLevel*> matched;
    std::vector<GJGameLevel*> fallback;
    matched.reserve(maxCount);
    fallback.reserve(maxCount);

    if (levels) {
        for (auto* level : CCArrayExt<GJGameLevel*>(levels)) {
            if (!level || level->m_levelID <= 0) continue;
            fallback.push_back(level);
            if (level->m_songID == songID) {
                matched.push_back(level);
            }
        }
    }

    auto const sortByLikes = [](GJGameLevel* a, GJGameLevel* b) {
        return a->m_likes > b->m_likes;
    };

    auto& source = !matched.empty() ? matched : fallback;
    std::sort(source.begin(), source.end(), sortByLikes);

    std::vector<int> out;
    out.reserve(maxCount);
    for (auto* level : source) {
        if (static_cast<int>(out.size()) >= maxCount) break;
        int id = level->m_levelID;
        out.push_back(id);
        std::string name = level->m_levelName;
        if (!name.empty()) namesOut[id] = name;
    }
    return out;
}

// levels the game already knows (browsed, saved, downloaded) that use the song,
// most famous first, so we skip the server search when possible.
std::vector<int> collectLocalLevelIds(int songID, int maxCount,
    std::unordered_map<int, std::string>& namesOut) {
    auto* glm = GameLevelManager::get();
    if (!glm) return {};

    std::unordered_map<int, GJGameLevel*> byId;
    auto consider = [&](CCObject* obj) {
        auto* level = typeinfo_cast<GJGameLevel*>(obj);
        if (!level || level->m_levelID <= 0) return;
        if (level->m_songID == songID) byId.emplace(static_cast<int>(level->m_levelID), level);
    };

    for (auto* dict : {glm->m_onlineLevels, glm->m_downloadedLevels}) {
        if (!dict) continue;
        for (auto [key, obj] : CCDictionaryExt<std::string_view, CCObject>(dict)) consider(obj);
    }
    if (auto* saved = glm->getSavedLevels(false, 0)) {
        for (auto* obj : CCArrayExt<CCObject*>(saved)) consider(obj);
    }

    std::vector<GJGameLevel*> levels;
    levels.reserve(byId.size());
    for (auto& [id, level] : byId) levels.push_back(level);
    std::sort(levels.begin(), levels.end(), [](GJGameLevel* a, GJGameLevel* b) {
        if (a->m_downloads != b->m_downloads) return a->m_downloads > b->m_downloads;
        return a->m_likes > b->m_likes;
    });

    std::vector<int> out;
    for (auto* level : levels) {
        if (static_cast<int>(out.size()) >= maxCount) break;
        int id = level->m_levelID;
        out.push_back(id);
        std::string name = level->m_levelName;
        if (!name.empty()) namesOut[id] = name;
    }
    return out;
}

class SongCoverSearchNode : public CCNode, public LevelManagerDelegate {
public:
    static SongCoverSearchNode* create() {
        auto ret = new SongCoverSearchNode();
        if (ret && ret->init()) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool init() override {
        return CCNode::init();
    }

    ~SongCoverSearchNode() override {
        clearDelegate();
    }

    void beginSearch(int songID, bool customSong, std::string const& key) {
        m_songID = songID;
        m_customSong = customSong;
        m_pendingKey = key;
    }

    // only claim the global delegate slot when free; never restore a raw
    // pointer from another mod/layer that may already be gone.
    bool stealDelegate() {
        auto manager = GameLevelManager::get();
        if (!manager) return false;
        if (manager->m_levelManagerDelegate && manager->m_levelManagerDelegate != this) {
            return false;
        }
        manager->m_levelManagerDelegate = this;
        return true;
    }

    void clearDelegate() {
        if (auto manager = GameLevelManager::get()) {
            if (manager->m_levelManagerDelegate == this)
                manager->m_levelManagerDelegate = nullptr;
        }
    }

    bool isActiveDelegate() const {
        auto manager = GameLevelManager::get();
        return manager && manager->m_levelManagerDelegate == this;
    }

    void loadLevelsFinished(CCArray* levels, char const* key) override {
        handleLevels(levels, key);
    }

    void loadLevelsFailed(char const* key) override {
        handleFailure(key);
    }

    void loadLevelsFinished(CCArray* levels, char const* key, int) override {
        handleLevels(levels, key);
    }

    void loadLevelsFailed(char const* key, int) override {
        handleFailure(key);
    }

private:
    bool isCurrentKey(char const* key) const {
        if (!key) return false;
        if (m_pendingKey.empty()) return isActiveDelegate();
        return m_pendingKey == key;
    }

    void handleLevels(CCArray* levels, char const* key) {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!isCurrentKey(key) || !isActiveDelegate()) {
            coverlog::warn("[SongCoverCache] ignoring stale search result songID={} key={} pendingKey={}",
                m_songID, key ? key : "(null)", m_pendingKey);
            return;
        }
        clearDelegate();

        coverlog::info("[SongCoverCache] search finished songID={} customSong={} levels={} key={}",
            m_songID, m_customSong, levels ? levels->count() : 0, key ? key : "(null)");

        SongCoverCache::get().handleLevelSearchResult(m_songID, m_customSong, levels);
    }

    void handleFailure(char const* key) {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!isCurrentKey(key) || !isActiveDelegate()) return;
        clearDelegate();
        coverlog::warn("[SongCoverCache] search failed songID={} key={}",
            m_songID, key ? key : "(null)");
        SongCoverCache::get().handleLevelSearchFailed(m_songID);
    }

    int m_songID = 0;
    bool m_customSong = true;
    std::string m_pendingKey;
};

struct ThumbnailBatchState {
    int songID = 0;
    std::vector<int> levelIds;
    std::vector<int> savedLevelIds;
    std::vector<std::string> coverPaths;
    std::unordered_map<int, std::string> levelNames;
    std::shared_ptr<int> completed;
    int pendingCount = 0;
    bool fromLocal = false;
};

} // namespace

SongCoverCache& SongCoverCache::get() {
    // Heap-leaked so Ref<CCNode> never runs in atexit after Cocos2d teardown.
    static auto* instance = new SongCoverCache();
    return *instance;
}

double SongCoverCache::nowSeconds() const {
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()
    ).count();
}

bool SongCoverCache::isCooldownActive() const {
    return nowSeconds() < m_cooldownUntil;
}

void SongCoverCache::noteServerRateLimit() {
    m_cooldownUntil = nowSeconds() + kRateLimitCooldownSec;
    coverlog::warn("[SongCoverCache] pausing searches for {:.0f}s (rate limit)",
        kRateLimitCooldownSec);
}

std::filesystem::path SongCoverCache::getCoversDir() const {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "menu-music" / "song-covers";
}

std::filesystem::path SongCoverCache::getSongDir(int songID) const {
    return getCoversDir() / std::to_string(songID);
}

SongCoverCache::DiskCoverSnapshot SongCoverCache::readDiskCoverSnapshot(
    std::filesystem::path const& coversDir, int songID
) {
    DiskCoverSnapshot result;
    auto songDir = coversDir / std::to_string(songID);
    auto data = geode::utils::file::readString(paimon::paths::toSdkPath(songDir / "manifest.json"));
    if (data) {
        auto parsed = matjson::parse(data.unwrap());
        if (parsed && parsed.unwrap().isObject()) {
            auto const& root = parsed.unwrap();
            SongManifest manifest;
            if (root["levelIds"].isArray()) {
                for (auto const& item : root["levelIds"].asArray().unwrap())
                    if (auto id = item.asInt()) manifest.levelIds.push_back(static_cast<int>(id.unwrap()));
            }
            if (root["names"].isObject()) {
                for (auto const& [key, value] : root["names"]) {
                    auto id = geode::utils::numFromString<int>(key);
                    auto name = value.asString();
                    if (id && name) manifest.levelNames[id.unwrap()] = name.unwrap();
                }
            }
            if (root["files"].isArray()) {
                for (auto const& item : root["files"].asArray().unwrap()) {
                    auto file = item.asString();
                    if (!file) continue;
                    auto path = songDir / file.unwrap();
                    std::error_code ec;
                    if (std::filesystem::exists(path, ec) && !ec)
                        manifest.coverPaths.push_back(paimon::paths::toUtf8(path));
                }
            }
            if (!manifest.coverPaths.empty()) result.manifest = std::move(manifest);
        }
    }
    if (!result.manifest) {
        for (char const* extension : {".png", ".gif"}) {
            auto path = coversDir / fmt::format("{}{}", songID, extension);
            std::error_code ec;
            if (std::filesystem::exists(path, ec) && !ec) {
                result.legacyPaths.push_back(paimon::paths::toUtf8(path));
                break;
            }
        }
    }
    auto negative = geode::utils::file::readString(paimon::paths::toSdkPath(coversDir / "negative.json"));
    if (negative) {
        auto parsed = matjson::parse(negative.unwrap());
        if (parsed && parsed.unwrap().isObject())
            for (auto const& [key, value] : parsed.unwrap()) result.negativeEntries[key] = paimon::json::doubleOr(value, 0.0);
    }
    return result;
}

std::vector<std::string> SongCoverCache::peekCachedCoverPaths(int songID) const {
    auto manifest = m_manifestMemo.find(songID);
    if (manifest != m_manifestMemo.end() && manifest->second) return manifest->second->coverPaths;
    auto legacy = m_legacyMemo.find(songID);
    return legacy == m_legacyMemo.end() ? std::vector<std::string>{} : legacy->second;
}

std::vector<SongCoverCache::CoverEntry> SongCoverCache::peekCachedCoverEntries(int songID) const {
    auto manifest = m_manifestMemo.find(songID);
    if (manifest == m_manifestMemo.end() || !manifest->second) return {};
    // getCachedCoverEntries uses the already populated manifest; no file I/O.
    return getCachedCoverEntries(songID);
}

void SongCoverCache::finishCachedCoverLookup(int songID, std::uint64_t serial,
    std::optional<DiskCoverSnapshot> snapshot) {
    auto it = m_pendingDiskLookups.find(songID);
    if (it == m_pendingDiskLookups.end() || it->second.serial != serial) return;
    auto pending = std::move(it->second);
    m_pendingDiskLookups.erase(it);
    if (pending.version != m_manifestVersions[songID]) {
        // a new manifest won the race; issue a fresh lookup instead of applying
        // stale filesystem results or dropping callbacks.
        for (auto& callback : pending.callbacks) requestCachedCoversAsync(songID, std::move(callback));
        return;
    }
    if (snapshot) {
        m_manifestMemo[songID] = std::move(snapshot->manifest);
        m_legacyMemo[songID] = std::move(snapshot->legacyPaths);
        if (!m_negativeMemo) m_negativeMemo = std::move(snapshot->negativeEntries);
    } else {
        // a rejected/failed worker must not lead the UI back to synchronous I/O.
        if (!m_manifestMemo.contains(songID)) m_manifestMemo[songID] = std::nullopt;
        if (!m_legacyMemo.contains(songID)) m_legacyMemo[songID] = {};
        if (!m_negativeMemo) m_negativeMemo = std::unordered_map<std::string, double>{};
    }
    auto paths = peekCachedCoverPaths(songID);
    for (auto& callback : pending.callbacks) if (callback) callback(paths, !paths.empty());
}

void SongCoverCache::requestCachedCoversAsync(int songID, CoversCallback callback) {
    if (songID <= 0 || paimon::isRuntimeShuttingDown()) {
        if (callback) callback({}, false);
        return;
    }
    if (auto it = m_pendingDiskLookups.find(songID); it != m_pendingDiskLookups.end()) {
        if (callback) it->second.callbacks.push_back(std::move(callback));
        return;
    }
    PendingDiskLookup request;
    request.serial = ++m_diskLookupSerial;
    request.version = m_manifestVersions[songID];
    if (callback) request.callbacks.push_back(std::move(callback));
    auto serial = request.serial;
    m_pendingDiskLookups.emplace(songID, std::move(request));

    auto directory = getCoversDir();
    bool started = false;
    try {
        started = paimon::ThreadTracker::get().spawn([directory = std::move(directory), songID, serial] {
            std::optional<DiskCoverSnapshot> snapshot;
            try { snapshot = readDiskCoverSnapshot(directory, songID); } catch (...) {}
            if (paimon::isRuntimeShuttingDown()) return;
            Loader::get()->queueInMainThread([songID, serial, snapshot = std::move(snapshot)]() mutable {
                if (!paimon::isRuntimeShuttingDown()) SongCoverCache::get().finishCachedCoverLookup(songID, serial, std::move(snapshot));
            });
        });
    } catch (...) {}
    if (!started) {
        finishCachedCoverLookup(songID, serial, std::nullopt);
    }
}

void SongCoverCache::validateCoverPathsAsync(std::vector<std::string> paths, CoversCallback callback) {
    if (!callback) return;
    if (paths.empty() || paimon::isRuntimeShuttingDown()) { callback({}, false); return; }
    auto ready = std::make_shared<CoversCallback>(std::move(callback));
    bool started = false;
    try {
        started = paimon::ThreadTracker::get().spawn([paths = std::move(paths), ready]() mutable {
            std::vector<std::string> valid;
            for (auto const& path : paths) {
                try {
                    std::error_code ec;
                    if (!path.empty() && std::filesystem::exists(paimon::assets::pathFromUtf8(path), ec) && !ec) valid.push_back(path);
                } catch (...) {}
            }
            if (paimon::isRuntimeShuttingDown()) return;
            Loader::get()->queueInMainThread([ready, valid = std::move(valid)] {
                if (!paimon::isRuntimeShuttingDown() && *ready) (*ready)(valid, !valid.empty());
            });
        });
    } catch (...) {}
    if (!started) (*ready)({}, false);
}

bool SongCoverCache::loadManifest(int songID, SongManifest& out) const {
    if (auto memo = m_manifestMemo.find(songID); memo != m_manifestMemo.end()) {
        if (!memo->second) {
            out = {};
            return false;
        }
        out = *memo->second;
        return true;
    }

    out = {};
    auto manifestPath = getSongDir(songID) / "manifest.json";
    std::error_code ec;
    if (!std::filesystem::exists(manifestPath, ec) || ec) {
        if (m_loggedMissingManifests.insert(songID).second) {
            coverlog::info("[SongCoverCache] manifest missing songID={} path={}",
                songID, paimon::paths::toUtf8(manifestPath));
        }
        m_manifestMemo[songID] = std::nullopt;
        return false;
    }

    auto data = geode::utils::file::readString(paimon::paths::toSdkPath(manifestPath));
    if (!data) {
        coverlog::warn("[SongCoverCache] manifest unreadable songID={} path={}",
            songID, paimon::paths::toUtf8(manifestPath));
        m_manifestMemo[songID] = std::nullopt;
        return false;
    }

    auto parsed = matjson::parse(data.unwrap());
    if (!parsed.isOk()) {
        coverlog::warn("[SongCoverCache] manifest parse error songID={}", songID);
        m_manifestMemo[songID] = std::nullopt;
        return false;
    }

    auto root = parsed.unwrap();
    if (root.contains("levelIds") && root["levelIds"].isArray()) {
        for (auto const& item : root["levelIds"].asArray().unwrap()) {
            if (auto id = item.asInt()) {
                out.levelIds.push_back(static_cast<int>(id.unwrap()));
            }
        }
    }

    if (root.contains("names") && root["names"].isObject()) {
        for (auto const& [key, value] : root["names"]) {
            if (auto name = value.asString()) {
                if (auto id = geode::utils::numFromString<int>(key); id.isOk()) {
                    out.levelNames[id.unwrap()] = name.unwrap();
                }
            }
        }
    }

    if (root.contains("files") && root["files"].isArray()) {
        for (auto const& item : root["files"].asArray().unwrap()) {
            if (auto file = item.asString()) {
                auto path = getSongDir(songID) / file.unwrap();
                if (std::filesystem::exists(path, ec) && !ec) {
                    out.coverPaths.push_back(paimon::paths::toUtf8(path));
                }
            }
        }
    }

    if (out.coverPaths.empty()) {
        coverlog::warn("[SongCoverCache] manifest has no valid files songID={} levelIds={}",
            songID, out.levelIds.size());
        m_manifestMemo[songID] = std::nullopt;
        return false;
    }
    m_manifestMemo[songID] = out;
    return true;
}

void SongCoverCache::saveManifest(
    int songID,
    std::vector<int> const& levelIds,
    std::vector<std::string> const& coverPaths,
    std::unordered_map<int, std::string> const& levelNames
) const {
    std::error_code ec;
    std::filesystem::create_directories(getSongDir(songID), ec);

    matjson::Value root = matjson::Value::object();
    auto levelArr = matjson::Value::array();
    for (int id : levelIds) levelArr.push(id);
    root["levelIds"] = levelArr;

    auto fileArr = matjson::Value::array();
    for (auto const& fullPath : coverPaths) {
        fileArr.push(paimon::paths::toUtf8(
            paimon::assets::pathFromUtf8(fullPath).filename()));
    }
    root["files"] = fileArr;

    auto nameObj = matjson::Value::object();
    for (int id : levelIds) {
        auto it = levelNames.find(id);
        if (it != levelNames.end() && !it->second.empty()) {
            nameObj[std::to_string(id)] = it->second;
        }
    }
    root["names"] = nameObj;

    // invalidate in-flight reads before publishing the newly persisted manifest.
    ++m_manifestVersions[songID];
    bool saved = paimon::file::writeAtomically(getSongDir(songID) / "manifest.json", root.dump());
    m_manifestMemo.erase(songID);
    m_legacyMemo.erase(songID);
    if (saved) m_manifestMemo[songID] = SongManifest{levelIds, coverPaths, levelNames};
}

bool SongCoverCache::hasCachedCovers(int songID) const {
    return !getCachedCoverPaths(songID).empty();
}

std::vector<std::string> SongCoverCache::getCachedCoverPaths(int songID) const {
    if (songID <= 0) return {};

    SongManifest manifest;
    if (loadManifest(songID, manifest)) {
        return manifest.coverPaths;
    }

    if (auto memo = m_legacyMemo.find(songID); memo != m_legacyMemo.end()) return memo->second;
    std::vector<std::string> legacy;
    std::error_code ec;
    for (bool isGif : {false, true}) {
        auto ext = isGif ? ".gif" : ".png";
        auto path = getCoversDir() / fmt::format("{}{}", songID, ext);
        if (std::filesystem::exists(path, ec) && !ec) {
            legacy.push_back(paimon::paths::toUtf8(path));
            m_legacyMemo[songID] = legacy;
            return legacy;
        }
    }
    m_legacyMemo[songID] = {};
    return {};
}

std::vector<SongCoverCache::CoverEntry> SongCoverCache::getCachedCoverEntries(int songID) const {
    if (songID <= 0) return {};

    SongManifest manifest;
    if (!loadManifest(songID, manifest)) return {};

    std::vector<CoverEntry> out;
    out.reserve(manifest.coverPaths.size());
    for (auto const& path : manifest.coverPaths) {
        CoverEntry entry;
        entry.path = path;
        // cover files are "<levelID>.png"/".gif"; recover the id from the stem.
        auto stem = paimon::paths::toUtf8(paimon::assets::pathFromUtf8(path).stem());
        if (auto id = geode::utils::numFromString<int>(stem); id.isOk()) {
            entry.levelID = id.unwrap();
            auto it = manifest.levelNames.find(entry.levelID);
            if (it != manifest.levelNames.end()) entry.name = it->second;
        }
        out.push_back(std::move(entry));
    }
    return out;
}

std::filesystem::path SongCoverCache::negativeCachePath() const {
    return getCoversDir() / "negative.json";
}

void SongCoverCache::loadNegativeMemo() const {
    m_negativeMemo = std::unordered_map<std::string, double>{};
    auto data = geode::utils::file::readString(paimon::paths::toSdkPath(negativeCachePath()));
    if (!data) return;
    auto parsed = matjson::parse(data.unwrap());
    if (!parsed.isOk() || !parsed.unwrap().isObject()) return;
    for (auto const& [key, value] : parsed.unwrap()) {
        (*m_negativeMemo)[key] = paimon::json::doubleOr(value, 0.0);
    }
}

bool SongCoverCache::isNegativelyCached(int songID) const {
    if (!m_negativeMemo) loadNegativeMemo();
    auto it = m_negativeMemo->find(std::to_string(songID));
    if (it == m_negativeMemo->end()) return false;
    double const nowUnix = std::chrono::duration<double>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return (nowUnix - it->second) < kNegativeTtlSec;
}

void SongCoverCache::markNegative(int songID) const {
    if (!m_negativeMemo) loadNegativeMemo();
    double const nowUnix = std::chrono::duration<double>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    (*m_negativeMemo)[std::to_string(songID)] = nowUnix;

    matjson::Value root = matjson::Value::object();
    for (auto const& [key, when] : *m_negativeMemo) {
        root[key] = when;
    }

    // atomic write (also creates the dir): a torn negative-cache must not
    // wedge "no covers" state across restarts.
    paimon::file::writeAtomically(negativeCachePath(), root.dump());
}

void SongCoverCache::ensureSearchNode() {
    if (m_searchNode) return;
    auto* node = SongCoverSearchNode::create();
    if (!node) return;
    m_searchNode = node;
}

void SongCoverCache::cancelDebounce() {
    m_debounceGeneration.fetch_add(1, std::memory_order_acq_rel);
    m_debouncePending = false;
}

void SongCoverCache::scheduleDebouncedFlush(float delaySec) {
    m_debouncePending = true;
    auto const generation = m_debounceGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    auto const targetSong = m_targetSongID;
    coverlog::info("[SongCoverCache] debounce scheduled {:.1f}s gen={} songID={}",
        delaySec, generation, targetSong);

    paimon::scheduleMainThreadDelay(delaySec, [generation, targetSong]() {
        auto& cache = SongCoverCache::get();
        if (generation != cache.m_debounceGeneration.load(std::memory_order_acquire)) {
            coverlog::info("[SongCoverCache] debounce cancelled gen={} (current={})",
                generation, cache.m_debounceGeneration.load(std::memory_order_acquire));
            return;
        }
        cache.m_debouncePending = false;
        coverlog::info("[SongCoverCache] debounce fired gen={} songID={}", generation, targetSong);
        cache.flushDeferredRequests();
    });
}

void SongCoverCache::abortActiveWork() {
    if (auto* node = static_cast<SongCoverSearchNode*>(m_searchNode.data())) {
        node->clearDelegate();
    }
    m_searchInFlight = false;
}

void SongCoverCache::requestCovers(int songID, CoversCallback callback) {
    if (songID <= 0) {
        coverlog::warn("[SongCoverCache] requestCovers rejected: invalid songID={}", songID);
        if (callback) callback({}, false);
        return;
    }

    if (auto cached = getCachedCoverPaths(songID); !cached.empty()) {
        coverlog::info("[SongCoverCache] disk cache hit songID={} covers={}", songID, cached.size());
        if (callback) callback(cached, true);
        return;
    }

    if (isNegativelyCached(songID)) {
        coverlog::info("[SongCoverCache] negative cache hit songID={}, skipping search", songID);
        if (callback) callback({}, false);
        return;
    }

    if (paimon::isRuntimeShuttingDown()) {
        coverlog::warn("[SongCoverCache] requestCovers skipped songID={}: runtime shutting down", songID);
        return;
    }
    if (isCooldownActive()) {
        coverlog::warn("[SongCoverCache] requestCovers skipped songID={}: rate-limit cooldown ({:.0f}s left)",
            songID, m_cooldownUntil - nowSeconds());
        if (callback) callback({}, false);
        return;
    }

    int const previousSongID = m_targetSongID;
    bool const songChanged = previousSongID != songID;
    if (callback) {
        m_deferredCallbacks[songID].push_back(std::move(callback));
    }
    m_targetSongID = songID;

    if (songChanged) {
        coverlog::info("[SongCoverCache] song changed {} -> {}, debouncing {:.1f}s",
            previousSongID, songID, kDebounceSec);
        std::vector<CoversCallback> discarded;
        for (auto it = m_deferredCallbacks.begin(); it != m_deferredCallbacks.end(); ) {
            if (it->first != songID) {
                std::move(it->second.begin(), it->second.end(), std::back_inserter(discarded));
                it = m_deferredCallbacks.erase(it);
            } else {
                ++it;
            }
        }
        auto discardedQueue = std::move(m_queue);
        m_queue.clear();
        abortActiveWork();
        for (auto& cb : discarded) {
            if (cb) cb({}, false);
        }
        for (auto& batch : discardedQueue) {
            dispatchCallbacks(batch, {}, false);
        }
        scheduleDebouncedFlush(kDebounceSec);
        return;
    }

    if (!m_debouncePending) {
        coverlog::info("[SongCoverCache] same songID={}, scheduling debounce", songID);
        scheduleDebouncedFlush(kDebounceSec);
    }
}

void SongCoverCache::flushDeferredRequests() {
    m_debouncePending = false;

    if (paimon::isRuntimeShuttingDown()) {
        coverlog::warn("[SongCoverCache] flushDeferredRequests aborted: shutting down");
        return;
    }
    if (isCooldownActive()) {
        coverlog::warn("[SongCoverCache] flushDeferredRequests aborted: cooldown ({:.0f}s left)",
            m_cooldownUntil - nowSeconds());
        if (auto it = m_deferredCallbacks.find(m_targetSongID); it != m_deferredCallbacks.end()) {
            auto callbacks = std::move(it->second);
            m_deferredCallbacks.erase(it);
            for (auto& cb : callbacks) {
                if (cb) cb({}, false);
            }
        }
        return;
    }

    double const now = nowSeconds();
    if (now < m_nextSearchAllowedAt) {
        coverlog::info("[SongCoverCache] waiting search gap {:.1f}s before songID={}",
            m_nextSearchAllowedAt - now, m_targetSongID);
        scheduleDebouncedFlush(static_cast<float>(m_nextSearchAllowedAt - now));
        return;
    }

    int const songID = m_targetSongID;
    if (songID <= 0) return;

    if (auto cached = getCachedCoverPaths(songID); !cached.empty()) {
        std::vector<CoversCallback> cbs;
        if (auto it = m_deferredCallbacks.find(songID); it != m_deferredCallbacks.end()) {
            cbs = std::move(it->second);
            m_deferredCallbacks.erase(it);
        }
        for (auto& cb : cbs) {
            if (cb) cb(cached, true);
        }
        return;
    }

    auto deferredIt = m_deferredCallbacks.find(songID);
    if (deferredIt == m_deferredCallbacks.end() || deferredIt->second.empty()) {
        for (auto& batch : m_queue) {
            if (batch.songID == songID) {
                coverlog::info(
                    "[SongCoverCache] flushDeferredRequests: pumping queued batch songID={}",
                    songID
                );
                pumpQueue();
                return;
            }
        }
        coverlog::info("[SongCoverCache] flushDeferredRequests: no callbacks for songID={}", songID);
        return;
    }

    for (auto& batch : m_queue) {
        if (batch.songID == songID) {
            auto& dst = batch.callbacks;
            auto& src = deferredIt->second;
            dst.insert(dst.end(),
                std::make_move_iterator(src.begin()),
                std::make_move_iterator(src.end()));
            deferredIt->second.clear();
            pumpQueue();
            return;
        }
    }

    PendingBatch batch;
    batch.songID = songID;
    batch.callbacks = std::move(deferredIt->second);
    m_deferredCallbacks.erase(deferredIt);

    auto discardedQueue = std::move(m_queue);
    m_queue.clear();
    for (auto& old : discardedQueue) {
        dispatchCallbacks(old, {}, false);
    }
    m_queue.push_back(std::move(batch));

    coverlog::info("[SongCoverCache] debounced level search for songID={}", songID);
    pumpQueue();
}

void SongCoverCache::cancelPending(int songID) {
    m_pendingDiskLookups.erase(songID);
    m_deferredCallbacks.erase(songID);
    if (m_targetSongID == songID) {
        m_targetSongID = 0;
        cancelDebounce();
    }
    m_queue.erase(
        std::remove_if(m_queue.begin(), m_queue.end(),
            [&](PendingBatch const& b) { return b.songID == songID; }),
        m_queue.end()
    );
}

void SongCoverCache::cancelAllPending() {
    cancelDebounce();
    if (auto* node = static_cast<SongCoverSearchNode*>(m_searchNode.data())) {
        node->clearDelegate();
    }
    m_targetSongID = 0;
    m_debouncePending = false;
    m_deferredCallbacks.clear();
    m_pendingDiskLookups.clear();
    m_queue.clear();
    m_searchInFlight = false;
}

void SongCoverCache::cleanup() {
    cancelAllPending();
}

void SongCoverCache::dispatchCallbacks(
    PendingBatch& batch,
    std::vector<std::string> const& coverPaths,
    bool success
) {
    auto callbacks = std::move(batch.callbacks);
    for (auto& cb : callbacks) {
        if (cb) cb(coverPaths, success);
    }
}

void SongCoverCache::finishRequest(
    int songID,
    std::vector<std::string> const& coverPaths,
    bool success
) {
    m_searchInFlight = false;

    if (success) {
        coverlog::info("[SongCoverCache] finishRequest OK songID={} covers={}", songID, coverPaths.size());
    } else {
        coverlog::warn("[SongCoverCache] finishRequest FAILED songID={}", songID);
    }

    auto it = std::find_if(m_queue.begin(), m_queue.end(),
        [&](PendingBatch const& b) { return b.songID == songID; });
    if (it != m_queue.end()) {
        dispatchCallbacks(*it, coverPaths, success);
        m_queue.erase(it);
    } else {
        coverlog::warn("[SongCoverCache] finishRequest: no queue batch for songID={}", songID);
    }

    if (!isCooldownActive() && !m_queue.empty()) {
        double const now = nowSeconds();
        if (now < m_nextSearchAllowedAt) {
            scheduleDebouncedFlush(static_cast<float>(m_nextSearchAllowedAt - now));
        } else {
            pumpQueue();
        }
    }
}

void SongCoverCache::handleLevelSearchFailed(int songID) {
    noteServerRateLimit();
    abortActiveWork();
    m_deferredCallbacks.clear();
    cancelDebounce();
    finishRequest(songID, {}, false);
}

void SongCoverCache::pumpQueue() {
    if (m_searchInFlight) {
        coverlog::info("[SongCoverCache] pumpQueue blocked: search in flight");
        return;
    }
    if (m_queue.empty()) return;
    if (paimon::isRuntimeShuttingDown()) return;
    if (isCooldownActive()) {
        coverlog::warn("[SongCoverCache] pumpQueue blocked: cooldown");
        auto discarded = std::move(m_queue);
        m_queue.clear();
        for (auto& batch : discarded) {
            dispatchCallbacks(batch, {}, false);
        }
        return;
    }

    double const now = nowSeconds();
    if (now < m_nextSearchAllowedAt) {
        scheduleDebouncedFlush(static_cast<float>(m_nextSearchAllowedAt - now));
        return;
    }

    ensureSearchNode();
    auto* searchNode = static_cast<SongCoverSearchNode*>(m_searchNode.data());
    if (!searchNode) {
        coverlog::warn("[SongCoverCache] pumpQueue: search node unavailable");
        auto failed = m_queue.front();
        finishRequest(failed.songID, {}, false);
        return;
    }

    auto& batch = m_queue.front();
    if (batch.songID != m_targetSongID) {
        coverlog::warn("[SongCoverCache] pumpQueue: batch songID={} != target={}",
            batch.songID, m_targetSongID);
        finishRequest(batch.songID, {}, false);
        return;
    }

    if (auto cached = getCachedCoverPaths(batch.songID); !cached.empty()) {
        coverlog::info("[SongCoverCache] pumpQueue disk hit songID={}", batch.songID);
        finishRequest(batch.songID, cached, true);
        return;
    }

    if (!batch.localTried) {
        batch.localTried = true;
        std::unordered_map<int, std::string> names;
        auto localIds = collectLocalLevelIds(batch.songID, kMaxLevelsPerSong, names);
        if (!localIds.empty()) {
            coverlog::info("[SongCoverCache] local levels songID={} candidates={}",
                batch.songID, localIds.size());
            m_searchInFlight = true;
            loadThumbnailsForLevels(batch.songID, localIds, std::move(names), true);
            return;
        }
    }

    if (batch.searchAttempt >= kMaxSearchAttempts) {
        coverlog::warn("[SongCoverCache] max search attempts reached songID={}", batch.songID);
        finishRequest(batch.songID, {}, false);
        return;
    }

    const bool customSong = shouldUseCustomSongFilter(batch.songID, batch.searchAttempt);
    auto* searchObj = makeSongSearchObject(batch.songID, customSong);
    if (!searchObj) {
        coverlog::warn("[SongCoverCache] makeSongSearchObject failed songID={}", batch.songID);
        finishRequest(batch.songID, {}, false);
        return;
    }

    auto key = searchObj->getKey();
    batch.searchKey = key ? key : "";
    if (batch.searchKey.empty()) {
        coverlog::warn("[SongCoverCache] empty search key songID={} attempt={}",
            batch.songID, batch.searchAttempt);
        finishRequest(batch.songID, {}, false);
        return;
    }

    auto* manager = GameLevelManager::get();
    if (!manager) {
        coverlog::warn("[SongCoverCache] GameLevelManager unavailable songID={}", batch.songID);
        finishRequest(batch.songID, {}, false);
        return;
    }

    coverlog::info("[SongCoverCache] RobTop search songID={} attempt={} customSong={} key={}",
        batch.songID, batch.searchAttempt, customSong, batch.searchKey);

    if (auto* cached = manager->getStoredOnlineLevels(searchObj->getKey())) {
        std::unordered_map<int, std::string> names;
        auto levelIds = collectTopLevelIds(cached, batch.songID, kMaxLevelsPerSong, names);
        coverlog::info("[SongCoverCache] GLM session cache hit songID={} levels={} matchedIds={}",
            batch.songID, cached->count(), levelIds.size());
        if (!levelIds.empty()) {
            m_searchInFlight = true;
            loadThumbnailsForLevels(batch.songID, levelIds, std::move(names));
            return;
        }
        coverlog::warn("[SongCoverCache] GLM session cache empty after filter songID={}", batch.songID);
    }

    searchNode->beginSearch(batch.songID, customSong, batch.searchKey);
    if (!searchNode->stealDelegate()) {
        coverlog::warn("[SongCoverCache] GameLevelManager delegate busy songID={}", batch.songID);
        finishRequest(batch.songID, {}, false);
        return;
    }
    m_searchInFlight = true;
    m_nextSearchAllowedAt = now + kMinSearchGapSec;
    manager->getOnlineLevels(searchObj);
}

void SongCoverCache::handleLevelSearchResult(
    int songID,
    bool customSong,
    cocos2d::CCArray* levels
) {
    auto it = std::find_if(m_queue.begin(), m_queue.end(),
        [&](PendingBatch const& b) { return b.songID == songID; });
    if (it == m_queue.end() || songID != m_targetSongID) {
        coverlog::warn("[SongCoverCache] stale search result songID={} target={} inQueue={}",
            songID, m_targetSongID, it != m_queue.end());
        m_searchInFlight = false;
        return;
    }

    std::unordered_map<int, std::string> names;
    auto levelIds = collectTopLevelIds(levels, songID, kMaxLevelsPerSong, names);
    coverlog::info("[SongCoverCache] collectTopLevelIds songID={} rawLevels={} selected={}",
        songID, levels ? levels->count() : 0, levelIds.size());
    if (levelIds.empty()) {
        it->searchAttempt++;
        coverlog::warn("[SongCoverCache] no levels for songID={} attempt={}/{} customSong={}",
            songID, it->searchAttempt, kMaxSearchAttempts, customSong);
        if (it->searchAttempt < kMaxSearchAttempts && !isCooldownActive()) {
            m_searchInFlight = false;
            m_nextSearchAllowedAt = nowSeconds() + kMinSearchGapSec;
            scheduleDebouncedFlush(kMinSearchGapSec);
            return;
        }
        markNegative(songID);
        finishRequest(songID, {}, false);
        return;
    }

    loadThumbnailsForLevels(songID, levelIds, std::move(names));
}

void SongCoverCache::loadThumbnailsForLevels(int songID, std::vector<int> const& levelIds,
    std::unordered_map<int, std::string> levelNames, bool fromLocal) {
    if (songID != m_targetSongID || levelIds.empty()) {
        finishRequest(songID, {}, false);
        return;
    }

    ensureSearchNode();
    Ref<CCNode> keepAlive = m_searchNode;

    auto state = std::make_shared<ThumbnailBatchState>();
    state->songID = songID;
    state->levelIds = levelIds;
    state->levelNames = std::move(levelNames);
    state->completed = std::make_shared<int>(0);
    state->pendingCount = static_cast<int>(levelIds.size());
    state->fromLocal = fromLocal;

    coverlog::info("[SongCoverCache] fetching {} thumbnails by level ID for songID={}",
        state->pendingCount, songID);

    ThumbnailLoader::get().prefetchLevels(levelIds, ThumbnailLoader::PriorityHero);

    for (int levelID : levelIds) {
        ThumbnailLoader::get().requestLoad(
            levelID,
            std::to_string(levelID),
            [this, state, levelID, keepAlive](CCTexture2D* tex, bool success) {
                if (paimon::isRuntimeShuttingDown() || state->songID != m_targetSongID) {
                    if (++(*state->completed) >= state->pendingCount) {
                        finishRequest(state->songID, state->coverPaths, !state->coverPaths.empty());
                    }
                    return;
                }

                if (success) {
                    if (persistLevelCover(state->songID, levelID, tex)) {
                        auto path = paimon::paths::toUtf8(
                            getSongDir(state->songID) / fmt::format("{}.png", levelID));
                        std::error_code ec;
                        if (!std::filesystem::exists(paimon::assets::pathFromUtf8(path), ec) || ec) {
                            auto gifPath = getSongDir(state->songID) / fmt::format("{}.gif", levelID);
                            if (std::filesystem::exists(gifPath, ec) && !ec) {
                                path = paimon::paths::toUtf8(gifPath);
                            }
                        }
                        if (std::filesystem::exists(paimon::assets::pathFromUtf8(path), ec) && !ec) {
                            state->savedLevelIds.push_back(levelID);
                            state->coverPaths.push_back(path);
                            coverlog::info("[SongCoverCache] persisted cover levelID={} songID={}",
                                levelID, state->songID);
                        } else {
                            coverlog::warn("[SongCoverCache] persist ok but file missing levelID={} songID={}",
                                levelID, state->songID);
                        }
                    } else {
                        coverlog::warn("[SongCoverCache] persist failed levelID={} songID={} tex={}",
                            levelID, state->songID, tex ? "ok" : "null");
                    }
                } else {
                    coverlog::warn("[SongCoverCache] thumbnail load failed levelID={} songID={}",
                        levelID, state->songID);
                }

                if (++(*state->completed) >= state->pendingCount) {
                    if (state->coverPaths.empty() && state->fromLocal
                        && state->songID == m_targetSongID) {
                        coverlog::info("[SongCoverCache] no local thumbnail songID={}, searching server",
                            state->songID);
                        m_searchInFlight = false;
                        pumpQueue();
                        return;
                    }
                    if (!state->coverPaths.empty()) {
                        saveManifest(state->songID, state->savedLevelIds, state->coverPaths,
                            state->levelNames);
                    } else {
                        markNegative(state->songID);
                    }
                    coverlog::info("[SongCoverCache] saved {} covers for songID={}",
                        state->coverPaths.size(), state->songID);
                    finishRequest(state->songID, state->coverPaths, !state->coverPaths.empty());
                }
            },
            ThumbnailLoader::PriorityHero,
            false,
            ThumbnailLoader::Quality::Small
        );
    }
}

} // namespace paimon::menumusic
