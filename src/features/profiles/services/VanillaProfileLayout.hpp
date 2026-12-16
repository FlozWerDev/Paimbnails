#pragma once

#include "../../../core/Settings.hpp"
#include "../../../framework/compat/SceneLocators.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJCommentListLayer.hpp>
#include <Geode/ui/Layout.hpp>
#include <Geode/ui/SimpleAxisLayout.hpp>
#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace paimon::profiles {

struct VanillaPopupBox {
    cocos2d::CCPoint center{284.f, 160.f};
    cocos2d::CCSize size{440.f, 290.f};

    float left() const { return center.x - size.width * 0.5f; }
    float right() const { return center.x + size.width * 0.5f; }
    float bottom() const { return center.y - size.height * 0.5f; }
    float top() const { return center.y + size.height * 0.5f; }
};

inline VanillaPopupBox vanillaPopupBox(cocos2d::CCNode* mainLayer, cocos2d::CCSize hint = {0.f, 0.f}) {
    using namespace cocos2d;
    VanillaPopupBox box;
    if (auto* dir = CCDirector::get()) {
        auto win = dir->getWinSize();
        box.center = CCPoint{win.width * 0.5f, win.height * 0.5f};
    }
    if (mainLayer) {
        auto geo = paimon::compat::InfoLayerLocator::findPopupGeometry(mainLayer);
        if (geo.found && geo.size.width > 100.f && geo.size.height > 100.f) {
            box.center = geo.center;
            box.size = geo.size;
        }
    }
    if (hint.width > 100.f && hint.height > 100.f) {
        box.size = hint;
    }
    return box;
}

inline cocos2d::CCSize vanillaPopupSize(cocos2d::CCNode* mainLayer, cocos2d::CCSize hint = {0.f, 0.f}) {
    return vanillaPopupBox(mainLayer, hint).size;
}

inline cocos2d::CCRect boundsInLayer(cocos2d::CCNode* node, cocos2d::CCNode* layer) {
    using namespace cocos2d;
    if (!node || !layer) return CCRectZero;
    auto size = node->getContentSize();
    auto bl = layer->convertToNodeSpace(node->convertToWorldSpace({0.f, 0.f}));
    auto tr = layer->convertToNodeSpace(node->convertToWorldSpace({size.width, size.height}));
    auto br = layer->convertToNodeSpace(node->convertToWorldSpace({size.width, 0.f}));
    auto tl = layer->convertToNodeSpace(node->convertToWorldSpace({0.f, size.height}));
    float minX = std::min({bl.x, tr.x, br.x, tl.x});
    float maxX = std::max({bl.x, tr.x, br.x, tl.x});
    float minY = std::min({bl.y, tr.y, br.y, tl.y});
    float maxY = std::max({bl.y, tr.y, br.y, tl.y});
    return {minX, minY, maxX - minX, maxY - minY};
}

inline void moveNodeCenterInLayer(cocos2d::CCNode* node, cocos2d::CCNode* layer, cocos2d::CCPoint targetCenter) {
    using namespace cocos2d;
    if (!node || !layer || !node->getParent()) return;
    auto b = boundsInLayer(node, layer);
    CCPoint curCenter{b.getMidX(), b.getMidY()};
    CCPoint curWorld = layer->convertToWorldSpace(curCenter);
    CCPoint dstWorld = layer->convertToWorldSpace(targetCenter);
    auto* parent = node->getParent();
    node->setPosition(node->getPosition() + (parent->convertToNodeSpace(dstWorld) - parent->convertToNodeSpace(curWorld)));
}

inline float vanillaIconBarBottomY(cocos2d::CCNode* mainLayer, VanillaPopupBox const& pop) {
    if (mainLayer) {
        for (char const* id : {"icon-background", "player-menu"}) {
            if (auto* node = mainLayer->getChildByID(id)) {
                if (!node->isVisible()) continue;
                auto b = boundsInLayer(node, mainLayer);
                if (b.size.height > 10.f) return b.getMinY();
            }
        }
    }
    return pop.center.y + 12.f;
}

