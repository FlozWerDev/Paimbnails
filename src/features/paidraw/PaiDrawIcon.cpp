#include "PaiDrawIcon.hpp"

#include "../../utils/SpriteHelper.hpp"
#include <Geode/Geode.hpp>
#include <algorithm>

using namespace geode::prelude;

namespace paidraw {

cocos2d::CCNode* createPaiDrawIcon(float targetSize) {
    auto* container = cocos2d::CCNode::create();
    container->setContentSize({targetSize, targetSize});
    container->setAnchorPoint({0.5f, 0.5f});

    cocos2d::CCSprite* spr = paimon::SpriteHelper::safeCreateWithFrameName("paim_draw_logo.png"_spr);
    if (!spr) spr = paimon::SpriteHelper::safeCreate("paim_draw_logo.png"_spr);
    if (!spr) spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_paintBtn_001.png");

    if (spr) {
        float maxDim = std::max(spr->getContentSize().width, spr->getContentSize().height);
        if (maxDim > 0.f) spr->setScale(targetSize / maxDim);
        spr->setPosition({targetSize * 0.5f, targetSize * 0.5f});
        container->addChild(spr, 1);
    } else {
        auto* label = cocos2d::CCLabelBMFont::create("P", "goldFont.fnt");
        label->setScale(targetSize / std::max(label->getContentSize().height, 1.f) * 0.7f);
        label->setPosition({targetSize * 0.5f, targetSize * 0.5f});
        container->addChild(label, 1);
    }
    return container;
}

} // namespace paidraw
