#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "TasteProfile.hpp"

#include "LevelTagsClient.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../framework/compat/NativeUI.hpp"
#include "../../../utils/JsonHelper.hpp"

#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GameLevelManager.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <ctime>
#include <fstream>

using namespace geode::prelude;

namespace paimon::foryou {

namespace {

// support shrinkage keeps rare tags from dominating.
constexpr float kTagShrinkage = 2.5f;
// a pinned tag is worth roughly two positive interactions.
constexpr float kPinnedTagWeight = 4.f;
// smaller magnitudes count as noise.
constexpr float kSignalThreshold = 0.75f;

constexpr int kMaxRankedTags = 8;
constexpr int kMaxRankedCreators = 6;
constexpr int kMaxRankedSongs = 5;

bool trackingEnabled() {
    return paimon::modules::isEnabled("paimbnails.foryou.browser");
}

int epicTierOf(GJGameLevel* level) {
    if (!level) return 0;
    return std::clamp(static_cast<int>(level->m_isEpic), 0, 3);
}

GJGameLevel* findLevelInGD(int levelID) {
    if (levelID <= 0 || paimon::isRuntimeShuttingDown()) return nullptr;
    auto* glm = GameLevelManager::get();
    if (!glm) return nullptr;
    if (auto* saved = glm->getSavedLevel(levelID)) return saved;

    auto const key = std::to_string(levelID);
    for (auto* dict : {glm->m_onlineLevels, glm->m_downloadedLevels}) {
        if (!dict) continue;
        if (auto* lvl = typeinfo_cast<GJGameLevel*>(dict->objectForKey(key))) {
            return lvl;
        }
    }
    return nullptr;
}

template <typename K>
std::vector<K> rankTop(std::unordered_map<K, float> const& scores, int limit, bool positive) {
    std::vector<std::pair<K, float>> sorted(scores.begin(), scores.end());
    std::erase_if(sorted, [positive](auto const& entry) {
        return positive ? entry.second <= 0.f : entry.second >= 0.f;
    });
    std::sort(sorted.begin(), sorted.end(), [positive](auto const& a, auto const& b) {
        return positive ? a.second > b.second : a.second < b.second;
    });
    if (static_cast<int>(sorted.size()) > limit) sorted.resize(limit);

    std::vector<K> out;
    out.reserve(sorted.size());
    for (auto const& [key, score] : sorted) out.push_back(key);
    return out;
}

void normalize(float* values, size_t count) {
    float total = 0.f;
    for (size_t i = 0; i < count; i++) total += values[i];
    if (total <= 0.f) return;
    for (size_t i = 0; i < count; i++) values[i] /= total;
}

// fields whose key and transform are identical in the current and legacy
// schemas; the divergent ones (renamed keys, bool-to-int votes) stay per-reader.
void readSharedInteractionFields(LevelInteraction& rec, matjson::Value const& value) {
    rec.playCount = value["playCount"].asInt().unwrapOr(0);
    rec.attempts = value["attempts"].asInt().unwrapOr(0);
    rec.bestPercent = value["bestPercent"].asInt().unwrapOr(0);
    rec.completed = value["completed"].asBool().unwrapOr(false);
    rec.thumbnailRating = value["thumbnailRating"].asInt().unwrapOr(0);
    rec.difficulty = value["difficulty"].asInt().unwrapOr(0);
    rec.demonDifficulty = value["demonDifficulty"].asInt().unwrapOr(0);
    rec.stars = value["stars"].asInt().unwrapOr(0);
    rec.length = value["length"].asInt().unwrapOr(0);
    rec.featured = value["featured"].asBool().unwrapOr(false);
    rec.songID = value["songID"].asInt().unwrapOr(0);
    rec.creatorID = value["creatorID"].asInt().unwrapOr(0);
    paimon::json::forEachInArray(value["tags"], [&](matjson::Value const& tag) {
        auto name = tag.asString().unwrapOr("");
        if (!name.empty()) rec.tags.push_back(std::move(name));
    });
}

std::atomic<bool> s_tasteProfileInitialized{false};

} // namespace

bool TasteProfile::isInitialized() {
    return s_tasteProfileInitialized.load(std::memory_order_acquire);
}

TasteProfile& TasteProfile::get() {
    // Heap-leaked: never run destructor or lazy file load during DllMain/teardown.
    static auto* instance = []() {
        auto* profile = new TasteProfile();
        s_tasteProfileInitialized.store(true, std::memory_order_release);
        return profile;
    }();
    return *instance;
}

TasteProfile::TasteProfile() {
    load();
}

std::filesystem::path TasteProfile::profilePath() const {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "foryou_profile.json";
}

void TasteProfile::populateMetadataLocked(LevelInteraction& rec, GJGameLevel* level) {
    if (!level) return;

    auto const resolved = resolveDifficultyFromRaw(
        level->m_autoLevel,
        level->m_demon.value() > 0,
        level->m_demonDifficulty,
        level->m_levelType == GJLevelType::Main,
        static_cast<int>(level->m_difficulty),
        paimon::compat::averageDifficulty(level),
        level->m_stars.value(),
        level->m_starsRequested
    );

    rec.autoLevel = resolved.isAuto;
    rec.difficulty = resolved.bucket * 10;
    rec.demonDifficulty = resolved.demonTier;
    rec.stars = level->m_stars.value();

    bool const plat = level->isPlatformer() || level->m_levelLength == 5;
    rec.platformer = plat;
    rec.length = plat ? 0 : std::clamp<int>(level->m_levelLength, 0, 4);
    rec.featured = level->m_featured > 0;
    rec.epicTier = epicTierOf(level);
    rec.songID = level->m_songID;
    rec.creatorID = level->m_accountID;
    rec.creatorUserID = level->m_userID;

    if (rec.creatorID > 0 && rec.creatorUserID > 0) {
        m_creatorAccountToUserID[rec.creatorID] = rec.creatorUserID;
    }

    rec.attempts = std::max<int>(rec.attempts, level->m_attempts);
    rec.bestPercent = std::max<int>(rec.bestPercent, level->m_normalPercent);
    if (rec.bestPercent >= 100 || (plat && level->m_bestTime > 0)) {
        rec.completed = true;
        rec.bestPercent = 100;
    }

    if (level->m_levelFavorited) {
        rec.favoriteLevel = true;
        m_favoriteLevels.insert(level->m_levelID);
    }
}

void TasteProfile::backfillLevelAndTags(int levelID, bool fetchTagsIfEmpty) {
    if (levelID <= 0 || paimon::isRuntimeShuttingDown()) return;

    bool needsMeta = false;
    bool needsTags = false;
    {
        std::lock_guard lock(m_mutex);
        auto it = m_levels.find(levelID);
        if (it == m_levels.end()) return;
        needsMeta = (it->second.difficulty == 0 && !it->second.autoLevel && it->second.creatorID == 0);
        needsTags = fetchTagsIfEmpty && it->second.tags.empty();
    }

    if (needsMeta) {
        if (auto* level = findLevelInGD(levelID)) {
            std::lock_guard lock(m_mutex);
            populateMetadataLocked(m_levels[levelID], level);
            m_dirty = true;
            m_snapshotStale = true;
        }
    }

    if (needsTags && LevelTagsClient::isAvailable()) {
        if (auto cached = LevelTagsClient::get().cachedTagsFor(levelID)) {
            if (!cached->empty()) onTagsResolved(levelID, *cached);
        } else {
            LevelTagsClient::get().fetchTags({levelID}, [levelID](LevelTagMap tags) {
                auto it = tags.find(levelID);
                if (it == tags.end() || it->second.empty()) return;
                TasteProfile::get().onTagsResolved(levelID, it->second);
            });
        }
    }
}

void TasteProfile::onLevelEnter(GJGameLevel* level) {
    if (!trackingEnabled()) return;
    if (!level || level->m_levelID <= 0) return;

    {
        std::lock_guard lock(m_mutex);

        int id = level->m_levelID;
        m_activeSessionLevelID = id;
        m_sessionStart = std::chrono::steady_clock::now();

        auto& rec = m_levels[id];
        rec.playCount++;
        populateMetadataLocked(rec, level);
        rec.lastSeen = static_cast<int64_t>(std::time(nullptr));

        m_dirty = true;
        m_snapshotStale = true;
    }
}

void TasteProfile::onLevelExit(GJGameLevel* level) {
    if (!trackingEnabled()) return;
    if (!level || level->m_levelID <= 0) return;

    bool shouldSave = false;
    {
        std::lock_guard lock(m_mutex);

        int id = level->m_levelID;
        if (m_activeSessionLevelID != id) return;

        auto elapsed = std::chrono::steady_clock::now() - m_sessionStart;

        auto& rec = m_levels[id];
        rec.playSeconds += std::chrono::duration<float>(elapsed).count();
        populateMetadataLocked(rec, level);
        rec.lastSeen = static_cast<int64_t>(std::time(nullptr));

        m_activeSessionLevelID = 0;
        m_dirty = true;
        m_snapshotStale = true;
        shouldSave = true;
    }

    if (shouldSave) save();
}

void TasteProfile::onLevelComplete(GJGameLevel* level) {
    if (!trackingEnabled()) return;
    if (!level || level->m_levelID <= 0) return;

    {
        std::lock_guard lock(m_mutex);

        auto& rec = m_levels[level->m_levelID];
        rec.completed = true;
        rec.bestPercent = 100;
        populateMetadataLocked(rec, level);
        rec.lastSeen = static_cast<int64_t>(std::time(nullptr));
        m_dirty = true;
        m_snapshotStale = true;
    }

    save();
}

void TasteProfile::onLevelVote(int levelID, bool liked) {
    if (!trackingEnabled()) return;
    if (levelID <= 0) return;

    {
        std::lock_guard lock(m_mutex);

        auto& rec = m_levels[levelID];
        rec.vote = liked ? 1 : -1;
        rec.lastSeen = static_cast<int64_t>(std::time(nullptr));
        // a like after exclusion is a change of mind.
        if (liked) rec.dismissed = false;
        m_dirty = true;
        m_snapshotStale = true;
    }

    backfillLevelAndTags(levelID, true);
}

void TasteProfile::onThumbnailRated(int levelID, int stars) {
    if (!trackingEnabled()) return;
    if (levelID <= 0 || stars < 1 || stars > 5) return;

    {
        std::lock_guard lock(m_mutex);
        auto& rec = m_levels[levelID];
        rec.thumbnailRating = stars;
        rec.lastSeen = static_cast<int64_t>(std::time(nullptr));
        m_dirty = true;
        m_snapshotStale = true;
    }

    backfillLevelAndTags(levelID, true);
}

void TasteProfile::onTagsResolved(int levelID, std::vector<std::string> const& tags) {
    if (levelID <= 0) return;

    std::lock_guard lock(m_mutex);
    auto it = m_levels.find(levelID);
    // only touched levels enter the model.
    if (it == m_levels.end()) return;
    if (it->second.tags == tags) return;

    it->second.tags = tags;
    m_dirty = true;
    m_snapshotStale = true;
}

void TasteProfile::onLevelDismissed(int levelID) {
    if (levelID <= 0) return;

    {
        std::lock_guard lock(m_mutex);
        auto& rec = m_levels[levelID];
        rec.dismissed = true;
        rec.lastSeen = static_cast<int64_t>(std::time(nullptr));
        m_dirty = true;
        m_snapshotStale = true;
    }

    backfillLevelAndTags(levelID, true);
}

void TasteProfile::onLevelDismissed(GJGameLevel* level, std::vector<std::string> const& tags) {
    if (!level || level->m_levelID <= 0) return;

    std::lock_guard lock(m_mutex);
    auto& rec = m_levels[level->m_levelID];
    rec.dismissed = true;
    populateMetadataLocked(rec, level);
    if (!tags.empty() && rec.tags.empty()) {
        rec.tags = tags;
    }
    rec.lastSeen = static_cast<int64_t>(std::time(nullptr));
    m_dirty = true;
    m_snapshotStale = true;
}

void TasteProfile::onFavoriteCreator(int creatorID, int userID) {
    if (creatorID <= 0) return;
    std::lock_guard lock(m_mutex);
    m_favoriteCreators.insert(creatorID);
    if (userID > 0) m_creatorAccountToUserID[creatorID] = userID;
    m_dirty = true;
    m_snapshotStale = true;
}

void TasteProfile::onUnfavoriteCreator(int creatorID) {
    if (creatorID <= 0) return;
    std::lock_guard lock(m_mutex);
    m_favoriteCreators.erase(creatorID);
    m_dirty = true;
    m_snapshotStale = true;
}

void TasteProfile::onFavoriteLevel(int levelID) {
    if (levelID <= 0) return;
    {
        std::lock_guard lock(m_mutex);
        m_favoriteLevels.insert(levelID);
        m_levels[levelID].favoriteLevel = true;
        m_levels[levelID].lastSeen = static_cast<int64_t>(std::time(nullptr));
        m_dirty = true;
        m_snapshotStale = true;
    }
    backfillLevelAndTags(levelID, true);
}

void TasteProfile::onFavoriteLevel(GJGameLevel* level) {
    if (!level || level->m_levelID <= 0) return;
    std::lock_guard lock(m_mutex);
    int levelID = level->m_levelID;
    m_favoriteLevels.insert(levelID);
    auto& rec = m_levels[levelID];
    rec.favoriteLevel = true;
    populateMetadataLocked(rec, level);
    rec.lastSeen = static_cast<int64_t>(std::time(nullptr));
    m_dirty = true;
    m_snapshotStale = true;
}

void TasteProfile::onUnfavoriteLevel(int levelID) {
    if (levelID <= 0) return;
    std::lock_guard lock(m_mutex);
    m_favoriteLevels.erase(levelID);
    auto it = m_levels.find(levelID);
    if (it != m_levels.end()) it->second.favoriteLevel = false;
    m_dirty = true;
    m_snapshotStale = true;
}

bool TasteProfile::isCreatorFavorited(int creatorID) const {
    std::lock_guard lock(m_mutex);
    return m_favoriteCreators.count(creatorID) > 0;
}

bool TasteProfile::isLevelFavorited(int levelID) const {
    std::lock_guard lock(m_mutex);
    return m_favoriteLevels.count(levelID) > 0;
}

void TasteProfile::setPinnedTag(std::string const& tag, int vote) {
    if (tag.empty()) return;
    std::lock_guard lock(m_mutex);
    if (vote == 0) {
        m_pinnedTags.erase(tag);
    } else {
        m_pinnedTags[tag] = vote > 0 ? 1 : -1;
    }
    m_dirty = true;
    m_snapshotStale = true;
}

int TasteProfile::pinnedTagVote(std::string const& tag) const {
    std::lock_guard lock(m_mutex);
    auto it = m_pinnedTags.find(tag);
    return it != m_pinnedTags.end() ? it->second : 0;
}

std::pair<int, int> TasteProfile::pinnedTagCounts() const {
    std::lock_guard lock(m_mutex);
    int loved = 0;
    int avoided = 0;
    for (auto const& [_, vote] : m_pinnedTags) {
        if (vote > 0) ++loved;
        else if (vote < 0) ++avoided;
    }
    return {loved, avoided};
}

void TasteProfile::clearPinnedTags() {
    std::lock_guard lock(m_mutex);
    if (m_pinnedTags.empty()) return;
    m_pinnedTags.clear();
    m_dirty = true;
    m_snapshotStale = true;
}

void TasteProfile::applySeedLocked(
    TasteSnapshot& snapshot,
    float& qualityWeight,
    float& ratedWeight,
    float& featuredWeight,
    float& epicWeight,
    float& legendaryWeight,
    float& mythicWeight,
    float& platformerWeight
) const {
    float seedAgeDays = 0.f;
    if (m_seedUpdatedAt > 0) {
        seedAgeDays = std::max(0.f, static_cast<float>(std::time(nullptr) - m_seedUpdatedAt) / 86400.f);
    }
    float const priorW = computeSeedPriorWeight(qualityWeight, seedAgeDays);

    if (m_seedDifficulty >= 10) {
        int diffIdx = std::clamp(m_seedDifficulty / 10, 1, static_cast<int>(kDifficultyBuckets) - 1);
        float center = 0.65f;
        float left = (diffIdx > 1) ? (diffIdx == 6 ? 0.12f : 0.175f) : 0.f;
        float right = (diffIdx + 1 < static_cast<int>(kDifficultyBuckets)) ? 0.175f : 0.f;
        float sum = center + left + right;
        snapshot.difficultyHistogram[diffIdx] += priorW * (center / sum);
        if (left > 0.f) snapshot.difficultyHistogram[diffIdx - 1] += priorW * (left / sum);
        if (right > 0.f) snapshot.difficultyHistogram[diffIdx + 1] += priorW * (right / sum);
    }

    if (m_seedPlatformerRatio >= 0.75f) {
        snapshot.lengthHistogram[5] += priorW;
    } else {
        float classicShare = (m_seedPlatformerRatio >= 0.35f) ? 0.60f : 1.0f;
        float platShare = 1.0f - classicShare;
        if (platShare > 0.f) snapshot.lengthHistogram[5] += priorW * platShare;

        if (m_seedLength >= 0 && m_seedLength <= 4) {
            float center = 0.60f;
            float left = (m_seedLength > 0) ? 0.20f : 0.f;
            float right = (m_seedLength < 4) ? 0.20f : 0.f;
            float sum = center + left + right;
            snapshot.lengthHistogram[m_seedLength] += priorW * classicShare * (center / sum);
            if (left > 0.f) snapshot.lengthHistogram[m_seedLength - 1] += priorW * classicShare * (left / sum);
            if (right > 0.f) snapshot.lengthHistogram[m_seedLength + 1] += priorW * classicShare * (right / sum);
        } else {
            static constexpr std::array<float, 5> kDefaultClassic = {0.12f, 0.22f, 0.30f, 0.24f, 0.12f};
            for (int i = 0; i < 5; i++) {
                snapshot.lengthHistogram[i] += priorW * classicShare * kDefaultClassic[i];
            }
        }
    }

    if (m_seedDifficulty == 60 && m_seedDemonDifficulty >= 1 && m_seedDemonDifficulty <= 5) {
        float center = 0.80f;
        float left = (m_seedDemonDifficulty > 1) ? 0.10f : 0.f;
        float right = (m_seedDemonDifficulty < 5) ? 0.10f : 0.f;
        float sum = center + left + right;
        snapshot.demonHistogram[m_seedDemonDifficulty] += priorW * (center / sum);
        if (left > 0.f) snapshot.demonHistogram[m_seedDemonDifficulty - 1] += priorW * (left / sum);
        if (right > 0.f) snapshot.demonHistogram[m_seedDemonDifficulty + 1] += priorW * (right / sum);
    }

    qualityWeight += priorW;
    if (m_seedStarRated) ratedWeight += priorW;
    if (m_seedFeatured) featuredWeight += priorW * 0.85f;
    if (m_seedEpic) epicWeight += priorW * 0.75f;
    if (m_seedMinRatingTier >= 3) legendaryWeight += priorW * 0.65f;
    if (m_seedMinRatingTier >= 4) mythicWeight += priorW * 0.55f;
    platformerWeight += priorW * std::clamp(m_seedPlatformerRatio, 0.f, 1.f);
}

void TasteProfile::seedPreferences(int difficulty, float platformerRatio, int length,
                                   bool starRated, bool featured, bool epic, int demonDifficulty,
                                   int minRatingTier) {
    std::lock_guard lock(m_mutex);

    m_seeded = true;
    m_seedDifficulty = std::clamp(difficulty, 10, 60);
    m_seedPlatformerRatio = std::clamp(platformerRatio, 0.f, 1.f);
    m_seedLength = std::clamp(length, 0, 5);
    m_seedStarRated = starRated;
    m_seedFeatured = featured;
    m_seedEpic = epic;
    m_seedDemonDifficulty = std::clamp(demonDifficulty, 0, 5);
    if (minRatingTier >= 0 && minRatingTier <= 4) {
        m_seedMinRatingTier = minRatingTier;
    } else if (epic) {
        m_seedMinRatingTier = 2;
    } else if (featured) {
        m_seedMinRatingTier = 1;
    } else {
        m_seedMinRatingTier = 0;
    }
    m_seedUpdatedAt = static_cast<int64_t>(std::time(nullptr));

    m_dirty = true;
    m_snapshotStale = true;

    log::info("[ForYou] Seeded priors: diff={} platformer={:.2f} len={} tier={} demon={}",
              m_seedDifficulty, m_seedPlatformerRatio, m_seedLength, m_seedMinRatingTier, m_seedDemonDifficulty);
}

SeedPreferences TasteProfile::currentPreferences() const {
    std::lock_guard lock(m_mutex);
    ensureSnapshotLocked();

    SeedPreferences out;
    out.seeded = m_seeded;
    if (m_seeded) {
        out.difficulty = m_seedDifficulty;
        out.platformerRatio = m_seedPlatformerRatio;
        out.length = m_seedLength;
        out.minRatingTier = std::clamp(m_seedMinRatingTier, 0, 4);
        out.demonDifficulty = m_seedDemonDifficulty;
        return out;
    }

    if (m_snapshot.preferredDifficulty >= 10) {
        out.difficulty = m_snapshot.preferredDifficulty;
    }
    out.platformerRatio = m_snapshot.platformerRatio;
    out.length = (m_snapshot.preferredLength >= 0 && m_snapshot.preferredLength <= 4)
        ? m_snapshot.preferredLength
        : 5;
    out.demonDifficulty = m_snapshot.preferredDemonDifficulty;
    if (m_snapshot.mythicRatio >= 0.35f) out.minRatingTier = 4;
    else if (m_snapshot.legendaryRatio >= 0.35f) out.minRatingTier = 3;
    else if (m_snapshot.epicRatio >= 0.45f) out.minRatingTier = 2;
    else if (m_snapshot.featuredRatio >= 0.65f) out.minRatingTier = 1;
    else out.minRatingTier = 0;
    return out;
}

void TasteProfile::syncFromGameHistory() {
    if (paimon::isRuntimeShuttingDown() || !trackingEnabled()) return;
    auto* glm = GameLevelManager::get();
    if (!glm) return;

    struct ImportedLevel {
        int id = 0;
        GJGameLevel* level = nullptr;
        int gdVote = 0;
        bool alreadyPlayed = false;
        bool worthy = false;
    };

    std::unordered_map<int, GJGameLevel*> rawLevels;
    if (auto* saved = glm->getSavedLevels(false, 0)) {
        for (auto* obj : CCArrayExt<CCObject*>(saved)) {
            if (auto* lvl = typeinfo_cast<GJGameLevel*>(obj); lvl && lvl->m_levelID > 0) {
                rawLevels[lvl->m_levelID.value()] = lvl;
            }
        }
    }
    if (glm->m_downloadedLevels && glm->m_downloadedLevels->m_eDictType == CCDictionary::kCCDictStr) {
        for (auto [_, obj] : CCDictionaryExt<std::string_view, CCObject*>(glm->m_downloadedLevels)) {
            if (auto* lvl = typeinfo_cast<GJGameLevel*>(obj); lvl && lvl->m_levelID > 0) {
                rawLevels.try_emplace(lvl->m_levelID.value(), lvl);
            }
        }
    }

    std::vector<ImportedLevel> imported;
    imported.reserve(rawLevels.size());
    for (auto const& [id, lvl] : rawLevels) {
        int gdVote = 0;
        if (glm->m_likedLevels) {
            std::string const likeKey = fmt::format("like_1_{}_1_0", id);
            std::string const dislikeKey = fmt::format("like_1_{}_0_0", id);
            if (glm->m_likedLevels->objectForKey(likeKey)) gdVote = 1;
            else if (glm->m_likedLevels->objectForKey(dislikeKey)) gdVote = -1;
        }

        bool const plat = lvl->isPlatformer() || lvl->m_levelLength == 5;
        bool const completed = lvl->m_normalPercent >= 100 || (plat && lvl->m_bestTime > 0);
        bool const alreadyPlayed = completed || lvl->m_attempts >= 8 || lvl->m_normalPercent >= 50;
        bool const worthy = completed || lvl->m_levelFavorited ||
                            lvl->m_normalPercent >= 25 || lvl->m_attempts >= 5 || gdVote != 0;

        if (alreadyPlayed || worthy) {
            imported.push_back({id, lvl, gdVote, alreadyPlayed, worthy});
        }
    }

    std::unordered_set<int> followed;
    if (glm->m_followedCreators && glm->m_followedCreators->m_eDictType == CCDictionary::kCCDictStr) {
        for (auto [key, _] : CCDictionaryExt<std::string_view, CCObject*>(glm->m_followedCreators)) {
            auto parsed = geode::utils::numFromString<int>(key);
            if (parsed.isOk() && parsed.unwrap() > 0) {
                followed.insert(parsed.unwrap());
            }
        }
    }

    std::unordered_map<int, int> accountToUser;
    auto resolveUserId = [&](int accID) {
        if (accID <= 0 || !glm->m_accountIDtoUserIDDict) return;
        if (auto* obj = glm->m_accountIDtoUserIDDict->objectForKey(std::to_string(accID))) {
            if (auto* str = typeinfo_cast<CCString*>(obj)) {
                auto parsed = geode::utils::numFromString<int>(str->getCString());
                if (parsed.isOk() && parsed.unwrap() > 0) {
                    accountToUser[accID] = parsed.unwrap();
                }
            }
        }
    };
    for (int accID : followed) resolveUserId(accID);
    for (auto const& item : imported) {
        if (item.level && item.level->m_accountID > 0 && item.level->m_userID > 0) {
            accountToUser[item.level->m_accountID.value()] = item.level->m_userID.value();
        }
    }

    int64_t const importedTimestamp = static_cast<int64_t>(std::time(nullptr)) - 14LL * 86400LL;
    bool changed = false;

    {
        std::lock_guard lock(m_mutex);

        for (int accID : m_favoriteCreators) {
            if (!accountToUser.count(accID) && !m_creatorAccountToUserID.count(accID)) {
                resolveUserId(accID);
            }
        }

        if (m_followedCreators != followed) {
            m_followedCreators = std::move(followed);
            m_snapshotStale = true;
            changed = true;
        }

        for (auto const& [accID, userID] : accountToUser) {
            auto it = m_creatorAccountToUserID.find(accID);
            if (it == m_creatorAccountToUserID.end() || it->second != userID) {
                m_creatorAccountToUserID[accID] = userID;
                m_snapshotStale = true;
                changed = true;
            }
        }

        for (auto const& item : imported) {
            if (item.alreadyPlayed && m_gdPlayedIDs.insert(item.id).second) {
                changed = true;
            }
            if (!item.worthy) continue;

            bool const existed = m_levels.count(item.id) > 0;
            auto& rec = m_levels[item.id];
            int const prevDiff = rec.difficulty;
            int const prevDemon = rec.demonDifficulty;
            int const prevBest = rec.bestPercent;
            bool const prevComp = rec.completed;
            bool const prevFav = rec.favoriteLevel;
            int const prevVote = rec.vote;
            int const prevCreator = rec.creatorID;

            populateMetadataLocked(rec, item.level);
            if (rec.vote == 0 && item.gdVote != 0) rec.vote = item.gdVote;
            if (rec.lastSeen == 0) rec.lastSeen = importedTimestamp;

            if (!existed || rec.difficulty != prevDiff || rec.demonDifficulty != prevDemon ||
                rec.bestPercent != prevBest || rec.completed != prevComp ||
                rec.favoriteLevel != prevFav || rec.vote != prevVote ||
                rec.creatorID != prevCreator) {
                m_snapshotStale = true;
                changed = true;
            }
        }

        if (changed) m_dirty = true;
    }

    if (changed) save();
}

float TasteProfile::interactionWeightLocked(LevelInteraction const& rec) const {
    InteractionSignals signals;
    signals.playCount = rec.playCount;
    signals.playSeconds = rec.playSeconds;
    signals.attempts = rec.attempts;
    signals.bestPercent = rec.bestPercent;
    signals.completed = rec.completed;
    signals.vote = rec.vote;
    signals.favoriteLevel = rec.favoriteLevel;
    signals.thumbnailRating = rec.thumbnailRating;
    signals.dismissed = rec.dismissed;

    float ageDays = 0.f;
    if (rec.lastSeen > 0) {
        ageDays = std::max(0.f, static_cast<float>(std::time(nullptr) - rec.lastSeen) / 86400.f);
    }

    bool const favCreator = rec.creatorID > 0 && m_favoriteCreators.count(rec.creatorID) > 0;
    bool const folCreator = rec.creatorID > 0 && m_followedCreators.count(rec.creatorID) > 0;
    return computeInteractionWeight(signals, ageDays, favCreator, folCreator);
}

void TasteProfile::ensureSnapshotLocked() const {
    if (!m_snapshotStale) return;
    rebuildLocked();
}

void TasteProfile::rebuildLocked() const {
    TasteSnapshot snap;
    snap.favoriteCreators = m_favoriteCreators;
    snap.followedCreators = m_followedCreators;
    snap.favoriteLevels = m_favoriteLevels;
    snap.creatorAccountToUserID = m_creatorAccountToUserID;
    snap.pinnedTags = m_pinnedTags;
    snap.explicitMinRatingTier = m_seeded ? m_seedMinRatingTier : -1;

    std::unordered_map<std::string, float> tagSum;
    std::unordered_map<std::string, float> tagSupport;
    std::unordered_map<int, float> creatorSum;
    std::unordered_map<int, float> creatorSupport;
    std::unordered_map<int, float> songSum;
    std::unordered_map<int, float> songSupport;
    std::vector<std::pair<int, float>> positiveLevels;

    float qualityWeight = 0.f;
    float ratedWeight = 0.f;
    float featuredWeight = 0.f;
    float epicWeight = 0.f;
    float legendaryWeight = 0.f;
    float mythicWeight = 0.f;
    float platformerWeight = 0.f;

    for (auto const& [id, rec] : m_levels) {
        float w = interactionWeightLocked(rec);

        if (rec.vote > 0) snap.likeCount++;
        else if (rec.vote < 0) snap.dislikeCount++;

        if (std::fabs(w) >= kSignalThreshold) {
            snap.signalCount++;
            if (!rec.tags.empty()) snap.taggedSignalCount++;
        }

        for (auto const& tag : rec.tags) {
            tagSum[tag] += w;
            tagSupport[tag] += 1.f;
        }
        if (rec.creatorID > 0) {
            creatorSum[rec.creatorID] += w;
            creatorSupport[rec.creatorID] += 1.f;
        }
        if (rec.songID > 0) {
            songSum[rec.songID] += w;
            songSupport[rec.songID] += 1.f;
        }

        // only positive interactions shape the preference histograms.
        if (w <= 0.f) continue;

        positiveLevels.emplace_back(id, w);

        int diffIdx = std::clamp(rec.difficulty / 10, 0, static_cast<int>(kDifficultyBuckets) - 1);
        snap.difficultyHistogram[diffIdx] += w;

        int lenIdx = rec.platformer ? 5 : std::clamp(rec.length, 0, 4);
        snap.lengthHistogram[lenIdx] += w;

        if (rec.difficulty == 60 && rec.demonDifficulty >= 1 && rec.demonDifficulty <= 5) {
            snap.demonHistogram[rec.demonDifficulty] += w;
        }

        qualityWeight += w;
        if (rec.stars > 0)     ratedWeight += w;
        if (rec.featured)      featuredWeight += w;
        if (rec.epicTier >= 1) epicWeight += w;
        if (rec.epicTier >= 2) legendaryWeight += w;
        if (rec.epicTier >= 3) mythicWeight += w;
        if (rec.platformer)    platformerWeight += w;
    }

    std::sort(positiveLevels.begin(), positiveLevels.end(), [](auto const& a, auto const& b) {
        return a.second > b.second;
    });
    for (size_t i = 0; i < std::min<size_t>(5, positiveLevels.size()); i++) {
        snap.topPositiveLevels.push_back(positiveLevels[i].first);
    }

    if (m_seeded) {
        applySeedLocked(snap, qualityWeight, ratedWeight, featuredWeight,
                        epicWeight, legendaryWeight, mythicWeight, platformerWeight);
    }

    if (qualityWeight > 0.f) {
        snap.starRatedRatio  = ratedWeight / qualityWeight;
        snap.featuredRatio   = featuredWeight / qualityWeight;
        snap.epicRatio       = epicWeight / qualityWeight;
        snap.legendaryRatio  = legendaryWeight / qualityWeight;
        snap.mythicRatio     = mythicWeight / qualityWeight;
        snap.platformerRatio = platformerWeight / qualityWeight;
    }

    normalize(snap.difficultyHistogram.data(), snap.difficultyHistogram.size());
    normalize(snap.lengthHistogram.data(), snap.lengthHistogram.size());
    normalize(snap.demonHistogram.data(), snap.demonHistogram.size());

    auto modeOf = [](auto const& histogram, size_t startIdx = 0) {
        size_t best = startIdx;
        for (size_t i = startIdx + 1; i < histogram.size(); i++) {
            if (histogram[i] > histogram[best]) best = i;
        }
        return histogram[best] > 0.f ? static_cast<int>(best) : -1;
    };

    int diffMode = modeOf(snap.difficultyHistogram);
    if (diffMode >= 0) {
        snap.preferredDifficulty = diffMode * 10;
        int secMode = -1;
        float secMass = 0.179999f;
        for (size_t i = 1; i < snap.difficultyHistogram.size(); i++) {
            if (static_cast<int>(i) == diffMode) continue;
            if (snap.difficultyHistogram[i] > secMass) {
                secMass = snap.difficultyHistogram[i];
                secMode = static_cast<int>(i);
            }
        }
        snap.secondaryDifficulty = secMode > 0 ? secMode * 10 : 0;
    }

    int lenMode = modeOf(snap.lengthHistogram);
    snap.preferredLength = lenMode >= 0 ? lenMode : 5;

    int demonMode = modeOf(snap.demonHistogram, 1);
    snap.preferredDemonDifficulty = demonMode > 0 ? demonMode : 0;

    // shrink means so rare tags cannot outrank consistent preferences.
    for (auto const& [tag, sum] : tagSum) {
        snap.tagAffinity[tag] = sum / (tagSupport[tag] + kTagShrinkage);
    }
    // pinned tags outrank inferred values without erasing them.
    for (auto const& [tag, vote] : m_pinnedTags) {
        float pinned = static_cast<float>(vote) * kPinnedTagWeight;
        auto it = snap.tagAffinity.find(tag);
        snap.tagAffinity[tag] = it != snap.tagAffinity.end() ? it->second * 0.5f + pinned : pinned;
    }

    // normalize to [-1, 1] so weights are history-independent.
    float maxAbs = 0.f;
    for (auto const& [tag, affinity] : snap.tagAffinity) {
        maxAbs = std::max(maxAbs, std::fabs(affinity));
    }
    if (maxAbs > 0.f) {
        for (auto& [tag, affinity] : snap.tagAffinity) affinity /= maxAbs;
    }

    snap.topTags = rankTop(snap.tagAffinity, kMaxRankedTags, true);
    snap.avoidedTags = rankTop(snap.tagAffinity, kMaxRankedTags, false);

    for (auto const& [creatorID, sum] : creatorSum) {
        snap.creatorAffinity[creatorID] = sum / (creatorSupport[creatorID] + 1.f);
    }
    for (int creatorID : m_followedCreators) {
        if (!m_favoriteCreators.count(creatorID)) {
            snap.creatorAffinity[creatorID] = std::max(snap.creatorAffinity[creatorID], 0.f) + 2.0f;
        }
    }
    for (int creatorID : m_favoriteCreators) {
        snap.creatorAffinity[creatorID] = std::max(snap.creatorAffinity[creatorID], 0.f) + 5.f;
    }
    for (auto const& [songID, sum] : songSum) {
        snap.songAffinity[songID] = sum / (songSupport[songID] + 1.f);
    }
    snap.topCreators = rankTop(snap.creatorAffinity, kMaxRankedCreators, true);
    snap.topSongs = rankTop(snap.songAffinity, kMaxRankedSongs, true);

    m_snapshot = std::move(snap);
    m_snapshotStale = false;
}

TasteSnapshot TasteProfile::snapshot() const {
    std::lock_guard lock(m_mutex);
    ensureSnapshotLocked();
    return m_snapshot;
}

bool TasteProfile::isWarm() const {
    std::lock_guard lock(m_mutex);
    ensureSnapshotLocked();
    return m_seeded || m_snapshot.signalCount >= 3 || !m_pinnedTags.empty();
}

bool TasteProfile::isKnownLevel(int levelID) const {
    std::lock_guard lock(m_mutex);
    return m_levels.count(levelID) > 0;
}

bool TasteProfile::isAlreadyPlayedInGD(int levelID) const {
    if (levelID <= 0) return false;
    {
        std::lock_guard lock(m_mutex);
        if (m_gdPlayedIDs.count(levelID) > 0) return true;
    }
    if (auto* level = findLevelInGD(levelID)) {
        bool const plat = level->isPlatformer() || level->m_levelLength == 5;
        bool const completed = level->m_normalPercent >= 100 || (plat && level->m_bestTime > 0);
        return completed || level->m_attempts >= 8 || level->m_normalPercent >= 50;
    }
    return false;
}

int TasteProfile::favouriteLevelIDForSimilarity() const {
    std::lock_guard lock(m_mutex);
    int best = 0;
    float bestWeight = 0.f;
    for (auto const& [id, rec] : m_levels) {
        float w = interactionWeightLocked(rec);
        if (w > bestWeight) {
            bestWeight = w;
            best = id;
        }
    }
    return best;
}

std::unordered_set<int> TasteProfile::knownLevelIDs() const {
    std::lock_guard lock(m_mutex);
    std::unordered_set<int> out;
    out.reserve(m_levels.size() + m_gdPlayedIDs.size());
    for (auto const& [id, rec] : m_levels) out.insert(id);
    for (int id : m_gdPlayedIDs) out.insert(id);
    return out;
}

std::vector<int> TasteProfile::untaggedTopLevelIDs(size_t maxCount) const {
    std::lock_guard lock(m_mutex);
    std::vector<std::pair<int, float>> candidates;
    for (auto const& [id, rec] : m_levels) {
        if (!rec.tags.empty()) continue;
        float mag = std::fabs(interactionWeightLocked(rec));
        if (mag >= 0.5f) {
            candidates.emplace_back(id, mag);
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](auto const& a, auto const& b) {
        return a.second > b.second;
    });
    if (candidates.size() > maxCount) candidates.resize(maxCount);

    std::vector<int> out;
    out.reserve(candidates.size());
    for (auto const& [id, _] : candidates) out.push_back(id);
    return out;
}

matjson::Value TasteProfile::toJson(LevelInteraction const& rec) const {
    auto obj = matjson::Value::object();
    obj["playCount"] = rec.playCount;
    obj["playSeconds"] = rec.playSeconds;
    obj["attempts"] = rec.attempts;
    obj["bestPercent"] = rec.bestPercent;
    obj["completed"] = rec.completed;
    obj["vote"] = rec.vote;
    obj["favoriteLevel"] = rec.favoriteLevel;
    obj["thumbnailRating"] = rec.thumbnailRating;
    obj["dismissed"] = rec.dismissed;
    obj["difficulty"] = rec.difficulty;
    obj["demonDifficulty"] = rec.demonDifficulty;
    obj["autoLevel"] = rec.autoLevel;
    obj["stars"] = rec.stars;
    obj["length"] = rec.length;
    obj["platformer"] = rec.platformer;
    obj["featured"] = rec.featured;
    obj["epicTier"] = rec.epicTier;
    obj["songID"] = rec.songID;
    obj["creatorID"] = rec.creatorID;
    obj["creatorUserID"] = rec.creatorUserID;
    obj["lastSeen"] = rec.lastSeen;
    if (!rec.tags.empty()) {
        auto tags = matjson::Value::array();
        for (auto const& tag : rec.tags) tags.push(tag);
        obj["tags"] = tags;
    }
    return obj;
}

LevelInteraction TasteProfile::fromJson(matjson::Value const& value, bool migrateV3) const {
    LevelInteraction rec;
    readSharedInteractionFields(rec, value);
    rec.playSeconds = static_cast<float>(value["playSeconds"].asDouble().unwrapOr(0.0));
    rec.vote = std::clamp<int>(static_cast<int>(value["vote"].asInt().unwrapOr(0)), -1, 1);
    rec.favoriteLevel = value["favoriteLevel"].asBool().unwrapOr(false);
    rec.dismissed = value["dismissed"].asBool().unwrapOr(false);
    rec.autoLevel = value["autoLevel"].asBool().unwrapOr(false);
    rec.platformer = value["platformer"].asBool().unwrapOr(false);
    rec.epicTier = value["epicTier"].asInt().unwrapOr(0);
    rec.creatorUserID = value["creatorUserID"].asInt().unwrapOr(0);
    rec.lastSeen = static_cast<int64_t>(value["lastSeen"].asInt().unwrapOr(0));

    if (migrateV3) {
        rec.difficulty = migrateLegacyDifficulty(rec.difficulty, rec.stars);
        if (rec.stars == 1 && !rec.platformer) rec.autoLevel = true;
        rec.demonDifficulty = migrateLegacyDemonDifficulty(rec.demonDifficulty, rec.difficulty == 60);
    }
    return rec;
}

LevelInteraction TasteProfile::fromLegacyJson(matjson::Value const& value) const {
    LevelInteraction rec;
    readSharedInteractionFields(rec, value);
    rec.playSeconds = static_cast<float>(value["totalTime"].asDouble().unwrapOr(0.0));
    // v2 recorded only positives and conflated favorites with likes.
    rec.vote = value["liked"].asBool().unwrapOr(false) ? 1 : 0;
    rec.favoriteLevel = value["isFavoriteLevel"].asBool().unwrapOr(false);
    rec.platformer = value["isPlatformer"].asBool().unwrapOr(false);
    rec.epicTier = value["epic"].asBool().unwrapOr(false) ? 1 : 0;
    rec.lastSeen = static_cast<int64_t>(value["lastPlayed"].asInt().unwrapOr(0));
    rec.difficulty = migrateLegacyDifficulty(rec.difficulty, rec.stars);
    rec.demonDifficulty = migrateLegacyDemonDifficulty(rec.demonDifficulty, rec.difficulty == 60);
    return rec;
}

void TasteProfile::load() {
    std::lock_guard lock(m_mutex);

    auto path = profilePath();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) return;

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        log::warn("[ForYou] Could not open the taste profile for reading");
        return;
    }
    std::streamoff const size = file.tellg();
    if (size <= 0 || size > 16ll * 1024 * 1024) return;
    file.seekg(0, std::ios::beg);
    std::string contents(static_cast<size_t>(size), '\0');
    if (!file.read(contents.data(), size)) return;

    auto parsed = matjson::parse(contents);
    if (!parsed.isOk()) {
        log::warn("[ForYou] Taste profile is not valid JSON: {}", parsed.unwrapErr());
        return;
    }
    // avoid operator[] here; probing must not insert null entries.
    auto document = parsed.unwrap();
    matjson::Value const& root = document;

    int version = root["version"].asInt().unwrapOr(2);
    bool legacyV2 = version < 3;
    bool migrateV3 = version < 4;

    if (root["levels"].isObject()) {
        for (auto const& [key, value] : root["levels"]) {
            auto id = geode::utils::numFromString<int>(key);
            if (!id.isOk()) continue;
            auto rec = legacyV2 ? fromLegacyJson(value) : fromJson(value, migrateV3);
            if (rec.creatorID > 0 && rec.creatorUserID > 0) {
                m_creatorAccountToUserID[rec.creatorID] = rec.creatorUserID;
            }
            m_levels[id.unwrap()] = std::move(rec);
        }
    }

    paimon::json::forEachInArray(root["favoriteCreators"], [&](matjson::Value const& value) {
        int id = value.asInt().unwrapOr(0);
        if (id > 0) m_favoriteCreators.insert(id);
    });
    paimon::json::forEachInArray(root["favoriteLevels"], [&](matjson::Value const& value) {
        int id = value.asInt().unwrapOr(0);
        if (id > 0) m_favoriteLevels.insert(id);
    });

    if (root["creatorUserIDs"].isObject()) {
        for (auto const& [accStr, userVal] : root["creatorUserIDs"]) {
            auto accId = geode::utils::numFromString<int>(accStr);
            int userId = userVal.asInt().unwrapOr(0);
            if (accId.isOk() && accId.unwrap() > 0 && userId > 0) {
                m_creatorAccountToUserID[accId.unwrap()] = userId;
            }
        }
    }

    if (root["pinnedTags"].isObject()) {
        for (auto const& [tag, value] : root["pinnedTags"]) {
            int vote = value.asInt().unwrapOr(0);
            if (vote != 0 && !tag.empty()) m_pinnedTags[tag] = vote > 0 ? 1 : -1;
        }
    }

    // v2 used the old preferencesseeded/seededpreferences names.
    m_seeded = root["seeded"].asBool().unwrapOr(false) ||
               root["preferencesSeeded"].asBool().unwrapOr(false);
    auto const& seed = root.contains("seed") ? root["seed"] : root["seededPreferences"];
    if (m_seeded && seed.isObject()) {
        m_seedDifficulty = seed["difficulty"].asInt().unwrapOr(30);
        m_seedPlatformerRatio = static_cast<float>(seed["platformerRatio"].asDouble().unwrapOr(0.0));
        m_seedLength = seed["length"].asInt().unwrapOr(5);
        m_seedStarRated = seed["starRated"].asBool().unwrapOr(true);
        m_seedFeatured = seed["featured"].asBool().unwrapOr(false);
        m_seedEpic = seed["epic"].asBool().unwrapOr(false);
        m_seedDemonDifficulty = seed["demonDifficulty"].asInt().unwrapOr(0);
        if (seed.contains("minRatingTier")) {
            m_seedMinRatingTier = std::clamp<int>(seed["minRatingTier"].asInt().unwrapOr(0), 0, 4);
        } else {
            m_seedMinRatingTier = m_seedEpic ? 2 : (m_seedFeatured ? 1 : 0);
        }
        m_seedUpdatedAt = static_cast<int64_t>(seed["updatedAt"].asInt().unwrapOr(0));
    }

    rebuildLocked();
    m_dirty = migrateV3; // rewrite migrated data on the next save.
    log::info("[ForYou] Loaded {} tracked levels (v{}, {} likes, {} dislikes)",
              m_levels.size(), version, m_snapshot.likeCount, m_snapshot.dislikeCount);
}

