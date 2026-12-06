#include "ProgressionUI.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <algorithm>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::progression::look {

namespace {

// bar art metrics in points (uhd 128x56, caps of 28 px).
constexpr float kBarTexH = 14.f;
constexpr float kBarCap = 7.f;
// pill art: uhd 96x48, caps of 20 px.
constexpr float kPillTexH = 12.f;
constexpr float kPillCap = 5.f;

constexpr float kTau = 6.2831853f;

} // namespace

ccColor3B mix(ccColor3B a, ccColor3B b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    return {
        static_cast<GLubyte>(a.r + (b.r - a.r) * t),
        static_cast<GLubyte>(a.g + (b.g - a.g) * t),
        static_cast<GLubyte>(a.b + (b.b - a.b) * t),
    };
}

ccColor3B shade(ccColor3B c, float factor) {
    auto channel = [factor](GLubyte v) {
        return static_cast<GLubyte>(std::clamp(v * factor, 0.f, 255.f));
    };
    return {channel(c.r), channel(c.g), channel(c.b)};
}

CCSprite* sprite(char const* name) {
    // mod art ships as loose files; a frame lookup would only hit geode's fallback.
    return paimon::SpriteHelper::safeCreate(name);
}

NineSlice* slice(char const* name, NineSlice::Insets const& insets) {
    return NineSlice::create(name, {}, insets);
}

CCSprite* frame(char const* name) {
    return paimon::SpriteHelper::safeCreateWithFrameName(name);
}

void fit(CCNode* node, float size) {
    if (!node) return;
    auto const s = node->getContentSize();
    node->setScale(size / std::max(1.f, std::max(s.width, s.height)));
}

CCLabelBMFont* label(std::string_view text, char const* font, float scale, ccColor3B color, CCPoint anchor) {
    auto* node = CCLabelBMFont::create(std::string(text).c_str(), font);
    if (!node) return nullptr;
    node->setScale(scale);
    node->setColor(color);
    node->setAnchorPoint(anchor);
    return node;
}

CCLabelBMFont* label(std::string_view text, char const* font, float scale, float maxWidth,
    ccColor3B color, CCPoint anchor) {
    auto* node = label(text, font, scale, color, anchor);
    if (node && maxWidth > 0.f) {
        float const width = node->getScaledContentSize().width;
        if (width > maxWidth) node->setScale(scale * maxWidth / width);
    }
    return node;
}

NineSlice* pill(CCSize size, ccColor3B color, GLubyte opacity) {
    auto* node = slice("paim_progPill.png"_spr, {kPillCap, kPillCap, kPillCap, kPillCap});
    if (!node) return nullptr;
    // caps follow the height so short and tall pills keep the same roundness.
    node->setScaleMultiplier(std::max(0.2f, size.height / kPillTexH));
    node->setContentSize(size);
    node->setAnchorPoint({0.f, 0.f});
    node->setColor(color);
    node->setOpacity(opacity);
    return node;
}

CCNode* chip(std::string_view text, float height, ccColor3B fill, ccColor3B textColor, float padding) {
    auto* caption = label(text, "bigFont.fnt", 1.f, textColor);
    if (!caption) return nullptr;
    caption->setScale((height * 0.50f) / std::max(1.f, caption->getContentSize().height));
    float const width = caption->getScaledContentSize().width + padding * 2.f;

    auto* node = CCNode::create();
    node->setContentSize({width, height});
    node->setAnchorPoint({0.5f, 0.5f});
    if (auto* bg = pill({width, height}, fill)) node->addChild(bg, 0);
    caption->setPosition({width / 2.f, height / 2.f + 0.5f});
    node->addChild(caption, 1);
    return node;
}

CCNode* card(CCSize size, char const* title, ccColor3B accent, GLubyte opacity) {
    auto* node = CCNode::create();
    node->setContentSize(size);
    node->setAnchorPoint({0.f, 0.f});
    node->addChild(paimon::ui::makeInset(size, opacity), -1);

    if (title && title[0] != '\0') {
        if (auto* heading = label(title, "goldFont.fnt", 0.42f, size.width - 18.f, kWhite, {0.f, 0.5f})) {
            heading->setPosition({9.f, size.height - 11.f});
            node->addChild(heading, 1);
        }
        if (auto* line = paimon::ui::makeDivider(size.width - 14.f, accent, 110)) {
            line->setPosition({size.width / 2.f, size.height - kCardHeader});
            node->addChild(line, 1);
        }
    }
    return node;
}

