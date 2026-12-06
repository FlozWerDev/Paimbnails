#include "TierMedalNode.hpp"
#include "ProgressionUI.hpp"

#include <algorithm>
#include <cmath>
#include <string>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::progression {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kIdleTag = 0x4d45444c;

struct FrameArt {
    char const* rim;
    char const* face;
    char const* gloss;
    // centre of the face and usable text width, as fractions of the medal size.
    float faceY;
    float textWidth;
};

FrameArt const& artFor(TierFrame frame) {
    static FrameArt const round {"paim_progMedalRound.png"_spr,  "paim_progMedalRoundFace.png"_spr,  "paim_progMedalRoundGloss.png"_spr,   0.00f, 0.50f};
    static FrameArt const shield{"paim_progMedalShield.png"_spr, "paim_progMedalShieldFace.png"_spr, "paim_progMedalShieldGloss.png"_spr,  0.07f, 0.40f};
    static FrameArt const hex   {"paim_progMedalHex.png"_spr,    "paim_progMedalHexFace.png"_spr,    "paim_progMedalHexGloss.png"_spr,     0.00f, 0.46f};
    static FrameArt const star  {"paim_progMedalStar.png"_spr,   "paim_progMedalStarFace.png"_spr,   "paim_progMedalStarGloss.png"_spr,    0.00f, 0.46f};
    static FrameArt const crown {"paim_progMedalCrown.png"_spr,  "paim_progMedalCrownFace.png"_spr,  "paim_progMedalCrownGloss.png"_spr,  -0.10f, 0.40f};
    switch (frame) {
        case TierFrame::Pill:    return round;
        case TierFrame::Shield:  return shield;
        case TierFrame::Hexagon: return hex;
        case TierFrame::Star:    return star;
        case TierFrame::Crown:   return crown;
    }
    return round;
}

CCSprite* layer(char const* name, float size) {
    auto* spr = look::sprite(name);
    look::fit(spr, size);
    return spr;
}

} // namespace

char const* medalFrame(TierFrame frame) {
    return artFor(frame).rim;
}

