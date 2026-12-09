#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace paimon::foryou {

// index is difficulty bucket 0..6 (0 = na/auto, 1..5 = easy..insane, 6 = demon).
inline constexpr size_t kDifficultyBuckets = 7;
// 0..4 = tiny..xl; 5 = platformer.
inline constexpr size_t kLengthBuckets = 6;

struct ResolvedDifficulty {
    int bucket = 0;      // 0..6 (multiplied by 10 in stored TasteProfile::difficulty)
    int demonTier = 0;   // 0 = n/a, 1=Easy, 2=Medium, 3=Hard, 4=Insane, 5=Extreme
    bool isAuto = false;
};

inline int mapRawDemonDifficulty(int rawDemonDifficulty) {
    switch (rawDemonDifficulty) {
        case 3:  return 1; // Easy Demon
        case 4:  return 2; // Medium Demon
        case 0:  return 3; // Hard Demon
        case 5:  return 4; // Insane Demon
        case 6:  return 5; // Extreme Demon
        default: return 3;
    }
}

inline int bucketFromStars(int stars) {
    if (stars <= 1) return 0;
    if (stars == 2) return 1;
    if (stars == 3) return 2;
    if (stars <= 5) return 3;
    if (stars <= 7) return 4;
    if (stars <= 9) return 5;
    return 6;
}

inline ResolvedDifficulty resolveDifficultyFromRaw(
    bool isAuto,
    bool isDemon,
    int rawDemonDifficulty,
    bool isMainLevel,
    int rawDifficulty,
    int avgDifficulty,
    int stars,
    int starsRequested
) {
    if (isAuto) {
        return {0, 0, true};
    }
    if (isDemon) {
        return {6, mapRawDemonDifficulty(rawDemonDifficulty), false};
    }

    int d = isMainLevel ? rawDifficulty : avgDifficulty;
    if (d <= 0) {
        int s = stars > 0 ? stars : starsRequested;
        if (s == 1) {
            return {0, 0, true};
        }
        return {std::clamp(bucketFromStars(s), 0, 6), 0, false};
    }

    return {std::clamp(d, 0, 6), 0, false};
}

inline int migrateLegacyDifficulty(int storedDiff, int stars) {
    if (storedDiff > 0 && storedDiff <= 6) {
        return storedDiff * 10;
    }
    if (storedDiff == 0 && stars > 0) {
        return bucketFromStars(stars) * 10;
    }
    return std::clamp(storedDiff, 0, 60);
}

inline int migrateLegacyDemonDifficulty(int storedDemonDiff, bool isDemon) {
    if (!isDemon) return 0;
    return mapRawDemonDifficulty(storedDemonDiff);
}

// 0=Unrated, 1=StarRated, 2=Featured, 3=Epic, 4=Legendary, 5=Mythic.
inline int ratingTierOf(int stars, bool featured, int epicTier) {
    if (epicTier >= 3) return 5;
    if (epicTier == 2) return 4;
    if (epicTier == 1) return 3;
    if (featured)      return 2;
    if (stars > 0)     return 1;
    return 0;
}

inline std::string formatDifficultyFilter(int preferredDifficulty, int secondaryDifficulty = 0) {
    int bucket = preferredDifficulty / 10;
    if (bucket == 6) {
        return "-2";
    }
    if (bucket >= 1 && bucket <= 5) {
        int secBucket = secondaryDifficulty / 10;
        if (secBucket >= 1 && secBucket <= 5 && secBucket != bucket) {
            return std::to_string(bucket) + "," + std::to_string(secBucket);
        }
        return std::to_string(bucket);
    }
    return "-";
}

inline int formatDemonFilter(int preferredDifficulty, int preferredDemonDifficulty) {
    if (preferredDifficulty == 60 && preferredDemonDifficulty >= 1 && preferredDemonDifficulty <= 5) {
        return preferredDemonDifficulty;
    }
    return 0;
}

