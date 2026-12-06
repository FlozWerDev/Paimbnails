#include "CommentCardStyle.hpp"

#include "../../profiles/services/ProfileThumbs.hpp"

#include <algorithm>
#include <cmath>

using namespace cocos2d;

namespace paimon::commentcards {

namespace {

struct TypeName {
    CardType type;
    char const* id;
};
constexpr TypeName kTypes[] = {
    {CardType::None, "none"},           {CardType::Solid, "solid"},
    {CardType::Gradient, "gradient"},   {CardType::Thumbnail, "thumbnail"},
    {CardType::Banner, "banner"},       {CardType::Community, "community"},
};

bool sameColor(ccColor3B a, ccColor3B b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

bool isHexDigit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

std::optional<ccColor3B> parseHex(matjson::Value const& value) {
    auto text = value.asString().unwrapOr("");
    if (text.size() != 6 || !std::all_of(text.begin(), text.end(), isHexDigit)) return std::nullopt;
    auto packed = geode::utils::numFromString<unsigned int>(text, 16).unwrapOr(0u);
    return ccColor3B{static_cast<GLubyte>((packed >> 16) & 0xff), static_cast<GLubyte>((packed >> 8) & 0xff),
        static_cast<GLubyte>(packed & 0xff)};
}

std::string toHex(ccColor3B color) {
    return fmt::format("{:02x}{:02x}{:02x}", color.r, color.g, color.b);
}

std::optional<double> number(matjson::Value const& value) {
    if (value.isNumber()) {
        double n = value.asDouble().unwrapOr(NAN);
        if (std::isfinite(n)) return n;
        return std::nullopt;
    }
    if (value.isString()) {
        // floating from_chars is missing from older android libc++.
        auto parsed = geode::utils::numFromString<double>(value.asString().unwrapOr(""));
        if (parsed && std::isfinite(parsed.unwrap())) return parsed.unwrap();
    }
    return std::nullopt;
}

float clampedFloat(matjson::Value const& value, float low, float high, float fallback) {
    auto n = number(value);
    return n ? std::clamp(static_cast<float>(*n), low, high) : fallback;
}

int clampedInt(matjson::Value const& value, int low, int high, int fallback) {
    auto n = number(value);
    if (!n) return fallback;
    return static_cast<int>(std::clamp(std::trunc(*n), static_cast<double>(low), static_cast<double>(high)));
}

template <class Enum, size_t N>
Enum pick(matjson::Value const& value, std::pair<char const*, Enum> const (&options)[N], Enum fallback) {
    auto text = value.asString().unwrapOr("");
    for (auto const& [id, option] : options) {
        if (text == id) return option;
    }
    return fallback;
}

template <class Enum, size_t N>
char const* name(Enum value, std::pair<char const*, Enum> const (&options)[N]) {
    for (auto const& [id, option] : options) {
        if (option == value) return id;
    }
    return options[0].first;
}

constexpr std::pair<char const*, GradientDir> kDirs[] = {
    {"h", GradientDir::Horizontal}, {"v", GradientDir::Vertical}, {"d", GradientDir::Diagonal}};
constexpr std::pair<char const*, BannerSource> kBanners[] = {
    {"banner", BannerSource::Banner}, {"image", BannerSource::ProfileImage}};
constexpr std::pair<char const*, BlurKind> kBlurs[] = {
    {"gaussian", BlurKind::Gaussian}, {"paimon", BlurKind::Paimon}};
constexpr std::pair<char const*, Edge> kEdges[] = {
    {"none", Edge::None}, {"outline", Edge::Outline}, {"glow", Edge::Glow}, {"stripe", Edge::Stripe}};
constexpr std::pair<char const*, Effect> kEffects[] = {
    {"none", Effect::None}, {"shimmer", Effect::Shimmer}, {"pulse", Effect::Pulse}};

bool isCommunityId(std::string_view id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

// server rounding: blur to tenths, the rest to hundredths.
float roundTo(float value, float step) {
    return std::round(value / step) * step;
}

ccColor3B hsv(float h, float s, float v) {
    h = std::fmod(std::fmod(h, 360.f) + 360.f, 360.f);
    float c = v * s;
    float x = c * (1.f - std::fabs(std::fmod(h / 60.f, 2.f) - 1.f));
    float m = v - c;
    float r = 0.f, g = 0.f, b = 0.f;
    if (h < 60.f) { r = c; g = x; }
    else if (h < 120.f) { r = x; g = c; }
    else if (h < 180.f) { g = c; b = x; }
    else if (h < 240.f) { g = x; b = c; }
    else if (h < 300.f) { r = x; b = c; }
    else { r = c; b = x; }
    auto to = [m](float f) { return static_cast<GLubyte>(std::clamp((f + m) * 255.f, 0.f, 255.f)); };
    return {to(r), to(g), to(b)};
}

} // namespace

bool CommentCardStyle::isImage() const {
    return type == CardType::Thumbnail || type == CardType::Banner || type == CardType::Community;
}

bool CommentCardStyle::usable() const {
    if (type == CardType::Thumbnail) return levelId > 0;
    if (type == CardType::Community) return isCommunityId(communityId);
    return true;
}

void CommentCardStyle::clamp() {
    opacity = std::clamp(opacity, 0, 255);
    levelId = std::max(0, levelId);
    thumbPos = std::clamp(thumbPos, 1, limits::kThumbPosMax);
    blur = roundTo(std::clamp(blur, 0.f, limits::kBlurMax), 0.1f);
    darkness = roundTo(std::clamp(darkness, 0.f, limits::kDarknessMax), 0.01f);
    focus = roundTo(std::clamp(focus, 0.f, 1.f), 0.01f);
    tintAmount = roundTo(std::clamp(tintAmount, 0.f, limits::kTintMax), 0.01f);
    if (!isCommunityId(communityId)) communityId.clear();
}

bool CommentCardStyle::operator==(CommentCardStyle const& o) const {
    auto approx = [](float a, float b) { return std::fabs(a - b) < 0.005f; };
    return type == o.type && sameColor(color, o.color) && sameColor(colorB, o.colorB) && opacity == o.opacity
        && gradientDir == o.gradientDir && levelId == o.levelId && thumbPos == o.thumbPos
        && bannerSource == o.bannerSource && communityId == o.communityId && blurKind == o.blurKind
        && approx(blur, o.blur) && approx(darkness, o.darkness) && approx(focus, o.focus) && sameColor(tint, o.tint)
        && approx(tintAmount, o.tintAmount) && edge == o.edge && sameColor(edgeColor, o.edgeColor) && effect == o.effect;
}

char const* typeId(CardType type) {
    for (auto const& entry : kTypes) {
        if (entry.type == type) return entry.id;
    }
    return "none";
}

std::optional<CardType> typeFromId(std::string_view id) {
    for (auto const& entry : kTypes) {
        if (id == entry.id) return entry.type;
    }
    return std::nullopt;
}

std::optional<CommentCardStyle> parseStyle(matjson::Value const& json) {
    if (!json.isObject()) return std::nullopt;
    auto type = typeFromId(json["type"].asString().unwrapOr(""));
    if (!type) return std::nullopt;

    CommentCardStyle style;
    style.type = *type;
    style.color = parseHex(json["color"]).value_or(style.color);
    style.colorB = parseHex(json["colorB"]).value_or(style.colorB);
    style.opacity = clampedInt(json["opacity"], 0, 255, style.opacity);
    style.gradientDir = pick(json["dir"], kDirs, style.gradientDir);
    style.levelId = clampedInt(json["level"], 0, 2147483647, 0);
    style.thumbPos = clampedInt(json["pos"], 1, limits::kThumbPosMax, 1);
    style.bannerSource = pick(json["banner"], kBanners, style.bannerSource);
    style.communityId = json["community"].asString().unwrapOr("");
    style.blurKind = pick(json["blurType"], kBlurs, style.blurKind);
    style.blur = clampedFloat(json["blur"], 0.f, limits::kBlurMax, style.blur);
    style.darkness = clampedFloat(json["dark"], 0.f, limits::kDarknessMax, style.darkness);
    style.focus = clampedFloat(json["focus"], 0.f, 1.f, style.focus);
    style.tint = parseHex(json["tint"]).value_or(style.tint);
    style.tintAmount = clampedFloat(json["tintAmount"], 0.f, limits::kTintMax, style.tintAmount);
    style.edge = pick(json["edge"], kEdges, style.edge);
    style.edgeColor = parseHex(json["edgeColor"]).value_or(style.edgeColor);
    style.effect = pick(json["effect"], kEffects, style.effect);
    style.clamp();
    if (!style.usable()) return std::nullopt;
    return style;
}

matjson::Value serializeStyle(CommentCardStyle const& input) {
    auto style = input;
    style.clamp();
    return matjson::makeObject({
        {"v", 2},
        {"type", typeId(style.type)},
        {"color", toHex(style.color)},
        {"colorB", toHex(style.colorB)},
        {"opacity", style.opacity},
        {"dir", name(style.gradientDir, kDirs)},
        {"level", style.levelId},
        {"pos", style.thumbPos},
        {"banner", name(style.bannerSource, kBanners)},
        {"community", style.communityId},
        {"blurType", name(style.blurKind, kBlurs)},
        {"blur", style.blur},
        {"dark", style.darkness},
        {"focus", style.focus},
        {"tint", toHex(style.tint)},
        {"tintAmount", style.tintAmount},
        {"edge", name(style.edge, kEdges)},
        {"edgeColor", toHex(style.edgeColor)},
        {"effect", name(style.effect, kEffects)},
    });
}

CommentCardStyle fromLegacy(ProfileConfig const& config) {
    CommentCardStyle style;
    auto type = typeFromId(config.commentBgType);
    if (!type || *type == CardType::Gradient) return style;
    style.type = *type;
    style.color = config.commentBgSolidColor;
    style.opacity = config.commentBgSolidOpacity;
    style.levelId = geode::utils::numFromString<int>(config.commentBgThumbnailId).unwrapOr(0);
    style.thumbPos = config.commentBgThumbnailPos;
    style.bannerSource = config.commentBgBannerMode == "image" ? BannerSource::ProfileImage : BannerSource::Banner;
    style.communityId = config.commentBgCommunityId;
    style.blurKind = config.commentBgBlurType == "paimon" ? BlurKind::Paimon : BlurKind::Gaussian;
    style.blur = config.commentBgBlur;
    style.darkness = config.commentBgDarkness;
    style.clamp();
    if (!style.usable()) return CommentCardStyle{};
    return style;
}

void writeLegacy(CommentCardStyle const& input, ProfileConfig& config) {
    auto style = input;
    style.clamp();
    // older versions have no gradient: they show its first color.
    config.commentBgType = style.type == CardType::Gradient ? "solid" : typeId(style.type);
    config.commentBgThumbnailId = style.type == CardType::Thumbnail ? std::to_string(style.levelId) : "";
    config.commentBgThumbnailPos = style.thumbPos;
    config.commentBgBannerMode = style.bannerSource == BannerSource::ProfileImage ? "image" : "background";
    config.commentBgSolidColor = style.color;
    config.commentBgSolidOpacity = style.opacity;
    config.commentBgBlurType = style.blurKind == BlurKind::Paimon ? "paimon" : "gaussian";
    config.commentBgBlur = style.blur;
    config.commentBgDarkness = style.darkness;
    config.commentBgCommunityId = style.communityId;
}

CommentCardStyle randomStyle(std::mt19937& rng, CommentCardStyle const& base) {
    auto uniform = [&rng](float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); };
    auto chance = [&](float p) { return uniform(0.f, 1.f) < p; };

    CommentCardStyle style = base;
    float hue = uniform(0.f, 360.f);
    // analogous or complementary second color, both dark enough for white text.
    float shift = chance(0.5f) ? uniform(25.f, 70.f) : uniform(150.f, 210.f);
    ccColor3B a = hsv(hue, uniform(0.55f, 0.9f), uniform(0.28f, 0.5f));
    ccColor3B b = hsv(hue + shift, uniform(0.5f, 0.85f), uniform(0.22f, 0.45f));
    ccColor3B accent = hsv(hue + shift, uniform(0.35f, 0.65f), 1.f);

    if (!base.isImage() || !base.usable()) {
        style.type = chance(0.75f) ? CardType::Gradient : CardType::Solid;
        style.color = a;
        style.colorB = b;
        style.opacity = static_cast<int>(uniform(165.f, 235.f));
        static constexpr GradientDir dirs[] = {GradientDir::Horizontal, GradientDir::Vertical, GradientDir::Diagonal};
        style.gradientDir = dirs[std::uniform_int_distribution<int>(0, 2)(rng)];
    } else {
        style.blur = uniform(1.5f, 7.f);
        style.darkness = uniform(0.3f, 0.6f);
        style.focus = uniform(0.2f, 0.8f);
        style.blurKind = chance(0.5f) ? BlurKind::Paimon : BlurKind::Gaussian;
    }

    style.tint = hsv(hue, 0.7f, 1.f);
    style.tintAmount = chance(0.45f) ? uniform(0.1f, 0.35f) : 0.f;
    static constexpr Edge edges[] = {Edge::None, Edge::Outline, Edge::Glow, Edge::Stripe};
    style.edge = edges[std::uniform_int_distribution<int>(0, 3)(rng)];
    style.edgeColor = accent;
    float roll = uniform(0.f, 1.f);
    style.effect = roll < 0.5f ? Effect::None : roll < 0.8f ? Effect::Shimmer : Effect::Pulse;
    style.clamp();
    return style;
}

std::vector<CardPreset> const& presets() {
    static std::vector<CardPreset> const list = [] {
        auto gradient = [](ccColor3B a, ccColor3B b, GradientDir dir, int opacity, Edge edge, ccColor3B edgeColor,
                            Effect effect) {
            CommentCardStyle style;
            style.type = CardType::Gradient;
            style.color = a;
            style.colorB = b;
            style.gradientDir = dir;
            style.opacity = opacity;
            style.edge = edge;
            style.edgeColor = edgeColor;
            style.effect = effect;
            return style;
        };
        return std::vector<CardPreset>{
            {"Medianoche", "Midnight", gradient({18, 24, 64}, {72, 28, 110}, GradientDir::Horizontal, 215,
                Edge::Outline, {140, 120, 255}, Effect::None)},
            {"Atardecer", "Sunset", gradient({120, 40, 20}, {110, 20, 80}, GradientDir::Diagonal, 205,
                Edge::Stripe, {255, 170, 80}, Effect::Shimmer)},
            {"Bosque", "Forest", gradient({16, 60, 34}, {12, 70, 76}, GradientDir::Vertical, 205,
                Edge::None, {120, 255, 170}, Effect::None)},
            {"Neon", "Neon", gradient({10, 10, 22}, {28, 8, 44}, GradientDir::Horizontal, 230,
                Edge::Glow, {0, 230, 255}, Effect::Pulse)},
            {"Oro", "Gold", gradient({58, 38, 10}, {30, 20, 8}, GradientDir::Diagonal, 220,
                Edge::Outline, {255, 205, 90}, Effect::Shimmer)},
            {"Hielo", "Ice", gradient({18, 56, 92}, {16, 34, 60}, GradientDir::Vertical, 210,
                Edge::Stripe, {170, 235, 255}, Effect::None)},
        };
    }();
    return list;
}

std::string sourceKey(CommentCardStyle const& style, int accountID) {
    switch (style.type) {
        case CardType::Thumbnail: return fmt::format("t{}_{}", style.levelId, style.thumbPos);
        case CardType::Banner:
            return fmt::format("{}{}", style.bannerSource == BannerSource::ProfileImage ? "p" : "b", accountID);
        case CardType::Community: return "c" + style.communityId;
        default: return "";
    }
}

} // namespace paimon::commentcards