inline void vanillaCommentListHorizontalBounds(
    cocos2d::CCNode* mainLayer, VanillaPopupBox const& pop, float& outLeft, float& outRight
) {
    using namespace geode::prelude;
    outLeft = pop.left() + 50.f;
    outRight = pop.right() - 50.f;
    if (!mainLayer) return;
    if (auto* list = mainLayer->getChildByType<GJCommentListLayer>(0)) {
        if (list->isVisible()) {
            auto b = boundsInLayer(list, mainLayer);
            if (b.size.width > 120.f) {
                outLeft = b.getMinX();
                outRight = b.getMaxX();
            }
        }
    }
}

inline void configureCompactAxisLayout(cocos2d::CCNode* menu, float gap, bool allowAutoScale = true) {
    using namespace geode::prelude;
    if (!menu) return;
    if (auto* axis = typeinfo_cast<AxisLayout*>(menu->getLayout())) {
        axis->ignoreInvisibleChildren(true);
        axis->setGrowCrossAxis(false);
        if (allowAutoScale) axis->setAutoScale(true);
        if (gap >= 0.f) axis->setGap(gap);
    } else if (auto* simple = typeinfo_cast<SimpleAxisLayout*>(menu->getLayout())) {
        simple->ignoreInvisibleChildren(true);
        if (gap >= 0.f) simple->setGap(gap);
    }
}

inline void configureVerticalRail(
    cocos2d::CCMenu* menu,
    cocos2d::CCPoint center,
    float width,
    float height,
    float gap = 3.5f
) {
    using namespace geode::prelude;
    if (!menu) return;
    menu->ignoreAnchorPointForPosition(false);
    menu->setAnchorPoint({0.5f, 0.5f});
    menu->setPosition(center);
    menu->setContentSize({width, height});

    auto* col = typeinfo_cast<ColumnLayout*>(menu->getLayout());
    if (!col) {
        menu->setLayout(
            ColumnLayout::create()
                ->setGap(gap)
                ->setAxisReverse(true)
                ->setAxisAlignment(AxisAlignment::Center)
                ->setCrossAxisAlignment(AxisAlignment::Center)
                ->setAutoScale(true)
                ->setGrowCrossAxis(false)
                ->ignoreInvisibleChildren(true)
        );
    } else {
        col->setGap(gap);
        col->setAxisReverse(true);
        col->setAxisAlignment(AxisAlignment::Center);
        col->setCrossAxisAlignment(AxisAlignment::Center);
        col->setAutoScale(true);
        col->setGrowCrossAxis(false);
        col->ignoreInvisibleChildren(true);
    }
    menu->updateLayout();
}

inline void ensureNativeButtonIDs(
    cocos2d::CCNode* mainLayer,
    cocos2d::CCNode* buttonMenu,
    cocos2d::CCNode* leftArrow = nullptr,
    cocos2d::CCNode* rightArrow = nullptr,
    cocos2d::CCNode* followBtn = nullptr
) {
    using namespace geode::prelude;
    auto assignIfEmpty = [](cocos2d::CCNode* node, char const* id) {
        if (!node) return;
        if (node->getID().empty()) node->setID(id);
    };
    assignIfEmpty(leftArrow, "prev-page-button");
    assignIfEmpty(rightArrow, "next-page-button");
    assignIfEmpty(followBtn, "follow-button");

    auto* cache = CCSpriteFrameCache::sharedSpriteFrameCache();
    if (!cache) return;

    struct FrameTag {
        char const* frame;
        char const* id;
        CCSpriteFrame* resolved = nullptr;
    };
    FrameTag tags[] = {
        {"accountBtn_myLevels_001.png", "my-levels-button"},
        {"accountBtn_myLists_001.png", "my-lists-button"},
        {"btn_chatHistory_001.png", "comment-history-button"},
        {"accountBtn_social_001.png", "socials-button"},
        {"GJ_chatBtn_001.png", "comment-button"},
        {"GJ_infoIcon_001.png", "info-button"},
        {"GJ_updateBtn_001.png", "refresh-button"},
        {"GJ_closeBtn_001.png", "close-button"},
    };
    bool anyFrame = false;
    for (auto& tag : tags) {
        tag.resolved = cache->spriteFrameByName(tag.frame);
        if (tag.resolved) anyFrame = true;
    }
    if (!anyFrame) return;

    auto matchNodeFrame = [&](auto const& self, CCNode* node, int depth) -> char const* {
        if (!node || depth > 3) return nullptr;
        if (auto* spr = typeinfo_cast<CCSprite*>(node)) {
            for (auto const& tag : tags) {
                if (!tag.resolved) continue;
                if (spr->isFrameDisplayed(tag.resolved) ||
                    (spr->getTexture() == tag.resolved->getTexture() &&
                     spr->getTextureRect().equals(tag.resolved->getRect()))) {
                    return tag.id;
                }
            }
        }
        if (depth == 3) return nullptr;
        if (auto* kids = node->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(kids)) {
                if (auto const* matched = self(self, child, depth + 1)) return matched;
            }
        }
        return nullptr;
    };

    auto scanContainer = [&](CCNode* container) {
        if (!container || !container->getChildren()) return;
        for (auto* child : CCArrayExt<CCNode*>(container->getChildren())) {
            if (!child || !child->getID().empty()) continue;
            if (!typeinfo_cast<CCMenuItem*>(child)) continue;
            if (auto const* matchedID = matchNodeFrame(matchNodeFrame, child, 0)) {
                child->setID(matchedID);
            }
        }
    };

    scanContainer(buttonMenu);
    if (mainLayer) {
        for (char const* menuID : {"right-menu", "socials-menu", "bottom-menu"}) {
            scanContainer(mainLayer->getChildByID(menuID));
        }
    }
}

