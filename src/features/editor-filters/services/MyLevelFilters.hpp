#pragma once

#include <Geode/Geode.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <algorithm>
#include <cctype>
#include <string>

namespace paimon::editorfilters {

enum class TriState { Any = 0, Yes = 1, No = 2 };

enum class SortMode {
    Default = 0,
    NameAsc,
    NameDesc,
    Newest,
    Oldest,
    MostObjects,
    LeastObjects,
    Longest,
    Shortest,
    MostWorkTime,
    MostAttempts,
    MostCoins,
};

struct FilterState {
    // length buckets (gjgamelevel::m_levelLength: 0..4, plus platformer).
    bool tiny = false;
    bool shortLen = false;
    bool medium = false;
    bool longLen = false;
    bool xl = false;
    bool platformer = false;

    bool verified = false;
    bool unverified = false;
    int folder = -1; // -1 = any, 0 = no folder, >0 = folder id
    std::string songID;

    std::string nameQuery;
    int minObjects = 0;
    int maxObjects = 0;
    int minWorkMinutes = 0;

    TriState customSong = TriState::Any;
    TriState uploaded = TriState::Any;
    TriState twoPlayer = TriState::Any;
    TriState coins = TriState::Any;
    TriState lowDetail = TriState::Any;
    TriState copied = TriState::Any;
    TriState unlisted = TriState::Any;
    TriState modified = TriState::Any;

    bool searchDesc = false;
    bool invertMatch = false;

    SortMode sort = SortMode::Default;
};

inline FilterState& state() {
    static FilterState s;
    return s;
}

inline bool anyLengthFilter() {
    auto& f = state();
    return f.tiny || f.shortLen || f.medium || f.longLen || f.xl || f.platformer;
}

inline bool anyVerificationFilter() {
    auto& f = state();
    return f.verified || f.unverified;
}

inline bool hasFilterCriteria() {
    auto& f = state();
    return anyLengthFilter() || anyVerificationFilter() || f.folder >= 0
        || !f.songID.empty() || !f.nameQuery.empty()
        || f.minObjects > 0 || f.maxObjects > 0 || f.minWorkMinutes > 0
        || f.customSong != TriState::Any || f.uploaded != TriState::Any
        || f.twoPlayer != TriState::Any || f.coins != TriState::Any
        || f.lowDetail != TriState::Any || f.copied != TriState::Any
        || f.unlisted != TriState::Any || f.modified != TriState::Any;
}

inline bool anyActive() {
    return hasFilterCriteria();
}

inline int activeFilterCount() {
    auto& f = state();
    int count = 0;
    if (anyLengthFilter()) ++count;
    if (anyVerificationFilter()) ++count;
    if (f.folder >= 0) ++count;
    if (!f.nameQuery.empty()) ++count;
    if (!f.songID.empty()) ++count;
    if (f.minObjects > 0 || f.maxObjects > 0) ++count;
    if (f.minWorkMinutes > 0) ++count;
    if (f.customSong != TriState::Any) ++count;
    if (f.uploaded != TriState::Any) ++count;
    if (f.twoPlayer != TriState::Any) ++count;
    if (f.coins != TriState::Any) ++count;
    if (f.lowDetail != TriState::Any) ++count;
    if (f.copied != TriState::Any) ++count;
    if (f.unlisted != TriState::Any) ++count;
    if (f.modified != TriState::Any) ++count;
    if (f.invertMatch && hasFilterCriteria()) ++count;
    return count;
}

inline bool anySort() {
    return state().sort != SortMode::Default;
}

inline void reset() {
    state() = FilterState{};
}

namespace detail {
    inline std::string toLower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    inline bool triOk(TriState want, bool value) {
        if (want == TriState::Any) return true;
        return (want == TriState::Yes) == value;
    }

