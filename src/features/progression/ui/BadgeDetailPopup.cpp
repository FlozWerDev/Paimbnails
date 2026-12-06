#include "BadgeDetailPopup.hpp"
#include "BadgeTileNode.hpp"
#include "ProgressBarNode.hpp"
#include "ProgressionUI.hpp"
#include "../data/ProgressionStats.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <algorithm>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::progression {

namespace {

constexpr float kW = 340.f;
constexpr float kH = 266.f;
constexpr size_t kMaxLadder = 8;

} // namespace

BadgeDetailPopup* BadgeDetailPopup::create(BadgeDef const& badge, BadgeContext const& ctx, BadgeBoard const& board) {
    auto ret = new BadgeDetailPopup();
    if (ret && ret->init(badge, ctx, board)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool BadgeDetailPopup::init(BadgeDef const& badge, BadgeContext const& ctx, BadgeBoard const& board) {
    if (!PaimonPopup::init(kW, kH)) return false;

    m_badge = &badge;
    m_ctx = ctx;
    m_board = board;

    auto& loc = Localization::get();
    auto const& state = m_board.of(badge);
    bool const unlocked = state.unlocked;
    auto const rarity = rarityColor(badge.rarity);
    auto const family = categoryColor(badge.category);

    this->addCorners(SideArtStyle::PopupGold, 0.62f);
    this->setTitle(badge.name, "goldFont.fnt", 0.66f, 18.f);
    if (m_title) m_title->setColor(unlocked ? rarity : look::kMuted);

    if (auto* div = paimon::ui::makeDivider(kW - 60.f, rarity, 110)) {
        div->setPosition({kW / 2.f, kH - 36.f});
        m_mainLayer->addChild(div, 1);
    }

    // hero tile with light behind it once earned.
    CCPoint const tileAt{70.f, kH - 88.f};
    if (unlocked) {
        if (auto* beams = look::rays(rarity, 128.f, badge.rarity >= BadgeRarity::Epic ? 0.55f : 0.35f, 18.f)) {
            beams->setPosition(tileAt);
            m_mainLayer->addChild(beams, 1);
        }
    }
    if (auto* tile = BadgeTileNode::create(state, 74.f, TileGoal | TileAnimated)) {
        tile->setPosition(tileAt);
        if (unlocked) tile->playUnlock(); else tile->playIntro(0.05f);
        m_mainLayer->addChild(tile, 2);
    }

    constexpr float colX = 128.f;
    constexpr float colW = kW - colX - 18.f;

    if (auto* rarityChip = look::chip(rarityLabel(badge.rarity), 15.f, look::shade(rarity, 0.6f),
            look::mix(rarity, look::kWhite, 0.6f))) {
        rarityChip->setAnchorPoint({0.f, 0.5f});
        rarityChip->setPosition({colX, kH - 56.f});
        m_mainLayer->addChild(rarityChip, 2);

        if (auto* category = look::label(categoryLabel(badge.category), "bigFont.fnt", 0.24f,
                colW - rarityChip->getContentSize().width - 8.f, family, {0.f, 0.5f})) {
            category->setPosition({colX + rarityChip->getContentSize().width + 7.f, kH - 56.f});
            m_mainLayer->addChild(category, 2);
        }
    }

    if (auto* requirement = look::label(badgeRequirement(badge), "bigFont.fnt", 0.32f, colW, look::kWhite, {0.f, 0.5f})) {
        requirement->setPosition({colX, kH - 80.f});
        m_mainLayer->addChild(requirement, 2);
    }

    float statusX = colX;
    if (auto* icon = look::frame(unlocked ? "GJ_completesIcon_001.png" : "GJ_lock_001.png")) {
        look::fit(icon, 13.f);
        icon->setPosition({colX + 6.5f, kH - 102.f});
        m_mainLayer->addChild(icon, 2);
        statusX += 18.f;
    }
    if (auto* status = look::label(loc.getString(unlocked ? "progression.badge.unlocked" : "progression.badge.locked"),
            "goldFont.fnt", 0.40f, unlocked ? look::kWhite : look::kMuted, {0.f, 0.5f})) {
        status->setPosition({statusX, kH - 101.f});
        m_mainLayer->addChild(status, 2);
    }

    // progress across the full width.
    if (auto* bar = ProgressBarNode::create(kW - 40.f, 16.f)) {
        bar->setFillColor(unlocked ? rarity : look::mix(rarity, look::kLockedRim, 0.35f));
        bar->animateTo(state.progress, 0.12f, 0.45f);
        bar->setText(badgeProgressText(badge, ctx));
        bar->setPosition({kW / 2.f, kH - 136.f});
        m_mainLayer->addChild(bar, 2);
    }
    auto const remaining = unlocked
        ? std::string("100%")
        : fmt::format("{}  -  {}%", badgeRemainingText(badge, ctx), static_cast<int>(state.progress * 100.f));
    if (auto* left = look::label(remaining, "bigFont.fnt", 0.22f, kW - 40.f, unlocked ? look::kGold : look::kMuted)) {
        left->setPosition({kW / 2.f, kH - 154.f});
        m_mainLayer->addChild(left, 2);
    }

    buildLadder(badge, 44.f);

    auto* menu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(menu, 3);
    if (auto* ok = paimon::ui::makeButton("OK", [this]() { this->onClose(nullptr); },
            paimon::ui::Btn::Green, 70.f, 0.7f, "goldFont.fnt")) {
        ok->setPosition({kW / 2.f, 22.f});
        menu->addChild(ok);
    }

    paimon::markDynamicPopup(this);
    return true;
}

// every step of the same metric, this badge highlighted; tap one to jump to it.
void BadgeDetailPopup::buildLadder(BadgeDef const& badge, float y) {
    auto& loc = Localization::get();
    m_chain = badgeChain(badge);
    if (m_chain.size() <= 1) return;

    // long ladders: keep a window around the current step.
    auto const at = std::find(m_chain.begin(), m_chain.end(), &badge) - m_chain.begin();
    if (m_chain.size() > kMaxLadder) {
        auto first = std::clamp<std::ptrdiff_t>(at - static_cast<std::ptrdiff_t>(kMaxLadder / 2), 0,
            static_cast<std::ptrdiff_t>(m_chain.size() - kMaxLadder));
        m_chain = std::vector<BadgeDef const*>(m_chain.begin() + first, m_chain.begin() + first + kMaxLadder);
    }

    constexpr float boxH = 62.f;
    if (auto* box = look::card({kW - 28.f, boxH}, nullptr)) {
        box->setPosition({14.f, y});
        m_mainLayer->addChild(box, 1);
    }
    if (auto* title = look::label(loc.getString("progression.badge.ladder"), "goldFont.fnt", 0.34f, look::kWhite,
            {0.f, 0.5f})) {
        title->setPosition({22.f, y + boxH - 10.f});
        m_mainLayer->addChild(title, 2);
    }

    auto* menu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(menu, 3);

    float const span = kW - 28.f - 16.f;
    float const step = span / static_cast<float>(m_chain.size());
    float const rowY = y + 24.f;

    for (size_t i = 0; i < m_chain.size(); ++i) {
        auto const* def = m_chain[i];
        bool const current = def == &badge;
        float const x = 14.f + 8.f + step * (static_cast<float>(i) + 0.5f);

        // connector to the next step, gold once that step is earned.
        if (i + 1 < m_chain.size()) {
            bool const done = m_board.of(*m_chain[i + 1]).unlocked;
            if (auto* link = look::pill({step - 26.f, 3.f}, done ? look::kGold : ccColor3B{20, 20, 26}, done ? 230 : 180)) {
                link->setAnchorPoint({0.f, 0.5f});
                link->setPosition({x + 13.f, rowY});
                m_mainLayer->addChild(link, 2);
            }
        }

        auto* tile = BadgeTileNode::create(m_board.of(*def), current ? 30.f : 24.f, TileNone);
        if (!tile) continue;
        auto* btn = CCMenuItemSpriteExtra::create(tile, this, menu_selector(BadgeDetailPopup::onStep));
        if (!btn) continue;
        btn->setTag(static_cast<int>(i));
        btn->setPosition({x, rowY});
        menu->addChild(btn);

        if (current) {
            if (auto* halo = look::glow(rarityColor(def->rarity), 22.f, 0.5f)) {
                halo->setPosition({x, rowY});
                m_mainLayer->addChild(halo, 2);
            }
        }
        if (auto* goal = look::label(badgeShortGoal(*def), "bigFont.fnt", 0.18f, step - 4.f,
                current ? look::kWhite : look::kDim)) {
            goal->setPosition({x, rowY - 19.f});
            m_mainLayer->addChild(goal, 3);
        }
    }
}

void BadgeDetailPopup::onStep(CCObject* sender) {
    if (!sender) return;
    int const index = sender->getTag();
    if (index < 0 || index >= static_cast<int>(m_chain.size())) return;
    auto const* target = m_chain[index];
    if (target == m_badge) return;

    // swap in place: open the next popup, then close this one.
    if (auto* next = BadgeDetailPopup::create(*target, m_ctx, m_board)) {
        next->show();
        this->onClose(nullptr);
    }
}

} // namespace paimon::progression
