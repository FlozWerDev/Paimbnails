#include "GlyphComposer.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <set>

namespace paimon::fonts {

namespace {

// ---------- .fnt text parsing ----------

std::string_view trimView(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

bool startsWithWord(std::string_view line, std::string_view word) {
    if (line.size() < word.size() || line.substr(0, word.size()) != word) return false;
    return line.size() == word.size() || line[word.size()] == ' ' || line[word.size()] == '\t';
}

std::optional<std::string_view> findValue(std::string_view line, std::string_view key) {
    std::size_t pos = 0;
    while ((pos = line.find(key, pos)) != std::string_view::npos) {
        bool const boundary = pos == 0 || line[pos - 1] == ' ' || line[pos - 1] == '\t';
        std::size_t const eq = pos + key.size();
        if (boundary && eq < line.size() && line[eq] == '=') {
            std::size_t start = eq + 1;
            if (start < line.size() && line[start] == '"') {
                auto const close = line.find('"', start + 1);
                if (close == std::string_view::npos) return line.substr(start + 1);
                return line.substr(start + 1, close - start - 1);
            }
            std::size_t end = start;
            while (end < line.size() && line[end] != ' ' && line[end] != '\t' && line[end] != '\r') ++end;
            return line.substr(start, end - start);
        }
        pos = eq;
    }
    return std::nullopt;
}

int intValue(std::string_view line, std::string_view key, int fallback = 0) {
    auto v = findValue(line, key);
    if (!v || v->empty()) return fallback;
    std::string_view s = *v;
    // GD's files contain "-0"; from_chars accepts it.
    int out = fallback;
    auto res = std::from_chars(s.data(), s.data() + s.size(), out);
    return res.ec == std::errc{} ? out : fallback;
}

// ---------- image helpers (premultiplied float RGBA) ----------

struct Layer {
    int w = 0;
    int h = 0;
    std::vector<float> px; // premultiplied r,g,b,a in 0..1

    float* at(int x, int y) { return &px[(static_cast<std::size_t>(y) * w + x) * 4]; }
    float const* at(int x, int y) const { return &px[(static_cast<std::size_t>(y) * w + x) * 4]; }
};

Layer cropGlyph(RgbaImage const& atlas, FntChar const& c) {
    Layer out;
    out.w = std::max(0, c.width);
    out.h = std::max(0, c.height);
    out.px.assign(static_cast<std::size_t>(out.w) * out.h * 4, 0.f);
    for (int y = 0; y < out.h; ++y) {
        int const sy = c.y + y;
        if (sy < 0 || sy >= atlas.height) continue;
        for (int x = 0; x < out.w; ++x) {
            int const sx = c.x + x;
            if (sx < 0 || sx >= atlas.width) continue;
            auto const* s = &atlas.pixels[(static_cast<std::size_t>(sy) * atlas.width + sx) * 4];
            float const a = s[3] / 255.f;
            float* d = out.at(x, y);
            d[0] = s[0] / 255.f * a;
            d[1] = s[1] / 255.f * a;
            d[2] = s[2] / 255.f * a;
            d[3] = a;
        }
    }
    return out;
}

// Box-filter resample (area average); good for the downscales used for marks.
Layer resample(Layer const& src, int dw, int dh) {
    Layer out;
    out.w = std::max(1, dw);
    out.h = std::max(1, dh);
    out.px.assign(static_cast<std::size_t>(out.w) * out.h * 4, 0.f);
    if (src.w == 0 || src.h == 0) return out;

    // horizontal pass
    Layer tmp;
    tmp.w = out.w;
    tmp.h = src.h;
    tmp.px.assign(static_cast<std::size_t>(tmp.w) * tmp.h * 4, 0.f);
    float const sx = static_cast<float>(src.w) / out.w;
    for (int x = 0; x < out.w; ++x) {
        float const x0 = x * sx;
        float const x1 = std::min<float>(src.w, (x + 1) * sx);
        for (int y = 0; y < src.h; ++y) {
            float acc[4] = {0, 0, 0, 0};
            float wsum = 0.f;
            for (int ix = static_cast<int>(std::floor(x0)); ix < static_cast<int>(std::ceil(x1)); ++ix) {
                float const w = std::min<float>(ix + 1, x1) - std::max<float>(ix, x0);
                if (w <= 0.f || ix < 0 || ix >= src.w) continue;
                auto const* p = src.at(ix, y);
                for (int k = 0; k < 4; ++k) acc[k] += p[k] * w;
                wsum += w;
            }
            float* d = tmp.at(x, y);
            for (int k = 0; k < 4; ++k) d[k] = wsum > 0.f ? acc[k] / wsum : 0.f;
        }
    }
    // vertical pass
    float const sy = static_cast<float>(src.h) / out.h;
    for (int y = 0; y < out.h; ++y) {
        float const y0 = y * sy;
        float const y1 = std::min<float>(src.h, (y + 1) * sy);
        for (int x = 0; x < out.w; ++x) {
            float acc[4] = {0, 0, 0, 0};
            float wsum = 0.f;
            for (int iy = static_cast<int>(std::floor(y0)); iy < static_cast<int>(std::ceil(y1)); ++iy) {
                float const w = std::min<float>(iy + 1, y1) - std::max<float>(iy, y0);
                if (w <= 0.f || iy < 0 || iy >= tmp.h) continue;
                auto const* p = tmp.at(x, iy);
                for (int k = 0; k < 4; ++k) acc[k] += p[k] * w;
                wsum += w;
            }
            float* d = out.at(x, y);
            for (int k = 0; k < 4; ++k) d[k] = wsum > 0.f ? acc[k] / wsum : 0.f;
        }
    }
    return out;
}

Layer mirrorX(Layer const& src) {
    Layer out = src;
    for (int y = 0; y < src.h; ++y) {
        for (int x = 0; x < src.w; ++x) {
            std::copy_n(src.at(src.w - 1 - x, y), 4, out.at(x, y));
        }
    }
    return out;
}

Layer rotate180(Layer const& src) {
    Layer out = src;
    for (int y = 0; y < src.h; ++y) {
        for (int x = 0; x < src.w; ++x) {
            std::copy_n(src.at(src.w - 1 - x, src.h - 1 - y), 4, out.at(x, y));
        }
    }
    return out;
}

// Rotating a glyph 180 degrees also flips its vertical fill gradient (goldFont goes
// yellow -> orange top to bottom). Re-tint every row so the gradient matches the
// original glyph again. White fonts (bigFont) are unaffected since the ratio is ~1.
void restoreVerticalGradient(Layer& rotated, Layer const& original) {
    int const h = original.h;
    if (h <= 0 || rotated.h != h) return;
    std::vector<std::array<float, 3>> fill(h, {0.f, 0.f, 0.f});
    std::vector<bool> has(h, false);
    for (int y = 0; y < h; ++y) {
        float acc[3] = {0, 0, 0};
        int count = 0;
        for (int x = 0; x < original.w; ++x) {
            auto const* p = original.at(x, y);
            if (p[3] < 0.95f) continue;
            float const lum = (p[0] + p[1] + p[2]) / (3.f * p[3]);
            if (lum < 0.55f) continue; // skip the dark outline and shadow
            for (int k = 0; k < 3; ++k) acc[k] += p[k] / p[3];
            ++count;
        }
        if (count > 0) {
            for (int k = 0; k < 3; ++k) fill[y][k] = acc[k] / count;
            has[y] = true;
        }
    }
    // fill rows without interior pixels from the nearest row that has them
    for (int y = 0; y < h; ++y) {
        if (has[y]) continue;
        for (int d = 1; d < h; ++d) {
            if (y - d >= 0 && has[y - d]) { fill[y] = fill[y - d]; break; }
            if (y + d < h && has[y + d]) { fill[y] = fill[y + d]; break; }
        }
    }
    // smooth across rows; single rows can be dominated by highlight or outline pixels
    int const radius = std::max(1, h / 10);
    std::vector<std::array<float, 3>> smooth(h);
    for (int y = 0; y < h; ++y) {
        float acc[3] = {0, 0, 0};
        int count = 0;
        for (int d = -radius; d <= radius; ++d) {
            int const yy = std::clamp(y + d, 0, h - 1);
            for (int k = 0; k < 3; ++k) acc[k] += fill[yy][k];
            ++count;
        }
        for (int k = 0; k < 3; ++k) smooth[y][k] = acc[k] / count;
    }
    fill = std::move(smooth);
    for (int y = 0; y < h; ++y) {
        auto const& want = fill[y];
        auto const& have = fill[h - 1 - y];
        for (int x = 0; x < rotated.w; ++x) {
            float* p = rotated.at(x, y);
            for (int k = 0; k < 3; ++k) {
                float const ratio = have[k] > 0.02f ? std::clamp(want[k] / have[k], 0.4f, 2.5f) : 1.f;
                p[k] = std::min(p[3], p[k] * ratio);
            }
        }
    }
}

// "over" composite of src onto dst at (ox, oy).
void blit(Layer& dst, Layer const& src, int ox, int oy) {
    for (int y = 0; y < src.h; ++y) {
        int const dy = oy + y;
        if (dy < 0 || dy >= dst.h) continue;
        for (int x = 0; x < src.w; ++x) {
            int const dx = ox + x;
            if (dx < 0 || dx >= dst.w) continue;
            auto const* s = src.at(x, y);
            float* d = dst.at(dx, dy);
            float const inv = 1.f - s[3];
            for (int k = 0; k < 4; ++k) d[k] = s[k] + d[k] * inv;
        }
    }
}

struct Bounds {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0; // exclusive
    int y1 = 0; // exclusive
    bool valid = false;
    float cx() const { return (x0 + x1) * 0.5f; }
};

// bounding box of clearly visible pixels; GD glyphs carry soft padding around the outline.
Bounds opaqueBounds(Layer const& l, float threshold = 0.25f) {
    Bounds b;
    b.x0 = l.w;
    b.y0 = l.h;
    for (int y = 0; y < l.h; ++y) {
        for (int x = 0; x < l.w; ++x) {
            if (l.at(x, y)[3] >= threshold) {
                b.x0 = std::min(b.x0, x);
                b.y0 = std::min(b.y0, y);
                b.x1 = std::max(b.x1, x + 1);
                b.y1 = std::max(b.y1, y + 1);
                b.valid = true;
            }
        }
    }
    if (!b.valid) b = Bounds{0, 0, l.w, l.h, false};
    return b;
}

// ---------- recipes ----------

enum class MarkKind { Tilde, Acute, Diaeresis };

struct Recipe {
    int codepoint;
    int base;
    std::optional<MarkKind> mark;
    bool rotate = false; // rotate the base 180 degrees (¡ ¿)
};

constexpr Recipe kRecipes[] = {
    {0x00D1, 'N', MarkKind::Tilde},     // Ñ
    {0x00F1, 'n', MarkKind::Tilde},     // ñ
    {0x00C1, 'A', MarkKind::Acute},     // Á
    {0x00C9, 'E', MarkKind::Acute},     // É
    {0x00CD, 'I', MarkKind::Acute},     // Í
    {0x00D3, 'O', MarkKind::Acute},     // Ó
    {0x00DA, 'U', MarkKind::Acute},     // Ú
    {0x00E1, 'a', MarkKind::Acute},     // á
    {0x00E9, 'e', MarkKind::Acute},     // é
    {0x00ED, 'i', MarkKind::Acute},     // í
    {0x00F3, 'o', MarkKind::Acute},     // ó
    {0x00FA, 'u', MarkKind::Acute},     // ú
    {0x00DC, 'U', MarkKind::Diaeresis}, // Ü
    {0x00FC, 'u', MarkKind::Diaeresis}, // ü
    {0x00BF, '?', std::nullopt, true},  // ¿
    {0x00A1, '!', std::nullopt, true},  // ¡
};

struct BuiltGlyph {
    int codepoint = 0;
    int base = 0;
    Layer image;
    int xoffset = 0;
    int yoffset = 0;
    int xadvance = 0;
};

std::optional<Layer> buildMark(FntFile const& fnt, RgbaImage const& atlas, MarkKind kind) {
    auto glyph = [&](int id) -> std::optional<Layer> {
        auto it = fnt.chars.find(id);
        if (it == fnt.chars.end() || it->second.width <= 0 || it->second.height <= 0) return std::nullopt;
        return cropGlyph(atlas, it->second);
    };
    switch (kind) {
        case MarkKind::Tilde:
            return glyph('~');
        case MarkKind::Acute: {
            // GD fonts ship a grave (`); mirrored it reads as an acute accent.
            if (auto g = glyph('`')) return mirrorX(*g);
            if (auto g = glyph('\'')) return g;
            return std::nullopt;
        }
        case MarkKind::Diaeresis: {
            auto dot = glyph('.');
            if (!dot) return std::nullopt;
            auto const b = opaqueBounds(*dot);
            int const visW = std::max(1, b.x1 - b.x0);
            // two dots separated by roughly one dot width so they read as ¨ when scaled down
            int const gap = std::max(1, static_cast<int>(std::lround(visW * 0.95f)));
            Layer pair;
            pair.w = dot->w + visW + gap;
            pair.h = dot->h;
            pair.px.assign(static_cast<std::size_t>(pair.w) * pair.h * 4, 0.f);
            blit(pair, *dot, 0, 0);
            blit(pair, *dot, visW + gap, 0);
            return pair;
        }
    }
    return std::nullopt;
}

std::optional<BuiltGlyph> buildGlyph(FntFile const& fnt, RgbaImage const& atlas, Recipe const& r) {
    auto baseIt = fnt.chars.find(r.base);
    if (baseIt == fnt.chars.end()) return std::nullopt;
    FntChar const& baseDef = baseIt->second;
    if (baseDef.width <= 0 || baseDef.height <= 0) return std::nullopt;

    Layer base = cropGlyph(atlas, baseDef);
    BuiltGlyph out;
    out.codepoint = r.codepoint;
    out.base = r.base;
    out.xadvance = baseDef.xadvance;
    out.xoffset = baseDef.xoffset;

    if (r.rotate) {
        out.image = rotate180(base);
        restoreVerticalGradient(out.image, base);
        // hang slightly below the baseline like Spanish inverted punctuation.
        int const drop = static_cast<int>(std::lround(baseDef.height * 0.16f));
        out.yoffset = baseDef.yoffset + drop;
        return out;
    }

    if (!r.mark) return std::nullopt;
    auto markRaw = buildMark(fnt, atlas, *r.mark);
    if (!markRaw) return std::nullopt;

    auto const baseB = opaqueBounds(base);
    auto const rawB = opaqueBounds(*markRaw);
    int const baseVisW = std::max(1, baseB.x1 - baseB.x0);
    int const baseVisH = std::max(1, baseB.y1 - baseB.y0);
    int const rawVisW = std::max(1, rawB.x1 - rawB.x0);

    // width of the mark relative to the visible width of the letter
    float widthRatio = 0.66f;
    float maxScale = 0.80f;
    switch (*r.mark) {
        case MarkKind::Tilde: widthRatio = 0.74f; maxScale = 0.82f; break;
        case MarkKind::Acute: widthRatio = 0.46f; maxScale = 0.80f; break;
        case MarkKind::Diaeresis: widthRatio = 0.80f; maxScale = 0.78f; break;
    }
    // narrow letters (I, i) would get a tiny accent; keep a sensible floor.
    float const scale = std::clamp(baseVisW * widthRatio / rawVisW, 0.42f, maxScale);
    int const mw = std::max(1, static_cast<int>(std::lround(markRaw->w * scale)));
    int const mh = std::max(1, static_cast<int>(std::lround(markRaw->h * scale)));
    Layer mark = resample(*markRaw, mw, mh);
    auto const markB = opaqueBounds(mark);

    // place the mark's visible bottom slightly into the letter's top outline so the
    // two outlines fuse instead of leaving a hairline seam.
    int const overlap = std::max(0, static_cast<int>(std::lround(baseVisH * 0.035f)));
    int markY = baseB.y0 - markB.y1 + overlap; // in base-local coordinates (may be negative)
    float centerShift = 0.f;
    if (*r.mark == MarkKind::Acute) centerShift = baseVisW * 0.04f; // acute leans right
    int markX = static_cast<int>(std::lround(baseB.cx() + centerShift - markB.cx()));

    int const left = std::min(0, markX);
    int const top = std::min(0, markY);
    int const right = std::max(base.w, markX + mark.w);
    int const bottom = std::max(base.h, markY + mark.h);

    Layer canvas;
    canvas.w = right - left;
    canvas.h = bottom - top;
    canvas.px.assign(static_cast<std::size_t>(canvas.w) * canvas.h * 4, 0.f);
    blit(canvas, base, -left, -top);
    blit(canvas, mark, markX - left, markY - top);

    out.image = std::move(canvas);
    out.xoffset = baseDef.xoffset + left;
    out.yoffset = baseDef.yoffset + top;
    return out;
}

} // namespace

bool parseFnt(std::string_view text, FntFile& out) {
    out = FntFile{};
    bool sawCommon = false;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        auto const nl = text.find('\n', pos);
        auto line = trimView(text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos));
        pos = nl == std::string_view::npos ? text.size() + 1 : nl + 1;
        if (line.empty()) continue;