    inline TriState clampTriState(int v) {
        return static_cast<TriState>(std::clamp(v, 0, 2));
    }
}

inline bool isPlatformerLevel(GJGameLevel* level) {
    if (!level) return false;
    return level->isPlatformer() || level->m_levelLength == 5;
}

inline char const* lengthNameShort(GJGameLevel* level) {
    if (!level) return "";
    if (isPlatformerLevel(level)) return "Plat";
    switch (level->m_levelLength) {
        case 0: return "Tiny";
        case 1: return "Short";
        case 2: return "Medium";
        case 3: return "Long";
        case 4: return "XL";
        default: return "";
    }
}

inline std::string formatWorkTime(int seconds) {
    if (seconds <= 0) return "0m";
    if (seconds < 60) return fmt::format("{}s", seconds);
    int totalMins = seconds / 60;
    if (totalMins < 60) return fmt::format("{}m", totalMins);
    int hours = totalMins / 60;
    int mins = totalMins % 60;
    return mins > 0 ? fmt::format("{}h {}m", hours, mins) : fmt::format("{}h", hours);
}

inline bool matches(GJGameLevel* level) {
    if (!level) return false;
    auto& f = state();
    if (!hasFilterCriteria()) return true;

    bool rawMatch = true;

    if (anyLengthFilter()) {
        bool const isPlat = isPlatformerLevel(level);
        int const len = level->m_levelLength;
        bool const lengthOk =
            (!isPlat && ((len == 0 && f.tiny) || (len == 1 && f.shortLen)
                || (len == 2 && f.medium) || (len == 3 && f.longLen)
                || (len == 4 && f.xl)))
            || (isPlat && f.platformer);
        if (!lengthOk) rawMatch = false;
    }

    if (rawMatch && anyVerificationFilter()) {
        bool const isVerified = level->m_isVerified;
        if (!((isVerified && f.verified) || (!isVerified && f.unverified))) rawMatch = false;
    }

    if (rawMatch && f.folder >= 0 && level->m_levelFolder != f.folder) {
        rawMatch = false;
    }

    if (rawMatch && !f.songID.empty() && std::to_string(level->m_songID) != f.songID) {
        rawMatch = false;
    }

    if (rawMatch && !f.nameQuery.empty()) {
        std::string const q = detail::toLower(f.nameQuery);
        bool found = detail::toLower(level->m_levelName).find(q) != std::string::npos;
        if (!found && f.searchDesc) {
            std::string desc = level->getUnpackedLevelDescription();
            if (desc.empty()) desc = level->m_levelDesc;
            found = detail::toLower(desc).find(q) != std::string::npos;
        }
        if (!found) rawMatch = false;
    }

    if (rawMatch && (f.minObjects > 0 || f.maxObjects > 0)) {
        int const objs = level->m_objectCount.value();
        if (f.minObjects > 0 && objs < f.minObjects) rawMatch = false;
        if (f.maxObjects > 0 && objs > f.maxObjects) rawMatch = false;
    }

    if (rawMatch && f.minWorkMinutes > 0 && level->m_workingTime < f.minWorkMinutes * 60) {
        rawMatch = false;
    }

    // audioTrack is the official track slot; a non-zero songID means a Newgrounds/custom song.
    if (rawMatch && !detail::triOk(f.customSong, level->m_songID != 0)) rawMatch = false;
    if (rawMatch && !detail::triOk(f.uploaded, level->m_isUploaded || level->m_levelID.value() > 0)) rawMatch = false;
    if (rawMatch && !detail::triOk(f.twoPlayer, level->m_twoPlayerMode)) rawMatch = false;
    if (rawMatch && !detail::triOk(f.coins, level->m_coins > 0)) rawMatch = false;
    if (rawMatch && !detail::triOk(f.lowDetail, level->m_lowDetailMode)) rawMatch = false;
    if (rawMatch && !detail::triOk(f.copied, level->m_originalLevel.value() > 0)) rawMatch = false;
    if (rawMatch && !detail::triOk(f.unlisted, level->m_unlisted)) rawMatch = false;
    if (rawMatch && !detail::triOk(f.modified, level->m_hasBeenModified)) rawMatch = false;

    return f.invertMatch ? !rawMatch : rawMatch;
}

inline bool lessFor(SortMode mode, GJGameLevel* a, GJGameLevel* b) {
    switch (mode) {
        case SortMode::NameAsc:
            return detail::toLower(a->m_levelName) < detail::toLower(b->m_levelName);
        case SortMode::NameDesc:
            return detail::toLower(a->m_levelName) > detail::toLower(b->m_levelName);
        case SortMode::Newest:
            return a->m_timestamp > b->m_timestamp;
        case SortMode::Oldest:
            return a->m_timestamp < b->m_timestamp;
        case SortMode::MostObjects:
            return a->m_objectCount.value() > b->m_objectCount.value();
        case SortMode::LeastObjects:
            return a->m_objectCount.value() < b->m_objectCount.value();
        case SortMode::Longest:
            return a->m_levelLength > b->m_levelLength;
        case SortMode::Shortest:
            return a->m_levelLength < b->m_levelLength;
        case SortMode::MostWorkTime:
            return a->m_workingTime > b->m_workingTime;
        case SortMode::MostAttempts:
            return a->m_attempts.value() > b->m_attempts.value();
        case SortMode::MostCoins:
            return a->m_coins > b->m_coins;
        default:
            return false;
    }
}

inline char const* sortLabel(SortMode mode, bool es = false) {
    switch (mode) {
        case SortMode::NameAsc:      return es ? "Orden: A-Z" : "Sort: A-Z";
        case SortMode::NameDesc:     return es ? "Orden: Z-A" : "Sort: Z-A";
        case SortMode::Newest:       return es ? "Orden: Reciente" : "Sort: Newest";
        case SortMode::Oldest:       return es ? "Orden: Antiguo" : "Sort: Oldest";
        case SortMode::MostObjects:  return es ? "Orden: +Objetos" : "Sort: +Objects";
        case SortMode::LeastObjects: return es ? "Orden: -Objetos" : "Sort: -Objects";
        case SortMode::Longest:      return es ? "Orden: +Largo" : "Sort: Longest";
        case SortMode::Shortest:     return es ? "Orden: +Corto" : "Sort: Shortest";
        case SortMode::MostWorkTime: return es ? "Orden: +Tiempo" : "Sort: Work Time";
        case SortMode::MostAttempts: return es ? "Orden: +Intentos" : "Sort: Attempts";
        case SortMode::MostCoins:    return es ? "Orden: +Monedas" : "Sort: Coins";
        default:                     return es ? "Orden: Normal" : "Sort: Default";
    }
}

inline SortMode nextSort(SortMode mode, int dir) {
    int constexpr count = static_cast<int>(SortMode::MostCoins) + 1;
    int const v = (static_cast<int>(mode) + dir % count + count) % count;
    return static_cast<SortMode>(v);
}

inline void load() {
    auto* mod = geode::Mod::get();
    auto& f = state();
    f.tiny           = mod->getSavedValue<bool>("mylevels-filter-tiny", false);
    f.shortLen       = mod->getSavedValue<bool>("mylevels-filter-short", false);
    f.medium         = mod->getSavedValue<bool>("mylevels-filter-medium", false);
    f.longLen        = mod->getSavedValue<bool>("mylevels-filter-long", false);
    f.xl             = mod->getSavedValue<bool>("mylevels-filter-xl", false);
    f.platformer     = mod->getSavedValue<bool>("mylevels-filter-platformer", false);
    f.verified       = mod->getSavedValue<bool>("mylevels-filter-verified", false);
    f.unverified     = mod->getSavedValue<bool>("mylevels-filter-unverified", false);
    f.folder         = std::max(-1, mod->getSavedValue<int>("mylevels-filter-folder", -1));
    f.songID         = mod->getSavedValue<std::string>("mylevels-filter-songid", "");
    f.nameQuery      = mod->getSavedValue<std::string>("mylevels-filter-name", "");
    f.minObjects     = std::max(0, mod->getSavedValue<int>("mylevels-filter-minobj", 0));
    f.maxObjects     = std::max(0, mod->getSavedValue<int>("mylevels-filter-maxobj", 0));
    f.minWorkMinutes = std::max(0, mod->getSavedValue<int>("mylevels-filter-minwork", 0));
    f.customSong     = detail::clampTriState(mod->getSavedValue<int>("mylevels-filter-customsong", 0));
    f.uploaded       = detail::clampTriState(mod->getSavedValue<int>("mylevels-filter-uploaded", 0));
    f.twoPlayer      = detail::clampTriState(mod->getSavedValue<int>("mylevels-filter-twoplayer", 0));
    f.coins          = detail::clampTriState(mod->getSavedValue<int>("mylevels-filter-coins", 0));
    f.lowDetail      = detail::clampTriState(mod->getSavedValue<int>("mylevels-filter-ldm", 0));
    f.copied         = detail::clampTriState(mod->getSavedValue<int>("mylevels-filter-copied", 0));
    f.unlisted       = detail::clampTriState(mod->getSavedValue<int>("mylevels-filter-unlisted", 0));
    f.modified       = detail::clampTriState(mod->getSavedValue<int>("mylevels-filter-modified", 0));
    f.searchDesc     = mod->getSavedValue<bool>("mylevels-filter-searchdesc", false);
    f.invertMatch    = mod->getSavedValue<bool>("mylevels-filter-invert", false);
    int const sortRaw = mod->getSavedValue<int>("mylevels-filter-sort", 0);
    f.sort           = static_cast<SortMode>(std::clamp(sortRaw, 0, static_cast<int>(SortMode::MostCoins)));
}

inline void save() {
    auto* mod = geode::Mod::get();
    auto& f = state();
    mod->setSavedValue<bool>("mylevels-filter-tiny", f.tiny);
    mod->setSavedValue<bool>("mylevels-filter-short", f.shortLen);
    mod->setSavedValue<bool>("mylevels-filter-medium", f.medium);
    mod->setSavedValue<bool>("mylevels-filter-long", f.longLen);
    mod->setSavedValue<bool>("mylevels-filter-xl", f.xl);
    mod->setSavedValue<bool>("mylevels-filter-platformer", f.platformer);
    mod->setSavedValue<bool>("mylevels-filter-verified", f.verified);
    mod->setSavedValue<bool>("mylevels-filter-unverified", f.unverified);
    mod->setSavedValue<int>("mylevels-filter-folder", f.folder);
    mod->setSavedValue<std::string>("mylevels-filter-songid", f.songID);
    mod->setSavedValue<std::string>("mylevels-filter-name", f.nameQuery);
    mod->setSavedValue<int>("mylevels-filter-minobj", f.minObjects);
    mod->setSavedValue<int>("mylevels-filter-maxobj", f.maxObjects);
    mod->setSavedValue<int>("mylevels-filter-minwork", f.minWorkMinutes);
    mod->setSavedValue<int>("mylevels-filter-customsong", static_cast<int>(f.customSong));
    mod->setSavedValue<int>("mylevels-filter-uploaded", static_cast<int>(f.uploaded));
    mod->setSavedValue<int>("mylevels-filter-twoplayer", static_cast<int>(f.twoPlayer));
    mod->setSavedValue<int>("mylevels-filter-coins", static_cast<int>(f.coins));
    mod->setSavedValue<int>("mylevels-filter-ldm", static_cast<int>(f.lowDetail));
    mod->setSavedValue<int>("mylevels-filter-copied", static_cast<int>(f.copied));
    mod->setSavedValue<int>("mylevels-filter-unlisted", static_cast<int>(f.unlisted));
    mod->setSavedValue<int>("mylevels-filter-modified", static_cast<int>(f.modified));
    mod->setSavedValue<bool>("mylevels-filter-searchdesc", f.searchDesc);
    mod->setSavedValue<bool>("mylevels-filter-invert", f.invertMatch);
    mod->setSavedValue<int>("mylevels-filter-sort", static_cast<int>(f.sort));
}

} // namespace paimon::editorfilters
