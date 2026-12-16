// own-comment icon shading, after zilko's "icon gradients" (independent implementation, own expression).

#include <Geode/Geode.hpp>
#include <Geode/modify/CommentCell.hpp>

#include "../GradientCache.hpp"
#include "../GradientUtils.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

using namespace geode::prelude;
using namespace paimon::icon_gradients;

class $modify(GradientCommentCell, CommentCell) {
    void loadFromComment(GJComment* comment) {
        CommentCell::loadFromComment(comment);

        if (paimon::isRuntimeShuttingDown() || !moduleEnabled() || m_accountComment || !comment ||
            comment->m_commentDeleted || !m_mainLayer) return;
        auto* am = GJAccountManager::get();
        if (!am || comment->m_accountID != am->m_accountID) return;

        CCNode* menu = m_mainLayer->getChildByID("main-menu");
        CCNode* userMenu = menu ? menu->getChildByID("user-menu") : nullptr;
        auto* icon = userMenu
            ? typeinfo_cast<SimplePlayer*>(userMenu->getChildByID("player-icon"))
            : nullptr;
        if (icon) GradientUtils::paintMenuIcon(icon, false, 2);
    }
};
