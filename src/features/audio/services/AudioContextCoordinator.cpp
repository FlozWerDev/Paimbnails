#include "AudioContextCoordinator.hpp"

#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include "../../../utils/AudioInterop.hpp"
#include "../../../utils/EditorContext.hpp"
#include "../../../utils/MusicChannel.hpp"
#include "../../../framework/EventBus.hpp"
#include "../../../framework/ModEvents.hpp"
#include "../../backgrounds/services/LayerBackgroundManager.hpp"
#include "../../menu-music/services/MenuMusicEffects.hpp"
#include "../../menu-music/services/MenuMusicPlayer.hpp"

using namespace geode::prelude;

using MainAudioOwner = AudioContextCoordinator::MainAudioOwner;

namespace {
    constexpr int kMainLevelCount = 22;

    std::string ownerToString(MainAudioOwner owner) {
        switch (owner) {
            case MainAudioOwner::None:    return "none";
            case MainAudioOwner::Menu:    return "menu";
            case MainAudioOwner::Dynamic: return "dynamic";
            case MainAudioOwner::Profile: return "profile";
            case MainAudioOwner::Preview: return "preview";
            default: return "unknown";
        }
    }

    void publishOwnerChange(MainAudioOwner prev, MainAudioOwner cur, uint32_t token) {
        paimon::EventBus::get().publish(paimon::AudioOwnerChangedEvent{
            ownerToString(prev), ownerToString(cur), static_cast<int>(token)
        });
    }

    bool isInGameplayOrEditorScene() {
        return PlayLayer::get() != nullptr
            || LevelEditorLayer::get() != nullptr
            || paimon::isEditorScene();
    }
}

AudioContextCoordinator& AudioContextCoordinator::get() {
    // Heap-leaked so Ref<GJGameLevel> never runs in atexit after GD teardown.
    static auto* instance = new AudioContextCoordinator();
    return *instance;
}

void AudioContextCoordinator::claimDynamicAudio() {
    paimon::menumusic::MenuMusicEffects::get().deactivate();
    auto prev = m_mainAudioOwner;
    m_mainAudioOwner = MainAudioOwner::Dynamic;
    m_mainAudioOwnerToken = 0;
    if (prev != MainAudioOwner::Dynamic) publishOwnerChange(prev, m_mainAudioOwner, 0);
}

void AudioContextCoordinator::clearDynamicAudio() {
    if (m_mainAudioOwner == MainAudioOwner::Dynamic) {
        m_mainAudioOwner = MainAudioOwner::None;
        m_mainAudioOwnerToken = 0;
        publishOwnerChange(MainAudioOwner::Dynamic, MainAudioOwner::None, 0);
    }
}

void AudioContextCoordinator::markMenuAudioOwner() {
    auto prev = m_mainAudioOwner;
    m_mainAudioOwner = MainAudioOwner::Menu;
    m_mainAudioOwnerToken = 0;
    if (prev != MainAudioOwner::Menu) {
        publishOwnerChange(prev, MainAudioOwner::Menu, 0);
    }
}

bool AudioContextCoordinator::retryPlayDynamicForCurrentContext() {
    return playDynamicForCurrentContext(false);
}

void AudioContextCoordinator::claimProfileAudio(uint32_t sessionToken) {
    paimon::menumusic::MenuMusicEffects::get().deactivate();
    auto prev = m_mainAudioOwner;
    m_mainAudioOwner = MainAudioOwner::Profile;
    m_mainAudioOwnerToken = sessionToken;
    if (prev != MainAudioOwner::Profile) publishOwnerChange(prev, m_mainAudioOwner, sessionToken);
}

void AudioContextCoordinator::claimPreviewAudio(uint32_t sessionToken) {
    paimon::menumusic::MenuMusicEffects::get().deactivate();
    auto prev = m_mainAudioOwner;
    m_mainAudioOwner = MainAudioOwner::Preview;
    m_mainAudioOwnerToken = sessionToken;
    if (prev != MainAudioOwner::Preview) publishOwnerChange(prev, m_mainAudioOwner, sessionToken);
}

void AudioContextCoordinator::releaseProfileLikeAudio(uint32_t sessionToken) {
    if ((m_mainAudioOwner == MainAudioOwner::Profile || m_mainAudioOwner == MainAudioOwner::Preview) &&
        m_mainAudioOwnerToken == sessionToken) {
        auto prev = m_mainAudioOwner;
        m_mainAudioOwner = MainAudioOwner::None;
        m_mainAudioOwnerToken = 0;
        publishOwnerChange(prev, MainAudioOwner::None, sessionToken);
    }
}