inline std::string formatLengthFilter(
    int preferredLength,
    float platformerRatio,
    std::array<float, kLengthBuckets> const& lengthHist
) {
    if (platformerRatio >= 0.70f) {
        return "5";
    }
    if (platformerRatio <= 0.20f && preferredLength >= 0 && preferredLength <= 4) {
        if (lengthHist[preferredLength] >= 0.55f) {
            return std::to_string(preferredLength);
        }
        int bestAdj = -1;
        float bestAdjMass = 0.149999f;
        if (preferredLength > 0 && lengthHist[preferredLength - 1] > bestAdjMass) {
            bestAdjMass = lengthHist[preferredLength - 1];
            bestAdj = preferredLength - 1;
        }
        if (preferredLength < 4 && lengthHist[preferredLength + 1] > bestAdjMass) {
            bestAdj = preferredLength + 1;
        }
        if (bestAdj >= 0) {
            int lo = std::min(preferredLength, bestAdj);
            int hi = std::max(preferredLength, bestAdj);
            return std::to_string(lo) + "," + std::to_string(hi);
        }
        return std::to_string(preferredLength);
    }
    return "-";
}

struct InteractionSignals {
    int playCount = 0;
    float playSeconds = 0.f;
    int attempts = 0;
    int bestPercent = 0;
    bool completed = false;
    int vote = 0;           // +1 liked, -1 disliked, 0 none
    bool favoriteLevel = false;
    int thumbnailRating = 0; // 1..5, 0 unrated
    bool dismissed = false;
};

inline float computeInteractionWeight(
    InteractionSignals const& s,
    float ageDays,
    bool isFavoriteCreator,
    bool isFollowedCreator
) {
    float w = 0.f;

    if (s.vote > 0)           w += 6.f;
    else if (s.vote < 0)      w -= 8.f;
    if (s.favoriteLevel)      w += 7.f;
    if (s.dismissed)          w -= 5.5f;
    if (s.thumbnailRating > 0) {
        w += static_cast<float>(std::clamp(s.thumbnailRating, 1, 5) - 3) * 1.2f;
    }

    bool const bounced = !s.completed && s.playCount <= 1 &&
                         s.playSeconds > 0.f && s.playSeconds < 15.f &&
                         s.bestPercent < 15 && s.vote <= 0 && !s.favoriteLevel;
    if (bounced) {
        w -= 1.5f;
    } else {
        if (s.completed)               w += 4.5f;
        else if (s.bestPercent >= 70)  w += 2.5f;
        else if (s.bestPercent >= 40)  w += 1.2f;
        else if (s.bestPercent >= 20)  w += 0.5f;

        if (s.playSeconds >= 20.f) {
            w += std::min(2.8f, std::log2(1.f + s.playSeconds / 30.f));
        }
        if (s.attempts >= 4) {
            w += std::min(1.8f, std::log2(static_cast<float>(s.attempts)) * 0.45f);
        }
    }

    if (isFavoriteCreator)      w += 2.5f;
    else if (isFollowedCreator) w += 1.2f;

    // Explicit negative feedback invariant: playtime/attempts must never flip dislike/dismiss positive.
    if (s.vote < 0)      w = std::min(w, -4.5f);
    else if (s.dismissed) w = std::min(w, -3.5f);

    // Soft-cap magnitude so one marathon level cannot dominate the whole taste profile.
    w = 13.f * std::tanh(w / 11.f);

    // Decay magnitude over time (120-day half-life).
    if (ageDays > 0.f) {
        w *= std::pow(0.5f, ageDays / 120.f);
    }

    return w;
}

inline float computeSeedPriorWeight(float empiricalWeight, float seedAgeDays) {
    float recency = 0.25f + 1.25f * std::pow(0.5f, std::max(0.f, seedAgeDays) / 21.f);
    return std::max(10.f, std::min(std::max(0.f, empiricalWeight), 200.f) * recency);
}