        if (startsWithWord(line, "info")) {
            out.infoLine = std::string(line);
        } else if (startsWithWord(line, "common")) {
            out.lineHeight = intValue(line, "lineHeight");
            out.base = intValue(line, "base");
            out.scaleW = intValue(line, "scaleW");
            out.scaleH = intValue(line, "scaleH");
            out.pages = intValue(line, "pages", 1);
            sawCommon = true;
        } else if (startsWithWord(line, "page")) {
            if (intValue(line, "id") == 0) {
                if (auto f = findValue(line, "file")) out.pageFile = std::string(*f);
            }
        } else if (startsWithWord(line, "char")) {
            FntChar c;
            c.id = intValue(line, "id", -1);
            if (c.id < 0) continue;
            c.x = intValue(line, "x");
            c.y = intValue(line, "y");
            c.width = intValue(line, "width");
            c.height = intValue(line, "height");
            c.xoffset = intValue(line, "xoffset");
            c.yoffset = intValue(line, "yoffset");
            c.xadvance = intValue(line, "xadvance");
            c.page = intValue(line, "page");
            c.chnl = intValue(line, "chnl");
            out.chars[c.id] = c;
        } else if (startsWithWord(line, "kerning")) {
            out.kernings.emplace_back(intValue(line, "first"), intValue(line, "second"), intValue(line, "amount"));
        }
    }
    return sawCommon && !out.chars.empty();
}

