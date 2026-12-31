// menulayer hook for the vinyl button, now-playing toast, and auto-next.
// kept separate from menu-loop override so the features can be disabled independently.

#include <Geode/modify/MenuLayer.hpp>
#include <algorithm>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>
#include <Geode/modify/CustomSongWidget.hpp>
#include <Geode/modify/MusicDownloadManager.hpp>
#include <Geode/binding/SongInfoObject.hpp>
#include <Geode/ui/NodeEvent.hpp>
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../framework/HookConventions.hpp"
#include <Geode/utils/cocos.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>

#include "../ui/MenuMusicPopup.hpp"
#include "../ui/components/NowPlayingToast.hpp"
#include "../services/MenuMusicLibrary.hpp"
#include "../services/MenuMusicEffects.hpp"
#include "../services/MenuMusicPlayer.hpp"
#include "../services/MenuMusicCoverLog.hpp"
#include "../services/SpotifyService.hpp"
#include "../../../utils/AudioInterop.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../audio/services/AudioContextCoordinator.hpp"

using namespace geode::prelude;
using namespace paimon::menumusic;

namespace {
    std::string s_lastToastTrackId;
    bool s_restoredSessionPlayback = false;

    // Guard against mutual recursion between CustomSongWidget::downloadSongFinished
    // and downloadAssetFinished (e.g. with treehousefalcon.auto-download-sounds).
    thread_local std::vector<std::pair<CustomSongWidget*, int>> s_activeSongFinish;
    thread_local std::vector<std::tuple<CustomSongWidget*, int, int>> s_activeAssetFinish;

    struct SongFinishGuard {
        std::vector<std::pair<CustomSongWidget*, int>>& stack;
        ~SongFinishGuard() { stack.pop_back(); }
    };

    struct AssetFinishGuard {
        std::vector<std::tuple<CustomSongWidget*, int, int>>& stack;
        ~AssetFinishGuard() { stack.pop_back(); }
    };

    void scheduleDownloadedSync() {
        if (paimon::isRuntimeShuttingDown()) return;
        Loader::get()->queueInMainThread([] {
            if (paimon::isRuntimeShuttingDown()) return;
            MenuMusicLibrary::get().syncDownloadedSongsAsync();
        });
    }
}

class $modify(PaimonMenuMusicMenuLayer, MenuLayer) {
    static void onModify(auto& self) {
// run after node ids so right-side-menu exists.
        paimon::hooks::afterNodeIdsOrLate(self, "MenuLayer::init");
    }

    $override
    bool init() {
        if (!MenuLayer::init()) return false;

        if (!paimon::modules::isEnabled("paimbnails.menumusic.menu")) return true;

        // playback used to stat every downloaded song and open the file
        // before this init could return, which holds the loading screen.
        this->scheduleOnce(schedule_selector(PaimonMenuMusicMenuLayer::startSavedPlayback), 0.05f);

        auto* rightMenu = typeinfo_cast<CCMenu*>(this->getChildByID("right-side-menu"));
        if (rightMenu) {
// avoid duplicate injection.
            if (!rightMenu->getChildByID("menu-music-btn"_spr)) {
                // gd cube with headphones on a violet base; same size as the vanilla music button.
                CCSprite* spr = paimon::SpriteHelper::safeCreate("paim_menuMusic_button.png"_spr);
                if (!spr) spr = CCSprite::createWithSpriteFrameName("GJ_musicOnBtn_001.png");
                if (!spr) spr = CCSprite::createWithSpriteFrameName("GJ_optionsBtn_001.png");
                if (spr) {
                    spr->setScale(0.72f);
                    auto btn = CCMenuItemSpriteExtra::create(
                        spr, this,
                        menu_selector(PaimonMenuMusicMenuLayer::onOpenMenuMusicPopup));
                    if (btn) {
                        btn->setID("menu-music-btn"_spr);
                        rightMenu->addChild(btn);
                        rightMenu->updateLayout();
                    }
                }
            }
        }

        this->schedule(schedule_selector(PaimonMenuMusicMenuLayer::tickAutoNext), 1.0f);
        this->addOnExitCallback([this] {
            this->handleExit();
            return true;
        });

        return true;
    }

    void handleExit() {
        this->unschedule(schedule_selector(PaimonMenuMusicMenuLayer::startSavedPlayback));
        this->unschedule(schedule_selector(PaimonMenuMusicMenuLayer::tickAutoNext));
        this->unschedule(schedule_selector(PaimonMenuMusicMenuLayer::showToastNextFrame));
    }