bool AudioContextCoordinator::isCurrentProfileSession(uint32_t sessionToken) const {
    return sessionToken == m_profileSessionToken;
}

void AudioContextCoordinator::activateLevelSelect(int levelID, bool playImmediately) {
    m_gameplayActive = false;
    m_editorActive = false;
    m_levelSelectLevelID = levelID;
    m_levelSelectLevel = nullptr;
    // levelselect never reads it; don't hold the old level across the switch.
    m_levelInfoLevel = nullptr;
    m_dynamicContextLayer = DynSongLayer::LevelSelect;

    if (m_profileOpen) {
        clearProfileContext();
    }

    auto* dsm = DynamicSongManager::get();
    dsm->enterLayer(DynSongLayer::LevelSelect);

    if (playImmediately) {
        playDynamicForCurrentContext();
    }
}

void AudioContextCoordinator::activateLevelSelectLevel(GJGameLevel* level, bool playImmediately) {
    Ref<GJGameLevel> selected(level);
    this->activateLevelSelect(level ? level->m_levelID.value() : 0, false);
    m_levelSelectLevel = std::move(selected);
    if (playImmediately) this->playDynamicForCurrentContext();
}

// backing out mid-dive: release the song, restore menu music.
bool AudioContextCoordinator::exitDiveIfHandingOff() {
    auto* dsm = DynamicSongManager::get();
    if (!dsm->isHandingOff()) return false;
    m_gameplayActive = false;
    dsm->stopSong();
    return true;
}

void AudioContextCoordinator::deactivateLevelSelect(bool stopSong) {    auto* dsm = DynamicSongManager::get();
    m_levelSelectLevel = nullptr;
    dsm->exitLayer(DynSongLayer::LevelSelect);

    if (m_dynamicContextLayer == DynSongLayer::LevelSelect) {
        m_dynamicContextLayer = DynSongLayer::None;
    }

    if (!stopSong || m_profileOpen) return;

    if (exitDiveIfHandingOff()) return;

    // playlayer or editor already owns the audio.
    if (m_gameplayActive || m_editorActive || isInGameplayOrEditorScene()) return;

    dsm->stopSong();
}

void AudioContextCoordinator::activateLevelInfo(GJGameLevel* level, bool playImmediately) {
    m_gameplayActive = false;
    m_editorActive = false;
    m_levelInfoLevel = level;
    m_levelSelectLevel = nullptr;
    m_dynamicContextLayer = DynSongLayer::LevelInfo;

    if (m_profileOpen) {
        clearProfileContext();
    }

    // release the previous layer's video audio so playsong's interop guard doesn't bail
    LayerBackgroundManager::get().releaseAllVideoAudio();

    auto* dsm = DynamicSongManager::get();
    dsm->enterLayer(DynSongLayer::LevelInfo);

    if (playImmediately) {
        playDynamicForCurrentContext();
    }
}

void AudioContextCoordinator::deactivateLevelInfo(bool) {
    auto* dsm = DynamicSongManager::get();
    dsm->exitLayer(DynSongLayer::LevelInfo);

    if (m_dynamicContextLayer == DynSongLayer::LevelInfo) {
        m_dynamicContextLayer = DynSongLayer::None;
    }
    m_levelInfoLevel = nullptr;

    if (m_profileOpen) return;

    if (exitDiveIfHandingOff()) return;

    // level or editor already took over; menu music here would talk over it.
    if (m_gameplayActive || m_editorActive || isInGameplayOrEditorScene()) return;

    if (dsm->isActive()) {
        dsm->stopSong();
    } else {
        restoreMenuMusic();
    }
}

void AudioContextCoordinator::beginGameplayTransition() {
    paimon::menumusic::MenuMusicEffects::get().deactivate();
    m_gameplayActive = true;
    m_preGameplayLayer = m_dynamicContextLayer;
    m_dynamicContextLayer = DynSongLayer::None;
    // keep song filtered until the level is up; downloads/popups never hit silence.
    DynamicSongManager::get()->submergeForLevelStart();
}

void AudioContextCoordinator::abortGameplayTransition(DynSongLayer restoredLayer) {
    m_gameplayActive = false;
    if (m_dynamicContextLayer == DynSongLayer::None) {
        m_dynamicContextLayer = (restoredLayer != DynSongLayer::None)
            ? restoredLayer : m_preGameplayLayer;
    }
    m_preGameplayLayer = DynSongLayer::None;
}

