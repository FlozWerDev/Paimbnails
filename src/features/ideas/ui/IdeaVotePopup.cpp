#include "IdeaVotePopup.hpp"

#include "../../../core/ModAuthFlow.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/cocos/touch_dispatcher/CCTouchDispatcher.h>

using namespace cocos2d;
using namespace geode::prelude;

namespace paimon::ideas {

namespace {

constexpr float kVotePopupW = 266.f;
constexpr float kVotePopupH = 166.f;

CCNode* makeVoteCard(
    char const* iconFrame,
    char const* titleText,
    ccColor3B titleColor,
    NineSlice*& outBg
) {
    constexpr float kCardW = 104.f;
    constexpr float kCardH = 66.f;
    auto* root = CCNode::create();
    root->setContentSize({kCardW, kCardH});
    root->setAnchorPoint({0.5f, 0.5f});

    outBg = paimon::ui::makeInset({kCardW, kCardH}, 130, {28, 32, 46});
    outBg->setPosition({0.f, 0.f});
    root->addChild(outBg, 0);

    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(iconFrame)) {
        float const longest = std::max(1.f, std::max(icon->getContentSize().width, icon->getContentSize().height));
        icon->setScale(28.f / longest);
        icon->setPosition({kCardW / 2.f, kCardH - 23.f});
        root->addChild(icon, 2);
    }

    auto* lbl = CCLabelBMFont::create(titleText, "bigFont.fnt");
    lbl->setColor(titleColor);
    lbl->limitLabelWidth(kCardW - 14.f, 0.42f, 0.22f);
    lbl->setPosition({kCardW / 2.f, 15.f});
    root->addChild(lbl, 2);

    return root;
}

} // namespace

