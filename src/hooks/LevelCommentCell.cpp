#include "LevelCommentCell.hpp"

#include "../core/RuntimeLifecycle.hpp"
#include "../features/comment-cards/render/CommentCardRenderer.hpp"
#include "../features/info-suite/services/IdBadge.hpp"
#include "../framework/HookConventions.hpp"
#include "../utils/CommentTextSelector.hpp"
#include "../utils/FluidReveal.hpp"
#include "../utils/MainThreadDelay.hpp"
#include "../utils/SafeNodeHandle.hpp"
#include "../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/binding/CommentCell.hpp>
#include <Geode/binding/EmoteSprite.hpp>
#include <Geode/binding/GJComment.hpp>
#include <Geode/binding/InfoLayer.hpp>
#include <Geode/binding/ProfilePage.hpp>
#include <Geode/binding/SimplePlayer.hpp>
#include <Geode/binding/TextArea.hpp>
#include <Geode/modify/CommentCell.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::levelcomments {

namespace {

constexpr char const* kChromeId = "paimon-level-comment-chrome"_spr;
constexpr char const* kAvatarBgId = "paimon-level-comment-avatar-bg"_spr;
constexpr char const* kBaseScaleKey = "paimon-lc-base-scale"_spr;
constexpr char const* kChromeSizeKey = "paimon-lc-chrome-size"_spr;

bool containsLiveNode(CCNode* root, CCNode const* target) {
    if (!root || !target) return false;
    if (root == target) return true;
    if (!paimon::hasValidChildren(root)) return false;
    auto* children = root->getChildren();
    auto const count = children->count();
    for (unsigned int i = 0; i < count; ++i) {
        auto* raw = children->objectAtIndex(i);
        if (raw == static_cast<CCObject const*>(target)) return true;
        if (auto* child = typeinfo_cast<CCNode*>(raw)) {
            if (containsLiveNode(child, target)) return true;
        }
    }
    return false;
}

CCLabelBMFont* findLikeLabel(CommentCell* cell) {
    if (!cell || !cell->m_mainLayer) return nullptr;
    if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(cell->m_mainLayer->getChildByIDRecursive("likes-label"))) {
        return lbl;
    }
    if (cell->m_likeLabel && containsLiveNode(cell->m_mainLayer, cell->m_likeLabel)) {
        return typeinfo_cast<CCLabelBMFont*>(cell->m_likeLabel);
    }
    return nullptr;
}

CCNode* findBulkSelectToggler(CommentCell* cell) {
    if (!cell) return nullptr;
    if (cell->m_mainLayer) {
        if (auto* toggler = cell->m_mainLayer->getChildByIDRecursive("bulk-select-toggler")) {
            return toggler;
        }
    }
    if (cell->m_bulkSelectToggler && containsLiveNode(cell, cell->m_bulkSelectToggler)) {
        return typeinfo_cast<CCNode*>(cell->m_bulkSelectToggler);
    }
    return nullptr;
}

float getBaseScale(CCNode* node) {
    if (!node) return 1.f;
    if (auto* saved = typeinfo_cast<CCFloat*>(node->getUserObject(kBaseScaleKey))) {
        return saved->getValue();
    }
    float s = node->getScale();
    if (!std::isfinite(s) || s <= 0.01f) s = 1.f;
    node->setUserObject(kBaseScaleKey, CCFloat::create(s));
    return s;
}

CCRect boundsInSpace(CCNode* node, CCNode* space) {
    if (!node || !space) return CCRectZero;
    auto size = node->getContentSize();
    auto bl = space->convertToNodeSpace(node->convertToWorldSpace({0.f, 0.f}));
    auto tr = space->convertToNodeSpace(node->convertToWorldSpace({size.width, size.height}));
    auto br = space->convertToNodeSpace(node->convertToWorldSpace({size.width, 0.f}));
    auto tl = space->convertToNodeSpace(node->convertToWorldSpace({0.f, size.height}));
    float minX = std::min({bl.x, tr.x, br.x, tl.x});
    float maxX = std::max({bl.x, tr.x, br.x, tl.x});
    float minY = std::min({bl.y, tr.y, br.y, tl.y});
    float maxY = std::max({bl.y, tr.y, br.y, tl.y});
    return {minX, minY, maxX - minX, maxY - minY};
}

bool tightChildrenBoundsInSpace(CCNode* container, CCNode* space, CCRect& out) {
    if (!container || !space || !paimon::hasValidChildren(container)) return false;
    auto* children = container->getChildren();
    bool found = false;
    for (auto* child : CCArrayExt<CCNode*>(children)) {
        if (!child || !child->isVisible()) continue;
        auto b = boundsInSpace(child, space);
        if (b.size.width <= 0.1f && b.size.height <= 0.1f) continue;
        if (!found) {
            out = b;
            found = true;
        } else {
            float minX = std::min(out.getMinX(), b.getMinX());
            float minY = std::min(out.getMinY(), b.getMinY());
            float maxX = std::max(out.getMaxX(), b.getMaxX());
            float maxY = std::max(out.getMaxY(), b.getMaxY());
            out = {minX, minY, maxX - minX, maxY - minY};
        }
    }
    return found;
}

