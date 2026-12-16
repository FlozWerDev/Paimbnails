#include "../../../utils/FilesystemPath.hpp"
#include "LocalThumbs.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include "../../../utils/ThreadTracker.hpp"
#include <unordered_set>
#include <thread>
#include "../../../core/QualityConfig.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/LocalAssetStore.hpp"
#include "../../auto-preview/services/AutoPreviewStore.hpp"

using namespace geode::prelude;

namespace {
#pragma pack(push, 1)
struct RGBHeader {
    uint32_t width;
    uint32_t height;
};
#pragma pack(pop)
constexpr uint64_t kMaxRgbPixels = 16ull * 1024 * 1024;

bool readRgbHeader(std::ifstream& in, RGBHeader& head, size_t& rgbBytes) {
    if (!in.read(reinterpret_cast<char*>(&head), sizeof(head))) return false;
    uint64_t const pixels = static_cast<uint64_t>(head.width) * head.height;
    if (!head.width || !head.height || head.width > 16384 || head.height > 16384 || pixels > kMaxRgbPixels) return false;

    rgbBytes = static_cast<size_t>(pixels * 3);
    auto const start = in.tellg();
    in.seekg(0, std::ios::end);
    auto const remaining = in.tellg() - start;
    in.seekg(start);
    return in && remaining >= static_cast<std::streamoff>(rgbBytes);
}
}

LocalThumbs::LocalThumbs() = default;

void LocalThumbs::initCache() {
    struct InitGuard {
        LocalThumbs* self;
        ~InitGuard() {
            {
                std::lock_guard<std::mutex> lock(self->m_initMutex);
                self->m_cacheInitialized.store(true, std::memory_order_release);
            }
            self->m_initCv.notify_all();
        }
    } guard{this};

    log::info("[LocalThumbs] initCache: scanning local thumbnails");

    std::unordered_set<int32_t> available;
    std::unordered_set<int32_t> allIds;

    auto parseLevelID = [](std::string const& stem) -> int32_t {
        if (auto res = geode::utils::numFromString<int32_t>(stem); res.isOk()) {
            return res.unwrap();
        }
        auto underscorePos = stem.find_last_of('_');
        if (underscorePos == std::string::npos) return 0;
        auto idPart = stem.substr(0, underscorePos);
        auto suffix = stem.substr(underscorePos + 1);
        if (!geode::utils::numFromString<int>(suffix).isOk()) return 0;
        return geode::utils::numFromString<int32_t>(idPart).unwrapOr(0);
    };

    auto scan = [&](std::filesystem::path const& baseDir, bool migrateLegacy) {
        std::error_code ec;
        if (!std::filesystem::exists(baseDir, ec)) return;
        for (std::filesystem::directory_iterator paimonDirIt(baseDir, ec), paimonDirEnd;
             !ec && paimonDirIt != paimonDirEnd; paimonDirIt.increment(ec)) {
            if (m_shuttingDown.load(std::memory_order_relaxed)) return;
            auto const& entry = *paimonDirIt;
            std::error_code fileEc;
            if (!entry.is_regular_file(fileEc) || fileEc) continue;

            auto ext = geode::utils::string::toLower(
                paimon::paths::toUtf8(entry.path().extension()));
            if (ext != ".rgb" && ext != ".png" && ext != ".webp" && ext != ".jpg") continue;

            int32_t levelID = parseLevelID(paimon::paths::toUtf8(entry.path().stem()));
            if (levelID <= 0) continue;
            if (ext == ".rgb") {
                if (migrateLegacy) migrateLegacyFile(levelID, entry.path());
                available.insert(levelID);
            }
            allIds.insert(levelID);
        }
    };

    scan(dir(), true);
    scan(paimon::quality::cacheDir(), false);

    log::info("[LocalThumbs] initCache: found {} levels", available.size());
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_availableLevels.insert(available.begin(), available.end());
        bool changed = false;
        for (auto id : allIds) {
            if (std::find(m_allLevelIds.begin(), m_allLevelIds.end(), id) == m_allLevelIds.end()) {
                m_allLevelIds.push_back(id);
                changed = true;
            }
        }
        if (changed || !m_allLevelIdsSnapshot) {
            m_allLevelIdsSnapshot = std::make_shared<const std::vector<int32_t>>(m_allLevelIds);
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_initMutex);
        m_cacheInitialized.store(true, std::memory_order_release);
    }
    m_initCv.notify_all();
}

