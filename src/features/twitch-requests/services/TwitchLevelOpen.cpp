#include "../../../framework/compat/NativeUI.hpp"
#include "TwitchLevelOpen.hpp"

#include "TwitchLevelBriefCache.hpp"
#include "../TwitchRequestManager.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../transitions/services/TransitionManager.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>

#include <optional>

using namespace geode::prelude;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

bool g_opening = false;
uint64_t g_openGeneration = 0;
int64_t g_currentEntryID = 0;

void pushLevelInfo(GJGameLevel* level, bool replaceScene, int64_t entryID) {
    // the saved level carries the player's progress; the searched one does not.
    if (auto* glm = GameLevelManager::get()) {
        if (auto* saved = glm->getSavedLevel(level->m_levelID)) level = saved;
    }

    auto const previousEntryID = g_currentEntryID;
    if (replaceScene) {
        auto* running = CCDirector::get()->getRunningScene();
        if (!running || !running->getChildByType<LevelInfoLayer>(0)) {
            g_currentEntryID = previousEntryID;
            return;
        }
    }

    g_currentEntryID = entryID;
    auto* layer = paimon::compat::createLevelInfoLayer(level, false);
    if (!layer) {
        g_currentEntryID = previousEntryID;
        PaimonNotify::show(tx("No se pudo abrir el nivel", "Could not open the level"), NotificationIcon::Error);
        return;
    }
    if (entryID > 0) {
        auto& manager = TwitchRequestManager::get();
        if (auto index = manager.indexForEntry(entryID)) {
            manager.markPlayed(*index, level->m_normalPercent.value());
        }
    }
    auto* scene = CCScene::create();
    scene->addChild(layer);

    if (replaceScene) {
        TransitionManager::get().replaceScene(scene);
    } else {
        TransitionManager::get().pushScene(scene);
    }
}

void beginOpen(int levelID, bool replaceScene, int64_t entryID) {
    if (levelID <= 0) return;
    // Supersede any stuck or older lookup cleanly when user selects a new level.
    auto const generation = ++g_openGeneration;
    g_opening = false;

    if (auto* level = TwitchLevelBriefCache::get().peekLevel(levelID)) {
        pushLevelInfo(level, replaceScene, entryID);
        return;
    }
    if (auto* glm = GameLevelManager::get()) {
        if (auto* saved = glm->getSavedLevel(levelID); saved && !saved->m_levelName.empty()) {
            pushLevelInfo(saved, replaceScene, entryID);
            return;
        }
    }

    g_opening = true;
    PaimonNotify::show(tx("Buscando el nivel...", "Searching for level..."), NotificationIcon::Loading);
    TwitchLevelBriefCache::get().fetch(levelID, [replaceScene, entryID, generation](GJGameLevel* level) {
        if (generation != g_openGeneration) return;
        g_opening = false;
        if (paimon::isRuntimeShuttingDown()) return;
        if (!level) {
            PaimonNotify::show(tx("Ese nivel ya no existe", "That level no longer exists"), NotificationIcon::Error);
            return;
        }
        pushLevelInfo(level, replaceScene, entryID);
    });

    // Advance the cache clock and invalidate this generation on timeout so a late lookup
    // can never hijack whichever scene the player navigated to afterwards.
    paimon::scheduleMainThreadDelay(13.f, [generation] {
        if (generation != g_openGeneration) return;
        if (paimon::isRuntimeShuttingDown()) return;
        TwitchLevelBriefCache::get().tick();
        if (g_opening) {
            ++g_openGeneration;
            g_opening = false;
            PaimonNotify::show(tx("No se pudo abrir el nivel a tiempo", "Could not open the level in time"), NotificationIcon::Warning);
        }
    });
}

} // namespace

void openRequestedLevel(int levelID, bool replaceScene) {
    beginOpen(levelID, replaceScene, 0);
}

void playRequestAt(size_t index, bool replaceScene) {
    auto& manager = TwitchRequestManager::get();
    auto requests = manager.requests();
    if (index >= requests.size()) return;

    beginOpen(requests[index].levelID, replaceScene, requests[index].entryID);
}

std::optional<size_t> indexOfRequest(int levelID) {
    auto& manager = TwitchRequestManager::get();
    auto const requests = manager.requests();
    // the exact entry wins wherever it sits; otherwise the first match in the
    // selected queue.
    std::optional<size_t> fallback;
    for (size_t index = 0; index < requests.size(); ++index) {
        if (requests[index].levelID != levelID) continue;
        if (requests[index].entryID == g_currentEntryID) return index;
        if (!fallback && manager.inSelectedQueue(requests[index])) fallback = index;
    }
    return fallback;
}

std::optional<size_t> adjacentRequestIndex(int levelID, bool forward) {
    auto current = indexOfRequest(levelID);
    if (!current) return std::nullopt;
    auto& manager = TwitchRequestManager::get();
    auto const requests = manager.requests();
    auto index = static_cast<std::ptrdiff_t>(*current);
    for (index += forward ? 1 : -1; index >= 0 && index < static_cast<std::ptrdiff_t>(requests.size());
        index += forward ? 1 : -1) {
        auto const& request = requests[static_cast<size_t>(index)];
        if (!manager.inSelectedQueue(request)) continue;
        auto passes = requestPasses(request.levelID, !request.videoUrl.empty());
        if (passes && !*passes) continue;
        return static_cast<size_t>(index);
    }
    return std::nullopt;
}

} // namespace paimon::twitch
