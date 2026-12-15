#include "PaimonAssetResolver.hpp"

#include "../../../utils/Base64.hpp"
#include "../../../utils/BoundedFileRead.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/Localization.hpp"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <unordered_map>

using namespace geode::prelude;

namespace paimon::mods {

namespace {

using paimon::loc::tx;

std::unordered_map<std::string, Ref<CCTexture2D>>& textureCache() {
    static auto* cache = new std::unordered_map<std::string, Ref<CCTexture2D>>();
    return *cache;
}

std::string toLowerStr(std::string_view sv) {
    std::string s(sv);
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string classifySource(std::string const& name) {
    if (name.rfind("flozwer.paimbnails2/", 0) == 0 || name.rfind("paim_", 0) == 0) return "Paimbnails";
    if (name.find('/') != std::string::npos) return "Geode";
    return "GD";
}

bool matchesCategory(std::string const& name, std::string const& source, std::string const& cat) {
    if (cat.empty() || cat == "all") return true;
    if (cat == "custom") return false;
    if (cat == "paimon") return source == "Paimbnails";
    if (cat == "geode") return source == "Geode";
    auto low = toLowerStr(name);
    if (cat == "buttons") {
        return low.find("btn") != std::string::npos
            || low.find("button") != std::string::npos
            || low.find("square") != std::string::npos;
    }
    if (cat == "icons") {
        return low.find("icon") != std::string::npos
            || low.find("star") != std::string::npos
            || low.find("diamond") != std::string::npos
            || low.find("coin") != std::string::npos
            || low.find("chest") != std::string::npos
            || low.find("heart") != std::string::npos
            || low.find("shard") != std::string::npos
            || low.find("diff") != std::string::npos;
    }
    return true;
}

CCTexture2D* decodeBase64Texture(std::string const& cacheKey, std::string const& b64) {
    auto& cache = textureCache();
    if (auto it = cache.find(cacheKey); it != cache.end() && it->second) {
        return it->second.data();
    }
    std::vector<uint8_t> bytes;
    if (!paimon::base64Decode(b64, bytes) || bytes.empty()) return nullptr;

    auto* img = new CCImage();
    if (!img->initWithImageData(bytes.data(), bytes.size())) {
        img->release();
        return nullptr;
    }
    auto* tex = new CCTexture2D();
    bool ok = tex->initWithImage(img);
    img->release();
    if (!ok) {
        tex->release();
        return nullptr;
    }
    tex->autorelease();
    if (cache.size() >= 64) cache.clear();
    cache[cacheKey] = tex;
    return tex;
}

} // namespace

std::vector<AssetCatalogEntry> enumerateAssets(
    std::string const& query,
    std::string const& category,
    PmodDocument const* doc,
    size_t maxResults) {
    std::vector<AssetCatalogEntry> out;
    std::string qLow = toLowerStr(query);

    // 1. Custom PNG assets embedded in the current .pmod document
    if (doc && (category.empty() || category == "all" || category == "custom")) {
        for (auto const& [key, _] : doc->assets) {
            std::string spec = "custom:" + key;
            if (!qLow.empty() && toLowerStr(spec).find(qLow) == std::string::npos) continue;
            out.push_back({spec, key, "Custom"});
            if (out.size() >= maxResults) return out;
        }
    }
    if (category == "custom") return out;

    // 2. Real-time enumeration of ALL loaded GD + Geode + Paimbnails sprite frames
    auto* frameCache = CCSpriteFrameCache::sharedSpriteFrameCache();
    auto* dict = frameCache ? frameCache->m_pSpriteFrames : nullptr;
    if (!dict) return out;

    struct CachedEntry {
        std::string name;
        std::string displayName;
        std::string source;
        std::string lower;
    };
    static std::mutex cacheMutex;
    static CCSpriteFrameCache* cachedFrameCache = nullptr;
    static unsigned int cachedFrameCount = 0;
    static std::vector<CachedEntry> cachedEntries;

    std::lock_guard<std::mutex> cacheLock(cacheMutex);
    unsigned int const frameCount = dict->count();
    if (cachedFrameCache != frameCache || cachedFrameCount != frameCount) {
        cachedEntries.clear();
        cachedEntries.reserve(frameCount);
        for (auto [key, frame] : CCDictionaryExt<std::string_view, CCSpriteFrame*>(dict)) {
            if (key.empty() || !frame) continue;
            std::string name(key);
            std::string display = name;
            if (auto slash = display.rfind('/'); slash != std::string::npos) {
                display = display.substr(slash + 1);
            }
            cachedEntries.push_back(CachedEntry{
                name, std::move(display), classifySource(name), toLowerStr(name)});
        }
        std::sort(cachedEntries.begin(), cachedEntries.end(), [](auto const& a, auto const& b) {
            return a.displayName < b.displayName;
        });
        cachedFrameCache = frameCache;
        cachedFrameCount = frameCount;
    }

    for (auto const& e : cachedEntries) {
        if (!matchesCategory(e.name, e.source, category)) continue;
        if (!qLow.empty() && e.lower.find(qLow) == std::string::npos) continue;
        out.push_back({e.name, e.displayName, e.source});
        if (out.size() >= maxResults) break;
    }
    return out;
}

CCSprite* createSpriteForAssetSpec(std::string const& spriteSpec, PmodDocument const* doc) {
    if (spriteSpec.rfind("custom:", 0) == 0 && doc) {
        std::string key = spriteSpec.substr(7);
        if (auto it = doc->assets.find(key); it != doc->assets.end()) {
            std::string cacheKey = doc->manifest.id + "::" + key + "::" + std::to_string(it->second.size());
            if (auto* tex = decodeBase64Texture(cacheKey, it->second)) {
                if (auto* sp = CCSprite::createWithTexture(tex)) return sp;
            }
        }
    }

    if (!spriteSpec.empty()) {
        if (auto* frame = CCSpriteFrameCache::sharedSpriteFrameCache()->spriteFrameByName(spriteSpec.c_str())) {
            if (auto* sp = CCSprite::createWithSpriteFrame(frame)) return sp;
        }
        if (auto* sp = CCSprite::create(spriteSpec.c_str())) {
            return sp;
        }
    }
    return CCSprite::createWithSpriteFrameName("GJ_starsIcon_001.png");
}

bool importCustomAssetFile(
    std::filesystem::path const& path,
    PmodDocument& doc,
    std::string& outSpec,
    std::string& outError) {
    constexpr size_t kMaxSingleAssetBytes = 384 * 1024;
    if (doc.assets.size() >= AstLimits::kMaxAssets) {
        outError = tx("Limite maximo de 16 assets custom por mod alcanzado.", "Maximum limit of 16 custom assets per mod reached.");
        return false;
    }
    std::string ext = toLowerStr(paimon::paths::toUtf8(path.extension()));
    auto bytes = paimon::file::readBytes(path, kMaxSingleAssetBytes);
    bool validImg = false;
    if (!bytes.empty()) {
        // Validate directly via CCImage so small PNG/JPG assets stay untouched
        auto* testImg = new CCImage();
        validImg = testImg->initWithImageData(bytes.data(), bytes.size());
        testImg->release();
    }

    if (validImg) {
        if (ext != ".png" && ext != ".jpg" && ext != ".jpeg") ext = ".png";
    } else {
        // Fallback for oversized (>384 KB) or non-CCImage formats (WebP/BMP): decode and re-encode
        bytes.clear();
        auto img = ImageLoadHelper::loadStaticImage(path, 16, true);
        if (img.texture) img.texture->release();
        if (!img.success || !img.buffer) {
            outError = tx("No se pudo abrir la imagen (usa PNG, JPG o WebP, max 16 MB).", "Could not open image (use PNG, JPG or WebP, max 16 MB).");
            return false;
        }

        for (int maxDim : {512, 384, 256, 192, 128}) {
            auto ds = ImageLoadHelper::downsampleForCache(img.buffer.get(), img.width, img.height, maxDim);
            if (ds.pixels.empty()) break;
            std::vector<uint8_t> candidate;
            if (ImageConverter::rgbaToPngBuffer(ds.pixels.data(), static_cast<uint32_t>(ds.width), static_cast<uint32_t>(ds.height), candidate)
                && !candidate.empty() && candidate.size() <= kMaxSingleAssetBytes) {
                bytes = std::move(candidate);
                ext = ".png";
                break;
            }
        }

        if (bytes.empty() || bytes.size() > kMaxSingleAssetBytes) {
            bytes.clear();
            bool foundJpg = false;
            for (int maxDim : {512, 384, 256}) {
                auto ds = ImageLoadHelper::downsampleForCache(img.buffer.get(), img.width, img.height, maxDim);
                if (ds.pixels.empty()) break;
                for (int q : {82, 68}) {
                    std::vector<uint8_t> candidate;
                    if (ImageConverter::rgbaToJpegBuffer(ds.pixels.data(), static_cast<uint32_t>(ds.width), static_cast<uint32_t>(ds.height), candidate, q)
                        && !candidate.empty() && candidate.size() <= kMaxSingleAssetBytes) {
                        bytes = std::move(candidate);
                        ext = ".jpg";
                        foundJpg = true;
                        break;
                    }
                }
                if (foundJpg) break;
            }
        }

        if (bytes.empty() || bytes.size() > kMaxSingleAssetBytes) {
            outError = tx("La imagen supera el limite de 384 KB incluso comprimida.", "Image exceeds the 384 KB limit even after compression.");
            return false;
        }

        auto* finalImg = new CCImage();
        bool finalOk = finalImg->initWithImageData(bytes.data(), bytes.size());
        finalImg->release();
        if (!finalOk) {
            outError = tx("Formato de imagen no soportado (usa PNG o JPG).", "Unsupported image format (use PNG or JPG).");
            return false;
        }
    }

    std::string b64 = paimon::base64Encode(bytes);
    size_t existingTotal = 0;
    for (auto const& [_, v] : doc.assets) existingTotal += v.size();
    if (existingTotal + b64.size() > AstLimits::kMaxTotalAssetBytes) {
        outError = tx("Los assets custom superan el limite total de 2 MB del .pmod.", "Custom assets exceed the 2 MB total .pmod limit.");
        return false;
    }

    std::string stem = sanitizeModId(paimon::paths::toUtf8(path.stem()));
    std::string key = stem + ext;
    doc.assets[key] = std::move(b64);
    outSpec = "custom:" + key;
    return true;
}

void clearCustomAssetTextureCache() {
    textureCache().clear();
}

} // namespace paimon::mods
