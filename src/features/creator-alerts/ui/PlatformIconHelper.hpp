#pragma once

#include "../../../utils/SpriteHelper.hpp"
#include "../model/CreatorAlertModels.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>

namespace paimon::creatoralerts {

inline cocos2d::CCSprite* createPlatformIconSprite(Platform p, float targetSize) {
    cocos2d::CCSprite* spr = nullptr;
    if (char const* frameName = platformNativeSprite(p)) {
        spr = paimon::SpriteHelper::safeCreateWithFrameName(frameName);
    }
    if (!spr) {
        if (char const* modSprite = platformModSprite(p)) {
            spr = paimon::SpriteHelper::safeCreate(modSprite);
        }
    }
    if (spr && targetSize > 0.f) {
        float const maxD = std::max(spr->getContentWidth(), spr->getContentHeight());
        if (maxD > 1.f) {
            spr->setScale(targetSize / maxD);
        }
    }
    return spr;
}

} // namespace paimon::creatoralerts
