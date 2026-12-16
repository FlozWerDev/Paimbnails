#include "../../../utils/FilesystemPath.hpp"
#include "LevelColors.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/PaimonFormat.hpp"
#include "../../../utils/DominantColors.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/MainThread.hpp"
#include "../../../core/QualityConfig.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../utils/stb_image.h"
#include <Geode/Geode.hpp>
#include <sstream>
#include <filesystem>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
std::atomic<bool> s_levelColorsInitialized{false};
} // namespace

bool LevelColors::isInitialized() {
    return s_levelColorsInitialized.load(std::memory_order_acquire);
}

LevelColors& LevelColors::get() {
    // leaked on purpose: dodges destructor-order issues at shutdown (runtimelifecycle flushes on exit).
    static auto* lc = []() {
        auto* colors = new LevelColors();
        s_levelColorsInitialized.store(true, std::memory_order_release);
        return colors;
    }();
    return *lc;
}

LevelColors::~LevelColors() {
    if (paimon::isRuntimeShuttingDown()) return;
    flushIfDirty();
}

std::filesystem::path LevelColors::path() const {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "thumbnails" / "level_colors_v3.paimon";
}

void LevelColors::load() const {
    if (m_loaded.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> loadLock(m_loadMutex);
    if (m_loaded.load(std::memory_order_acquire)) return;

    log::info("[LevelColors] load: loading color data");
    std::unordered_map<int32_t, LevelColorPair> parsed;

    auto p = path();
    std::error_code ec;
    if (std::filesystem::exists(p, ec)) {
        auto data = PaimonFormat::load(p);
        if (!data.empty()) {
            std::string content(data.begin(), data.end());
            std::stringstream ss(content);
            std::string line;

            log::debug("[LevelColors] load: parsing {} bytes", content.size());
            while (std::getline(ss, line)) {
                if (line.empty()) continue;
                std::stringstream ls(line);
                std::string id,r1,g1,b1,r2,g2,b2;
                if (!std::getline(ls, id, ',')) continue;
                if (!std::getline(ls, r1, ',')) continue;
                if (!std::getline(ls, g1, ',')) continue;
                if (!std::getline(ls, b1, ',')) continue;
                if (!std::getline(ls, r2, ',')) continue;
                if (!std::getline(ls, g2, ',')) continue;
                if (!std::getline(ls, b2, ',')) continue;
                LevelColorPair pair{
                    ccColor3B{(GLubyte)geode::utils::numFromString<int>(r1).unwrapOr(0), (GLubyte)geode::utils::numFromString<int>(g1).unwrapOr(0), (GLubyte)geode::utils::numFromString<int>(b1).unwrapOr(0)},
                    ccColor3B{(GLubyte)geode::utils::numFromString<int>(r2).unwrapOr(0), (GLubyte)geode::utils::numFromString<int>(g2).unwrapOr(0), (GLubyte)geode::utils::numFromString<int>(b2).unwrapOr(0)}
                };
                parsed[geode::utils::numFromString<int32_t>(id).unwrapOr(0)] = pair;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& [id, pair] : parsed) m_items.try_emplace(id, pair);
    }
    m_loaded.store(true, std::memory_order_release);
}

bool LevelColors::saveItems(std::vector<std::pair<int32_t, LevelColorPair>> const& items) const {
    // paimonformat::save is a plain write, not temp+rename; a batch save and a
    // shutdown flush must never publish the same file at the same time.
    std::lock_guard<std::mutex> writeLock(m_saveMutex);
    log::info("[LevelColors] save: writing {} entries", items.size());
    std::stringstream ss;
    for (auto const& [id, p] : items) {
        ss << id << "," << (int)p.a.r << "," << (int)p.a.g << "," << (int)p.a.b
           << "," << (int)p.b.r << "," << (int)p.b.g << "," << (int)p.b.b << "\n";
    }

    std::string content = ss.str();
    std::vector<uint8_t> data(content.begin(), content.end());

    auto p = path();
    return PaimonFormat::save(p, data);
}

void LevelColors::set(int32_t levelID, ccColor3B a, ccColor3B b) {
    log::debug("[LevelColors] set: levelID={} a=({},{},{}) b=({},{},{})", levelID, a.r, a.g, a.b, b.r, b.g, b.b);

    std::vector<std::pair<int32_t, LevelColorPair>> snapshot;
    uint64_t generation = 0;
    bool shouldSave = false;
    if (!m_loaded.load(std::memory_order_acquire) && !paimon::isMainThread()) load();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_items[levelID] = LevelColorPair{a, b};
        m_dirty = true;
        ++m_generation;
        m_pendingWrites++;
        if (m_pendingWrites >= BATCH_SAVE_THRESHOLD && m_loaded.load(std::memory_order_acquire)) {
            m_pendingWrites = 0;
            snapshot.assign(m_items.begin(), m_items.end());
            generation = m_generation;
            shouldSave = true;
        }
    }

    // disk i/o stays outside the lock: getPair() takes it for every cell.
    if (shouldSave && saveItems(snapshot)) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_generation == generation) m_dirty = false;
    }
}

