// comment tools: estimated dates on cells, jump-to-page, usable green profiles.

#include "../InfoModule.hpp"
#include "../services/CommentDates.hpp"
#include "../services/IdBadge.hpp"
#include "../services/InfoStore.hpp"
#include "../ui/JumpToPagePopup.hpp"
#include "../ui/UnregisteredProfilePopup.hpp"
#include "../../../framework/HookConventions.hpp"
#include "../../../hooks/LevelCommentCell.hpp"
#include "../../../utils/PaimonButtonHighlighter.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/GJComment.hpp>
#include <Geode/modify/CommentCell.hpp>
#include <Geode/modify/InfoLayer.hpp>
#include <algorithm>

using namespace geode::prelude;

namespace {

char const* const kDateBadgeID = "info-suite-comment-date"_spr;

bool commentToolsEnabled() {
    return paimon::info::moduleEnabled("info-mod-comment-tools");
}

bool unregProfilesEnabled() {
    return paimon::info::moduleEnabled("info-mod-unreg-profiles");
}

} // namespace

class $modify(PaimonInfoSuiteCommentTools, CommentCell) {
    static void onModify(auto& self) {
        paimon::hooks::veryLatePost(self, "CommentCell::loadFromComment");
    }

    void loadFromComment(GJComment* comment) {
        CommentCell::loadFromComment(comment);
        if (!comment || comment->m_commentDeleted) {
            if (auto* stale = this->getChildByID(kDateBadgeID)) {
                stale->removeFromParent();
            }
            return;
        }
        if (unregProfilesEnabled() && comment->m_accountID <= 0 && comment->m_userID > 0) {
            routeUnregisteredProfile(this);
        }

        // remembering the name is what later lets a blank green name be filled
        // in, so it runs for that module rather than for comment tools.
        if (paimon::info::moduleEnabled("info-mod-green-users")) {
            std::string name(comment->m_userName);
            if (!name.empty() && name != "-") {
                paimon::info::InfoStore::get().rememberUsername(comment->m_userID, name);
            }
        }

        if (!commentToolsEnabled()) {
            if (auto* stale = this->getChildByID(kDateBadgeID)) {
                stale->removeFromParent();
                if (!paimon::levelcomments::isProfileComment(this)) {
                    paimon::levelcomments::applyLayout(this);
                }
            }
            return;
        }

        paimon::info::noteComment(comment->m_commentID, std::string(comment->m_uploadDate));

        auto date = paimon::info::estimateCommentDate(comment->m_commentID);
        if (date.empty()) return;

        auto* badge = paimon::info::attachIdBadge(this, kDateBadgeID, fmt::format("~ {}", date), 0.34f,
            {1.f, 1.f}, {this->getContentSize().width - 5.f,
                         this->getContentSize().height - 4.f});
        if (badge && !m_accountComment) {
            paimon::info::applyAdaptiveIdBadgeContrast(badge);
        }
        if (!paimon::levelcomments::isProfileComment(this)) {
            paimon::levelcomments::applyLayout(this);
        }
    }

    // tapping a green player's name does nothing in vanilla, since there is no
    // account to open. show what we can instead of a dead button.
    void routeUnregisteredProfile(CCNode* node) {
        if (!node) return;
        if (auto* button = typeinfo_cast<CCMenuItemSprite*>(node)) {
            auto* label = typeinfo_cast<CCLabelBMFont*>(paimon::safeNormalImage(button));
            char const* str = label ? label->getString() : nullptr;
            if (str && m_comment && std::string_view(str) == m_comment->m_userName) {
                button->setTarget(this, menu_selector(PaimonInfoSuiteCommentTools::onUnregisteredProfile));
            }
        }
        if (!paimon::hasValidChildren(node)) return;
        for (auto* child : node->getChildrenExt<CCNode*>()) routeUnregisteredProfile(child);
    }

    void onUnregisteredProfile(CCObject*) {
        if (unregProfilesEnabled() && m_comment && m_comment->m_accountID <= 0
            && m_comment->m_userID > 0) {
            auto popup = paimon::info::UnregisteredProfilePopup::create(
                m_comment->m_userID, std::string(m_comment->m_userName));
            if (popup) {
                popup->show();
                return;
            }
        }
    }
};

// jump to page for the comment list on the level / profile info screen.
class $modify(PaimonInfoSuiteCommentPages, InfoLayer) {
    static void onModify(auto& self) {
        paimon::hooks::veryLatePost(self, "InfoLayer::init");
    }

    struct Fields {
        int m_perPage = 0;
    };

    bool init(GJGameLevel* level, GJUserScore* score, GJLevelList* list, GJEditorSoundConfig* soundConfig) {
        if (!InfoLayer::init(level, score, list, soundConfig)) return false;
        addJumpButton();
        return true;
    }

    void loadPage(int page, bool noSetup) {
        InfoLayer::loadPage(page, noSetup);
        // the page size is only knowable once a page has been laid out.
        int perPage = std::max(0, m_pageEndIdx);
        if (perPage > m_fields->m_perPage) m_fields->m_perPage = perPage;
    }

    void addJumpButton() {
        if (!commentToolsEnabled() || !m_pageLabel) return;
        if (this->getChildByID("info-suite-comment-jump"_spr)) return;

        CCSprite* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_longBtn02_001.png");
        if (!icon) icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_plusBtn_001.png");
        if (!icon) return;
        icon->setScale(0.5f);

        auto btn = CCMenuItemSpriteExtra::create(
            icon, this, menu_selector(PaimonInfoSuiteCommentPages::onJumpToCommentPage));
        if (!btn) return;
        PaimonButtonHighlighter::registerButton(btn);

        auto menu = CCMenu::create();
        menu->setID("info-suite-comment-jump"_spr);
        // right beside the page counter, wherever the layer put it.
        menu->setPosition({m_pageLabel->getPositionX() + 46.f, m_pageLabel->getPositionY()});
        menu->addChild(btn);

        if (auto* parent = m_pageLabel->getParent()) parent->addChild(menu, 20);
        else this->addChild(menu, 20);
    }

    void onJumpToCommentPage(CCObject*) {
        int perPage = m_fields->m_perPage > 0
            ? m_fields->m_perPage
            : (m_pageEndIdx > 0 ? m_pageEndIdx : std::max(1, m_itemCount));

        int pageCount = m_itemCount > 0 ? (m_itemCount + perPage - 1) / perPage : 0;

        auto self = WeakRef<InfoLayer>(this);
        auto popup = paimon::info::JumpToPagePopup::create(m_page + 1, pageCount,
            [self](int page) {
                auto ref = self.lock();
                if (!ref) return;
                static_cast<PaimonInfoSuiteCommentPages*>(ref.data())
                    ->loadPage(std::max(0, page - 1), false);
            });

        if (popup) popup->show();
    }
};
