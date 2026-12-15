#include "GifImportHistory.hpp"

#include "../../../utils/AtomicFileWrite.hpp"

#ifdef PAIM_USE_GEODE
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/Localization.hpp"
#include <Geode/Geode.hpp>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>
#include <system_error>

namespace paimon::gifimport {

namespace {

char const* tx(char const* es, char const* en) {
#ifdef PAIM_USE_GEODE
    return paimon::loc::tx(es, en);
#else
    (void)es;
    return en;
#endif
}

std::int64_t currentEpochSeconds() {
    auto const now = std::time(nullptr);
    return now > 0 ? static_cast<std::int64_t>(now) : 0;
}

std::string pathToUtf8(std::filesystem::path const& path) {
    auto const u8 = path.u8string();
    return {reinterpret_cast<char const*>(u8.data()), u8.size()};
}

std::filesystem::path utf8ToPath(std::string_view utf8) {
    if (utf8.empty()) return {};
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<char8_t const*>(utf8.data()), utf8.size()));
}

bool regularFileExists(std::filesystem::path const& path) {
    if (path.empty()) return false;
    std::error_code ec;
    return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
}

std::string sanitizeExtension(std::filesystem::path const& path) {
    auto ext = pathToUtf8(path.extension());
    std::string out;
    out.reserve(ext.size());
    for (char ch : ext) {
        unsigned char const u = static_cast<unsigned char>(ch);
        if (ch == '.' || std::isalnum(u)) {
            out.push_back(static_cast<char>(std::tolower(u)));
        }
    }
    if (out.empty() || out == "." || out.size() > 10) return ".bin";
    return out;
}

std::string fallbackExtensionForMediaType(std::string_view mediaType) {
    if (mediaType == "GIF") return ".gif";
    if (mediaType == "WEBP") return ".webp";
    if (mediaType == "SVG") return ".svg";
    if (mediaType == "VIDEO") return ".mp4";
    return ".png";
}

Options clampRestoredOptions(Options opts) {
    opts.maxDimension = std::clamp(opts.maxDimension, 4, kMaxImportDimension);
    opts.maxColors = std::clamp(opts.maxColors, 1, 64);
    opts.objectBudget = std::clamp(opts.objectBudget, 1000, 50000);
    opts.maxFrames = std::clamp(opts.maxFrames, 1, 120);
    if (!std::isfinite(opts.pixelSize)) opts.pixelSize = 6.f;
    opts.pixelSize = std::clamp(opts.pixelSize, 1.f, 30.f);
    opts.backgroundTolerance = std::clamp(opts.backgroundTolerance, 0, 120);
    opts.svgQuality = std::clamp(opts.svgQuality, 0, 2);
    if (!std::isfinite(opts.blurRadius)) opts.blurRadius = 1.f;
    opts.blurRadius = std::clamp(opts.blurRadius, 0.f, 1.6f);
    if (!std::isfinite(opts.blurGlowDiameter)) opts.blurGlowDiameter = 4.f;
    opts.blurGlowDiameter = std::clamp(opts.blurGlowDiameter, 2.f, 20.f);
    int const modeVal = static_cast<int>(opts.mode);
    if (modeVal < static_cast<int>(ImportMode::Blocks) ||
        modeVal > static_cast<int>(ImportMode::Svg)) {
        opts.mode = ImportMode::Blocks;
    }
    int const glowVal = static_cast<int>(opts.glow);
    if (glowVal < static_cast<int>(GlowMode::Off) ||
        glowVal > static_cast<int>(GlowMode::Strong)) {
        opts.glow = GlowMode::Off;
    }
    opts.background = static_cast<int>(opts.background) == static_cast<int>(BackgroundMode::AutoBorder)
        ? BackgroundMode::AutoBorder : BackgroundMode::Keep;
    opts.sampling = static_cast<int>(opts.sampling) == static_cast<int>(SamplingMode::Smooth)
        ? SamplingMode::Smooth : SamplingMode::Pixel;
    return opts;
}

