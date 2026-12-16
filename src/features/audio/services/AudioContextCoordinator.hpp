#pragma once

#include <Geode/Geode.hpp>
#include "../../dynamic-songs/services/DynamicSongManager.hpp"
#include "../../profile-music/services/ProfileMusicManager.hpp"

class AudioContextCoordinator {
public:
    enum class MainAudioOwner {
        None,
        Menu,
        Dynamic,
        Profile,
        Preview,
    };

    static AudioContextCoordinator& get();

    void activateLevelSelect(int levelID, bool playImmediately = true);
    void activateLevelSelectLevel(GJGameLevel* level, bool playImmediately = true);
    void deactivateLevelSelect(bool stopSong = true);

    void activateLevelInfo(GJGameLevel* level, bool playImmediately = true);
    void deactivateLevelInfo(bool returnsToLevelSelect);

    void beginGameplayTransition();
    // end selector previews before native LevelPage preloads its gameplay track.
    void prepareGameplayAudio(GJGameLevel* level);
    void abortGameplayTransition(DynSongLayer restoredLayer = DynSongLayer::None);
    void notifyGameplayStarted(GJGameLevel* level = nullptr);
    void notifyGameplayExited();

    void beginEditorTransition();
    void notifyEditorEntered();
    void notifyEditorExited();
    void notifyMenuEntered();

    void activateProfile(int accountID);
    void activateProfile(int accountID, ProfileMusicManager::ProfileMusicConfig const& config);
    void updateProfileMusicConfig(int accountID, ProfileMusicManager::ProfileMusicConfig const& config);
    void clearProfileContext();
    void restoreAfterProfileMusicStop(bool hadProfileAudio, uint32_t sessionToken);
    void handleProfileClosedAfterForceStop(bool hadProfileAudio, uint32_t sessionToken);
    uint32_t getCurrentProfileSessionToken() const { return m_profileSessionToken; }
    bool shouldSuspendDynamicForProfileMusic() const;
    void suspendDynamicForProfileMusicIfNeeded();
    void claimDynamicAudio();
    void clearDynamicAudio();
    void markMenuAudioOwner();
    bool retryPlayDynamicForCurrentContext();
    void claimProfileAudio(uint32_t sessionToken);
    void claimPreviewAudio(uint32_t sessionToken);
    void releaseProfileLikeAudio(uint32_t sessionToken);
    bool isCurrentProfileSession(uint32_t sessionToken) const;
    bool isGameplayActive() const { return m_gameplayActive; }
    bool isEditorActive() const { return m_editorActive; }
    bool isProfileOpen() const { return m_profileOpen; }

    int getCurrentLevelSelectID() const { return m_levelSelectLevelID; }
    GJGameLevel* getCurrentLevelSelectLevel() const { return m_levelSelectLevel.data(); }
    DynSongLayer getDynamicContextLayer() const { return m_dynamicContextLayer; }

private:
    int m_levelSelectLevelID = 0;
    geode::Ref<GJGameLevel> m_levelSelectLevel = nullptr;
    geode::Ref<GJGameLevel> m_levelInfoLevel = nullptr;
    DynSongLayer m_dynamicContextLayer = DynSongLayer::None;
    // layer to restore if a play never reaches gameplay.
    DynSongLayer m_preGameplayLayer = DynSongLayer::None;
    bool m_profileOpen = false;
    int m_profileAccountID = 0;
    uint32_t m_profileSessionToken = 0;
    bool m_gameplayActive = false;
    bool m_editorActive = false;
    MainAudioOwner m_mainAudioOwner = MainAudioOwner::Menu;
    uint32_t m_mainAudioOwnerToken = 0;
    unsigned int m_savedMenuMusicPosMs = 0;
    std::string m_savedMenuMusicTrack;

    bool playDynamicForCurrentContext(bool ignoreProfileGate = false);
    bool restoreSuspendedDynamicSong();
    void restoreMenuMusic();
    bool exitDiveIfHandingOff();
};