inline std::pair<float, float> findLargestFreeVerticalBand(
    float minY,
    float maxY,
    std::vector<std::pair<float, float>> blocked,
    float padding = 4.f
) {
    if (maxY <= minY) return {minY, maxY};
    std::vector<std::pair<float, float>> clamped;
    clamped.reserve(blocked.size());
    for (auto const& interval : blocked) {
        float a = std::max(minY, std::min(interval.first, interval.second) - padding);
        float b = std::min(maxY, std::max(interval.first, interval.second) + padding);
        if (b > a) clamped.emplace_back(a, b);
    }
    if (clamped.empty()) return {minY, maxY};
    std::sort(clamped.begin(), clamped.end());

    float bestStart = minY;
    float bestEnd = minY;
    float bestLen = 0.f;
    float cursor = minY;
    for (auto const& interval : clamped) {
        if (interval.first > cursor) {
            float len = interval.first - cursor;
            if (len > bestLen) {
                bestLen = len;
                bestStart = cursor;
                bestEnd = interval.first;
            }
        }
        cursor = std::max(cursor, interval.second);
    }
    if (maxY > cursor) {
        float len = maxY - cursor;
        if (len > bestLen) {
            bestLen = len;
            bestStart = cursor;
            bestEnd = maxY;
        }
    }
    if (bestLen <= 1.f) return {minY, maxY};
    return {bestStart, bestEnd};
}

inline void normalizeVanillaLeftMenu(cocos2d::CCNode* mainLayer, cocos2d::CCSize popupSizeHint = {0.f, 0.f}) {
    using namespace geode::prelude;
    if (!mainLayer || paimon::settings::profiles::redesignEnabled()) return;
    auto* menu = typeinfo_cast<CCMenu*>(mainLayer->getChildByID("left-menu"));
    if (!menu) return;

    auto const pop = vanillaPopupBox(mainLayer, popupSizeHint);
    if (pop.left() >= 28.f) {
        float const topY = pop.top() - 36.f;
        float const botY = pop.bottom() + 20.f;
        float const railH = std::clamp(topY - botY, 72.f, 190.f);
        float const centerY = (botY + topY) * 0.5f;
        configureVerticalRail(menu, {pop.left() - 18.f, centerY}, 28.f, railH, 4.f);
        return;
    }

    float listLeft = 0.f, listRight = 0.f;
    vanillaCommentListHorizontalBounds(mainLayer, pop, listLeft, listRight);
    float const iconBot = vanillaIconBarBottomY(mainLayer, pop);

    float const minY = pop.bottom() + 18.f;
    float const maxY = std::max(minY + 36.f, iconBot - 4.f);
    float const gutterX = std::clamp((pop.left() + 4.f + listLeft) * 0.5f, pop.left() + 16.f, listLeft - 14.f);

    std::vector<std::pair<float, float>> blocked;
    for (char const* id : {
        "prev-page-button", "refresh-button", "follow-button", "follow-hint",
        "close-button", "global-rank-icon", "global-rank-label", "global-rank-hint"
    }) {
        if (auto* n = mainLayer->getChildByIDRecursive(id)) {
            bool const forceReserve = std::string_view(id) == "prev-page-button";
            if (!forceReserve && !n->isVisible()) continue;
            auto b = boundsInLayer(n, mainLayer);
            if (b.getMaxX() >= pop.left() - 8.f && b.getMinX() <= listLeft + 4.f && b.size.height > 1.f) {
                blocked.emplace_back(b.getMinY(), b.getMaxY());
            }
        }
    }

    auto const [bandMin, bandMax] = findLargestFreeVerticalBand(minY, maxY, std::move(blocked));
    float const railH = std::clamp(bandMax - bandMin, 54.f, 140.f);
    float const centerY = (bandMin + bandMax) * 0.5f;

    configureVerticalRail(menu, {gutterX, centerY}, 26.f, railH, 3.5f);
}

