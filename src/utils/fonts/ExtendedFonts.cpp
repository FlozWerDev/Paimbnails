#include "ExtendedFonts.hpp"

#include "GlyphComposer.hpp"
#include "../AtomicFileWrite.hpp"
#include "../FilesystemPath.hpp"
#include "../HashKey.hpp"
#include "../stb_image.h"
#include "../stb_image_write.h"

#include <Geode/Geode.hpp>
#include <Geode/ui/Label.hpp>

#include <array>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

using namespace cocos2d;
using namespace geode::prelude;

namespace paimon::fonts {

namespace {

// bump when GlyphComposer output changes so cached files are rebuilt
constexpr int kGeneratorVersion = 1;

constexpr std::array<std::string_view, 2> kExtendableFonts = {"bigFont.fnt", "goldFont.fnt"};

std::array<bool, 256> const& extendedLatin1Set() {
    static std::array<bool, 256> const set = [] {
        std::array<bool, 256> s{};
        for (int cp : extendedCodepoints()) {
            if (cp >= 0 && cp < 256) s[static_cast<std::size_t>(cp)] = true;
        }
        return s;
    }();
    return set;
}

std::optional<std::string> readGameFile(std::string const& path) {
    unsigned long size = 0;
    unsigned char* data = CCFileUtils::get()->getFileData(path.c_str(), "rb", &size);
    if (!data) return std::nullopt;
    std::unique_ptr<unsigned char[]> owned(data);
    if (size == 0) return std::nullopt;
    return std::string(reinterpret_cast<char const*>(data), size);
}

std::string stemOf(std::string_view fntFile) {
    auto dot = fntFile.rfind('.');
    return std::string(fntFile.substr(0, dot));
}

std::filesystem::path cacheDir() {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "font-cache";
}

void removeStaleFiles(std::filesystem::path const& dir, std::string const& prefix, std::string const& keep) {
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        auto const& entry = *it;
        auto const name = paimon::paths::toUtf8(entry.path().filename());
        if (name.rfind(prefix, 0) == 0 && name.rfind(keep, 0) != 0) {
            std::error_code rmEc;
            std::filesystem::remove(entry.path(), rmEc);
        }
    }
}

bool encodePng(RgbaImage const& img, std::vector<std::uint8_t>& out) {
    out.clear();
    auto writer = [](void* ctx, void* data, int size) {
        auto* vec = static_cast<std::vector<std::uint8_t>*>(ctx);
        auto const* bytes = static_cast<std::uint8_t const*>(data);
        vec->insert(vec->end(), bytes, bytes + size);
    };
    return stbi_write_png_to_func(writer, &out, img.width, img.height, 4, img.pixels.data(), img.width * 4) != 0;
}

// Builds (or reuses) the extended font for the resolved GD font file.
std::optional<std::string> buildExtendedFont(std::string_view fntFile, std::string const& resolvedFnt) {
    auto fntText = readGameFile(resolvedFnt);
    if (!fntText) return std::nullopt;

    FntFile fnt;
    if (!parseFnt(*fntText, fnt) || fnt.pageFile.empty()) return std::nullopt;

    std::string const atlasPath =
        CCFileUtils::get()->fullPathFromRelativeFile(fnt.pageFile.c_str(), resolvedFnt.c_str());
    auto atlasBytes = readGameFile(atlasPath);
    if (!atlasBytes) return std::nullopt;

    std::uint64_t hash = paimon::hash::fnv1a64(*fntText);
    hash ^= paimon::hash::fnv1a64(*atlasBytes) * 31ULL;
    hash ^= static_cast<std::uint64_t>(kGeneratorVersion) * 0x9E3779B97F4A7C15ULL;

    std::string const prefix = "paimext_" + stemOf(fntFile) + "_";
    std::string const base = prefix + fmt::format("{:016x}", hash);
    auto const dir = cacheDir();
    auto const fntOut = dir / (base + ".fnt");
    auto const pngOut = dir / (base + ".png");

    std::error_code ec;
    bool const cached = std::filesystem::exists(fntOut, ec) && std::filesystem::exists(pngOut, ec);
    if (!cached) {
        int w = 0;
        int h = 0;
        int channels = 0;
        stbi_uc* decoded = stbi_load_from_memory(reinterpret_cast<stbi_uc const*>(atlasBytes->data()),
            static_cast<int>(atlasBytes->size()), &w, &h, &channels, 4);
        if (!decoded) return std::nullopt;
        RgbaImage atlas;
        atlas.width = w;
        atlas.height = h;
        atlas.pixels.assign(decoded, decoded + static_cast<std::size_t>(w) * h * 4);
        stbi_image_free(decoded);

        ComposeResult composed;
        if (!composeExtendedFont(fnt, atlas, base + ".png", composed)) return std::nullopt;

        std::vector<std::uint8_t> png;
        if (!encodePng(composed.atlas, png)) return std::nullopt;

        std::filesystem::create_directories(dir, ec);
        removeStaleFiles(dir, prefix, base);
        // png first: the fnt is the marker that the pair is complete
        if (!paimon::file::writeAtomically(pngOut, std::span<std::uint8_t const>(png.data(), png.size()))) {
            return std::nullopt;
        }
        if (!paimon::file::writeAtomically(fntOut, serializeFnt(composed.fnt))) return std::nullopt;
        log::info("[ExtendedFonts] generated {} (+{} glyphs, atlas {}x{})", base,
            composed.added.size(), composed.atlas.width, composed.atlas.height);
    }

    // cocos resolves the atlas next to the .fnt by splitting on '/', so hand it a
    // generic (forward-slash) path even on Windows.
    auto const generic = fntOut.generic_u8string();
    std::string const path(generic.begin(), generic.end());
    // make sure cocos can actually read it (e.g. unusual characters in the save path)
    auto* config = FNTConfigLoadFile(path.c_str());
    if (!config) {
        log::warn("[ExtendedFonts] cocos could not load {}", path);
        return std::nullopt;
    }
    // a label with a missing atlas renders blank, which is worse than a missing glyph
    if (!CCTextureCache::get()->addImage(config->getAtlasName(), false)) {
        log::warn("[ExtendedFonts] cocos could not load atlas {}", config->getAtlasName());
        return std::nullopt;
    }
    return path;
}

struct CacheState {
    std::mutex mutex;
    // key: requested font name + resolved file (changes with texture quality / packs)
    std::unordered_map<std::string, std::optional<std::string>> entries;
};

CacheState& cacheState() {
    static CacheState state;
    return state;
}

} // namespace

