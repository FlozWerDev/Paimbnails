#include "../../../utils/FilesystemPath.hpp"
#include "MenuMusicPlayer.hpp"
#include "../../../utils/LocalAssetStore.hpp"
#include "MenuMusicEffects.hpp"
#include "MenuMusicLibrary.hpp"
#include "SpotifyService.hpp"

#include "../../backgrounds/services/LayerBackgroundManager.hpp"
#include "../../menu-loop/services/MenuLoopManager.hpp"
#include "../../../utils/AudioInterop.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/MusicChannel.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/loader/Loader.hpp>
#include <algorithm>
#include <filesystem>
#include <random>

using namespace geode::prelude;

namespace paimon::menumusic {

MenuMusicPlayer& MenuMusicPlayer::get() {
    static MenuMusicPlayer instance;
    return instance;
}

std::vector<std::string> MenuMusicPlayer::candidateTrackIds() const {
    auto& lib = MenuMusicLibrary::get();
    std::vector<std::string> out;

    const auto& blacklist = paimon::menuloop::MenuLoopManager::get().getBlacklist();
    auto isBlacklisted = [&](const MusicTrack& track) {
        return track.blacklisted || (!track.audioPath.empty()
            && std::find(blacklist.begin(), blacklist.end(), track.audioPath) != blacklist.end());
    };
    auto isPlayable = [](const MusicTrack& track) {
        std::error_code ec;
        return !track.audioPath.empty()
            && std::filesystem::is_regular_file(paimon::assets::pathFromUtf8(track.audioPath), ec) && !ec;
    };

    const auto mode = lib.mode();
    if (mode == PlaybackMode::Playlist) {
        if (auto* pl = lib.findPlaylist(lib.activePlaylistId())) {
            for (const auto& tid : pl->trackIds) {
                auto* t = lib.findTrack(tid);
                if (t && isPlayable(*t) && !isBlacklisted(*t)) {
                    out.push_back(tid);
                    if (t->favorite) out.push_back(tid);
                }
            }
        }
    } else if (mode == PlaybackMode::Library || mode == PlaybackMode::Queue) {
        for (const auto& t : lib.tracks()) {
            if (isPlayable(t) && !isBlacklisted(t)) {
                out.push_back(t.id);
                if (t.favorite) out.push_back(t.id);
            }
        }
    }
    return out;
}

std::string MenuMusicPlayer::pickRandomExcept(const std::string& exceptId) const {
    auto ids = candidateTrackIds();
    if (ids.empty()) return "";
    if (std::ranges::all_of(ids, [&](const std::string& id) { return id == ids.front(); })) {
        return ids.front();
    }

    std::erase(ids, exceptId);
    if (ids.empty()) return exceptId;

    static std::mt19937 rng(static_cast<unsigned>(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    std::uniform_int_distribution<std::size_t> dist(0, ids.size() - 1);

    return ids[dist(rng)];
}

bool MenuMusicPlayer::applyOverrideAndPlay(const std::string& trackId,
                                           const std::string& audioPath) {
    if (trackId.rfind("spotify_", 0) == 0) {
        auto& lib = MenuMusicLibrary::get();
        auto* track = lib.findTrack(trackId);
        auto* fmod = FMODAudioEngine::sharedEngine();
        if (fmod && fmod->m_backgroundMusicChannel) {
            fmod->m_backgroundMusicChannel->stop();
        }

        m_state.currentTrackId = trackId;
        m_state.currentAudioPath = "";
        m_state.mode = lib.mode();
        m_state.isPlaying = true;
        m_paused = false;

        if (track && !track->sourceUrl.empty()) {
            SpotifyService::get().openTrack(track->sourceUrl);
        } else {
            SpotifyService::get().sendMediaCommand("play_pause");
        }

        notifyChanged();
        return true;
    }

    std::error_code existsEc;
    if (audioPath.empty() || !std::filesystem::exists(paimon::assets::pathFromUtf8(audioPath), existsEc) || existsEc) {
        log::warn("[MenuMusic] audio file missing for track {}: '{}'",
            trackId, audioPath);
        return false;
    }

    auto& loop = paimon::menuloop::MenuLoopManager::get();
    loop.setOverride(audioPath);
    loop.setCurrentSong(audioPath);
    loop.setCurrentSongDisplayName(
        MenuMusicLibrary::get().findTrack(trackId)
            ? MenuMusicLibrary::get().findTrack(trackId)->displayName
            : paimon::paths::toUtf8(std::filesystem::path(audioPath).stem()));

    auto* fmod = FMODAudioEngine::sharedEngine();
    if (fmod && fmod->m_backgroundMusicChannel) {
        fmod->m_backgroundMusicChannel->stop();
    }
    paimon::audio::clearMusicGroupPause();
    GameManager::sharedState()->playMenuMusic();

    m_state.currentTrackId = trackId;
    m_state.currentAudioPath = audioPath;
    m_state.mode = MenuMusicLibrary::get().mode();
    m_state.isPlaying = true;
    m_paused = false;
    m_pausedChannel = nullptr;
    MenuMusicLibrary::get().setLastTrackId(trackId);

    if (!trackId.empty()) {
        if (m_history.empty() || m_history.back() != trackId) {
            m_history.push_back(trackId);
            while (m_history.size() > kMaxHistory) m_history.pop_front();
        }
    }

    MenuMusicEffects::get().activateForCurrentTrack();
    notifyChanged();
    return true;
}

bool MenuMusicPlayer::playNext() {
    auto& lib = MenuMusicLibrary::get();
    if (lib.mode() == PlaybackMode::Disabled) return false;

    auto pick = pickRandomExcept(m_state.currentTrackId);
    if (pick.empty()) return false;

    auto* track = lib.findTrack(pick);
    if (!track) return false;

    return applyOverrideAndPlay(track->id, track->audioPath);
}

bool MenuMusicPlayer::playPrevious() {
    if (m_history.size() < 2) return false;
    m_history.pop_back();
    auto prevId = m_history.back();
    auto& lib = MenuMusicLibrary::get();
    auto* track = lib.findTrack(prevId);
    if (!track) {
        m_history.pop_back();
        return false;
    }
    return applyOverrideAndPlay(track->id, track->audioPath);
}

bool MenuMusicPlayer::playSpecific(const std::string& trackId, bool userInitiated) {
    auto& lib = MenuMusicLibrary::get();
    auto* track = lib.findTrack(trackId);
    if (!track || track->blacklisted) return false;

    if (userInitiated) {
        ensureAudible(true);
    }

    // queue mode so the next tick does not overwrite.
    if (lib.mode() == PlaybackMode::Disabled) {
        lib.setMode(PlaybackMode::Queue);
    }
    return applyOverrideAndPlay(track->id, track->audioPath);
}

bool MenuMusicPlayer::swapHeldTrack() {
    auto* current = currentTrack();
    if (!current) return false;
    const std::string currentId = current->id;

    if (m_heldTrackId.empty()) {
        auto nextId = pickRandomExcept(currentId);
        if (nextId.empty() || nextId == currentId) return false;
        if (!playSpecific(nextId)) return false;
        m_heldTrackId = currentId;
        return true;
    }
    if (m_heldTrackId == currentId) return false;

    const std::string heldId = m_heldTrackId;
    if (!playSpecific(heldId)) return false;
    m_heldTrackId = currentId;
    return true;
}

bool MenuMusicPlayer::isManagingPlayback() const {
    return MenuMusicLibrary::get().mode() != PlaybackMode::Disabled && currentTrack();
}

bool MenuMusicPlayer::ensureAudible(bool userInitiated) {
    paimon::audio::clearMusicGroupPause();
    bool unblocked = false;

    if (paimon::isVideoAudioInteropActive()) {
        if (LayerBackgroundManager::get().muteActiveVideoAudio()) {
            unblocked = true;
            if (userInitiated) {
                PaimonNotify::show(
                    paimon::loc::tx("Audio de fondo silenciado para Menu Music", "Background audio muted for Menu Music"),
                    NotificationIcon::Info);
            }
        }
    }

    if (userInitiated) {
        if (auto* gm = GameManager::sharedState(); gm && gm->getGameVariable("0122")) {
            gm->setGameVariable("0122", false);
            unblocked = true;
            PaimonNotify::show(
                paimon::loc::tx("Menu Music activado en ajustes de GD", "Menu Music enabled in GD settings"),
                NotificationIcon::Info);
        }
        if (auto* fmod = FMODAudioEngine::sharedEngine(); fmod && fmod->m_musicVolume <= 0.001f) {
            PaimonNotify::show(
                paimon::loc::tx("El volumen de musica en GD esta en 0%", "GD music volume is at 0%"),
                NotificationIcon::Warning);
        }
    }
    return unblocked;
}

bool MenuMusicPlayer::isActuallyPlaying() const {
    auto* fmod = FMODAudioEngine::sharedEngine();
    if (!fmod || !fmod->m_backgroundMusicChannel) return false;

    if (auto* ch = paimon::audio::activeMusicChannel(fmod, 0)) {
        bool playing = false;
        bool paused = false;
        if (ch->isPlaying(&playing) == FMOD_OK && playing &&
            (ch->getPaused(&paused) != FMOD_OK || !paused)) {
            return true;
        }
    }

    int numCh = 0;
    if (fmod->m_backgroundMusicChannel->getNumChannels(&numCh) != FMOD_OK || numCh <= 0) {
        return false;
    }
    for (int i = 0; i < numCh; ++i) {
        FMOD::Channel* ch = nullptr;
        bool playing = false;
        bool paused = false;
        if (fmod->m_backgroundMusicChannel->getChannel(i, &ch) == FMOD_OK && ch &&
            ch->isPlaying(&playing) == FMOD_OK && playing &&
            (ch->getPaused(&paused) != FMOD_OK || !paused)) {
            return true;
        }
    }
    return false;
}

void MenuMusicPlayer::pause() {
    if (m_state.currentTrackId.rfind("spotify_", 0) == 0) {
        SpotifyService::get().sendMediaCommand("pause");
        m_paused = true;
        m_state.isPlaying = false;
        notifyChanged();
        return;
    }
    // only the menu song channel: the shared group would mute the level too.
    m_pausedChannel = paimon::audio::mainMusicChannel();
    paimon::audio::setMusicChannelPaused(m_pausedChannel, true);
    m_paused = m_pausedChannel != nullptr;
    m_state.isPlaying = !m_paused;
    notifyChanged();
}

void MenuMusicPlayer::resume() {
    if (m_state.currentTrackId.rfind("spotify_", 0) == 0) {
        SpotifyService::get().sendMediaCommand("play");
        m_pausedChannel = nullptr;
        m_paused = false;
        m_state.isPlaying = true;
        notifyChanged();
        return;
    }
    paimon::audio::setMusicChannelPaused(m_pausedChannel, false);
    m_pausedChannel = nullptr;
    m_paused = false;
    m_state.isPlaying = true;
    notifyChanged();
}

bool MenuMusicPlayer::isPaused() const {
    if (m_state.currentTrackId.rfind("spotify_", 0) == 0) {
        return m_paused;
    }
    // game restarts menu music on a new channel per scene; our pause died with the old one.
    return m_paused && paimon::audio::isMusicChannelPaused(m_pausedChannel);
}

void MenuMusicPlayer::toggleVanillaFallback() {
    auto& loop = paimon::menuloop::MenuLoopManager::get();
    loop.setOverride("");
    loop.setCurrentSongDisplayName("");
    loop.setCurrentSong("menuLoop.mp3");

    auto* fmod = FMODAudioEngine::sharedEngine();
    if (fmod && fmod->m_backgroundMusicChannel) {
        fmod->m_backgroundMusicChannel->stop();
    }
    paimon::audio::clearMusicGroupPause();
    GameManager::sharedState()->playMenuMusic();

    m_state.currentTrackId.clear();
    m_state.currentAudioPath.clear();
    m_state.isPlaying = true;
    m_paused = false;
    m_pausedChannel = nullptr;
    MenuMusicEffects::get().deactivate();
    notifyChanged();
}

void MenuMusicPlayer::setMode(PlaybackMode mode, bool playNow) {
    auto& lib = MenuMusicLibrary::get();
    lib.setMode(mode);
    if (mode == PlaybackMode::Disabled) {
        toggleVanillaFallback();
        return;
    }
    if (playNow) {
        ensureAudible(true);
        playNext();
    }
}

const MusicTrack* MenuMusicPlayer::currentTrack() const {
    if (m_state.currentTrackId.empty()) return nullptr;
    return MenuMusicLibrary::get().findTrack(m_state.currentTrackId);
}

void MenuMusicPlayer::forgetCurrentTrack() {
    m_state.currentTrackId.clear();
    m_state.currentAudioPath.clear();
    MenuMusicEffects::get().deactivate();
    notifyChanged();
}

std::size_t MenuMusicPlayer::addListener(TrackChangedListener cb) {
    auto token = m_nextListenerToken++;
    m_listeners.emplace_back(token, std::move(cb));
    return token;
}

void MenuMusicPlayer::removeListener(std::size_t token) {
    m_listeners.erase(
        std::remove_if(m_listeners.begin(), m_listeners.end(),
            [&](const auto& p) { return p.first == token; }),
        m_listeners.end());
}

void MenuMusicPlayer::notifyChanged() {
    auto copy = m_listeners;
    for (auto& [token, cb] : copy) {
        if (cb) cb(m_state.currentTrackId);
    }
}

} // namespace paimon::menumusic
