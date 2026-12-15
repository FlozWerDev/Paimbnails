#pragma once

#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <string_view>

namespace paimon::achievements {

inline char const* resolveAchievementSpriteName(std::string_view iconId, bool maskedSecret) {
    using namespace geode::prelude;
    if (maskedSecret) return "paim_ach_secret.png"_spr;
    if (iconId == "snow_snow") return "paim_ach_snow_snow.png"_spr;
    if (iconId == "join_discord") return "paim_ach_join_discord.png"_spr;
    if (iconId == "follow_flozwer") return "paim_ach_follow_flozwer.png"_spr;
    if (iconId == "visit_github") return "paim_ach_visit_github.png"_spr;
    if (iconId == "visit_website") return "paim_ach_visit_website.png"_spr;
    if (iconId == "first_thumb") return "paim_ach_first_thumb.png"_spr;
    if (iconId == "thumb_photographer") return "paim_ach_thumb_photographer.png"_spr;
    if (iconId == "idea_approved") return "paim_ach_idea_approved.png"_spr;
    if (iconId == "first_pmod") return "paim_ach_first_pmod.png"_spr;
    if (iconId == "pmod_explorer") return "paim_ach_pmod_explorer.png"_spr;
    if (iconId == "comment_card_creator") return "paim_ach_comment_card_creator.png"_spr;
    if (iconId == "collab_member") return "paim_ach_collab_member.png"_spr;
    if (iconId == "community_sharer") return "paim_ach_community_sharer.png"_spr;
    if (iconId == "cloud_backup") return "paim_ach_cloud_backup.png"_spr;
    if (iconId == "profile_stylist") return "paim_ach_profile_stylist.png"_spr;
    if (iconId == "role_vip") return "paim_ach_role_vip.png"_spr;
    if (iconId == "role_mod") return "paim_ach_role_mod.png"_spr;
    if (iconId == "hidden_paimon") return "paim_ach_hidden_paimon.png"_spr;
    if (iconId == "pet_best_friend") return "paim_ach_pet_best_friend.png"_spr;
    if (iconId == "paidraw_artist") return "paim_ach_paidraw_artist.png"_spr;
    if (iconId == "collab_editor_session") return "paim_ach_collab_editor_session.png"_spr;
    if (iconId == "golden_best_run") return "paim_ach_golden_best_run.png"_spr;
    if (iconId == "paimon_shopper") return "paim_ach_paimon_shopper.png"_spr;
    if (iconId == "first_forum_post") return "paim_ach_first_forum_post.png"_spr;
    if (iconId == "spooky_paimon") return "paim_ach_spooky_paimon.png"_spr;
    if (iconId == "happy_new_year") return "paim_ach_happy_new_year.png"_spr;
    if (iconId == "paimbnails_anniversary") return "paim_ach_paimbnails_anniversary.png"_spr;
    if (iconId == "april_fools") return "paim_ach_april_fools.png"_spr;
    return nullptr;
}

inline std::string_view inferAchievementRarity(std::string_view iconId, bool seasonal) {
    if (seasonal || iconId == "snow_snow" || iconId == "spooky_paimon" ||
        iconId == "happy_new_year" || iconId == "paimbnails_anniversary" ||
        iconId == "april_fools") {
        return "seasonal";
    }
    if (iconId == "idea_approved" || iconId == "role_vip" || iconId == "role_mod") {
        return "epic";
    }
    if (iconId == "thumb_photographer" || iconId == "first_pmod" ||
        iconId == "collab_member" || iconId == "hidden_paimon" ||
        iconId == "pet_best_friend" || iconId == "collab_editor_session") {
        return "rare";
    }
    return "common";
}

inline char const* resolveAchievementFrameName(
    std::string_view rarity,
    std::string_view category,
    bool unlocked
) {
    using namespace geode::prelude;
    if (!unlocked) return "paim_ach_frame_locked.png"_spr;
    if (rarity == "seasonal" || category == "seasonal") return "paim_ach_frame_seasonal.png"_spr;
    if (rarity == "epic" || category == "special") return "paim_ach_frame_epic.png"_spr;
    if (rarity == "rare") return "paim_ach_frame_rare.png"_spr;
    return "paim_ach_frame_common.png"_spr;
}

inline cocos2d::CCSprite* createAchievementTrophySprite(bool* outIsCustom = nullptr) {
    using namespace geode::prelude;
    if (auto* custom = paimon::SpriteHelper::safeCreate("paim_ach_trophy.png"_spr)) {
        if (outIsCustom) *outIsCustom = true;
        return custom;
    }
    if (outIsCustom) *outIsCustom = false;
    if (auto* vanilla = paimon::SpriteHelper::safeCreateWithFrameName("GJ_achBtn_001.png")) {
        return vanilla;
    }
    return paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");
}

inline cocos2d::ccColor3B accentColorForAchievement(
    std::string_view iconId,
    std::string_view rarity,
    bool seasonal
) {
    if (iconId == "join_discord") return {130, 148, 255};
    if (iconId == "spooky_paimon") return {255, 160, 75};
    if (iconId == "follow_flozwer" || iconId == "collab_member") return {115, 240, 165};
    if (seasonal || rarity == "seasonal") return {95, 230, 255};
    if (rarity == "epic") return {220, 160, 255};
    if (rarity == "rare") return {105, 215, 255};
    return paimon::ui::palette::gold;
}

inline cocos2d::CCNode* makeAchievementBadgeNode(
    std::string_view iconId,
    std::string_view rarity,
    std::string_view category,
    bool unlocked,
    bool maskedSecret,
    float size,
    bool showStatusStamp
) {
    using namespace geode::prelude;
    auto* container = cocos2d::CCNode::create();
    if (!container) return nullptr;
    container->setContentSize({size, size});
    container->setAnchorPoint({0.5f, 0.5f});

    char const* frameName = resolveAchievementFrameName(rarity, category, unlocked);
    if (auto* frame = paimon::SpriteHelper::safeCreate(frameName)) {
        float const maxDim = std::max(1.f, std::max(frame->getContentWidth(), frame->getContentHeight()));
        frame->setScale(size / maxDim);
        frame->setPosition({size * 0.5f, size * 0.5f});
        container->addChild(frame, 0);
    } else if (auto* inset = paimon::ui::makeInset({size, size}, unlocked ? 140 : 110, {42, 42, 50})) {
        container->addChild(inset, 0);
    }

    char const* glyphName = resolveAchievementSpriteName(iconId, maskedSecret);
    cocos2d::CCSprite* glyph = glyphName ? paimon::SpriteHelper::safeCreate(glyphName) : nullptr;
    if (!glyph) {
        glyph = createAchievementTrophySprite();
    }
    if (glyph) {
        float const maxDim = std::max(1.f, std::max(glyph->getContentWidth(), glyph->getContentHeight()));
        float const targetFrac = unlocked ? 0.72f : 0.66f;
        glyph->setScale((size * targetFrac) / maxDim);
        glyph->setPosition({size * 0.5f, size * 0.5f});
        if (!unlocked) {
            if (maskedSecret) {
                glyph->setOpacity(230);
            } else {
                glyph->setColor({205, 210, 224});
                glyph->setOpacity(170);
            }
        }
        container->addChild(glyph, 1);
    }

    if (showStatusStamp) {
        cocos2d::CCSprite* stamp = unlocked
            ? paimon::SpriteHelper::safeCreate("paim_ach_check.png"_spr)
            : paimon::SpriteHelper::safeCreate("paim_ach_lock.png"_spr);
        if (!stamp) {
            stamp = paimon::SpriteHelper::safeCreateWithFrameName(
                unlocked ? "GJ_completesIcon_001.png" : "GJ_lock_001.png"
            );
        }
        if (stamp) {
            float const maxDim = std::max(1.f, std::max(stamp->getContentWidth(), stamp->getContentHeight()));
            stamp->setScale((size * 0.34f) / maxDim);
            stamp->setPosition({size - 5.f, 6.f});
            container->addChild(stamp, 2);
        }
    }

    return container;
}

} // namespace paimon::achievements