inline float vanillaHeaderY(cocos2d::CCNode* mainLayer, VanillaPopupBox const& pop) {
    if (mainLayer) {
        if (auto* uMenu = mainLayer->getChildByIDRecursive("username-menu")) {
            auto b = boundsInLayer(uMenu, mainLayer);
            if (b.size.height > 1.f) return b.getMidY();
        }
    }
    return pop.top() - 22.f;
}

inline void hideVanillaIconCellBorder(cocos2d::CCNode* mainLayer) {
    using namespace geode::prelude;
    if (!mainLayer) return;
    if (auto* iconBorder = mainLayer->getChildByIDRecursive("icon-background-border")) {
        iconBorder->setVisible(false);
    }
    if (auto* specialBorder = mainLayer->getChildByIDRecursive("alphalaneous.happy_textures/special-border")) {
        specialBorder->setVisible(false);
    }
    if (auto* playerMenu = mainLayer->getChildByID("player-menu")) {
        auto pBox = playerMenu->boundingBox();
        if (auto* kids = mainLayer->getChildren()) {
            for (auto* ch : CCArrayExt<CCNode*>(kids)) {
                if (!ch || ch == playerMenu) continue;
                auto cid = ch->getID();
                if (cid == "background" || cid == "icon-background" ||
                    cid.view().find("paimon-") != std::string_view::npos) continue;
                if (!typeinfo_cast<CCScale9Sprite*>(ch)) continue;
                auto b = ch->boundingBox();
                if (b.size.width > 180.f && b.size.width < 410.f &&
                    b.size.height > 20.f && b.size.height < 80.f &&
                    std::abs(b.getMidY() - pBox.getMidY()) < 22.f) {
                    ch->setVisible(false);
                }
            }
        }
    }
}

inline float normalizeVanillaTopRightHeader(cocos2d::CCNode* mainLayer, VanillaPopupBox const& pop) {
    using namespace geode::prelude;
    if (!mainLayer) return pop.right() - 40.f;

    // Hide the "My Stuff" label and curved arrow in vanilla profile header.
    for (char const* id : {"my-stuff-hint", "my-stuff-arrow"}) {
        if (auto* n = mainLayer->getChildByIDRecursive(id)) {
            n->setVisible(false);
        }
    }

    auto* topMenu = typeinfo_cast<CCMenu*>(mainLayer->getChildByID("paimon-vanilla-top-right-menu"_spr));
    auto ensureTopMenu = [&]() -> CCMenu* {
        if (!topMenu) {
            topMenu = CCMenu::create();
            if (topMenu) {
                topMenu->setID("paimon-vanilla-top-right-menu"_spr);
                topMenu->setPosition({0.f, 0.f});
                topMenu->setContentSize(mainLayer->getContentSize());
                mainLayer->addChild(topMenu, 12);
            }
        }
        return topMenu;
    };

    // Relocate into our dedicated top-right CCMenu so socials-menu->updateLayout()
    // never pulls socials-button or profile-settings-button back down.
    auto findAndMoveToTopMenu = [&](std::string const& id) -> CCNode* {
        CCNode* fresh = nullptr;
        CCNode* existing = topMenu ? topMenu->getChildByID(id) : nullptr;
        std::function<void(CCNode*)> findFresh = [&](CCNode* n) {
            if (!n || fresh || n == topMenu) return;
            if (n->getID() == id) {
                fresh = n;
                return;
            }
            if (auto* kids = n->getChildren()) {
                for (auto* k : CCArrayExt<CCNode*>(kids)) findFresh(k);
            }
        };
        findFresh(mainLayer);
        if (fresh) {
            if (existing && existing != fresh) existing->removeFromParent();
            if (auto* dest = ensureTopMenu()) {
                fresh->retain();
                fresh->removeFromParentAndCleanup(false);
                dest->addChild(fresh);
                fresh->release();
            }
            return fresh;
        }
        return existing;
    };

    float const headerY = vanillaHeaderY(mainLayer, pop);
    float cursorR = pop.right() - 10.f;

    // 1. Purple socials button at the top-right corner.
    if (auto* socialsBtn = findAndMoveToTopMenu("socials-button")) {
        if (socialsBtn->isVisible()) {
            auto b = boundsInLayer(socialsBtn, mainLayer);
            if (b.size.height > 26.f) {
                socialsBtn->setScale(socialsBtn->getScale() * (25.f / b.size.height));
                b = boundsInLayer(socialsBtn, mainLayer);
            }
            float const w = std::max(b.size.width, 22.f);
            moveNodeCenterInLayer(socialsBtn, mainLayer, {cursorR - w * 0.5f, headerY});
            cursorR -= w + 5.f;
        }
    }

    // 2. Gray/orange profile settings gear directly to the left of the purple socials button.
    if (auto* settingsBtn = findAndMoveToTopMenu("profile-settings-button"_spr)) {
        if (settingsBtn->isVisible()) {
            auto b = boundsInLayer(settingsBtn, mainLayer);
            if (b.size.height > 25.f) {
                settingsBtn->setScale(settingsBtn->getScale() * (24.f / b.size.height));
                b = boundsInLayer(settingsBtn, mainLayer);
            }
            float const w = std::max(b.size.width, 22.f);
            moveNodeCenterInLayer(settingsBtn, mainLayer, {cursorR - w * 0.5f, headerY});
            cursorR -= w + 6.f;
        }
    }

    return cursorR;
}

