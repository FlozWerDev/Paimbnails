#include "ProgressionPopup.hpp"
#include "BadgeDetailPopup.hpp"
#include "BadgeTileNode.hpp"
#include "ProgressBarNode.hpp"
#include "ProgressionUI.hpp"
#include "TierMedalNode.hpp"
#include "XPBarNode.hpp"
#include "../data/ProgressionStats.hpp"
#include "../data/ProgressionTiers.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/ScissorClipNode.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/FLAlertLayer.hpp>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::progression {

namespace {

constexpr float kPopupW = 456.f;
constexpr float kPopupH = 300.f;
constexpr float kPageW = 424.f;
constexpr float kPageH = 222.f;
constexpr float kPageX = (kPopupW - kPageW) / 2.f;
constexpr float kPageY = 14.f;

constexpr float kTabTrackW = 400.f;
constexpr float kTabTrackH = 24.f;
constexpr float kTabY = kPopupH - 46.f;

// badges page
constexpr float kSideW = 112.f;
constexpr float kGridGap = 6.f;
constexpr float kGridW = kPageW - kSideW - kGridGap;
constexpr float kGridH = kPageH - 28.f;
constexpr int kGridColumns = 6;
constexpr float kTileSize = 40.f;
constexpr float kRowH = 54.f;
// only the rows on screen at open pop in; the rest appear as they scroll.
constexpr int kIntroRows = 4;

char const* const kTabKeys[] = {
    "progression.tab.overview",
    "progression.tab.tiers",
    "progression.tab.sources",
    "progression.tab.badges",
};

ccColor3B sourceColor(ExpSource source) {
    switch (source) {
        case ExpSource::Stars:         return {255, 220,  90};
        case ExpSource::Moons:         return {150, 190, 255};
        case ExpSource::Diamonds:      return {110, 230, 240};
        case ExpSource::UserCoins:     return {214, 218, 228};
        case ExpSource::SecretCoins:   return {255, 195,  80};
        case ExpSource::Demons:        return {235,  90,  90};
        case ExpSource::CreatorPoints: return {130, 240, 150};
        case ExpSource::Mastery:       return {190, 140, 255};
    }
    return {255, 255, 255};
}

// flat per-unit price, 0 when the source pays by difficulty.
int sourceRate(ExpSource source) {
    using namespace exp_values;
    switch (source) {
        case ExpSource::Stars:         return kStar;
        case ExpSource::Moons:         return kMoon;
        case ExpSource::Diamonds:      return kDiamond;
        case ExpSource::UserCoins:     return kUserCoin;
        case ExpSource::SecretCoins:   return kSecretCoin;
        case ExpSource::CreatorPoints: return kCreatorPoint;
        case ExpSource::Demons:
        case ExpSource::Mastery:       return 0;
    }
    return 0;
}

std::string sourceDetail(ExpEntry const& entry) {
    int const rate = sourceRate(entry.source);
    if (rate > 0) return fmt::format("{} x {}", formatCount(entry.count), rate);
    if (entry.count <= 0) return "0";
    return fmt::format("{} x ~{}", formatCount(entry.count), formatCount(entry.exp / entry.count));
}

int percentOf(int64_t part, int64_t whole) {
    if (whole <= 0) return 0;
    return static_cast<int>(std::lround(100.0 * static_cast<double>(part) / static_cast<double>(whole)));
}

int badgeIndex(BadgeDef const* badge) {
    return static_cast<int>(badge - allBadges().data());
}

CCMenu* zeroMenu(CCNode* parent, int z = 2) {
    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    menu->setAnchorPoint({0.f, 0.f});
    menu->setContentSize(parent->getContentSize());
    parent->addChild(menu, z);
    return menu;
}

CCMenuItemSpriteExtra* badgeButton(BadgeState const& state, float size, unsigned flags,
    CCObject* target, SEL_MenuHandler handler) {
    auto* tile = BadgeTileNode::create(state, size, flags);
    if (!tile) return nullptr;
    auto* btn = CCMenuItemSpriteExtra::create(tile, target, handler);
    if (btn) btn->setTag(badgeIndex(state.def));
    return btn;
}

} // namespace