inline float computeDifficultyFit(
    int bucket,
    int demonTier,
    std::array<float, kDifficultyBuckets> const& diffHist,
    std::array<float, 6> const& demonHist,
    int preferredDifficulty,
    int preferredDemonDifficulty
) {
    int b = std::clamp(bucket, 0, static_cast<int>(kDifficultyBuckets) - 1);
    float fit = diffHist[b];
    if (b > 0) fit += 0.40f * diffHist[b - 1];
    if (b + 1 < static_cast<int>(kDifficultyBuckets)) fit += 0.40f * diffHist[b + 1];
    if (b > 1) fit += 0.10f * diffHist[b - 2];
    if (b + 2 < static_cast<int>(kDifficultyBuckets)) fit += 0.10f * diffHist[b + 2];

    if (preferredDifficulty >= 10 && b >= 1) {
        int prefBucket = std::clamp(preferredDifficulty / 10, 1, 6);
        int dist = std::abs(b - prefBucket);
        if (fit < 0.08f && dist >= 2) {
            fit -= std::min(1.1f, 0.35f * static_cast<float>(dist));
        }
    }

    if (b == 6 && demonTier >= 1 && demonTier <= 5) {
        float demonTotal = 0.f;
        for (int i = 1; i <= 5; i++) demonTotal += demonHist[i];

        if (demonTotal > 0.01f) {
            float dFit = demonHist[demonTier];
            if (demonTier > 1) dFit += 0.45f * demonHist[demonTier - 1];
            if (demonTier < 5) dFit += 0.45f * demonHist[demonTier + 1];

            if (dFit > 0.f) {
                fit *= (0.55f + 1.05f * std::min(1.f, dFit));
            } else {
                fit = fit * 0.35f - 0.55f;
            }
        } else if (preferredDemonDifficulty >= 1 && preferredDemonDifficulty <= 5) {
            int dDist = std::abs(demonTier - preferredDemonDifficulty);
            if (dDist == 0)      fit *= 1.5f;
            else if (dDist == 1) fit *= 0.95f;
            else                 fit = fit * 0.4f - 0.45f;
        }
    }

    return std::clamp(fit, -1.2f, 1.8f);
}

inline float computeLengthFit(
    int lengthBucket,
    bool platformer,
    std::array<float, kLengthBuckets> const& lengthHist,
    float platformerRatio
) {
    if (platformer) {
        return 0.5f * lengthHist[5] + (platformerRatio - 0.5f) * 1.2f;
    }
    int b = std::clamp(lengthBucket, 0, 4);
    float fit = lengthHist[b];
    if (b > 0) fit += 0.35f * lengthHist[b - 1];
    if (b < 4) fit += 0.35f * lengthHist[b + 1];

    float classicTotal = 0.f;
    for (int i = 0; i <= 4; i++) classicTotal += lengthHist[i];
    if (classicTotal > 0.25f && fit < 0.08f) {
        fit -= 0.25f;
    }
    return std::clamp(fit, -0.5f, 1.35f);
}

inline float computeEnjoymentPrior(int likes, int downloads) {
    float safeLikes = static_cast<float>(std::max(0, likes));
    float safeDownloads = static_cast<float>(std::max(0, downloads));
    float ratio = (safeLikes + 12.f) / (safeDownloads + 200.f);
    float ratioScore = std::clamp((ratio - 0.03f) / 0.14f, 0.f, 1.f);
    float popScore = std::min(1.f, std::log10(1.f + safeLikes) / 5.f);
    return 0.65f * ratioScore + 0.35f * popScore;
}

inline float computeTagConfidence(int taggedSignalCount, size_t pinnedTagCount) {
    float raw = static_cast<float>(std::max(0, taggedSignalCount) + 2 * static_cast<int>(pinnedTagCount)) / 5.f;
    return std::clamp(raw, 0.f, 1.f);
}

struct ReasonSelection {
    std::string key;
    std::string arg;
};

inline ReasonSelection pickDominantReason(
    float tagContrib,
    std::string const& bestTag,
    float creatorContrib,
    bool isFavoriteCreator,
    std::string const& creatorName,
    float songContrib,
    float difficultyContrib
) {
    float bestScore = 0.f;
    ReasonSelection out{"foryou.reason_discover", ""};

    if (!bestTag.empty() && tagContrib > 0.65f && tagContrib >= bestScore) {
        bestScore = tagContrib;
        out = {"foryou.reason_tag", bestTag};
    }
    if ((isFavoriteCreator || creatorContrib > 0.65f) && !creatorName.empty() && creatorContrib >= bestScore) {
        bestScore = creatorContrib;
        out = {isFavoriteCreator ? "foryou.reason_fav_creator" : "foryou.reason_creator", creatorName};
    }
    if (songContrib > 0.45f && songContrib >= bestScore) {
        bestScore = songContrib;
        out = {"foryou.reason_song", ""};
    }
    if (difficultyContrib > 0.45f && difficultyContrib >= bestScore) {
        out = {"foryou.reason_difficulty", ""};
    }

    return out;
}

} // namespace paimon::foryou