void appendJsonEscaped(std::string& out, std::string_view text) {
    out.push_back('"');
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[7];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void appendKeyValue(std::string& out, std::string_view key, std::string_view value, bool comma = true) {
    if (comma) out.push_back(',');
    appendJsonEscaped(out, key);
    out.push_back(':');
    appendJsonEscaped(out, value);
}

void appendKeyInt(std::string& out, std::string_view key, std::int64_t value, bool comma = true) {
    if (comma) out.push_back(',');
    appendJsonEscaped(out, key);
    out.push_back(':');
    out += std::to_string(value);
}

void appendKeyUint(std::string& out, std::string_view key, std::uint64_t value, bool comma = true) {
    if (comma) out.push_back(',');
    appendJsonEscaped(out, key);
    out.push_back(':');
    out += std::to_string(value);
}

void appendKeyBool(std::string& out, std::string_view key, bool value, bool comma = true) {
    if (comma) out.push_back(',');
    appendJsonEscaped(out, key);
    out.push_back(':');
    out += (value ? "true" : "false");
}

void appendKeyFloat(std::string& out, std::string_view key, float value, bool comma = true) {
    if (comma) out.push_back(',');
    appendJsonEscaped(out, key);
    out.push_back(':');
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4f", static_cast<double>(std::isfinite(value) ? value : 0.f));
    out += buf;
}

class JsonCursor {
public:
    explicit JsonCursor(std::string_view src) : m_src(src) {}

    void skipWs() {
        while (m_pos < m_src.size() &&
               std::isspace(static_cast<unsigned char>(m_src[m_pos]))) {
            ++m_pos;
        }
    }

    bool consume(char ch) {
        skipWs();
        if (m_pos < m_src.size() && m_src[m_pos] == ch) {
            ++m_pos;
            return true;
        }
        return false;
    }

    char peek() {
        skipWs();
        return m_pos < m_src.size() ? m_src[m_pos] : '\0';
    }

    bool parseString(std::string& out) {
        skipWs();
        if (m_pos >= m_src.size() || m_src[m_pos] != '"') return false;
        ++m_pos;
        out.clear();
        while (m_pos < m_src.size()) {
            char const ch = m_src[m_pos++];
            if (ch == '"') return true;
            if (ch == '\\') {
                if (m_pos >= m_src.size()) return false;
                char const esc = m_src[m_pos++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (m_pos + 4 > m_src.size()) return false;
                        unsigned int cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char const h = m_src[m_pos++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                            else return false;
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(ch);
            }
        }
        return false;
    }

    bool parseBool(bool& out) {
        skipWs();
        if (m_src.substr(m_pos, 4) == "true") {
            m_pos += 4;
            out = true;
            return true;
        }
        if (m_src.substr(m_pos, 5) == "false") {
            m_pos += 5;
            out = false;
            return true;
        }
        return false;
    }

    bool parseNumberToken(std::string& token) {
        skipWs();
        std::size_t const start = m_pos;
        if (m_pos < m_src.size() && (m_src[m_pos] == '-' || m_src[m_pos] == '+')) ++m_pos;
        while (m_pos < m_src.size()) {
            char const c = m_src[m_pos];
            if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '-' || c == '+') {
                ++m_pos;
            } else {
                break;
            }
        }
        if (m_pos == start) return false;
        token.assign(m_src.substr(start, m_pos - start));
        return true;
    }

    bool parseInt64(std::int64_t& out) {
        std::string tok;
        if (!parseNumberToken(tok)) return false;
        char* end = nullptr;
        long long const val = std::strtoll(tok.c_str(), &end, 10);
        if (end == tok.c_str()) return false;
        out = static_cast<std::int64_t>(val);
        return true;
    }

    bool parseUint64(std::uint64_t& out) {
        std::string tok;
        if (!parseNumberToken(tok)) return false;
        char* end = nullptr;
        unsigned long long const val = std::strtoull(tok.c_str(), &end, 10);
        if (end == tok.c_str()) return false;
        out = static_cast<std::uint64_t>(val);
        return true;
    }

    bool parseDouble(double& out) {
        std::string tok;
        if (!parseNumberToken(tok)) return false;
        char* end = nullptr;
        double const val = std::strtod(tok.c_str(), &end);
        if (end == tok.c_str()) return false;
        out = val;
        return true;
    }

    bool skipValue() {
        skipWs();
        if (m_pos >= m_src.size()) return false;
        char const c = m_src[m_pos];
        if (c == '"') {
            std::string dummy;
            return parseString(dummy);
        }
        if (c == '{') {
            ++m_pos;
            if (consume('}')) return true;
            while (true) {
                std::string k;
                if (!parseString(k) || !consume(':') || !skipValue()) return false;
                if (consume('}')) return true;
                if (!consume(',')) return false;
            }
        }
        if (c == '[') {
            ++m_pos;
            if (consume(']')) return true;
            while (true) {
                if (!skipValue()) return false;
                if (consume(']')) return true;
                if (!consume(',')) return false;
            }
        }
        if (m_src.substr(m_pos, 4) == "true") { m_pos += 4; return true; }
        if (m_src.substr(m_pos, 5) == "false") { m_pos += 5; return true; }
        if (m_src.substr(m_pos, 4) == "null") { m_pos += 4; return true; }
        std::string num;
        return parseNumberToken(num);
    }

private:
    std::string_view m_src;
    std::size_t m_pos = 0;
};

bool parseOptionsObject(JsonCursor& cur, Options& opts) {
    if (!cur.consume('{')) return false;
    if (cur.consume('}')) return true;
    while (true) {
        std::string key;
        if (!cur.parseString(key) || !cur.consume(':')) return false;
        std::int64_t iv = 0;
        double dv = 0.0;
        bool bv = false;
        if (key == "maxDimension" && cur.parseInt64(iv)) opts.maxDimension = static_cast<int>(iv);
        else if (key == "autoResolution" && cur.parseBool(bv)) opts.autoResolution = bv;
        else if (key == "maxColors" && cur.parseInt64(iv)) opts.maxColors = static_cast<int>(iv);
        else if (key == "objectBudget" && cur.parseInt64(iv)) opts.objectBudget = static_cast<int>(iv);
        else if (key == "maxFrames" && cur.parseInt64(iv)) opts.maxFrames = static_cast<int>(iv);
        else if (key == "pixelSize" && cur.parseDouble(dv)) opts.pixelSize = static_cast<float>(dv);
        else if (key == "background" && cur.parseInt64(iv)) opts.background = static_cast<BackgroundMode>(iv);
        else if (key == "backgroundTolerance" && cur.parseInt64(iv)) opts.backgroundTolerance = static_cast<int>(iv);
        else if (key == "sampling" && cur.parseInt64(iv)) opts.sampling = static_cast<SamplingMode>(iv);
        else if (key == "mode" && cur.parseInt64(iv)) opts.mode = static_cast<ImportMode>(iv);
        else if (key == "svgQuality" && cur.parseInt64(iv)) opts.svgQuality = static_cast<int>(iv);
        else if (key == "dither" && cur.parseBool(bv)) opts.dither = bv;
        else if (key == "optimize" && cur.parseBool(bv)) opts.optimize = bv;
        else if (key == "loop" && cur.parseBool(bv)) opts.loop = bv;
        else if (key == "glow" && cur.parseInt64(iv)) opts.glow = static_cast<GlowMode>(iv);
        else if (key == "motion" && cur.parseBool(bv)) opts.motion = bv;
        else if (key == "softBackdrop" && cur.parseBool(bv)) opts.softBackdrop = bv;
        else if (key == "blurRadius" && cur.parseDouble(dv)) opts.blurRadius = static_cast<float>(dv);
        else if (key == "blurGlowDiameter" && cur.parseDouble(dv)) opts.blurGlowDiameter = static_cast<float>(dv);
        else if (key == "gradientWash" && cur.parseBool(bv)) opts.gradientWash = bv;
        else if (!cur.skipValue()) return false;

        if (cur.consume('}')) break;
        if (!cur.consume(',')) return false;
    }
    opts = clampRestoredOptions(opts);
    return true;
}

bool parseEntryObject(JsonCursor& cur, HistoryEntry& entry) {
    if (!cur.consume('{')) return false;
    if (cur.consume('}')) return !entry.id.empty();
    while (true) {
        std::string key;
        if (!cur.parseString(key) || !cur.consume(':')) return false;
        std::string sv;
        std::int64_t iv = 0;
        std::uint64_t uv = 0;
        bool bv = false;
        if (key == "id" && cur.parseString(sv)) entry.id = std::move(sv);
        else if (key == "fileName" && cur.parseString(sv)) entry.fileName = std::move(sv);
        else if (key == "originalPath" && cur.parseString(sv)) entry.originalPath = std::move(sv);
        else if (key == "cachedFile" && cur.parseString(sv)) entry.cachedFile = std::move(sv);
        else if (key == "thumbFile" && cur.parseString(sv)) entry.thumbFile = std::move(sv);
        else if (key == "mediaType" && cur.parseString(sv)) entry.mediaType = std::move(sv);
        else if (key == "contentHash" && cur.parseUint64(uv)) entry.contentHash = uv;
        else if (key == "fileSize" && cur.parseUint64(uv)) entry.fileSize = uv;
        else if (key == "width" && cur.parseInt64(iv)) entry.width = static_cast<int>(iv);
        else if (key == "height" && cur.parseInt64(iv)) entry.height = static_cast<int>(iv);
        else if (key == "frameCount" && cur.parseInt64(iv)) entry.frameCount = std::max(1, static_cast<int>(iv));
        else if (key == "addedAt" && cur.parseInt64(iv)) entry.addedAt = iv;
        else if (key == "lastUsedAt" && cur.parseInt64(iv)) entry.lastUsedAt = iv;
        else if (key == "lastImportedAt" && cur.parseInt64(iv)) entry.lastImportedAt = iv;
        else if (key == "importCount" && cur.parseInt64(iv)) entry.importCount = std::max(0, static_cast<int>(iv));
        else if (key == "pinned" && cur.parseBool(bv)) entry.pinned = bv;
        else if (key == "options") {
            if (!parseOptionsObject(cur, entry.options)) return false;
        } else if (!cur.skipValue()) {
            return false;
        }

        if (cur.consume('}')) break;
        if (!cur.consume(',')) return false;
    }
    return !entry.id.empty();
}

std::string serializeIndex(std::vector<HistoryEntry> const& entries, bool restoreOptions) {
    std::string out;
    out.reserve(512 + entries.size() * 512);
    out += "{\"version\":1";
    appendKeyBool(out, "restoreOptions", restoreOptions);
    out += ",\"entries\":[";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) out.push_back(',');
        auto const& e = entries[i];
        out.push_back('{');
        appendKeyValue(out, "id", e.id, false);
        appendKeyValue(out, "fileName", e.fileName);
        appendKeyValue(out, "originalPath", e.originalPath);
        appendKeyValue(out, "cachedFile", e.cachedFile);
        appendKeyValue(out, "thumbFile", e.thumbFile);
        appendKeyValue(out, "mediaType", e.mediaType);
        appendKeyUint(out, "contentHash", e.contentHash);
        appendKeyUint(out, "fileSize", e.fileSize);
        appendKeyInt(out, "width", e.width);
        appendKeyInt(out, "height", e.height);
        appendKeyInt(out, "frameCount", e.frameCount);
        appendKeyInt(out, "addedAt", e.addedAt);
        appendKeyInt(out, "lastUsedAt", e.lastUsedAt);
        appendKeyInt(out, "lastImportedAt", e.lastImportedAt);
        appendKeyInt(out, "importCount", e.importCount);
        appendKeyBool(out, "pinned", e.pinned);

        out += ",\"options\":{";
        appendKeyInt(out, "maxDimension", e.options.maxDimension, false);
        appendKeyBool(out, "autoResolution", e.options.autoResolution);
        appendKeyInt(out, "maxColors", e.options.maxColors);
        appendKeyInt(out, "objectBudget", e.options.objectBudget);
        appendKeyInt(out, "maxFrames", e.options.maxFrames);
        appendKeyFloat(out, "pixelSize", e.options.pixelSize);
        appendKeyInt(out, "background", static_cast<int>(e.options.background));
        appendKeyInt(out, "backgroundTolerance", e.options.backgroundTolerance);
        appendKeyInt(out, "sampling", static_cast<int>(e.options.sampling));
        appendKeyInt(out, "mode", static_cast<int>(e.options.mode));
        appendKeyInt(out, "svgQuality", e.options.svgQuality);
        appendKeyBool(out, "dither", e.options.dither);
        appendKeyBool(out, "optimize", e.options.optimize);
        appendKeyBool(out, "loop", e.options.loop);
        appendKeyInt(out, "glow", static_cast<int>(e.options.glow));
        appendKeyBool(out, "motion", e.options.motion);
        appendKeyBool(out, "softBackdrop", e.options.softBackdrop);
        appendKeyFloat(out, "blurRadius", e.options.blurRadius);
        appendKeyFloat(out, "blurGlowDiameter", e.options.blurGlowDiameter);
        appendKeyBool(out, "gradientWash", e.options.gradientWash);
        out += "}}";
    }
    out += "]}";
    return out;
}