namespace {
std::atomic<bool> s_localThumbsInitialized{false};
} // namespace

bool LocalThumbs::isInitialized() {
    return s_localThumbsInitialized.load(std::memory_order_acquire);
}

LocalThumbs& LocalThumbs::get() {
    // leaked on purpose: un-awaited initcache would race destruction (shutdown owns teardown).
    static auto* inst = new LocalThumbs();

    static std::once_flag loadFlag;
    static std::once_flag initFlag;
    std::call_once(loadFlag, [&]() {
        inst->loadMappings();
        s_localThumbsInitialized.store(true, std::memory_order_release);
    });
    std::call_once(initFlag, [&]() {
        LocalThumbs* self = inst;
        bool started = paimon::ThreadTracker::get().spawn([self]() {
            geode::utils::thread::setName("PaimonLocalThumbs");
            self->initCache();
        });
        // rejected spawn in shutdown: nobody would set initialized, and shutdown would burn its timeout on a never-ran thread.
        if (!started) {
            {
                std::lock_guard<std::mutex> lock(self->m_initMutex);
                self->m_cacheInitialized.store(true, std::memory_order_release);
            }
            self->m_initCv.notify_all();
        }
    });
    return *inst;
}

$on_mod(Loaded) {
    LocalThumbs::get();
}

std::filesystem::path LocalThumbs::dir() const {
    static std::filesystem::path const cached = [] {
        auto d = paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "thumbnails";
        std::error_code ecDir;
        if (!std::filesystem::exists(d, ecDir)) {
            std::error_code createEc;
            std::filesystem::create_directories(d, createEc);
            if (createEc) {
                log::error("no se pudo crear la carpeta thumbnails: {}", createEc.message());
            } else {
                log::debug("carpeta thumbnails lista en: {}", paimon::paths::toUtf8(d));
            }
        }
        return d;
    }();
    return cached;
}

bool LocalThumbs::has(int32_t levelID) const {
    if (getThumbPath(levelID).has_value()) return true;
    return paimon::autopreview::AutoPreviewStore::get().has(levelID);
}

std::optional<std::string> LocalThumbs::getThumbPath(int32_t levelID) const {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_cacheInitialized.load(std::memory_order_acquire)) {
            if (m_availableLevels.find(levelID) == m_availableLevels.end()) {
                return std::nullopt;
            }
        }
    }

    auto d = dir();
    int maxIdx = -1;
    std::error_code ec;
    for (int i = 0; i < MAX_THUMBS_PER_LEVEL; ++i) {
        auto p = d / (std::to_string(levelID) + "_" + std::to_string(i) + ".rgb");
        if (std::filesystem::exists(p, ec)) {
            maxIdx = i;
        } else {
            break;
        }
    }

    if (maxIdx >= 0) {
        auto p = d / (std::to_string(levelID) + "_" + std::to_string(maxIdx) + ".rgb");
        return paimon::paths::toUtf8(p);
    }

    auto legacyPath = d / (std::to_string(levelID) + ".rgb");
    if (std::filesystem::exists(legacyPath, ec)) {
        return paimon::paths::toUtf8(legacyPath);
    }

    return std::nullopt;
}

std::optional<std::string> LocalThumbs::getThumbPathByIndex(int32_t levelID, int index) const {
    if (index < 0 || index >= MAX_THUMBS_PER_LEVEL) return std::nullopt;
    auto p = dir() / (std::to_string(levelID) + "_" + std::to_string(index) + ".rgb");
    std::error_code ec;
    if (std::filesystem::exists(p, ec)) {
        return paimon::paths::toUtf8(p);
    }
    return std::nullopt;
}

