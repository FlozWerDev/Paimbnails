#pragma once

#include "../services/CollabCreditsService.hpp"
#include "CollabLevelsPopup.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../profiles/services/VanillaProfileLayout.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GameToolbox.hpp>
#include <algorithm>
#include <string>

namespace paimon::collabs {

inline constexpr cocos2d::ccColor3B kCollabStatColor{95, 230, 255};

inline void openCollabLevelsPopup(int accountID, std::string const& username) {
    if (accountID <= 0) return;
    if (auto* popup = CollabLevelsPopup::create(accountID, username)) {
        paimon::community::showOnTop(popup);
    }
}

inline cocos2d::CCNode* buildStatChipContent(
    int value,
    float chipH,
    float iconScale,
    float labelScale,
    char const* labelID
) {
    using namespace geode::prelude;
    auto* chip = CCNode::create();
    chip->setAnchorPoint({0.5f, 0.5f});

    float cursor = 0.f;
    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_hammerIcon_001.png")) {
        icon->setScale(iconScale);
        icon->setColor(kCollabStatColor);
        icon->setAnchorPoint({0.f, 0.5f});
        icon->setPosition({cursor, chipH * 0.5f});
        icon->setID("collab-points-icon");
        chip->addChild(icon);
        cursor += icon->getContentWidth() * iconScale + 2.f;
    }

    auto const text = std::string(GameToolbox::pointsToString(std::max(0, value)));
    auto* label = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
    label->setScale(labelScale);
    label->setColor(kCollabStatColor);
    label->setAnchorPoint({0.f, 0.5f});
    label->setPosition({cursor, chipH * 0.5f});
    label->setID(labelID);
    chip->addChild(label);
    cursor += label->getContentWidth() * labelScale;

    chip->setContentSize({std::max(cursor, 1.f), chipH});
    return chip;
}

inline void resizeChipForLabel(cocos2d::CCLabelBMFont* label, int collabPoints) {
    using namespace geode::prelude;
    if (!label) return;
    auto const text = std::string(GameToolbox::pointsToString(std::max(0, collabPoints)));
    label->setString(text.c_str());

    auto* chip = label->getParent();
    if (!chip) return;

    float const rightEdge = label->getPositionX() + label->getScaledContentSize().width;
    float const height = std::max(chip->getContentHeight(), label->getScaledContentSize().height);
    chip->setContentSize({std::max(rightEdge, 1.f), height});

    if (auto* btn = typeinfo_cast<CCMenuItemSpriteExtra*>(chip->getParent())) {
        btn->setContentSize(chip->getContentSize());
        chip->setPosition(btn->getContentSize() * 0.5f);
        if (auto* menu = typeinfo_cast<CCMenu*>(btn->getParent())) {
            menu->updateLayout();
        }
    }
}

inline CCMenuItemSpriteExtra* createRedesignedCollabStatButton(
    int accountID,
    std::string const& username,
    std::string const& chipID
) {
    using namespace geode::prelude;
    int initial = 0;
    if (auto cached = CollabCreditsService::get().peekUserSummary(accountID)) {
        initial = cached->collabPoints;
    }
    auto* chip = buildStatChipContent(initial, 16.f, 0.42f, 0.4f, "rd-collab-points-label"_spr);
    auto* btn = CCMenuItemExt::createSpriteExtra(chip, [accountID, username](CCMenuItemSpriteExtra*) {
        openCollabLevelsPopup(accountID, username);
    });
    if (btn) {
        btn->setID(chipID);
    }
    return btn;
}

inline void attachVanillaProfileCollabStat(
    cocos2d::CCNode* mainLayer,
    int accountID,
    std::string const& username,
    cocos2d::CCSize popSize
) {
    using namespace geode::prelude;
    if (!mainLayer || accountID <= 0) return;
    if (paimon::settings::profiles::redesignEnabled()) return;

    auto* statsMenu = typeinfo_cast<CCMenu*>(mainLayer->getChildByIDRecursive("stats-menu"));
    if (!statsMenu) return;

    while (auto* old = statsMenu->getChildByID("paimon-collab-points-btn"_spr)) {
        old->removeFromParent();
    }

    int initial = 0;
    if (auto cached = CollabCreditsService::get().peekUserSummary(accountID)) {
        initial = cached->collabPoints;
    }

    auto* chip = buildStatChipContent(initial, 20.f, 0.55f, 0.48f, "paimon-collab-points-label"_spr);
    auto* btn = CCMenuItemExt::createSpriteExtra(chip, [accountID, username](CCMenuItemSpriteExtra*) {
        openCollabLevelsPopup(accountID, username);
    });
    if (!btn) return;
    btn->setID("paimon-collab-points-btn"_spr);
    statsMenu->addChild(btn);

    paimon::profiles::normalizeVanillaStatsMenu(mainLayer, popSize);
}

inline void updateProfileCollabPointsStat(cocos2d::CCNode* mainLayer, int collabPoints) {
    using namespace geode::prelude;
    if (!mainLayer) return;

    if (auto* vanillaLbl = typeinfo_cast<CCLabelBMFont*>(
            mainLayer->getChildByIDRecursive("paimon-collab-points-label"_spr))) {
        resizeChipForLabel(vanillaLbl, collabPoints);
    }
    if (auto* rdLbl = typeinfo_cast<CCLabelBMFont*>(
            mainLayer->getChildByIDRecursive("rd-collab-points-label"_spr))) {
        resizeChipForLabel(rdLbl, collabPoints);
    }
}

} // namespace paimon::collabs