bool parseIndex(std::string_view raw, std::vector<HistoryEntry>& outEntries, bool& outRestoreOptions) {
    JsonCursor cur(raw);
    if (!cur.consume('{')) return false;
    if (cur.consume('}')) return true;

    outEntries.clear();
    while (true) {
        std::string key;
        if (!cur.parseString(key) || !cur.consume(':')) return false;
        if (key == "restoreOptions") {
            bool b = true;
            if (!cur.parseBool(b)) return false;
            outRestoreOptions = b;
        } else if (key == "entries") {
            if (!cur.consume('[')) return false;
            if (!cur.consume(']')) {
                while (true) {
                    HistoryEntry entry;
                    if (!parseEntryObject(cur, entry)) return false;
                    outEntries.push_back(std::move(entry));
                    if (cur.consume(']')) break;
                    if (!cur.consume(',')) return false;
                }
            }
        } else if (!cur.skipValue()) {
            return false;
        }
        if (cur.consume('}')) break;
        if (!cur.consume(',')) return false;
    }
    return true;
}

} // namespace

std::uint64_t computeHistoryHash(std::uint8_t const* data, std::size_t size) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= static_cast<std::uint64_t>(data[i]);
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::uint64_t computeHistoryHash(std::string const& text) {
    return computeHistoryHash(
        reinterpret_cast<std::uint8_t const*>(text.data()), text.size());
}