std::vector<std::string> LocalThumbs::getAllThumbPaths(int32_t levelID) const {
    std::vector<std::string> paths;
    auto d = dir();
    std::error_code ec;
    for (int i = 0; i < MAX_THUMBS_PER_LEVEL; ++i) {
        auto p = d / (std::to_string(levelID) + "_" + std::to_string(i) + ".rgb");
        if (std::filesystem::exists(p, ec)) {
            paths.push_back(paimon::paths::toUtf8(p));
        } else {
            break;
        }
    }
    return paths;
}

int LocalThumbs::getThumbCount(int32_t levelID) const {
    return static_cast<int>(getAllThumbPaths(levelID).size());
}

std::optional<std::string> LocalThumbs::findAnyThumbnail(int32_t levelID) const {
    {
        std::lock_guard<std::mutex> lock(m_lookupMutex);
        auto it = m_lookupCache.find(levelID);
        if (it != m_lookupCache.end()) {
            return it->second.path;
        }
    }

    auto store = [this, levelID](std::optional<std::string> value) -> std::optional<std::string> {
        std::lock_guard<std::mutex> lock(m_lookupMutex);
        if (m_lookupCache.size() >= MAX_LOOKUP_CACHE_ENTRIES &&
            m_lookupCache.find(levelID) == m_lookupCache.end()) {
            m_lookupCache.clear();
        }
        m_lookupCache[levelID] = LookupEntry{value};
        return value;
    };

    auto rgbPath = getThumbPath(levelID);
    if (rgbPath) return store(rgbPath);

    bool skipThumbDir = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_cacheInitialized.load(std::memory_order_acquire) &&
            m_availableLevels.find(levelID) == m_availableLevels.end()) {
            skipThumbDir = true;
        }
    }

    static const std::vector<std::string> exts = {".png", ".jpg", ".jpeg", ".webp", ".gif", ".mp4"};
    std::error_code ecFind;

    if (!skipThumbDir) {
        auto thumbDir = dir();
        for (auto const& ext : exts) {
            auto p = thumbDir / (std::to_string(levelID) + ext);
            if (std::filesystem::exists(p, ecFind)) return store(paimon::paths::toUtf8(p));
        }
    }

    auto qualityCacheDir = paimon::quality::cacheDir();
    for (auto const& ext : exts) {
        auto p = qualityCacheDir / (std::to_string(levelID) + ext);
        if (std::filesystem::exists(p, ecFind)) return store(paimon::paths::toUtf8(p));
    }

    // browser previews share the auto-preview store and .rgb format.
    auto previewPath = paimon::autopreview::AutoPreviewStore::get().dir() / (std::to_string(levelID) + ".rgb");
    if (std::filesystem::exists(previewPath, ecFind)) return store(paimon::paths::toUtf8(previewPath));

    return store(std::nullopt);
}

void LocalThumbs::invalidateLookup(int32_t levelID) {
    {
        std::lock_guard<std::mutex> lock(m_lookupMutex);
        if (levelID == 0) {
            m_lookupCache.clear();
        } else {
            m_lookupCache.erase(levelID);
        }
    }
    invalidateTexture(levelID);
}

LocalThumbs::LoadResult LocalThumbs::loadAsRGBA(int32_t levelID) const {
    LoadResult result;

    auto localPath = findAnyThumbnail(levelID);
    if (!localPath) return result;

    auto fsPath = paimon::assets::pathFromUtf8(*localPath);
    bool isRgbFormat = (fsPath.extension() == ".rgb");

    if (isRgbFormat) {
        std::ifstream rgbFile(fsPath, std::ios::binary);
        if (!rgbFile) return result;

        RGBHeader head{};
        size_t rgbSize = 0;
        if (!readRgbHeader(rgbFile, head, rgbSize)) return result;
        result.pixels.resize(rgbSize);
        rgbFile.read(reinterpret_cast<char*>(result.pixels.data()), rgbSize);
        if (!rgbFile) { result.pixels.clear(); return result; }

        result.width = static_cast<int>(head.width);
        result.height = static_cast<int>(head.height);
        result.isRgb = true;
    } else {
        std::ifstream imgFile(fsPath, std::ios::binary | std::ios::ate);
        if (!imgFile.is_open()) return result;

        std::streamoff const fileSize = imgFile.tellg();
        if (fileSize <= 0 || fileSize > 64ll * 1024 * 1024) return result;
        imgFile.seekg(0, std::ios::beg);
        result.pixels.resize(static_cast<size_t>(fileSize));
        imgFile.read(reinterpret_cast<char*>(result.pixels.data()), fileSize);
        if (!imgFile) { result.pixels.clear(); return result; }

        result.isRgb = false;
    }

    return result;
}