void AudioContextCoordinator::prepareGameplayAudio(GJGameLevel* level) {
    this->beginGameplayTransition();
    DynamicSongManager::get()->finishGameplayHandoff(level ? level->m_levelID.value() : 0);
}

void AudioContextCoordinator::notifyGameplayStarted(GJGameLevel* level) {
    paimon::menumusic::MenuMusicEffects::get().deactivate();
    m_gameplayActive = true;
    m_editorActive = false;
    m_dynamicContextLayer = DynSongLayer::None;
    m_preGameplayLayer = DynSongLayer::None;
    m_levelInfoLevel = nullptr;
    m_levelSelectLevel = nullptr;
    DynamicSongManager::get()->finishGameplayHandoff(level);
}

void AudioContextCoordinator::notifyGameplayExited() {
    m_gameplayActive = false;
}

void AudioContextCoordinator::beginEditorTransition() {
    paimon::menumusic::MenuMusicEffects::get().deactivate();
    m_editorActive = true;
    m_dynamicContextLayer = DynSongLayer::None;
    m_preGameplayLayer = DynSongLayer::None;
    DynamicSongManager::get()->stopForEditor();
}

void AudioContextCoordinator::notifyEditorEntered() {
    paimon::menumusic::MenuMusicEffects::get().deactivate();
    m_editorActive = true;
    m_dynamicContextLayer = DynSongLayer::None;
    m_preGameplayLayer = DynSongLayer::None;
    m_levelInfoLevel = nullptr;
    m_levelSelectLevel = nullptr;
    DynamicSongManager::get()->stopForEditor();
}

void AudioContextCoordinator::notifyEditorExited() {
    m_editorActive = false;
}

void AudioContextCoordinator::notifyMenuEntered() {
    m_gameplayActive = false;
    m_editorActive = false;
}

void AudioContextCoordinator::activateProfile(int accountID) {
    ++m_profileSessionToken;
    m_profileOpen = true;
    m_profileAccountID = accountID;
    m_gameplayActive = false;

    auto* engine = FMODAudioEngine::sharedEngine();
    auto* gm = GameManager::get();
    if (engine && gm) {
        m_savedMenuMusicTrack = gm->getMenuMusicFile();
        m_savedMenuMusicPosMs = engine->getMusicTimeMS(0);
    }

    suspendDynamicForProfileMusicIfNeeded();
    ProfileMusicManager::get().playProfileMusic(accountID);
}

void AudioContextCoordinator::activateProfile(int accountID, ProfileMusicManager::ProfileMusicConfig const& config) {
    ++m_profileSessionToken;
    m_profileOpen = true;
    m_profileAccountID = accountID;
    m_gameplayActive = false;

    auto* engine = FMODAudioEngine::sharedEngine();
    auto* gm = GameManager::get();
    if (engine && gm) {
        m_savedMenuMusicTrack = gm->getMenuMusicFile();
        m_savedMenuMusicPosMs = engine->getMusicTimeMS(0);
    }

    suspendDynamicForProfileMusicIfNeeded();
    ProfileMusicManager::get().playProfileMusic(accountID, config);
}

void AudioContextCoordinator::updateProfileMusicConfig(int accountID, ProfileMusicManager::ProfileMusicConfig const& config) {
    // A first async config opens a session; edits within it keep the same token.
    if (!m_profileOpen || m_profileAccountID != accountID) ++m_profileSessionToken;
    m_profileOpen = true;
    m_profileAccountID = accountID;
    suspendDynamicForProfileMusicIfNeeded();
    ProfileMusicManager::get().playProfileMusic(accountID, config);
}

void AudioContextCoordinator::clearProfileContext() {
    m_profileOpen = false;
    m_profileAccountID = 0;
}

bool AudioContextCoordinator::shouldSuspendDynamicForProfileMusic() const {
    auto* dsm = DynamicSongManager::get();
    return dsm->isActive() && !dsm->hasSuspendedPlayback();
}

void AudioContextCoordinator::suspendDynamicForProfileMusicIfNeeded() {
    if (shouldSuspendDynamicForProfileMusic()) {
        DynamicSongManager::get()->suspendPlaybackForExternalAudio();
    }
}

bool AudioContextCoordinator::restoreSuspendedDynamicSong() {
    auto* dsm = DynamicSongManager::get();
    if (!dsm->hasSuspendedPlayback()) {
        return false;
    }

    dsm->resumeSuspendedPlayback();

    // resumesuspendedplayback can bail on internal guards without starting audio
    return dsm->isActive();
}

