#pragma once

#include "audio/ObsAudioEngine.hpp"
#include "capture/ObsCapturePipeline.hpp"
#include "capture/ObsUiFilter.hpp"
#include "clips/ObsSmartClips.hpp"
#include "core/ObsConfig.hpp"
#include "encode/ObsEncoderSession.hpp"
#include "webcam/ObsWebcamSource.hpp"

#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace paimon::obs {

class ObsManager {
public:
    static ObsManager& get();

    ObsManager(ObsManager const&) = delete;
    ObsManager& operator=(ObsManager const&) = delete;

    void init();
    void shutdown();

    ObsConfig& config() { return m_config; }
    ObsConfig const& config() const { return m_config; }
    void saveConfig();

    // Primary OBS actions
    bool startRecording();
    void stopRecording(bool discardIfConfigured = false);
    bool toggleRecording();
    void togglePauseRecording();

    bool startStreaming();
    void stopStreaming();
    bool toggleStreaming();

    bool startReplayBuffer();
    void stopReplayBuffer();
    bool toggleReplayBuffer();

    void saveManualSmartClip();
    void takeSnapshot();
    void switchScene(std::string const& sceneId);
    void captureCurrentFrameThumbnail(std::filesystem::path const& destPng);

    // UI preview & metering state
    void setStudioOpen(bool open);
    bool isStudioOpen() const { return m_studioOpen.load(std::memory_order_relaxed); }

    // Called from CCEGLView::swapBuffers (Win/Android) or CCDirector::drawScene (macOS/iOS)
    void onPreSwapBeforeCursor();
    void onPreSwapAfterCursor();
    void onPostSwap();

    // One-pass UI removal: hide selected nodes before the scene draws, capture
    // that frame, then draw those nodes back (if onlyHideInOutput) so the player still sees them.
    void beginFrameExclusion();
    void endFrameExclusionRedraw();
    bool frameExclusionActive() const { return m_outputExclusion != nullptr; }

    // Gameplay & Scene events from ObsGameHooks
    void onEnterLevel(std::string const& levelName, int levelId, int bestPct);
    void onExitLevel();
    void onAttemptStart(int attempt, int bestPct);
    void onProgressUpdate(int currentPct, int bestPct);
    void onNewBest(int newPct, bool isPractice = false);
    void onPlayerDeath(int deathPct, bool isPractice = false);
    void onLevelComplete(bool isPractice = false);
    void onCoinCollected();
    void onPlayerInput(bool isP2, bool pressed);
    void onSceneChanged(std::string const& sceneKind); // "menu", "gameplay", "editor", "pause"

    // Audio helpers
    void setPushToTalk(bool active);
    void toggleMicMute();
    void toggleGameMute();
    void notifyAudioConfigChanged();

    // Telemetry & preview texture
    ObsTelemetry snapshotTelemetry() const;
    GLuint previewTexture() const { return m_pipeline.previewTexture(); }
    int previewWidth() const { return m_pipeline.previewWidth(); }
    int previewHeight() const { return m_pipeline.previewHeight(); }

    ObsAudioEngine& audioEngine() { return m_audio; }
    ObsWebcamSource& webcamSource() { return m_webcam; }
    ObsSmartClips& smartClips() { return m_smartClips; }
    std::vector<ObsClipMetadata> loadClips() const;

private:
    ObsManager() = default;

    void onPreSwapCommon();
    std::pair<int, int> resolveEffectiveVideoSize() const;
    bool ensureActiveSession(bool wantRec, bool wantStream, bool wantReplay);
    void syncWebcamState();
    void updateCpsAndSmartTriggers();
    void savePngFrameAsync(CapturedFrame const& frame, std::filesystem::path outPath, bool showToast);
    std::filesystem::path nextRecordingPath() const;

    ObsConfig m_config;
    bool m_initialized = false;

    mutable std::mutex m_telemetryMutex;
    ObsTelemetry m_telemetry;

    ObsCapturePipeline m_pipeline;
    ObsAudioEngine m_audio;
    ObsEncoderSession m_primarySession;
    ObsEncoderSession m_streamSession;
    ObsSmartClips m_smartClips;
    ObsWebcamSource m_webcam;

    std::atomic<bool> m_wantRec{false};
    std::atomic<bool> m_wantStream{false};
    std::atomic<bool> m_wantReplay{false};
    std::atomic<bool> m_studioOpen{false};
    std::atomic<bool> m_snapshotRequested{false};
    std::atomic<uint64_t> m_snapshotCount{0};

    std::mutex m_thumbMutex;
    std::filesystem::path m_pendingThumbPath;

    std::atomic<bool> m_p1Pressed{false};
    std::atomic<bool> m_p2Pressed{false};
    std::deque<std::chrono::steady_clock::time_point> m_clickWindow;
    int m_sessionPeakPercent = 0;

    std::unique_ptr<ScopedUiExclusion> m_outputExclusion;
    std::chrono::steady_clock::time_point m_lastIdlePreview{};
    int m_activeSessionFps = 0;
};

} // namespace paimon::obs