std::shared_ptr<const std::vector<int32_t>> LocalThumbs::getAllLevelIDs() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_allLevelIdsSnapshot) {
        m_allLevelIdsSnapshot = std::make_shared<const std::vector<int32_t>>(m_allLevelIds);
    }
    return m_allLevelIdsSnapshot;
}

CCTexture2D* LocalThumbs::getCachedTexture(int32_t levelID) const {
    std::lock_guard<std::mutex> lock(m_texCacheMutex);
    auto it = m_texCache.find(levelID);
    if (it == m_texCache.end()) return nullptr;
    auto lruIt = std::find(m_texCacheLru.begin(), m_texCacheLru.end(), levelID);
    if (lruIt != m_texCacheLru.end()) m_texCacheLru.erase(lruIt);
    m_texCacheLru.push_back(levelID);
    return it->second;
}

void LocalThumbs::cacheTexture(int32_t levelID, CCTexture2D* tex) const {
    if (!tex) return;
    std::lock_guard<std::mutex> lock(m_texCacheMutex);
    auto it = m_texCache.find(levelID);
    if (it != m_texCache.end()) {
        if (it->second == tex) return;
        it->second->release();
        m_texCache.erase(it);
        auto lruIt = std::find(m_texCacheLru.begin(), m_texCacheLru.end(), levelID);
        if (lruIt != m_texCacheLru.end()) m_texCacheLru.erase(lruIt);
    }
    tex->retain();
    m_texCache[levelID] = tex;
    m_texCacheLru.push_back(levelID);
    while (m_texCacheLru.size() > MAX_TEX_CACHE_ENTRIES) {
        int32_t evict = m_texCacheLru.front();
        m_texCacheLru.pop_front();
        auto eIt = m_texCache.find(evict);
        if (eIt != m_texCache.end()) {
            eIt->second->release();
            m_texCache.erase(eIt);
        }
    }
}

void LocalThumbs::clearTextureCache() {
    invalidateTexture(0);
}

void LocalThumbs::invalidateTexture(int32_t levelID) const {
    std::lock_guard<std::mutex> lock(m_texCacheMutex);
    if (levelID == 0) {
        for (auto& [id, tex] : m_texCache) tex->release();
        m_texCache.clear();
        m_texCacheLru.clear();
        return;
    }
    auto it = m_texCache.find(levelID);
    if (it != m_texCache.end()) {
        it->second->release();
        m_texCache.erase(it);
        auto lruIt = std::find(m_texCacheLru.begin(), m_texCacheLru.end(), levelID);
        if (lruIt != m_texCacheLru.end()) m_texCacheLru.erase(lruIt);
    }
}

