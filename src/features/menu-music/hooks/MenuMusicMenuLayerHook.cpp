// menulayer hook for the vinyl button, now-playing toast, and auto-next.
// kept separate from menu-loop override so the features can be disabled independently.

#include <Geode/modify/MenuLayer.hpp>
#include <memory>
#include <Geode/modify/MusicDownloadManager.hpp>
#include <Geode/ui/NodeEvent.hpp>
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../framework/HookConventions.hpp"
#include <Geode/utils/cocos.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>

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
        if (coordinator.isGameplayActive() || coordinator.isProfileOpen() ||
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
// enumerating files from the native songStateChanged callback.
class $modify(PaimonMusicDownloadState, MusicDownloadManager) {
    $override
    void songStateChanged() {
        MusicDownloadManager::songStateChanged();
        if (paimon::isRuntimeShuttingDown()) return;
        MenuMusicLibrary::get().invalidateDownloadedSongs();
        Loader::get()->queueInMainThread([] {
            if (paimon::isRuntimeShuttingDown()) return;
            MenuMusicLibrary::get().syncDownloadedSongsAsync();
        });
    }

    $override
    bool isSongDownloaded(int id) {
        if (auto cached = MenuMusicLibrary::get().cachedDownloadedPresence(id)) {
            return *cached;
        }
        return MusicDownloadManager::isSongDownloaded(id);
    }
};
