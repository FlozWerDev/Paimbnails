#pragma once

#include "ObsUtils.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace paimon::obs {

enum class ObsPreset : int {
    Performance720p60 = 0,
    Showcase1080p60 = 1,
    Showcase4K60 = 2,
    Stream936p60 = 3,
    ShortsVertical = 4,
    Custom = 5,
};

enum class EncoderBackend : int {
    Auto = 0,
    NvencH264 = 1,
    NvencHevc = 2,
    NvencAv1 = 3,
    AmfH264 = 4,
    AmfHevc = 5,
    QsvH264 = 6,
    QsvHevc = 7,
    MediaFoundation = 8,
    X264 = 9,
    VideoToolboxH264 = 10,
    VideoToolboxHevc = 11,
    AndroidMediaCodecH264 = 12,
    AndroidMediaCodecHevc = 13,
};

enum class RateControl : int {
    CBR = 0,
    VBR = 1,
    CQP = 2,
};

enum class EncoderQualityPreset : int {
    Fastest = 0,
    Balanced = 1,
    Quality = 2,
};

enum class OutputContainer : int {
    MKV = 0,
    FragmentedMP4 = 1,
    MP4 = 2,
    MOV = 3,
};

enum class StreamService : int {
    Twitch = 0,
    YouTube = 1,
    Kick = 2,
    Facebook = 3,
    TikTok = 4,
    CustomRTMP = 5,
    SRT = 6,
};

enum class ObsTransitionType : int {
    Cut = 0,
    Fade = 1,
    SlideLeft = 2,
    Zoom = 3,
};

enum class ObsSourceType : int {
    GameCapture = 0,
    ImageOverlay = 1,
    TextHud = 2,
    InputDisplay = 3,
    AudioVisualizer = 4,
    ColorBackdrop = 5,
    Webcam = 6,
};

enum class UiFilterPreset : int {
    ShowAll = 0,
    CleanShowcase = 1,
    StreamerHud = 2,
    NoModOverlays = 3,
    InvisiblePractice = 4,
};

struct ObsUiFilterConfig {
    // Keep HUD visible to the player while hiding selected UI in recordings/streams.
    bool onlyHideInOutput = true;

    // Granular per-element toggles (hide one by one).
    bool hideProgressBar = false;
    bool hidePercentage = false;
    bool hideAttemptLabel = false;
    bool hidePauseButton = false;
    bool hidePracticeButtons = false;
    bool hidePracticeCheckpoints = false;
    bool hidePlatformerControls = false;
    bool hideInfoLabel = false;
    bool hideHitboxesDebug = false;
    bool hideUITriggerUI = false;
    bool hidePauseMenu = false;
    bool hideModOverlays = false;
    bool hideGlobedPlayers = false;
    bool hidePaimonOverlays = true;
    bool hideCustomCursor = true;
    bool hidePlayer1 = false;
    bool hidePlayer2 = false;
    bool hideParticlesAndEffects = false;

    // Exact node IDs / paths toggled individually via the Live Node Inspector.
    std::vector<std::string> customHiddenIds;

    bool anyHidden() const;
    bool isCustomIdHidden(std::string const& id) const;
    void setCustomIdHidden(std::string const& id, bool hidden);
    void applyPreset(UiFilterPreset preset);
};

struct ObsVideoConfig {
    ObsPreset preset = ObsPreset::Showcase1080p60;
    int width = 1920;
    int height = 1080;
    bool useNativeWindowSize = false;
    bool keepAspectRatio = true;
    int fps = 60;
    EncoderBackend encoder = EncoderBackend::Auto;
    RateControl rateControl = RateControl::VBR;
    EncoderQualityPreset qualityPreset = EncoderQualityPreset::Balanced;
    int bitrateKbps = 16000;
    int cqp = 18;
    int keyframeIntervalSec = 2;
    int bFrames = 2;
    OutputContainer container = OutputContainer::MKV;
    bool autoRemuxMp4 = true;
    int maxRecordingMinutes = 0; // 0 = unlimited
    std::string outputDir;