DownsampledRgba downsampleRgbaForThumbnail(
    std::uint8_t const* rgba,
    int width,
    int height,
    int maxDim
) {
    DownsampledRgba out;
    if (!rgba || width <= 0 || height <= 0 || maxDim <= 0) return out;
    if (width <= maxDim && height <= maxDim) {
        out.width = width;
        out.height = height;
        std::size_t const bytes = static_cast<std::size_t>(width) * height * 4;
        out.rgba.assign(rgba, rgba + bytes);
        return out;
    }

    float const scale = std::min(
        static_cast<float>(maxDim) / static_cast<float>(width),
        static_cast<float>(maxDim) / static_cast<float>(height));
    int const outW = std::max(1, static_cast<int>(std::lround(width * scale)));
    int const outH = std::max(1, static_cast<int>(std::lround(height * scale)));
    out.width = outW;
    out.height = outH;
    out.rgba.resize(static_cast<std::size_t>(outW) * outH * 4);

    for (int oy = 0; oy < outH; ++oy) {
        int const sy0 = (oy * height) / outH;
        int const sy1 = std::max(sy0 + 1, ((oy + 1) * height) / outH);
        int const stepY = std::max(1, (sy1 - sy0) / 8);
        for (int ox = 0; ox < outW; ++ox) {
            int const sx0 = (ox * width) / outW;
            int const sx1 = std::max(sx0 + 1, ((ox + 1) * width) / outW);
            int const stepX = std::max(1, (sx1 - sx0) / 8);

            std::uint64_t sumR = 0;
            std::uint64_t sumG = 0;
            std::uint64_t sumB = 0;
            std::uint64_t sumA = 0;
            std::uint64_t samples = 0;
            for (int sy = sy0; sy < sy1; sy += stepY) {
                std::size_t const rowOff = static_cast<std::size_t>(sy) * width;
                for (int sx = sx0; sx < sx1; sx += stepX) {
                    std::size_t const idx = (rowOff + sx) * 4;
                    std::uint64_t const a = rgba[idx + 3];
                    sumR += static_cast<std::uint64_t>(rgba[idx + 0]) * a;
                    sumG += static_cast<std::uint64_t>(rgba[idx + 1]) * a;
                    sumB += static_cast<std::uint64_t>(rgba[idx + 2]) * a;
                    sumA += a;
                    ++samples;
                }
            }

            std::size_t const dst = (static_cast<std::size_t>(oy) * outW + ox) * 4;
            if (samples == 0 || sumA == 0) {
                out.rgba[dst + 0] = 0;
                out.rgba[dst + 1] = 0;
                out.rgba[dst + 2] = 0;
                out.rgba[dst + 3] = 0;
            } else {
                out.rgba[dst + 0] = static_cast<std::uint8_t>(std::min<std::uint64_t>(255, sumR / sumA));
                out.rgba[dst + 1] = static_cast<std::uint8_t>(std::min<std::uint64_t>(255, sumG / sumA));
                out.rgba[dst + 2] = static_cast<std::uint8_t>(std::min<std::uint64_t>(255, sumB / sumA));
                out.rgba[dst + 3] = static_cast<std::uint8_t>(std::min<std::uint64_t>(255, sumA / samples));
            }
        }
    }
    return out;
}

