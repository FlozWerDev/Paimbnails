#include "LiveSpriteCatalog.hpp"

#include "UiSpriteCatalog.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <initializer_list>
#include <string>

namespace paimon::texture_studio {
namespace {

std::string toLower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool containsAny(std::string const& haystack,
                 std::initializer_list<char const*> tokens) {
    for (auto const* t : tokens) {
        if (haystack.find(t) != std::string::npos) return true;
    }
    return false;
}

bool endsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool startsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() &&
           s.compare(0, prefix.size(), prefix) == 0;
}

bool isGameplayEffectFrame(std::string const& lower) {
    return containsAny(lower, {
        "portalshine",
        "playerdash",
        "spiderdash",
        "boost_",
        "player_special",
        "explosionicon",
        "shipfire",
        "gjitem_",
        "chompo_",
        // "block" contains "lock": keep ahead of the UI lock allowlist.
        "blockoutline",
        "deathmarker_",
        "death_skull",
        "death_wall",
    });
}

bool isSemanticOrVanillaArt(std::string const& lower) {
    // Difficulty / demon faces (keep difficultySelected_* tintable!).
    if (lower.find("difficulty_") != std::string::npos &&
        lower.find("difficultyselected") == std::string::npos) {
        return true;
    }
    if (containsAny(lower, {
        "difficon_",
        "demonicon",
    })) {
        return true;
    }

    // Rewards, currencies, shards, chests, crowns, keys, path labels.
    if (containsAny(lower, {
        "currency",
        "coin",
        "diamond",
        "starsicon",
        "sstarsicon",
        "moonsicon",
        "pointsicon",
        "bigstar",
        "bigmoon",
        "bigkey",
        "biggoldkey",
        "star_small",
        "shard",
        "tier1icon",
        "tier2icon",
        "tier3icon",
        "storeitemicon",
        "chest",
        "shoprope",
        "dailycrown",
        "weeklycrown",
        "eventcrown",
        "pathicon",
        "pathlabel_",
        "goldkey",
        "shineburst",
        "ge_button_04",
    })) {
        return true;
    }

    // Social, store, and partner brand logos.
    if (containsAny(lower, {
        "youtubeplaybutton",
        "gpbtn",
        "gpgbtn",
        "ncs",
        "everyplay",
        "gj_gkbtn",
        "gj_boomlings",
        "promo_",
    })) {
        return true;
    }

    // Semantic status signals, baked reward/color buttons, meter fills, special backgrounds.
    if (containsAny(lower, {
        "modbadge",
        "rankicon_",
        "featuredcoin",
        "gj_colorbtn",
        "edithsvbtn",
        "hsvbtn",
        "hsv2btn",
        "gj_paintbtn",
        "gj_shardsbtn",
        "videoreward",
        "gj_adchestbtn",
        "gj_freechestbtn",
        "gj_advideobtn",
        "gj_achimage",
        "hearton",
        "gj_heart_01",
        "exmark",
        "featuredicon",
        "likesicon",
        "dislikesicon",
        "downloadsicon",
        "completesicon",
        "newmusicicon",
        "hammericon",
        "smallmodeicon",
        "collaborationicon",
        "gj_secretlock",
        "gj_square07",
        "sliderbar",
        "progressbar",
        "edit_e",
    })) {
        return true;
    }

    // World, tower, secret, and treasure room decorative scenery.
    if (containsAny(lower, {
        "island_",
        "worldisland_",
        "worldlevelbtn",
        "godray",
        "thetower_",
        "towerbg_",
        "towershine",
        "towertorch",
        "dungeontorch",
        "dungeon_",
        "secretbody",
        "secreteyes",
        "treasureroomground",
        "treasureroomspiderweb",
        "chestplatform",
        "chestspecial",
        "plushies",
        "worlddot",
    })) {
        return true;
    }

    return false;
}

bool isUiControlOrButton(std::string const& lower) {
    if (lower.find("btn") != std::string::npos ||
        lower.find("button") != std::string::npos) {
        return true;
    }
    return containsAny(lower, {
        "gj_arrow_01",
        "gj_arrow_02",
        "gj_arrow_03",
        "backarrowplain",
        "gj_editorarrow",
        "gj_checkon",
        "gj_checkoff",
        "gj_tabon",
        "gj_taboff",
        "_tab_on",
        "_tab_off",
        "gj_chrsel",
        "gj_select",
        "gj_infoicon",
        "dtrack_",
        "warplock",
        "controllerbtn_",
        "basecircle_",
        "baseaccount_",
        "basecategory_",
        "basecross_",
        "baseeditor_",
        "baseiconselect_",
        "baseleaderboard_",
        "basetab_",
        "ge_button_",
        "paim_menumusic_button",
    });
}

bool isMenuUiChrome(std::string const& lower) {
    return containsAny(lower, {
        "txt",
        "label",
        "table_",
        "topbar",
        "comment",
        "lock",
        "door",
        "uidot",
        "levelcomplete",
        "practicecomplete",
        "newbest",
        "checkpoint",
        "difficultyselected",
        "slider",
        "groove",
        "loadingcircle",
        "smalldot",
        "edit_barbg",
        "controller_outline",
        "square02",
        "square04",
        "panel",
        "box",
        "pathinnerbg",
        "pathselectbg",
        "foldericon",
        "deleteicon",
        "deleteallicon",
        "filtericon",
        "sorticon",
        "slikeicon",
        "srecenticon",
        "sdownloadicon",
        "sfollowedicon",
        "sfriendsicon",
        "smagicicon",
        "smodicon",
        "strendingicon",
        "gj_musicicon",
        "noteicon",
        "timeicon",
        "extendedicon",
        "deletefilter_",
        "edit_vline",
        "heartoff",
        "towerlockedarrow",
        "sideart",
        "ge_square",
        "mods-list-",
        "geode-list-",
        "tab-bg",
        "category-bg",
        "gj_logo",
        "robtoplogo",
        "discordicon",
        "yticon",
        "fbicon",
        "twicon",
        "twitchicon",
        "tiktokicon",
        "instaicon",
        "redditicon",
    });
}

constexpr std::array<char const*, 11> kUiSheetBases = {
    "GJ_LaunchSheet",
    "GJ_GameSheet03",
    "GJ_GameSheet04",
    "GauntletSheet",
    "TowerSheet",
    "SecretSheet",
    "TreasureRoomSheet",
    "WorldSheet",
    "GJ_PathSheet",
    "geode.loader/BlankSheet",
    "geode.loader/APISheet",
};

constexpr std::array<char const*, 46> kStandaloneBases = {
    "GJ_button_01", "GJ_button_02", "GJ_button_03", "GJ_button_04", "GJ_button_05",
    "GJ_button_06", "GJ_button_07", "GJ_button_08", "GJ_button_09", "GJ_button_10",
    "GJ_button_11", "GJ_button_12", "GJ_button_13", "GJ_button_14", "GJ_button_15",
    "GJ_square01", "GJ_square02", "GJ_square03", "GJ_square04", "GJ_square05", "GJ_square06",
    "slidergroove", "slidergroove2", "slidergroove_02",
    "sliderthumb", "sliderthumbsel",
    "loadingCircle", "smallDot",
    "controller_outline",
    "GJ_colorThumbBtn", "GJ_colorThumbSBtn", "GJ_moveBtn", "GJ_moveSBtn",
    "square04_001",
    "geode.loader/GE_button_01",
    "geode.loader/GE_button_02",
    "geode.loader/GE_button_03",
    "geode.loader/GE_button_05",
    "geode.loader/GE_square01",
    "geode.loader/GE_square02",
    "geode.loader/GE_square03",
    "geode.loader/slider-groove",
    "geode.loader/slider-groove-2",
    "geode.loader/sliderthumb",
    "geode.loader/sliderthumbsel",
    "flozwer.paimbnails2/paim_menuMusic_button",
};

constexpr std::array<char const*, 5> kPanelBases = {
    "square02b_001",
    "square02b_small",
    "square02b_002",
    "square02c_001",
    "square02d_001",
};

}  // namespace

