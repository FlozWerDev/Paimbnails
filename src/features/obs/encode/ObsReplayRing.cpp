#include "ObsReplayRing.hpp"

#include <algorithm>
#include <cstring>

namespace paimon::obs {

namespace {

constexpr uint64_t kMaxValidBoxBytes = 256ull * 1024ull * 1024ull;

inline uint32_t readBE32(uint8_t const* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

inline uint64_t readBE64(uint8_t const* p) {
    return (static_cast<uint64_t>(readBE32(p)) << 32) |
           static_cast<uint64_t>(readBE32(p + 4));
}

inline bool boxTypeIs(uint8_t const* typePtr, char const fourcc[5]) {
    return std::memcmp(typePtr, fourcc, 4) == 0;
}

} // namespace

// ---------------------------------------------------------------------------
// ObsReplayRing (fMP4)
// ---------------------------------------------------------------------------

void ObsReplayRing::configure(double maxDurationSec, size_t maxBytes) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_maxDurationSec = std::max(5.0, maxDurationSec);
    m_maxBytes = std::max<size_t>(16ull * 1024ull * 1024ull, maxBytes);
}

void ObsReplayRing::reset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.clear();
    m_initSegment.clear();
    m_pendingMoof.clear();
    m_fragments.clear();
    m_totalFragmentBytes = 0;
}

void ObsReplayRing::feedBytes(uint8_t const* data, size_t size, double timestampSec) {
    if (!data || size == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pending.insert(m_pending.end(), data, data + size);
    processIncomingBuffer(timestampSec);
}

void ObsReplayRing::processIncomingBuffer(double timestampSec) {
    size_t offset = 0;
    while (m_pending.size() - offset >= 8) {
        uint8_t const* ptr = m_pending.data() + offset;
        uint64_t boxSize = readBE32(ptr);
        uint64_t headerSize = 8;
        if (boxSize == 1) {
            if (m_pending.size() - offset < 16) break;
            boxSize = readBE64(ptr + 8);
            headerSize = 16;
        } else if (boxSize == 0) {
            break;
        }

        if (boxSize < headerSize || boxSize > kMaxValidBoxBytes) {
            // Corrupt stream framing; discard pending to avoid OOM/infinite loop.
            m_pending.clear();
            return;
        }
        if (m_pending.size() - offset < boxSize) {
            break; // Need more bytes
        }

        uint8_t const* typePtr = ptr + 4;
        if (boxTypeIs(typePtr, "ftyp") || boxTypeIs(typePtr, "moov")) {
            m_initSegment.insert(m_initSegment.end(), ptr, ptr + boxSize);
        } else if (boxTypeIs(typePtr, "moof")) {
            m_pendingMoof.assign(ptr, ptr + boxSize);
        } else if (boxTypeIs(typePtr, "mdat")) {
            if (!m_pendingMoof.empty()) {
                ReplayFragment frag;
                frag.timestampSec = timestampSec;
                frag.data.reserve(m_pendingMoof.size() + static_cast<size_t>(boxSize));
                frag.data.insert(frag.data.end(), m_pendingMoof.begin(), m_pendingMoof.end());
                frag.data.insert(frag.data.end(), ptr, ptr + boxSize);
                m_pendingMoof.clear();

                m_totalFragmentBytes += frag.data.size();
                m_fragments.push_back(std::move(frag));
                pruneLocked(timestampSec);
            }
        } else if (boxTypeIs(typePtr, "styp")) {
            // Segment type header can precede moof; harmless to ignore or keep before init.
            if (m_fragments.empty() && m_pendingMoof.empty()) {
                m_initSegment.insert(m_initSegment.end(), ptr, ptr + boxSize);
            }
        } else {
            if (m_fragments.empty() && m_pendingMoof.empty()) {
                m_initSegment.insert(m_initSegment.end(), ptr, ptr + boxSize);
            }
        }

        offset += static_cast<size_t>(boxSize);
    }

    if (offset > 0) {
        m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<ptrdiff_t>(offset));
    }
}

void ObsReplayRing::pruneLocked(double nowSec) {
    while (m_fragments.size() > 1) {
        bool const tooOld = (nowSec - m_fragments.front().timestampSec) > m_maxDurationSec;
        bool const tooBig = (m_totalFragmentBytes + m_initSegment.size()) > m_maxBytes;
        if (!tooOld && !tooBig) break;
        m_totalFragmentBytes -= m_fragments.front().data.size();
        m_fragments.pop_front();
    }
}

bool ObsReplayRing::hasInitSegment() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_initSegment.empty();
}

double ObsReplayRing::bufferedDurationSec() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fragments.size() < 2) return m_fragments.empty() ? 0.0 : 1.0;
    return std::max(0.0, m_fragments.back().timestampSec - m_fragments.front().timestampSec);
}

size_t ObsReplayRing::bufferedBytes() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_initSegment.size() + m_totalFragmentBytes;
}

size_t ObsReplayRing::fragmentCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_fragments.size();
}

std::vector<uint8_t> ObsReplayRing::snapshot(double lookbackSec) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_initSegment.empty() || m_fragments.empty()) return {};

    double const latest = m_fragments.back().timestampSec;
    size_t startIdx = 0;
    if (lookbackSec > 0.0) {
        double const cutoff = latest - lookbackSec;
        while (startIdx + 1 < m_fragments.size() && m_fragments[startIdx].timestampSec < cutoff) {
            ++startIdx;
        }
    }

    size_t totalBytes = m_initSegment.size();
    for (size_t i = startIdx; i < m_fragments.size(); ++i) {
        totalBytes += m_fragments[i].data.size();
    }

    std::vector<uint8_t> out;
    out.reserve(totalBytes);
    out.insert(out.end(), m_initSegment.begin(), m_initSegment.end());
    for (size_t i = startIdx; i < m_fragments.size(); ++i) {
        out.insert(out.end(), m_fragments[i].data.begin(), m_fragments[i].data.end());
    }
    return out;
}