void TasteProfile::save() {
    std::lock_guard lock(m_mutex);
    if (!m_dirty) return;

    auto root = matjson::Value::object();
    root["version"] = 4;

    auto levels = matjson::Value::object();
    for (auto const& [id, rec] : m_levels) {
        levels[std::to_string(id)] = toJson(rec);
    }
    root["levels"] = levels;

    auto creators = matjson::Value::array();
    for (int id : m_favoriteCreators) creators.push(id);
    root["favoriteCreators"] = creators;

    auto favorites = matjson::Value::array();
    for (int id : m_favoriteLevels) favorites.push(id);
    root["favoriteLevels"] = favorites;

    auto creatorUsers = matjson::Value::object();
    for (auto const& [accID, userID] : m_creatorAccountToUserID) {
        if (accID > 0 && userID > 0) creatorUsers[std::to_string(accID)] = userID;
    }
    root["creatorUserIDs"] = creatorUsers;

    auto pinned = matjson::Value::object();
    for (auto const& [tag, vote] : m_pinnedTags) pinned[tag] = vote;
    root["pinnedTags"] = pinned;

    root["seeded"] = m_seeded;
    if (m_seeded) {
        auto seed = matjson::Value::object();
        seed["difficulty"] = m_seedDifficulty;
        seed["platformerRatio"] = m_seedPlatformerRatio;
        seed["length"] = m_seedLength;
        seed["starRated"] = m_seedStarRated;
        seed["featured"] = m_seedFeatured;
        seed["epic"] = m_seedEpic;
        seed["demonDifficulty"] = m_seedDemonDifficulty;
        seed["minRatingTier"] = m_seedMinRatingTier;
        seed["updatedAt"] = m_seedUpdatedAt;
        root["seed"] = seed;
    }

    auto path = profilePath();
    if (!paimon::file::writeAtomically(path, root.dump())) {
        log::warn("[ForYou] Could not replace the taste profile");
        return;
    }

    m_dirty = false;
}

} // namespace paimon::foryou
