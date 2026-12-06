#pragma once

// Internal helpers shared by the PaiForge implementation files.

#include "../kernel/PaiBlockCatalog.hpp"
#include "PaiGraph.hpp"

#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::mods::forge_ui {

inline cocos2d::ccColor3B hexColor(std::string const& hex, cocos2d::ccColor3B fallback = {200, 200, 200}) {
    std::string h = hex;
    if (!h.empty() && h[0] == '#') h.erase(h.begin());
    if (h.size() < 6) return fallback;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int v[6];
    for (int i = 0; i < 6; ++i) {
        v[i] = nib(h[static_cast<size_t>(i)]);
        if (v[i] < 0) return fallback;
    }
    return {static_cast<GLubyte>(v[0] * 16 + v[1]), static_cast<GLubyte>(v[2] * 16 + v[3]), static_cast<GLubyte>(v[4] * 16 + v[5])};
}

inline std::string toHex(cocos2d::ccColor3B c) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", c.r, c.g, c.b);
    return buf;
}

inline cocos2d::ccColor3B mix(cocos2d::ccColor3B a, cocos2d::ccColor3B b, float t) {
    auto l = [t](GLubyte x, GLubyte y) {
        return static_cast<GLubyte>(std::clamp(static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * t, 0.f, 255.f));
    };
    return {l(a.r, b.r), l(a.g, b.g), l(a.b, b.b)};
}

inline cocos2d::ccColor4F col4(cocos2d::ccColor3B c, float a = 1.f) {
    return {c.r / 255.f, c.g / 255.f, c.b / 255.f, a};
}

inline cocos2d::ccColor3B catColor(BlockCategory cat) {
    auto c = categoryColor(cat);
    return {c.r, c.g, c.b};
}

inline char const* shapeName(BlockShape s, bool es) {
    switch (s) {
        case BlockShape::Hat: return es ? "Evento (inicia un guion)" : "Event (starts a script)";
        case BlockShape::Command: return es ? "Accion" : "Action";
        case BlockShape::CBlock: return es ? "Contenedor (tiene bloques dentro)" : "Container (holds blocks)";
        case BlockShape::Reporter: return es ? "Valor (se conecta a un parametro)" : "Value (wire into a parameter)";
        case BlockShape::Boolean: return es ? "Condicion si/no (se conecta a un parametro)" : "Yes/no condition (wire into a parameter)";
    }
    return "";
}

inline char const* shapeTag(BlockShape s) {
    switch (s) {
        case BlockShape::Hat: return "^";
        case BlockShape::Command: return ">";
        case BlockShape::CBlock: return "[]";
        case BlockShape::Reporter: return "()";
        case BlockShape::Boolean: return "<>";
    }
    return "";
}

inline std::string capsText(uint32_t caps) {
    std::string out;
    for (auto const& c : capabilityNames(caps)) {
        if (!out.empty()) out += ", ";
        out += c;
    }
    return out;
}

inline geode::NineSlice* makeGdFrame(char const* texture, cocos2d::CCSize size,
                                      cocos2d::ccColor3B tint = {255, 255, 255}, GLubyte opacity = 255,
                                      float scaleMul = 0.f) {
    auto* slice = paimon::SpriteHelper::safeCreateNineSliceFromFile(texture);
    if (!slice) return paimon::ui::makeInset(size, opacity, tint);
    float mul = scaleMul;
    if (mul <= 0.f) {
        float const minDim = std::min(size.width, size.height);
        if (texture && std::string_view(texture).starts_with("GJ_button")) {
            mul = std::clamp(minDim / 36.f, 0.24f, 0.65f);
        } else {
            mul = std::clamp(minDim / 60.f, 0.22f, 0.55f);
        }
    }
    slice->setScaleMultiplier(mul);
    slice->setContentSize(size);
    slice->setAnchorPoint({0.f, 0.f});
    slice->setColor(tint);
    slice->setOpacity(opacity);
    return slice;
}

