// shades simpleplayer preview dolls, skipping in-game ones, after zilko's
// "icon gradients" (independent implementation; idea credit zilko144, unlicensed).

#include "GradientSimplePlayer.hpp"
#include "../GradientCache.hpp"
#include "../GradientUtils.hpp"
#include "GradientBaseGameLayer.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

using namespace geode::prelude;
using namespace paimon::icon_gradients;

void GradientSimplePlayer::updatePlayerFrame(int p0, IconType type) {
    SimplePlayer::updatePlayerFrame(p0, type);
    if (paimon::isRuntimeShuttingDown()) return;

    m_fields->m_type = type;

    // stash the doll for the dual-exit effect while in-game.
    if (GJBaseGameLayer* bgl = GJBaseGameLayer::get()) {
        auto f = static_cast<GradientBaseGameLayer*>(bgl)->m_fields.self();
        if (f->isExitingDual) f->dualSimplePlayer = this;
        return;
    }

    if (!moduleEnabled() || !paimon::modules::isEnabled("paimbnails.paimonicons.global")) return;

    Loader::get()->queueInMainThread([self = Ref(this)] {
        if (paimon::isRuntimeShuttingDown() || !self || !self->isRunning()) return;
        if (!self->getParent() || !typeinfo_cast<GJItemIcon*>(self->getParent())) return;
        if (CCSprite* spr = paimon::safeGetChildByType<CCSprite>(self.data(), 0)) {
            if (spr->getOpacity() <= 120) return;
        }

        bool p2 = false;
        if (sdiEnabled() && sdiSaved<bool>("2pselected", false)) {
            int hops = 0;
            for (CCNode* p = self->getParent(); p && hops < 32; p = p->getParent(), ++hops) {
                if (typeinfo_cast<GJGarageLayer*>(p)) {
                    p2 = true;
                    break;
                }
            }
            if (!p2) {
                auto* director = CCDirector::get();
                auto* scene = (director && !director->getNextScene()) ? director->getRunningScene() : nullptr;
                if (scene && !typeinfo_cast<CCTransitionScene*>(scene)) {
                    p2 = paimon::safeGetChildByType<GJGarageLayer>(scene, 0) != nullptr;
                }
            }
        }

        GradientUtils::paintMenuIcon(self, p2, 66);
    });
}
