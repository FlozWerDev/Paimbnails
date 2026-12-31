// shades the garage, 2p and page dolls (cleared while the module is off), after
// zilko's "icon gradients" (independent implementation; idea credit zilko144, unlicensed).

#include "GradientGarageLayer.hpp"
#include "../GradientCache.hpp"
#include "../GradientUtils.hpp"
#include "../ui/GradientLayer.hpp"
#include "../../garage-hub/GarageButtonHub.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include <utility>

using namespace geode::prelude;
using namespace paimon::icon_gradients;

namespace {

// one gradient channel: which config slot it lives in and which color
// kind its emptiness is tested against.
struct GradientLane {
    GradientConfig Gradient::* config;
    ColorType color;
};

constexpr GradientLane kGradientLanes[] = {
    {&Gradient::main, ColorType::Main},
    {&Gradient::secondary, ColorType::Secondary},
    {&Gradient::glow, ColorType::Glow},
    {&Gradient::white, ColorType::White},
    {&Gradient::line, ColorType::Line},
};

void clearDoll(SimplePlayer* doll) {
    GradientUtils::applyGradient(doll, Gradient{}, false, false, 0);
}

void paintEach(std::vector<SimplePlayer*> const& dolls, Gradient const& gradient, bool second, int tag) {
    for (SimplePlayer* doll : dolls)
        GradientUtils::applyGradient(doll, gradient, false, second, tag);
}

// dolls hidden inside a preview (opacity-gated) must not be painted.
bool dollShown(SimplePlayer* doll) {
    if (!doll) return false;
    CCSprite* spr = paimon::safeGetChildByType<CCSprite>(doll, 0);
    return spr && spr->getOpacity() > 120;
}

bool pageSlotDisabled(bool second) {
    return second && GradientCache::is2PDisabled();
}

SimplePlayer* livePlayerObject(GJGarageLayer* garage) {
    if (!garage) return nullptr;
    if (garage->m_playerObject && paimon::isDirectChildOf(garage, garage->m_playerObject)) {
        return garage->m_playerObject;
    }
    return typeinfo_cast<SimplePlayer*>(garage->getChildByID("player-icon"));
}

} // namespace

void GradientGarageLayer::onGradient(CCObject*) {
    GradientLayer::create()->show();
}

void GradientGarageLayer::onSwap(CCObject* sender) {
    auto callback = m_fields->m_originalCallback;
    if (!callback) return;

    (this->*callback)(sender);

    updateGradient();
}

std::vector<SimplePlayer*> GradientGarageLayer::getPageIcons() {
    std::vector<SimplePlayer*> dolls;

    if (!paimon::modules::isEnabled("paimbnails.paimonicons.global")) return dolls;

    if (!m_iconSelection || !m_iconSelection->m_pages || !m_iconSelection->m_pages->data ||
        !m_iconSelection->m_pages->data->arr || m_iconSelection->m_pages->data->num == 0) {
        return dolls;
    }

    CCNode* page = static_cast<CCNode*>(m_iconSelection->m_pages->firstObject());
    CCMenu* menu = paimon::safeGetChildByType<CCMenu>(page, 0);
    if (!menu || !paimon::hasValidChildren(menu)) return dolls;

    paimon::forEachChild(menu, [&](CCNode* node) {
        GJItemIcon* item = paimon::safeGetChildByType<GJItemIcon>(node, 0);
        SimplePlayer* doll = paimon::safeGetChildByType<SimplePlayer>(item, 0);
        if (doll) dolls.push_back(doll);
    });

    return dolls;
}

IconType GradientGarageLayer::getType() {
    SimplePlayer* pageIcon = m_fields->m_pageIcon;
    return pageIcon ? GradientUtils::getIconType(pageIcon) : IconType::Cube;
}

void GradientGarageLayer::updatePageIcons() {
    bool p2 = sdiSaved<bool>("2pselected", false);
    if (pageSlotDisabled(p2)) return;

    auto dolls = getPageIcons();
    IconType kind = dolls.empty() ? IconType::Cube : GradientUtils::getIconType(dolls.front());
    paintEach(dolls, GradientUtils::getGradient(kind, p2), p2, 66);
}