CCRect visualBoundsInSpace(CCNode* node, CCNode* space) {
    if (!node || !space) return CCRectZero;
    auto unionRect = [](CCRect& acc, bool& found, CCRect const& b) {
        if (b.size.width <= 0.1f && b.size.height <= 0.1f) return;
        if (!found) {
            acc = b;
            found = true;
        } else {
            float minX = std::min(acc.getMinX(), b.getMinX());
            float minY = std::min(acc.getMinY(), b.getMinY());
            float maxX = std::max(acc.getMaxX(), b.getMaxX());
            float maxY = std::max(acc.getMaxY(), b.getMaxY());
            acc = {minX, minY, maxX - minX, maxY - minY};
        }
    };
    if (auto* area = typeinfo_cast<TextArea*>(node)) {
        if (area->m_label) {
            bool found = false;
            CCRect acc = CCRectZero;
            if (area->m_label->m_lines &&
                area->m_label->m_lines->data && area->m_label->m_lines->data->arr &&
                area->m_label->m_lines->data->num > 0) {
                auto* lines = area->m_label->m_lines;
                auto const count = lines->count();
                for (unsigned int i = 0; i < count; ++i) {
                    auto* line = typeinfo_cast<CCLabelBMFont*>(lines->objectAtIndex(i));
                    if (!line || !line->isVisible()) continue;
                    unionRect(acc, found, boundsInSpace(line, space));
                }
            }
            if (paimon::hasValidChildren(area->m_label)) {
                auto* children = area->m_label->getChildren();
                auto const count = children->count();
                for (unsigned int i = 0; i < count; ++i) {
                    auto* child = typeinfo_cast<CCNode*>(children->objectAtIndex(i));
                    if (!child || !child->isVisible() || !typeinfo_cast<EmoteSprite*>(child)) continue;
                    unionRect(acc, found, boundsInSpace(child, space));
                }
            }
            if (found) return acc;
        }
    }
    if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(node)) {
        bool found = false;
        CCRect acc = CCRectZero;
        unionRect(acc, found, boundsInSpace(node, space));
        if (paimon::hasValidChildren(lbl)) {
            auto* children = lbl->getChildren();
            auto const count = children->count();
            for (unsigned int i = 0; i < count; ++i) {
                auto* child = typeinfo_cast<CCNode*>(children->objectAtIndex(i));
                if (!child || !child->isVisible() || !typeinfo_cast<EmoteSprite*>(child)) continue;
                unionRect(acc, found, boundsInSpace(child, space));
            }
        }
        if (found) return acc;
    }
    auto b = boundsInSpace(node, space);
    if (b.size.width > 0.5f && b.size.height > 0.5f) return b;
    CCRect childBounds = CCRectZero;
    if (tightChildrenBoundsInSpace(node, space, childBounds)) return childBounds;
    return b;
}

void moveNodeByCellDelta(CCNode* node, CommentCell* cell, CCPoint refCellPos, CCPoint targetCellPos) {
    if (!node || !cell) return;
    auto* parent = node->getParent();
    if (!parent) return;
    CCPoint curWorld = cell->convertToWorldSpace(refCellPos);
    CCPoint dstWorld = cell->convertToWorldSpace(targetCellPos);
    CCPoint curParent = parent->convertToNodeSpace(curWorld);
    CCPoint dstParent = parent->convertToNodeSpace(dstWorld);
    node->setPosition(node->getPosition() + (dstParent - curParent));
}

void placeNodeByBounds(CCNode* node, CommentCell* cell, CCPoint targetCellPos, CCPoint anchor) {
    if (!node || !cell || !node->getParent()) return;
    CCRect b = visualBoundsInSpace(node, cell);
    CCPoint ref{
        b.origin.x + b.size.width * anchor.x,
        b.origin.y + b.size.height * anchor.y
    };
    moveNodeByCellDelta(node, cell, ref, targetCellPos);
}

void placeContainerByChildrenBounds(CCNode* container, CommentCell* cell, CCPoint targetCellPos, CCPoint anchor) {
    if (!container || !cell || !container->getParent()) return;
    CCRect b = CCRectZero;
    if (!tightChildrenBoundsInSpace(container, cell, b)) {
        b = boundsInSpace(container, cell);
    }
    CCPoint ref{
        b.origin.x + b.size.width * anchor.x,
        b.origin.y + b.size.height * anchor.y
    };
    moveNodeByCellDelta(container, cell, ref, targetCellPos);
}

bool isChatFont(CCLabelBMFont* label) {
    if (!label) return false;
    char const* fnt = label->getFntFile();
    if (!fnt) return false;
    std::string_view sv(fnt);
    return sv.find("chatFont") != std::string_view::npos;
}

bool isDescendantOf(CCNode* node, CCNode* ancestor) {
    if (!node || !ancestor) return false;
    for (auto* p = node; p; p = p->getParent()) {
        if (p == ancestor) return true;
    }
    return false;
}

bool isInsideButtonSprite(CCNode* node) {
    for (auto* p = node ? node->getParent() : nullptr; p; p = p->getParent()) {
        if (typeinfo_cast<ButtonSprite*>(p)) return true;
    }
    return false;
}

bool isPercentageText(std::string_view text) {
    if (text.size() < 2 || text.size() > 5 || text.back() != '%') return false;
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(text[i]))) return false;
    }
    return true;
}

bool isDigitsOnly(std::string_view text) {
    if (text.empty()) return false;
    for (char c : text) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

TextArea* findCommentTextArea(CCNode* root) {
    if (!root) return nullptr;
    if (auto* a = typeinfo_cast<TextArea*>(root->getChildByID("comment-text-area-label"))) return a;
    if (auto* a = typeinfo_cast<TextArea*>(root->getChildByID("comment-text-area"))) return a;
    TextArea* best = nullptr;
    float bestArea = 0.f;
    std::function<void(CCNode*)> walk = [&](CCNode* n) {
        if (!n) return;
        if (auto* area = typeinfo_cast<TextArea*>(n)) {
            auto s = area->getScaledContentSize();
            float a = s.width * s.height;
            if (a > bestArea) {
                bestArea = a;
                best = area;
            }
        }
        if (paimon::hasValidChildren(n)) {
            for (auto* c : CCArrayExt<CCNode*>(n->getChildren())) walk(c);
        }
    };
    walk(root);
    return best;
}

CCNode* findFirstByIDs(CCNode* root, std::initializer_list<char const*> ids) {
    if (!root) return nullptr;
    for (auto const* id : ids) {
        if (auto* found = root->getChildByIDRecursive(id)) return found;
    }
    return nullptr;
}

SimplePlayer* findPlayerIcon(CCNode* root) {
    if (!root) return nullptr;
    if (auto* icon = typeinfo_cast<SimplePlayer*>(root->getChildByIDRecursive("player-icon"))) {
        return icon;
    }
    SimplePlayer* found = nullptr;
    std::function<void(CCNode*)> walk = [&](CCNode* n) {
        if (!n || found) return;
        if (auto* sp = typeinfo_cast<SimplePlayer*>(n)) {
            found = sp;
            return;
        }
        if (paimon::hasValidChildren(n)) {
            for (auto* c : CCArrayExt<CCNode*>(n->getChildren())) walk(c);
        }
    };
    walk(root);
    return found;
}

CCMenuItemSprite* findLevelIdButton(CommentCell* cell) {
    if (!cell || !cell->m_mainLayer) return nullptr;
    if (auto* btn = typeinfo_cast<CCMenuItemSprite*>(findFirstByIDs(cell->m_mainLayer, {
        "level-id-button", "go-to-level-button", "view-button", "level-button"
    }))) {
        return btn;
    }
    if (!cell->m_comment || !cell->m_comment->m_hasLevelID) return nullptr;
    std::string const expected = cell->m_comment->m_levelID > 0
        ? std::to_string(cell->m_comment->m_levelID)
        : std::string{};
    CCMenuItemSprite* found = nullptr;
    std::function<void(CCNode*)> walk = [&](CCNode* n) {
        if (!n || found) return;
        if (auto* item = typeinfo_cast<CCMenuItemSprite*>(n)) {
            if (auto* bs = typeinfo_cast<ButtonSprite*>(paimon::safeNormalImage(item))) {
                std::string text;
                if (bs->m_label && bs->m_label->getString()) text = bs->m_label->getString();
                else text = bs->m_caption;
                if ((!expected.empty() && text == expected) || isDigitsOnly(text)) {
                    found = item;
                    return;
                }
            }
        }
        if (paimon::hasValidChildren(n)) {
            for (auto* c : CCArrayExt<CCNode*>(n->getChildren())) walk(c);
        }
    };
    walk(cell->m_mainLayer);
    return found;
}

CCLabelBMFont* findPercentageLabel(
    CommentCell* cell,
    CCNode* textArea,
    CCNode* textLabel = nullptr,
    CCNode* emoteOverlay = nullptr
) {
    if (!cell || !cell->m_mainLayer) return nullptr;
    if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(cell->m_mainLayer->getChildByIDRecursive("percentage-label"))) {
        return lbl;
    }
    auto* likeLabel = findLikeLabel(cell);
    CCLabelBMFont* found = nullptr;
    std::function<void(CCNode*)> walk = [&](CCNode* n) {
        if (!n || !n->isVisible() || found) return;
        if (n == textArea || n == textLabel || n == emoteOverlay || isInsideButtonSprite(n)) return;
        if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(n)) {
            if (lbl != likeLabel && lbl->getString() && isChatFont(lbl) &&
                isPercentageText(lbl->getString())) {
                found = lbl;
                return;
            }
        }
        if (paimon::hasValidChildren(n)) {
            for (auto* c : CCArrayExt<CCNode*>(n->getChildren())) walk(c);
        }
    };
    walk(cell->m_mainLayer);
    return found;
}