void LevelColors::preloadIndexFromDisk() {
    static std::atomic<bool> s_started{false};
    if (s_started.exchange(true)) return;

    paimon::ThreadTracker::get().spawn([this]() {
        geode::utils::thread::setName("PaimonLevelColorsLoad");
        if (paimon::isRuntimeShuttingDown()) return;
        load();
        std::lock_guard<std::mutex> lock(m_mutex);
        log::info("[LevelColors] index preloaded ({} entries)", m_items.size());
    });
}

std::optional<LevelColorPair> LevelColors::getPair(int32_t levelID) const {
    if (!m_loaded.load(std::memory_order_acquire)) {
        if (paimon::isMainThread()) return std::nullopt;
        load();
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_items.find(levelID);
    if (it != m_items.end()) return it->second;
    return std::nullopt;
}

void LevelColors::flushIfDirty() {
    if (!m_loaded.load(std::memory_order_acquire)) return;
    std::vector<std::pair<int32_t, LevelColorPair>> snapshot;
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_dirty) return;
        log::info("[LevelColors] flushIfDirty: flushing pending writes");
        snapshot.assign(m_items.begin(), m_items.end());
        generation = m_generation;
    }

    if (!saveItems(snapshot)) return;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_generation == generation) {
        m_dirty = false;
        m_pendingWrites = 0;
    }
}

namespace {

std::pair<cocos2d::ccColor3B, cocos2d::ccColor3B> extractPair(
    uint8_t const* imgData, int w, int h, bool hasAlpha) {
    std::vector<uint8_t> rgb24;
    uint8_t const* rgbPtr = imgData;
    if (hasAlpha) {
        rgb24.resize(static_cast<size_t>(w) * h * 3);
        ImageConverter::rgbaToRgbFast(imgData, rgb24.data(),
                                      static_cast<size_t>(w) * h);
        rgbPtr = rgb24.data();
    }
    auto pair = DominantColors::extractReviewed(rgbPtr, w, h);
    return {
        cocos2d::ccColor3B{pair.first.r, pair.first.g, pair.first.b},
        cocos2d::ccColor3B{pair.second.r, pair.second.g, pair.second.b},
    };
}

} // namespace

void LevelColors::extractFromImage(int32_t levelID, cocos2d::CCImage* image) {
    if (!image) return;
    log::debug("[LevelColors] extractFromImage: levelID={}", levelID);

    unsigned char* imgData = image->getData();
    int w = image->getWidth();
    int h = image->getHeight();
    bool hasAlpha = image->hasAlpha();

    if (!imgData || w <= 0 || h <= 0) return;

    auto [colorA, colorB] = extractPair(imgData, w, h, hasAlpha);
    this->set(levelID, colorA, colorB);
}