inline void normalizeVanillaSocialsMenu(cocos2d::CCNode* mainLayer, cocos2d::CCSize popupSizeHint = {0.f, 0.f}) {
    using namespace geode::prelude;
    if (!mainLayer || paimon::settings::profiles::redesignEnabled()) return;

    auto const pop = vanillaPopupBox(mainLayer, popupSizeHint);
    normalizeVanillaTopRightHeader(mainLayer, pop);

    // Keep native comment-history-button, socials-menu, my-levels-button, my-lists-button,
    // comment-button, and next-page-button in their vanilla places; relocate only Paimon's
    // right-side utilities into our dedicated paimon-vanilla-right-menu.
    auto* rightMenu = typeinfo_cast<CCMenu*>(mainLayer->getChildByID("paimon-vanilla-right-menu"_spr));
    auto ensureRightMenu = [&]() -> CCMenu* {
        if (!rightMenu) {
            rightMenu = CCMenu::create();
            if (rightMenu) {
                rightMenu->setID("paimon-vanilla-right-menu"_spr);
                rightMenu->setZOrder(10);
                mainLayer->addChild(rightMenu);
            }
        }
        return rightMenu;
    };

    auto moveToRightMenu = [&](std::string const& id) {
        CCNode* fresh = nullptr;
        CCNode* existing = rightMenu ? rightMenu->getChildByID(id) : nullptr;
        std::function<void(CCNode*)> findFresh = [&](CCNode* n) {
            if (!n || fresh || n == rightMenu) return;
            if (n->getID() == id) {
                fresh = n;
                return;
            }
            if (auto* kids = n->getChildren()) {
                for (auto* k : CCArrayExt<CCNode*>(kids)) findFresh(k);
            }
        };
        findFresh(mainLayer);
        if (fresh) {
            if (existing && existing != fresh) existing->removeFromParent();
            if (auto* dest = ensureRightMenu()) {
                fresh->retain();
                fresh->removeFromParentAndCleanup(false);
                dest->addChild(fresh);
                fresh->release();
            }
        }
    };

    moveToRightMenu("creator-notify-button"_spr);
    moveToRightMenu("copy-icons-button"_spr);
    moveToRightMenu("profile-music-pause-button"_spr);

    if (auto* socialsMenu = typeinfo_cast<CCMenu*>(mainLayer->getChildByID("socials-menu"))) {
        if (socialsMenu->getLayout()) socialsMenu->updateLayout();
    }

    if (!rightMenu) return;

    bool hasVisibleChild = false;
    if (auto* kids = rightMenu->getChildren()) {
        for (auto* k : CCArrayExt<CCNode*>(kids)) {
            if (k && k->isVisible()) {
                hasVisibleChild = true;
                break;
            }
        }
    }
    rightMenu->setVisible(hasVisibleChild);
    if (!hasVisibleChild) return;

    CCSize winSize = CCSizeZero;
    if (auto* dir = CCDirector::get()) winSize = dir->getWinSize();

    if (winSize.width - pop.right() >= 28.f) {
        float const topY = pop.top() - 36.f;
        float const botY = pop.bottom() + 20.f;
        float const railH = std::clamp(topY - botY, 54.f, 160.f);
        float const centerY = (botY + topY) * 0.5f;
        configureVerticalRail(rightMenu, {pop.right() + 18.f, centerY}, 28.f, railH, 4.f);
        return;
    }

    float listLeft = 0.f, listRight = 0.f;
    vanillaCommentListHorizontalBounds(mainLayer, pop, listLeft, listRight);
    float const iconBot = vanillaIconBarBottomY(mainLayer, pop);
    float const minY = pop.bottom() + 18.f;
    float const maxY = std::max(minY + 36.f, iconBot - 4.f);
    float const gutterX = std::clamp((listRight + pop.right() - 4.f) * 0.5f, listRight + 14.f, pop.right() - 16.f);

    std::vector<std::pair<float, float>> blocked;
    for (char const* id : {
        "next-page-button", "my-levels-button", "my-lists-button",
        "comment-button", "comment-history-button", "socials-button"
    }) {
        if (auto* n = mainLayer->getChildByIDRecursive(id)) {
            bool const forceReserve = std::string_view(id) == "next-page-button";
            if (!forceReserve && !n->isVisible()) continue;
            auto b = boundsInLayer(n, mainLayer);
            if (b.getMaxX() >= listRight - 4.f && b.getMinX() <= pop.right() + 8.f && b.size.height > 1.f) {
                blocked.emplace_back(b.getMinY(), b.getMaxY());
            }
        }
    }

    auto const [bandMin, bandMax] = findLargestFreeVerticalBand(minY, maxY, std::move(blocked));
    float const railH = std::clamp(bandMax - bandMin, 54.f, 140.f);
    float const centerY = (bandMin + bandMax) * 0.5f;

    configureVerticalRail(rightMenu, {gutterX, centerY}, 26.f, railH, 3.5f);
}