CCLabelBMFont* findDateLabel(
    CommentCell* cell,
    CCNode* textArea,
    CCNode* textLabel = nullptr,
    CCNode* emoteOverlay = nullptr
) {
    if (!cell || !cell->m_mainLayer) return nullptr;
    if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(cell->m_mainLayer->getChildByIDRecursive("date-label"))) {
        return lbl;
    }
    auto* likeLabel = findLikeLabel(cell);
    std::string uploadDate = cell->m_comment ? std::string(cell->m_comment->m_uploadDate) : std::string{};
    std::string uploadDateAgo = uploadDate.empty() ? std::string{} : (uploadDate + " ago");
    CCLabelBMFont* found = nullptr;
    std::function<void(CCNode*)> walk = [&](CCNode* n) {
        if (!n || !n->isVisible() || found) return;
        if (n == textArea || n == textLabel || n == emoteOverlay || isInsideButtonSprite(n)) return;
        if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(n)) {
            if (lbl != likeLabel && lbl->getString() && isChatFont(lbl)) {
                std::string_view s(lbl->getString());
                if ((!uploadDate.empty() && (s == uploadDate || s == uploadDateAgo)) ||
                    s.find(" ago") != std::string_view::npos) {
                    found = lbl;
                    return;
                }
            }
        }
        if (paimon::hasValidChildren(n)) {
            for (auto* c : CCArrayExt<CCNode*>(n->getChildren())) walk(c);
        }
    };
    walk(cell->m_mainLayer);
    return found;
}

CCNode* findLikeButton(CommentCell* cell) {
    if (!cell || !cell->m_mainLayer) return nullptr;
    if (auto* btn = cell->m_mainLayer->getChildByIDRecursive("like-button")) return btn;
    if (cell->m_iconSprite && containsLiveNode(cell->m_mainLayer, cell->m_iconSprite)) {
        if (auto* iconNode = typeinfo_cast<CCNode*>(cell->m_iconSprite)) {
            for (auto* p = iconNode->getParent(); p && p != cell->m_mainLayer; p = p->getParent()) {
                if (auto* item = typeinfo_cast<CCMenuItem*>(p)) return item;
            }
        }
    }
    return nullptr;
}

CCNode* findDeleteButton(CommentCell* cell) {
    if (!cell || !cell->m_mainLayer) return nullptr;
    return cell->m_mainLayer->getChildByIDRecursive("delete-button");
}

CCNode* findMoreOptionsButton(CommentCell* cell) {
    if (!cell || !cell->m_mainLayer) return nullptr;
    return findFirstByIDs(cell->m_mainLayer, {
        "more-options-button", "options-button", "more-button", "menu-button"
    });
}

void capItemHeight(CCNode* item, float maxHeight) {
    if (!item) return;
    float base = getBaseScale(item);
    float rawH = item->getContentSize().height;
    if (rawH <= 1.f) {
        item->setScale(base);
        return;
    }
    float desired = std::min(base, maxHeight / rawH);
    item->setScale(std::max(0.15f, desired));
}

void applyAdaptiveToAllSmallDarkLabels(
    CommentCell* cell,
    CCNode* commentTextArea,
    CCNode* commentTextLabel,
    CCNode* emoteOverlay,
    CCLabelBMFont* dateLabel,
    CCLabelBMFont* pctLabel,
    CCLabelBMFont* idBadge,
    CCLabelBMFont* estDateBadge
) {
    applyAdaptiveSmallLabel(dateLabel);
    applyAdaptiveSmallLabel(pctLabel);
    applyAdaptiveSmallLabel(idBadge);
    applyAdaptiveSmallLabel(estDateBadge);

    if (!cell || !cell->m_mainLayer) return;

    auto* likeLabel = findLikeLabel(cell);
    std::function<void(CCNode*)> walk = [&](CCNode* node) {
        if (!node) return;
        if (node == commentTextArea || node == commentTextLabel || node == emoteOverlay) return;
        if (isInsideButtonSprite(node)) return;
        if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(node)) {
            if (lbl == likeLabel || lbl == dateLabel || lbl == pctLabel ||
                lbl == idBadge || lbl == estDateBadge) {
                return;
            }
            // Only convert small chatFont metadata labels that are dark/black in vanilla.
            auto const id = lbl->getID();
            bool const isUsername = (id == "username-label");
            if (!isUsername && isChatFont(lbl)) {
                auto const c = lbl->getColor();
                bool const isDark = (c.r <= 95 && c.g <= 95 && c.b <= 95);
                if (isDark) {
                    applyAdaptiveSmallLabel(lbl);
                }
            }
            return;
        }
        if (paimon::hasValidChildren(node)) {
            for (auto* child : CCArrayExt<CCNode*>(node->getChildren())) walk(child);
        }
    };
    walk(cell->m_mainLayer);
}