    void startSavedPlayback(float) {
        AudioContextCoordinator::get().notifyMenuEntered();
        auto& lib = MenuMusicLibrary::get();
        lib.load();
        auto& player = MenuMusicPlayer::get();
        if (!s_restoredSessionPlayback) {
            s_restoredSessionPlayback = true;
            const bool remember = Mod::get()->getSettingValue<bool>(
                "menuLoopSaveSongOnGameClose");
            const bool autoplay = Mod::get()->getSavedValue<bool>(
                "menuMusicAutoplayOnBoot", false);
            if (lib.mode() != paimon::menumusic::PlaybackMode::Disabled
                && (remember || autoplay)) {
                bool played = remember && !lib.lastTrackId().empty()
                    && player.playSpecific(lib.lastTrackId(), /*userInitiated=*/false);
                // the catalog refresh stats each file off the main thread.
                lib.syncDownloadedSongsAsync();
                if (!played) {
                    if (!lib.isSyncingDownloadedSongs()) {
                        player.playNext();
                    } else {
                        Ref<MenuLayer> self = this;
                        auto token = std::make_shared<std::size_t>(0);
                        *token = lib.addListener([token, self]() {
                            auto& library = MenuMusicLibrary::get();
                            if (library.isSyncingDownloadedSongs()) return;
                            library.removeListener(*token);
                            auto& playback = MenuMusicPlayer::get();
                            if (playback.currentTrack()) return;
                            auto& coordinator = AudioContextCoordinator::get();
                            if (coordinator.isGameplayActive() || coordinator.isEditorActive()
                                || PlayLayer::get() || LevelEditorLayer::get()) {
                                return;
                            }
                            if (!playback.playNext()) return;
                            if (auto* menu = self.data(); menu && menu->getParent()) {
                                NowPlayingToast::showForCurrent(menu);
                            }
                        });
                    }
                }
            }
        }
        MenuMusicEffects::get().update();
        SpotifyService::get().onEnterMenu();

        auto* current = player.currentTrack();
        if (current && current->id != s_lastToastTrackId) {
            s_lastToastTrackId = current->id;
            this->scheduleOnce(
                schedule_selector(PaimonMenuMusicMenuLayer::showToastNextFrame), 0.f);
        }
    }

    void onOpenMenuMusicPopup(CCObject*) {
        paimon::menumusic::coverlog::info("[MenuMusicCover] opening popup from menu button");
        if (auto popup = MenuMusicPopup::create()) {
            popup->show();
        } else {
            paimon::menumusic::coverlog::warn("[MenuMusicCover] MenuMusicPopup::create() failed");
        }
    }

    void showToastNextFrame(float) {
        NowPlayingToast::showForCurrent(this);
    }

// check once per second and advance in the final two seconds or after end.
    void tickAutoNext(float) {
        auto& player = MenuMusicPlayer::get();
        auto& lib = MenuMusicLibrary::get();

        if (!player.isManagingPlayback() ||
            lib.mode() == paimon::menumusic::PlaybackMode::Disabled ||
            player.isPaused() ||
            !Mod::get()->getSettingValue<bool>("menuLoopConstantShuffle")) {
            return;
        }

        auto& coordinator = AudioContextCoordinator::get();
        if (coordinator.isGameplayActive() || coordinator.isEditorActive() ||
            coordinator.isProfileOpen() ||
            LevelEditorLayer::get() != nullptr ||
            paimon::isProfileMusicInteropActive() ||
            paimon::isDynamicSongInteropActive() ||
            paimon::isVideoAudioInteropActive()) {
            return;
        }

        if (player.state().currentTrackId.empty()) return;

        auto* fmod = FMODAudioEngine::sharedEngine();
        if (!fmod || !fmod->m_backgroundMusicChannel) return;

        int numCh = 0;
        fmod->m_backgroundMusicChannel->getNumChannels(&numCh);
        if (numCh <= 0) return;

        FMOD::Channel* ch = nullptr;
        if (fmod->m_backgroundMusicChannel->getChannel(0, &ch) != FMOD_OK || !ch) return;

        bool isPaused = false;
        if (ch->getPaused(&isPaused) == FMOD_OK && isPaused) return;

        bool isPlaying = false;
        ch->isPlaying(&isPlaying);
        if (!isPlaying) {
            if (player.playNext()) {
                NowPlayingToast::showForCurrent(this);
            }
            return;
        }

        unsigned int pos = 0, len = 0;
        FMOD::Sound* sound = nullptr;
        if (ch->getPosition(&pos, FMOD_TIMEUNIT_MS) != FMOD_OK) return;
        if (ch->getCurrentSound(&sound) != FMOD_OK || !sound) return;
        if (sound->getLength(&len, FMOD_TIMEUNIT_MS) != FMOD_OK) return;

        if (len > 0 && pos > 0 && (len - pos) <= 2000) {
            if (player.playNext()) {
                NowPlayingToast::showForCurrent(this);
            }
        }
    }
};