GifImportHistoryStore::GifImportHistoryStore(std::filesystem::path baseDir)
    : m_baseDir(std::move(baseDir)) {}

std::filesystem::path GifImportHistoryStore::filesDir() const {
    return m_baseDir / "files";
}

std::filesystem::path GifImportHistoryStore::thumbsDir() const {
    return m_baseDir / "thumbs";
}

std::filesystem::path GifImportHistoryStore::indexPath() const {
    return m_baseDir / "history.json";
}

void GifImportHistoryStore::load() {
    std::lock_guard lock(m_mutex);
    loadLocked();
}

void GifImportHistoryStore::ensureLoadedLocked() {
    if (!m_loaded) loadLocked();
}

void GifImportHistoryStore::loadLocked() {
    m_loaded = true;
    m_entries.clear();
    m_restoreOptions = true;

    std::ifstream input(indexPath(), std::ios::binary);
    if (!input.is_open()) return;
    std::string raw{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    if (raw.empty()) return;

    std::vector<HistoryEntry> parsed;
    bool restore = true;
    if (!parseIndex(raw, parsed, restore)) return;
    m_entries = std::move(parsed);
    m_restoreOptions = restore;
    std::stable_sort(m_entries.begin(), m_entries.end(),
        [](HistoryEntry const& a, HistoryEntry const& b) {
            return a.lastUsedAt > b.lastUsedAt;
        });
}

bool GifImportHistoryStore::save() const {
    std::lock_guard lock(m_mutex);
    return saveLocked();
}

bool GifImportHistoryStore::saveLocked() const {
    std::error_code ec;
    std::filesystem::create_directories(m_baseDir, ec);
    if (ec) return false;
    auto const payload = serializeIndex(m_entries, m_restoreOptions);
    return paimon::file::writeAtomically(indexPath(), payload);
}

void GifImportHistoryStore::deleteEntryFilesLocked(HistoryEntry const& entry) const {
    std::error_code ec;
    if (!entry.thumbFile.empty()) {
        std::filesystem::remove(thumbsDir() / utf8ToPath(entry.thumbFile), ec);
    }
    if (!entry.cachedFile.empty()) {
        std::filesystem::remove(filesDir() / utf8ToPath(entry.cachedFile), ec);
    }
}

void GifImportHistoryStore::pruneLocked() {
    std::stable_sort(m_entries.begin(), m_entries.end(),
        [](HistoryEntry const& a, HistoryEntry const& b) {
            return a.lastUsedAt > b.lastUsedAt;
        });

    std::size_t pinnedCount = 0;
    std::size_t unpinnedCount = 0;
    std::vector<HistoryEntry> kept;
    kept.reserve(m_entries.size());

    for (auto& entry : m_entries) {
        if (entry.pinned) {
            if (pinnedCount < kMaxHistoryPinned) {
                ++pinnedCount;
                kept.push_back(std::move(entry));
            } else {
                deleteEntryFilesLocked(entry);
            }
        } else {
            if (unpinnedCount < kMaxHistoryUnpinned) {
                ++unpinnedCount;
                kept.push_back(std::move(entry));
            } else {
                deleteEntryFilesLocked(entry);
            }
        }
    }
    m_entries = std::move(kept);
}

std::string GifImportHistoryStore::record(HistoryRecordRequest const& request) {
    std::lock_guard lock(m_mutex);
    ensureLoadedLocked();

    std::int64_t const now = request.timestamp > 0 ? request.timestamp : currentEpochSeconds();
    std::string const origUtf8 = pathToUtf8(request.originalPath);
    std::string fileName = request.fileName;
    if (fileName.empty() && !request.originalPath.empty()) {
        fileName = pathToUtf8(request.originalPath.filename());
    }
    if (fileName.empty()) fileName = tx("imagen", "image");

    std::uint64_t hash = request.contentHash;
    if (hash == 0 && !request.sourceBytes.empty()) {
        hash = computeHistoryHash(request.sourceBytes.data(), request.sourceBytes.size());
    }
    if (hash == 0 && !origUtf8.empty()) {
        hash = computeHistoryHash(origUtf8);
    }
    std::uint64_t const fileSize = request.fileSize > 0
        ? request.fileSize
        : static_cast<std::uint64_t>(request.sourceBytes.size());

    // Ignore paths that already point inside our own cached files/ directory.
    std::error_code ec;
    bool isCachedPath = false;
    if (!request.originalPath.empty()) {
        auto const filesRoot = std::filesystem::weakly_canonical(filesDir(), ec);
        auto const cand = std::filesystem::weakly_canonical(request.originalPath, ec);
        if (!ec && !filesRoot.empty() && !cand.empty()) {
            auto const rel = cand.lexically_relative(filesRoot);
            if (!rel.empty() && rel.native().find(std::filesystem::path("..").native()) != 0) {
                isCachedPath = true;
            }
        }
    }

    auto it = m_entries.end();
    if (!request.existingId.empty()) {
        it = std::find_if(m_entries.begin(), m_entries.end(), [&](HistoryEntry const& e) {
            return e.id == request.existingId;
        });
    }
    if (it == m_entries.end() && hash != 0) {
        it = std::find_if(m_entries.begin(), m_entries.end(), [&](HistoryEntry const& e) {
            return e.contentHash == hash && e.fileName == fileName;
        });
    }
    if (it == m_entries.end() && !origUtf8.empty() && !isCachedPath) {
        it = std::find_if(m_entries.begin(), m_entries.end(), [&](HistoryEntry const& e) {
            return e.originalPath == origUtf8;
        });
    }

    HistoryEntry entry;
    if (it != m_entries.end()) {
        entry = std::move(*it);
        m_entries.erase(it);
    } else {
        char idBuf[64];
        std::snprintf(idBuf, sizeof(idBuf), "h_%016llx_%llu",
            static_cast<unsigned long long>(hash ^ static_cast<std::uint64_t>(now)),
            static_cast<unsigned long long>(++m_sequence));
        entry.id = idBuf;
        entry.addedAt = now;
    }

    entry.fileName = fileName;
    if (!origUtf8.empty() && !isCachedPath) {
        entry.originalPath = origUtf8;
    }
    if (!request.mediaType.empty()) entry.mediaType = request.mediaType;
    else if (entry.mediaType.empty()) entry.mediaType = "IMG";

    if (hash != 0) entry.contentHash = hash;
    if (fileSize > 0) entry.fileSize = fileSize;
    if (request.width > 0) entry.width = request.width;
    if (request.height > 0) entry.height = request.height;
    entry.frameCount = std::max(1, request.frameCount);
    entry.lastUsedAt = now;
    if (request.markImported) {
        entry.lastImportedAt = now;
        ++entry.importCount;
    }
    entry.options = clampRestoredOptions(request.options);

    if (!request.sourceBytes.empty() &&
        request.sourceBytes.size() <= kMaxHistoryCachedFileBytes) {
        std::filesystem::create_directories(filesDir(), ec);
        if (!ec) {
            std::string ext = sanitizeExtension(request.originalPath);
            if (ext == ".bin" && !entry.mediaType.empty()) {
                ext = fallbackExtensionForMediaType(entry.mediaType);
            }
            std::string const cachedName = entry.id + ext;
            auto const target = filesDir() / utf8ToPath(cachedName);
            if (!regularFileExists(target) || entry.cachedFile != cachedName) {
                if (paimon::file::writeAtomically(target, request.sourceBytes)) {
                    if (!entry.cachedFile.empty() && entry.cachedFile != cachedName) {
                        std::filesystem::remove(filesDir() / utf8ToPath(entry.cachedFile), ec);
                    }
                    entry.cachedFile = cachedName;
                }
            }
        }
    }

    if (!request.thumbPng.empty()) {
        std::filesystem::create_directories(thumbsDir(), ec);
        if (!ec) {
            std::string const thumbName = entry.id + ".png";
            auto const target = thumbsDir() / utf8ToPath(thumbName);
            if (paimon::file::writeAtomically(target, request.thumbPng)) {
                entry.thumbFile = thumbName;
            }
        }
    }

    std::string const resultingId = entry.id;
    m_entries.insert(m_entries.begin(), std::move(entry));
    pruneLocked();
    saveLocked();
    return resultingId;
}

bool GifImportHistoryStore::updateThumbnail(
    std::string const& id,
    std::vector<std::uint8_t> const& thumbPng
) {
    if (id.empty() || thumbPng.empty()) return false;
    std::lock_guard lock(m_mutex);
    ensureLoadedLocked();
    auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](HistoryEntry const& e) {
        return e.id == id;
    });
    if (it == m_entries.end()) return false;
    std::error_code ec;
    std::filesystem::create_directories(thumbsDir(), ec);
    if (ec) return false;
    std::string const thumbName = it->id + ".png";
    if (!paimon::file::writeAtomically(thumbsDir() / utf8ToPath(thumbName), thumbPng)) {
        return false;
    }
    if (it->thumbFile != thumbName) {
        it->thumbFile = thumbName;
        saveLocked();
    }
    return true;
}