CCNode* ensureChrome(
    CommentCell* cell,
    paimon::commentcards::CardLayout const& card,
    bool compact,
    bool hasAvatar,
    CCPoint avatarCenter,
    float headerBandH
) {
    if (!cell) return nullptr;
    // Key encodes dimensions + mode + avatar presence so recycled cells refresh cleanly.
    std::string const sig = fmt::format("{:.1f}x{:.1f}:{}:{}:{:.1f},{:.1f}:{:.1f}",
        card.size.width, card.size.height, compact ? 1 : 0, hasAvatar ? 1 : 0, avatarCenter.x, avatarCenter.y, headerBandH);

    if (auto* existing = cell->getChildByID(kChromeId)) {
        if (auto* saved = typeinfo_cast<CCString*>(existing->getUserObject(kChromeSizeKey))) {
            if (sig == saved->getCString()) return existing;
        }
        existing->removeFromParent();
    }

    auto* chrome = CCNode::create();
    if (!chrome) return nullptr;
    chrome->setID(kChromeId);
    chrome->setPosition({0.f, 0.f});
    chrome->setContentSize(cell->getContentSize());
    chrome->setUserObject(kChromeSizeKey, CCString::create(sig));
    cell->addChild(chrome, -10);

    float const cardTop = card.origin.y + card.size.height;

    if (!compact) {
        // Native GD NineSlice header strip flush with the card top (zero cap folding / top gap).
        if (auto* headerBg = paimon::SpriteHelper::safeCreateNineSliceFromFile("square02b_001.png")) {
            headerBg->setID("paimon-level-comment-header-bg"_spr);
            headerBg->setContentSize({card.size.width, headerBandH});
            headerBg->setAnchorPoint({0.f, 1.f});
            headerBg->setPosition({card.origin.x, cardTop});
            headerBg->setColor({0, 0, 0});
            headerBg->setOpacity(56);
            chrome->addChild(headerBg, 0);
        }

        // Native GD NineSlice rounded well behind the player icon.
        if (hasAvatar) {
            constexpr float kAvatarBox = 20.f;
            if (auto* avatarBg = paimon::SpriteHelper::safeCreateNineSliceFromFile("square02b_001.png")) {
                avatarBg->setID(kAvatarBgId);
                avatarBg->setContentSize({kAvatarBox, kAvatarBox});
                avatarBg->setAnchorPoint({0.5f, 0.5f});
                avatarBg->setPosition(avatarCenter);
                avatarBg->setColor({0, 0, 0});
                avatarBg->setOpacity(85);
                chrome->addChild(avatarBg, 1);
            }
        }
    } else {
        // Render at 2x and scale 0.5 so NineSlice corner caps stay crisp at compact heights.
        if (auto* headerBg = paimon::SpriteHelper::safeCreateNineSliceFromFile("square02b_001.png")) {
            headerBg->setID("paimon-level-comment-header-bg"_spr);
            headerBg->setContentSize({card.size.width * 2.f, headerBandH * 2.f});
            headerBg->setScale(0.5f);
            headerBg->setAnchorPoint({0.f, 1.f});
            headerBg->setPosition({card.origin.x, cardTop});
            headerBg->setColor({0, 0, 0});
            headerBg->setOpacity(46);
            chrome->addChild(headerBg, 0);
        }

        if (hasAvatar) {
            if (auto* avatarBg = paimon::SpriteHelper::safeCreateNineSliceFromFile("square02b_001.png")) {
                avatarBg->setID(kAvatarBgId);
                avatarBg->setContentSize({23.f, 23.f});
                avatarBg->setScale(0.5f);
                avatarBg->setAnchorPoint({0.5f, 0.5f});
                avatarBg->setPosition(avatarCenter);
                avatarBg->setColor({0, 0, 0});
                avatarBg->setOpacity(75);
                chrome->addChild(avatarBg, 1);
            }
        }
    }

    return chrome;
}

