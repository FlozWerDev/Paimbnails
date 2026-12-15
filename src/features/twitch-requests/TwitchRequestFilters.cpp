#include "TwitchRequestFilters.hpp"

#include "TwitchRequestManager.hpp"
#include "services/TwitchLevelBriefCache.hpp"
#include "../../utils/Localization.hpp"

#include <algorithm>
#include <bit>

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

char const* modeName(ModeFilter mode) {
    switch (mode) {
        case ModeFilter::Classic: return tx("Clasico", "Classic");
        case ModeFilter::Platformer: return tx("Plataformas", "Platformer");
        default: return tx("Todos", "All");
    }
}

int difficultySlotOf(int difficulty) {
    if (difficulty < 0) return 7;                 // auto
    if (difficulty >= 6) return 6;                // cualquier demon
    return std::clamp(difficulty, 0, 5);
}

int onlySlot(uint32_t mask) {
    return std::countr_zero(mask);
}

std::string countLabel(uint32_t mask, char const* suffix) {
    return std::to_string(std::popcount(mask)) + suffix;
}

} // namespace

std::vector<std::string> modeFilterNames() {
    return {
        modeName(ModeFilter::All),
        modeName(ModeFilter::Classic),
        modeName(ModeFilter::Platformer),
    };
}

char const* difficultySlotName(int slot) {
    switch (slot) {
        case 1: return tx("Facil", "Easy");
        case 2: return "Normal";
        case 3: return tx("Dificil", "Hard");
        case 4: return tx("Muy dificil", "Harder");
        case 5: return tx("Insano", "Insane");
        case 6: return "Demon";
        case 7: return "Auto";
        default: return tx("Sin calificar", "Unrated");
    }
}

char const* lengthSlotName(int slot) {
    switch (slot) {
        case 1: return "Short";
        case 2: return "Medium";
        case 3: return "Long";
        case 4: return "XL";
        default: return "Tiny";
    }
}

int difficultySlotSprite(int slot) {
    if (slot == 7) return -1;
    return std::clamp(slot, 0, 6);
}

std::string videoRuleSummary(VideoRequirementRule const& rule) {
    std::string text = modeName(rule.mode);
    text += " - ";
    uint32_t const mask = rule.difficulties & kAllDifficulties;
    if (mask == 0 || mask == kAllDifficulties) {
        text += tx("Todas las dif.", "All diffs");
    } else if (std::popcount(mask) == 1) {
        text += difficultySlotName(onlySlot(mask));
    } else {
        // Range formatting only makes sense for the contiguous standard ladder (slots 1..5: Easy..Insane).
        int first = -1;
        int last = -1;
        bool isStandardRange = (mask & ~0x3Eu) == 0;
        if (isStandardRange) {
            for (int i = 1; i <= 5; ++i) {
                if (mask & (1u << i)) {
                    if (first == -1) first = i;
                    else if (last != i - 1) isStandardRange = false;
                    last = i;
                }
            }
        }
        if (isStandardRange && first != -1 && last > first) {
            text += difficultySlotName(first);
            text += " - ";
            text += difficultySlotName(last);
        } else if (std::popcount(mask) <= 3) {
            bool firstItem = true;
            for (int i = 0; i < kDifficultySlotCount; ++i) {
                if (!(mask & (1u << i))) continue;
                if (!firstItem) text += ", ";
                firstItem = false;
                text += difficultySlotName(i);
            }
        } else {
            text += countLabel(mask, tx(" dif", " diff"));
        }
    }
    return text;
}

std::string filterSummary(RequestFilters const& filters) {
    std::string summary;
    auto add = [&summary](std::string text) {
        if (!summary.empty()) summary += "/";
        summary += text;
    };

    if (filters.mode != ModeFilter::All) add(modeName(filters.mode));

    if (!filters.allDifficulties()) {
        uint32_t const mask = filters.difficulties & kAllDifficulties;
        add(std::popcount(mask) == 1
            ? difficultySlotName(onlySlot(mask))
            : countLabel(mask, tx(" dif", " diff")));
    }

    if (!filters.allLengths()) {
        uint32_t const mask = filters.lengths & kAllLengths;
        add(std::popcount(mask) == 1
            ? lengthSlotName(onlySlot(mask))
            : countLabel(mask, tx(" long", " len")));
    }

    if (!filters.videoRules.empty()) {
        add(std::to_string(filters.videoRules.size()) + " vid req");
    }

    if (filters.verifiedOnly) add(tx("Verificados", "Verified"));
    if (filters.maxPerUser > 0) add(std::to_string(filters.maxPerUser) + "/usr");
    if (filters.cooldownSeconds > 0) {
        add(std::to_string(filters.cooldownSeconds) + "s");
    }
    if (!filters.blockDuplicates) add(tx("Repetidos", "Duplicates"));

    return summary;
}

bool matchesFilters(
    RequestFilters const& filters,
    int difficulty,
    int length,
    bool platformer,
    bool hasVideo
) {
    if (filters.mode == ModeFilter::Classic && platformer) return false;
    if (filters.mode == ModeFilter::Platformer && !platformer) return false;

    if (!filters.allDifficulties()) {
        uint32_t const bit = 1u << difficultySlotOf(difficulty);
        if (!(filters.difficulties & bit)) return false;
    }

    // platformer levels have no length of their own, so mode alone decides.
    if (!platformer && !filters.allLengths()) {
        uint32_t const bit = 1u << std::clamp(length, 0, kLengthSlotCount - 1);
        if (!(filters.lengths & bit)) return false;
    }

    if (!hasVideo && !filters.videoRules.empty()) {
        int const slot = difficultySlotOf(difficulty);
        uint32_t const bit = 1u << slot;
        for (auto const& rule : filters.videoRules) {
            if (rule.mode == ModeFilter::Classic && platformer) continue;
            if (rule.mode == ModeFilter::Platformer && !platformer) continue;
            // Empty mask means all difficulties require video.
            uint32_t const mask = rule.difficulties & kAllDifficulties;
            if (mask == 0 || (mask & bit)) return false;
        }
    }

    return true;
}

std::optional<bool> requestPasses(int levelID, bool hasVideo) {
    auto const& filters = TwitchRequestManager::get().filters();
    if (!filters.hasLevelFilters()) return true;

    if (!hasVideo && !filters.videoRules.empty()) {
        for (auto const& rule : filters.videoRules) {
            if (rule.mode != ModeFilter::All) continue;
            uint32_t const mask = rule.difficulties & kAllDifficulties;
            if (mask == 0 || mask == kAllDifficulties) return false;
        }
    }

    auto& cache = TwitchLevelBriefCache::get();
    auto const* brief = cache.peek(levelID);
    if (!brief) {
        // filters resolve with the ui closed too, so background video filtering works.
        cache.request(levelID);
        return std::nullopt;
    }
    // dead ids stay visible so they can be deleted.
    if (!brief->found) return true;

    return matchesFilters(filters, brief->filterDifficulty, brief->length, brief->platformer, hasVideo);
}

} // namespace paimon::twitch
