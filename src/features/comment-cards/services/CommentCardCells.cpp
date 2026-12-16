#include "CommentCardCells.hpp"

#include "CommentCardStore.hpp"
#include "../render/CommentCardRenderer.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/NodeEvent.hpp>
#include <Geode/binding/CommentCell.hpp>
#include <Geode/binding/GJComment.hpp>
#include <Geode/binding/InfoLayer.hpp>
#include <Geode/binding/ProfilePage.hpp>

using namespace geode::prelude;

namespace paimon::commentcards {

namespace {

bool isProfileCommentCell(CommentCell* cell) {
    if (!cell) return true;
    // Check nearest owning layer first: comment history InfoLayer is opened as a
    // child of ProfilePage, so encountering InfoLayer means it is a level comment.
    for (auto* p = cell->getParent(); p; p = p->getParent()) {
        if (typeinfo_cast<InfoLayer*>(p)) return false;
        if (typeinfo_cast<ProfilePage*>(p)) return true;
    }
    if (cell->m_accountComment) return true;
    if (cell->m_comment && cell->m_comment->m_levelID == 0 && !cell->m_comment->m_hasLevelID) {
        return true;
    }
    return false;
}

constexpr char const* kPanelId = "paimon-comment-bg-panel"_spr;
constexpr char const* kCardId = "paimon-comment-bg-clip"_spr;
constexpr char const* kStateId = "paimon-comment-card-state"_spr;
constexpr char const* kHooksKey = "paimon-comment-card-hooks"_spr;
constexpr int kHideTicks = 6;

bool isDirectLiveChild(CCNode* parent, CCNode const* target) {
    if (!parent || !target) return false;
    if (auto* children = parent->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            if (child == target) return true;
        }
    }
    return false;
}

// per-cell bookkeeping. a child node rather than fields on the hook so it travels
// with the cell and can run its own short timer.
class CardCellState : public CCNode {
public:
    static CardCellState* create() {
        auto* state = new CardCellState();
        if (state->init()) {
            state->autorelease();
            return state;
        }
        delete state;
        return nullptr;
    }

    int token = 0;
    // left the scene: its panel and card were dropped and come back on enter.
    bool detached = false;
    geode::Ref<CCNode> panel;
    geode::Ref<CCNode> card;
    std::vector<geode::WeakRef<CCNode>> hiddenNodes;

    void hideNode(CCNode* node) {
        if (!node) return;
        for (auto const& weak : hiddenNodes) {
            if (weak.lock().data() == node) return;
        }
        if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node)) rgba->setOpacity(0);
        node->setVisible(false);
        hiddenNodes.emplace_back(node);
    }

    void restoreHiddenNodes() {
        for (auto const& weak : hiddenNodes) {
            if (auto node = weak.lock()) {
                if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node.data())) rgba->setOpacity(255);
                node->setVisible(true);
            }
        }
        hiddenNodes.clear();
    }

    void clear() {
        ++token;
        if (panel) panel->removeFromParent();
        if (card) card->removeFromParent();
        panel = nullptr;
        card = nullptr;
        restoreHiddenNodes();
        this->unschedule(schedule_selector(CardCellState::hideTick));
    }

    // gd restores its brown background in updateBGColor() for a few frames.
    void startHiding() {
        m_ticks = 0;
        this->unschedule(schedule_selector(CardCellState::hideTick));
        this->schedule(schedule_selector(CardCellState::hideTick), 0.2f);
    }

private:
    int m_ticks = 0;

    void hideTick(float) {
        auto* cell = typeinfo_cast<CommentCell*>(this->getParent());
        if (!cell || !(panel || card) || ++m_ticks > kHideTicks) {
            this->unschedule(schedule_selector(CardCellState::hideTick));
            return;
        }
        if (cell->m_backgroundLayer && isDirectLiveChild(cell, cell->m_backgroundLayer) && cell->m_backgroundLayer->isVisible()) {
            cell->m_backgroundLayer->setVisible(false);
        }
    }
};

CardCellState* findState(CommentCell* cell) {
    return cell ? typeinfo_cast<CardCellState*>(cell->getChildByID(kStateId)) : nullptr;
}

