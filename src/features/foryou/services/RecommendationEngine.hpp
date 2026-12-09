#pragma once

#include <Geode/Geode.hpp>

#include <functional>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace paimon::foryou {

struct TasteSnapshot;

enum class FeedSource {
    TagMatch,
    TagPair,
    TagExplore,
    DifficultyMatch,
    MostLiked,
    Featured,
    Trending,
    Similar,
    FavoriteCreator,
    TopCreator,
    SongMatch,
    Explore
};

struct FeedQuery {
    // keep the search object alive while queued work drains across frames.
    geode::Ref<GJSearchObject> searchObj = nullptr;
};

struct Recommendation {
    geode::Ref<GJGameLevel> level = nullptr;
    float score = 0.f;
    float tagScore = 0.f;
    std::vector<std::string> tags;
    // localization key and its single argument.
    std::string reasonKey;
    std::string reasonArg;
};

class RecommendationEngine {
public:
    static RecommendationEngine& get();

    // build the candidate plan; callback runs on the main thread.
    void planQueries(std::function<void(std::vector<FeedQuery>)> callback);

    // score candidates and return up to limit picks; callback runs on the main thread.
    void rank(std::vector<geode::Ref<GJGameLevel>> candidates, int limit,
              std::function<void(std::vector<Recommendation>)> callback);

private:
    RecommendationEngine() = default;

    void planWithTaste(TasteSnapshot const& taste,
                       std::function<void(std::vector<FeedQuery>)> callback);

    // type19 searches are paged in groups of ten ids.
    std::vector<FeedQuery> buildTagQueries(std::vector<int> const& pool, FeedSource source);
    std::vector<FeedQuery> buildNativeQueries(TasteSnapshot const& taste, int budget);

    FeedQuery buildDifficultyMatch(TasteSnapshot const& taste);
    FeedQuery buildMostLiked(TasteSnapshot const& taste);
    FeedQuery buildFeatured(TasteSnapshot const& taste);
    FeedQuery buildTrending(TasteSnapshot const& taste);
    // shared flavour-filtered search; relaxTier broadens Legendary/Mythic to avoid starvation.
    FeedQuery buildFiltered(SearchType type, TasteSnapshot const& taste, int pageMax,
                            bool featuredFlag, bool epicFlag, bool relaxTier = false);
    // users-levels search for the creator `pickCreator` chooses (-1 = none).
    FeedQuery buildUserLevels(geode::CopyableFunction<int()> pickCreator, TasteSnapshot const& taste);
    FeedQuery buildSimilar(TasteSnapshot const& taste);
    FeedQuery buildFavoriteCreator(TasteSnapshot const& taste);
    FeedQuery buildTopCreator(TasteSnapshot const& taste);
    FeedQuery buildSongMatch(TasteSnapshot const& taste);
    FeedQuery buildExplore(TasteSnapshot const& taste);

    struct Scored {
        geode::Ref<GJGameLevel> level;
        std::vector<std::string> tags;
        float base = 0.f;
        float tagScore = 0.f;
        int diffBucket = 0;
        int demonTier = 0;
        std::string reasonKey;
        std::string reasonArg;
        bool rejected = false;
    };

    Scored scoreLevel(GJGameLevel* level, std::vector<std::string> tags,
                      TasteSnapshot const& taste,
                      std::unordered_set<int> const& recentlyShown) const;
    std::vector<Recommendation> diversify(std::vector<Scored>& scored, int limit) const;
    void recordShownLevels(std::vector<Recommendation> const& feed);

    int m_strategyCursor = 0;
    int m_similarCursor = 0;
    int m_pageCursor = 0;
    std::string m_lastPlanSummary;

    mutable std::mutex m_stateMutex;
    std::vector<int> m_recentlyShownOrder;
    std::unordered_set<int> m_recentlyShownSet;
};

} // namespace paimon::foryou