// A finished download can keep the same metadata count. Invalidate without
// enumerating files before native callbacks read cached presence.
class $modify(PaimonMusicDownloadState, MusicDownloadManager) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("MusicDownloadManager::songStateChanged", Priority::Early);
        (void)self.setHookPriorityPre("MusicDownloadManager::onDownloadSongCompleted", Priority::Early);
        (void)self.setHookPriorityPre("MusicDownloadManager::downloadSong", Priority::Early);
        (void)self.setHookPriorityPre("MusicDownloadManager::downloadCustomSong", Priority::Early);
        (void)self.setHookPriorityPre("MusicDownloadManager::clearUnusedSongs", Priority::Early);
        (void)self.setHookPriorityPre("MusicDownloadManager::isSongDownloaded", Priority::Late);
    }

    $override
    void songStateChanged() {
        if (!paimon::isRuntimeShuttingDown()) {
            MenuMusicLibrary::get().invalidateDownloadedSongs();
        }
        MusicDownloadManager::songStateChanged();
        scheduleDownloadedSync();
    }

    $override
    void onDownloadSongCompleted(
        cocos2d::extension::CCHttpClient* client,
        cocos2d::extension::CCHttpResponse* response
    ) {
        if (!paimon::isRuntimeShuttingDown()) {
            MenuMusicLibrary::get().invalidateDownloadedSongs();
        }
        MusicDownloadManager::onDownloadSongCompleted(client, response);
        scheduleDownloadedSync();
    }

    $override
    void downloadSong(int id) {
        if (!paimon::isRuntimeShuttingDown()) {
            MenuMusicLibrary::get().forgetDownloadedPresence(id);
        }
        MusicDownloadManager::downloadSong(id);
    }

    $override
    void downloadCustomSong(int id) {
        if (!paimon::isRuntimeShuttingDown()) {
            MenuMusicLibrary::get().forgetDownloadedPresence(id);
        }
        MusicDownloadManager::downloadCustomSong(id);
    }

    $override
    void clearUnusedSongs() {
        if (!paimon::isRuntimeShuttingDown()) {
            MenuMusicLibrary::get().invalidateDownloadedSongs();
        }
        MusicDownloadManager::clearUnusedSongs();
        scheduleDownloadedSync();
    }

    $override
    bool isSongDownloaded(int id) {
        if (auto cached = MenuMusicLibrary::get().cachedDownloadedPresence(id)) {
            return *cached;
        }
        return MusicDownloadManager::isSongDownloaded(id);
    }
};

class $modify(PaimonMenuMusicSongWidget, CustomSongWidget) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("CustomSongWidget::downloadSongFinished", Priority::Early);
        (void)self.setHookPriorityPre("CustomSongWidget::downloadAssetFinished", Priority::Early);
        (void)self.setHookPriorityPre("CustomSongWidget::deleteSong", Priority::Early);
    }

    $override
    void downloadSongFinished(int id) {
        auto* widget = static_cast<CustomSongWidget*>(this);
        auto const key = std::make_pair(widget, id);
        if (s_activeSongFinish.size() >= 8 ||
            std::find(s_activeSongFinish.begin(), s_activeSongFinish.end(), key) != s_activeSongFinish.end()) {
            return;
        }
        s_activeSongFinish.push_back(key);
        SongFinishGuard guard{s_activeSongFinish};

        if (!paimon::isRuntimeShuttingDown()) {
            auto& lib = MenuMusicLibrary::get();
            lib.forgetDownloadedPresence(id);
            lib.invalidateDownloadedSongs();
        }
        CustomSongWidget::downloadSongFinished(id);
        scheduleDownloadedSync();
    }

    $override
    void downloadAssetFinished(int id, GJAssetType type) {
        auto* widget = static_cast<CustomSongWidget*>(this);
        auto const key = std::make_tuple(widget, id, static_cast<int>(type));
        if (s_activeAssetFinish.size() >= 8 ||
            std::find(s_activeAssetFinish.begin(), s_activeAssetFinish.end(), key) != s_activeAssetFinish.end()) {
            return;
        }
        s_activeAssetFinish.push_back(key);
        AssetFinishGuard guard{s_activeAssetFinish};

        bool const isSong = (type == GJAssetType::Song);
        if (isSong && !paimon::isRuntimeShuttingDown()) {
            auto& lib = MenuMusicLibrary::get();
            lib.forgetDownloadedPresence(id);
            lib.invalidateDownloadedSongs();
        }
        CustomSongWidget::downloadAssetFinished(id, type);
        if (isSong) {
            scheduleDownloadedSync();
        }
    }

    $override
    void deleteSong() {
        if (!paimon::isRuntimeShuttingDown()) {
            int const songID = m_customSongID > 0
                ? m_customSongID
                : (m_songInfoObject ? m_songInfoObject->m_songID : 0);
            auto& lib = MenuMusicLibrary::get();
            lib.forgetDownloadedPresence(songID);
            lib.invalidateDownloadedSongs();
        }
        CustomSongWidget::deleteSong();
        scheduleDownloadedSync();
    }
};
