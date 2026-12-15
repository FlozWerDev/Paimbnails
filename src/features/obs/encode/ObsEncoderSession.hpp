#pragma once

#include "../audio/ObsAudioEngine.hpp"
#include "../capture/ObsCapturePipeline.hpp"
#include "../core/ObsConfig.hpp"
#include "ObsReplayRing.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace paimon::obs {

struct EncoderProbeResult {
    bool ffmpegAvailable = false;
    std::string ffmpegPath;
    EncoderBackend bestDetected = EncoderBackend::MediaFoundation;
    std::vector<EncoderBackend> availableEncoders;
};

struct SessionStartRequest {
    bool record = false;
    bool stream = false;
    bool replay = false;
    int width = 0;
    int height = 0;
    std::filesystem::path recordOutputPath;
};

using ClipSavedCallback = std::function<void(bool success, std::filesystem::path finalPath, double durationSec)>;

// Manages SIMD RGBA->NV12 conversion, CFR frame pacing, FFmpeg multi-output
// tee pipeline (Recording + RTMP/SRT Streaming + fMP4 Replay Ring + Multi-track Audio),
// and native platform encoders (Windows Media Foundation, Android MediaCodec, Apple VideoToolbox).
class ObsEncoderSession {
public:
    ObsEncoderSession();
    ~ObsEncoderSession();

    ObsEncoderSession(ObsEncoderSession const&) = delete;
    ObsEncoderSession& operator=(ObsEncoderSession const&) = delete;

    // Probes FFmpeg & GPU encoders valid on this platform. Cached after first run.
    static EncoderProbeResult probeEncoders(bool forceRefresh = false);
    static bool isFfmpegInstalled();

    bool start(SessionStartRequest const& req, ObsConfig const& cfg, ObsAudioEngine& audio);
    void stop();
    void shutdown();

    void setPaused(bool paused);
    bool isPaused() const { return m_paused.load(std::memory_order_acquire); }
    bool isRunning() const { return m_running.load(std::memory_order_acquire); }

    bool isRecording() const { return m_recording.load(std::memory_order_acquire); }
    bool isStreaming() const { return m_streaming.load(std::memory_order_acquire); }
    bool isReplayActive() const { return m_replayActive.load(std::memory_order_acquire); }
    bool isReconnecting() const { return m_reconnecting.load(std::memory_order_acquire); }
    bool isUsingMfFallback() const { return m_usingMfFallback.load(std::memory_order_acquire); }
    bool consumeAutoLimitReached() { return m_autoLimitReached.exchange(false, std::memory_order_acq_rel); }

    int activeWidth() const { return m_encW; }
    int activeHeight() const { return m_encH; }
    int reconnectAttempts() const { return m_reconnectAttempts.load(std::memory_order_relaxed); }

    // Enqueue captured RGBA frame from GL thread (non-blocking; drops oldest if queue full).
    void pushVideoFrame(CapturedFrame&& frame);

    // Export a replay clip from the in-memory ring buffer without re-encoding.
    bool exportReplayClipAsync(
        std::filesystem::path const& destMp4,
        double lookbackSec,
        ClipSavedCallback onDone = nullptr
    );

    // Remux an MKV file to MP4 losslessly on a background worker.
    static void remuxMkvToMp4Async(std::filesystem::path const& mkvPath, bool deleteMkvOnSuccess = false);

    // Telemetry getters
    double recordElapsedSec() const;
    double streamElapsedSec() const;
    double replayBufferedSec() const;
    uint64_t replayRamBytes() const;
    float encodedFps() const { return m_encodedFps.load(std::memory_order_relaxed); }
    uint64_t encodedFrames() const { return m_encodedFrames.load(std::memory_order_relaxed); }
    uint64_t droppedFrames() const { return m_droppedFrames.load(std::memory_order_relaxed); }
    float encodeAvgMs() const { return m_encodeAvgMs.load(std::memory_order_relaxed); }
    float currentBitrateKbps() const { return m_currentBitrateKbps.load(std::memory_order_relaxed); }
    uint64_t outputBytes() const { return m_outputBytes.load(std::memory_order_relaxed); }
    std::string activeEncoderName() const;
    std::string lastError() const;
    std::filesystem::path currentRecordPath() const;

private:
    enum class BackendMode {
        None,
        FfmpegPipe,
        WinMediaFoundation,
        AndroidMediaCodec,
        AppleAssetWriter,
    };