inline cocos2d::CCSprite* makeGdIcon(char const* frameName, float targetSize,
                                     cocos2d::ccColor3B tint = {255, 255, 255}, GLubyte opacity = 255) {
    auto* spr = frameName ? paimon::SpriteHelper::safeCreateWithFrameName(frameName) : nullptr;
    if (!spr) spr = paimon::SpriteHelper::safeCreateWithFrameName("d_circle_01_001.png");
    if (!spr) return nullptr;
    auto const sz = spr->getContentSize();
    float const maxDim = std::max(sz.width, sz.height);
    if (maxDim > 0.f && targetSize > 0.f) {
        spr->setScale(targetSize / maxDim);
    }
    spr->setColor(tint);
    spr->setOpacity(opacity);
    return spr;
}

inline geode::CircleButtonSprite* makePortCircle(geode::CircleBaseColor color, float targetSize,
                                                  char const* innerFrame = nullptr, GLubyte opacity = 255) {
    geode::CircleButtonSprite* spr = nullptr;
    if (innerFrame && paimon::SpriteHelper::safeCreateWithFrameName(innerFrame)) {
        spr = geode::CircleButtonSprite::createWithSpriteFrameName(innerFrame, 0.9f, color, geode::CircleBaseSize::Tiny);
    }
    if (!spr) {
        spr = geode::CircleButtonSprite::create(nullptr, color, geode::CircleBaseSize::Tiny);
    }
    if (!spr) return nullptr;
    auto const sz = spr->getContentSize();
    float const maxDim = std::max(sz.width, sz.height);
    if (maxDim > 0.f && targetSize > 0.f) {
        spr->setScale(targetSize / maxDim);
    }
    spr->setOpacity(opacity);
    return spr;
}

inline geode::CircleBaseColor circleColorForRgb(cocos2d::ccColor3B c) {
    struct Entry {
        geode::CircleBaseColor color;
        int r, g, b;
    };
    static constexpr Entry kChoices[] = {
        {geode::CircleBaseColor::Pink, 255, 110, 185},
        {geode::CircleBaseColor::Cyan, 75, 215, 255},
        {geode::CircleBaseColor::Green, 120, 235, 105},
        {geode::CircleBaseColor::Blue, 95, 145, 255},
        {geode::CircleBaseColor::Red, 255, 100, 95},
    };
    auto best = geode::CircleBaseColor::Cyan;
    int bestDist = 1 << 30;
    for (auto const& e : kChoices) {
        int dr = static_cast<int>(c.r) - e.r;
        int dg = static_cast<int>(c.g) - e.g;
        int db = static_cast<int>(c.b) - e.b;
        int dist = dr * dr + dg * dg + db * db;
        if (dist < bestDist) {
            bestDist = dist;
            best = e.color;
        }
    }
    return best;
}

inline geode::CircleBaseColor circleColorForValueKind(ValueKind kind, bool connected) {
    switch (kind) {
        case ValueKind::Number: return connected ? geode::CircleBaseColor::Cyan : geode::CircleBaseColor::DarkAqua;
        case ValueKind::Text:   return connected ? geode::CircleBaseColor::Pink : geode::CircleBaseColor::DarkPurple;
        case ValueKind::Bool:   return connected ? geode::CircleBaseColor::Red : geode::CircleBaseColor::DarkPurple;
        case ValueKind::Color:  return connected ? geode::CircleBaseColor::Green : geode::CircleBaseColor::DarkAqua;
        case ValueKind::Choice: return connected ? geode::CircleBaseColor::Blue : geode::CircleBaseColor::Gray;
        case ValueKind::Any:
        default:                return connected ? geode::CircleBaseColor::Cyan : geode::CircleBaseColor::DarkAqua;
    }
}

inline char const* shapeIconFrame(BlockShape s) {
    switch (s) {
        case BlockShape::Hat: return "star_small01_001.png";
        case BlockShape::Command: return "edit_rightBtn_001.png";
        case BlockShape::CBlock: return "GJ_sBlocksIcon_001.png";
        case BlockShape::Reporter: return "d_circle_01_001.png";
        case BlockShape::Boolean: return "diamond_small01_001.png";
    }
    return "d_circle_01_001.png";
}