// ---------------------------------------------------------------------------
// ObsEncodedPacketRing (H.264/HEVC + AAC packets)
// ---------------------------------------------------------------------------

void ObsEncodedPacketRing::configure(double maxDurationSec, size_t maxBytes) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_maxDurationSec = std::max(5.0, maxDurationSec);
    m_maxBytes = std::max<size_t>(16ull * 1024ull * 1024ull, maxBytes);
}

void ObsEncodedPacketRing::reset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_videoCsd.clear();
    m_audioCsd.clear();
    m_packets.clear();
    m_totalBytes = 0;
}

void ObsEncodedPacketRing::setVideoCsd(uint8_t const* data, size_t size) {
    if (!data || size == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_videoCsd.assign(data, data + size);
}

void ObsEncodedPacketRing::setAudioCsd(uint8_t const* data, size_t size) {
    if (!data || size == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_audioCsd.assign(data, data + size);
}

void ObsEncodedPacketRing::pushPacket(bool isVideo, bool isKeyFrame, int64_t ptsUs, uint8_t const* data, size_t size) {
    if (!data || size == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    EncodedPacket pkt;
    pkt.isVideo = isVideo;
    pkt.isKeyFrame = isKeyFrame;
    pkt.ptsUs = ptsUs;
    pkt.data.assign(data, data + size);
    m_totalBytes += pkt.data.size();
    m_packets.push_back(std::move(pkt));
    pruneLocked();
}

void ObsEncodedPacketRing::pruneLocked() {
    if (m_packets.size() < 2) return;
    int64_t const latestPts = m_packets.back().ptsUs;
    int64_t const maxDurUs = static_cast<int64_t>(m_maxDurationSec * 1'000'000.0);

    auto needsPrune = [&]() -> bool {
        if (m_packets.size() < 2) return false;
        bool const tooOld = (latestPts - m_packets.front().ptsUs) > maxDurUs;
        bool const tooBig = (m_totalBytes + m_videoCsd.size() + m_audioCsd.size()) > m_maxBytes;
        return tooOld || tooBig;
    };

    while (needsPrune()) {
        // Find the NEXT video keyframe after index 0 so we drop an entire GOP cleanly.
        size_t nextKey = 0;
        for (size_t i = 1; i < m_packets.size(); ++i) {
            if (m_packets[i].isVideo && m_packets[i].isKeyFrame) {
                nextKey = i;
                break;
            }
        }
        if (nextKey == 0) {
            // Only one GOP in ring; only drop front if over byte cap.
            if ((m_totalBytes + m_videoCsd.size() + m_audioCsd.size()) <= m_maxBytes) break;
            m_totalBytes -= m_packets.front().data.size();
            m_packets.pop_front();
        } else {
            for (size_t k = 0; k < nextKey; ++k) {
                m_totalBytes -= m_packets.front().data.size();
                m_packets.pop_front();
            }
        }
    }
}

bool ObsEncodedPacketRing::hasHeader() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_videoCsd.empty();
}

double ObsEncodedPacketRing::bufferedDurationSec() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_packets.size() < 2) return 0.0;
    return std::max(0.0, static_cast<double>(m_packets.back().ptsUs - m_packets.front().ptsUs) / 1'000'000.0);
}

size_t ObsEncodedPacketRing::bufferedBytes() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_videoCsd.size() + m_audioCsd.size() + m_totalBytes;
}

size_t ObsEncodedPacketRing::packetCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_packets.size();
}

EncodedReplaySnapshot ObsEncodedPacketRing::snapshot(double lookbackSec) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    EncodedReplaySnapshot snap;
    if (m_videoCsd.empty() || m_packets.empty()) return snap;

    int64_t const latestPts = m_packets.back().ptsUs;
    int64_t const cutoffPts = (lookbackSec > 0.0)
        ? (latestPts - static_cast<int64_t>(lookbackSec * 1'000'000.0))
        : m_packets.front().ptsUs;

    // Choose the latest video keyframe at or before cutoffPts (or the earliest keyframe if none).
    size_t startIdx = m_packets.size();
    size_t earliestKey = m_packets.size();
    for (size_t i = 0; i < m_packets.size(); ++i) {
        if (m_packets[i].isVideo && m_packets[i].isKeyFrame) {
            if (earliestKey == m_packets.size()) earliestKey = i;
            if (m_packets[i].ptsUs <= cutoffPts) {
                startIdx = i;
            }
        }
    }
    if (startIdx == m_packets.size()) startIdx = earliestKey;
    if (startIdx == m_packets.size()) return snap;

    snap.videoCsd = m_videoCsd;
    snap.audioCsd = m_audioCsd;
    snap.packets.reserve(m_packets.size() - startIdx);
    int64_t const basePts = m_packets[startIdx].ptsUs;
    for (size_t i = startIdx; i < m_packets.size(); ++i) {
        EncodedPacket pkt = m_packets[i];
        pkt.ptsUs = std::max<int64_t>(0, pkt.ptsUs - basePts);
        snap.packets.push_back(std::move(pkt));
    }
    if (!snap.packets.empty()) {
        snap.durationSec = static_cast<double>(snap.packets.back().ptsUs) / 1'000'000.0;
    }
    return snap;
}

} // namespace paimon::obs