void layoutRightHeaderCluster(
    CommentCell* cell,
    float& cursorR,
    float rowY,
    bool compact,
    CCNode* moreOptionsBtn,
    CCLabelBMFont* likeLabel,
    CCNode* likeBtn,
    CCNode* deleteBtn,
    CCNode* bulkToggler,
    CCNode* translateBtn,
    CCNode* usernameMenu,
    CCNode* levelIdBtn
) {
    float const iconH = compact ? 10.5f : 15.5f;
    float const delH = compact ? 9.5f : 13.5f;
    float const transH = compact ? 10.5f : 15.5f;
    float const gap = compact ? 4.f : 5.5f;

    auto placeRight = [&](CCNode* node, float maxH, float trailingGap) {
        if (!node || !node->getParent() || !node->isVisible()) return;
        capItemHeight(node, maxH);
        CCRect b = visualBoundsInSpace(node, cell);
        placeNodeByBounds(node, cell, {cursorR, rowY}, {1.f, 0.5f});
        cursorR -= std::max(b.size.width, 6.f) + trailingGap;
    };

    // Collect any unnamed extra action menu items sitting in the top-right action band
    // (for example GD 2.208+ "..." options button if node-ids didn't assign an ID).
    std::vector<CCMenuItem*> unnamedRightItems;
    if (!moreOptionsBtn || !deleteBtn) {
        float const likeX = (likeLabel && likeLabel->isVisible())
            ? boundsInSpace(likeLabel, cell).getMidX()
            : cell->getContentSize().width - 36.f;
        float const likeY = (likeLabel && likeLabel->isVisible())
            ? boundsInSpace(likeLabel, cell).getMidY()
            : rowY;

        std::function<void(CCNode*)> walk = [&](CCNode* n) {
            if (!n) return;
            if (n == usernameMenu || n == levelIdBtn || n == likeBtn || n == deleteBtn ||
                n == moreOptionsBtn || n == bulkToggler || n == translateBtn) return;
            if (auto* item = typeinfo_cast<CCMenuItem*>(n)) {
                if (item->getParent() && item->isVisible()) {
                    auto* sprItem = typeinfo_cast<CCMenuItemSprite*>(item);
                    auto* normalImg = paimon::safeNormalImage(sprItem);
                    bool const isLabelItem = sprItem &&
                        (typeinfo_cast<CCLabelBMFont*>(normalImg) != nullptr ||
                         typeinfo_cast<ButtonSprite*>(normalImg) != nullptr);
                    if (!isLabelItem) {
                        CCRect b = visualBoundsInSpace(item, cell);
                        bool const nearRow = std::abs(b.getMidY() - likeY) <= 18.f;
                        bool const onRight = b.getMidX() >= likeX - 75.f;
                        if (nearRow && onRight) {
                            unnamedRightItems.push_back(item);
                        }
                    }
                }
                return;
            }
            if (paimon::hasValidChildren(n)) {
                auto* ch = n->getChildren();
                auto const count = ch->count();
                for (unsigned int i = 0; i < count; ++i) {
                    if (auto* c = typeinfo_cast<CCNode*>(ch->objectAtIndex(i))) {
                        walk(c);
                    }
                }
            }
        };
        walk(cell->m_mainLayer);

        // Identify unnamed "..." button (to the right of likeLabel) and unnamed delete button (left of likeBtn).
        for (auto* item : unnamedRightItems) {
            CCRect b = visualBoundsInSpace(item, cell);
            if (!moreOptionsBtn && b.getMidX() > likeX + 2.f) {
                moreOptionsBtn = item;
            } else if (!deleteBtn && b.getMidX() < likeX - 10.f) {
                deleteBtn = item;
            }
        }
    }

    // 1. More options ("...") far right
    placeRight(moreOptionsBtn, compact ? 9.5f : 13.f, gap);

    // 2. Likes count
    if (likeLabel && likeLabel->isVisible()) {
        float base = getBaseScale(likeLabel);
        likeLabel->setScale(std::min(base, compact ? 0.34f : 0.48f));
        CCRect b = visualBoundsInSpace(likeLabel, cell);
        placeNodeByBounds(likeLabel, cell, {cursorR, rowY}, {1.f, 0.5f});
        cursorR -= b.size.width + 3.5f;
    }

    // 3. Like icon
    placeRight(likeBtn, iconH, gap + 1.5f);

    // 4. Delete ("X")
    placeRight(deleteBtn, delH, gap);

    // 5. Bulk select toggler
    placeRight(bulkToggler, iconH, gap);

    // 6. Translate button
    placeRight(translateBtn, transH, gap);
}

