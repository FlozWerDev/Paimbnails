// shades each color-page doll by slot index (ship doubles as jetpack), after
// zilko's "icon gradients" (independent implementation; idea credit zilko144, unlicensed).

#include "GradientCharacterColorPage.hpp"
#include "GradientGarageLayer.hpp"
#include "../GradientCache.hpp"
#include "../GradientUtils.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

using namespace geode::prelude;
using namespace paimon::icon_gradients;

namespace {
GradientGarageLayer* findGarageLayer(CCNode* parent) {
    if (auto* garage = typeinfo_cast<GJGarageLayer*>(parent)) {
        return static_cast<GradientGarageLayer*>(garage);
    }
    if (parent) {
        if (auto* garage = parent->getChildByType<GJGarageLayer>(0)) {
            return static_cast<GradientGarageLayer*>(garage);
        }
    }
    if (auto* scene = CCScene::get()) {
        if (auto* garage = scene->getChildByType<GJGarageLayer>(0)) {
            return static_cast<GradientGarageLayer*>(garage);
        }
    }
    return nullptr;
}
} // namespace

void GradientCharacterColorPage::updateGradient() {
    if (!moduleEnabled()) return;

    bool p2 = sdiSaved<bool>("2pselected", false);

    Loader::get()->queueInMainThread([self = Ref(this), p2] {
        if (paimon::isRuntimeShuttingDown() || !self || !self->isRunning() || !self->getParent()) return;
        size_t i = 0;
        paimon::forEachArrayObject<SimplePlayer>(self->m_playerObjects, [&](SimplePlayer* doll) {
            // slot 1 is the ship doll, or the jetpack one when toggled.
            IconType kind = (i == 1 && !self->m_fields->m_isShip)
                ? IconType::Jetpack
                : static_cast<IconType>(i);
            GradientUtils::applyGradient(doll, GradientUtils::getGradient(kind, p2), false, p2, 372);
            ++i;
        });
    });
}

bool GradientCharacterColorPage::init() {
    if (!CharacterColorPage::init()) return false;

    updateGradient();

    return true;
}

void GradientCharacterColorPage::toggleShip(CCObject* p0) {
    CharacterColorPage::toggleShip(p0);

    m_fields->m_isShip = !m_fields->m_isShip;

    updateGradient();
}

void GradientCharacterColorPage::onPlayerColor(CCObject* sender) {
    CharacterColorPage::onPlayerColor(sender);

    updateGradient();
}

void GradientCharacterColorPage::onClose(CCObject* sender) {
    Ref<GJGarageLayer> garageRef = findGarageLayer(getParent());

    CharacterColorPage::onClose(sender);

    if (garageRef && garageRef->getParent()) {
        static_cast<GradientGarageLayer*>(garageRef.data())->updateGradient();
    }
}

void GradientCharacterColorPage::keyBackClicked() {
    Ref<GJGarageLayer> garageRef = findGarageLayer(getParent());

    CharacterColorPage::keyBackClicked();

    if (garageRef && garageRef->getParent()) {
        static_cast<GradientGarageLayer*>(garageRef.data())->updateGradient();
    }
}
