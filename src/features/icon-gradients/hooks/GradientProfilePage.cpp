// shades each own-profile slot by index and refreshes on the 1p/2p toggle.
// independent implementation inspired by zilko's "icon gradients".

#include "GradientProfilePage.hpp"
#include "../GradientCache.hpp"
#include "../GradientUtils.hpp"
#include "../../global-icon/GlobalIconGradients.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

using namespace geode::prelude;
using namespace paimon::icon_gradients;

// GD 2.2091 displays ship and jetpack in separate slots.
static IconType slotKind(int slot) {
    return static_cast<IconType>(slot);
}

void GradientProfilePage::onSwap(CCObject* sender) {
    if (m_fields->m_originalCallback) {
        (this->*m_fields->m_originalCallback)(sender);
    }

    m_fields->m_isSecondPlayer = !m_fields->m_isSecondPlayer;

    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (!self || !self->getParent()) return;
        self->updateGradient();
    });
}

void GradientProfilePage::updateGradient() {
    if (!moduleEnabled()) return;
    // other players: the gradients they linked to their global icon, if any.
    if (!m_ownProfile) {
        paimon::globalicon::renderProfileGradients(this);
        return;
    }

    if (!m_mainLayer) return;
    CCNode* menu = m_mainLayer->getChildByID("player-menu");
    if (!menu) return;

    bool p2 = m_fields->m_isSecondPlayer;

    int slot = 0;
    paimon::forEachChild(menu, [&](CCNode* entry) -> bool {
        if (slot > static_cast<int>(IconType::Jetpack)) return false;
        if (SimplePlayer* doll = paimon::safeGetChildByType<SimplePlayer>(entry, 0))
            GradientUtils::applyGradient(doll, GradientUtils::getGradient(slotKind(slot), p2), false, p2, 99);
        slot++;
        return true;
    });
}

void GradientProfilePage::getUserInfoFinished(GJUserScore* p0) {
    ProfilePage::getUserInfoFinished(p0);

    updateGradient();

    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (!sdiEnabled() || !self || !self->getParent() || !self->m_mainLayer) return;
        CCNode* node = self->m_mainLayer->getChildByIDRecursive("2p-toggler"_spr);
        auto* toggle = typeinfo_cast<CCMenuItemToggler*>(node);
        if (!toggle) return;
        if (toggle->m_pfnSelector != menu_selector(GradientProfilePage::onSwap)) {
            self->m_fields->m_originalCallback = toggle->m_pfnSelector;
            toggle->m_pfnSelector = menu_selector(GradientProfilePage::onSwap);
        }
    });
}