bool GifImportHistoryStore::updateOptions(std::string const& id, Options const& options) {
    if (id.empty()) return false;
    std::lock_guard lock(m_mutex);
    ensureLoadedLocked();
    auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](HistoryEntry const& e) {
        return e.id == id;
    });
    if (it == m_entries.end()) return false;
    it->options = clampRestoredOptions(options);
    return saveLocked();
}

bool GifImportHistoryStore::markImported(
    std::string const& id,
    Options const& options,
    std::int64_t timestamp
) {
    if (id.empty()) return false;
    std::lock_guard lock(m_mutex);
    ensureLoadedLocked();
    auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](HistoryEntry const& e) {
        return e.id == id;
    });
    if (it == m_entries.end()) return false;
    std::int64_t const now = timestamp > 0 ? timestamp : currentEpochSeconds();
    it->options = clampRestoredOptions(options);
    it->lastUsedAt = now;
    it->lastImportedAt = now;
    ++it->importCount;
    HistoryEntry moved = std::move(*it);
    m_entries.erase(it);
    m_entries.insert(m_entries.begin(), std::move(moved));
    return saveLocked();
}

bool GifImportHistoryStore::setPinned(std::string const& id, bool pinned) {
    if (id.empty()) return false;
    std::lock_guard lock(m_mutex);
    ensureLoadedLocked();
    auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](HistoryEntry const& e) {
        return e.id == id;
    });
    if (it == m_entries.end()) return false;
    it->pinned = pinned;
    pruneLocked();
    return saveLocked();
}

