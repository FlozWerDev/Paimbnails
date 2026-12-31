#pragma once

#include "ObsReplayRing.hpp"
#include "ObsRtmpStream.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace paimon::obs {

struct AndroidVideoConfig {
    int width = 0;
    int height = 0;
    int fps = 0;
    int bitrateKbps = 0;
    bool hevc = false;
    bool found = false;
};

// Native Android MediaCodec (H.264/HEVC + AAC) + MediaMuxer encoder supporting
// simultaneous MP4 recording and in-RAM packet ring for zero-reencode Smart Clips.
class ObsEncoderAndroid {
public:
    ObsEncoderAndroid() = default;
    ~ObsEncoderAndroid();

    ObsEncoderAndroid(ObsEncoderAndroid const&) = delete;
    ObsEncoderAndroid& operator=(ObsEncoderAndroid const&) = delete;

    bool start(
        std::filesystem::path const& recordPath, // empty if replay-only
        int width,
        int height,
        int fps,
        int bitrateKbps,
        int audioBitrateKbps,
        int keyframeIntervalSec,
        bool useHevc,
        ObsEncodedPacketRing* replayRing,
        std::string const& rtmpUrl = {},
        std::string const& rtmpKey = {},
        bool rtmpAutoReconnect = true,
        int rtmpMaxRetries = 5
    );

    static AndroidVideoConfig probeVideoConfig(
        int desiredWidth,
        int desiredHeight,
        int desiredFps,
        int desiredBitrateKbps,
        bool allowHevc
    );

    static void convertRgbaToYuv(uint8_t const* rgba, int width, int height, bool planar, uint8_t* out);

    bool pushVideoNv12(uint8_t const* nv12, int width, int height, int64_t ptsUs);
    bool pushAudioFloat(float const* interleavedStereo, size_t frames, int64_t ptsUs);
    void stopRtmp();
    void stop();

    uint64_t outputBytes() const;
    std::string lastError() const;
    bool isRtmpReconnecting() const;
    int rtmpReconnectAttempts() const;
    std::string streamError() const;
    bool isUsingI420() const { return m_useI420; }

    // Zero-reencode mux of an encoded replay snapshot into a standalone MP4 file.
    static bool exportReplayClip(
        EncodedReplaySnapshot const& snap,
        std::filesystem::path const& destMp4,
        int width,
        int height,
        bool useHevc
    );

private:
    struct PendingMuxPkt {
        bool isVideo = true;
        bool isKey = false;
        int64_t ptsUs = 0;
        std::vector<uint8_t> data;
    };

    void drainVideoLocked(bool eos);
    void drainAudioLocked(bool eos);
    void tryStartMuxerLocked();
    void writePacketToMuxerLocked(bool isVideo, bool isKey, int64_t ptsUs, uint8_t const* data, size_t size);

    void* m_videoCodec = nullptr; // AMediaCodec*
    void* m_audioCodec = nullptr; // AMediaCodec*
    void* m_muxer = nullptr;      // AMediaMuxer*
    int m_fd = -1;

    std::ptrdiff_t m_videoTrackIdx = -1;
    std::ptrdiff_t m_audioTrackIdx = -1;
    bool m_muxerStarted = false;
    bool m_wantRecord = false;
    bool m_hasAudio = false;
    bool m_useI420 = false;
    bool m_useHevc = false;

    int m_width = 0;
    int m_height = 0;
    std::filesystem::path m_recordPath;
    ObsEncodedPacketRing* m_replayRing = nullptr;

    std::vector<int16_t> m_pcmScratch;
    std::vector<PendingMuxPkt> m_pendingMux;
    std::vector<uint8_t> m_streamScratch;
    std::unique_ptr<ObsRtmpStream> m_rtmp;
    mutable std::mutex m_rtmpMutex;
    bool m_wantStream = false;

    std::atomic<uint64_t> m_encodedBytes{0};
    mutable std::mutex m_mutex;
    std::string m_lastError;
    bool m_active = false;
};

} // namespace paimon::obs
