#pragma once

#include <Geode/Geode.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <string>
#include <string_view>

// shared building blocks for every progression screen.
namespace paimon::progression::look {

inline constexpr cocos2d::ccColor3B kWhite{255, 255, 255};
inline constexpr cocos2d::ccColor3B kMuted{196, 204, 222};
inline constexpr cocos2d::ccColor3B kDim{132, 138, 156};
inline constexpr cocos2d::ccColor3B kGold{255, 214, 96};
inline constexpr cocos2d::ccColor3B kXp{255, 230, 125};
inline constexpr cocos2d::ccColor3B kLockedRim{112, 118, 134};
inline constexpr cocos2d::ccColor3B kLockedFace{50, 54, 66};

cocos2d::ccColor3B mix(cocos2d::ccColor3B a, cocos2d::ccColor3B b, float t);
cocos2d::ccColor3B shade(cocos2d::ccColor3B c, float factor);

// mod sprite from its packaged file.
cocos2d::CCSprite* sprite(char const* name);
// nine-slice from a packaged mod file; insets in points.
geode::NineSlice* slice(char const* name, geode::NineSlice::Insets const& insets);
// game sprite frame, nullptr when missing.
cocos2d::CCSprite* frame(char const* name);
// uniform scale so the longest side equals size.
void fit(cocos2d::CCNode* node, float size);

cocos2d::CCLabelBMFont* label(std::string_view text, char const* font, float scale,
    cocos2d::ccColor3B color = kWhite, cocos2d::CCPoint anchor = {0.5f, 0.5f});
// label shrunk (never grown) to maxWidth.
cocos2d::CCLabelBMFont* label(std::string_view text, char const* font, float scale,
    float maxWidth, cocos2d::ccColor3B color = kWhite, cocos2d::CCPoint anchor = {0.5f, 0.5f});

// rounded pill (tabs, chips, filters), anchored bottom-left.
geode::NineSlice* pill(cocos2d::CCSize size, cocos2d::ccColor3B color, GLubyte opacity = 255);
// pill with a centred caption.
cocos2d::CCNode* chip(std::string_view text, float height, cocos2d::ccColor3B fill,
    cocos2d::ccColor3B textColor = kWhite, float padding = 8.f);

// recessed dark panel used for cards.
cocos2d::CCNode* card(cocos2d::CCSize size, char const* title = nullptr,
    cocos2d::ccColor3B accent = kGold, GLubyte opacity = 105);
inline constexpr float kCardHeader = 21.f;

// two sprites and no update: for lists that show dozens of bars at once.
cocos2d::CCNode* staticBar(float width, float height, float progress, cocos2d::ccColor3B color);

cocos2d::CCSprite* glow(cocos2d::ccColor3B color, float radius, float alpha);
// slowly spinning light rays behind a medal or badge.
cocos2d::CCSprite* rays(cocos2d::ccColor3B color, float size, float alpha, float secondsPerTurn);
// one-shot ring of sparks.
void burst(cocos2d::CCNode* parent, cocos2d::CCPoint at, cocos2d::ccColor3B color, float radius = 44.f);

// respects the smooth-ui setting so reduced motion skips decorative loops.
bool motion();
float seconds(float value);

} // namespace paimon::progression::look
