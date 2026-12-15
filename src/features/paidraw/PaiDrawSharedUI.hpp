#pragma once

#include "PaiDrawModels.hpp"
#include "../../ui/PaimonUI.hpp"
#include "../../utils/SpriteHelper.hpp"
#include <Geode/Geode.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/SimplePlayer.hpp>
#include <Geode/ui/General.hpp>
#include <algorithm>

namespace paidraw::ui_shared {

// Touch-clipped CCMenu for rows inside ScrollLayer/ListView (glScissor only clips visuals).
class ViewportClippedMenu : public cocos2d::CCMenu {
public:
    static ViewportClippedMenu* create(cocos2d::CCNode* viewportNode) {
        auto* ret = new ViewportClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewportNode;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
        if (!touch || !m_viewport) return CCMenu::ccTouchBegan(touch, event);
        for (auto* n = m_viewport; n; n = n->getParent()) {
            if (!n->isVisible()) return false;
        }
        auto const sz = m_viewport->getContentSize();
        auto const bl = m_viewport->convertToWorldSpace({0.f, 0.f});
        auto const tr = m_viewport->convertToWorldSpace({sz.width, sz.height});
        float const minX = std::min(bl.x, tr.x);
        float const maxX = std::max(bl.x, tr.x);
        float const minY = std::min(bl.y, tr.y);
        float const maxY = std::max(bl.y, tr.y);
        auto const pt = touch->getLocation();
        if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
            return false;
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    cocos2d::CCNode* m_viewport = nullptr;
};

inline cocos2d::CCSprite* makeModSprite(char const* sprName, float targetSize) {
    cocos2d::CCSprite* spr = paimon::SpriteHelper::safeCreateWithFrameName(sprName);
    if (!spr) spr = paimon::SpriteHelper::safeCreate(sprName);
    if (!spr) return nullptr;
    float maxDim = std::max(spr->getContentSize().width, spr->getContentSize().height);
    if (maxDim > 0.f && targetSize > 0.f) {
        spr->setScale(targetSize / maxDim);
    }
    return spr;
}

inline cocos2d::CCSprite* makeNativeSprite(char const* frameName, float targetSize) {
    auto* spr = paimon::SpriteHelper::safeCreateWithFrameName(frameName);
    if (!spr) return nullptr;
    float maxDim = std::max(spr->getContentSize().width, spr->getContentSize().height);
    if (maxDim > 0.f && targetSize > 0.f) {
        spr->setScale(targetSize / maxDim);
    }
    return spr;
}

inline char const* modeSpriteName(GameMode mode) {
    switch (mode) {
        case GameMode::Speed: return "paim_draw_mode_speed.png"_spr;
        case GameMode::FreeDraw: return "paim_draw_mode_freedraw.png"_spr;
        case GameMode::Chain: return "paim_draw_mode_chain.png"_spr;
        case GameMode::Animation: return "paim_draw_mode_anim.png"_spr;
        case GameMode::Blind: return "paim_draw_mode_blind.png"_spr;
        default: return "paim_draw_mode_classic.png"_spr;
    }
}

inline IconType iconTypeFromInt(int raw) {
    switch (raw) {
        case 1: return IconType::Ship;
        case 2: return IconType::Ball;
        case 3: return IconType::Ufo;
        case 4: return IconType::Wave;
        case 5: return IconType::Robot;
        case 6: return IconType::Spider;
        case 7: return IconType::Swing;
        case 8: return IconType::Jetpack;
        default: return IconType::Cube;
    }
}

inline cocos2d::CCNode* makePlayerAvatar(PlayerInfo const& player, float size = 28.f) {
    auto* root = cocos2d::CCNode::create();
    root->setContentSize({size, size});
    root->setAnchorPoint({0.5f, 0.5f});

    int iconID = std::max(1, player.iconID);
    if (auto* sp = SimplePlayer::create(iconID)) {
        IconType t = iconTypeFromInt(player.iconType);
        if (t != IconType::Cube) sp->updatePlayerFrame(iconID, t);
        if (auto* gm = GameManager::get()) {
            sp->setColor(gm->colorForIdx(std::clamp(player.color1, 0, 1000)));
            sp->setSecondColor(gm->colorForIdx(std::clamp(player.color2, 0, 1000)));
            if (player.glow) {
                sp->setGlowOutline(gm->colorForIdx(std::clamp(player.glowColor, 0, 1000)));
            } else {
                sp->disableGlowOutline();
            }
        }
        float maxDim = std::max(sp->getContentSize().width, sp->getContentSize().height);
        if (maxDim > 0.f) sp->setScale((size - 4.f) / maxDim);
        sp->setPosition({size * 0.5f, size * 0.5f});
        root->addChild(sp);
    }
    return root;
}

inline geode::NineSlice* makeBrownPanel(cocos2d::CCSize size) {
    auto* bg = geode::NineSlice::create("GJ_square01.png");
    bg->setContentSize(size);
    bg->setAnchorPoint({0.5f, 0.5f});
    return bg;
}

// Native warm brown ListBorders container (exact paimon-popup-design palette).
inline cocos2d::CCNode* makeBrownListWell(cocos2d::CCSize size, geode::ScrollLayer*& outScroll) {
    auto* container = cocos2d::CCNode::create();
    container->setContentSize(size);
    container->setAnchorPoint({0.5f, 0.5f});

    auto* bg = cocos2d::CCLayerColor::create({191, 114, 62, 255}, size.width, size.height);
    bg->setPosition({0.f, 0.f});
    container->addChild(bg, 1);

    outScroll = geode::ScrollLayer::create(size);
    outScroll->setPosition({0.f, 0.f});
    container->addChild(outScroll, 2);

    auto* borders = geode::ListBorders::create();
    borders->setContentSize(size);
    borders->setPosition({size.width * 0.5f, size.height * 0.5f});
    container->addChild(borders, 4);

    return container;
}

inline cocos2d::CCLayerColor* makeAlternatingRowBg(float width, float height, size_t index) {
    cocos2d::ccColor4B col = (index % 2 == 0)
        ? cocos2d::ccColor4B{161, 88, 44, 255}
        : cocos2d::ccColor4B{194, 114, 62, 255};
    auto* row = cocos2d::CCLayerColor::create(col, width, height);
    auto* line = cocos2d::CCLayerColor::create({0, 0, 0, 55}, width, 1.f);
    line->setPosition({0.f, 0.f});
    row->addChild(line, 1);
    return row;
}

} // namespace paidraw::ui_shared
