#include "RecommendationEngine.hpp"

#include "ForYouMath.hpp"
#include "LevelTagsClient.hpp"
#include "TasteProfile.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../framework/compat/NativeUI.hpp"

#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/GameLevelManager.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <random>
#include <unordered_map>
#include <unordered_set>

using namespace geode::prelude;

namespace {

// tag affinity is dominant once tag history exists; other signals refine the feed.
constexpr float kWeightTag        = 5.2f;
constexpr float kWeightDifficulty = 2.1f;
constexpr float kWeightLength     = 1.0f;
constexpr float kWeightCreator    = 2.3f;
constexpr float kWeightSong       = 1.1f;
constexpr float kWeightQuality    = 1.4f;
constexpr float kWeightPopularity = 1.0f;

// untagged levels can surface, but tagged matches rank higher when tag signal exists.
constexpr float kUntaggedPenalty = 0.55f;
// avoidance outweighs a single positive signal.
constexpr float kAvoidMultiplier = 1.7f;
// diversity penalty for candidates resembling existing picks.
constexpr float kDiversityLambda = 1.35f;

// type19 lookups need ten-id pages.
constexpr size_t kIDsPerQuery = 10;
constexpr int kMaxTagQueries = 4;
constexpr size_t kMaxRecentHistory = 60;

int defaultFeedSize() {
    return static_cast<int>(std::clamp<int64_t>(
        Mod::get()->getSavedValue<int64_t>("for-you-feed-size", 12), 3, 40));
}

int queryBudget() {
    return static_cast<int>(std::clamp<int64_t>(
        Mod::get()->getSavedValue<int64_t>("for-you-query-budget", 6), 2, 10));
}

float explorationRate() {
    return static_cast<float>(std::clamp(
        Mod::get()->getSavedValue<double>("for-you-exploration", 0.2), 0.0, 0.6));
}

bool tagsEnabled() {
    return Mod::get()->getSavedValue<bool>("for-you-use-tags", true) &&
           paimon::foryou::LevelTagsClient::isAvailable();
}

std::mt19937& rng() {
    static std::mt19937 engine(std::random_device{}());
    return engine;
}

// gameplay tags predict taste more strongly than style or theme tags.
float categoryWeight(paimon::foryou::TagCategory category) {
    switch (category) {
        case paimon::foryou::TagCategory::Gameplay: return 1.0f;
        case paimon::foryou::TagCategory::Style:    return 0.9f;
        case paimon::foryou::TagCategory::Meta:     return 0.7f;
        case paimon::foryou::TagCategory::Theme:    return 0.6f;
        default:                                    return 0.5f;
    }
}

int resolveUserIDForCreator(int accountID, paimon::foryou::TasteSnapshot const& taste) {
    if (accountID <= 0) return 0;
    auto it = taste.creatorAccountToUserID.find(accountID);
    if (it != taste.creatorAccountToUserID.end() && it->second > 0) {
        return it->second;
    }
    if (paimon::isRuntimeShuttingDown()) return 0;
    if (auto* glm = GameLevelManager::get(); glm && glm->m_accountIDtoUserIDDict) {
        if (auto* obj = glm->m_accountIDtoUserIDDict->objectForKey(std::to_string(accountID))) {
            if (auto* str = typeinfo_cast<CCString*>(obj)) {
                auto parsed = geode::utils::numFromString<int>(str->getCString());
                if (parsed.isOk() && parsed.unwrap() > 0) return parsed.unwrap();
            }
        }
    }
    return 0;
}

int effectiveMinTier(paimon::foryou::TasteSnapshot const& taste, bool relaxTier) {
    int tier = -1;
    if (taste.explicitMinRatingTier >= 0) {
        tier = taste.explicitMinRatingTier;
    } else if (taste.mythicRatio >= 0.45f) {
        tier = 4;
    } else if (taste.legendaryRatio >= 0.40f) {
        tier = 3;
    } else if (taste.epicRatio >= 0.40f) {
        tier = 2;
    } else if (taste.featuredRatio >= 0.60f) {
        tier = 1;
    } else if (taste.starRatedRatio >= 0.70f) {
        tier = 0;
    }

    if (relaxTier && tier >= 2) {
        tier = std::max(1, tier - 1);
    }
    return tier;
}

// avoid the 22-argument create overload; its binding can corrupt std::string fields.
GJSearchObject* makeSearchObject(
    SearchType type,
    std::string query,
    std::string difficulty,
    std::string length,
    int page,
    bool starOnly,
    bool featuredOnly,
    bool epicOnly,
    bool legendaryOnly,
    bool mythicOnly,
    int songID,
    bool songFilter,
    int demon
) {
    auto obj = GJSearchObject::create(type, query);
    if (!obj) return nullptr;
    obj->m_difficulty = difficulty;
    obj->m_length = length;
    obj->m_page = page;
    obj->m_starFilter = starOnly;
    obj->m_uncompletedFilter = false;
    obj->m_featuredFilter = featuredOnly;
    obj->m_songID = songID;
    obj->m_originalFilter = false;
    obj->m_twoPlayerFilter = false;
    obj->m_customSongFilter = songFilter;
    obj->m_songFilter = songFilter;
    obj->m_noStarFilter = false;
    obj->m_coinsFilter = false;
    obj->m_epicFilter = epicOnly;
    obj->m_legendaryFilter = legendaryOnly;
    obj->m_mythicFilter = mythicOnly;
    obj->m_completedFilter = false;
    obj->m_demonFilter = static_cast<GJDifficulty>(demon);
    obj->m_folder = 0;
    obj->m_searchMode = 0;
    return obj;
}

float jaccard(std::vector<std::string> const& a, std::vector<std::string> const& b) {
    if (a.empty() || b.empty()) return 0.f;
    std::unordered_set<std::string> lhs(a.begin(), a.end());
    size_t shared = 0;
    for (auto const& tag : b) {
        if (lhs.count(tag)) shared++;
    }
    size_t total = lhs.size() + b.size() - shared;
    return total > 0 ? static_cast<float>(shared) / static_cast<float>(total) : 0.f;
}

} // namespace