// Own glyph per block: resources/paim_blk_<kind>.png with '.' as '_' (tools/gen_block_icons.py).
// Mod resources are loose textures, not sprite frames, so they load by file name.
inline std::string blockIconFile(std::string_view kind) {
    std::string file = "paim_blk_";
    file.reserve(file.size() + kind.size() + 4);
    for (char c : kind) file += c == '.' ? '_' : c;
    file += ".png";
    return geode::Mod::get()->expandSpriteName(file);
}

// Settings palette items (special ids 1..7) have their own glyphs too.
inline std::string_view specialIconKind(int special) {
    switch (special) {
        case 1: return "special.slider";
        case 2: return "special.number";
        case 3: return "special.toggle";
        case 4: return "special.text";
        case 5: return "special.color";
        case 6: return "special.choice";
        case 7: return "special.note";
    }
    return {};
}

// A block's own full-color glyph (untinted, slightly larger because it has no padding);
// falls back to the tinted generic frame when the block has no glyph.
inline cocos2d::CCSprite* makeKindIcon(std::string_view kind, char const* fallbackFrame, float targetSize,
                                       cocos2d::ccColor3B tint = {255, 255, 255}, GLubyte opacity = 255) {
    if (!kind.empty()) {
        if (auto* spr = paimon::SpriteHelper::safeCreate(blockIconFile(kind).c_str())) {
            auto const sz = spr->getContentSize();
            float const maxDim = std::max(sz.width, sz.height);
            if (maxDim > 0.f) spr->setScale((targetSize + 2.f) / maxDim);
            spr->setOpacity(opacity);
            return spr;
        }
    }
    return makeGdIcon(fallbackFrame, targetSize, tint, opacity);
}

inline char const* specialIconFrame(int special) {
    return special == 7 ? "GJ_infoIcon_001.png" : "GJ_optionsBtn02_001.png";
}

inline void drawBezierRibbon(PaimonDrawNode* dn, cocos2d::CCPoint p0, cocos2d::CCPoint p1, cocos2d::CCPoint p2,
                             cocos2d::CCPoint p3, float radius, cocos2d::ccColor4F color, int segments = 18) {
    if (!dn || segments < 1) return;
    std::vector<cocos2d::CCPoint> pts;
    pts.reserve(static_cast<size_t>(segments) + 1);
    for (int i = 0; i <= segments; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(segments);
        float u = 1.f - t;
        pts.push_back({
            u * u * u * p0.x + 3.f * u * u * t * p1.x + 3.f * u * t * t * p2.x + t * t * t * p3.x,
            u * u * u * p0.y + 3.f * u * u * t * p1.y + 3.f * u * t * t * p2.y + t * t * t * p3.y,
        });
    }
    dn->drawRibbonPolyline(pts, radius, color, 8);
}

inline void drawFilledRect(cocos2d::CCDrawNode* dn, cocos2d::CCRect r, cocos2d::ccColor4F color) {
    cocos2d::CCPoint v[4] = {
        {r.getMinX(), r.getMinY()}, {r.getMaxX(), r.getMinY()}, {r.getMaxX(), r.getMaxY()}, {r.getMinX(), r.getMaxY()},
    };
    dn->drawPolygon(v, 4, color, 0.f, color);
}

// Parses "(0..1)" style ranges out of catalog labels for auto-created settings.
inline bool rangeFromLabel(std::string const& label, double& lo, double& hi) {
    auto open = label.find('(');
    auto dots = label.find("..", open == std::string::npos ? 0 : open);
    auto close = label.find(')', dots == std::string::npos ? 0 : dots);
    if (open == std::string::npos || dots == std::string::npos || close == std::string::npos) return false;
    std::string a = label.substr(open + 1, dots - open - 1);
    std::string b = label.substr(dots + 2, close - dots - 2);
    char* e1 = nullptr;
    char* e2 = nullptr;
    lo = std::strtod(a.c_str(), &e1);
    hi = std::strtod(b.c_str(), &e2);
    return e1 != a.c_str() && e2 != b.c_str() && std::isfinite(lo) && std::isfinite(hi) && lo < hi;
}

inline std::string stripRange(std::string label) {
    auto open = label.find(" (");
    if (open != std::string::npos) label.resize(open);
    return label;
}

} // namespace paimon::mods::forge_ui
