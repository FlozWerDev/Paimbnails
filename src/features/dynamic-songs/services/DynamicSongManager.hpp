#pragma once
#include <Geode/Geode.hpp>
#include <unordered_map>
#include <vector>
#include <string>
#include <chrono>

class MusicDownloadManager;
class FMODAudioEngine;

enum class DynSongLayer {
    None,
    LevelSelect,
    LevelInfo,
};

enum class DynState {
    Idle,
    FadingIn,
    Playing,
    FadingOut,
    Suspended,
    Handoff,
};

class DynSongFadeNode;

class DynamicSongManager {
public:
    struct SelfPlayMusicScope {
        bool prev = false;
        SelfPlayMusicScope();
        ~SelfPlayMusicScope();
        SelfPlayMusicScope(SelfPlayMusicScope const&) = delete;
        SelfPlayMusicScope& operator=(SelfPlayMusicScope const&) = delete;
    };

    ~DynamicSongManager();
    static DynamicSongManager* get();

    bool isStreamingPreviewPending() const { return m_streamingPreviewPending || m_previewAwaitingSongInfo; }
    bool isAwaitingDownloadOnly() const { return m_awaitingDownloadOnly; }
    bool isActive() const { return m_state != DynState::Idle || isStreamingPreviewPending() || m_awaitingDownloadOnly; }
    bool isInValidLayer() const { return m_currentLayer != DynSongLayer::None; }
    DynState getState() const { return m_state; }
    int getCurrentPlayingLevelID() const { return m_currentPlayingLevelID; }
    std::string const& currentLevelName() const { return m_currentLevelName; }
    std::string const& currentSongDisplayName() const { return m_currentSongDisplayName; }
    bool hasSuspendedPlayback() const { return m_state == DynState::Suspended; }
    bool isHandingOff() const { return m_state == DynState::Handoff; }
    FMOD::ChannelControl* activeChannelControl() const { return currentChannelControl(); }

    void enterLayer(DynSongLayer layer);
    void exitLayer(DynSongLayer layer);

    void playSong(GJGameLevel* level);
    void stopSong();
    void stopForEditor();
    void fadeOutForLevelStart();
    void forceKill();

    // muffle while the game decides whether the level can start.
    void submergeForLevelStart();
    // return the channel to gameplay; levelid enables resurfacing on revisit.
    void finishGameplayHandoff(int levelID = 0);
    void finishGameplayHandoff(GJGameLevel* level);
    // restore the song when the level never started.
    void cancelGameplayHandoff();

    void suspendPlaybackForExternalAudio();
    void resumeSuspendedPlayback();

    void onConfigChanged();
    void onSettingChanged(bool enabled);
    void onSongDeleted(int songID);
    void refreshLiveVolume();

    bool isStreamingPreview() const { return m_streamingPreview; }
    void stopStreamingPreview();
    void checkPreviewSwap();
    void checkDownloadSwap(MusicDownloadManager* mdm, FMODAudioEngine* engine);
    void checkSongInfoSwap(MusicDownloadManager* mdm, FMODAudioEngine* engine);
    void checkPendingStream(FMODAudioEngine* engine);
    void handoffWatchTick(float dt);
    void pumpRetiringStreamSounds(float dt = 0.f);

    float getDynamicVolume() const;
    void setDynamicVolume(float vol);

    bool verifyPlayback();

    static inline bool s_selfPlayMusic = false;

    void onFadeComplete();

private:
    DynState m_state = DynState::Idle;
    DynSongLayer m_currentLayer = DynSongLayer::None;

    std::string m_activeSongPath;
    int m_currentPlayingLevelID = 0;
    std::string m_currentLevelName;
    std::string m_currentSongDisplayName;
    unsigned int m_savedMenuPos = 0;
    std::string m_savedMenuTrack;
    unsigned int m_savedDynamicPosMs = 0;

    DynSongFadeNode* m_fadeNode = nullptr;
    enum class PostFadeAction { None, PlayPending, RestoreMenu, Cleanup };
    PostFadeAction m_postFadeAction = PostFadeAction::None;
    std::string m_pendingSongPath;
    int m_pendingLevelID = 0;
    std::string m_pendingLevelName;
    std::string m_pendingSongDisplay;

    std::chrono::steady_clock::time_point m_lastFadeCompleteTime{};
    std::chrono::steady_clock::time_point m_lastPlaySongTime{};
    int m_lastPlaySongLevelKey = 0;

    std::unordered_map<int, std::vector<std::string>> m_songRotationCache;
    static constexpr size_t MAX_ROTATION_CACHE_LEVELS = 256;

    std::unordered_map<int, unsigned int> m_resumePositions;
    static constexpr size_t MAX_RESUME_LEVELS = 256;

    DynSongLayer m_handoffLayer = DynSongLayer::None;
    int m_handoffLevelID = 0;
    float m_handoffClock = 0.f;
    cocos2d::CCNode* m_handoffWatchNode = nullptr;
    // deferred resurfacing request; menu detours must not consume it.
    int m_surfaceLevelID = 0;
    std::chrono::steady_clock::time_point m_surfaceRequestTime{};

    static int resolveLevelKey(GJGameLevel* level);
    static std::string resolveSongDisplayName(GJGameLevel* level, std::string const& songPath);

    float getFadeDurationSec() const;
    float dynamicTargetVolume() const;
    FMOD::ChannelControl* currentChannelControl() const;
    void captureMenuPositionIfNeeded(FMODAudioEngine* engine);
    void playOnMainChannel(const std::string& songPath, float startVolume);
    bool loadMenuTrack(float startVolume);
    void applyStartPosition(int levelID, FMOD::Channel* existingCh = nullptr);
    void applyRandomSeek(FMOD::Channel* existingCh = nullptr);
    void rememberPosition();

    void fadeVolume(float from, float to, float durationSec, PostFadeAction action);
    void cancelFade();

    // shared teardown for forcekill and gameplay handoff.
    void resetToIdle(bool stopOwnSound);
    // idle without fading; preserves m_currentlayer for suspend/resume.
    void goIdle();
    bool isOurSoundPlaying() const;
    void startHandoffWatch();
    void stopHandoffWatch();

    std::vector<std::string> getAllSongPaths(GJGameLevel* level);
    std::string getNextRotationSong(GJGameLevel* level);

    bool m_previewAwaitingSongInfo = false;
    bool m_streamingPreviewPending = false;
    bool m_streamingPreview = false;
    // keep polling a disabled preview until its download finishes.
    bool m_awaitingDownloadOnly = false;
    std::vector<FMOD::Sound*> m_retiringStreamSounds;
    FMOD::Sound* m_previewStreamSound = nullptr;
    FMOD::Channel* m_previewChannel = nullptr;
    int m_previewSongID = 0;
    cocos2d::CCNode* m_streamPollNode = nullptr;
    cocos2d::CCNode* m_streamRetireNode = nullptr;
    std::chrono::steady_clock::time_point m_previewRequestStartTime{};
    std::chrono::steady_clock::time_point m_previewPlayAttemptSince{};

    void startStreamingPreview(GJGameLevel* level);
    void retirePreviewSound(FMOD::Sound* sound);
    void syncPreviewVolume();
};