namespace paimon::foryou {

RecommendationEngine& RecommendationEngine::get() {
    // Heap-leaked so Ref<GJGameLevel/GJSearchObject> never runs in atexit after GD teardown.
    static auto* instance = new RecommendationEngine();
    return *instance;
}

std::vector<FeedQuery> RecommendationEngine::buildTagQueries(
    std::vector<int> const& pool, FeedSource
) {
    std::vector<FeedQuery> queries;
    if (pool.empty()) return queries;

    std::string ids;
    for (size_t i = 0; i < std::min(kIDsPerQuery, pool.size()); i++) {
        if (i) ids += ',';
        ids += std::to_string(pool[i]);
    }

    // type19 ignores filters; request every supplied id for scoring.
    auto obj = makeSearchObject(SearchType::Type19, ids, "-", "-", 0,
                                false, false, false, false, false, 0, false, 0);
    if (obj) queries.push_back({obj});
    return queries;
}

FeedQuery RecommendationEngine::buildFiltered(
    SearchType type,
    TasteSnapshot const& taste,
    int pageMax,
    bool featuredFlag,
    bool epicFlag,
    bool relaxTier
) {
    int const mod = std::max(1, pageMax + 1);
    std::uniform_int_distribution<int> pageDist(0, std::max(0, pageMax));
    int page = (m_pageCursor + pageDist(rng())) % mod;
    m_pageCursor = (m_pageCursor + 1) % 64;

    int const tier = effectiveMinTier(taste, relaxTier);
    bool const starOnly = tier >= 0;
    bool const featuredOnly = featuredFlag && (tier >= 1);
    bool const epicOnly = epicFlag && (tier == 2);
    bool const legendaryOnly = epicFlag && (tier == 3);
    bool const mythicOnly = epicFlag && (tier >= 4);

    auto obj = makeSearchObject(
        type, "",
        formatDifficultyFilter(taste.preferredDifficulty, taste.secondaryDifficulty),
        formatLengthFilter(taste.preferredLength, taste.platformerRatio, taste.lengthHistogram),
        page,
        starOnly,
        featuredOnly,
        epicOnly,
        legendaryOnly,
        mythicOnly,
        0, false,
        formatDemonFilter(taste.preferredDifficulty, taste.preferredDemonDifficulty));
    return {obj};
}

FeedQuery RecommendationEngine::buildDifficultyMatch(TasteSnapshot const& taste) {
    return buildFiltered(SearchType::Awarded, taste, 5, true, true, false);
}

FeedQuery RecommendationEngine::buildMostLiked(TasteSnapshot const& taste) {
    return buildFiltered(SearchType::MostLiked, taste, 8, true, true, true);
}

FeedQuery RecommendationEngine::buildFeatured(TasteSnapshot const& taste) {
    return buildFiltered(SearchType::Featured, taste, 5, false, true, true);
}

FeedQuery RecommendationEngine::buildTrending(TasteSnapshot const& taste) {
    return buildFiltered(SearchType::Trending, taste, 3, true, false, true);
}

FeedQuery RecommendationEngine::buildSimilar(TasteSnapshot const& taste) {
    int seedLevel = 0;
    if (!taste.topPositiveLevels.empty()) {
        seedLevel = taste.topPositiveLevels[m_similarCursor % taste.topPositiveLevels.size()];
        m_similarCursor++;
    } else {
        seedLevel = TasteProfile::get().favouriteLevelIDForSimilarity();
    }
    if (seedLevel <= 0) return {};

    auto obj = makeSearchObject(SearchType::Similar, std::to_string(seedLevel),
                                "-", "-", 0, false, false, false, false, false, 0, false, 0);
    return {obj};
}

FeedQuery RecommendationEngine::buildUserLevels(
    geode::CopyableFunction<int()> pickCreator, TasteSnapshot const& taste
) {
    int accountID = pickCreator();
    if (accountID <= 0) return {};
    int userID = resolveUserIDForCreator(accountID, taste);
    if (userID <= 0) return {};

    auto obj = makeSearchObject(SearchType::UsersLevels, std::to_string(userID),
                                "-", "-", 0, false, false, false, false, false, 0, false, 0);
    return {obj};
}

FeedQuery RecommendationEngine::buildFavoriteCreator(TasteSnapshot const& taste) {
    std::vector<int> eligible;
    eligible.reserve(taste.favoriteCreators.size() + taste.followedCreators.size());
    for (int id : taste.favoriteCreators) {
        if (resolveUserIDForCreator(id, taste) > 0) eligible.push_back(id);
    }
    for (int id : taste.followedCreators) {
        if (!taste.favoriteCreators.count(id) && resolveUserIDForCreator(id, taste) > 0) {
            eligible.push_back(id);
        }
    }
    return buildUserLevels([eligible = std::move(eligible)]() -> int {
        if (eligible.empty()) return -1;
        std::uniform_int_distribution<size_t> dist(0, eligible.size() - 1);
        return eligible[dist(rng())];
    }, taste);
}

FeedQuery RecommendationEngine::buildTopCreator(TasteSnapshot const& taste) {
    std::vector<int> eligible;
    eligible.reserve(taste.topCreators.size());
    for (int id : taste.topCreators) {
        if (resolveUserIDForCreator(id, taste) > 0) eligible.push_back(id);
    }
    return buildUserLevels([eligible = std::move(eligible)]() -> int {
        if (eligible.empty()) return -1;
        std::uniform_int_distribution<size_t> dist(0, eligible.size() - 1);
        return eligible[dist(rng())];
    }, taste);
}

FeedQuery RecommendationEngine::buildSongMatch(TasteSnapshot const& taste) {
    if (taste.topSongs.empty()) return {};

    std::uniform_int_distribution<size_t> dist(0, taste.topSongs.size() - 1);
    int songID = taste.topSongs[dist(rng())];
    if (songID <= 0) return {};

    bool const starOnly = taste.starRatedRatio >= 0.70f || taste.explicitMinRatingTier >= 0;
    auto obj = makeSearchObject(
        SearchType::Search, "",
        formatDifficultyFilter(taste.preferredDifficulty, 0), "-", 0,
        starOnly, false, false, false, false, songID, true,
        formatDemonFilter(taste.preferredDifficulty, taste.preferredDemonDifficulty));
    return {obj};
}

FeedQuery RecommendationEngine::buildExplore(TasteSnapshot const& taste) {
    int bucket = std::clamp(taste.preferredDifficulty / 10, 1, 6);
    int shifted = bucket;
    int demonFilter = 0;

    if (bucket == 6 && taste.preferredDemonDifficulty >= 1 && taste.preferredDemonDifficulty <= 5) {
        std::uniform_int_distribution<int> dirDist(0, 1);
        int delta = dirDist(rng()) ? 1 : -1;
        demonFilter = std::clamp(taste.preferredDemonDifficulty + delta, 1, 5);
        if (demonFilter == taste.preferredDemonDifficulty) {
            demonFilter = (taste.preferredDemonDifficulty > 1) ? taste.preferredDemonDifficulty - 1 : 2;
        }
    } else {
        std::uniform_int_distribution<int> shiftDist(0, 1);
        shifted = shiftDist(rng()) ? std::min(6, bucket + 1) : std::max(1, bucket - 1);
        if (shifted == bucket) shifted = (bucket > 1) ? bucket - 1 : 2;
    }

    std::string diffStr = (shifted == 6) ? "-2" : std::to_string(shifted);
    std::string lenStr = (taste.platformerRatio >= 0.70f) ? "5" : "-";
    bool const starOnly = taste.starRatedRatio >= 0.70f || taste.explicitMinRatingTier >= 0;

    std::uniform_int_distribution<int> pageDist(0, 8);
    auto obj = makeSearchObject(SearchType::Awarded, "",
                                diffStr, lenStr,
                                pageDist(rng()), starOnly, false, false, false, false, 0, false, demonFilter);
    return {obj};
}

std::vector<FeedQuery> RecommendationEngine::buildNativeQueries(
    TasteSnapshot const& taste, int budget
) {
    if (budget <= 0) return {};

    // rotate the first strategy so consecutive refreshes differ.
    using Builder = FeedQuery (RecommendationEngine::*)(TasteSnapshot const&);
    std::vector<Builder> builders = {
        &RecommendationEngine::buildDifficultyMatch,
        &RecommendationEngine::buildMostLiked,
        &RecommendationEngine::buildFeatured,
        &RecommendationEngine::buildTrending,
        &RecommendationEngine::buildSimilar,
        &RecommendationEngine::buildFavoriteCreator,
        &RecommendationEngine::buildTopCreator,
        &RecommendationEngine::buildSongMatch
    };

    std::vector<FeedQuery> queries;
    int start = m_strategyCursor % static_cast<int>(builders.size());
    for (size_t offset = 0; offset < builders.size() && static_cast<int>(queries.size()) < budget; offset++) {
        auto builder = builders[(start + offset) % builders.size()];
        auto query = (this->*builder)(taste);
        // unsupported profile signals produce an empty query.
        if (query.searchObj) queries.push_back(std::move(query));
    }
    m_strategyCursor = start + 1;

    // reserve a slot for gentle adjacent exploration when budget permits.
    if (static_cast<int>(queries.size()) < budget && explorationRate() > 0.f) {
        auto explore = buildExplore(taste);
        if (explore.searchObj) queries.push_back(std::move(explore));
    }

    return queries;
}

void RecommendationEngine::planQueries(std::function<void(std::vector<FeedQuery>)> callback) {
    if (!paimon::modules::isEnabled("paimbnails.foryou.browser")) {
        if (callback) callback({});
        return;
    }

    auto shared = std::make_shared<std::function<void(std::vector<FeedQuery>)>>(std::move(callback));

    if (!tagsEnabled()) {
        planWithTaste(TasteProfile::get().snapshot(), std::move(*shared));
        return;
    }

    // Async tag backfill for the player's strongest untagged levels so tag affinity is grounded.
    auto& client = LevelTagsClient::get();
    auto topIDs = TasteProfile::get().untaggedTopLevelIDs(50);
    std::vector<int> missing;
    missing.reserve(topIDs.size());

    for (int id : topIDs) {
        if (auto cached = client.cachedTagsFor(id)) {
            if (!cached->empty()) {
                TasteProfile::get().onTagsResolved(id, *cached);
            }
        } else if (!client.hasCachedTags(id)) {
            missing.push_back(id);
        }
    }

    if (missing.empty()) {
        planWithTaste(TasteProfile::get().snapshot(), std::move(*shared));
        return;
    }

    client.fetchTags(missing, [this, shared](LevelTagMap tagMap) {
        if (paimon::isRuntimeShuttingDown()) return;
        bool resolvedAny = false;
        for (auto const& [id, tags] : tagMap) {
            if (!tags.empty()) {
                TasteProfile::get().onTagsResolved(id, tags);
                resolvedAny = true;
            }
        }
        if (resolvedAny) {
            TasteProfile::get().save();
        }
        planWithTaste(TasteProfile::get().snapshot(), *shared);
    });
}

void RecommendationEngine::planWithTaste(
    TasteSnapshot const& tasteSnapshot,
    std::function<void(std::vector<FeedQuery>)> callback
) {
    auto taste = std::make_shared<TasteSnapshot>(tasteSnapshot);
    auto shared = std::make_shared<std::function<void(std::vector<FeedQuery>)>>(std::move(callback));
    int budget = queryBudget();

    if (!tagsEnabled() || taste->topTags.empty()) {
        m_lastPlanSummary = "native-only";
        auto queries = buildNativeQueries(*taste, budget);
        if (*shared) (*shared)(std::move(queries));
        return;
    }

    // `include` is an and: pairs are precise, single tags are broad.
    std::vector<std::vector<std::string>> includeSets;
    std::vector<FeedSource> sources;

    auto const& top = taste->topTags;
    if (top.size() >= 2) {
        includeSets.push_back({top[0], top[1]});
        sources.push_back(FeedSource::TagPair);
    }
    if (top.size() >= 3) {
        includeSets.push_back({top[0], top[2]});
        sources.push_back(FeedSource::TagPair);
    }
    includeSets.push_back({top[0]});
    sources.push_back(FeedSource::TagMatch);

    // explore an adjacent tag without history to avoid a filter bubble, or use top[1].
    bool addedExplore = false;
    if (explorationRate() > 0.f) {
        auto category = LevelTagsClient::get().categoryOf(top[0]);
        auto neighbours = LevelTagsClient::get().catalogFor(category);
        std::vector<std::string> unknown;
        for (auto const& info : neighbours) {
            if (!taste->tagAffinity.count(info.name)) unknown.push_back(info.name);
        }
        if (!unknown.empty()) {
            std::uniform_int_distribution<size_t> dist(0, unknown.size() - 1);
            includeSets.push_back({unknown[dist(rng())]});
            sources.push_back(FeedSource::TagExplore);
            addedExplore = true;
        }
    }
    if (!addedExplore && top.size() >= 2) {
        includeSets.push_back({top[1]});
        sources.push_back(FeedSource::TagMatch);
    }

    if (static_cast<int>(includeSets.size()) > kMaxTagQueries) {
        includeSets.resize(kMaxTagQueries);
        sources.resize(kMaxTagQueries);
    }

    std::vector<std::string> exclude;
    for (auto const& tag : taste->avoidedTags) {
        if (exclude.size() >= 2) break;
        exclude.push_back(tag);
    }
    // explicitly avoided tags are never negotiable.
    for (auto const& [tag, vote] : taste->pinnedTags) {
        if (vote < 0 && std::find(exclude.begin(), exclude.end(), tag) == exclude.end()) {
            exclude.push_back(tag);
        }
    }

    auto pools = std::make_shared<std::vector<std::vector<int>>>(includeSets.size());
    auto pending = std::make_shared<std::atomic<int>>(static_cast<int>(includeSets.size()));
    auto known = std::make_shared<std::unordered_set<int>>(TasteProfile::get().knownLevelIDs());
    auto sourceList = std::make_shared<std::vector<FeedSource>>(std::move(sources));

    std::unordered_set<int> recentCopy;
    {
        std::lock_guard lock(m_stateMutex);
        recentCopy = m_recentlyShownSet;
    }
    auto recent = std::make_shared<std::unordered_set<int>>(std::move(recentCopy));

    for (size_t i = 0; i < includeSets.size(); i++) {
        LevelTagsClient::get().searchByTags(includeSets[i], exclude,
            [this, i, pools, pending, known, recent, sourceList, taste, shared, budget](std::vector<int> ids) {
                std::erase_if(ids, [&known](int id) { return known->count(id) > 0; });
                (*pools)[i] = std::move(ids);

                if (pending->fetch_sub(1) != 1) return;

                auto& client = LevelTagsClient::get();
                std::unordered_set<int> usedAcrossPools;
                std::vector<FeedQuery> queries;
                int tagMatched = 0;

                for (size_t p = 0; p < pools->size(); p++) {
                    auto rawPool = std::move((*pools)[p]);
                    std::erase_if(rawPool, [&usedAcrossPools](int id) {
                        return usedAcrossPools.count(id) > 0;
                    });

                    // Prefer hiding recently shown IDs unless doing so would starve the pool.
                    std::vector<int> freshPool;
                    freshPool.reserve(rawPool.size());
                    for (int id : rawPool) {
                        if (!recent->count(id)) freshPool.push_back(id);
                    }
                    auto& working = (freshPool.size() >= kIDsPerQuery) ? freshPool : rawPool;

                    if (working.size() > kIDsPerQuery) {
                        std::vector<std::pair<int, float>> cachedBest;
                        std::vector<int> uncachedOrRest;
                        for (int id : working) {
                            if (auto cached = client.cachedTagsFor(id); cached && !cached->empty()) {
                                float sum = 0.f;
                                for (auto const& t : *cached) {
                                    auto it = taste->tagAffinity.find(t);
                                    if (it != taste->tagAffinity.end()) sum += it->second;
                                }
                                cachedBest.emplace_back(id, sum);
                            } else {
                                uncachedOrRest.push_back(id);
                            }
                        }

                        std::sort(cachedBest.begin(), cachedBest.end(), [](auto const& a, auto const& b) {
                            return a.second > b.second;
                        });
                        std::shuffle(uncachedOrRest.begin(), uncachedOrRest.end(), rng());

                        std::vector<int> chosen;
                        chosen.reserve(kIDsPerQuery);
                        size_t const cachedTake = std::min<size_t>(6, cachedBest.size());
                        for (size_t k = 0; k < cachedTake && chosen.size() < kIDsPerQuery; k++) {
                            chosen.push_back(cachedBest[k].first);
                        }
                        for (int id : uncachedOrRest) {
                            if (chosen.size() >= kIDsPerQuery) break;
                            chosen.push_back(id);
                        }
                        for (size_t k = cachedTake; k < cachedBest.size() && chosen.size() < kIDsPerQuery; k++) {
                            chosen.push_back(cachedBest[k].first);
                        }
                        working = std::move(chosen);
                    } else {
                        std::shuffle(working.begin(), working.end(), rng());
                    }

                    for (int id : working) usedAcrossPools.insert(id);
                    for (auto& query : buildTagQueries(working, (*sourceList)[p])) {
                        tagMatched += static_cast<int>(working.size());
                        queries.push_back(std::move(query));
                    }
                }

                // give unused budget to gd search for levels outside the tag database.
                int remaining = std::max(2, budget - static_cast<int>(queries.size()));
                int nativeAdded = 0;
                for (auto& query : buildNativeQueries(*taste, remaining)) {
                    queries.push_back(std::move(query));
                    nativeAdded++;
                }

                m_lastPlanSummary = fmt::format("{} tag pools ({} levels) + {} native",
                                                pools->size(), tagMatched, nativeAdded);
                if (*shared) (*shared)(std::move(queries));
            });
    }
}

RecommendationEngine::Scored RecommendationEngine::scoreLevel(
    GJGameLevel* level,
    std::vector<std::string> tags,
    TasteSnapshot const& taste,
    std::unordered_set<int> const& recentlyShown
) const {
    Scored out;
    out.level = level;
    out.tags = std::move(tags);

    if (!level) {
        out.rejected = true;
        return out;
    }

    int levelID = level->m_levelID;
    if (levelID <= 0 ||
        TasteProfile::get().isKnownLevel(levelID) ||
        TasteProfile::get().isAlreadyPlayedInGD(levelID)) {
        out.rejected = true;
        return out;
    }

    // explicitly avoided tags are hard exclusions.
    for (auto const& tag : out.tags) {
        auto pinned = taste.pinnedTags.find(tag);
        if (pinned != taste.pinnedTags.end() && pinned->second < 0) {
            out.rejected = true;
            return out;
        }
    }

    int const stars = level->m_stars.value();
    if ((taste.starRatedRatio >= 0.85f || taste.explicitMinRatingTier >= 0) && stars <= 0) {
        out.rejected = true;
        return out;
    }

    bool const platformer = level->isPlatformer() || level->m_levelLength == 5;
    if ((taste.platformerRatio >= 0.90f && !platformer) ||
        (taste.platformerRatio <= 0.05f && platformer)) {
        out.rejected = true;
        return out;
    }

    int const likes = level->m_likes;
    if (likes < -10 || (stars <= 0 && likes < 5)) {
        out.rejected = true;
        return out;
    }

    auto& tagsClient = LevelTagsClient::get();
    float const tagConfidence = computeTagConfidence(taste.taggedSignalCount, taste.pinnedTags.size());

    // Sort tags so the user's loved/matched tags appear first in the UI strip.
    if (out.tags.size() > 1 && !taste.tagAffinity.empty()) {
        std::stable_sort(out.tags.begin(), out.tags.end(), [&taste](std::string const& a, std::string const& b) {
            auto itA = taste.tagAffinity.find(a);
            auto itB = taste.tagAffinity.find(b);
            float scoreA = (itA != taste.tagAffinity.end()) ? itA->second : 0.f;
            float scoreB = (itB != taste.tagAffinity.end()) ? itB->second : 0.f;
            return scoreA > scoreB;
        });
    }

    float rawTag = 0.f;
    int matched = 0;
    float bestTagContribution = 0.f;
    std::string bestTag;

    for (auto const& tag : out.tags) {
        auto it = taste.tagAffinity.find(tag);
        if (it == taste.tagAffinity.end()) continue;

        float affinity = it->second;
        if (affinity < 0.f) affinity *= kAvoidMultiplier;
        float contribution = categoryWeight(tagsClient.categoryOf(tag)) * affinity;

        rawTag += contribution;
        matched++;
        if (contribution > bestTagContribution) {
            bestTagContribution = contribution;
            bestTag = tag;
        }
    }

    float const tagScale = 0.35f + 0.65f * tagConfidence;
    if (out.tags.empty()) {
        if (!taste.tagAffinity.empty() && tagConfidence > 0.f) {
            out.tagScore = -kUntaggedPenalty * tagConfidence;
        }
    } else if (matched > 0) {
        // normalize by tag count and scale by recognized-tag coverage and profile tag confidence.
        float coverage = static_cast<float>(matched) / static_cast<float>(out.tags.size());
        out.tagScore = (rawTag / std::sqrt(static_cast<float>(out.tags.size())))
                     * (0.55f + 0.45f * coverage) * tagScale;
    }

    auto const resolved = resolveDifficultyFromRaw(
        level->m_autoLevel,
        level->m_demon.value() > 0,
        level->m_demonDifficulty,
        level->m_levelType == GJLevelType::Main,
        static_cast<int>(level->m_difficulty),
        paimon::compat::averageDifficulty(level),
        stars,
        level->m_starsRequested
    );
    out.diffBucket = resolved.bucket;
    out.demonTier = resolved.demonTier;

    float const difficultyFit = computeDifficultyFit(
        resolved.bucket,
        resolved.demonTier,
        taste.difficultyHistogram,
        taste.demonHistogram,
        taste.preferredDifficulty,
        taste.preferredDemonDifficulty
    );

    int const lengthBucket = platformer ? 5 : std::clamp<int>(level->m_levelLength, 0, 4);
    float const lengthFit = computeLengthFit(
        lengthBucket, platformer, taste.lengthHistogram, taste.platformerRatio
    );

    int const creatorID = level->m_accountID;
    int const songID = level->m_songID;

    float creatorFit = 0.f;
    auto creatorIt = taste.creatorAffinity.find(creatorID);
    if (creatorIt != taste.creatorAffinity.end()) {
        creatorFit = std::clamp(creatorIt->second / 5.f, -1.f, 1.f);
    }

    float songFit = 0.f;
    auto songIt = taste.songAffinity.find(songID);
    if (songIt != taste.songAffinity.end()) {
        songFit = std::clamp(songIt->second / 4.f, -1.f, 1.f);
    }

    int const epicTier = std::clamp(static_cast<int>(level->m_isEpic), 0, 3);
    bool const featured = level->m_featured > 0;
    int const levelTier = ratingTierOf(stars, featured, epicTier);

    float qualityFit = 0.f;
    if (stars > 0)        qualityFit += 0.30f + 0.30f * taste.starRatedRatio;
    else                  qualityFit -= 0.50f * taste.starRatedRatio;
    if (featured)         qualityFit += 0.25f + 0.25f * taste.featuredRatio;
    else                  qualityFit -= 0.20f * taste.featuredRatio;
    if (epicTier >= 1)    qualityFit += 0.20f + 0.30f * taste.epicRatio;
    else                  qualityFit -= 0.15f * taste.epicRatio;
    if (epicTier >= 2)    qualityFit += 0.20f + 0.25f * taste.legendaryRatio;
    if (epicTier >= 3)    qualityFit += 0.20f + 0.25f * taste.mythicRatio;

    if (taste.explicitMinRatingTier >= 0) {
        int const minLevelTier = taste.explicitMinRatingTier + 1;
        if (levelTier >= minLevelTier) {
            qualityFit += 0.40f + 0.15f * static_cast<float>(std::min(2, levelTier - minLevelTier));
        } else {
            qualityFit -= 0.75f * static_cast<float>(minLevelTier - levelTier);
        }
    }

    float const enjoyment = computeEnjoymentPrior(likes, level->m_downloads);

    out.base = kWeightTag * out.tagScore
             + kWeightDifficulty * difficultyFit
             + kWeightLength * lengthFit
             + kWeightCreator * creatorFit
             + kWeightSong * songFit
             + kWeightQuality * qualityFit
             + kWeightPopularity * enjoyment;

    if (recentlyShown.count(levelID) > 0) {
        out.base -= 3.0f;
    }

    // small noise prevents identical tie ordering across refreshes.
    float jitter = explorationRate();
    if (jitter > 0.f) {
        std::uniform_real_distribution<float> dist(0.f, jitter * 1.25f);
        out.base += dist(rng());
    }

    bool const isFavOrFollowed =
        (creatorID > 0 && (taste.favoriteCreators.count(creatorID) > 0 ||
                           taste.followedCreators.count(creatorID) > 0));
    auto const reason = pickDominantReason(
        kWeightTag * bestTagContribution * tagScale,
        bestTag,
        kWeightCreator * creatorFit,
        isFavOrFollowed,
        std::string(level->m_creatorName),
        kWeightSong * songFit,
        kWeightDifficulty * difficultyFit
    );
    out.reasonKey = reason.key;
    out.reasonArg = reason.arg;

    return out;
}

std::vector<Recommendation> RecommendationEngine::diversify(
    std::vector<Scored>& scored, int limit
) const {
    std::vector<Recommendation> feed;
    if (scored.empty() || limit <= 0) return feed;

    std::sort(scored.begin(), scored.end(), [](Scored const& a, Scored const& b) {
        return a.base > b.base;
    });

    std::vector<bool> taken(scored.size(), false);
    std::vector<size_t> chosen;
    std::unordered_map<int, int> creatorCounts;

    // penalize similarity to already selected levels for feed diversity.
    while (static_cast<int>(chosen.size()) < limit) {
        size_t bestIndex = scored.size();
        float bestValue = -std::numeric_limits<float>::infinity();

        for (size_t i = 0; i < scored.size(); i++) {
            if (taken[i]) continue;

            float similarity = 0.f;
            auto* a = scored[i].level.data();
            int const aCreator = a ? static_cast<int>(a->m_accountID) : 0;

            for (size_t picked : chosen) {
                float sim = 0.55f * jaccard(scored[i].tags, scored[picked].tags);
                auto* b = scored[picked].level.data();
                if (a && b) {
                    if (aCreator > 0 && aCreator == static_cast<int>(b->m_accountID)) {
                        sim += 0.45f;
                    }
                    if (a->m_songID > 0 && a->m_songID == b->m_songID) {
                        sim += 0.25f;
                    }
                    if (scored[i].diffBucket == scored[picked].diffBucket &&
                        scored[i].demonTier == scored[picked].demonTier) {
                        sim += 0.08f;
                    }
                }
                similarity = std::max(similarity, sim);
            }

            if (aCreator > 0) {
                auto cIt = creatorCounts.find(aCreator);
                if (cIt != creatorCounts.end() && cIt->second >= 2) {
                    similarity += 0.75f;
                }
            }

            float value = scored[i].base - kDiversityLambda * similarity;
            if (value > bestValue) {
                bestValue = value;
                bestIndex = i;
            }
        }

        if (bestIndex >= scored.size()) break;
        taken[bestIndex] = true;
        chosen.push_back(bestIndex);

        if (auto* lvl = scored[bestIndex].level.data(); lvl && lvl->m_accountID > 0) {
            creatorCounts[static_cast<int>(lvl->m_accountID)]++;
        }

        Recommendation pick;
        pick.level = scored[bestIndex].level;
        pick.score = bestValue;
        pick.tagScore = scored[bestIndex].tagScore;
        pick.tags = scored[bestIndex].tags;
        pick.reasonKey = scored[bestIndex].reasonKey;
        pick.reasonArg = scored[bestIndex].reasonArg;
        feed.push_back(std::move(pick));
    }

    return feed;
}

void RecommendationEngine::recordShownLevels(std::vector<Recommendation> const& feed) {
    std::lock_guard lock(m_stateMutex);
    for (auto const& pick : feed) {
        if (!pick.level || pick.level->m_levelID <= 0) continue;
        int id = pick.level->m_levelID;
        if (m_recentlyShownSet.insert(id).second) {
            m_recentlyShownOrder.push_back(id);
        }
    }
    while (m_recentlyShownOrder.size() > kMaxRecentHistory) {
        m_recentlyShownSet.erase(m_recentlyShownOrder.front());
        m_recentlyShownOrder.erase(m_recentlyShownOrder.begin());
    }
}

void RecommendationEngine::rank(
    std::vector<Ref<GJGameLevel>> candidates, int limit,
    std::function<void(std::vector<Recommendation>)> callback
) {
    if (limit <= 0) limit = defaultFeedSize();

    auto shared = std::make_shared<std::function<void(std::vector<Recommendation>)>>(std::move(callback));

    // featured and trending often return the same level.
    std::unordered_set<int> seen;
    std::vector<Ref<GJGameLevel>> unique;
    unique.reserve(candidates.size());
    for (auto const& level : candidates) {
        if (!level) continue;
        int id = level->m_levelID;
        if (id <= 0 || !seen.insert(id).second) continue;
        unique.push_back(level);
    }

    if (unique.empty()) {
        if (*shared) (*shared)({});
        return;
    }

    auto pool = std::make_shared<std::vector<Ref<GJGameLevel>>>(std::move(unique));

    auto finish = [this, pool, limit, shared](LevelTagMap const& tagMap) {
        auto taste = TasteProfile::get().snapshot();
        std::unordered_set<int> recentCopy;
        {
            std::lock_guard lock(m_stateMutex);
            recentCopy = m_recentlyShownSet;
        }

        std::vector<Scored> scored;
        scored.reserve(pool->size());
        for (auto const& level : *pool) {
            int id = level->m_levelID;
            std::vector<std::string> tags;
            auto it = tagMap.find(id);
            if (it != tagMap.end()) tags = it->second;

            auto entry = scoreLevel(level, std::move(tags), taste, recentCopy);
            if (!entry.rejected) scored.push_back(std::move(entry));
        }

        auto feed = diversify(scored, limit);
        recordShownLevels(feed);
        log::info("[ForYou] Ranked {} of {} candidates ({})",
                  feed.size(), pool->size(), m_lastPlanSummary);
        if (*shared) (*shared)(std::move(feed));
    };

    if (!tagsEnabled()) {
        finish({});
        return;
    }

    std::vector<int> ids;
    ids.reserve(pool->size());
    for (auto const& level : *pool) ids.push_back(level->m_levelID);

    // one batched request covers the feed; cached ids cost nothing.
    LevelTagsClient::get().fetchTags(ids, [finish](LevelTagMap tagMap) {
        finish(tagMap);
    });
}

} // namespace paimon::foryou