CCTexture2D* LocalThumbs::loadTexture(int32_t levelID) const {
    if (auto* cached = getCachedTexture(levelID)) {
        return cached;
    }
    log::debug("[LocalThumbs] loadTexture: levelID={}", levelID);

    auto tryLoadFromDir = [&](std::filesystem::path const& baseDir) -> CCTexture2D* {
        std::filesystem::path rgbPath;
        std::error_code fsEc;

        for (int i = MAX_THUMBS_PER_LEVEL - 1; i >= 0; --i) {
            auto indexed = baseDir / (std::to_string(levelID) + "_" + std::to_string(i) + ".rgb");
            if (std::filesystem::exists(indexed, fsEc) && !fsEc) {
                rgbPath = indexed;
                break;
            }
        }
        if (rgbPath.empty()) {
            auto legacy = baseDir / (std::to_string(levelID) + ".rgb");
            if (std::filesystem::exists(legacy, fsEc) && !fsEc) {
                rgbPath = legacy;
            }
        }

        if (!rgbPath.empty()) {
            log::debug("cargando desde rgb: {}", paimon::paths::toUtf8(rgbPath));
            std::ifstream in(rgbPath, std::ios::binary);
            if (in) {
                RGBHeader head{};
                size_t size = 0;
                if (readRgbHeader(in, head, size)) {
                    auto buf = std::make_unique<uint8_t[]>(size);
                    in.read(reinterpret_cast<char*>(buf.get()), size);
                    if (in) {
                        size_t pixelCount = static_cast<size_t>(head.width) * head.height;
                        auto rgbaBuf = std::make_unique<uint8_t[]>(pixelCount * 4);
                        ImageConverter::rgbToRgbaFast(buf.get(), rgbaBuf.get(), pixelCount);

                        auto tex = new CCTexture2D();
                        if (tex->initWithData(rgbaBuf.get(), kCCTexture2DPixelFormat_RGBA8888, head.width, head.height, CCSize(head.width, head.height))) {
                            ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
                            tex->setTexParameters(&params);
                            tex->autorelease();
                            return tex;
                        }
                        tex->release();
                    }
                }
            }
        }

        std::vector<std::string> extensions = {".png", ".webp", ".jpg"};
        for (auto const& ext : extensions) {
            auto p = baseDir / (std::to_string(levelID) + ext);
            std::error_code extEc;
            if (std::filesystem::exists(p, extEc) && !extEc) {
                log::debug("cargando imagen: {}", paimon::paths::toUtf8(p));
                auto loaded = ImageLoadHelper::loadStaticImage(p, 32);
                if (loaded.success && loaded.texture) {
                    loaded.texture->autorelease();
                    return loaded.texture;
                }
            }
        }
        return nullptr;
    };

    if (auto tex = tryLoadFromDir(dir())) {
        cacheTexture(levelID, tex);
        return tex;
    }

    if (auto tex = tryLoadFromDir(paimon::quality::cacheDir())) {
        cacheTexture(levelID, tex);
        return tex;
    }

    // same store, own reader + ram cache.
    if (auto tex = paimon::autopreview::AutoPreviewStore::get().loadTexture(levelID)) {
        cacheTexture(levelID, tex);
        return tex;
    }

    log::debug("[LocalThumbs] loadTexture: not found levelID={}", levelID);
    return nullptr;
}

void LocalThumbs::loadTextureAsync(int32_t levelID, std::function<void(CCTexture2D*)> callback) {
    if (auto* cached = getCachedTexture(levelID)) {
        if (callback) callback(cached);
        return;
    }

    paimon::ThreadTracker::get().spawn([this, levelID, callback = std::move(callback)]() mutable {
        geode::utils::thread::setName("PaimonLocalThumbLoad");
        if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;

        auto data = loadAsRGBA(levelID);
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        if (!data.pixels.empty() && data.isRgb && data.width > 0 && data.height > 0) {
            w = data.width;
            h = data.height;
            size_t pixelCount = static_cast<size_t>(w) * h;
            rgba.resize(pixelCount * 4);
            ImageConverter::rgbToRgbaFast(data.pixels.data(), rgba.data(), pixelCount);
        }

        geode::Loader::get()->queueInMainThread(
            [this, levelID, rgba = std::move(rgba), w, h, callback = std::move(callback)]() mutable {
                if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) return;

                CCTexture2D* tex = nullptr;
                if (!rgba.empty() && w > 0 && h > 0) {
                    auto* t = new CCTexture2D();
                    if (t->initWithData(rgba.data(), kCCTexture2DPixelFormat_RGBA8888,
                                        w, h, CCSize(static_cast<float>(w), static_cast<float>(h)))) {
                        ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
                        t->setTexParameters(&params);
                        t->autorelease();
                        tex = t;
                    } else {
                        t->release();
                    }
                }
                if (tex) {
                    cacheTexture(levelID, tex);
                } else {
                    tex = loadTexture(levelID);
                }
                if (callback) callback(tex);
            });
    });
}

