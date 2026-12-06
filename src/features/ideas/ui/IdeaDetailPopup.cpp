#include "IdeaDetailPopup.hpp"

#include "IdeaVotePopup.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/AccountVerifier.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeText.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/cocos/touch_dispatcher/CCTouchDispatcher.h>
#include <Geode/ui/PopupManager.hpp>
#include <algorithm>

using namespace cocos2d;
using namespace geode::prelude;

namespace paimon::ideas {

namespace {

constexpr float kDetailW = 456.f;
constexpr float kDetailH = 312.f;
constexpr float kPadX = 18.f;

int detailMenuPrio() {
    return CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2;
}

bool isInsideScroll(ScrollLayer* scroll, CCNode* node) {
    if (!scroll || !node || !node->getParent()) return false;
    auto const world = node->getParent()->convertToWorldSpace(node->getPosition());
    auto const local = scroll->convertToNodeSpace(world);
    return local.y >= 0.f && local.y <= scroll->getContentSize().height;
}

// Small popup for admin flozwer to optionally attach a short note when giving Check or X.
class IdeaDecisionNotePopup : public PaimonPopup {
public:
    using OnConfirm = std::function<void(std::string const& note)>;

    static IdeaDecisionNotePopup* create(IdeaStatus status, std::string const& currentNote, OnConfirm onConfirm) {
        auto* ret = new IdeaDecisionNotePopup();
        if (ret && ret->init(status, currentNote, std::move(onConfirm))) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

protected:
    geode::TextInput* m_input = nullptr;
    OnConfirm m_onConfirm;

    bool init(IdeaStatus status, std::string const& currentNote, OnConfirm onConfirm) {
        if (!PaimonPopup::init(310.f, 152.f)) return false;
        m_onConfirm = std::move(onConfirm);

        char const* title = status == IdeaStatus::Approved
            ? tx("Aprobar Idea (Check)", "Approve Idea (Check)")
            : status == IdeaStatus::Rejected
            ? tx("Rechazar Idea (X)", "Reject Idea (X)")
            : tx("Marcar como Pendiente", "Reset to Pending");
        this->setTitle(title, "goldFont.fnt", 0.62f, 18.f);
        this->addCorners();

        auto const size = m_mainLayer->getContentSize();
        float const cx = size.width / 2.f;

        auto* desc = paimon::ui::makeLabel(
            status == IdeaStatus::Approved
                ? tx("Se mostrara publicamente que se implementara al mod.",
                     "Will publicly show that this will be implemented.")
                : status == IdeaStatus::Rejected
                ? tx("Se mostrara publicamente que NO se implementara.",
                     "Will publicly show that this will NOT be implemented.")
                : tx("La idea volvera a estado pendiente.",
                     "The idea will return to pending state."),
            size.width - 28.f, 0.36f, paimon::ui::palette::muted);
        desc->setPosition({cx, size.height - 46.f});
        m_mainLayer->addChild(desc, 2);

        if (status != IdeaStatus::Pending) {
            m_input = TextInput::create(260.f,
                tx("Nota opcional de flozwer (max 240)...", "Optional flozwer note (max 240)..."),
                "chatFont.fnt");
            paimon::ui::enableUnicodeTextInput(m_input, CommonFilter::TextEmojis);
            m_input->setMaxCharCount(240);
            m_input->setScale(0.84f);
            m_input->setPosition({cx, 74.f});
            if (!currentNote.empty()) m_input->setString(currentNote);
            m_mainLayer->addChild(m_input, 4);
        }

        WeakRef<IdeaDecisionNotePopup> self = this;
        auto* cancelBtn = paimon::ui::makeButton(
            tx("Cancelar", "Cancel"),
            [self] { if (auto p = self.lock()) p->onClose(nullptr); },
            paimon::ui::Btn::Gray, 88.f, 0.56f
        );
        cancelBtn->setPosition({cx - 56.f, 24.f});
        m_buttonMenu->addChild(cancelBtn);

        paimon::ui::Btn confirmSkin = status == IdeaStatus::Approved
            ? paimon::ui::Btn::Green
            : status == IdeaStatus::Rejected ? paimon::ui::Btn::Red : paimon::ui::Btn::Blue;
        auto* confirmBtn = paimon::ui::makeButton(
            tx("Confirmar", "Confirm"),
            [self] {
                if (auto p = self.lock()) {
                    std::string note = p->m_input
                        ? paimon::text::sanitizeDisplayText(p->m_input->getString(), 240)
                        : "";
                    auto cb = p->m_onConfirm;
                    p->onClose(nullptr);
                    if (cb) cb(note);
                }
            },
            confirmSkin, 102.f, 0.56f
        );
        confirmBtn->setPosition({cx + 56.f, 24.f});
        m_buttonMenu->addChild(confirmBtn);

        paimon::markDynamicPopup(this);
        return true;
    }

    void onExit() override {
        paimon::ui::detachGeodeTextInput(m_input);
        m_input = nullptr;
        PaimonPopup::onExit();
    }
};

CCNode* makeVotePill(int likes, int dislikes, int myVote, float height = 20.f) {
    auto* root = CCNode::create();
    root->setAnchorPoint({0.5f, 0.5f});

    auto* likeIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_likesIcon_001.png");
    auto* dislikeIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_dislikesIcon_001.png");

    auto* likesLbl = CCLabelBMFont::create(fmt::format("{}", likes).c_str(), "bigFont.fnt");
    likesLbl->setScale(0.30f);
    likesLbl->setColor(myVote == 1 ? ccColor3B{110, 255, 140} : paimon::ui::palette::success);

    auto* dislikesLbl = CCLabelBMFont::create(fmt::format("{}", dislikes).c_str(), "bigFont.fnt");
    dislikesLbl->setScale(0.30f);
    dislikesLbl->setColor(myVote == -1 ? ccColor3B{255, 105, 105} : paimon::ui::palette::danger);

    float const iconW = 12.f;
    float const lW = likesLbl->getScaledContentSize().width;
    float const dW = dislikesLbl->getScaledContentSize().width;
    float const totalW = 7.f + iconW + 3.f + lW + 8.f + iconW + 3.f + dW + 7.f;

    ccColor3B bgTint = myVote == 1 ? ccColor3B{26, 94, 48}
        : myVote == -1 ? ccColor3B{112, 32, 38}
        : ccColor3B{34, 40, 56};
    auto* bg = paimon::ui::makeInset({totalW, height}, myVote == 0 ? 155 : 195, bgTint);
    bg->setPosition({0.f, 0.f});
    root->setContentSize({totalW, height});
    root->addChild(bg, 0);

    float x = 7.f;
    if (likeIcon) {
        float const longest = std::max(1.f, std::max(likeIcon->getContentSize().width, likeIcon->getContentSize().height));
        likeIcon->setScale(iconW / longest);
        likeIcon->setPosition({x + iconW / 2.f, height / 2.f});
        root->addChild(likeIcon, 2);
    }
    x += iconW + 3.f;
    likesLbl->setAnchorPoint({0.f, 0.5f});
    likesLbl->setPosition({x, height / 2.f});
    root->addChild(likesLbl, 2);
    x += lW + 8.f;

    if (dislikeIcon) {
        float const longest = std::max(1.f, std::max(dislikeIcon->getContentSize().width, dislikeIcon->getContentSize().height));
        dislikeIcon->setScale(iconW / longest);
        dislikeIcon->setPosition({x + iconW / 2.f, height / 2.f});
        root->addChild(dislikeIcon, 2);
    }
    x += iconW + 3.f;
    dislikesLbl->setAnchorPoint({0.f, 0.5f});
    dislikesLbl->setPosition({x, height / 2.f});
    root->addChild(dislikesLbl, 2);

    return root;
}

CCNode* makeStatusChip(IdeaStatus status, float height = 18.f) {
    char const* frame = status == IdeaStatus::Approved ? "GJ_completesIcon_001.png"
        : status == IdeaStatus::Rejected ? "GJ_deleteIcon_001.png"
        : "GJ_starsIcon_001.png";
    char const* text = status == IdeaStatus::Approved ? tx("Se implementara", "Will implement")
        : status == IdeaStatus::Rejected ? tx("No se implementara", "Won't implement")
        : tx("Pendiente", "Pending");
    ccColor3B bgColor = status == IdeaStatus::Approved ? ccColor3B{22, 92, 46}
        : status == IdeaStatus::Rejected ? ccColor3B{118, 30, 36}
        : ccColor3B{106, 78, 22};
    ccColor3B textColor = status == IdeaStatus::Approved ? paimon::ui::palette::success
        : status == IdeaStatus::Rejected ? paimon::ui::palette::danger
        : paimon::ui::palette::gold;

    auto* lbl = CCLabelBMFont::create(text, "bigFont.fnt");
    lbl->setScale(0.28f);
    lbl->setColor(textColor);

    float const iconW = 12.f;
    float const totalW = 6.f + iconW + 4.f + lbl->getScaledContentSize().width + 7.f;

    auto* root = CCNode::create();
    root->setContentSize({totalW, height});
    root->setAnchorPoint({0.5f, 0.5f});

    auto* bg = paimon::ui::makeInset({totalW, height}, 190, bgColor);
    bg->setPosition({0.f, 0.f});
    root->addChild(bg, 0);

    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(frame)) {
        float const longest = std::max(1.f, std::max(icon->getContentSize().width, icon->getContentSize().height));
        icon->setScale(iconW / longest);
        icon->setPosition({6.f + iconW / 2.f, height / 2.f});
        root->addChild(icon, 2);
    }
    lbl->setAnchorPoint({0.f, 0.5f});
    lbl->setPosition({6.f + iconW + 4.f, height / 2.f});
    root->addChild(lbl, 2);
    return root;
}

} // namespace

IdeaDetailPopup* IdeaDetailPopup::create(
    IdeaItem const& initialIdea,
    IdeaViewer const& initialViewer,
    OnChangedCallback onChanged
) {
    auto* ret = new IdeaDetailPopup();
    if (ret && ret->init(initialIdea, initialViewer, std::move(onChanged))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool IdeaDetailPopup::init(
    IdeaItem const& initialIdea,
    IdeaViewer const& initialViewer,
    OnChangedCallback onChanged
) {
    if (!PaimonPopup::init(kDetailW, kDetailH)) return false;
    this->setMouseEnabled(true);
    this->scheduleUpdate();

    m_idea = initialIdea;
    m_viewer = initialViewer;
    m_onChanged = std::move(onChanged);
    m_innerW = m_mainLayer->getContentSize().width - kPadX * 2.f;

    this->setTitle(m_idea.title.empty() ? tx("Detalle de Idea", "Idea Detail") : m_idea.title,
        "goldFont.fnt", 0.58f, 18.f);
    this->addCorners(SideArtStyle::PopupGold, 0.72f);

    rebuildUI();
    fetchDetail();
    paimon::markDynamicPopup(this);
    return true;
}

void IdeaDetailPopup::onExit() {
    this->unscheduleUpdate();
    paimon::ui::detachGeodeTextInput(m_replyInput);
    m_replyInput = nullptr;
    PaimonPopup::onExit();
}

bool IdeaDetailPopup::scrollWheel(float x, float y) {
    if (paimon::configkit::queueWheelScroll(m_commentsScroll, x, y, m_scrollTarget, m_scrollTargetSet)) {
        return true;
    }
    return PaimonPopup::scrollWheel(x, y);
}

void IdeaDetailPopup::update(float dt) {
    paimon::configkit::stepWheelScroll(m_commentsScroll, m_scrollTarget, m_scrollTargetSet, dt);
}

bool IdeaDetailPopup::canDecideNow() const {
    return m_viewer.canDecide || localCanDecide();
}

bool IdeaDetailPopup::canDeleteItem(int authorAccountID) const {
    if (m_viewer.isAdmin || paimon::modauth::isVerified(true)) return true;
    if (m_viewer.authenticated && m_viewer.accountID > 0 && m_viewer.accountID == authorAccountID) return true;
    auto acc = AccountVerifier::get().verify();
    return hasVerifiedSession() && acc.loggedIn() && acc.accountID == authorAccountID;
}

void IdeaDetailPopup::fetchDetail() {
    if (m_loading) return;
    m_loading = true;
    if (m_spinner) m_spinner->setVisible(true);

    WeakRef<IdeaDetailPopup> self = this;
    IdeasService::get().getIdea(m_idea.id, [self](IdeaDetailResult const& res) {
        auto popup = self.lock();
        if (!popup || !popup->getParent()) return;
        popup->m_loading = false;
        if (popup->m_spinner) popup->m_spinner->setVisible(false);
        if (!res.ok) {
            PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
            return;
        }
        popup->m_viewer = res.viewer;
        popup->m_idea = res.idea;
        popup->m_comments = res.comments;
        popup->rebuildUI();
    });
}

void IdeaDetailPopup::rebuildUI() {
    std::string preservedReply = m_replyInput ? m_replyInput->getString() : "";
    paimon::ui::detachGeodeTextInput(m_replyInput);
    m_replyInput = nullptr;
    m_sendBtn = nullptr;
    m_commentsScroll = nullptr;
    m_spinner = nullptr;
    m_scrollTargetSet = false;

    auto removeTagged = [](CCNode* parent) {
        if (!parent) return;
        std::vector<CCNode*> toRemove;
        for (auto* child : CCArrayExt<CCNode*>(parent->getChildren())) {
            if (child && child->getID() == "idea-detail-dyn"_spr) {
                toRemove.push_back(child);
            }
        }
        for (auto* c : toRemove) c->removeFromParent();
    };
    removeTagged(m_mainLayer);
    removeTagged(m_buttonMenu);

    auto const size = m_mainLayer->getContentSize();
    float cursorY = size.height - 34.f;
    WeakRef<IdeaDetailPopup> self = this;

    // 1. Author + Status Header Strip
    constexpr float kMetaH = 26.f;
    float const metaBot = cursorY - kMetaH;
    {
        auto* bg = paimon::ui::makeInset({m_innerW, kMetaH}, 85);
        bg->setPosition({kPadX, metaBot});
        bg->setID("idea-detail-dyn"_spr);
        m_mainLayer->addChild(bg, 1);

        std::string authorLine = fmt::format("{}{}  -  {}",
            m_idea.username,
            m_idea.isAdminAuthor ? " [Admin]" : "",
            formatRelativeTimeMs(m_idea.createdAt));
        auto* authorLbl = paimon::ui::makeLabel(authorLine.c_str(), m_innerW - 155.f, 0.36f,
            m_idea.isAdminAuthor ? paimon::ui::palette::gold : paimon::ui::palette::text);
        authorLbl->setAnchorPoint({0.f, 0.5f});
        authorLbl->setPosition({kPadX + 8.f, metaBot + kMetaH / 2.f});
        authorLbl->setID("idea-detail-dyn"_spr);
        m_mainLayer->addChild(authorLbl, 2);

        auto* chip = makeStatusChip(m_idea.status, 18.f);
        chip->setAnchorPoint({1.f, 0.5f});
        chip->setPosition({kPadX + m_innerW - 6.f, metaBot + kMetaH / 2.f});
        chip->setID("idea-detail-dyn"_spr);
        m_mainLayer->addChild(chip, 2);
    }
    cursorY = metaBot - 4.f;

    // 2. Optional Admin Verdict Note Strip
    if (m_idea.status != IdeaStatus::Pending && (!m_idea.decidedBy.empty() || !m_idea.decisionNote.empty())) {
        constexpr float kNoteH = 20.f;
        float const noteBot = cursorY - kNoteH;
        ccColor3B tint = m_idea.status == IdeaStatus::Approved ? ccColor3B{20, 74, 38} : ccColor3B{96, 26, 32};
        auto* bg = paimon::ui::makeInset({m_innerW, kNoteH}, 140, tint);
        bg->setPosition({kPadX, noteBot});
        bg->setID("idea-detail-dyn"_spr);
        m_mainLayer->addChild(bg, 1);

        std::string verdictText = m_idea.decisionNote.empty()
            ? fmt::format(fmt::runtime(tx("Decision oficial de {}", "Official decision by {}")),
                          m_idea.decidedBy.empty() ? "flozwer" : m_idea.decidedBy)
            : fmt::format("{}: {}", m_idea.decidedBy.empty() ? "flozwer" : m_idea.decidedBy, m_idea.decisionNote);
        auto* lbl = CCLabelBMFont::create(verdictText.c_str(), "chatFont.fnt");
        lbl->setColor(paimon::ui::palette::text);
        lbl->limitLabelWidth(m_innerW - 14.f, 0.52f, 0.24f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({kPadX + 7.f, noteBot + kNoteH / 2.f});
        lbl->setID("idea-detail-dyn"_spr);
        m_mainLayer->addChild(lbl, 2);

        cursorY = noteBot - 4.f;
    }

    // 3. Description Box (wrapped sanitized CCLabelBMFont inside ScrollLayer so long descriptions scroll safely)
    float const descH = 54.f;
    float const descBot = cursorY - descH;
    {
        auto* bg = paimon::ui::makeInset({m_innerW, descH}, 78);
        bg->setPosition({kPadX, descBot});
        bg->setID("idea-detail-dyn"_spr);
        m_mainLayer->addChild(bg, 1);

        constexpr float kDescScale = 0.52f;
        auto* descLbl = CCLabelBMFont::create(
            m_idea.description.c_str(), "chatFont.fnt",
            (m_innerW - 16.f) / kDescScale, kCCTextAlignmentLeft);
        descLbl->setScale(kDescScale);
        descLbl->setColor(paimon::ui::palette::text);
        descLbl->setAnchorPoint({0.f, 1.f});

        float const textH = descLbl->getScaledContentSize().height + 8.f;
        auto* descScroll = ScrollLayer::create({m_innerW - 8.f, descH - 6.f});
        if (descScroll) {
            descScroll->setAnchorPoint({0.f, 0.f});
            descScroll->setPosition({kPadX + 4.f, descBot + 3.f});
            descScroll->setStealingTouches(true);
            descScroll->setID("idea-detail-dyn"_spr);
        }
        float const contentH = std::max(descH - 6.f, textH);
        descScroll->m_contentLayer->setContentSize({m_innerW - 8.f, contentH});
        descLbl->setPosition({4.f, contentH - 3.f});
        descScroll->m_contentLayer->addChild(descLbl);
        descScroll->moveToTop();
        m_mainLayer->addChild(descScroll, 2);
    }
    cursorY = descBot - 5.f;

    // 4. Action Bar: Idea Like/Dislike Popup Button + Admin Check/X Buttons + Delete + Refresh
    constexpr float kBarH = 24.f;
    float const barY = cursorY - kBarH / 2.f;
    {
        auto* bar = CCMenu::create();
        bar->setID("idea-detail-dyn"_spr);
        bar->setContentSize({m_innerW, kBarH});
        bar->setAnchorPoint({0.f, 0.5f});
        bar->setPosition({kPadX, barY});
        bar->setTouchPriority(detailMenuPrio());
        bar->setLayout(RowLayout::create()->setGap(6.f)->setAutoScale(false)->setAxisAlignment(AxisAlignment::Start));
        m_mainLayer->addChild(bar, 6);

        auto* voteFace = makeVotePill(m_idea.likes, m_idea.dislikes, m_idea.myVote, 20.f);
        auto* voteBtn = CCMenuItemExt::createSpriteExtra(voteFace, [self](CCMenuItemSpriteExtra*) {
            if (auto p = self.lock()) p->openIdeaVotePopup();
        });
        voteBtn->m_scaleMultiplier = 1.06f;
        bar->addChild(voteBtn);

        if (canDecideNow()) {
            auto* checkBtn = paimon::ui::makeButton(
                tx("Check", "Check"),
                [self] { if (auto p = self.lock()) p->openDecisionDialog(IdeaStatus::Approved); },
                paimon::ui::Btn::Green, 60.f, 0.46f, "bigFont.fnt"
            );
            bar->addChild(checkBtn);

            auto* xBtn = paimon::ui::makeButton(
                "X",
                [self] { if (auto p = self.lock()) p->openDecisionDialog(IdeaStatus::Rejected); },
                paimon::ui::Btn::Red, 32.f, 0.46f, "bigFont.fnt"
            );
            bar->addChild(xBtn);

            if (m_idea.status != IdeaStatus::Pending) {
                auto* resetBtn = paimon::ui::makeButton(
                    tx("Pend.", "Reset"),
                    [self] { if (auto p = self.lock()) p->openDecisionDialog(IdeaStatus::Pending); },
                    paimon::ui::Btn::Gray, 52.f, 0.44f, "bigFont.fnt"
                );
                bar->addChild(resetBtn);
            }
        }

        if (canDeleteItem(m_idea.accountID)) {
            auto* delBtn = paimon::ui::makeFrameButton("GJ_trashBtn_001.png", 0.45f, [self] {
                if (auto p = self.lock()) p->onDeleteIdea();
            });
            bar->addChild(delBtn);
        }

        auto* refBtn = paimon::ui::makeFrameButton("GJ_updateBtn_001.png", 0.45f, [self] {
            if (auto p = self.lock()) p->fetchDetail();
        });
        bar->addChild(refBtn);

        bar->updateLayout();
    }
    cursorY = cursorY - kBarH - 5.f;

    // 5. Comments Header
    auto* commentsTitle = paimon::ui::makeLabel(
        fmt::format("{} ({})", tx("Respuestas", "Replies"), m_comments.size()).c_str(),
        m_innerW, 0.36f, paimon::ui::palette::gold);
    commentsTitle->setAnchorPoint({0.f, 0.5f});
    commentsTitle->setPosition({kPadX + 2.f, cursorY - 6.f});
    commentsTitle->setID("idea-detail-dyn"_spr);
    m_mainLayer->addChild(commentsTitle, 2);

    float const commentsTop = cursorY - 15.f;
    float const replyBarH = 30.f;
    m_commentsAreaY = 16.f + replyBarH + 6.f;
    m_commentsAreaH = std::max(46.f, commentsTop - m_commentsAreaY);

    auto* commentsBg = paimon::ui::makeInset({m_innerW, m_commentsAreaH}, 70);
    commentsBg->setPosition({kPadX, m_commentsAreaY});
    commentsBg->setID("idea-detail-dyn"_spr);
    m_mainLayer->addChild(commentsBg, 1);

    m_spinner = LoadingSpinner::create(22.f);
    if (m_spinner) {
        m_spinner->setPosition({kPadX + m_innerW / 2.f, m_commentsAreaY + m_commentsAreaH / 2.f});
        m_spinner->setVisible(m_loading);
        m_spinner->setID("idea-detail-dyn"_spr);
        m_mainLayer->addChild(m_spinner, 10);
    }

    rebuildCommentsList();

    // 6. Reply Input + Send Bar
    float const replyY = 16.f + replyBarH / 2.f;
    constexpr float kReplyScale = 0.88f;
    float const sendW = 74.f;
    float const inputW = m_innerW - sendW - 8.f;

    m_replyInput = TextInput::create(inputW / kReplyScale,
        tx("Escribe una respuesta a esta idea...", "Write a reply to this idea..."), "chatFont.fnt");
    paimon::ui::enableUnicodeTextInput(m_replyInput, CommonFilter::TextEmojis);
    m_replyInput->setMaxCharCount(400);
    m_replyInput->setScale(kReplyScale);
    m_replyInput->setPosition({kPadX + inputW / 2.f, replyY});
    m_replyInput->setID("idea-detail-dyn"_spr);
    if (!preservedReply.empty()) m_replyInput->setString(preservedReply);
    m_mainLayer->addChild(m_replyInput, 6);

    m_sendBtn = paimon::ui::makeButton(
        tx("Enviar", "Send"),
        [self] { if (auto p = self.lock()) p->onSendComment(); },
        paimon::ui::Btn::Green, sendW, 0.56f
    );
    m_sendBtn->setPosition({kPadX + m_innerW - sendW / 2.f, replyY});
    m_sendBtn->setID("idea-detail-dyn"_spr);
    m_buttonMenu->addChild(m_sendBtn);
}

void IdeaDetailPopup::rebuildCommentsList() {
    if (m_commentsScroll) {
        m_commentsScroll->removeFromParent();
        m_commentsScroll = nullptr;
    }
    m_scrollTargetSet = false;

    float const scrollW = m_innerW - 8.f;
    float const scrollH = std::max(36.f, m_commentsAreaH - 6.f);
    m_commentsScroll = ScrollLayer::create({scrollW, scrollH});
    if (m_commentsScroll) {
        m_commentsScroll->setAnchorPoint({0.f, 0.f});
        m_commentsScroll->setPosition({kPadX + 4.f, m_commentsAreaY + 3.f});
        m_commentsScroll->setStealingTouches(true);
        m_commentsScroll->setID("idea-detail-dyn"_spr);
    }
    m_mainLayer->addChild(m_commentsScroll, 3);

    auto* content = m_commentsScroll->m_contentLayer;
    if (m_comments.empty()) {
        content->setContentSize({scrollW, scrollH});
        auto* empty = paimon::ui::makeLabel(
            m_loading ? tx("Cargando respuestas...", "Loading replies...")
                      : tx("Aun no hay respuestas. Se el primero en comentar!",
                           "No replies yet. Be the first to comment!"),
            scrollW - 16.f, 0.36f, paimon::ui::palette::muted);
        empty->setPosition({scrollW / 2.f, scrollH / 2.f});
        content->addChild(empty);
        return;
    }

    constexpr float kGap = 5.f;
    constexpr float kTextScale = 0.52f;
    float const cardW = scrollW - 4.f;

    struct RowLayoutInfo {
        float height;
        CCLabelBMFont* bodyLabel;
    };
    std::vector<RowLayoutInfo> rows;
    rows.reserve(m_comments.size());
    float totalH = kGap;
    for (auto const& c : m_comments) {
        auto* bodyLbl = CCLabelBMFont::create(
            c.content.c_str(), "chatFont.fnt",
            (cardW - 16.f) / kTextScale, kCCTextAlignmentLeft);
        bodyLbl->setScale(kTextScale);
        bodyLbl->setColor(paimon::ui::palette::text);
        bodyLbl->setAnchorPoint({0.f, 1.f});
        float const h = std::max(44.f, 26.f + bodyLbl->getScaledContentSize().height + 8.f);
        rows.push_back({h, bodyLbl});
        totalH += h + kGap;
    }

    float const contentH = std::max(scrollH, totalH);
    content->setContentSize({scrollW, contentH});

    WeakRef<IdeaDetailPopup> self = this;
    float yTop = contentH - kGap;

    for (size_t i = 0; i < m_comments.size(); ++i) {
        auto const& c = m_comments[i];
        float const h = rows[i].height;
        float const cardBot = yTop - h;

        auto* card = CCNode::create();
        card->setContentSize({cardW, h});
        card->setPosition({2.f, cardBot});
        content->addChild(card);

        auto* cardBg = paimon::ui::makeInset({cardW, h}, 95,
            c.isAdminAuthor ? ccColor3B{36, 30, 18} : ccColor3B{16, 18, 26});
        cardBg->setPosition({0.f, 0.f});
        card->addChild(cardBg, 0);

        // Author + time
        std::string head = fmt::format("{}{}  -  {}",
            c.username,
            c.isAdminAuthor ? " [Admin]" : "",
            formatRelativeTimeMs(c.createdAt));
        auto* authorLbl = paimon::ui::makeLabel(head.c_str(), cardW - 132.f, 0.32f,
            c.isAdminAuthor ? paimon::ui::palette::gold : paimon::ui::palette::info);
        authorLbl->setAnchorPoint({0.f, 0.5f});
        authorLbl->setPosition({8.f, h - 11.f});
        card->addChild(authorLbl, 2);

        // Comment body
        rows[i].bodyLabel->setPosition({8.f, h - 22.f});
        card->addChild(rows[i].bodyLabel, 2);

        // Per-comment interactive menu: Like button (opens Like/Dislike popup) + separate Likes/Dislikes counts + Delete
        auto* rowMenu = paimon::ui::makeZeroMenu();
        rowMenu->setTouchPriority(detailMenuPrio());
        card->addChild(rowMenu, 5);

        float rightX = cardW - 6.f;

        if (canDeleteItem(c.accountID)) {
            auto* delSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_trashBtn_001.png");
            if (delSpr) {
                delSpr->setScale(0.38f);
                auto* delBtn = CCMenuItemExt::createSpriteExtra(delSpr,
                    [self, commentId = c.id](CCMenuItemSpriteExtra* btn) {
                        auto p = self.lock();
                        if (!p || !isInsideScroll(p->m_commentsScroll, btn)) return;
                        p->onDeleteComment(commentId);
                    });
                delBtn->setPosition({rightX - 8.f, h - 11.f});
                rowMenu->addChild(delBtn);
                rightX -= 20.f;
            }
        }

        // Separate Likes & Dislikes pill button -> clicking opens the Like / Dislike Popup!
        auto* voteFace = makeVotePill(c.likes, c.dislikes, c.myVote, 17.f);
        auto* voteBtn = CCMenuItemExt::createSpriteExtra(voteFace,
            [self, commentId = c.id](CCMenuItemSpriteExtra* btn) {
                auto p = self.lock();
                if (!p || !isInsideScroll(p->m_commentsScroll, btn)) return;
                p->openCommentVotePopup(commentId);
            });
        voteBtn->m_scaleMultiplier = 1.07f;
        voteBtn->setPosition({rightX - voteFace->getContentSize().width / 2.f, h - 11.f});
        rowMenu->addChild(voteBtn);

        yTop = cardBot - kGap;
    }

    m_commentsScroll->moveToTop();
}

void IdeaDetailPopup::openIdeaVotePopup() {
    WeakRef<IdeaDetailPopup> self = this;
    auto* popup = IdeaVotePopup::create(
        IdeaVotePopup::TargetKind::Idea,
        m_idea.id,
        m_idea.likes,
        m_idea.dislikes,
        m_idea.myVote,
        [self](int likes, int dislikes, int myVote) {
            if (auto p = self.lock(); p && p->getParent()) {
                p->m_idea.likes = likes;
                p->m_idea.dislikes = dislikes;
                p->m_idea.myVote = myVote;
                p->rebuildUI();
                if (p->m_onChanged) p->m_onChanged();
            }
        }
    );
    if (popup) popup->show();
}

void IdeaDetailPopup::openCommentVotePopup(std::string const& commentId) {
    auto it = std::find_if(m_comments.begin(), m_comments.end(),
        [&](IdeaComment const& c) { return c.id == commentId; });
    if (it == m_comments.end()) return;

    WeakRef<IdeaDetailPopup> self = this;
    auto* popup = IdeaVotePopup::create(
        IdeaVotePopup::TargetKind::Comment,
        it->id,
        it->likes,
        it->dislikes,
        it->myVote,
        [self, commentId](int likes, int dislikes, int myVote) {
            if (auto p = self.lock(); p && p->getParent()) {
                for (auto& c : p->m_comments) {
                    if (c.id == commentId) {
                        c.likes = likes;
                        c.dislikes = dislikes;
                        c.myVote = myVote;
                        break;
                    }
                }
                p->rebuildCommentsList();
            }
        }
    );
    if (popup) popup->show();
}

void IdeaDetailPopup::openDecisionDialog(IdeaStatus targetStatus) {
    WeakRef<IdeaDetailPopup> self = this;
    auto* popup = IdeaDecisionNotePopup::create(targetStatus, m_idea.decisionNote,
        [self, targetStatus](std::string const& note) {
            auto p = self.lock();
            if (!p || !p->getParent()) return;
            IdeasService::get().decideIdea(p->m_idea.id, targetStatus, note,
                [self](IdeaSingleResult const& res) {
                    auto p2 = self.lock();
                    if (!p2 || !p2->getParent()) return;
                    if (!res.ok) {
                        PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
                        if (res.needsAuth) paimon::modauth::showPanel();
                        return;
                    }
                    p2->m_idea = res.idea;
                    p2->rebuildUI();
                    if (p2->m_onChanged) p2->m_onChanged();
                    PaimonNotify::show(tx("Decision guardada", "Decision saved"), NotificationIcon::Success);
                });
        });
    if (popup) popup->show();
}

void IdeaDetailPopup::onSendComment() {
    if (m_sending) return;
    if (!hasVerifiedSession()) {
        PaimonNotify::show(
            tx("Verifica tu cuenta de GD en Paimbnails para responder.",
               "Verify your GD account in Paimbnails to reply."),
            NotificationIcon::Warning
        );
        paimon::modauth::showPanel();
        return;
    }

    std::string const text = paimon::text::sanitizeDisplayText(
        m_replyInput ? m_replyInput->getString() : "", 400);
    if (text.empty()) {
        PaimonNotify::show(tx("Escribe una respuesta primero.", "Write a reply first."), NotificationIcon::Warning);
        return;
    }

    m_sending = true;
    if (m_sendBtn) m_sendBtn->setEnabled(false);

    WeakRef<IdeaDetailPopup> self = this;
    IdeasService::get().createComment(m_idea.id, text, [self](IdeaCommentResult const& res) {
        auto p = self.lock();
        if (!p || !p->getParent()) return;
        p->m_sending = false;
        if (p->m_sendBtn) p->m_sendBtn->setEnabled(true);
        if (!res.ok) {
            PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
            if (res.needsAuth) paimon::modauth::showPanel();
            return;
        }
        if (p->m_replyInput) p->m_replyInput->setString("");
        p->m_comments.push_back(res.comment);
        p->m_idea.commentCount = std::max(res.commentCount, static_cast<int>(p->m_comments.size()));
        p->rebuildUI();
        if (p->m_onChanged) p->m_onChanged();
        PaimonNotify::show(tx("Respuesta publicada!", "Reply posted!"), NotificationIcon::Success);
    });
}

void IdeaDetailPopup::onDeleteIdea() {
    WeakRef<IdeaDetailPopup> self = this;
    geode::createQuickPopup(
        tx("Eliminar Idea", "Delete Idea"),
        tx("Esta accion eliminara la idea y todas sus respuestas permanentemente.",
           "This will permanently delete the idea and all its replies."),
        tx("Cancelar", "Cancel"),
        tx("Eliminar", "Delete"),
        [self](FLAlertLayer*, bool confirmed) {
            if (!confirmed) return;
            auto p = self.lock();
            if (!p || !p->getParent()) return;
            IdeasService::get().deleteIdea(p->m_idea.id, [self](IdeaDeleteResult const& res) {
                auto p2 = self.lock();
                if (!p2 || !p2->getParent()) return;
                if (!res.ok) {
                    PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
                    return;
                }
                PaimonNotify::show(tx("Idea eliminada", "Idea deleted"), NotificationIcon::Success);
                auto cb = p2->m_onChanged;
                p2->onClose(nullptr);
                if (cb) cb();
            });
        }
    );
}

void IdeaDetailPopup::onDeleteComment(std::string const& commentId) {
    WeakRef<IdeaDetailPopup> self = this;
    geode::createQuickPopup(
        tx("Eliminar Respuesta", "Delete Reply"),
        tx("Eliminar esta respuesta permanentemente?", "Delete this reply permanently?"),
        tx("Cancelar", "Cancel"),
        tx("Eliminar", "Delete"),
        [self, commentId](FLAlertLayer*, bool confirmed) {
            if (!confirmed) return;
            auto p = self.lock();
            if (!p || !p->getParent()) return;
            IdeasService::get().deleteComment(commentId, [self, commentId](IdeaDeleteResult const& res) {
                auto p2 = self.lock();
                if (!p2 || !p2->getParent()) return;
                if (!res.ok) {
                    PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
                    return;
                }
                std::erase_if(p2->m_comments, [&](IdeaComment const& c) { return c.id == commentId; });
                p2->m_idea.commentCount = std::max(0, res.commentCount);
                p2->rebuildUI();
                if (p2->m_onChanged) p2->m_onChanged();
                PaimonNotify::show(tx("Respuesta eliminada", "Reply deleted"), NotificationIcon::Success);
            });
        }
    );
}

} // namespace paimon::ideas