ProgressionPopup* ProgressionPopup::create(BadgeContext const& ctx, std::string const& username) {
    auto ret = new ProgressionPopup();
    if (ret && ret->init(ctx, username)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ProgressionPopup::init(BadgeContext const& ctx, std::string const& username) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    m_ctx = ctx;
    m_board = evaluateBadges(ctx);

    auto& loc = Localization::get();
    auto const& tier = tierForLevel(ctx.level);

    this->addCorners(SideArtStyle::PopupGold, 0.70f);
    this->setTitle(username.empty() ? loc.getString("progression.title") : username, "goldFont.fnt", 0.72f, 18.f);
    if (m_title) m_title->setColor(tier.accent);

    using namespace exp_values;
    this->addInfoButton(loc.getString("progression.info.title"), fmt::format(
        fmt::runtime(loc.getString("progression.info.body")),
        kStar, kMoon, kDiamond, kUserCoin, kSecretCoin, kDemonEasy, kDemonExtreme, kCreatorPoint));

    buildTabs();

    if (auto* stencil = paimon::SpriteHelper::createRectStencil(kPageW, kPageH)) {
        if (auto* clip = paimon::ScissorClipNode::create(stencil)) {
            clip->setAlphaThreshold(0.05f);
            clip->setContentSize({kPageW, kPageH});
            clip->setPosition({kPageX, kPageY});
            m_pageHolder = clip;
            m_mainLayer->addChild(clip, 1);
        }
    }

    showTab(0, false);
    paimon::markDynamicPopup(this);
    return true;
}

// ---------------------------------------------------------------------------
// tabs: one dark track, a sliding pill marks the open page.
// ---------------------------------------------------------------------------

void ProgressionPopup::buildTabs() {
    auto& loc = Localization::get();
    auto const& tier = tierForLevel(m_ctx.level);

    float const left = (kPopupW - kTabTrackW) / 2.f;
    if (auto* track = paimon::ui::makeInset({kTabTrackW, kTabTrackH}, 120)) {
        track->setPosition({left, kTabY - kTabTrackH / 2.f});
        m_mainLayer->addChild(track, 1);
    }

    constexpr float pad = 3.f;
    float const segW = (kTabTrackW - pad * 2.f) / kTabCount;
    float const segH = kTabTrackH - pad * 2.f;

    m_tabPill = look::pill({segW - 2.f, segH}, look::shade(tier.base, 0.85f));
    if (m_tabPill) {
        m_tabPill->setAnchorPoint({0.5f, 0.5f});
        m_tabPill->setPosition({left + pad + segW / 2.f, kTabY});
        m_mainLayer->addChild(m_tabPill, 2);
    }

    auto* menu = zeroMenu(m_mainLayer, 3);
    menu->setID("progression-tabs"_spr);

    for (int i = 0; i < kTabCount; ++i) {
        auto* content = CCNode::create();
        content->setContentSize({segW, segH});
        auto* text = look::label(loc.getString(kTabKeys[i]), "bigFont.fnt", 0.36f, segW - 14.f, look::kMuted);
        if (text) {
            text->setPosition({segW / 2.f, segH / 2.f + 0.5f});
            content->addChild(text);
        }
        auto* btn = CCMenuItemSpriteExtra::create(content, this, menu_selector(ProgressionPopup::onTab));
        if (!btn) continue;
        float const x = left + pad + segW * (static_cast<float>(i) + 0.5f);
        btn->setTag(i);
        btn->setPosition({x, kTabY});
        menu->addChild(btn);
        m_tabLabels.push_back(text);
        m_tabCenters.push_back(x);
    }
}

void ProgressionPopup::onTab(CCObject* sender) {
    int const index = sender ? sender->getTag() : 0;
    if (index != m_tab) showTab(index, true);
}

CCNode* ProgressionPopup::buildPage(int index) {
    switch (index) {
        case 1: return buildTiers();
        case 2: return buildSources();
        case 3: return buildBadges();
        default: return buildOverview();
    }
}

void ProgressionPopup::showTab(int index, bool animated) {
    if (!m_pageHolder) return;
    index = std::clamp(index, 0, kTabCount - 1);
    int const previous = m_tab;
    m_tab = index;
    animated = animated && look::motion() && previous >= 0;

    for (size_t i = 0; i < m_tabLabels.size(); ++i) {
        if (m_tabLabels[i]) m_tabLabels[i]->setColor(static_cast<int>(i) == index ? look::kWhite : look::kMuted);
    }
    if (m_tabPill && index < static_cast<int>(m_tabCenters.size())) {
        CCPoint const target{m_tabCenters[index], kTabY};
        m_tabPill->stopAllActions();
        if (animated) {
            m_tabPill->runAction(CCEaseExponentialOut::create(CCMoveTo::create(look::seconds(0.32f), target)));
        } else {
            m_tabPill->setPosition(target);
        }
    }

    // pages are built on first visit and kept; switching back is free.
    if (!m_pages[index]) {
        m_pages[index] = buildPage(index);
        if (!m_pages[index]) return;
        m_pageHolder->addChild(m_pages[index]);
    }

    auto* page = m_pages[index];
    auto* old = previous >= 0 && previous != index ? m_pages[previous] : nullptr;
    float const dir = index > previous ? 1.f : -1.f;

    page->stopAllActions();
    page->setVisible(true);
    if (old) old->stopAllActions();

    if (animated && old) {
        old->runAction(CCSequence::create(
            CCEaseSineIn::create(CCMoveTo::create(look::seconds(0.16f), ccp(-dir * kPageW, 0.f))),
            CCHide::create(),
            nullptr));
        page->setPosition({dir * kPageW, 0.f});
        page->runAction(CCEaseExponentialOut::create(CCMoveTo::create(look::seconds(0.34f), ccp(0.f, 0.f))));
    } else {
        if (old) old->setVisible(false);
        page->setPosition({0.f, 0.f});
    }
}

// ---------------------------------------------------------------------------
// overview: hero with the level, then next tier, closest goals and best badges.
// ---------------------------------------------------------------------------

CCNode* ProgressionPopup::buildOverview() {
    auto& loc = Localization::get();
    auto const& tier = tierForLevel(m_ctx.level);
    bool const maxed = m_ctx.level >= kMaxLevel;

    auto* page = CCNode::create();
    page->setContentSize({kPageW, kPageH});

    constexpr float heroH = 104.f;
    constexpr float heroY = kPageH - heroH;
    if (auto* hero = paimon::ui::makeInset({kPageW, heroH}, 110)) {
        hero->setPosition({0.f, heroY});
        page->addChild(hero, 0);
    }
    if (auto* strip = paimon::ui::makeInset({kPageW, 3.f}, 160, tier.base)) {
        strip->setPosition({0.f, heroY});
        page->addChild(strip, 0);
    }

    CCPoint const medalAt{54.f, heroY + heroH / 2.f};
    if (auto* halo = look::glow(tier.base, 58.f, 0.35f)) {
        halo->setPosition(medalAt);
        page->addChild(halo, 1);
    }
    if (auto* medal = TierMedalNode::create(m_ctx.level, 66.f)) {
        medal->setProgress(levelProgress(m_ctx.exp));
        medal->setPosition(medalAt);
        medal->playIntro(0.04f);
        page->addChild(medal, 2);
    }

    constexpr float colL = 106.f;
    constexpr float colR = kPageW - 12.f;
    float const top = kPageH;

    if (auto* name = look::label(tier.name, "goldFont.fnt", 0.56f, 170.f, tier.accent, {0.f, 0.5f})) {
        name->setPosition({colL, top - 17.f});
        page->addChild(name, 2);
    }
    if (auto* tierChip = look::chip(
            fmt::format("{} {} / {}", loc.getString("progression.tier"), tier.index + 1, kTierCount),
            15.f, look::shade(tier.base, 0.55f), look::mix(tier.accent, look::kWhite, 0.5f))) {
        tierChip->setAnchorPoint({1.f, 0.5f});
        tierChip->setPosition({colR, top - 17.f});
        page->addChild(tierChip, 2);
    }

    float levelRight = colL;
    if (auto* word = look::label(loc.getString("progression.level"), "goldFont.fnt", 0.40f, look::kGold, {0.f, 0.5f})) {
        word->setPosition({colL, top - 42.f});
        page->addChild(word, 2);
        levelRight = colL + word->getScaledContentSize().width + 6.f;
    }
    if (auto* value = look::label(std::to_string(m_ctx.level), "bigFont.fnt", 0.70f, look::kWhite, {0.f, 0.5f})) {
        value->setPosition({levelRight, top - 41.f});
        if (look::motion()) {
            value->setScale(0.f);
            value->runAction(CCSequence::create(
                CCDelayTime::create(look::seconds(0.1f)),
                CCEaseBackOut::create(CCScaleTo::create(look::seconds(0.34f), 0.70f)),
                nullptr));
        }
        page->addChild(value, 2);
    }

    if (auto* totalWord = look::label(loc.getString("progression.total-xp"), "bigFont.fnt", 0.22f, look::kMuted, {1.f, 0.5f})) {
        totalWord->setPosition({colR, top - 35.f});
        page->addChild(totalWord, 2);
    }
    if (auto* total = look::label(formatCount(m_ctx.exp), "bigFont.fnt", 0.36f, 130.f, look::kXp, {1.f, 0.5f})) {
        total->setPosition({colR, top - 48.f});
        page->addChild(total, 2);
    }

    if (auto* bar = XPBarNode::create(colR - colL, 17.f)) {
        bar->setTier(tier);
        bar->setExp(m_ctx.exp);
        bar->setPosition({(colL + colR) / 2.f, top - 68.f});
        page->addChild(bar, 2);
    }

    int64_t const toNext = maxed ? 0 : expForLevel(m_ctx.level + 1) - m_ctx.exp;
    if (auto* hint = look::label(
            maxed ? loc.getString("progression.maxed")
                  : fmt::format(fmt::runtime(loc.getString("progression.xp-left")),
                                formatCount(toNext), m_ctx.level + 1),
            "bigFont.fnt", 0.24f, 230.f, look::kMuted, {0.f, 0.5f})) {
        hint->setPosition({colL, top - 88.f});
        page->addChild(hint, 2);
    }
    if (auto* pct = look::label(fmt::format("{}%", static_cast<int>(levelProgress(m_ctx.exp) * 100.f)),
            "bigFont.fnt", 0.26f, tier.accent, {1.f, 0.5f})) {
        pct->setPosition({colR, top - 88.f});
        page->addChild(pct, 2);
    }

    // ----- cards -----
    constexpr float cardH = kPageH - heroH - 8.f;
    constexpr float gap = 6.f;
    constexpr float nextW = 136.f;
    constexpr float goalsW = 150.f;
    constexpr float bestW = kPageW - nextW - goalsW - gap * 2.f;
    constexpr float bodyH = cardH - look::kCardHeader;

    auto* menu = zeroMenu(page, 5);

    // next tier
    bool const lastTier = tier.index >= kTierCount - 1;
    auto const& nextTier = tierAt(lastTier ? tier.index : tier.index + 1);
    int const goalLevel = nextTierLevel(tier.index);
    if (auto* next = look::card({nextW, cardH},
            loc.getString(lastTier ? "progression.max-tier" : "progression.next-tier").c_str(), nextTier.accent)) {
        page->addChild(next, 1);

        if (auto* medal = TierMedalNode::create(lastTier ? m_ctx.level : goalLevel, 40.f, MedalMode::Static)) {
            medal->setPosition({30.f, bodyH / 2.f + 9.f});
            medal->playIntro(0.16f);
            next->addChild(medal, 1);
        }
        if (auto* name = look::label(nextTier.name, "bigFont.fnt", 0.34f, 76.f, nextTier.accent, {0.f, 0.5f})) {
            name->setPosition({56.f, bodyH / 2.f + 18.f});
            next->addChild(name, 1);
        }

        int const tierStart = tierFirstLevel(tier.index);
        float const span = static_cast<float>(std::max(1, goalLevel - tierStart));
        float const tierProgress = lastTier ? 1.f
            : std::clamp(static_cast<float>(m_ctx.level - tierStart) / span, 0.f, 1.f);

        auto const line1 = lastTier ? loc.getString("progression.tier.reached-plain")
            : fmt::format(fmt::runtime(loc.getString("progression.at-level")), goalLevel);
        if (auto* at = look::label(line1, "bigFont.fnt", 0.22f, 76.f, look::kMuted, {0.f, 0.5f})) {
            at->setPosition({56.f, bodyH / 2.f + 5.f});
            next->addChild(at, 1);
        }
        if (!lastTier) {
            if (auto* left = look::label(
                    fmt::format(fmt::runtime(loc.getString("progression.levels-left")), goalLevel - m_ctx.level),
                    "bigFont.fnt", 0.20f, 76.f, look::kDim, {0.f, 0.5f})) {
                left->setPosition({56.f, bodyH / 2.f - 6.f});
                next->addChild(left, 1);
            }
        }
        if (auto* bar = ProgressBarNode::create(nextW - 20.f, 10.f)) {
            bar->setFillColor(nextTier.base);
            bar->animateTo(tierProgress, 0.2f, 0.5f);
            bar->setPosition({nextW / 2.f, 12.f});
            next->addChild(bar, 1);
        }
    }

    // closest goals: the three locked badges with the most progress.
    if (auto* goals = look::card({goalsW, cardH}, loc.getString("progression.closest").c_str())) {
        goals->setPosition({nextW + gap, 0.f});
        page->addChild(goals, 1);

        std::vector<BadgeState const*> locked;
        for (auto const& state : m_board.states) {
            if (!state.unlocked) locked.push_back(&state);
        }
        std::stable_sort(locked.begin(), locked.end(), [](BadgeState const* a, BadgeState const* b) {
            return a->progress > b->progress;
        });
        if (locked.size() > 3) locked.resize(3);

        if (locked.empty()) {
            if (auto* done = look::label(loc.getString("progression.all-done"), "bigFont.fnt", 0.26f,
                    goalsW - 16.f, look::kGold)) {
                done->setPosition({goalsW / 2.f, bodyH / 2.f});
                goals->addChild(done, 1);
            }
        }

        float const rowH = (bodyH - 4.f) / 3.f;
        for (size_t i = 0; i < locked.size(); ++i) {
            auto const& state = *locked[i];
            auto* row = CCNode::create();
            row->setContentSize({goalsW - 8.f, rowH});

            if (auto* tile = BadgeTileNode::create(state, 22.f, TileNone)) {
                tile->setPosition({14.f, rowH / 2.f});
                row->addChild(tile);
            }
            if (auto* name = look::label(state.def->name, "bigFont.fnt", 0.22f, 84.f, look::kWhite, {0.f, 0.5f})) {
                name->setPosition({29.f, rowH / 2.f + 5.f});
                row->addChild(name);
            }
            if (auto* pct = look::label(fmt::format("{}%", static_cast<int>(state.progress * 100.f)),
                    "bigFont.fnt", 0.2f, rarityColor(state.def->rarity), {1.f, 0.5f})) {
                pct->setPosition({goalsW - 14.f, rowH / 2.f + 5.f});
                row->addChild(pct);
            }
            if (auto* bar = look::staticBar(goalsW - 45.f, 6.f, state.progress, rarityColor(state.def->rarity))) {
                bar->setPosition({29.f + (goalsW - 45.f) / 2.f, rowH / 2.f - 5.f});
                row->addChild(bar);
            }

            auto* btn = CCMenuItemSpriteExtra::create(row, this, menu_selector(ProgressionPopup::onBadge));
            if (!btn) continue;
            btn->setTag(badgeIndex(state.def));
            btn->m_scaleMultiplier = 1.04f;
            btn->setPosition({nextW + gap + goalsW / 2.f, bodyH - 2.f - rowH * (static_cast<float>(i) + 0.5f)});
            menu->addChild(btn);
        }
    }

    // best badges: count plus the four rarest unlocked.
    if (auto* best = look::card({bestW, cardH}, loc.getString("progression.tab.badges").c_str(), tier.accent)) {
        best->setPosition({kPageW - bestW, 0.f});
        page->addChild(best, 1);

        int const total = static_cast<int>(m_board.states.size());
        if (auto* count = look::label(fmt::format("{} / {}", m_board.unlocked, total), "bigFont.fnt", 0.36f,
                bestW - 50.f, look::kWhite, {0.f, 0.5f})) {
            count->setPosition({10.f, bodyH - 10.f});
            best->addChild(count, 1);
        }
        if (auto* pct = look::label(fmt::format("{}%", percentOf(m_board.unlocked, total)), "bigFont.fnt", 0.26f,
                tier.accent, {1.f, 0.5f})) {
            pct->setPosition({bestW - 10.f, bodyH - 10.f});
            best->addChild(pct, 1);
        }
        if (auto* bar = ProgressBarNode::create(bestW - 20.f, 9.f)) {
            bar->setFillColor(tier.base);
            bar->animateTo(total > 0 ? static_cast<float>(m_board.unlocked) / static_cast<float>(total) : 0.f, 0.24f, 0.5f);
            bar->setPosition({bestW / 2.f, bodyH - 26.f});
            best->addChild(bar, 1);
        }

        std::vector<BadgeState const*> owned;
        for (auto const& state : m_board.states) {
            if (state.unlocked) owned.push_back(&state);
        }
        std::stable_sort(owned.begin(), owned.end(), [](BadgeState const* a, BadgeState const* b) {
            return a->def->rarity > b->def->rarity;
        });
        if (owned.size() > 4) owned.resize(4);

        if (owned.empty()) {
            if (auto* none = look::label(loc.getString("progression.no-badges"), "bigFont.fnt", 0.22f,
                    bestW - 16.f, look::kDim)) {
                none->setPosition({bestW / 2.f, 20.f});
                best->addChild(none, 1);
            }
        }
        float const step = (bestW - 12.f) / 4.f;
        for (size_t i = 0; i < owned.size(); ++i) {
            auto* btn = badgeButton(*owned[i], 26.f, TileNone, this, menu_selector(ProgressionPopup::onBadge));
            if (!btn) continue;
            if (auto* tile = typeinfo_cast<BadgeTileNode*>(btn->getNormalImage())) {
                tile->playIntro(0.26f + 0.06f * static_cast<float>(i));
            }
            btn->setPosition({kPageW - bestW + 6.f + step * (static_cast<float>(i) + 0.5f), 21.f});
            menu->addChild(btn);
        }
    }

    return page;
}

// ---------------------------------------------------------------------------
// tier road: all twenty tiers, reached ones in colour.
// ---------------------------------------------------------------------------

CCNode* ProgressionPopup::buildTiers() {
    auto& loc = Localization::get();
    int const current = tierIndexForLevel(m_ctx.level);

    auto* page = CCNode::create();
    page->setContentSize({kPageW, kPageH});
    auto* menu = zeroMenu(page, 2);

    constexpr int cols = 4;
    constexpr int rows = (kTierCount + cols - 1) / cols;
    constexpr float gapX = 6.f;
    constexpr float gapY = 5.f;
    constexpr float cellW = (kPageW - gapX * (cols - 1)) / cols;
    constexpr float cellH = (kPageH - gapY * (rows - 1)) / rows;

    for (int i = 0; i < kTierCount; ++i) {
        auto const& tier = tierAt(i);
        bool const reached = i <= current;
        bool const isCurrent = i == current;

        auto* cell = CCNode::create();
        cell->setContentSize({cellW, cellH});

        ccColor3B const bg = isCurrent ? look::shade(tier.base, 0.55f) : ccColor3B{0, 0, 0};
        if (auto* inset = paimon::ui::makeInset({cellW, cellH}, isCurrent ? 230 : (reached ? 105 : 60), bg)) {
            cell->addChild(inset, 0);
        }
        if (isCurrent) {
            if (auto* frame = look::pill({cellW, 3.f}, tier.accent)) {
                frame->setPosition({0.f, 0.f});
                cell->addChild(frame, 1);
            }
        }

        auto mode = reached ? MedalMode::Static : MedalMode::Locked;
        if (auto* medal = TierMedalNode::create(tierFirstLevel(i), cellH - 10.f, mode)) {
            medal->setPosition({cellH / 2.f + 1.f, cellH / 2.f});
            cell->addChild(medal, 2);
        }

        float const textX = cellH + 3.f;
        float const textW = cellW - textX - 5.f;
        if (auto* name = look::label(tier.name, "bigFont.fnt", 0.28f, textW,
                reached ? tier.accent : look::kDim, {0.f, 0.5f})) {
            name->setPosition({textX, cellH / 2.f + 6.f});
            cell->addChild(name, 2);
        }

        if (isCurrent && tierLastLevel(i) > tierFirstLevel(i)) {
            float const span = static_cast<float>(tierLastLevel(i) + 1 - tierFirstLevel(i));
            float const inTier = static_cast<float>(m_ctx.level - tierFirstLevel(i)) + levelProgress(m_ctx.exp);
            if (auto* bar = look::staticBar(textW, 6.f, std::clamp(inTier / span, 0.f, 1.f), tier.base)) {
                bar->setPosition({textX + textW / 2.f, cellH / 2.f - 7.f});
                cell->addChild(bar, 2);
            }
        } else if (auto* range = look::label(
                fmt::format(fmt::runtime(loc.getString("progression.tier.levels")), tierFirstLevel(i), tierLastLevel(i)),
                "bigFont.fnt", 0.19f, textW, reached ? look::kMuted : look::kDim, {0.f, 0.5f})) {
            range->setPosition({textX, cellH / 2.f - 7.f});
            cell->addChild(range, 2);
        }

        if (!reached) {
            if (auto* lock = look::frame("GJ_lock_001.png")) {
                look::fit(lock, 10.f);
                lock->setPosition({cellW - 9.f, cellH - 9.f});
                lock->setOpacity(200);
                cell->addChild(lock, 3);
            }
        }

        auto* btn = CCMenuItemSpriteExtra::create(cell, this, menu_selector(ProgressionPopup::onTier));
        if (!btn) continue;
        btn->setTag(i);
        btn->m_scaleMultiplier = 1.04f;
        int const col = i % cols;
        int const row = i / cols;
        btn->setPosition({cellW / 2.f + (cellW + gapX) * col, kPageH - cellH / 2.f - (cellH + gapY) * row});
        menu->addChild(btn);
        if (look::motion()) {
            btn->setScale(0.f);
            btn->runAction(CCSequence::create(
                CCDelayTime::create(look::seconds(0.015f * static_cast<float>(i))),
                CCEaseBackOut::create(CCScaleTo::create(look::seconds(0.25f), 1.f)),
                nullptr));
        }
    }
    return page;
}

void ProgressionPopup::onTier(CCObject* sender) {
    if (!sender) return;
    auto& loc = Localization::get();
    int const index = std::clamp(sender->getTag(), 0, kTierCount - 1);
    auto const& tier = tierAt(index);

    int64_t const startExp = expForLevel(tierFirstLevel(index));
    auto const state = m_ctx.exp >= startExp
        ? loc.getString("progression.tier.reached")
        : fmt::format(fmt::runtime(loc.getString("progression.tier.to-go")), formatCount(startExp - m_ctx.exp));
    auto const body = fmt::format(fmt::runtime(loc.getString("progression.tier.info-body")),
        tierFirstLevel(index), tierLastLevel(index), formatCount(startExp), state);

    if (auto* alert = FLAlertLayer::create(nullptr, tier.name, body, "OK", nullptr, 300.f)) {
        alert->show();
    }
}

// ---------------------------------------------------------------------------
// sources: every xp source as a row, biggest first.
// ---------------------------------------------------------------------------

CCNode* ProgressionPopup::buildSources() {
    auto& loc = Localization::get();
    auto const report = computeExp(m_ctx.stats);

    auto* page = CCNode::create();
    page->setContentSize({kPageW, kPageH});

    std::vector<ExpEntry> rows(report.entries.begin(), report.entries.end());
    std::stable_sort(rows.begin(), rows.end(), [](ExpEntry const& a, ExpEntry const& b) { return a.exp > b.exp; });
    int64_t const peak = std::max<int64_t>(1, rows.front().exp);

    constexpr float headerH = 22.f;
    if (auto* header = look::label(loc.getString("progression.sources.title"), "goldFont.fnt", 0.44f, 260.f,
            look::kWhite, {0.f, 0.5f})) {
        header->setPosition({4.f, kPageH - headerH / 2.f});
        page->addChild(header);
    }
    if (auto* total = look::label(fmt::format("{} XP", formatCount(m_ctx.exp)), "bigFont.fnt", 0.30f, look::kXp,
            {1.f, 0.5f})) {
        total->setPosition({kPageW - 4.f, kPageH - headerH / 2.f});
        page->addChild(total);
    }

    constexpr float listH = kPageH - headerH - 2.f;
    if (auto* inset = paimon::ui::makeInset({kPageW, listH}, 100)) page->addChild(inset, 0);

    float const rowH = (listH - 4.f) / static_cast<float>(rows.size());
    constexpr float barX = 138.f;
    constexpr float barW = 196.f;

    for (size_t i = 0; i < rows.size(); ++i) {
        auto const& entry = rows[i];
        float const y = listH - 2.f - rowH * (static_cast<float>(i) + 0.5f);
        bool const empty = entry.exp <= 0;
        auto const color = empty ? look::kDim : sourceColor(entry.source);

        if (i % 2 == 0) {
            if (auto* stripe = paimon::ui::makeInset({kPageW - 6.f, rowH - 1.f}, 45)) {
                stripe->setPosition({3.f, y - rowH / 2.f + 0.5f});
                page->addChild(stripe, 0);
            }
        }
        if (auto* icon = look::frame(sourceIconFrame(entry.source))) {
            look::fit(icon, 15.f);
            icon->setPosition({15.f, y});
            if (empty) icon->setOpacity(110);
            page->addChild(icon, 1);
        }
        if (auto* name = look::label(loc.getString(std::string("progression.source.") + sourceId(entry.source)),
                "bigFont.fnt", 0.28f, 98.f, empty ? look::kDim : look::kWhite, {0.f, 0.5f})) {
            name->setPosition({29.f, y + 4.5f});
            page->addChild(name, 1);
        }
        if (auto* detail = look::label(sourceDetail(entry), "bigFont.fnt", 0.19f, 98.f, look::kDim, {0.f, 0.5f})) {
            detail->setPosition({29.f, y - 5.5f});
            page->addChild(detail, 1);
        }

        float const ratio = std::clamp(static_cast<float>(entry.exp) / static_cast<float>(peak), 0.f, 1.f);
        if (auto* bar = ProgressBarNode::create(barW, 10.f)) {
            bar->setFillColor(color);
            bar->animateTo(ratio, 0.04f + 0.04f * static_cast<float>(i), 0.42f);
            bar->setPosition({barX + barW / 2.f, y});
            page->addChild(bar, 1);
        }
        if (auto* value = look::label(fmt::format("{} XP", formatCount(entry.exp)), "bigFont.fnt", 0.27f, 70.f,
                color, {1.f, 0.5f})) {
            value->setPosition({kPageW - 10.f, y + 4.5f});
            page->addChild(value, 1);
        }
        if (auto* share = look::label(fmt::format("{}%", percentOf(entry.exp, report.total)), "bigFont.fnt", 0.19f,
                look::kDim, {1.f, 0.5f})) {
            share->setPosition({kPageW - 10.f, y - 5.5f});
            page->addChild(share, 1);
        }
    }
    return page;
}

// ---------------------------------------------------------------------------
// badges: categories on the left, filters and the grid on the right.
// ---------------------------------------------------------------------------

CCNode* ProgressionPopup::buildBadges() {
    auto* page = CCNode::create();
    page->setContentSize({kPageW, kPageH});

    buildCategoryList(page, kSideW, kPageH);

    float const gridX = kSideW + kGridGap;
    float const headY = kPageH - 11.f;

    m_gridTitle = look::label("", "goldFont.fnt", 0.42f, look::kWhite, {0.f, 0.5f});
    if (m_gridTitle) {
        m_gridTitle->setPosition({gridX + 4.f, headY});
        page->addChild(m_gridTitle, 2);
    }
    m_gridCount = look::label("", "bigFont.fnt", 0.22f, look::kMuted, {0.f, 0.5f});
    if (m_gridCount) page->addChild(m_gridCount, 2);

    buildFilterRow(page, gridX + 150.f, kPageW, headY);

    if (auto* inset = paimon::ui::makeInset({kGridW, kGridH}, 100)) {
        inset->setPosition({gridX, 0.f});
        page->addChild(inset, 0);
    }
    m_grid = ScrollLayer::create({kGridW, kGridH});
    if (m_grid) {
        m_grid->setAnchorPoint({0.f, 0.f});
        m_grid->setPosition({gridX, 0.f});
        page->addChild(m_grid, 1);
    }
    m_gridEmpty = look::label(Localization::get().getString("progression.empty-filter"), "bigFont.fnt", 0.3f,
        look::kDim);
    if (m_gridEmpty) {
        m_gridEmpty->setPosition({gridX + kGridW / 2.f, kGridH / 2.f});
        m_gridEmpty->setVisible(false);
        page->addChild(m_gridEmpty, 3);
    }

    refreshBadgeControls();
    rebuildGrid();
    return page;
}

void ProgressionPopup::buildCategoryList(CCNode* page, float width, float height) {
    auto& loc = Localization::get();
    auto const& categories = allCategories();

    if (auto* inset = paimon::ui::makeInset({width, height}, 100)) page->addChild(inset, 0);

    int const count = static_cast<int>(categories.size()) + 1;
    float const rowH = (height - 6.f) / static_cast<float>(count);

    m_categoryPill = look::pill({width - 6.f, rowH - 1.f}, {255, 255, 255});
    if (m_categoryPill) {
        m_categoryPill->setAnchorPoint({0.5f, 0.5f});
        page->addChild(m_categoryPill, 1);
    }

    auto* menu = zeroMenu(page, 2);
    for (int i = 0; i < count; ++i) {
        int const category = i - 1;
        char const* glyph = category < 0 ? "GJ_sStarsIcon_001.png" : categories[category].glyph;
        auto const name = category < 0 ? loc.getString("progression.category.all")
                                       : categoryLabel(categories[category].id);

        int owned = 0;
        int total = 0;
        for (auto const& state : m_board.states) {
            if (category >= 0 && std::string_view(state.def->category) != categories[category].id) continue;
            ++total;
            if (state.unlocked) ++owned;
        }

        auto* row = CCNode::create();
        row->setContentSize({width - 6.f, rowH});
        if (auto* icon = look::frame(glyph)) {
            look::fit(icon, rowH - 5.f);
            icon->setPosition({9.f, rowH / 2.f});
            row->addChild(icon);
        }
        auto* text = look::label(name, "bigFont.fnt", 0.22f, 58.f, look::kMuted, {0.f, 0.5f});
        if (text) {
            text->setPosition({19.f, rowH / 2.f + 0.5f});
            row->addChild(text);
        }
        if (auto* tally = look::label(fmt::format("{}/{}", owned, total), "bigFont.fnt", 0.17f,
                owned == total ? look::kGold : look::kDim, {1.f, 0.5f})) {
            tally->setPosition({width - 10.f, rowH / 2.f});
            row->addChild(tally);
        }

        auto* btn = CCMenuItemSpriteExtra::create(row, this, menu_selector(ProgressionPopup::onCategory));
        if (!btn) continue;
        btn->setTag(category);
        btn->m_scaleMultiplier = 1.05f;
        btn->setPosition({width / 2.f, height - 3.f - rowH * (static_cast<float>(i) + 0.5f)});
        menu->addChild(btn);
        m_categoryRows.push_back(btn);
        m_categoryNames.push_back(text);
    }
}

void ProgressionPopup::buildFilterRow(CCNode* page, float left, float right, float y) {
    auto& loc = Localization::get();
    char const* const keys[] = {"progression.filter.all", "progression.filter.owned", "progression.filter.locked"};
    constexpr int count = 3;
    constexpr float gap = 3.f;
    float const w = (right - left - gap * (count - 1)) / count;
    constexpr float h = 16.f;

    auto* menu = zeroMenu(page, 3);
    for (int i = 0; i < count; ++i) {
        auto* content = CCNode::create();
        content->setContentSize({w, h});
        auto* bg = look::pill({w, h}, {40, 40, 50});
        if (bg) content->addChild(bg, 0);
        auto* text = look::label(loc.getString(keys[i]), "bigFont.fnt", 0.22f, w - 8.f, look::kMuted);
        if (text) {
            text->setPosition({w / 2.f, h / 2.f + 0.5f});
            content->addChild(text, 1);
        }
        auto* btn = CCMenuItemSpriteExtra::create(content, this, menu_selector(ProgressionPopup::onFilter));
        if (!btn) continue;
        btn->setTag(i);
        btn->setPosition({left + w / 2.f + (w + gap) * i, y});
        menu->addChild(btn);
        m_filterBgs.push_back(bg);
        m_filterLabels.push_back(text);
    }
}

void ProgressionPopup::refreshBadgeControls() {
    auto& loc = Localization::get();
    auto const& categories = allCategories();
    ccColor3B const accent = m_category >= 0 ? categories[m_category].color : look::kGold;

    for (size_t i = 0; i < m_categoryRows.size(); ++i) {
        bool const active = m_categoryRows[i]->getTag() == m_category;
        if (m_categoryNames[i]) m_categoryNames[i]->setColor(active ? look::kWhite : look::kMuted);
        if (active && m_categoryPill) {
            m_categoryPill->setColor(look::shade(accent, 0.55f));
            m_categoryPill->setPosition(m_categoryRows[i]->getPosition());
        }
    }

    int const filter = static_cast<int>(m_filter);
    for (size_t i = 0; i < m_filterBgs.size(); ++i) {
        bool const active = static_cast<int>(i) == filter;
        if (m_filterBgs[i]) m_filterBgs[i]->setColor(active ? look::shade(accent, 0.7f) : ccColor3B{40, 40, 50});
        if (m_filterLabels[i]) m_filterLabels[i]->setColor(active ? look::kWhite : look::kMuted);
    }

    if (m_gridTitle) {
        m_gridTitle->setString((m_category >= 0 ? categoryLabel(categories[m_category].id)
                                                : loc.getString("progression.category.all")).c_str());
        m_gridTitle->setColor(accent);
        m_gridTitle->setScale(0.42f);
        float const maxW = 96.f;
        float const width = m_gridTitle->getScaledContentSize().width;
        if (width > maxW) m_gridTitle->setScale(0.42f * maxW / width);
    }
}

void ProgressionPopup::onCategory(CCObject* sender) {
    int const index = sender ? sender->getTag() : -1;
    if (index == m_category) return;
    m_category = index;
    refreshBadgeControls();
    rebuildGrid();
}

void ProgressionPopup::onFilter(CCObject* sender) {
    auto const filter = static_cast<Filter>(std::clamp(sender ? sender->getTag() : 0, 0, 2));
    if (filter == m_filter) return;
    m_filter = filter;
    refreshBadgeControls();
    rebuildGrid();
}

void ProgressionPopup::rebuildGrid() {
    if (!m_grid || !m_grid->m_contentLayer) return;

    std::vector<BadgeState const*> shown;
    char const* categoryId = m_category >= 0 ? allCategories()[m_category].id : nullptr;
    for (auto const& state : m_board.states) {
        if (categoryId && std::string_view(state.def->category) != categoryId) continue;
        if (m_filter == Filter::Owned && !state.unlocked) continue;
        if (m_filter == Filter::Locked && state.unlocked) continue;
        shown.push_back(&state);
    }
    // locked view is a to-do list: nearest goals first.
    if (m_filter == Filter::Locked) {
        std::stable_sort(shown.begin(), shown.end(), [](BadgeState const* a, BadgeState const* b) {
            return a->progress > b->progress;
        });
    }

    int owned = 0;
    for (auto const* state : shown) owned += state->unlocked ? 1 : 0;
    if (m_gridCount && m_gridTitle) {
        m_gridCount->setString(fmt::format("{}/{}", owned, shown.size()).c_str());
        m_gridCount->setPosition({m_gridTitle->getPositionX() + m_gridTitle->getScaledContentSize().width + 5.f,
                                  m_gridTitle->getPositionY() - 1.f});
    }
    if (m_gridEmpty) m_gridEmpty->setVisible(shown.empty());

    auto* layer = m_grid->m_contentLayer;
    layer->removeAllChildren();

    int const rows = (static_cast<int>(shown.size()) + kGridColumns - 1) / kGridColumns;
    float const contentH = std::max(kGridH, rows * kRowH + 6.f);
    layer->setContentSize({kGridW, contentH});

    float const cellW = kGridW / kGridColumns;
    // one menu per row: the scroll layer hides rows off screen, which skips their draw and touches.
    for (int r = 0; r < rows; ++r) {
        auto* rowMenu = CCMenu::create();
        rowMenu->ignoreAnchorPointForPosition(false);
        rowMenu->setAnchorPoint({0.f, 0.f});
        rowMenu->setContentSize({kGridW, kRowH});
        rowMenu->setPosition({0.f, contentH - 3.f - kRowH * static_cast<float>(r + 1)});
        layer->addChild(rowMenu);

        for (int c = 0; c < kGridColumns; ++c) {
            size_t const i = static_cast<size_t>(r * kGridColumns + c);
            if (i >= shown.size()) break;
            auto* btn = badgeButton(*shown[i], kTileSize, TileGoal | TileProgress, this,
                menu_selector(ProgressionPopup::onBadge));
            if (!btn) continue;
            btn->setPosition({cellW * (static_cast<float>(c) + 0.5f), kRowH / 2.f + 3.f});
            rowMenu->addChild(btn);
            if (r < kIntroRows) {
                if (auto* tile = typeinfo_cast<BadgeTileNode*>(btn->getNormalImage())) {
                    tile->playIntro(0.018f * static_cast<float>(i));
                }
            }
        }
    }
    m_grid->scrollToTop();
}

void ProgressionPopup::onBadge(CCObject* sender) {
    if (!sender) return;
    auto const& all = allBadges();
    int const index = sender->getTag();
    if (index < 0 || index >= static_cast<int>(all.size())) return;
    if (auto* popup = BadgeDetailPopup::create(all[index], m_ctx, m_board)) popup->show();
}

} // namespace paimon::progression