bool LocalThumbs::saveRGB(int32_t levelID, const uint8_t* data, uint32_t width, uint32_t height) {
    log::info("[LocalThumbs] saveRGB: levelID={} {}x{}", levelID, width, height);
    
    if (!data) {
        log::error("no se puede guardar: data es null");
        return false;
    }
    
    if (width == 0 || height == 0 || width > 16384 || height > 16384 ||
        static_cast<uint64_t>(width) * height > kMaxRgbPixels) {
        log::error("dimensiones invalidas pa guardar ({}x{})", width, height);
        return false;
    }
    
    int idx = nextIndex(levelID);
    if (idx >= MAX_THUMBS_PER_LEVEL) {
        log::warn("[LocalThumbs] nivel {} ya tiene {} thumbnails, limite alcanzado", levelID, MAX_THUMBS_PER_LEVEL);
        return false;
    }

    auto p = dir() / (std::to_string(levelID) + "_" + std::to_string(idx) + ".rgb");
    auto tmp = p;
    tmp += ".tmp";
    log::debug("escribiendo en: {}", paimon::paths::toUtf8(p));
    
    bool writeOk = false;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            log::error("error abriendo archivo temporal pa escribir: {}", paimon::paths::toUtf8(tmp));
            return false;
        }

        RGBHeader head{ width, height };
        out.write(reinterpret_cast<char const*>(&head), sizeof(head));

        const size_t size = static_cast<size_t>(width) * height * 3;
        log::debug("escribiendo {} bytes", size);
        out.write(reinterpret_cast<char const*>(data), size);

        writeOk = out.good();
    }

    if (!writeOk) {
        log::error("fallo la escritura de datos al temporal");
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        return false;
    }

    std::error_code ec;
    std::filesystem::rename(tmp, p, ec);
    if (ec) {
        log::error("rename fallo {}: {}", paimon::paths::toUtf8(tmp), ec.message());
        std::filesystem::remove(tmp, ec);
        return false;
    }

    log::info("miniatura guardada OK pal nivel: {} (indice {})", levelID, idx);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_availableLevels.insert(levelID);
        if (std::find(m_allLevelIds.begin(), m_allLevelIds.end(), levelID) == m_allLevelIds.end()) {
            m_allLevelIds.push_back(levelID);
            m_allLevelIdsSnapshot = std::make_shared<const std::vector<int32_t>>(m_allLevelIds);
        }
    }
    invalidateLookup(levelID);
    return true;
}

std::filesystem::path LocalThumbs::mappingFile() const {
    return dir() / "filename_mapping.txt";
}

void LocalThumbs::loadMappings() {
    m_fileMapping.clear();
    auto dataRes = geode::utils::file::readString(paimon::paths::toSdkPath(mappingFile()));
    if (!dataRes) {
        log::debug("no se hallo archivo de mapping, empezamos de cero");
        return;
    }
    
    std::istringstream stream(dataRes.unwrap());
    std::string line;
    int count = 0;
    while (std::getline(stream, line)) {
        if (line.empty()) continue;
        
        std::istringstream iss(line);
        int32_t levelID;
        std::string fileName;
        if (iss >> levelID >> fileName) {
            m_fileMapping[levelID] = fileName;
            count++;
        }
    }
    log::info("se cargaron {} mappings", count);
}

void LocalThumbs::markShuttingDown() {
    m_shuttingDown.store(true, std::memory_order_release);
    m_initCv.notify_all();
}

void LocalThumbs::waitShutdown(std::chrono::steady_clock::time_point deadline) {
    markShuttingDown();
    if (m_cacheInitialized.load(std::memory_order_acquire)) return;
    std::unique_lock<std::mutex> lock(m_initMutex);
    if (!m_initCv.wait_until(lock, deadline, [this]() {
            return m_cacheInitialized.load(std::memory_order_acquire);
        })) {
        log::warn("[LocalThumbs] initCache still running after timeout");
    }
}