std::string serializeFnt(FntFile const& fnt) {
    std::string s;
    s.reserve(64 * (fnt.chars.size() + fnt.kernings.size()) + 256);
    s += fnt.infoLine.empty() ? std::string("info face=\"Paimon\" size=32") : fnt.infoLine;
    s += '\n';
    s += "common lineHeight=" + std::to_string(fnt.lineHeight) + " base=" + std::to_string(fnt.base)
        + " scaleW=" + std::to_string(fnt.scaleW) + " scaleH=" + std::to_string(fnt.scaleH)
        + " pages=1 packed=0\n";
    s += "page id=0 file=\"" + fnt.pageFile + "\"\n";
    s += "chars count=" + std::to_string(fnt.chars.size()) + "\n";
    for (auto const& [id, c] : fnt.chars) {
        s += "char id=" + std::to_string(c.id) + " x=" + std::to_string(c.x) + " y=" + std::to_string(c.y)
            + " width=" + std::to_string(c.width) + " height=" + std::to_string(c.height)
            + " xoffset=" + std::to_string(c.xoffset) + " yoffset=" + std::to_string(c.yoffset)
            + " xadvance=" + std::to_string(c.xadvance) + " page=0 chnl=" + std::to_string(c.chnl) + "\n";
    }
    if (!fnt.kernings.empty()) {
        s += "kernings count=" + std::to_string(fnt.kernings.size()) + "\n";
        for (auto const& [a, b, amount] : fnt.kernings) {
            s += "kerning first=" + std::to_string(a) + " second=" + std::to_string(b)
                + " amount=" + std::to_string(amount) + "\n";
        }
    }
    return s;
}

