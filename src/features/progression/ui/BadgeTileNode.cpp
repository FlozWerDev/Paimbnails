#include "BadgeTileNode.hpp"
#include "ProgressionUI.hpp"

#include <algorithm>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::progression {

namespace {

// below this the goal text turns to mush, so the tile drops it.
constexpr float kGoalMinSize = 36.f;

} // namespace

char const* badgeFrame(BadgeRarity rarity) {
    switch (rarity) {
        case BadgeRarity::Common:    return "paim_progBadge1.png"_spr;
        case BadgeRarity::Uncommon:  return "paim_progBadge2.png"_spr;
        case BadgeRarity::Rare:      return "paim_progBadge3.png"_spr;
        case BadgeRarity::Epic:      return "paim_progBadge4.png"_spr;
        case BadgeRarity::Legendary: return "paim_progBadge5.png"_spr;
        case BadgeRarity::Mythic:    return "paim_progBadge6.png"_spr;
    }
    return "paim_progBadge1.png"_spr;
}

BadgeTileNode* BadgeTileNode::create(BadgeState const& state, float size, unsigned flags) {
    auto ret = new BadgeTileNode();
    if (ret && ret->init(state, size, flags)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool BadgeTileNode::init(BadgeState const& state, float size, unsigned flags) {
    if (!CCNode::init() || !state.def) return false;

    auto const& badge = *state.def;
    m_badge = &badge;
    m_size = size;
    this->setContentSize({size, size});
    this->setAnchorPoint({0.5f, 0.5f});

    m_content = CCNode::create();
    m_content->setPosition({size / 2.f, size / 2.f});
    this->addChild(m_content);

    bool const unlocked = state.unlocked;
    bool const goal = (flags & TileGoal) && size >= kGoalMinSize;
    auto const rarity = rarityColor(badge.rarity);

    if (unlocked && badge.rarity >= BadgeRarity::Epic) {
        if (auto* halo = look::glow(rarity, size * 0.78f, 0.40f)) {
            if ((flags & TileAnimated) && look::motion()) {
                float const base = halo->getScale();
                halo->runAction(CCRepeatForever::create(CCSequence::create(
                    CCEaseSineInOut::create(CCScaleTo::create(1.7f, base * 1.14f)),
                    CCEaseSineInOut::create(CCScaleTo::create(1.7f, base)),
                    nullptr)));
            }
            m_content->addChild(halo, -1);
        }
    }

    if (auto* face = look::sprite("paim_progBadgeFace.png"_spr)) {
        look::fit(face, size);
        face->setColor(unlocked ? look::shade(categoryColor(badge.category), 0.55f) : look::kLockedFace);
        m_content->addChild(face, 0);
    }
    if (auto* rim = look::sprite(badgeFrame(badge.rarity))) {
        look::fit(rim, size);
        rim->setColor(unlocked ? rarity : look::kLockedRim);
        m_content->addChild(rim, 1);
    }

    if (auto* glyph = look::frame(badge.glyph)) {
        look::fit(glyph, size * (goal ? 0.30f : 0.38f));
        glyph->setPosition({0.f, goal ? size * 0.06f : 0.f});
        if (!unlocked) {
            glyph->setColor({70, 74, 88});
            glyph->setOpacity(220);
        }
        m_content->addChild(glyph, 2);
    }

    if (auto* gloss = look::sprite("paim_progBadgeGloss.png"_spr)) {
        look::fit(gloss, size);
        if (!unlocked) gloss->setOpacity(110);
        m_content->addChild(gloss, 3);
    }

    if (goal) {
        if (auto* text = CCLabelBMFont::create(badgeShortGoal(badge).c_str(), "bigFont.fnt")) {
            float const height = size * 0.135f;
            text->limitLabelWidth(size * 0.48f, height / std::max(1.f, text->getContentSize().height), 0.05f);
            text->setPosition({0.f, -size * 0.17f});
            text->setColor(unlocked ? look::kWhite : look::kDim);
            m_content->addChild(text, 4);
        }
    }

    if (!unlocked) {
        if (auto* lock = look::frame("GJ_lock_001.png")) {
            look::fit(lock, size * 0.30f);
            lock->setPosition({size * 0.31f, size * 0.31f});
            m_content->addChild(lock, 5);
        }
        if ((flags & TileProgress) && state.progress > 0.f) {
            if (auto* bar = look::staticBar(size * 0.74f, std::max(4.f, size * 0.12f),
                    state.progress, look::mix(rarity, look::kWhite, 0.15f))) {
                bar->setPosition({0.f, -size * 0.5f - 1.f});
                m_content->addChild(bar, 6);
            }
        }
    }

    return true;
}

void BadgeTileNode::playIntro(float delay) {
    if (!look::motion()) return;
    m_content->setScale(0.f);
    m_content->runAction(CCSequence::create(
        CCDelayTime::create(look::seconds(delay)),
        CCEaseBackOut::create(CCScaleTo::create(look::seconds(0.28f), 1.f)),
        nullptr));
}

void BadgeTileNode::playUnlock() {
    auto const rarity = rarityColor(m_badge->rarity);

    m_content->stopAllActions();
    m_content->setScale(0.3f);
    m_content->runAction(CCEaseElasticOut::create(CCScaleTo::create(0.85f, 1.f), 0.6f));

    if (auto* wave = look::sprite(badgeFrame(m_badge->rarity))) {
        look::fit(wave, m_size);
        wave->setColor(rarity);
        wave->setOpacity(160);
        wave->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
        float const from = wave->getScale();
        wave->runAction(CCSequence::create(
            CCSpawn::create(
                CCEaseSineOut::create(CCScaleTo::create(0.65f, from * 2.1f)),
                CCFadeTo::create(0.65f, 0),
                nullptr),
            CCRemoveSelf::create(),
            nullptr));
        m_content->addChild(wave, -2);
    }
}

} // namespace paimon::progression