bool GifImportHistoryStore::remove(std::string const& id) {
    if (id.empty()) return false;
    std::lock_guard lock(m_mutex);
    ensureLoadedLocked();
    auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](HistoryEntry const& e) {
        return e.id == id;
    });
    if (it == m_entries.end()) return false;
    deleteEntryFilesLocked(*it);
    m_entries.erase(it);
    return saveLocked();
}

std::size_t GifImportHistoryStore::clear(bool keepPinned) {
    std::lock_guard lock(m_mutex);
    ensureLoadedLocked();
    std::size_t removed = 0;
    std::vector<HistoryEntry> kept;
    kept.reserve(m_entries.size());
    for (auto& entry : m_entries) {
        if (keepPinned && entry.pinned) {
            kept.push_back(std::move(entry));
        } else {
            deleteEntryFilesLocked(entry);
            ++removed;
        }
    }
    m_entries = std::move(kept);
    if (removed > 0) saveLocked();
    return removed;
}

bool GifImportHistoryStore::restoreOptions() const {
    std::lock_guard lock(m_mutex);
    const_cast<GifImportHistoryStore*>(this)->ensureLoadedLocked();
    return m_restoreOptions;
}

void GifImportHistoryStore::setRestoreOptions(bool enabled) {
    std::lock_guard lock(m_mutex);
    ensureLoadedLocked();
    if (m_restoreOptions == enabled) return;
    m_restoreOptions = enabled;
    saveLocked();
}

