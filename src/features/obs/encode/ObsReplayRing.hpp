#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace paimon::obs {

struct ReplayFragment {
    double timestampSec = 0.0;
    std::vector<uint8_t> data; // complete moof + mdat pair (keyframe-aligned)
};

// In-memory fragmented-MP4 ring buffer for zero-reencode OBS Replay Buffer & Smart Clips.
// Consumes an fMP4 byte stream (ftyp + moov + rolling moof/mdat fragments), keeps the init
// header and retains fragments within maxDurationSec and maxBytes.
class ObsReplayRing {
public:
    void configure(double maxDurationSec, size_t maxBytes);
    void reset();

    // Feed arbitrary bytes from fMP4 pipe; parses complete MP4 boxes and stores fragments.
    void feedBytes(uint8_t const* data, size_t size, double timestampSec);

    bool hasInitSegment() const;
    double bufferedDurationSec() const;
    size_t bufferedBytes() const;
    size_t fragmentCount() const;

    // Build a self-contained fMP4 byte blob covering the last lookbackSec (or full ring if <= 0).
    std::vector<uint8_t> snapshot(double lookbackSec = 0.0) const;

private:
    void processIncomingBuffer(double timestampSec);
    void pruneLocked(double nowSec);

    mutable std::mutex m_mutex;
    double m_maxDurationSec = 45.0;
    size_t m_maxBytes = 192ull * 1024ull * 1024ull;

    std::vector<uint8_t> m_pending;
    std::vector<uint8_t> m_initSegment;
    std::vector<uint8_t> m_pendingMoof;
    std::deque<ReplayFragment> m_fragments;
    size_t m_totalFragmentBytes = 0;
};

struct EncodedPacket {
    bool isVideo = true;
    bool isKeyFrame = false;
    int64_t ptsUs = 0;
    std::vector<uint8_t> data;
};

struct EncodedReplaySnapshot {
    std::vector<uint8_t> videoCsd; // SPS/PPS or VPS/SPS/PPS
    std::vector<uint8_t> audioCsd; // AAC AudioSpecificConfig
    std::vector<EncodedPacket> packets;
    double durationSec = 0.0;
};

// In-memory H.264/HEVC + AAC encoded packet ring buffer for zero-reencode replay clips
// on platforms without FFmpeg pipes (e.g., Android MediaCodec).
class ObsEncodedPacketRing {
public:
    void configure(double maxDurationSec, size_t maxBytes);
    void reset();

    void setVideoCsd(uint8_t const* data, size_t size);
    void setAudioCsd(uint8_t const* data, size_t size);
    void pushPacket(bool isVideo, bool isKeyFrame, int64_t ptsUs, uint8_t const* data, size_t size);

    bool hasHeader() const;
    double bufferedDurationSec() const;
    size_t bufferedBytes() const;
    size_t packetCount() const;

    // Extracts packets covering the last lookbackSec, always starting on a video keyframe.
    EncodedReplaySnapshot snapshot(double lookbackSec = 0.0) const;

private:
    void pruneLocked();

    mutable std::mutex m_mutex;
    double m_maxDurationSec = 45.0;
    size_t m_maxBytes = 192ull * 1024ull * 1024ull;

    std::vector<uint8_t> m_videoCsd;
    std::vector<uint8_t> m_audioCsd;
    std::deque<EncodedPacket> m_packets;
    size_t m_totalBytes = 0;
};

} // namespace paimon::obs