bool needsExtendedGlyphs(char const* utf8) {
    if (!utf8) return false;
    return needsExtendedGlyphs(std::string_view(utf8));
}

bool needsExtendedGlyphs(std::string_view utf8) {
    auto const& set = extendedLatin1Set();
    for (std::size_t i = 0; i + 1 < utf8.size(); ++i) {
        auto const lead = static_cast<unsigned char>(utf8[i]);
        if (lead < 0xC2) continue;
        if (lead > 0xC3) continue; // only U+0080..U+00FF are generated
        auto const cont = static_cast<unsigned char>(utf8[i + 1]);
        if ((cont & 0xC0) != 0x80) continue;
        int const cp = ((lead & 0x1F) << 6) | (cont & 0x3F);
        if (set[static_cast<std::size_t>(cp)]) return true;
        ++i;
    }
    return false;
}

bool isExtendableFont(std::string_view fntFile) {
    for (auto f : kExtendableFonts) {
        if (fntFile == f) return true;
    }
    return false;
}

std::string const* extendedFontPath(std::string_view fntFile) {
    if (!isExtendableFont(fntFile)) return nullptr;

    std::string const name(fntFile);
    std::string const resolved = CCFileUtils::get()->fullPathForFilename(name.c_str(), false);
    if (resolved.empty()) return nullptr;

    auto& state = cacheState();
    std::lock_guard lock(state.mutex);
    std::string key = name;
    key += '|';
    key += resolved;
    auto it = state.entries.find(key);
    if (it == state.entries.end()) {
        std::optional<std::string> built;
        try {
            built = buildExtendedFont(fntFile, resolved);
        } catch (std::exception const& e) {
            log::warn("[ExtendedFonts] failed to extend {}: {}", name, e.what());
        }
        if (!built) log::warn("[ExtendedFonts] {} keeps its original glyph set", name);
        it = state.entries.emplace(std::move(key), std::move(built)).first;
    }
    return it->second ? &*it->second : nullptr;
}

void registerExtendedFallback(geode::Label* label, std::string_view primaryFont) {
    if (!label) return;
    auto const* path = extendedFontPath(primaryFont);
    if (!path) return;
    if (auto* font = geode::BitmapFont::load(*path)) label->registerFont(font);
}

} // namespace paimon::fonts