CCNode* staticBar(float width, float height, float progress, ccColor3B color) {
    auto* node = CCNode::create();
    node->setContentSize({width, height});
    node->setAnchorPoint({0.5f, 0.5f});

    float const multiplier = std::max(0.1f, height / kBarTexH);
    NineSlice::Insets const insets{kBarCap * 0.5f, kBarCap, kBarCap * 0.5f, kBarCap};
    if (auto* track = slice("paim_progBarTrack.png"_spr, insets)) {
        track->setScaleMultiplier(multiplier);
        track->setContentSize({width, height});
        track->setAnchorPoint({0.f, 0.f});
        node->addChild(track, 0);
    }

    float const pad = std::max(1.f, height * 0.18f);
    float const innerH = height - pad * 2.f;
    float const innerW = (width - pad * 2.f) * std::clamp(progress, 0.f, 1.f);
    if (innerW > 0.5f) {
        if (auto* fill = slice("paim_progBarFill.png"_spr, insets)) {
            fill->setScaleMultiplier(std::max(0.1f, innerH / kBarTexH));
            // below one cap the slice squashes, so shrink a full cap instead.
            if (innerW < innerH) {
                fill->setContentSize({innerH, innerH});
                fill->setScaleX(innerW / innerH);
            } else {
                fill->setContentSize({innerW, innerH});
            }
            fill->setAnchorPoint({0.f, 0.f});
            fill->setPosition({pad, pad});
            fill->setColor(color);
            node->addChild(fill, 1);
        }
    }
    return node;
}

CCSprite* glow(ccColor3B color, float radius, float alpha) {
    auto* spr = sprite("paim_progGlow.png"_spr);
    if (!spr) return nullptr;
    fit(spr, radius * 2.f);
    spr->setColor(color);
    spr->setOpacity(static_cast<GLubyte>(std::clamp(alpha, 0.f, 1.f) * 255.f));
    spr->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
    return spr;
}

CCSprite* rays(ccColor3B color, float size, float alpha, float secondsPerTurn) {
    auto* spr = sprite("paim_progRays.png"_spr);
    if (!spr) return nullptr;
    fit(spr, size);
    spr->setColor(color);
    spr->setOpacity(static_cast<GLubyte>(std::clamp(alpha, 0.f, 1.f) * 255.f));
    spr->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
    if (secondsPerTurn > 0.f && motion()) {
        spr->runAction(CCRepeatForever::create(CCRotateBy::create(secondsPerTurn, 360.f)));
    }
    return spr;
}

void burst(CCNode* parent, CCPoint at, ccColor3B color, float radius) {
    if (!parent) return;

    if (auto* flare = glow(color, radius * 1.3f, 0.8f)) {
        flare->setPosition(at);
        float const full = flare->getScale();
        flare->setScale(full * 0.15f);
        flare->runAction(CCSequence::create(
            CCSpawn::create(
                CCEaseSineOut::create(CCScaleTo::create(0.7f, full)),
                CCSequence::create(CCDelayTime::create(0.2f), CCFadeTo::create(0.55f, 0), nullptr),
                nullptr),
            CCRemoveSelf::create(),
            nullptr));
        parent->addChild(flare, -1);
    }

    constexpr int kSparks = 10;
    for (int i = 0; i < kSparks; ++i) {
        auto* spark = sprite("paim_progSpark.png"_spr);
        if (!spark) break;
        float const angle = kTau * static_cast<float>(i) / kSparks;
        float const reach = radius * (i % 2 == 0 ? 1.f : 0.7f);
        fit(spark, 16.f);
        spark->setPosition(at);
        spark->setColor(mix(color, kWhite, 0.35f));
        spark->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
        spark->runAction(CCSequence::create(
            CCSpawn::create(
                CCEaseSineOut::create(CCMoveBy::create(0.6f, ccp(std::cos(angle) * reach, std::sin(angle) * reach))),
                CCScaleTo::create(0.6f, 0.02f),
                CCFadeTo::create(0.6f, 0),
                nullptr),
            CCRemoveSelf::create(),
            nullptr));
        parent->addChild(spark, 5);
    }
}

bool motion() {
    return paimon::ui::motionEnabled();
}

float seconds(float value) {
    return paimon::ui::motionDuration(value);
}

} // namespace paimon::progression::look