void LocalThumbs::shutdown() {
    log::info("[LocalThumbs] shutdown");
    waitShutdown(std::chrono::steady_clock::now() + std::chrono::seconds(1));
}

void LocalThumbs::migrateLegacyFile(int32_t levelID, std::filesystem::path const& legacyPath) {
    auto newPath = dir() / (std::to_string(levelID) + "_0.rgb");
    std::error_code ec;
    if (std::filesystem::exists(newPath, ec)) {
        std::filesystem::remove(legacyPath, ec);
        return;
    }
    std::filesystem::rename(legacyPath, newPath, ec);
    if (ec) {
        log::warn("[LocalThumbs] migracion legacy fallo para {}: {}", levelID, ec.message());
    } else {
        log::info("[LocalThumbs] migrado {}.rgb -> {}_0.rgb", levelID, levelID);
    }
}

int LocalThumbs::nextIndex(int32_t levelID) const {
    auto d = dir();
    std::error_code ec;
    for (int i = 0; i < MAX_THUMBS_PER_LEVEL; ++i) {
        auto p = d / (std::to_string(levelID) + "_" + std::to_string(i) + ".rgb");
        if (!std::filesystem::exists(p, ec)) {
            return i;
        }
    }
    return MAX_THUMBS_PER_LEVEL;
}

bool LocalThumbs::removeThumb(int32_t levelID, int index) {
    auto d = dir();
    int count = getThumbCount(levelID);
    if (index < 0 || index >= count) {
        log::warn("[LocalThumbs] removeThumb: indice {} fuera de rango (count={})", index, count);
        return false;
    }

    auto target = d / (std::to_string(levelID) + "_" + std::to_string(index) + ".rgb");
    std::error_code ec;
    std::filesystem::remove(target, ec);
    if (ec) {
        log::error("[LocalThumbs] removeThumb: error borrando {}: {}", paimon::paths::toUtf8(target), ec.message());
        return false;
    }

    for (int i = index + 1; i < count; ++i) {
        auto from = d / (std::to_string(levelID) + "_" + std::to_string(i) + ".rgb");
        auto to = d / (std::to_string(levelID) + "_" + std::to_string(i - 1) + ".rgb");
        ec.clear();
        std::filesystem::rename(from, to, ec);
        if (ec) {
            log::warn("[LocalThumbs] removeThumb: re-index fallo {} -> {}: {}", i, i - 1, ec.message());
        }
    }

    if (count <= 1) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_availableLevels.erase(levelID);
        std::erase(m_allLevelIds, levelID);
        m_allLevelIdsSnapshot = std::make_shared<const std::vector<int32_t>>(m_allLevelIds);
    }
    invalidateLookup(levelID);

    log::info("[LocalThumbs] removeThumb: borrado indice {} de nivel {} (quedan {})", index, levelID, std::max(0, count - 1));
    return true;
}

CCTexture2D* LocalThumbs::loadTextureByIndex(int32_t levelID, int index) const {
    auto pathOpt = getThumbPathByIndex(levelID, index);
    if (!pathOpt) return nullptr;

    auto rgbPath = paimon::assets::pathFromUtf8(*pathOpt);
    std::ifstream in(rgbPath, std::ios::binary);
    if (!in) return nullptr;

    RGBHeader head{};
    size_t size = 0;
    if (!readRgbHeader(in, head, size)) return nullptr;
    auto buf = std::make_unique<uint8_t[]>(size);
    in.read(reinterpret_cast<char*>(buf.get()), size);
    if (!in) return nullptr;

    size_t pixelCount = static_cast<size_t>(head.width) * head.height;
    auto rgbaBuf = std::make_unique<uint8_t[]>(pixelCount * 4);
    ImageConverter::rgbToRgbaFast(buf.get(), rgbaBuf.get(), pixelCount);

    auto tex = new CCTexture2D();
    if (tex->initWithData(rgbaBuf.get(), kCCTexture2DPixelFormat_RGBA8888, head.width, head.height, CCSize(head.width, head.height))) {
        ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
        tex->setTexParameters(&params);
        tex->autorelease();
        return tex;
    }
    tex->release();
    return nullptr;
}