void hideVanillaBackgrounds(CommentCell* cell, CardCellState* state) {
    auto hide = [state](auto const& self, CCNode* node) -> void {
        auto* children = node ? node->getChildren() : nullptr;
        if (!children) return;
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            if (!child) continue;
            if (child->getID().view().find("paimon-") != std::string_view::npos) continue;
            if (typeinfo_cast<CCLayerColor*>(child) || typeinfo_cast<CCScale9Sprite*>(child)) {
                if (state) state->hideNode(child);
                else child->setVisible(false);
                continue;
            }
            if (typeinfo_cast<CCMenu*>(child)) continue;
            self(self, child);
        }
    };
    hide(hide, cell);
    if (cell->m_backgroundLayer && isDirectLiveChild(cell, cell->m_backgroundLayer)) {
        if (state) state->hideNode(cell->m_backgroundLayer);
        else cell->m_backgroundLayer->setVisible(false);
    }
}

bool tooSmall(CCSize size) {
    return size.width < 40.f || size.height < 18.f;
}

void onCellExit(CommentCell* cell);
void onCellEnter(CommentCell* cell);

CardCellState* ensureState(CommentCell* cell) {
    if (auto* state = findState(cell)) return state;
    auto* state = CardCellState::create();
    if (!state) return nullptr;
    state->setID(kStateId);
    cell->addChild(state, -100);
    if (!cell->getUserObject(kHooksKey)) {
        cell->setUserObject(kHooksKey, CCBool::create(true));
        // the listeners live on the cell, so the raw pointer never outlives it.
        cell->addOnExitCallback([cell] {
            onCellExit(cell);
            return false;
        });
        cell->addOnEnterCallback([cell] {
            onCellEnter(cell);
            return false;
        });
    }
    return state;
}

bool installPanel(CommentCell* cell, CardCellState* state) {
    auto size = cell->getContentSize();
    if (tooSmall(size)) return false;
    auto* panel = makeDefaultPanel(layoutForCell(size));
    if (!panel) return false;
    panel->setZOrder(-12);
    panel->setID(kPanelId);
    // the redesigned profile draws its own panel and hides this one.
    if (cell->getChildByID("paimon-rd-comment-panel"_spr)) panel->setVisible(false);
    cell->addChild(panel);
    state->panel = panel;
    hideVanillaBackgrounds(cell, state);
    state->startHiding();
    return true;
}

void placeCard(CommentCell* cell, CardCellState* state, CommentCardNode* card) {
    if (state->card) state->card->removeFromParent();
    if (state->panel) state->panel->removeFromParent();
    state->panel = nullptr;
    card->setZOrder(-13);
    card->setID(kCardId);
    cell->addChild(card);
    state->card = card;
    hideVanillaBackgrounds(cell, state);
    state->startHiding();
}

bool stillShowing(CommentCell* cell, CardCellState* state, int token, int accountID) {
    return cell && cell->getParent() && !isProfileCommentCell(cell) && state && state->token == token
        && cell->m_comment && !cell->m_comment->m_commentDeleted
        && cell->m_comment->m_accountID == accountID && findState(cell) == state;
}

void applyStyle(CommentCell* cell, CardCellState* state, CommentCardStyle style, int retries) {
    auto size = cell->getContentSize();
    int token = state->token;
    int accountID = cell->m_comment ? cell->m_comment->m_accountID : 0;
    if (tooSmall(size)) {
        // a cell can be sized after loadFromComment; try again shortly.
        if (retries <= 0) return;
        paimon::SafeNodeHandle<CommentCell> weak(cell);
        paimon::scheduleMainThreadDelay(0.05f, [weak, token, accountID, style, retries] {
            auto ref = weak.lock();
            auto* cell = ref.data();
            auto* state = findState(cell);
            if (!stillShowing(cell, state, token, accountID)) return;
            applyStyle(cell, state, style, retries - 1);
        });
        return;
    }

    if (prefs::readable()) style = readableStyle(style);
    auto layout = layoutForCell(size);
    auto* card = CommentCardNode::create(style, layout.size, layout.radius, prefs::motion());
    if (!card) return;
    card->setPosition(layout.origin);
    if (!card->needsImage()) {
        placeCard(cell, state, card);
        return;
    }

    // the dark panel stays until the image is ready, so nothing flashes while scrolling.
    geode::Ref<CommentCardNode> cardRef = card;
    paimon::SafeNodeHandle<CommentCell> weak(cell);
    std::string username = cell->m_comment ? std::string(cell->m_comment->m_userName) : "";
    loadCardImage(style, accountID, username, layout.size, false, [weak, token, accountID, cardRef](CCNode* image) {
        if (paimon::isRuntimeShuttingDown() || !image) return;
        auto ref = weak.lock();
        auto* cell = ref.data();
        auto* state = findState(cell);
        if (!stillShowing(cell, state, token, accountID)) return;
        cardRef->setImage(image);
        placeCard(cell, state, cardRef.data());
    });
}

