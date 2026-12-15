#include "../utils/FilesystemPath.hpp"
#include "../features/custom-hover/CustomHover.hpp"
#include "FactoryResetActions.hpp"
#include <Geode/utils/string.hpp>
#include "Settings.hpp"
#include "SettingsMigration.hpp"
#include "../features/backgrounds/services/LayerBackgroundManager.hpp"
#include "../features/beat-shaders/services/BeatShaderManager.hpp"
#include "../features/dynamic-songs/services/DynamicSongConfig.hpp"
#include "../features/dynamic-songs/services/DynamicSongSubmerge.hpp"
#include "../features/dynamic-volume/services/DynamicVolumeManager.hpp"
#include "../features/menu-music/services/MenuMusicEffects.hpp"
#include "../features/colorful-icons/services/IconConfigStore.hpp"
#include "../features/custom-slider/services/CustomSliderManager.hpp"
#include "../features/emotes/services/EmoteCache.hpp"
#include "../features/emotes/services/EmoteService.hpp"
#include "../features/level-thumbs/services/LevelThumbsClient.hpp"
#include "../features/main-menu-layout/services/MainMenuLayoutManager.hpp"
#include "../features/profile-music/services/ProfileMusicManager.hpp"
#include "../features/profiles/services/ProfileThumbs.hpp"
#include "../features/progressbar/services/ProgressBarManager.hpp"
#include "../features/quick-hub/services/QuickHubManager.hpp"
#include "../features/thumbnails/services/ThumbnailLoader.hpp"
#include "../features/transitions/services/TransitionManager.hpp"
#include "../features/transitions/services/DynamicTransitionManager.hpp"
#include "../features/discord-presence/services/DiscordPresenceManager.hpp"
#include "../utils/AnimatedGIFSprite.hpp"
#include "../utils/HttpClient.hpp"
#include "../utils/Localization.hpp"
#include "../utils/PaimonNotification.hpp"

#include <Geode/Geode.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/ui/PopupManager.hpp>

#include <filesystem>
#include <array>
#include <ctime>

extern void clearProfileImgCache();

using namespace geode::prelude;

namespace {
bool shouldPreserveSaveEntry(std::string const& name) {
    auto lower = geode::utils::string::toLower(name);
    return lower == "yt-dlp" || lower == "ffmpeg"
        || lower.starts_with("factory-reset-backup-");
}

void backupUserContent(std::filesystem::path const& saveDir) {
    static constexpr std::array<char const*, 4> kUserDirs = {
        "icon-maker", "texture-studio", "menu-music", "capture"
    };
    std::error_code ec;
    auto backup = saveDir / ("factory-reset-backup-" + std::to_string(std::time(nullptr)));
    bool any = false;
    for (auto name : kUserDirs) {
        auto source = saveDir / name;
        if (!std::filesystem::exists(source, ec) || ec) {
            ec.clear();
            continue;
        }
        if (!any) {
            std::filesystem::create_directories(backup, ec);
            if (ec) {
                log::warn("[FactoryReset] Cannot create backup directory: {}", ec.message());
                return;
            }
            any = true;
        }
        std::filesystem::rename(source, backup / name, ec);
        if (ec) {
            log::warn("[FactoryReset] Cannot move {} to backup: {}", name, ec.message());
            ec.clear();
        }
    }
    if (any) {
        log::info("[FactoryReset] User content backed up to {}",
            paimon::paths::toUtf8(backup));
    }
}

void wipeDirectoryContents(std::filesystem::path const& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || ec) return;

    for (std::filesystem::directory_iterator paimonDirIt(dir, ec), paimonDirEnd; paimonDirIt != paimonDirEnd; paimonDirIt.increment(ec)) {
        auto const& entry = *paimonDirIt;
        if (ec) break;
        auto name = paimon::paths::toUtf8(entry.path().filename());
        if (shouldPreserveSaveEntry(name)) continue;
        std::filesystem::remove_all(entry.path(), ec);
        ec.clear();
    }
}