void layoutNormalCell(CommentCell* cell, paimon::commentcards::CardLayout const& card) {
    auto* mainLayer = cell->m_mainLayer;
    float const cardLeft = card.origin.x;
    float const cardRight = card.origin.x + card.size.width;
    float const cardTop = card.origin.y + card.size.height;
    float const cardBot = card.origin.y;

    float const padL = 8.f;
    float const padR = 8.f;
    float const headerY = cardTop - 12.25f;
    float const footerY = cardBot + 9.25f;
    float const bodyTop = cardTop - 26.5f;
    float const bodyBot = cardBot + 17.f;

    auto* playerIcon = findPlayerIcon(mainLayer);
    auto* usernameMenu = mainLayer->getChildByIDRecursive("username-menu");
    auto* levelIdBtn = findLevelIdButton(cell);
    auto* likeBtn = findLikeButton(cell);
    auto* deleteBtn = findDeleteButton(cell);
    auto* moreOptionsBtn = findMoreOptionsButton(cell);
    auto* bulkToggler = findBulkSelectToggler(cell);
    auto* likeLabel = findLikeLabel(cell);
    auto* translateBtn = cell->getChildByIDRecursive("paimon-comment-translator"_spr);

    auto* emoteOverlay = mainLayer->getChildByID("paimon-emote-overlay"_spr);
    auto* textArea = findCommentTextArea(mainLayer);
    auto* textLabel = mainLayer->getChildByID("comment-text-label");
    CCNode* activeText = (emoteOverlay && emoteOverlay->isVisible())
        ? emoteOverlay
        : (textArea && textArea->isVisible() ? static_cast<CCNode*>(textArea) : textLabel);

    auto* pctLabel = findPercentageLabel(cell, textArea, textLabel, emoteOverlay);
    auto* dateLabel = findDateLabel(cell, textArea, textLabel, emoteOverlay);
    auto* idBadge = typeinfo_cast<CCLabelBMFont*>(cell->getChildByID("info-suite-comment-id"_spr));
    auto* estDateBadge = typeinfo_cast<CCLabelBMFont*>(cell->getChildByID("info-suite-comment-date"_spr));

    // 1. Adaptive contrast on all small dark labels first.
    applyAdaptiveToAllSmallDarkLabels(
        cell, textArea, textLabel, emoteOverlay,
        dateLabel, pctLabel, idBadge, estDateBadge
    );

    // 2. Chrome (header band, divider, avatar frame, crisp border).
    bool const hasAvatar = playerIcon && playerIcon->isVisible();
    CCPoint const avatarCenter{cardLeft + padL + 10.f, headerY};
    ensureChrome(cell, card, false, hasAvatar, avatarCenter, 24.5f);

    // 3. Right header cluster (strictly ordered right-to-left, zero overlap).
    float cursorR = cardRight - padR;
    layoutRightHeaderCluster(
        cell, cursorR, headerY, false,
        moreOptionsBtn, likeLabel, likeBtn, deleteBtn, bulkToggler, translateBtn,
        usernameMenu, levelIdBtn
    );
    float const rightLimitX = cursorR - 2.f;

    // 4. Left header cluster (avatar + username-menu + badges + percentage).
    float cursorL = cardLeft + padL;
    if (hasAvatar) {
        float base = getBaseScale(playerIcon);
        float rawH = std::max(playerIcon->getContentSize().height, 30.f);
        float s = std::min(base, 16.5f / rawH);
        playerIcon->setScale(std::max(0.35f, s));
        placeNodeByBounds(playerIcon, cell, avatarCenter, {0.5f, 0.5f});
        cursorL += 24.5f;
    }

    bool const pctInsideUserMenu = pctLabel && usernameMenu && isDescendantOf(pctLabel, usernameMenu);
    if (pctLabel && pctLabel->isVisible()) {
        float base = getBaseScale(pctLabel);
        pctLabel->setScale(std::min(base, 0.56f));
    }

    float authorRightX = cursorL;
    if (usernameMenu && usernameMenu->isVisible()) {
        usernameMenu->setScale(getBaseScale(usernameMenu));
        if (auto* layout = typeinfo_cast<AxisLayout*>(usernameMenu->getLayout())) {
            layout->setGap(4.f);
            layout->setAxisAlignment(AxisAlignment::Start);
            layout->setCrossAxisAlignment(AxisAlignment::Center);
            layout->setAutoScale(false);
        }
        usernameMenu->updateLayout();

        CCRect uBounds = CCRectZero;
        if (!tightChildrenBoundsInSpace(usernameMenu, cell, uBounds)) {
            uBounds = boundsInSpace(usernameMenu, cell);
        }
        float const availW = std::max(54.f, rightLimitX - cursorL);
        if (uBounds.size.width > availW && uBounds.size.width > 1.f) {
            float factor = std::clamp(availW / uBounds.size.width, 0.52f, 1.f);
            usernameMenu->setScale(getBaseScale(usernameMenu) * factor);
        }
        placeContainerByChildrenBounds(usernameMenu, cell, {cursorL, headerY}, {0.f, 0.5f});

        if (tightChildrenBoundsInSpace(usernameMenu, cell, uBounds)) {
            authorRightX = uBounds.getMaxX();
        }
    }

    bool pctPlacedInFooter = false;
    if (pctLabel && pctLabel->isVisible() && !pctInsideUserMenu) {
        CCRect pb = visualBoundsInSpace(pctLabel, cell);
        if (authorRightX + 5.f + pb.size.width <= rightLimitX) {
            placeNodeByBounds(pctLabel, cell, {authorRightX + 5.f, headerY}, {0.f, 0.5f});
            authorRightX += 5.f + pb.size.width;
        } else {
            pctPlacedInFooter = true;
        }
    }

    // 5. Footer metadata bar (bottom-left: level ID pill + #commentID + overflow %; bottom-right: ~date + date-label).
    float footerL = cardLeft + padL;
    if (levelIdBtn && levelIdBtn->isVisible()) {
        capItemHeight(levelIdBtn, 13.f);
        placeNodeByBounds(levelIdBtn, cell, {footerL, footerY + 0.5f}, {0.f, 0.5f});
        CCRect lb = visualBoundsInSpace(levelIdBtn, cell);
        footerL += lb.size.width + 6.f;
    }

    if (pctPlacedInFooter && pctLabel && pctLabel->isVisible()) {
        placeNodeByBounds(pctLabel, cell, {footerL, footerY}, {0.f, 0.5f});
        CCRect pb = visualBoundsInSpace(pctLabel, cell);
        footerL += pb.size.width + 6.f;
    }

    if (idBadge && idBadge->isVisible()) {
        idBadge->setScale(0.35f);
        idBadge->setAnchorPoint({0.f, 0.5f});
        idBadge->setPosition({footerL, footerY});
        footerL += idBadge->getScaledContentSize().width + 6.f;
    }

    float footerR = cardRight - padR;
    if (dateLabel && dateLabel->isVisible()) {
        float base = getBaseScale(dateLabel);
        dateLabel->setScale(std::clamp(base, 0.42f, 0.52f));
        placeNodeByBounds(dateLabel, cell, {footerR, footerY}, {1.f, 0.5f});
        CCRect db = visualBoundsInSpace(dateLabel, cell);
        footerR -= db.size.width + 6.f;
    }

    if (estDateBadge) {
        estDateBadge->setScale(0.33f);
        float estW = estDateBadge->getScaledContentSize().width;
        if (paimon::info::idBadgesVisible() && footerR - estW >= footerL + 4.f) {
            estDateBadge->setVisible(true);
            estDateBadge->setAnchorPoint({1.f, 0.5f});
            estDateBadge->setPosition({footerR, footerY});
        } else {
            estDateBadge->setVisible(false);
        }
    }

    // 6. Comment body aligned cleanly inside [bodyBot, bodyTop].
    auto placeBodyNode = [&](CCNode* body) {
        if (!body) return;
        float base = getBaseScale(body);
        body->setScale(base);

        CCRect tb = visualBoundsInSpace(body, cell);
        float const maxBodyH = std::max(14.f, bodyTop - bodyBot);
        float const maxBodyW = std::max(80.f, (cardRight - padR) - (cardLeft + padL + 2.f));

        float fitFactor = 1.f;
        if (tb.size.height > maxBodyH && tb.size.height > 1.f) {
            fitFactor = std::min(fitFactor, maxBodyH / tb.size.height);
        }
        if (tb.size.width > maxBodyW && tb.size.width > 1.f) {
            fitFactor = std::min(fitFactor, maxBodyW / tb.size.width);
        }
        if (fitFactor < 0.999f) {
            body->setScale(std::max(base * 0.65f, base * fitFactor));
        }

        float const bodyMidY = (bodyBot + bodyTop) * 0.5f;
        placeNodeByBounds(body, cell, {cardLeft + padL + 2.f, bodyMidY}, {0.f, 0.5f});
    };

    if (activeText) placeBodyNode(activeText);
    if (textArea && textArea != activeText) placeBodyNode(textArea);
    if (auto* selector = typeinfo_cast<paimon::CommentTextSelector*>(mainLayer->getChildByID("paimon-text-selector"_spr))) {
        selector->invalidateLayout();
    }
}