void attach(CommentCell* cell, CardCellState* state) {
    state->clear();
    state->detached = false;
    int token = state->token;

    // Custom comment card backgrounds only appear on level comments, never on profile posts.
    if (isProfileCommentCell(cell)) return;

    auto* comment = cell->m_comment;
    if (!comment || comment->m_commentDeleted || comment->m_accountID <= 0) return;
    int accountID = comment->m_accountID;
    if (accountID != ownAccountID() && !prefs::showOthers()) return;

    if (!installPanel(cell, state)) {
        paimon::SafeNodeHandle<CommentCell> weak(cell);
        paimon::scheduleMainThreadDelay(0.05f, [weak, token] {
            auto ref = weak.lock();
            auto* cell = ref.data();
            auto* state = findState(cell);
            if (!cell || !cell->getParent() || !state || state->token != token || state->panel || state->card) return;
            installPanel(cell, state);
        });
    }

    paimon::SafeNodeHandle<CommentCell> weak(cell);
    CommentCardStore::get().request(accountID, [weak, token, accountID](std::optional<CommentCardStyle> const& style) {
        if (paimon::isRuntimeShuttingDown() || !style || style->type == CardType::None) return;
        auto ref = weak.lock();
        auto* cell = ref.data();
        auto* state = findState(cell);
        if (!stillShowing(cell, state, token, accountID)) return;
        applyStyle(cell, state, *style, 2);
    });
}

void onCellExit(CommentCell* cell) {
    auto* state = findState(cell);
    if (!state) return;
    state->clear();
    state->detached = true;
}

void onCellEnter(CommentCell* cell) {
    auto* state = findState(cell);
    if (!state || !state->detached || !cell->m_comment || cell->m_comment->m_commentDeleted) return;
    attach(cell, state);
}

void collectCells(CCNode* node, int accountID, std::vector<geode::Ref<CommentCell>>& out) {
    auto* children = node ? node->getChildren() : nullptr;
    if (!children) return;
    for (auto* child : CCArrayExt<CCNode*>(children)) {
        if (auto* cell = typeinfo_cast<CommentCell*>(child)) {
            if (!isProfileCommentCell(cell) && cell->m_comment && !cell->m_comment->m_commentDeleted
                && (accountID == 0 || cell->m_comment->m_accountID == accountID)) {
                out.emplace_back(cell);
            }
            continue;
        }
        collectCells(child, accountID, out);
    }
}

} // namespace

void resetCell(CommentCell* cell) {
    if (auto* state = findState(cell)) state->clear();
    if (cell) cell->setUserObject("paimon-comment-bgs-hidden"_spr, nullptr);
}

void attachToCell(CommentCell* cell) {
    if (!cell) return;
    if (auto* state = ensureState(cell)) attach(cell, state);
}

void refreshVisibleCells(int accountID) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    std::vector<geode::Ref<CommentCell>> cells;
    collectCells(scene, accountID, cells);
    for (auto& cell : cells) {
        if (cell->m_comment && cell->m_comment->m_accountID > 0) {
            // a fresh answer for the author, then the same path as a new cell.
            attachToCell(cell.data());
        }
    }
}

} // namespace paimon::commentcards