void clearRuntimeCaches() {
    ThumbnailLoader::get().clearPendingQueue();
    ThumbnailLoader::get().clearCache();
    ThumbnailLoader::get().clearDiskCache();

    ProfileThumbs::get().clearPendingDownloads();
    ProfileThumbs::get().clearNoProfileCache();
    ProfileThumbs::get().clearAllCache();

    ProfileMusicManager::get().stopProfileMusic();
    ProfileMusicManager::get().stopPreview();
    ProfileMusicManager::get().clearCache();

    AnimatedGIFSprite::clearCacheForReload();
    clearProfileImgCache();
    HttpClient::get().cleanTasks();

    paimon::emotes::EmoteCache::get().clearAll();
    paimon::emotes::EmoteService::get().clearCatalog();

    paimon::levelthumbs::LevelThumbsClient::get().clearCache();
    paimon::levelthumbs::LevelThumbsClient::get().clearDiskCache();
}

void resetModJsonSettings() {
    auto* mod = Mod::get();
    if (!mod->hasSettings()) return;

    for (auto const& key : mod->getSettingKeys()) {
        if (auto setting = mod->getSetting(key)) {
            setting->reset();
        }
    }
}

void resetLayerBackgrounds() {
    auto& bgMgr = LayerBackgroundManager::get();
    LayerBgConfig defaultCfg;
    LayerMusicConfig defaultMusic;

    for (auto const& [key, _] : LayerBackgroundManager::LAYER_OPTIONS) {
        bgMgr.saveConfig(key, defaultCfg);
        bgMgr.saveMusicConfig(key, defaultMusic);
    }
    bgMgr.saveGlobalMusicConfig(defaultMusic);

    auto* mod = Mod::get();
    mod->setSavedValue("layerbg-migrated-v2", true);
    mod->setSavedValue("layerbg-assets-migrated-v1", true);
    mod->setSavedValue("layermusic-migrated-global", true);
    mod->setSavedValue<float>("layerbg-shader-intensity", 0.5f);
    mod->setSavedValue("bg-adaptive-colors", true);
    mod->setSavedValue("menu-immersive-mode", false);
    mod->setSavedValue("bg-dark-mode", false);
    mod->setSavedValue("bg-dark-intensity", 0.5f);
    mod->setSavedValue<std::string>("profile-bg-type", "none");
    mod->setSavedValue<std::string>("profile-bg-path", "");

    mod->setSavedValue("video-fps-limit", 30);
    mod->setSavedValue("video-quality", 0);
    mod->setSavedValue("video-audio-enabled", false);
    mod->setSavedValue<std::string>("video-blur-type", "none");
    mod->setSavedValue("video-blur-intensity", 0.5f);
    mod->setSavedValue("video-rotation", 0);
    mod->setSavedValue("video-adaptive-fps", true);
    mod->setSavedValue("video-min-fps", 12);
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    mod->setSavedValue("video-max-chunk-memory-mb", 256);
    mod->setSavedValue("video-max-concurrent", 2);
#else
    mod->setSavedValue("video-max-chunk-memory-mb", 512);
    mod->setSavedValue("video-max-concurrent", 4);
#endif
    // drop decoder snapshots so next open uses factory defaults.
    paimon::settings::internal::invalidateSettingsCache();

    mod->setSavedValue("thumbnail-disk-cache", matjson::Value::object());
}

void resetBeatShaders() {
    auto& beatMgr = paimon::beat_shaders::BeatShaderManager::get();
    paimon::beat_shaders::BeatShaderConfig cfg;
    beatMgr.saveConfig(cfg);
    for (auto const& [layer, _] : beatMgr.availableLayers()) {
        beatMgr.setLayerEnabled(layer, true);
    }
}

void resetDynamicVolume() {
    auto& mgr = paimon::dynvol::DynamicVolumeManager::get();
    mgr.saveConfig(paimon::dynvol::DynamicVolumeConfig{});
    mgr.setSafeDropEnabled(true);
    mgr.resetRuntimeState();
}

void resetMenuMusicEffects() {
    paimon::menumusic::MenuMusicEffects::get().saveConfig(
        paimon::menumusic::MusicEffectsConfig{});
}