std::vector<int> const& extendedCodepoints() {
    static std::vector<int> const cps = [] {
        std::vector<int> v;
        for (auto const& r : kRecipes) v.push_back(r.codepoint);
        return v;
    }();
    return cps;
}

bool composeExtendedFont(FntFile const& src, RgbaImage const& atlas, std::string pageFile,
    ComposeResult& out) {
    if (src.pages != 1 || atlas.width <= 0 || atlas.height <= 0) return false;
    if (atlas.pixels.size() != static_cast<std::size_t>(atlas.width) * atlas.height * 4) return false;

    std::vector<BuiltGlyph> built;
    for (auto const& r : kRecipes) {
        if (src.chars.count(r.codepoint)) continue; // a texture pack may already ship it
        if (auto g = buildGlyph(src, atlas, r)) built.push_back(std::move(*g));
    }
    if (built.empty()) return false;

    // shelf-pack below the original atlas
    constexpr int kPad = 2;
    int const width = atlas.width;
    int x = kPad;
    int y = atlas.height + kPad;
    int rowH = 0;
    std::vector<std::pair<int, int>> placement;
    placement.reserve(built.size());
    for (auto const& g : built) {
        if (g.image.w + kPad * 2 > width) return false;
        if (x + g.image.w + kPad > width) {
            x = kPad;
            y += rowH + kPad;
            rowH = 0;
        }
        placement.emplace_back(x, y);
        x += g.image.w + kPad;
        rowH = std::max(rowH, g.image.h);
    }
    int height = y + rowH + kPad;
    height = (height + 3) & ~3;

    out = ComposeResult{};
    out.atlas.width = width;
    out.atlas.height = height;
    out.atlas.pixels.assign(static_cast<std::size_t>(width) * height * 4, 0);
    std::copy(atlas.pixels.begin(), atlas.pixels.end(), out.atlas.pixels.begin());

    out.fnt = src;
    out.fnt.scaleW = width;
    out.fnt.scaleH = height;
    out.fnt.pageFile = std::move(pageFile);

    std::set<int> addedSet;
    for (std::size_t i = 0; i < built.size(); ++i) {
        auto const& g = built[i];
        auto const [px, py] = placement[i];
        for (int yy = 0; yy < g.image.h; ++yy) {
            for (int xx = 0; xx < g.image.w; ++xx) {
                auto const* s = g.image.at(xx, yy);
                auto* d = &out.atlas.pixels[(static_cast<std::size_t>(py + yy) * width + px + xx) * 4];
                float const a = std::clamp(s[3], 0.f, 1.f);
                auto toByte = [](float v) {
                    return static_cast<std::uint8_t>(std::clamp(std::lround(v * 255.f), 0L, 255L));
                };
                if (a > 0.f) {
                    d[0] = toByte(s[0] / a);
                    d[1] = toByte(s[1] / a);
                    d[2] = toByte(s[2] / a);
                } else {
                    d[0] = d[1] = d[2] = 0;
                }
                d[3] = toByte(a);
            }
        }
        FntChar c;
        c.id = g.codepoint;
        c.x = px;
        c.y = py;
        c.width = g.image.w;
        c.height = g.image.h;
        c.xoffset = g.xoffset;
        c.yoffset = g.yoffset;
        c.xadvance = g.xadvance;
        c.chnl = src.chars.at(g.base).chnl;
        out.fnt.chars[c.id] = c;
        out.added.push_back(g.codepoint);
        addedSet.insert(g.codepoint);
    }

    // letters inherit the kerning of the letter they are built from.
    std::vector<std::tuple<int, int, int>> extra;
    for (auto const& g : built) {
        if (g.base == '?' || g.base == '!') continue;
        for (auto const& [a, b, amount] : src.kernings) {
            if (a == g.base) extra.emplace_back(g.codepoint, b, amount);
            if (b == g.base) extra.emplace_back(a, g.codepoint, amount);
        }
    }
    out.fnt.kernings.insert(out.fnt.kernings.end(), extra.begin(), extra.end());
    return true;
}

} // namespace paimon::fonts