IdeaVotePopup* IdeaVotePopup::create(
    TargetKind kind,
    std::string targetId,
    int likes,
    int dislikes,
    int myVote,
    OnVotedCallback onVoted
) {
    auto* ret = new IdeaVotePopup();
    if (ret && ret->init(kind, std::move(targetId), likes, dislikes, myVote, std::move(onVoted))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool IdeaVotePopup::init(
    TargetKind kind,
    std::string targetId,
    int likes,
    int dislikes,
    int myVote,
    OnVotedCallback onVoted
) {
    if (!PaimonPopup::init(kVotePopupW, kVotePopupH)) return false;

    m_kind = kind;
    m_targetId = std::move(targetId);
    m_likes = std::max(0, likes);
    m_dislikes = std::max(0, dislikes);
    m_myVote = (myVote == 1 || myVote == -1) ? myVote : 0;
    m_onVoted = std::move(onVoted);

    this->setTitle(
        m_kind == TargetKind::Idea
            ? tx("Valorar Idea", "Rate Idea")
            : tx("Valorar Comentario", "Rate Comment"),
        "goldFont.fnt", 0.65f, 18.f
    );
    this->addCorners();

    auto const size = m_mainLayer->getContentSize();
    float const cx = size.width / 2.f;

    // Separate Likes / Dislikes counter bar
    auto* statsBg = paimon::ui::makeInset({size.width - 36.f, 24.f}, 95);
    statsBg->setPosition({18.f, size.height - 56.f});
    m_mainLayer->addChild(statsBg, 1);

    if (auto* lIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_likesIcon_001.png")) {
        float const longest = std::max(1.f, std::max(lIcon->getContentSize().width, lIcon->getContentSize().height));
        lIcon->setScale(14.f / longest);
        lIcon->setPosition({cx - 56.f, size.height - 44.f});
        m_mainLayer->addChild(lIcon, 2);
    }
    m_likesLabel = CCLabelBMFont::create("0", "bigFont.fnt");
    m_likesLabel->setAnchorPoint({0.f, 0.5f});
    m_likesLabel->setColor(paimon::ui::palette::success);
    m_likesLabel->setScale(0.38f);
    m_likesLabel->setPosition({cx - 44.f, size.height - 44.f});
    m_mainLayer->addChild(m_likesLabel, 2);

    if (auto* dIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_dislikesIcon_001.png")) {
        float const longest = std::max(1.f, std::max(dIcon->getContentSize().width, dIcon->getContentSize().height));
        dIcon->setScale(14.f / longest);
        dIcon->setPosition({cx + 22.f, size.height - 44.f});
        m_mainLayer->addChild(dIcon, 2);
    }
    m_dislikesLabel = CCLabelBMFont::create("0", "bigFont.fnt");
    m_dislikesLabel->setAnchorPoint({0.f, 0.5f});
    m_dislikesLabel->setColor(paimon::ui::palette::danger);
    m_dislikesLabel->setScale(0.38f);
    m_dislikesLabel->setPosition({cx + 34.f, size.height - 44.f});
    m_mainLayer->addChild(m_dislikesLabel, 2);

    // Like & Dislike action cards
    WeakRef<IdeaVotePopup> self = this;

    auto* likeFace = makeVoteCard("GJ_likesIcon_001.png", tx("Me gusta", "Like"),
        paimon::ui::palette::success, m_likeFaceBg);
    m_likeBtn = CCMenuItemExt::createSpriteExtra(likeFace, [self](CCMenuItemSpriteExtra*) {
        if (auto p = self.lock()) p->submitVote(p->m_myVote == 1 ? 0 : 1);
    });
    m_likeBtn->setPosition({cx - 58.f, 70.f});
    m_likeBtn->m_scaleMultiplier = 1.06f;
    m_buttonMenu->addChild(m_likeBtn);

    auto* dislikeFace = makeVoteCard("GJ_dislikesIcon_001.png", tx("No me gusta", "Dislike"),
        paimon::ui::palette::danger, m_dislikeFaceBg);
    m_dislikeBtn = CCMenuItemExt::createSpriteExtra(dislikeFace, [self](CCMenuItemSpriteExtra*) {
        if (auto p = self.lock()) p->submitVote(p->m_myVote == -1 ? 0 : -1);
    });
    m_dislikeBtn->setPosition({cx + 58.f, 70.f});
    m_dislikeBtn->m_scaleMultiplier = 1.06f;
    m_buttonMenu->addChild(m_dislikeBtn);

    m_hintLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_hintLabel->setColor(paimon::ui::palette::muted);
    m_hintLabel->setPosition({cx, 20.f});
    m_mainLayer->addChild(m_hintLabel, 2);

    refreshState();
    paimon::markDynamicPopup(this);
    return true;
}

void IdeaVotePopup::refreshState() {
    if (m_likesLabel) {
        m_likesLabel->setString(fmt::format("{}", m_likes).c_str());
        m_likesLabel->limitLabelWidth(52.f, 0.38f, 0.2f);
    }
    if (m_dislikesLabel) {
        m_dislikesLabel->setString(fmt::format("{}", m_dislikes).c_str());
        m_dislikesLabel->limitLabelWidth(52.f, 0.38f, 0.2f);
    }
    if (m_likeFaceBg) {
        m_likeFaceBg->setColor(m_myVote == 1 ? ccColor3B{32, 128, 62} : ccColor3B{28, 32, 46});
        m_likeFaceBg->setOpacity(m_myVote == 1 ? 215 : 135);
    }
    if (m_dislikeFaceBg) {
        m_dislikeFaceBg->setColor(m_myVote == -1 ? ccColor3B{146, 36, 42} : ccColor3B{28, 32, 46});
        m_dislikeFaceBg->setOpacity(m_myVote == -1 ? 215 : 135);
    }
    if (m_likeBtn) m_likeBtn->setEnabled(!m_busy);
    if (m_dislikeBtn) m_dislikeBtn->setEnabled(!m_busy);

    if (m_hintLabel) {
        if (m_busy) {
            m_hintLabel->setString(tx("Guardando voto...", "Saving vote..."));
        } else if (m_myVote == 1) {
            m_hintLabel->setString(tx("Tu voto: Like (pulsa Like de nuevo para quitar)",
                                      "Your vote: Like (tap Like again to remove)"));
        } else if (m_myVote == -1) {
            m_hintLabel->setString(tx("Tu voto: Dislike (pulsa Dislike de nuevo para quitar)",
                                      "Your vote: Dislike (tap Dislike again to remove)"));
        } else {
            m_hintLabel->setString(tx("Elige Like o Dislike (conteo separado)",
                                      "Choose Like or Dislike (counted separately)"));
        }
        m_hintLabel->limitLabelWidth(kVotePopupW - 28.f, 0.48f, 0.24f);
    }
}

void IdeaVotePopup::submitVote(int value) {
    if (m_busy) return;
    if (!hasVerifiedSession()) {
        PaimonNotify::show(
            tx("Verifica tu cuenta de GD en Paimbnails para votar.",
               "Verify your GD account in Paimbnails to vote."),
            NotificationIcon::Warning
        );
        paimon::modauth::showPanel();
        return;
    }

    m_busy = true;
    refreshState();

    WeakRef<IdeaVotePopup> self = this;
    auto onResult = [self](IdeaVoteResult const& res) {
        auto popup = self.lock();
        if (!popup || !popup->getParent()) return;
        popup->m_busy = false;
        if (!res.ok) {
            popup->refreshState();
            PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
            if (res.needsAuth) paimon::modauth::showPanel();
            return;
        }
        popup->m_likes = res.likes;
        popup->m_dislikes = res.dislikes;
        popup->m_myVote = res.myVote;
        popup->refreshState();
        if (popup->m_onVoted) {
            popup->m_onVoted(res.likes, res.dislikes, res.myVote);
        }
        PaimonNotify::show(
            res.myVote == 1 ? tx("Like registrado", "Like saved")
            : res.myVote == -1 ? tx("Dislike registrado", "Dislike saved")
            : tx("Voto quitado", "Vote removed"),
            NotificationIcon::Success
        );
    };

    if (m_kind == TargetKind::Idea) {
        IdeasService::get().voteIdea(m_targetId, value, std::move(onResult));
    } else {
        IdeasService::get().voteComment(m_targetId, value, std::move(onResult));
    }
}

} // namespace paimon::ideas