void LevelColors::extractFromRawData(int32_t levelID, const uint8_t* imgData, int w, int h, bool hasAlpha) {
    if (!imgData || w <= 0 || h <= 0) return;
    log::debug("[LevelColors] extractFromRawData: levelID={} {}x{} alpha={}", levelID, w, h, hasAlpha);

    auto [colorA, colorB] = extractPair(imgData, w, h, hasAlpha);
    this->set(levelID, colorA, colorB);
}

void processCachedImage(std::filesystem::path const& filepath, int32_t levelID) {
    std::ifstream file(filepath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        log::warn("[LevelColors] fallo al abrir: {}", paimon::paths::toUtf8(filepath));
        return;
    }

    std::streamoff const size = file.tellg();
#if defined(GEODE_IS_MOBILE)
    constexpr std::streamoff kMaxColorCacheBytes = 16ll * 1024 * 1024;
#else
    constexpr std::streamoff kMaxColorCacheBytes = 64ll * 1024 * 1024;
#endif
    if (size <= 0 || size > kMaxColorCacheBytes) return;
    file.seekg(0, std::ios::beg);

    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (!file.read(reinterpret_cast<char*>(data.data()), size)) return;

    int infoW = 0, infoH = 0, infoComp = 0;
    if (stbi_info_from_memory(data.data(), static_cast<int>(data.size()), &infoW, &infoH, &infoComp)) {
        if (infoW <= 0 || infoH <= 0 || infoW > 8192 || infoH > 8192 ||
            static_cast<uint64_t>(infoW) * static_cast<uint64_t>(infoH) > 16ull * 1024 * 1024) {
            return;
        }
    }
    
    auto image = new cocos2d::CCImage();
    if (!image->initWithImageData(const_cast<uint8_t*>(data.data()), data.size())) {
        log::warn("[LevelColors] fallo al decodificar imagen: {}", paimon::paths::toUtf8(filepath));
        image->release();
        return;
    }
    
    LevelColors::get().extractFromImage(levelID, image);

    image->release();
}

void LevelColors::extractColorsFromCache() {
    log::info("[LevelColors] extrayendo colores de cache...");

    constexpr int kMaxProcessPerRun = 48;

    std::error_code ecCache;
    int processed = 0;
    int success = 0;
    int skipped = 0;

    auto scanDir = [&](std::filesystem::path const& cacheDir) {
        std::error_code existsEc;
        if (!std::filesystem::exists(cacheDir, existsEc) || existsEc) return;

        for (std::filesystem::directory_iterator paimonDirIt(cacheDir, ecCache), paimonDirEnd; !ecCache && paimonDirIt != paimonDirEnd; paimonDirIt.increment(ecCache)) {
            auto const& entry = *paimonDirIt;
            if (processed >= kMaxProcessPerRun) return;
            std::error_code fileEc;
            if (!entry.is_regular_file(fileEc) || fileEc) continue;

            auto filepath = entry.path();
            auto ext = geode::utils::string::toLower(paimon::paths::toUtf8(filepath.extension()));
            if (!(ext == ".png" || ext == ".webp" || ext == ".jpg" || ext == ".jpeg")) continue;

            std::string filename = paimon::paths::toUtf8(filepath.stem());
            auto levelIDResult = geode::utils::numFromString<int32_t>(filename);
            if (!levelIDResult.isOk()) {
                log::debug("[LevelColors] saltando archivo no-numerico: {}", filename);
                continue;
            }
            int32_t levelID = levelIDResult.unwrap();

            if (getPair(levelID).has_value()) {
                skipped++;
                continue;
            }

            processed++;
            processCachedImage(filepath, levelID);
            if (getPair(levelID).has_value()) {
                success++;
            }

            if (success % 10 == 0 && success > 0) {
                log::info("[LevelColors] progreso: {} ok, {} saltado", success, skipped);
            }
        }
    };

    scanDir(paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "thumbnails");
    scanDir(paimon::quality::cacheDir());
    
    log::info("[LevelColors] listo: {} ok, {} saltado, {} procesado", 
              success, skipped, processed);
    
    flushIfDirty();
}
