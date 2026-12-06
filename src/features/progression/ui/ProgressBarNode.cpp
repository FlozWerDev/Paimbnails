#include "ProgressBarNode.hpp"
#include "ProgressionUI.hpp"

#include <algorithm>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::progression {

namespace {

constexpr float kTexH = 14.f;
constexpr float kCap = 7.f;
constexpr NineSlice::Insets kInsets{kCap * 0.5f, kCap, kCap * 0.5f, kCap};

NineSlice* capsule(char const* frame, float width, float height) {
    auto* node = look::slice(frame, kInsets);
    if (!node) return nullptr;
    node->setScaleMultiplier(std::max(0.1f, height / kTexH));
    node->setContentSize({width, height});
    node->setAnchorPoint({0.f, 0.f});
    return node;
}

} // namespace

ProgressBarNode* ProgressBarNode::create(float width, float height) {
    auto ret = new ProgressBarNode();
    if (ret && ret->init(width, height)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ProgressBarNode::init(float width, float height) {
    if (!CCNode::init()) return false;

    m_width = std::max(8.f, width);
    m_height = std::max(4.f, height);
    m_pad = std::max(1.f, m_height * 0.18f);
    this->setContentSize({m_width, m_height});
    this->setAnchorPoint({0.5f, 0.5f});

    if (auto* track = capsule("paim_progBarTrack.png"_spr, m_width, m_height)) {
        this->addChild(track, 0);
    }

    float const innerH = m_height - m_pad * 2.f;
    m_fill = capsule("paim_progBarFill.png"_spr, innerH, innerH);
    if (m_fill) {
        m_fill->setPosition({m_pad, m_pad});
        m_fill->setVisible(false);
        this->addChild(m_fill, 1);
    }
    return true;
}

void ProgressBarNode::setFillColor(ccColor3B color) {
    if (m_fill) m_fill->setColor(color);
}

void ProgressBarNode::setText(std::string const& text, float scale, ccColor3B color) {
    if (!m_label) {
        m_label = CCLabelBMFont::create("", "bigFont.fnt");
        if (!m_label) return;
        m_label->setPosition({m_width / 2.f, m_height / 2.f + 0.5f});
        this->addChild(m_label, 3);
    }
    if (scale <= 0.f) scale = std::clamp(m_height * 0.024f, 0.18f, 0.42f);
    m_label->setString(text.c_str());
    m_label->limitLabelWidth(std::max(10.f, m_width - m_height), scale, 0.12f);
    m_label->setColor(color);
}

void ProgressBarNode::setProgress(float progress) {
    m_duration = 0.f;
    m_delay = 0.f;
    m_target = progress;
    apply(progress);
    if (m_ticking) {
        this->unscheduleUpdate();
        m_ticking = false;
    }
}

void ProgressBarNode::animateTo(float progress, float delay, float duration) {
    if (duration <= 0.f || !look::motion()) {
        setProgress(progress);
        return;
    }
    m_from = m_shown;
    m_target = progress;
    m_delay = look::seconds(delay);
    m_duration = look::seconds(duration);
    m_elapsed = 0.f;
    apply(m_from);
    if (!m_ticking) {
        this->scheduleUpdate();
        m_ticking = true;
    }
}

void ProgressBarNode::apply(float progress) {
    m_shown = std::clamp(progress, 0.f, 1.f);
    if (!m_fill) return;

    float const innerH = m_height - m_pad * 2.f;
    float const innerW = (m_width - m_pad * 2.f) * m_shown;
    if (innerW <= 0.5f) {
        m_fill->setVisible(false);
        return;
    }
    m_fill->setVisible(true);
    // shorter than its own cap: keep the round end and squash it instead.
    if (innerW < innerH) {
        m_fill->setContentSize({innerH, innerH});
        m_fill->setScaleX(innerW / innerH);
    } else {
        m_fill->setScaleX(1.f);
        m_fill->setContentSize({innerW, innerH});
    }
}

void ProgressBarNode::flash() {
    auto* glare = capsule("paim_progBarFill.png"_spr, m_width, m_height);
    if (!glare) return;
    glare->runAction(CCSequence::create(
        CCFadeTo::create(look::seconds(0.4f), 0),
        CCRemoveSelf::create(),
        nullptr));
    this->addChild(glare, 2);
}

void ProgressBarNode::update(float dt) {
    if (m_duration <= 0.f) {
        this->unscheduleUpdate();
        m_ticking = false;
        return;
    }
    if (m_delay > 0.f) {
        m_delay -= dt;
        return;
    }

    m_elapsed = std::min(m_elapsed + dt, m_duration);
    float const t = m_elapsed / m_duration;
    float const eased = 1.f - std::pow(1.f - t, 3.f);
    apply(m_from + (m_target - m_from) * eased);

    if (m_elapsed >= m_duration) {
        m_duration = 0.f;
        this->unscheduleUpdate();
        m_ticking = false;
    }
}

} // namespace paimon::progression
