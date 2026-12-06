#pragma once

// comment card: how one player's comments look for everybody. the fields and
// ranges mirror normalizeCommentCard() in the worker, so whatever the editor can
// produce is exactly what the server stores and every client draws.

#include <Geode/Geode.hpp>
#include <matjson.hpp>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

struct ProfileConfig;

namespace paimon::commentcards {

enum class CardType { None, Solid, Gradient, Thumbnail, Banner, Community };
enum class GradientDir { Horizontal, Vertical, Diagonal };
enum class BannerSource { Banner, ProfileImage };
enum class BlurKind { Gaussian, Paimon };
enum class Edge { None, Outline, Glow, Stripe };
enum class Effect { None, Shimmer, Pulse };

namespace limits {
inline constexpr float kBlurMax = 10.f;
inline constexpr float kDarknessMax = 0.9f;
inline constexpr float kTintMax = 0.8f;
inline constexpr int kThumbPosMax = 100;
}

struct CommentCardStyle {
    CardType type = CardType::None;
    cocos2d::ccColor3B color{30, 30, 42};
    cocos2d::ccColor3B colorB{90, 45, 140};
    int opacity = 170;
    GradientDir gradientDir = GradientDir::Horizontal;
    int levelId = 0;
    int thumbPos = 1;
    BannerSource bannerSource = BannerSource::Banner;
    std::string communityId;
    BlurKind blurKind = BlurKind::Gaussian;
    float blur = 4.f;
    float darkness = 0.35f;
    // vertical framing of image cards: 0 shows the top of the image, 1 the bottom.
    float focus = 0.5f;
    cocos2d::ccColor3B tint{255, 255, 255};
    float tintAmount = 0.f;
    Edge edge = Edge::None;
    cocos2d::ccColor3B edgeColor{255, 210, 90};
    Effect effect = Effect::None;

    bool isImage() const;
    // thumbnails need a level and community cards a background id.
    bool usable() const;
    void clamp();
    bool operator==(CommentCardStyle const& other) const;
};

char const* typeId(CardType type);
std::optional<CardType> typeFromId(std::string_view id);

// tolerant like the server: unknown fields are dropped and numbers clamped; nullopt
// only when the type is unknown or the card cannot be drawn.
std::optional<CommentCardStyle> parseStyle(matjson::Value const& json);
matjson::Value serializeStyle(CommentCardStyle const& style);

// the commentBg* fields older versions kept inside the profile config.
CommentCardStyle fromLegacy(ProfileConfig const& config);
void writeLegacy(CommentCardStyle const& style, ProfileConfig& config);

// "surprise me": keeps the image source of an image card and rerolls the look;
// color cards get a fresh dark palette so white comment text stays readable.
CommentCardStyle randomStyle(std::mt19937& rng, CommentCardStyle const& base);

struct CardPreset {
    char const* nameEs;
    char const* nameEn;
    CommentCardStyle style;
};
std::vector<CardPreset> const& presets();

// identity of the image a card shows; empty for color cards.
std::string sourceKey(CommentCardStyle const& style, int accountID);

} // namespace paimon::commentcards