    // GPU Compositor Post-FX (applied in single shader pass).
    bool verticalShortsMode = false;
    float frameBlendAmount = 0.0f; // 0..0.92 for 240fps -> 60fps smooth resample
    float brightness = 0.0f;       // -0.3..0.3
    float contrast = 1.0f;         // 0.7..1.5
    float saturation = 1.0f;       // 0.0..1.8
    float gamma = 1.0f;            // 0.7..1.4
    float vignette = 0.0f;         // 0.0..0.8
    float sharpen = 0.0f;          // 0.0..1.0

    void applyPreset(ObsPreset p);
    void resetPostFx();
};

struct ObsStreamConfig {
    StreamService service = StreamService::Twitch;
    std::string serverUrl = "rtmp://live.twitch.tv/app/";
    std::string streamKey;
    int streamBitrateKbps = 6000;
    bool lowLatency = true;
    bool autoReconnect = true;
    int maxReconnectRetries = 5;
    bool simultaneousRecord = false;
};

struct ObsAudioTrackConfig {
    bool enabled = true;
    bool muted = false;
    float volume = 1.0f; // 0.0 .. 2.0
    uint8_t trackMask = 0x01; // bits 0..3 -> Tracks 1..4
};

struct ObsAudioConfig {
    ObsAudioTrackConfig game{true, false, 1.0f, 0x03};     // Track 1 (Mix) + Track 2 (Game)
    ObsAudioTrackConfig mic{false, false, 1.0f, 0x05};     // Track 1 (Mix) + Track 3 (Mic)
    ObsAudioTrackConfig desktop{false, false, 0.8f, 0x09}; // Track 1 (Mix) + Track 4 (Desktop)

    std::string micDeviceId;
    bool micPushToTalk = false;
    float micNoiseGateDb = -48.0f;
    float micGateHoldMs = 180.0f;
    bool micCompressor = true;
    bool gameLimiter = true;
    int audioBitrateKbps = 192;
    bool multiTrackAudio = false;
    int audioOffsetMs = 0; // -500 .. +500
};

struct ObsSmartClipsConfig {
    bool replayEnabled = false;
    int replaySeconds = 45;
    float postEventSeconds = 3.0f;
    float cooldownSeconds = 6.0f;
    int maxClipRamMB = 192;

    bool clipOnHotkey = true;
    bool clipOnNewBest = true;
    int newBestMinPercent = 25;
    bool clipOnLevelComplete = true;
    bool clipOnHighPercentDeath = true;
    int highDeathMinPercent = 80;
    bool clipOnCoinCollected = false;
    bool clipOnMicSpike = false;
    float micSpikeDb = -10.0f;
    bool clipOnHighCps = false;
    float highCpsThreshold = 14.0f;
    bool clipInPracticeMode = false;
    bool saveClipThumbnail = true;

    bool autoRecordOnLevelStart = false;
    bool autoDiscardLowPercent = false;
    int autoDiscardThresholdPct = 20;
    bool autoChapterMarkers = true;
    std::string clipsDir;
};

struct ObsSource {
    std::string id;
    std::string name;
    ObsSourceType type = ObsSourceType::GameCapture;
    bool visible = true;
    bool locked = false;
    float x = 0.0f;       // normalized [0..1]
    float y = 0.0f;       // normalized [0..1]
    float width = 1.0f;   // normalized [0..1]
    float height = 1.0f;  // normalized [0..1]
    float opacity = 1.0f; // 0..1
    float rotation = 0.0f;
    int zOrder = 0;

    std::string assetPath;
    std::string textTemplate = "{level} {percent}% | Att {attempt} | {cps} CPS";
    uint32_t colorRgba = 0xFFFFFFFF;
    bool chromaKey = false;
    uint32_t chromaColorRgba = 0x00FF00FF;
    float chromaTolerance = 0.25f;
    bool circleMask = false;
    std::string webcamDeviceId;
};