void resetDynamicSong() {
    paimon::dynsong::saveConfig(paimon::dynsong::DynamicSongConfig{});
    paimon::dynsong::SubmergeEffect::get().release();
}

void resetFeatureManagers() {
    paimon::menu_layout::MainMenuLayoutManager::get().load();
    paimon::menu_layout::MainMenuLayoutManager::get().resetAll();

    paimon::slider::CustomSliderManager::get().loadConfig();
    paimon::slider::CustomSliderManager::get().resetToDefaults();
    paimon::hover::reset();

    paimon::icons::IconConfigStore::get().resetToDefaults();

    ProgressBarManager::get().resetToDefaults();

    paimon::quickhub::QuickHubManager::get().resetToDefault();
    paimon::quickhub::QuickHubManager::get().setHoldCtrlEnabled(true);
    paimon::quickhub::QuickHubManager::setHoldSeconds(
        paimon::quickhub::QuickHubManager::kHoldSecondsDefault);
    paimon::keybinds::saveExtendedKeybind("quick-hub-hold-button", {});

    auto& tm = TransitionManager::get();
    tm.setGlobalConfig(TransitionConfig{});
    tm.clearLevelEntryConfig();
    tm.setEnabled(true);
    tm.saveConfig();
    paimon::transitions::dynamic::resetConfig();
}

void refreshMenuIfVisible() {
    TransitionManager::get().replaceScene(MenuLayer::scene(false));
}
} // namespace

namespace paimon::factory_reset {

void execute() {
    log::info("[FactoryReset] Starting full settings reset");

    clearRuntimeCaches();

    auto* mod = Mod::get();
    auto saveDir = paimon::paths::toStdPath(mod->getSaveDir());
    auto configDir = paimon::paths::toStdPath(mod->getConfigDir());

    std::error_code ec;
    backupUserContent(saveDir);
    wipeDirectoryContents(saveDir);
    wipeDirectoryContents(configDir);

    (void)mod->loadData();

    resetModJsonSettings();
    paimon::settings::forceResetSavedValuesToDefaults();
    resetLayerBackgrounds();
    resetBeatShaders();
    resetDynamicVolume();
    resetMenuMusicEffects();
    resetDynamicSong();
    resetFeatureManagers();

    Localization::get().setLanguage(
        Localization::languageFromId(mod->getSettingValue<std::string>("language")),
        false
    );

    if (auto result = mod->saveData(); result.isErr()) {
        log::warn("[FactoryReset] saveData failed: {}", result.unwrapErr());
    }

    refreshMenuIfVisible();

    paimon::discord::DiscordPresenceManager::get().refreshSoon();

    log::info("[FactoryReset] Completed");
    PaimonNotify::show(
        paimon::loc::tx(
            "Ajustes reiniciados. El menu se ha recargado con valores por defecto.",
            "Settings reset. The menu has been reloaded with default values."
        ),
        NotificationIcon::Success
    );
}

void requestWithConfirmation() {
    auto popup = PopupManager::get().quickPopup(
        paimon::loc::tx("Reiniciar ajustes", "Reset settings"),
        paimon::loc::tx(
            "Esto <cr>borrara TODA la configuracion</c> del mod:\n"
            "fondos, layout del menu, shaders, sliders,\n"
            "Discord, miniaturas guardadas y mas.\n\n"
            "<cy>No se puede deshacer.</c>\n"
            "Usalo para comprobar si un bug viene de ajustes guardados.",
            "This will <cr>erase ALL mod settings</c>:\n"
            "backgrounds, menu layout, shaders, sliders,\n"
            "Discord, saved thumbnails and more.\n\n"
            "<cy>This cannot be undone.</c>\n"
            "Use it to check if a bug comes from saved settings."
        ),
        paimon::loc::tx("Cancelar", "Cancel"),
        paimon::loc::tx("Reiniciar todo", "Reset all"),
        [](FLAlertLayer*, bool confirmed) {
            if (!confirmed) return;
            execute();
        }
    );
    popup.blockClosingFor(0.6f);
    popup.showInstant();
}

} // namespace paimon::factory_reset
