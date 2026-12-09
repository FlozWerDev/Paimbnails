#include "../src/features/foryou/services/ForYouMath.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <iostream>

using namespace paimon::foryou;

namespace {

void testDifficultyResolution() {
    // Online levels ship m_difficulty == 0 and encode face in avgDifficulty (m_ratingsSum / m_ratings).
    {
        auto r = resolveDifficultyFromRaw(false, false, 0, false, 0, 3, 5, 5);
        assert(r.bucket == 3 && r.demonTier == 0 && !r.isAuto);
    }
    // Online Easy Demon: m_demon > 0, m_demonDifficulty == 3.
    {
        auto r = resolveDifficultyFromRaw(false, true, 3, false, 0, 5, 10, 10);
        assert(r.bucket == 6 && r.demonTier == 1 && !r.isAuto);
    }
    // Online Medium Demon: m_demonDifficulty == 4.
    {
        auto r = resolveDifficultyFromRaw(false, true, 4, false, 0, 5, 10, 10);
        assert(r.bucket == 6 && r.demonTier == 2);
    }
    // Online Hard Demon: m_demonDifficulty == 0.
    {
        auto r = resolveDifficultyFromRaw(false, true, 0, false, 0, 5, 10, 10);
        assert(r.bucket == 6 && r.demonTier == 3);
    }
    // Online Insane Demon: m_demonDifficulty == 5.
    {
        auto r = resolveDifficultyFromRaw(false, true, 5, false, 0, 5, 10, 10);
        assert(r.bucket == 6 && r.demonTier == 4);
    }
    // Online Extreme Demon: m_demonDifficulty == 6.
    {
        auto r = resolveDifficultyFromRaw(false, true, 6, false, 0, 5, 10, 10);
        assert(r.bucket == 6 && r.demonTier == 5);
    }
    // Auto level.
    {
        auto r = resolveDifficultyFromRaw(true, false, 0, false, 0, 0, 1, 1);
        assert(r.bucket == 0 && r.isAuto);
    }
    // Main level uses raw m_difficulty.
    {
        auto r = resolveDifficultyFromRaw(false, false, 0, true, 4, 0, 7, 0);
        assert(r.bucket == 4 && r.demonTier == 0);
    }
    // Unrated fallback uses starsRequested.
    {
        auto r = resolveDifficultyFromRaw(false, false, 0, false, 0, 0, 0, 6);
        assert(r.bucket == 4 && !r.isAuto);
    }
    // Star-based fallback when avgDifficulty is missing.
    {
        auto r = resolveDifficultyFromRaw(false, false, 0, false, 0, 0, 8, 0);
        assert(r.bucket == 5 && !r.isAuto);
    }
}

void testLegacyMigration() {
    assert(migrateLegacyDifficulty(3, 5) == 30);
    assert(migrateLegacyDifficulty(0, 7) == 40);
    assert(migrateLegacyDifficulty(0, 10) == 60);
    assert(migrateLegacyDifficulty(50, 8) == 50);

    assert(migrateLegacyDemonDifficulty(3, true) == 1);
    assert(migrateLegacyDemonDifficulty(4, true) == 2);
    assert(migrateLegacyDemonDifficulty(0, true) == 3);
    assert(migrateLegacyDemonDifficulty(5, true) == 4);
    assert(migrateLegacyDemonDifficulty(6, true) == 5);
    assert(migrateLegacyDemonDifficulty(5, false) == 0);
}

void testSearchFilters() {
    assert(formatDifficultyFilter(60, 0) == "-2");
    assert(formatDifficultyFilter(60, 30) == "-2");
    assert(formatDifficultyFilter(30, 0) == "3");
    assert(formatDifficultyFilter(30, 40) == "3,4");
    assert(formatDifficultyFilter(0, 0) == "-");

    assert(formatDemonFilter(60, 1) == 1);
    assert(formatDemonFilter(60, 5) == 5);
    assert(formatDemonFilter(60, 0) == 0);
    assert(formatDemonFilter(30, 5) == 0);

    std::array<float, kLengthBuckets> platHist{0.f, 0.f, 0.f, 0.f, 0.f, 1.f};
    assert(formatLengthFilter(5, 0.9f, platHist) == "5");

    std::array<float, kLengthBuckets> strongMed{0.05f, 0.1f, 0.7f, 0.1f, 0.05f, 0.f};
    assert(formatLengthFilter(2, 0.f, strongMed) == "2");

    std::array<float, kLengthBuckets> medLong{0.f, 0.1f, 0.45f, 0.35f, 0.1f, 0.f};
    assert(formatLengthFilter(2, 0.f, medLong) == "2,3");

    std::array<float, kLengthBuckets> mixedMode{0.2f, 0.2f, 0.2f, 0.f, 0.f, 0.4f};
    assert(formatLengthFilter(2, 0.4f, mixedMode) == "-");
}

void testInteractionWeights() {
    // Disliked level remains strongly negative even after long playtime & attempts.
    InteractionSignals disliked;
    disliked.playCount = 10;
    disliked.playSeconds = 400.f;
    disliked.attempts = 120;
    disliked.bestPercent = 85;
    disliked.vote = -1;
    assert(computeInteractionWeight(disliked, 0.f, false, false) < -4.0f);

    // Dismissed level also stays negative regardless of prior attempts.
    InteractionSignals dismissed;
    dismissed.playCount = 3;
    dismissed.playSeconds = 120.f;
    dismissed.attempts = 20;
    dismissed.bestPercent = 45;
    dismissed.dismissed = true;
    assert(computeInteractionWeight(dismissed, 0.f, false, false) < -3.0f);

    // Quick bounce (<15s, <15%, single play) is negative.
    InteractionSignals bounced;
    bounced.playCount = 1;
    bounced.playSeconds = 7.f;
    bounced.attempts = 2;
    bounced.bestPercent = 9;
    assert(computeInteractionWeight(bounced, 0.f, false, false) < -1.0f);

    // Soft-cap keeps marathon grind bounded.
    InteractionSignals marathon;
    marathon.completed = true;
    marathon.vote = 1;
    marathon.favoriteLevel = true;
    marathon.playSeconds = 100000.f;
    marathon.attempts = 50000;
    float wMarathon = computeInteractionWeight(marathon, 0.f, true, false);
    assert(wMarathon > 10.f && wMarathon <= 13.01f);

    // Decay preserves negative sign.
    float wOldDislike = computeInteractionWeight(disliked, 240.f, false, false);
    assert(wOldDislike < 0.f && std::fabs(wOldDislike) < std::fabs(computeInteractionWeight(disliked, 0.f, false, false)));
}

void testBayesianSeedAndFits() {
    // Fresh explicit seed stays meaningful even alongside existing empirical weight, and decays with age.
    float freshPrior = computeSeedPriorWeight(80.f, 0.f);
    float oldPrior = computeSeedPriorWeight(80.f, 42.f);
    assert(freshPrior > 80.f);
    assert(oldPrior < freshPrior);
    assert(computeSeedPriorWeight(2.f, 0.f) >= 10.f);

    // Difficulty fit for an Extreme Demon player.
    std::array<float, kDifficultyBuckets> diffHist{0.f, 0.f, 0.f, 0.f, 0.f, 0.1f, 0.9f};
    std::array<float, 6> demonHist{0.f, 0.f, 0.f, 0.05f, 0.25f, 0.70f};
    float extremeFit = computeDifficultyFit(6, 5, diffHist, demonHist, 60, 5);
    float insaneDemonFit = computeDifficultyFit(6, 4, diffHist, demonHist, 60, 5);
    float easyDemonFit = computeDifficultyFit(6, 1, diffHist, demonHist, 60, 5);
    float easyLevelFit = computeDifficultyFit(1, 0, diffHist, demonHist, 60, 5);
    assert(extremeFit > insaneDemonFit);
    assert(insaneDemonFit > easyDemonFit);
    assert(easyDemonFit > easyLevelFit);
    assert(easyLevelFit < 0.f);
}

void testEnjoymentAndReasons() {
    // High like-to-download modern gem outranks inflated low-ratio spam.
    float gem = computeEnjoymentPrior(4500, 22000);
    float bloated = computeEnjoymentPrior(4500, 800000);
    assert(gem > bloated);

    auto rCreator = pickDominantReason(0.5f, "wave", 3.5f, true, "Zobros", 0.2f, 1.0f);
    assert(rCreator.key == "foryou.reason_fav_creator" && rCreator.arg == "Zobros");

    auto rTag = pickDominantReason(4.2f, "flow", 1.1f, false, "Someone", 0.2f, 1.2f);
    assert(rTag.key == "foryou.reason_tag" && rTag.arg == "flow");

    auto rDiscover = pickDominantReason(0.1f, "flow", 0.1f, false, "Someone", 0.1f, 0.2f);
    assert(rDiscover.key == "foryou.reason_discover");
}

} // namespace

int main() {
    testDifficultyResolution();
    testLegacyMigration();
    testSearchFilters();
    testInteractionWeights();
    testBayesianSeedAndFits();
    testEnjoymentAndReasons();
    std::cout << "PASS: foryou_recommendation_regression\n";
    return 0;
}