struct ObsScene {
    std::string id;
    std::string name;
    std::vector<ObsSource> sources;
};

struct ObsScenesConfig {
    std::string activeSceneId = "gameplay";
    bool autoSwitchScenes = false;
    std::string gameplaySceneId = "gameplay";
    std::string menuSceneId = "menu";
    std::string editorSceneId = "editor";
    std::string pauseSceneId = "brb";
    ObsTransitionType transition = ObsTransitionType::Fade;
    int transitionMs = 250;
    std::vector<ObsScene> scenes;

    void ensureDefaults();
    ObsScene* findScene(std::string const& id);
    ObsScene const* findScene(std::string const& id) const;
    std::string addScene(std::string const& name);
    bool removeScene(std::string const& id);
    bool duplicateScene(std::string const& id);
    bool moveSourceZ(std::string const& sceneId, std::string const& sourceId, int delta);
};

struct ObsConfig {
    ObsVideoConfig video;
    ObsStreamConfig stream;
    ObsAudioConfig audio;
    ObsUiFilterConfig uiFilter;
    ObsSmartClipsConfig clips;
    ObsScenesConfig scenes;

    bool showFloatingHud = true;
    int floatingHudCorner = 1; // 0=TL, 1=TR, 2=BL, 3=BR
    bool showReplayToasts = true;
    bool minimizeOverheadWhenIdle = true;

    static std::filesystem::path defaultRecordingsDir();
    static std::filesystem::path defaultClipsDir();
    static std::filesystem::path configFilePath();

    void ensureDefaults();
    bool load();
    bool save() const;
};

struct ObsClipMetadata {
    std::string id;
    std::string filePath;
    std::string thumbnailPath;
    std::string levelName;
    int levelId = 0;
    int percent = 0;
    int bestPercent = 0;
    int attempt = 0;
    float peakCps = 0.f;
    std::string triggerReason; // "Manual", "NewBest", "Completion", "HighDeath", "Coin", "MicReaction", "HighCPS"
    double durationSec = 0.0;
    uint64_t fileSizeBytes = 0;
    int64_t createdEpochSec = 0;
};

struct ObsTelemetry {
    bool recording = false;
    bool paused = false;
    bool streaming = false;
    bool replayActive = false;
    bool reconnecting = false;
    bool usingMediaFoundationFallback = false;
    bool encoderHealthy = true;

    int reconnectAttempts = 0;
    uint64_t snapshotCount = 0;
    int activeWidth = 0;
    int activeHeight = 0;

    double recordElapsedSec = 0.0;
    double streamElapsedSec = 0.0;
    double replayBufferedSec = 0.0;
    uint64_t replayRamBytes = 0;

    float encodedFps = 0.f;
    uint64_t encodedFrames = 0;
    uint64_t droppedFrames = 0;
    float captureAvgMs = 0.f;
    float encodeAvgMs = 0.f;
    float currentBitrateKbps = 0.f;
    uint64_t outputBytes = 0;

    float gamePeakDb = -60.f;
    float micPeakDb = -60.f;
    float desktopPeakDb = -60.f;

    std::string activeEncoderName = "auto";
    std::string activeStatusText = "Idle";
    std::string lastError;

    // Live GD telemetry for dynamic text HUD & smart clips
    std::string levelName;
    int levelId = 0;
    int currentPercent = 0;
    int bestPercent = 0;
    int attempt = 0;
    int clicks = 0;
    float currentCps = 0.f;
    int deathsThisSession = 0;
};

char const* presetDisplayName(ObsPreset p);
char const* encoderDisplayName(EncoderBackend e);
char const* encoderFfmpegCodec(EncoderBackend e);
char const* streamServiceDefaultUrl(StreamService s);
char const* streamServiceName(StreamService s);
char const* containerExtension(OutputContainer c);

} // namespace paimon::obs