    bool startFfmpegPipeline(SessionStartRequest const& req, ObsConfig const& cfg, EncoderProbeResult const& probe);
    void teardownFfmpegHandles();
    bool startMediaFoundationFallback(SessionStartRequest const& req, ObsConfig const& cfg);
    bool startAndroidEncoder(SessionStartRequest const& req, ObsConfig const& cfg);
    bool startAppleEncoder(SessionStartRequest const& req, ObsConfig const& cfg);

    bool tryReconnectStream();
    void videoWorkerLoop(ObsConfig cfg);
    void audioWorkerLoop(ObsAudioConsumer* consumer, ObsConfig cfg);
    void stdoutReplayReaderLoop();
    void stderrMonitorLoop();

    void convertRgbaToNv12(uint8_t const* rgba, int w, int h, uint8_t* nv12Out);
    void setLastError(std::string err);
    void setActiveCodecName(std::string name);

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopRequested{false};
    std::atomic<bool> m_paused{false};

    std::atomic<bool> m_recording{false};
    std::atomic<bool> m_streaming{false};
    std::atomic<bool> m_replayActive{false};
    std::atomic<bool> m_reconnecting{false};
    std::atomic<bool> m_usingMfFallback{false};
    std::atomic<bool> m_autoLimitReached{false};
    std::atomic<bool> m_ffmpegBroken{false};
    std::atomic<int> m_reconnectAttempts{0};

    BackendMode m_backendMode = BackendMode::None;
    ObsConfig m_cfg;
    SessionStartRequest m_req;
    int m_encW = 1920;
    int m_encH = 1080;
    bool m_multiTrackActive = false;

    mutable std::mutex m_metaMutex;
    std::filesystem::path m_recordPath;
    std::string m_activeCodecName = "auto";

    mutable std::mutex m_pauseMutex;
    std::chrono::steady_clock::time_point m_startTp{};
    std::chrono::steady_clock::time_point m_streamStartTp{};
    double m_pausedAccumSec = 0.0;
    std::chrono::steady_clock::time_point m_pauseBeginTp{};

    // Video queue
    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::deque<CapturedFrame> m_frameQueue;
    static constexpr size_t kMaxQueueFrames = 4;

    // Worker threads
    std::thread m_videoThread;
    std::thread m_audioThread;
    std::thread m_stdoutThread;
    std::thread m_stderrThread;
    ObsAudioEngine* m_audioEngine = nullptr;
    std::shared_ptr<ObsAudioConsumer> m_audioConsumer;

    ObsReplayRing m_replayRing;
    ObsEncodedPacketRing m_packetRing;

    // Stats
    std::atomic<float> m_encodedFps{0.f};
    std::atomic<uint64_t> m_encodedFrames{0};
    std::atomic<uint64_t> m_droppedFrames{0};
    std::atomic<float> m_encodeAvgMs{0.f};
    std::atomic<float> m_currentBitrateKbps{0.f};
    std::atomic<uint64_t> m_outputBytes{0};

    mutable std::mutex m_errMutex;
    std::string m_lastError;

    std::mutex m_pipeAudioMutex;
    std::mutex m_pipeVideoMutex;

#ifdef GEODE_IS_WINDOWS
    void* m_processHandle = nullptr; // HANDLE
    void* m_videoPipe = nullptr;     // HANDLE
    void* m_audioPipe = nullptr;     // HANDLE
    void* m_stdoutRead = nullptr;    // HANDLE
    void* m_stderrRead = nullptr;    // HANDLE
    void* m_mfState = nullptr;       // MediaFoundation internal state
    std::mutex m_mfMutex;
    std::atomic<bool> m_audioPipeConnected{false};
#elif defined(GEODE_IS_MACOS)
    int m_childPid = -1;
    int m_videoFd = -1;
    int m_audioFd = -1;
    int m_stdoutFd = -1;
    int m_stderrFd = -1;
    std::filesystem::path m_fifoDir;
    std::filesystem::path m_videoFifoPath;
    std::filesystem::path m_audioFifoPath;
#endif

    // Opaque native encoder holders (Android / Apple)
    struct NativeImpl;
    std::unique_ptr<NativeImpl> m_native;
};

} // namespace paimon::obs