void AudioContextCoordinator::restoreAfterProfileMusicStop(bool, uint32_t sessionToken) {
    if (!isCurrentProfileSession(sessionToken)) {
        return;
    }

    releaseProfileLikeAudio(sessionToken);

    if (restoreSuspendedDynamicSong()) {
        return;
    }

    if (playDynamicForCurrentContext(true)) {
        return;
    }

    restoreMenuMusic();
}

void AudioContextCoordinator::handleProfileClosedAfterForceStop(bool hadProfileAudio, uint32_t sessionToken) {
    if (!isCurrentProfileSession(sessionToken)) {
        return;
    }

    clearProfileContext();
    releaseProfileLikeAudio(sessionToken);
    restoreAfterProfileMusicStop(hadProfileAudio, sessionToken);
}

bool AudioContextCoordinator::playDynamicForCurrentContext(bool ignoreProfileGate) {
    if ((m_profileOpen && !ignoreProfileGate) || m_gameplayActive || m_editorActive || isInGameplayOrEditorScene()) {
        return false;
    }

    if (!Mod::get()->getSettingValue<bool>("dynamic-song")) {
        return false;
    }

    auto* dsm = DynamicSongManager::get();
    switch (m_dynamicContextLayer) {
    case DynSongLayer::LevelInfo:
        if (m_levelInfoLevel) {
            dsm->enterLayer(DynSongLayer::LevelInfo);
            dsm->playSong(m_levelInfoLevel);
            return true;
        }
        return false;

    case DynSongLayer::LevelSelect:
        if (m_levelSelectLevel) {
            dsm->playSong(m_levelSelectLevel);
            return true;
        }
        if (m_levelSelectLevelID > 0 && m_levelSelectLevelID <= kMainLevelCount) {
            auto* level = GJGameLevel::create();
            if (!level) return false;
            level->m_levelID = m_levelSelectLevelID;
            level->m_audioTrack = m_levelSelectLevelID - 1;
            dsm->playSong(level);
            return true;
        }
        return false;

    case DynSongLayer::None:
    default:
        return false;
    }
}

void AudioContextCoordinator::restoreMenuMusic() {
    auto* engine = FMODAudioEngine::sharedEngine();
    auto* gm = GameManager::get();
    if (!engine || !gm) return;
    if (m_gameplayActive || m_editorActive || isInGameplayOrEditorScene()) return;
    if (gm->getGameVariable("0122")) return;
    if (engine->m_musicVolume <= 0.0f) return;
    if (paimon::isVideoAudioInteropActive()) return;

    auto const& menuPlayer = paimon::menumusic::MenuMusicPlayer::get();
    if (menuPlayer.isManagingPlayback() &&
        (menuPlayer.isPaused() || menuPlayer.state().currentTrackId.rfind("spotify_", 0) == 0)) {
        return;
    }

    std::string menuTrack = gm->getMenuMusicFile();
    paimon::audio::clearMusicGroupPause();

    if (engine->getActiveMusic(0) == menuTrack) {
        if (auto* ch = paimon::audio::mainMusicChannel(engine)) {
            bool playing = false;
            bool paused = false;
            if (ch->isPlaying(&playing) == FMOD_OK && playing
                && ch->getPaused(&paused) == FMOD_OK && !paused) {
                if (engine->m_backgroundMusicChannel) {
                    engine->m_backgroundMusicChannel->setVolume(engine->m_musicVolume);
                }
                markMenuAudioOwner();
                m_savedMenuMusicPosMs = 0;
                m_savedMenuMusicTrack.clear();
                return;
            }
        }
    }

    {
        DynamicSongManager::SelfPlayMusicScope scope;
        engine->playMusic(menuTrack, true, 0.0f, 0);
    }
    markMenuAudioOwner();

    if (engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(engine->m_musicVolume);

        if (m_savedMenuMusicPosMs > 0 && menuTrack == m_savedMenuMusicTrack) {
            if (auto* ch = paimon::audio::mainMusicChannel(engine)) {
                FMOD::Sound* sound = nullptr;
                unsigned int lengthMs = 0;
                if (ch->getCurrentSound(&sound) == FMOD_OK && sound) {
                    sound->getLength(&lengthMs, FMOD_TIMEUNIT_MS);
                }
                if (lengthMs == 0 || m_savedMenuMusicPosMs < lengthMs) {
                    ch->setPosition(m_savedMenuMusicPosMs, FMOD_TIMEUNIT_MS);
                }
            }
        }
    }

    m_savedMenuMusicPosMs = 0;
    m_savedMenuMusicTrack.clear();
}
