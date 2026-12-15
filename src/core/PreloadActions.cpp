#include "PreloadActions.hpp"

#include <Geode/Geode.hpp>
#include <fmt/format.h>

#include "MainLevels.hpp"
#include "MainLevelPrefetch.hpp"
#include "PreloadProgress.hpp"
#include "RuntimeLifecycle.hpp"
#include "../features/thumbnails/services/ThumbnailLoader.hpp"
#include "../features/backgrounds/services/LayerBackgroundManager.hpp"
#if defined(GEODE_IS_DESKTOP)
#include "../features/cursor/services/CursorManager.hpp"
#endif
#include "../features/pet/services/PetManager.hpp"
#include "../features/profiles/services/ProfilePicCustomizer.hpp"
#include "../features/profiles/services/ProfilePicRenderer.hpp"
#include "../features/global-icon/services/GlobalIconStorage.hpp"
#include "../features/badges/services/RoleService.hpp"
#include "../features/achievements/services/AchievementService.hpp"
#include "../utils/HttpClient.hpp"
#include "../utils/MainThreadDelay.hpp"
#include "../utils/ThreadTracker.hpp"

#include <functional>

using namespace geode::prelude;

namespace {

// both callers run after $on_game(loaded) sets g_gameloaded; no re-arm needed.
void scheduleAfterGameLoaded(float delay, std::function<void()> fn) {
    if (paimon::isRuntimeShuttingDown()) return;
    paimon::scheduleMainThreadDelay(delay, [fn]() {
        if (paimon::isRuntimeShuttingDown()) return;
        fn();
    });
}

void schedulePrefetchMainLevels() {
    using namespace paimon::preload;

    // all startup entry points share this claim, including late mod loading.
    if (!paimon::tryClaimMainLevelsPrefetch()) return;

    std::vector<int> mainLevels;
    mainLevels.reserve(paimon::kMainLevelMaxID - paimon::kMainLevelMinID + 1);
    for (int i = paimon::kMainLevelMinID; i <= paimon::kMainLevelMaxID; i++) {
        mainLevels.push_back(i);
    }

    g_thumbsTotal.store(static_cast<int>(mainLevels.size()), std::memory_order_release);
    g_thumbsLoaded.store(0, std::memory_order_release);

    paimon::preload::fetchMainLevelManifestWithCache(mainLevels, "Preload", [] {
        auto& loader = ThumbnailLoader::get();
        paimon::preload::staggerMainLevelThumbnailLoads([&loader](int levelID) {
            loader.requestLoad(
                levelID,
                fmt::format("{}.png", levelID),
                [](cocos2d::CCTexture2D*, bool /*success*/) {
                    paimon::preload::g_thumbsLoaded.fetch_add(1, std::memory_order_acq_rel);
                },
                ThumbnailLoader::PriorityBootstrap
            );
        }, 4, 0.06f);

        log::info(
            "[Paimbnails Preload] Stagger-queued {} main level thumbnails",
            paimon::kMainLevelMaxID - paimon::kMainLevelMinID + 1
        );
    });
}

} // namespace

namespace paimon::preload {

void preloadMenuAssets() {
    if (paimon::isRuntimeShuttingDown()) return;
    LayerBackgroundManager::get().preloadConfiguredStaticBackgrounds();
    paimon::profile_pic::preloadProfilePhoto(ProfilePicCustomizer::get().getConfig());
    PetManager::get().preloadForMenu();
#if defined(GEODE_IS_DESKTOP)
    CursorManager::get().preloadForMenu();
#endif
    // hidden Paimon and the guide share this cached texture.
    (void)cocos2d::CCSprite::create("paim_Paimon.png"_spr);
}

void startFullPreload() {
    // geode is still loading: publish the total now for the menu label, nothing else.
    g_thumbsTotal.store(paimon::kMainLevelMaxID - paimon::kMainLevelMinID + 1,
        std::memory_order_release);
    scheduleAfterGameLoaded(0.15f, []() {
        if (paimon::isRuntimeShuttingDown()) return;
        LayerBackgroundManager::get().preloadConfiguredStaticBackgrounds();
    });
    scheduleAfterGameLoaded(1.0f, []() {
        if (paimon::isRuntimeShuttingDown()) return;
        schedulePrefetchMainLevels();
    });
    // badges in profiles and comments read this list instead of asking per account.
    scheduleAfterGameLoaded(1.5f, []() {
        if (paimon::isRuntimeShuttingDown()) return;
        paimon::roles::RoleService::get().preloadDirectory();
    });
    scheduleAfterGameLoaded(2.0f, []() {
        if (paimon::isRuntimeShuttingDown()) return;
        paimon::achievements::AchievementService::get().preloadCatalog();
    });
    // global icons pile a dir per profile: prune oldest off-thread after startup.
    scheduleAfterGameLoaded(20.0f, []() {
        if (paimon::isRuntimeShuttingDown()) return;
        paimon::ThreadTracker::get().spawn([]() {
            geode::utils::thread::setName("PaimonGlobalIconPrune");
            if (paimon::isRuntimeShuttingDown()) return;
            paimon::globalicon::GlobalIconStorage::get().pruneCache();
        });
    });
}

} // namespace paimon::preload