void layoutCompactCell(CommentCell* cell, paimon::commentcards::CardLayout const& card) {
    auto* mainLayer = cell->m_mainLayer;
    float const cardLeft = card.origin.x;
    float const cardRight = card.origin.x + card.size.width;
    float const cardTop = card.origin.y + card.size.height;
    float const cardBot = card.origin.y;
    float const cardH = card.size.height;

    float const padL = 7.5f;
    float const padR = 7.f;
    float const headerBandH = std::clamp(cardH * 0.41f, 13.f, 16.5f);
    float const headerY = cardTop - headerBandH * 0.5f;
    float const bodyTop = cardTop - headerBandH - 1.f;
    float const bodyBot = cardBot + 1.5f;
    float const bodyMidY = (bodyBot + bodyTop) * 0.5f;

    auto* playerIcon = findPlayerIcon(mainLayer);
    auto* usernameMenu = mainLayer->getChildByIDRecursive("username-menu");
    auto* levelIdBtn = findLevelIdButton(cell);
    auto* likeBtn = findLikeButton(cell);
    auto* deleteBtn = findDeleteButton(cell);
    auto* moreOptionsBtn = findMoreOptionsButton(cell);
    auto* bulkToggler = findBulkSelectToggler(cell);
    auto* likeLabel = findLikeLabel(cell);
    auto* translateBtn = cell->getChildByIDRecursive("paimon-comment-translator"_spr);

    auto* emoteOverlay = mainLayer->getChildByID("paimon-emote-overlay"_spr);
    auto* textArea = findCommentTextArea(mainLayer);
    auto* textLabel = mainLayer->getChildByID("comment-text-label");
    CCNode* activeText = (emoteOverlay && emoteOverlay->isVisible())
        ? emoteOverlay
        : (textLabel && textLabel->isVisible() ? textLabel : static_cast<CCNode*>(textArea));

    auto* pctLabel = findPercentageLabel(cell, textArea, textLabel, emoteOverlay);
    auto* dateLabel = findDateLabel(cell, textArea, textLabel, emoteOverlay);
    auto* idBadge = typeinfo_cast<CCLabelBMFont*>(cell->getChildByID("info-suite-comment-id"_spr));
    auto* estDateBadge = typeinfo_cast<CCLabelBMFont*>(cell->getChildByID("info-suite-comment-date"_spr));

    applyAdaptiveToAllSmallDarkLabels(
        cell, textArea, textLabel, emoteOverlay,
        dateLabel, pctLabel, idBadge, estDateBadge
    );

    bool const hasAvatar = playerIcon && playerIcon->isVisible();
    bool const iconInsideUserMenu = hasAvatar && usernameMenu && isDescendantOf(playerIcon, usernameMenu);
    CCPoint const avatarCenter{cardLeft + padL + 5.75f, headerY};
    ensureChrome(cell, card, true, hasAvatar && !iconInsideUserMenu, avatarCenter, headerBandH);

    // Top-right action cluster (plus optional level ID pill sitting immediately to its left).
    float cursorR = cardRight - padR;
    layoutRightHeaderCluster(
        cell, cursorR, headerY, true,
        moreOptionsBtn, likeLabel, likeBtn, deleteBtn, bulkToggler, translateBtn,
        usernameMenu, levelIdBtn
    );
    if (levelIdBtn && levelIdBtn->isVisible()) {
        capItemHeight(levelIdBtn, 10.5f);
        placeNodeByBounds(levelIdBtn, cell, {cursorR, headerY}, {1.f, 0.5f});
        CCRect lb = visualBoundsInSpace(levelIdBtn, cell);
        cursorR -= std::max(lb.size.width, 8.f) + 5.f;
    }
    float const rightLimitX = cursorR - 3.f;

    // Top-left author cluster (mini avatar + username/badges + % + optional #id / ~date).
    float cursorL = cardLeft + padL;
    if (hasAvatar) {
        float base = getBaseScale(playerIcon);
        float rawH = std::max(playerIcon->getContentSize().height, 30.f);
        float s = std::min(base, 10.5f / rawH);
        playerIcon->setScale(std::max(0.24f, s));
        if (!iconInsideUserMenu) {
            placeNodeByBounds(playerIcon, cell, avatarCenter, {0.5f, 0.5f});
            cursorL += 14.5f;
        }
    }

    bool const pctInsideUserMenu = pctLabel && usernameMenu && isDescendantOf(pctLabel, usernameMenu);
    if (pctLabel && pctLabel->isVisible()) {
        float base = getBaseScale(pctLabel);
        pctLabel->setScale(std::min(base, 0.44f));
    }

    float authorRightX = cursorL;
    if (usernameMenu && usernameMenu->isVisible()) {
        usernameMenu->setScale(getBaseScale(usernameMenu));
        if (auto* layout = typeinfo_cast<AxisLayout*>(usernameMenu->getLayout())) {
            layout->setGap(3.f);
            layout->setAxisAlignment(AxisAlignment::Start);
            layout->setCrossAxisAlignment(AxisAlignment::Center);
            layout->setAutoScale(false);
        }
        usernameMenu->updateLayout();

        CCRect uBounds = CCRectZero;
        if (!tightChildrenBoundsInSpace(usernameMenu, cell, uBounds)) {
            uBounds = boundsInSpace(usernameMenu, cell);
        }
        float const availW = std::max(44.f, rightLimitX - cursorL);
        float const maxHeaderH = headerBandH - 2.f;
        float factor = 1.f;
        if (uBounds.size.width > availW && uBounds.size.width > 1.f) {
            factor = std::min(factor, availW / uBounds.size.width);
        }
        if (uBounds.size.height > maxHeaderH && uBounds.size.height > 1.f) {
            factor = std::min(factor, maxHeaderH / uBounds.size.height);
        }
        if (factor < 0.999f) {
            usernameMenu->setScale(getBaseScale(usernameMenu) * std::clamp(factor, 0.40f, 1.f));
        }
        placeContainerByChildrenBounds(usernameMenu, cell, {cursorL, headerY}, {0.f, 0.5f});

        if (tightChildrenBoundsInSpace(usernameMenu, cell, uBounds)) {
            authorRightX = uBounds.getMaxX();
        }
    }

    bool pctOverflow = false;
    if (pctLabel && pctLabel->isVisible() && !pctInsideUserMenu) {
        CCRect pb = visualBoundsInSpace(pctLabel, cell);
        if (authorRightX + 4.f + pb.size.width <= rightLimitX) {
            placeNodeByBounds(pctLabel, cell, {authorRightX + 4.f, headerY}, {0.f, 0.5f});
            authorRightX += 4.f + pb.size.width;
        } else {
            pctOverflow = true;
        }
    }

    if (idBadge) {
        idBadge->setScale(0.28f);
        float const idW = idBadge->getScaledContentSize().width;
        if (paimon::info::idBadgesVisible() && authorRightX + 6.f + idW <= rightLimitX - 2.f) {
            idBadge->setVisible(true);
            idBadge->setAnchorPoint({0.f, 0.5f});
            idBadge->setPosition({authorRightX + 6.f, headerY});
            authorRightX += 6.f + idW;
        } else {
            idBadge->setVisible(false);
        }
    }

    if (estDateBadge) {
        estDateBadge->setScale(0.27f);
        float const estW = estDateBadge->getScaledContentSize().width;
        if (paimon::info::idBadgesVisible() && (rightLimitX - 2.f) - estW >= authorRightX + 6.f) {
            estDateBadge->setVisible(true);
            estDateBadge->setAnchorPoint({1.f, 0.5f});
            estDateBadge->setPosition({rightLimitX - 2.f, headerY});
        } else {
            estDateBadge->setVisible(false);
        }
    }

    // Bottom body band: date (and overflow %) pinned right, single-line comment fitted left.
    float bodyRight = cardRight - padR;
    if (dateLabel && dateLabel->isVisible()) {
        float base = getBaseScale(dateLabel);
        dateLabel->setScale(std::clamp(base, 0.34f, 0.40f));
        placeNodeByBounds(dateLabel, cell, {bodyRight, bodyMidY}, {1.f, 0.5f});
        CCRect db = visualBoundsInSpace(dateLabel, cell);
        bodyRight -= db.size.width + 7.f;
    }

    if (pctOverflow && pctLabel && pctLabel->isVisible()) {
        placeNodeByBounds(pctLabel, cell, {bodyRight, bodyMidY}, {1.f, 0.5f});
        CCRect pb = visualBoundsInSpace(pctLabel, cell);
        bodyRight -= pb.size.width + 5.f;
    }

    float const bodyLeft = cardLeft + padL + 0.5f;
    float const maxBodyW = std::max(60.f, bodyRight - bodyLeft);
    float const maxBodyH = std::max(11.f, bodyTop - bodyBot);

    auto placeCompactBody = [&](CCNode* body) {
        if (!body) return;
        float base = getBaseScale(body);
        body->setScale(base);

        CCRect tb = visualBoundsInSpace(body, cell);
        float fitFactor = 1.f;
        if (tb.size.height > maxBodyH && tb.size.height > 1.f) {
            fitFactor = std::min(fitFactor, maxBodyH / tb.size.height);
        }
        if (tb.size.width > maxBodyW && tb.size.width > 1.f) {
            fitFactor = std::min(fitFactor, maxBodyW / tb.size.width);
        }
        if (fitFactor < 0.999f) {
            body->setScale(std::max(0.15f, base * fitFactor));
        }

        placeNodeByBounds(body, cell, {bodyLeft, bodyMidY}, {0.f, 0.5f});
    };

    if (activeText) placeCompactBody(activeText);
    if (textLabel && textLabel != activeText) placeCompactBody(textLabel);
    if (textArea && textArea != activeText) placeCompactBody(textArea);
    if (auto* selector = typeinfo_cast<paimon::CommentTextSelector*>(mainLayer->getChildByID("paimon-text-selector"_spr))) {
        selector->invalidateLayout();
    }
}

