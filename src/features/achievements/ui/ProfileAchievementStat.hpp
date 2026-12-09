#pragma once

#include "../services/AchievementService.hpp"
#include "AchievementsPopup.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../profiles/services/ProfileIdentityStore.hpp"
#include "../../profiles/services/VanillaProfileLayout.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <string>

namespace paimon::achievements {

inline constexpr cocos2d::ccColor3B kAchievementStatColor{255, 215, 95};

inline void openAchievementsPopup(int accountID, std::string const& username, bool isOwnProfile) {
    if (accountID <= 0) return;
    if (auto* popup = AchievementsPopup::create(accountID, username, isOwnProfile)) {
        paimon::community::showOnTop(popup);
    }
}

inline cocos2d::CCNode* buildAchievementChipContent(
    int unlocked,
    int total,
    float chipH,
    float iconScale,
    float labelScale,
    char const* labelID
) {
    using namespace geode::prelude;
    auto* chip = CCNode::create();
    chip->setAnchorPoint({0.5f, 0.5f});

    float cursor = 0.f;
    CCSprite* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_achBtn_001.png");
    if (!icon) icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");
    if (icon) {
        icon->setScale(iconScale * (20.f / std::max(1.f, icon->getContentHeight())));
        icon->setColor(kAchievementStatColor);
        icon->setAnchorPoint({0.f, 0.5f});
        icon->setPosition({cursor, chipH * 0.5f});
        icon->setID("achievements-stat-icon");
        chip->addChild(icon);
        cursor += icon->getScaledContentSize().width + 2.f;
    }

    std::string const text = (total > 0)
        ? fmt::format("{}/{}", std::max(0, unlocked), total)
        : std::to_string(std::max(0, unlocked));
    auto* label = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
    label->setScale(labelScale);
    label->setColor(kAchievementStatColor);
    label->setAnchorPoint({0.f, 0.5f});
    label->setPosition({cursor, chipH * 0.5f});
    label->setID(labelID);
    chip->addChild(label);
    cursor += label->getScaledContentSize().width;

    chip->setContentSize({std::max(cursor, 1.f), chipH});
    return chip;
}

inline void resizeAchievementChipForLabel(cocos2d::CCLabelBMFont* label, int unlocked, int total) {
    using namespace geode::prelude;
    if (!label) return;
    std::string const text = (total > 0)
        ? fmt::format("{}/{}", std::max(0, unlocked), total)
        : std::to_string(std::max(0, unlocked));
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

inline CCMenuItemSpriteExtra* createRedesignedAchievementStatButton(
    int accountID,
    std::string const& username,
    bool isOwnProfile,
    std::string const& chipID
) {
    using namespace geode::prelude;
    int unlocked = 0;
    int total = 0;
    if (auto cached = AchievementService::get().peekUserSummary(accountID)) {
        unlocked = cached->unlockedCount;
        total = cached->totalCount;
    }
    auto* chip = buildAchievementChipContent(unlocked, total, 16.f, 0.58f, 0.4f, "rd-achievements-label"_spr);
    auto* btn = CCMenuItemExt::createSpriteExtra(chip, [accountID, username, isOwnProfile](CCMenuItemSpriteExtra*) {
        openAchievementsPopup(accountID, username, isOwnProfile);
    });
    if (btn) {
        btn->setID(chipID);
    }
    return btn;
}

inline void attachVanillaProfileAchievementStat(
    cocos2d::CCNode* mainLayer,
    int accountID,
    std::string const& username,
    bool isOwnProfile,
    cocos2d::CCSize popSize
) {
    using namespace geode::prelude;
    if (!mainLayer || accountID <= 0) return;
    if (paimon::settings::profiles::redesignEnabled()) return;

    auto* statsMenu = typeinfo_cast<CCMenu*>(mainLayer->getChildByIDRecursive("stats-menu"));
    if (!statsMenu) return;

    while (auto* old = statsMenu->getChildByID("paimon-achievements-btn"_spr)) {
        old->removeFromParent();
    }

    int unlocked = 0;
    int total = 0;
    if (auto cached = AchievementService::get().peekUserSummary(accountID)) {
        unlocked = cached->unlockedCount;
        total = cached->totalCount;
    }

    auto* chip = buildAchievementChipContent(unlocked, total, 20.f, 0.72f, 0.48f, "paimon-achievements-label"_spr);
    auto* btn = CCMenuItemExt::createSpriteExtra(chip, [accountID, username, isOwnProfile](CCMenuItemSpriteExtra*) {
        openAchievementsPopup(accountID, username, isOwnProfile);
    });
    if (!btn) return;
    btn->setID("paimon-achievements-btn"_spr);
    statsMenu->addChild(btn);

    paimon::profiles::normalizeVanillaStatsMenu(mainLayer, popSize);
}

inline void updateProfileAchievementStat(cocos2d::CCNode* mainLayer, int unlocked, int total) {
    using namespace geode::prelude;
    if (!mainLayer) return;

    if (auto* vanillaLbl = typeinfo_cast<CCLabelBMFont*>(
            mainLayer->getChildByIDRecursive("paimon-achievements-label"_spr))) {
        resizeAchievementChipForLabel(vanillaLbl, unlocked, total);
    }
    if (auto* rdLbl = typeinfo_cast<CCLabelBMFont*>(
            mainLayer->getChildByIDRecursive("rd-achievements-label"_spr))) {
        resizeAchievementChipForLabel(rdLbl, unlocked, total);
    }
}

inline void registerAchievementsInIdentity(
    cocos2d::CCNode* mainLayer,
    int accountID,
    std::string const& username,
    bool isOwnProfile,
    int unlocked,
    int total
) {
    using namespace geode::prelude;
    if (!mainLayer || accountID <= 0) return;
    auto* store = paimon::profiles::IdentityStore::get(mainLayer, true);
    if (!store) return;

    bool const es = Localization::get().getLanguage() == Localization::Language::SPANISH;
    store->set({
        "achievements", 30,
        [unlocked, total, es](float height) -> CCNode* {
            auto* row = CCNode::create();
            row->setAnchorPoint({0.5f, 0.5f});
            float cursor = 0.f;
            CCSprite* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_achBtn_001.png");
            if (!icon) icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");
            if (icon) {
                icon->setScale((height * 0.78f) / std::max(1.f, icon->getContentHeight()));
                icon->setColor(kAchievementStatColor);
                icon->setAnchorPoint({0.f, 0.5f});
                icon->setPosition({cursor, height * 0.5f});
                row->addChild(icon);
                cursor += icon->getScaledContentSize().width + 5.f;
            }
            std::string const txt = (total > 0)
                ? fmt::format("{}: {}/{}", es ? "Logros" : "Achievements", unlocked, total)
                : std::string(es ? "Logros: ..." : "Achievements: ...");
            auto* lbl = CCLabelBMFont::create(txt.c_str(), "bigFont.fnt");
            if (lbl) {
                lbl->setScale((height * 0.46f) / std::max(1.f, lbl->getContentHeight()));
                lbl->setColor(kAchievementStatColor);
                lbl->setAnchorPoint({0.f, 0.5f});
                lbl->setPosition({cursor, height * 0.5f});
                row->addChild(lbl);
                cursor += lbl->getScaledContentSize().width;
            }
            row->setContentSize({std::max(cursor, 1.f), height});
            return row;
        },
        [accountID, username, isOwnProfile]() {
            openAchievementsPopup(accountID, username, isOwnProfile);
        },
        ""
    });
}

} // namespace paimon::achievements