std::vector<HistoryEntry> GifImportHistoryStore::entries() const {
    std::lock_guard lock(m_mutex);
    const_cast<GifImportHistoryStore*>(this)->ensureLoadedLocked();
    return m_entries;
}

std::optional<HistoryEntry> GifImportHistoryStore::findById(std::string const& id) const {
    std::lock_guard lock(m_mutex);
    const_cast<GifImportHistoryStore*>(this)->ensureLoadedLocked();
    for (auto const& entry : m_entries) {
        if (entry.id == id) return entry;
    }
    return std::nullopt;
}

std::filesystem::path GifImportHistoryStore::resolveLoadPath(HistoryEntry const& entry) const {
    auto const orig = utf8ToPath(entry.originalPath);
    if (regularFileExists(orig)) return orig;
    if (!entry.cachedFile.empty()) {
        auto const cached = filesDir() / utf8ToPath(entry.cachedFile);
        if (regularFileExists(cached)) return cached;
    }
    return {};
}

std::filesystem::path GifImportHistoryStore::resolveThumbPath(HistoryEntry const& entry) const {
    if (entry.thumbFile.empty()) return {};
    auto const thumb = thumbsDir() / utf8ToPath(entry.thumbFile);
    return regularFileExists(thumb) ? thumb : std::filesystem::path{};
}

bool GifImportHistoryStore::isSourceAvailable(HistoryEntry const& entry) const {
    return !resolveLoadPath(entry).empty();
}

#ifdef PAIM_USE_GEODE
GifImportHistoryStore& historyStore() {
    static auto* store = new GifImportHistoryStore(
        paimon::paths::toStdPath(geode::Mod::get()->getSaveDir()) / "gif-import-history");
    return *store;
}

std::vector<std::uint8_t> encodeThumbnailPng(std::uint8_t const* rgba, int width, int height) {
    auto const down = downsampleRgbaForThumbnail(rgba, width, height, kHistoryThumbMaxDim);
    if (down.width <= 0 || down.height <= 0 || down.rgba.empty()) return {};
    std::vector<std::uint8_t> png;
    if (!ImageConverter::rgbaToPngBuffer(
            down.rgba.data(),
            static_cast<std::uint32_t>(down.width),
            static_cast<std::uint32_t>(down.height),
            png)) {
        return {};
    }
    return png;
}
#endif

} // namespace paimon::gifimport
