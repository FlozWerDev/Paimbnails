#include "XPBarNode.hpp"
#include "ProgressBarNode.hpp"
#include "ProgressionUI.hpp"
#include "../data/ProgressionStats.hpp"

#include <algorithm>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::progression {

namespace {

constexpr size_t kMaxSegments = 12;

int64_t lerpExp(int64_t from, int64_t to, float t) {
    return from + static_cast<int64_t>(std::llround(static_cast<double>(to - from) * t));
}

} // namespace

XPBarNode* XPBarNode::create(float width, float height) {
    auto ret = new XPBarNode();
    if (ret && ret->init(width, height)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool XPBarNode::init(float width, float height) {
    if (!CCNode::init()) return false;

    m_height = height;
    this->setContentSize({width, height});
    this->setAnchorPoint({0.5f, 0.5f});

    m_bar = ProgressBarNode::create(width, height);
    if (m_bar) {
        m_bar->setPosition({width / 2.f, height / 2.f});
        this->addChild(m_bar);
    }
    return true;
}

void XPBarNode::setTier(Tier const& tier) {
    if (m_bar) m_bar->setFillColor(tier.base);
}

void XPBarNode::setLevelUpCallback(std::function<void(int)> callback) {
    m_onLevelUp = std::move(callback);
}

void XPBarNode::setExp(int64_t exp) {
    stopTicking();
    m_queue.clear();
    m_segment = 0;
    m_exp = exp;
    apply(exp, levelForExp(exp));
}

void XPBarNode::animateTo(int64_t exp, float duration) {
    if (duration <= 0.f || exp <= m_exp || !look::motion()) {
        int const before = levelForExp(m_exp);
        setExp(exp);
        int const after = levelForExp(exp);
        if (after > before && m_onLevelUp) m_onLevelUp(after);
        return;
    }

    m_queue.clear();
    m_segment = 0;
    m_segmentTime = 0.f;

    int64_t cursor = m_exp;
    int64_t const span = exp - m_exp;
    while (cursor < exp && m_queue.size() < kMaxSegments) {
        int const level = levelForExp(cursor);
        int64_t const stop = level >= kMaxLevel ? exp : std::min(exp, expForLevel(level + 1));
        float const share = static_cast<float>(stop - cursor) / static_cast<float>(std::max<int64_t>(1, span));
        m_queue.push_back({cursor, stop, std::max(0.18f, look::seconds(duration) * share)});
        cursor = stop;
    }
    // a huge jump gets folded into the last segment instead of dozens of tiny ones.
    if (cursor < exp && !m_queue.empty()) m_queue.back().to = exp;

    if (!m_ticking) {
        this->scheduleUpdate();
        m_ticking = true;
    }
}

void XPBarNode::apply(int64_t exp, int level) {
    if (!m_bar) return;
    int64_t const base = expForLevel(level);
    int64_t const span = expSpanOfLevel(level);
    float const progress = span > 0
        ? std::clamp(static_cast<float>(exp - base) / static_cast<float>(span), 0.f, 1.f)
        : 1.f;

    m_bar->setProgress(progress);
    m_bar->setText(span > 0
        ? fmt::format("{} / {} XP", formatCount(exp - base), formatCount(span))
        : std::string("MAX"));
}

void XPBarNode::stopTicking() {
    if (!m_ticking) return;
    this->unscheduleUpdate();
    m_ticking = false;
}

void XPBarNode::update(float dt) {
    if (m_segment >= m_queue.size()) {
        stopTicking();
        return;
    }

    auto const segment = m_queue[m_segment];
    m_segmentTime = std::min(m_segmentTime + dt, segment.duration);
    float const t = segment.duration > 0.f ? m_segmentTime / segment.duration : 1.f;
    float const eased = 1.f - std::pow(1.f - t, 3.f);

    int const level = levelForExp(segment.from);
    m_exp = lerpExp(segment.from, segment.to, eased);
    apply(std::min(m_exp, level >= kMaxLevel ? m_exp : expForLevel(level + 1) - 1), level);

    if (m_segmentTime < segment.duration) return;

    ++m_segment;
    m_segmentTime = 0.f;
    m_exp = segment.to;

    int const reached = levelForExp(segment.to);
    if (reached > level) {
        if (m_bar) m_bar->flash();
        // the callback may tear the toast down; nothing after it touches members.
        if (m_segment >= m_queue.size()) {
            apply(m_exp, reached);
            stopTicking();
        }
        if (m_onLevelUp) m_onLevelUp(reached);
        return;
    }
    if (m_segment >= m_queue.size()) {
        apply(m_exp, reached);
        stopTicking();
    }
}

} // namespace paimon::progression