TierMedalNode* TierMedalNode::create(int level, float size, MedalMode mode) {
    auto ret = new TierMedalNode();
    if (ret && ret->init(level, size, mode)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool TierMedalNode::init(int level, float size, MedalMode mode) {
    if (!CCNode::init()) return false;

    m_level = std::clamp(level, 1, kMaxLevel);
    m_size = size;
    m_mode = mode;
    this->setContentSize({size, size});
    this->setAnchorPoint({0.5f, 0.5f});

    m_content = CCNode::create();
    m_content->setPosition({size / 2.f, size / 2.f});
    this->addChild(m_content);

    rebuild();
    return true;
}

void TierMedalNode::setLevel(int level) {
    level = std::clamp(level, 1, kMaxLevel);
    if (level == m_level) return;
    m_level = level;
    rebuild();
}

void TierMedalNode::setProgress(float progress) {
    m_progress = progress;
    updateRing(tierForLevel(m_level));
}

void TierMedalNode::rebuild() {
    m_content->stopAllActions();
    m_content->setScale(1.f);
    m_content->removeAllChildren();
    m_ring = nullptr;
    m_ringFill = nullptr;

    auto const& tier = tierForLevel(m_level);
    auto const& art = artFor(tier.frame);
    bool const locked = m_mode == MedalMode::Locked;

    if (auto* face = layer(art.face, m_size)) {
        face->setColor(locked ? look::kLockedFace : look::shade(tier.base, 0.42f));
        m_content->addChild(face, 0);
    }
    if (auto* rim = layer(art.rim, m_size)) {
        rim->setColor(locked ? look::kLockedRim : tier.accent);
        rim->setID("medal-rim"_spr);
        m_content->addChild(rim, 1);
    }
    if (auto* gloss = layer(art.gloss, m_size)) {
        if (locked) gloss->setOpacity(120);
        m_content->addChild(gloss, 2);
    }

    // a number below this size is noise; the profile chip prints it next to the medal.
    if (m_size >= 24.f) {
        auto text = std::to_string(m_level);
        if (auto* number = CCLabelBMFont::create(text.c_str(), "bigFont.fnt")) {
            float const height = m_size * (text.size() >= 3 ? 0.25f : 0.31f);
            number->limitLabelWidth(m_size * art.textWidth,
                height / std::max(1.f, number->getContentSize().height), 0.05f);
            number->setPosition({0.f, m_size * art.faceY + 0.5f});
            number->setColor(locked ? look::kDim : look::mix(tier.accent, look::kWhite, 0.82f));
            m_content->addChild(number, 3);
        }
    }

    if (!locked) buildEffects(tier);
    updateRing(tier);
    if (m_mode == MedalMode::Animated) startIdle();
}

void TierMedalNode::buildEffects(Tier const& tier) {
    bool const animated = m_mode == MedalMode::Animated && look::motion();
    float const r = m_size * 0.5f;

    if (tier.effects & TierEffectGlow) {
        if (auto* halo = look::glow(tier.accent, m_size * 0.92f, 0.45f)) {
            if (animated) {
                float const base = halo->getScale();
                halo->runAction(CCRepeatForever::create(CCSequence::create(
                    CCEaseSineInOut::create(CCScaleTo::create(1.6f, base * 1.12f)),
                    CCEaseSineInOut::create(CCScaleTo::create(1.6f, base)),
                    nullptr)));
            }
            m_content->addChild(halo, -3);
        }
    }

    if (!animated) return;

    if (tier.effects & TierEffectSparks) {
        if (auto* beams = look::rays(tier.accent, m_size * 1.7f, 0.42f, 24.f)) {
            m_content->addChild(beams, -4);
        }
    }

    // rim re-drawn additively and flashed: reads as light running over metal.
    if (tier.effects & TierEffectSweep) {
        if (auto* shine = layer(artFor(tier.frame).rim, m_size)) {
            shine->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
            shine->setOpacity(0);
            shine->runAction(CCRepeatForever::create(CCSequence::create(
                CCDelayTime::create(2.6f),
                CCEaseSineOut::create(CCFadeTo::create(0.30f, 120)),
                CCEaseSineIn::create(CCFadeTo::create(0.55f, 0)),
                nullptr)));
            m_content->addChild(shine, 2);
        }
    }

    if (tier.effects & TierEffectSparks) {
        for (int i = 0; i < 5; ++i) {
            auto* spark = look::sprite("paim_progSpark.png"_spr);
            if (!spark) break;
            float const a = kPi * 0.5f + static_cast<float>(i) * kPi * 0.4f;
            spark->setPosition({std::cos(a) * r * 0.96f, std::sin(a) * r * 0.96f});
            look::fit(spark, m_size * 0.30f);
            spark->setColor(look::mix(tier.accent, look::kWhite, 0.3f));
            spark->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
            float const peak = spark->getScale();
            spark->setScale(peak * 0.2f);
            spark->setOpacity(0);
            spark->runAction(CCRepeatForever::create(CCSequence::create(
                CCDelayTime::create(0.3f * i),
                CCSpawn::create(CCFadeTo::create(0.28f, 235), CCScaleTo::create(0.28f, peak), nullptr),
                CCSpawn::create(CCFadeTo::create(0.40f, 0), CCScaleTo::create(0.40f, peak * 0.2f), nullptr),
                CCDelayTime::create(1.6f - 0.3f * i),
                nullptr)));
            m_content->addChild(spark, 5);
        }
    }

    if (tier.effects & TierEffectOrbit) {
        auto* orbit = CCNode::create();
        for (int i = 0; i < 3; ++i) {
            auto* dot = look::sprite("paim_progSpark.png"_spr);
            if (!dot) break;
            float const a = static_cast<float>(i) * 2.f * kPi / 3.f;
            dot->setPosition({std::cos(a) * r * 1.28f, std::sin(a) * r * 1.28f});
            look::fit(dot, m_size * 0.26f);
            dot->setColor(look::mix(tier.accent, look::kWhite, 0.45f));
            dot->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
            orbit->addChild(dot);
        }
        orbit->setScaleY(0.40f);
        orbit->setRotation(-12.f);
        orbit->runAction(CCRepeatForever::create(CCRotateBy::create(4.5f, -360.f)));
        m_content->addChild(orbit, 6);
    }
}

void TierMedalNode::updateRing(Tier const& tier) {
    if (m_progress < 0.f) {
        if (m_ring) m_ring->removeFromParent();
        m_ring = nullptr;
        m_ringFill = nullptr;
        return;
    }

    if (!m_ring) {
        float const ringSize = m_size * 1.30f;
        m_ring = CCNode::create();
        m_content->addChild(m_ring, -2);

        if (auto* track = layer("paim_progRing.png"_spr, ringSize)) {
            track->setColor({0, 0, 0});
            track->setOpacity(130);
            m_ring->addChild(track, 0);
        }
        if (auto* source = look::sprite("paim_progRing.png"_spr)) {
            m_ringFill = CCProgressTimer::create(source);
            if (m_ringFill) {
                m_ringFill->setType(kCCProgressTimerTypeRadial);
                m_ringFill->setMidpoint({0.5f, 0.5f});
                m_ringFill->setScale(ringSize / std::max(1.f, source->getContentSize().width));
                m_ring->addChild(m_ringFill, 1);
            }
        }
    }

    if (m_ringFill) {
        m_ringFill->setColor(m_mode == MedalMode::Locked ? look::kLockedRim : tier.accent);
        m_ringFill->setPercentage(std::clamp(m_progress, 0.f, 1.f) * 100.f);
    }
}

void TierMedalNode::startIdle() {
    if (m_mode != MedalMode::Animated || !look::motion()) return;
    if (!(tierForLevel(m_level).effects & TierEffectPulse)) return;
    m_content->stopActionByTag(kIdleTag);
    auto* idle = CCRepeatForever::create(CCSequence::create(
        CCEaseSineInOut::create(CCScaleTo::create(1.4f, 1.045f)),
        CCEaseSineInOut::create(CCScaleTo::create(1.4f, 1.f)),
        nullptr));
    idle->setTag(kIdleTag);
    m_content->runAction(idle);
}

void TierMedalNode::playIntro(float delay) {
    if (!look::motion()) return;
    m_content->stopActionByTag(kIdleTag);
    m_content->setScale(0.f);
    m_content->runAction(CCSequence::create(
        CCDelayTime::create(look::seconds(delay)),
        CCEaseBackOut::create(CCScaleTo::create(look::seconds(0.40f), 1.f)),
        CCCallFunc::create(this, callfunc_selector(TierMedalNode::startIdle)),
        nullptr));
}

void TierMedalNode::playLevelUp() {
    auto const& tier = tierForLevel(m_level);
    auto const& art = artFor(tier.frame);

    m_content->stopActionByTag(kIdleTag);
    m_content->setScale(0.3f);
    m_content->runAction(CCSequence::create(
        CCEaseElasticOut::create(CCScaleTo::create(0.9f, 1.f), 0.55f),
        CCCallFunc::create(this, callfunc_selector(TierMedalNode::startIdle)),
        nullptr));

    if (auto* flash = layer(art.rim, m_size)) {
        flash->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
        flash->runAction(CCSequence::create(
            CCDelayTime::create(0.1f), CCFadeTo::create(0.45f, 0), CCRemoveSelf::create(), nullptr));
        m_content->addChild(flash, 7);
    }
    if (auto* wave = layer(art.rim, m_size)) {
        wave->setColor(tier.accent);
        wave->setOpacity(150);
        wave->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
        float const from = wave->getScale();
        wave->runAction(CCSequence::create(
            CCSpawn::create(
                CCEaseSineOut::create(CCScaleTo::create(0.7f, from * 2.3f)),
                CCFadeTo::create(0.7f, 0),
                nullptr),
            CCRemoveSelf::create(),
            nullptr));
        m_content->addChild(wave, -5);
    }
}

} // namespace paimon::progression