void applyLayoutInternal(CommentCell* cell, int retries) {
    if (!cell || isProfileComment(cell) || !cell->m_comment || !cell->m_mainLayer) return;
    if (cell->m_comment->m_commentDeleted) {
        if (auto* chrome = cell->getChildByID(kChromeId)) {
            chrome->removeFromParent();
        }
        return;
    }
    if (paimon::isRuntimeShuttingDown()) return;

    auto size = cell->getContentSize();
    if (size.width < 40.f || size.height < 18.f) {
        if (retries <= 0) return;
        paimon::SafeNodeHandle<CommentCell> weak(cell);
        paimon::scheduleMainThreadDelay(0.05f, [weak, retries] {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto ref = weak.lock()) {
                if (ref->getParent()) {
                    applyLayoutInternal(ref.data(), retries - 1);
                }
            }
        });
        return;
    }

    auto card = paimon::commentcards::layoutForCell(size);
    bool const compact = cell->m_compactMode || size.height < 54.f;
    if (compact) {
        layoutCompactCell(cell, card);
    } else {
        layoutNormalCell(cell, card);
    }
}

} // namespace

bool isProfileComment(CommentCell* cell) {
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

void applyAdaptiveSmallLabel(CCLabelBMFont* label) {
    if (!label) return;
    // Match LevelCell's adaptive contrast: premultiplied white glyphs with
    // difference/inversion blending automatically adapt to any background color.
    if (label->isOpacityModifyRGB()) {
        label->setColor({255, 255, 255});
        label->setOpacity(255);
        label->setBlendFunc({GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_COLOR});
    } else {
        label->setColor({235, 240, 252});
        label->setOpacity(225);
    }

    // Keep FluidReveal from fading the label back down to GD's lower vanilla opacity.
    if (label->getActionByTag(paimon::fluid::detail::kFadeActionTag)) {
        GLubyte const targetOp = label->isOpacityModifyRGB() ? 255 : 225;
        auto const revealKey = Mod::get()->getID() + "/reveal-opacity";
        label->setUserObject(revealKey, CCInteger::create(targetOp));
        label->stopActionByTag(paimon::fluid::detail::kFadeActionTag);
        if (paimon::ui::motionEnabled()) {
            label->setOpacity(0);
            auto* action = CCEaseSineOut::create(
                CCFadeTo::create(paimon::ui::motionDuration(0.14f), targetOp));
            action->setTag(paimon::fluid::detail::kFadeActionTag);
            label->runAction(action);
        } else {
            label->setOpacity(targetOp);
        }
    }
}

void applyLayout(CommentCell* cell) {
    applyLayoutInternal(cell, 2);
}

} // namespace paimon::levelcomments

class $modify(PaimonLevelCommentCell, CommentCell) {
    static void onModify(auto& self) {
        // Run after geode.node-ids, BadgeHooks, CommentCellTranslator, InfoSuite, and FadeIn.
        paimon::hooks::setPostPriority(self, "CommentCell::loadFromComment", geode::Priority::VeryLate);
#if !defined(GEODE_IS_IOS)
        paimon::hooks::veryLatePost(self, "CommentCell::updateLabelValues");
#endif
    }

    $override
    void loadFromComment(GJComment* comment) {
        CommentCell::loadFromComment(comment);
        if (!comment || comment->m_commentDeleted || paimon::levelcomments::isProfileComment(this)) {
            if (auto* chrome = this->getChildByID("paimon-level-comment-chrome"_spr)) {
                chrome->removeFromParent();
            }
            return;
        }
        paimon::levelcomments::applyLayout(this);
    }

#if !defined(GEODE_IS_IOS)
    $override
    void updateLabelValues() {
        CommentCell::updateLabelValues();
        if (!m_comment || m_comment->m_commentDeleted || paimon::levelcomments::isProfileComment(this)) {
            if (auto* chrome = this->getChildByID("paimon-level-comment-chrome"_spr)) {
                chrome->removeFromParent();
            }
            return;
        }
        paimon::levelcomments::applyLayout(this);
    }
#endif
};