inline void normalizeVanillaUsernameMenu(cocos2d::CCNode* mainLayer, cocos2d::CCSize popupSizeHint = {0.f, 0.f}) {
    using namespace geode::prelude;
    if (!mainLayer || paimon::settings::profiles::redesignEnabled()) return;
    auto* menu = typeinfo_cast<CCMenu*>(mainLayer->getChildByIDRecursive("username-menu"));
    if (!menu) return;

    auto const pop = vanillaPopupBox(mainLayer, popupSizeHint);
    auto const menuBounds = boundsInLayer(menu, mainLayer);
    float const headerY = menuBounds.getMidY();

    float const topRightLeft = normalizeVanillaTopRightHeader(mainLayer, pop);

    // Measure actual left/right vanilla header chrome so badges + username never overlap
    // Global Rank on the left or the top-right gear/socials cluster on the right.
    float safeLeft = pop.left() + 92.f;
    for (char const* id : {"global-rank-icon", "global-rank-hint", "global-rank-label", "close-button"}) {
        if (auto* n = mainLayer->getChildByIDRecursive(id)) {
            if (!n->isVisible()) continue;
            auto b = boundsInLayer(n, mainLayer);
            if (std::abs(b.getMidY() - headerY) <= 38.f && b.getMaxX() < pop.center.x) {
                safeLeft = std::max(safeLeft, b.getMaxX() + 6.f);
            }
        }
    }
    safeLeft = std::min(safeLeft, pop.center.x - 56.f);

    // Reserve room for the gray (i) info-button to the right of the username.
    auto* infoBtn = mainLayer->getChildByIDRecursive("info-button");
    bool const hasInfoBtn = infoBtn && infoBtn->isVisible();
    float const infoReserve = hasInfoBtn ? 22.f : 0.f;

    float safeRight = std::min(pop.right() - 70.f, topRightLeft - 4.f) - infoReserve;
    for (char const* id : {"follow-hint", "my-levels-button", "my-lists-button", "friends-button"}) {
        if (auto* n = mainLayer->getChildByIDRecursive(id)) {
            if (!n->isVisible()) continue;
            auto b = boundsInLayer(n, mainLayer);
            if (std::abs(b.getMidY() - headerY) <= 38.f && b.getMinX() > pop.center.x) {
                safeRight = std::min(safeRight, b.getMinX() - 6.f - infoReserve);
            }
        }
    }
    safeRight = std::max(safeRight, pop.center.x + 56.f);

    float const maxWidth = std::clamp(safeRight - safeLeft, 120.f, 250.f);
    float const targetCenterX = (safeLeft + safeRight) * 0.5f;

    menu->setContentSize({maxWidth, std::max(menu->getContentSize().height, 24.f)});
    if (auto* parent = menu->getParent()) {
        CCPoint worldTarget = mainLayer->convertToWorldSpace({targetCenterX, headerY});
        CCPoint parentTarget = parent->convertToNodeSpace(worldTarget);
        menu->setPositionX(parentTarget.x);
    }

    if (!menu->getLayout()) {
        menu->setLayout(
            RowLayout::create()
                ->setGap(3.f)
                ->setAxisAlignment(AxisAlignment::Center)
                ->setCrossAxisAlignment(AxisAlignment::Center)
                ->setAutoScale(true)
                ->setGrowCrossAxis(false)
                ->ignoreInvisibleChildren(true)
        );
    } else {
        configureCompactAxisLayout(menu, 3.f, true);
        if (auto* axis = typeinfo_cast<AxisLayout*>(menu->getLayout())) {
            axis->setAxisAlignment(AxisAlignment::Center);
            axis->setCrossAxisAlignment(AxisAlignment::Center);
        }
    }
    menu->updateLayout();

    // Move the gray (i) info-button cleanly to the right of the username so it never overlaps the letters.
    if (hasInfoBtn) {
        float tightRight = targetCenterX + maxWidth * 0.5f;
        bool foundChild = false;
        if (auto* children = menu->getChildren()) {
            for (auto* ch : CCArrayExt<CCNode*>(children)) {
                if (!ch || !ch->isVisible()) continue;
                auto b = boundsInLayer(ch, mainLayer);
                if (b.size.width <= 0.1f) continue;
                tightRight = foundChild ? std::max(tightRight, b.getMaxX()) : b.getMaxX();
                foundChild = true;
            }
        }
        auto ib = boundsInLayer(infoBtn, mainLayer);
        float const iw = std::max(ib.size.width, 14.f);
        float const desiredX = std::min(tightRight + 8.f + iw * 0.5f, topRightLeft - iw * 0.5f - 4.f);
        moveNodeCenterInLayer(infoBtn, mainLayer, {desiredX, headerY});
    }
}