void GradientGarageLayer::updateGradient() {
    auto f = m_fields.self();

    if (!moduleEnabled()) {
        auto* mainPlayer = livePlayerObject(this);
        if (!mainPlayer || f->m_isDisabled) return;

        f->m_isDisabled = true;

        clearDoll(mainPlayer);

        if (sdiEnabled()) {
            if (SimplePlayer* doll = typeinfo_cast<SimplePlayer*>(getChildByID("player2-icon"_spr)))
                clearDoll(doll);
        }

        paintEach(getPageIcons(), Gradient{}, false, 0);

        return;
    }

    if (f->m_isP2Separate != GradientCache::is2PSeparate()) {
        f->m_isP2Separate = GradientCache::is2PSeparate();

        updatePageIcons();
    }

    bool noP2 = GradientCache::is2PDisabled();

    if (noP2) {
        f->m_isP2Disabled = true;

        if (sdiEnabled()) {
            if (SimplePlayer* doll = typeinfo_cast<SimplePlayer*>(getChildByID("player2-icon"_spr)))
                clearDoll(doll);

            if (sdiSaved<bool>("2pselected", false))
                paintEach(getPageIcons(), Gradient{}, false, 0);
        }
    } else if (f->m_isP2Disabled) {
        f->m_isP2Disabled = false;

        if (sdiEnabled() && sdiSaved<bool>("2pselected", false)) {
            auto dolls = getPageIcons();
            IconType kind = dolls.empty() ? IconType::Cube : GradientUtils::getIconType(dolls.front());
            paintEach(dolls, GradientUtils::getGradient(kind, true), true, 66);
        }
    }

    // one-shot re-enable: the module just came back on, repaint the page.
    if (std::exchange(f->m_isDisabled, false))
        updatePageIcons();

    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (paimon::isRuntimeShuttingDown() || !self || !self->isRunning() || !self->getParent()) return;
        auto* mainPlayer = livePlayerObject(self.data());
        if (!mainPlayer) return;

        bool p2 = sdiSaved<bool>("2pselected", false);

        GradientUtils::paintMenuIcon(mainPlayer, false, 201);

        if (sdiEnabled() && !GradientCache::is2PDisabled()) {
            if (SimplePlayer* doll = typeinfo_cast<SimplePlayer*>(self->getChildByID("player2-icon"_spr)))
                GradientUtils::paintMenuIcon(doll, true, 202);
        }

        if (pageSlotDisabled(p2) || !paimon::modules::isEnabled("paimbnails.paimonicons.global")) return;

        SimplePlayer* pageIcon = self->m_fields->m_pageIcon;
        if (!pageIcon || !pageIcon->isRunning() || !pageIcon->getParent()) return;

        Gradient current = GradientUtils::getGradient(GradientUtils::getIconType(pageIcon), p2);

        bool emptyNow = false;
        for (auto& lane : kGradientLanes)
            emptyNow = emptyNow || (current.*lane.config).isEmpty(lane.color, p2);

        if (self->m_fields->m_wasEmptied || emptyNow) {
            self->m_fields->m_wasEmptied = emptyNow;

            for (SimplePlayer* doll : self->getPageIcons()) {
                if (dollShown(doll))
                    GradientUtils::applyGradient(doll, current, false, p2, 66);
            }
        }

        if (dollShown(pageIcon))
            GradientUtils::paintMenuIcon(pageIcon, p2, 66);
    });
}

bool GradientGarageLayer::init() {
    if (!GJGarageLayer::init()) return false;

    m_fields->m_isP2Separate = GradientCache::is2PSeparate();

    updateGradient();

    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (paimon::isRuntimeShuttingDown() || !self || !self->isRunning() || !self->getParent()) return;
        CircleButtonSprite* spr = nullptr;
        if (CCSprite* glyph = paimon::SpriteHelper::safeCreate("paim_garage_gradients.png"_spr)) {
            spr = CircleButtonSprite::create(glyph, CircleBaseColor::Gray, CircleBaseSize::Medium);
        }
        if (!spr) {
            spr = CircleButtonSprite::createWithSpriteFrameName(
                "GJ_paintBtn_001.png", 0.87f, CircleBaseColor::Gray, CircleBaseSize::Small
            );
            spr->getTopNode()->setRotation(8);
        }

        CCMenuItemSpriteExtra* btn = CCMenuItemSpriteExtra::create(spr, self, menu_selector(GradientGarageLayer::onGradient));
        btn->setID("gradient-button"_spr);

        paimon::garage_hub::addButton(
            self, btn, Localization::get().getString("garage-hub.gradients"), 30);

        if (!sdiEnabled()) return;

        // the 2p swap button lives in the hub rail, hung during the
        // separate-dual init, i.e. before this deferred pass.
        CCNode* menu = paimon::garage_hub::rail(self);
        auto swap = menu ? static_cast<CCMenuItemSpriteExtra*>(menu->getChildByID("swap-2p-button"_spr)) : nullptr;
        if (!swap) return;

        self->m_fields->m_originalCallback = swap->m_pfnSelector;
        swap->m_pfnSelector = menu_selector(GradientGarageLayer::onSwap);
    });

    return true;
}

void GradientGarageLayer::onSelect(CCObject* sender) {
    GJGarageLayer::onSelect(sender);
    updateGradient();
}

void GradientGarageLayer::setupPage(int p0, IconType p1) {
    GJGarageLayer::setupPage(p0, p1);

    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (paimon::isRuntimeShuttingDown() || !self || !self->isRunning() || !self->getParent()) return;
        if (!self->m_iconSelection || !self->m_iconSelection->m_pages ||
            !self->m_iconSelection->m_pages->data || !self->m_iconSelection->m_pages->data->arr ||
            self->m_iconSelection->m_pages->data->num == 0) {
            self->updateGradient();
            return;
        }
        CCNode* page = static_cast<CCNode*>(self->m_iconSelection->m_pages->firstObject());
        CCMenu* menu = paimon::safeGetChildByType<CCMenu>(page, 0);

        if (menu && paimon::hasValidChildren(menu)) {
            paimon::forEachChild(menu, [&](CCNode* node) -> bool {
                GJItemIcon* item = paimon::safeGetChildByType<GJItemIcon>(node, 0);
                SimplePlayer* doll = paimon::safeGetChildByType<SimplePlayer>(item, 0);
                if (!doll) return true;
                self->m_fields->m_pageIcon = doll;
                return false;
            });
        }

        self->updateGradient();
    });
}