bool LiveSpriteCatalog::isSkippedSheet(std::string_view sheetBaseName) {
    if (sheetBaseName.empty()) return false;
    if (UiSpriteCatalog::isGameplaySheet(sheetBaseName)) return true;
    if (startsWith(sheetBaseName, "PlayerExplosion_")) return true;
    if (endsWith(sheetBaseName, "_AnimDesc")) return true;
    return sheetBaseName == "CCControlColourPickerSpriteSheet"
        || sheetBaseName == "GJ_LaunchSheet2"
        || sheetBaseName == "GJ_GameSheetEditor"
        || sheetBaseName == "GJ_ShopSheet"
        || sheetBaseName == "GJ_ShopSheet01"
        || sheetBaseName == "GJ_ShopSheet02"
        || sheetBaseName == "GJ_ShopSheet03"
        || sheetBaseName == "DungeonSheet"
        || sheetBaseName == "GJ_ParticleSheet";
}

bool LiveSpriteCatalog::shouldTintFrame(std::string_view frameName,
                                        std::string_view sheetBaseName) {
    if (isSkippedSheet(sheetBaseName)) return false;
    if (sheetBaseName == "geode.loader/BlankSheet" || sheetBaseName == "BlankSheet") {
        return true;
    }

    auto lower = toLower(frameName);

    if (isGameplayEffectFrame(lower)) return false;
    if (isSemanticOrVanillaArt(lower)) return false;

    // Standalone square01..06 / GJ_square01..06 (without GJ_square07 which is excluded above)
    if (lower.find("gj_square") != std::string::npos) return true;

    if (isUiControlOrButton(lower)) return true;
    if (isMenuUiChrome(lower)) return true;

    return false;
}

std::span<char const* const> LiveSpriteCatalog::uiSheetBases() {
    return kUiSheetBases;
}

std::span<char const* const> LiveSpriteCatalog::standaloneBases() {
    return kStandaloneBases;
}

std::span<char const* const> LiveSpriteCatalog::panelBases() {
    return kPanelBases;
}

}  // namespace paimon::texture_studio