inline void normalizeVanillaStatsMenu(cocos2d::CCNode* mainLayer, cocos2d::CCSize popupSizeHint = {0.f, 0.f}) {
    using namespace geode::prelude;
    if (!mainLayer || paimon::settings::profiles::redesignEnabled()) return;
    auto* menu = typeinfo_cast<CCMenu*>(mainLayer->getChildByIDRecursive("stats-menu"));
    if (!menu) return;

    auto const pop = vanillaPopupBox(mainLayer, popupSizeHint);
    // Keep strictly clear of both left and right edges so numbers never collide with side controls.
    float const maxWidth = std::clamp(pop.size.width - 74.f, 240.f, 362.f);
    auto curSize = menu->getContentSize();
    menu->setContentSize({maxWidth, std::max(curSize.height, 22.f)});
    if (auto* parent = menu->getParent()) {
        CCPoint worldTarget = mainLayer->convertToWorldSpace({pop.center.x, boundsInLayer(menu, mainLayer).getMidY()});
        menu->setPositionX(parent->convertToNodeSpace(worldTarget).x);
    }
    configureCompactAxisLayout(menu, -1.f, true);
    menu->updateLayout();
}

inline void normalizeVanillaBottomMenu(cocos2d::CCNode* mainLayer, cocos2d::CCSize = {0.f, 0.f}) {
    using namespace geode::prelude;
    if (!mainLayer || paimon::settings::profiles::redesignEnabled()) return;
    auto* menu = typeinfo_cast<CCMenu*>(mainLayer->getChildByIDRecursive("bottom-menu"));
    if (!menu) return;

    configureCompactAxisLayout(menu, -1.f, true);
    menu->updateLayout();
}

} // namespace paimon::profiles
