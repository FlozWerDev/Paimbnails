#include "ObsEncoderAndroid.hpp"

#ifdef GEODE_IS_ANDROID

#include "../../../utils/FilesystemPath.hpp"
#include <Geode/loader/Log.hpp>
#include <libyuv/convert.h>
#include <libyuv/convert_from_argb.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>

#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

using namespace geode::prelude;

namespace paimon::obs {

namespace {

constexpr int32_t kColorFormatYUV420Planar = 19;     // I420
constexpr int32_t kColorFormatYUV420SemiPlanar = 21; // NV12
constexpr uint32_t kFlagKeyFrame = 1;
constexpr uint32_t kFlagCodecConfig = 2;
constexpr uint32_t kFlagEos = 4;

std::vector<uint8_t> extractCsdFromFormat(AMediaFormat* fmt) {
    std::vector<uint8_t> out;
    if (!fmt) return out;
    void* d0 = nullptr;
    size_t s0 = 0;
    if (AMediaFormat_getBuffer(fmt, "csd-0", &d0, &s0) && d0 && s0 > 0) {
        auto const* b = static_cast<uint8_t const*>(d0);
        out.insert(out.end(), b, b + s0);
    }
    void* d1 = nullptr;
    size_t s1 = 0;
    if (AMediaFormat_getBuffer(fmt, "csd-1", &d1, &s1) && d1 && s1 > 0) {
        auto const* b = static_cast<uint8_t const*>(d1);
        out.insert(out.end(), b, b + s1);
    }
    return out;
}

} // namespace

ObsEncoderAndroid::~ObsEncoderAndroid() {
    stop();
}

std::string ObsEncoderAndroid::lastError() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastError;
}

uint64_t ObsEncoderAndroid::outputBytes() const {
    if (m_wantRecord && !m_recordPath.empty()) {
        std::error_code ec;
        auto sz = std::filesystem::file_size(m_recordPath, ec);
        if (!ec) return static_cast<uint64_t>(sz);
    }
    return m_encodedBytes.load(std::memory_order_relaxed);
}

bool ObsEncoderAndroid::start(
    std::filesystem::path const& recordPath,
    int width,
    int height,
    int fps,
    int bitrateKbps,
    int audioBitrateKbps,
    int keyframeIntervalSec,
    bool useHevc,
    ObsEncodedPacketRing* replayRing
) {
    stop();
    std::lock_guard<std::mutex> lock(m_mutex);

    m_lastError.clear();
    m_recordPath = recordPath;
    m_wantRecord = !recordPath.empty();
    m_replayRing = replayRing;
    m_width = width;
    m_height = height;
    m_useHevc = useHevc;
    m_videoTrackIdx = -1;
    m_audioTrackIdx = -1;
    m_muxerStarted = false;
    m_pendingMux.clear();
    m_encodedBytes.store(0, std::memory_order_relaxed);

    char const* videoMime = useHevc ? "video/hevc" : "video/avc";
    auto* vCodec = AMediaCodec_createEncoderByType(videoMime);
    if (!vCodec && useHevc) {
        useHevc = false;
        m_useHevc = false;
        videoMime = "video/avc";
        vCodec = AMediaCodec_createEncoderByType(videoMime);
    }
    if (!vCodec) {
        m_lastError = "Android MediaCodec video encoder unavailable";
        return false;
    }

    auto configureVideo = [&](int32_t colorFmt) -> bool {
        AMediaFormat* vFmt = AMediaFormat_new();
        if (!vFmt) return false;
        AMediaFormat_setString(vFmt, AMEDIAFORMAT_KEY_MIME, videoMime);
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_WIDTH, width);
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_HEIGHT, height);
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_BIT_RATE, std::max(500, bitrateKbps) * 1000);
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_FRAME_RATE, std::max(15, fps));
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, std::clamp(keyframeIntervalSec, 1, 10));
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, colorFmt);
        media_status_t st = AMediaCodec_configure(vCodec, vFmt, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
        AMediaFormat_delete(vFmt);
        return st == AMEDIA_OK;
    };

    if (configureVideo(kColorFormatYUV420SemiPlanar)) {
        m_useI420 = false;
    } else if (configureVideo(kColorFormatYUV420Planar)) {
        m_useI420 = true;
    } else {
        AMediaCodec_delete(vCodec);
        m_lastError = "MediaCodec configure failed for NV12 & I420";
        return false;
    }

    if (AMediaCodec_start(vCodec) != AMEDIA_OK) {
        AMediaCodec_delete(vCodec);
        m_lastError = "MediaCodec video start failed";
        return false;
    }
    m_videoCodec = vCodec;

    // Configure AAC audio encoder
    auto* aCodec = AMediaCodec_createEncoderByType("audio/mp4a-latm");
    if (aCodec) {
        AMediaFormat* aFmt = AMediaFormat_new();
        AMediaFormat_setString(aFmt, AMEDIAFORMAT_KEY_MIME, "audio/mp4a-latm");
        AMediaFormat_setInt32(aFmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, 48000);
        AMediaFormat_setInt32(aFmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, 2);
        AMediaFormat_setInt32(aFmt, AMEDIAFORMAT_KEY_BIT_RATE, std::clamp(audioBitrateKbps, 64, 320) * 1000);
        AMediaFormat_setInt32(aFmt, AMEDIAFORMAT_KEY_AAC_PROFILE, 2); // AAC-LC
        AMediaFormat_setInt32(aFmt, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, 16384);
        if (AMediaCodec_configure(aCodec, aFmt, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE) == AMEDIA_OK &&
            AMediaCodec_start(aCodec) == AMEDIA_OK) {
            m_audioCodec = aCodec;
            m_hasAudio = true;
        } else {
            AMediaCodec_delete(aCodec);
            m_hasAudio = false;
        }
        AMediaFormat_delete(aFmt);
    }

    if (m_wantRecord) {
        std::error_code ec;
        std::filesystem::create_directories(m_recordPath.parent_path(), ec);
        m_fd = ::open(m_recordPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (m_fd < 0) {
            AMediaCodec_stop(static_cast<AMediaCodec*>(m_videoCodec));
            AMediaCodec_delete(static_cast<AMediaCodec*>(m_videoCodec));
            m_videoCodec = nullptr;
            if (m_audioCodec) {
                AMediaCodec_stop(static_cast<AMediaCodec*>(m_audioCodec));
                AMediaCodec_delete(static_cast<AMediaCodec*>(m_audioCodec));
                m_audioCodec = nullptr;
            }
            m_lastError = "Failed to open Android recording file";
            return false;
        }
        m_muxer = AMediaMuxer_new(m_fd, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4);
        if (!m_muxer) {
            ::close(m_fd);
            m_fd = -1;
            AMediaCodec_stop(static_cast<AMediaCodec*>(m_videoCodec));
            AMediaCodec_delete(static_cast<AMediaCodec*>(m_videoCodec));
            m_videoCodec = nullptr;
            if (m_audioCodec) {
                AMediaCodec_stop(static_cast<AMediaCodec*>(m_audioCodec));
                AMediaCodec_delete(static_cast<AMediaCodec*>(m_audioCodec));
                m_audioCodec = nullptr;
            }
            m_lastError = "AMediaMuxer_new failed";
            return false;
        }
    }

    m_yuvScratch.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 3 / 2);
    m_active = true;
    return true;
}

void ObsEncoderAndroid::tryStartMuxerLocked() {
    if (!m_wantRecord || !m_muxer || m_muxerStarted) return;
    if (m_videoTrackIdx < 0) return;
    if (m_hasAudio && m_audioTrackIdx < 0) return;

    auto* mux = static_cast<AMediaMuxer*>(m_muxer);
    if (AMediaMuxer_start(mux) == AMEDIA_OK) {
        m_muxerStarted = true;
        for (auto const& pkt : m_pendingMux) {
            writePacketToMuxerLocked(pkt.isVideo, pkt.isKey, pkt.ptsUs, pkt.data.data(), pkt.data.size());
        }
        m_pendingMux.clear();
    }
}

void ObsEncoderAndroid::writePacketToMuxerLocked(
    bool isVideo,
    bool isKey,
    int64_t ptsUs,
    uint8_t const* data,
    size_t size
) {
    if (!m_wantRecord || !m_muxer || !data || size == 0) return;
    if (!m_muxerStarted) {
        if (m_pendingMux.size() < 240) {
            PendingMuxPkt p;
            p.isVideo = isVideo;
            p.isKey = isKey;
            p.ptsUs = ptsUs;
            p.data.assign(data, data + size);
            m_pendingMux.push_back(std::move(p));
        }
        return;
    }

    ssize_t const track = isVideo ? m_videoTrackIdx : m_audioTrackIdx;
    if (track < 0) return;
    AMediaCodecBufferInfo info{};
    info.offset = 0;
    info.size = static_cast<int32_t>(size);
    info.presentationTimeUs = ptsUs;
    info.flags = isKey ? kFlagKeyFrame : 0;
    AMediaMuxer_writeSampleData(static_cast<AMediaMuxer*>(m_muxer), static_cast<size_t>(track), data, &info);
}

bool ObsEncoderAndroid::pushVideoRgba(uint8_t const* rgba, int width, int height, int64_t ptsUs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_active || !m_videoCodec || !rgba || width != m_width || height != m_height) return false;

    size_t const yPlaneSize = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (m_yuvScratch.size() < yPlaneSize * 3 / 2) m_yuvScratch.resize(yPlaneSize * 3 / 2);

    if (m_useI420) {
        size_t const uvStride = static_cast<size_t>(width) / 2;
        size_t const uPlaneSize = yPlaneSize / 4;
        uint8_t* dstY = m_yuvScratch.data();
        uint8_t* dstU = dstY + yPlaneSize;
        uint8_t* dstV = dstU + uPlaneSize;
        libyuv::ABGRToI420(rgba, width * 4, dstY, width, dstU, static_cast<int>(uvStride), dstV, static_cast<int>(uvStride), width, height);
    } else {
        uint8_t* dstY = m_yuvScratch.data();
        uint8_t* dstUV = dstY + yPlaneSize;
        libyuv::ABGRToNV12(rgba, width * 4, dstY, width, dstUV, width, width, height);
    }

    auto* codec = static_cast<AMediaCodec*>(m_videoCodec);
    ssize_t const inIdx = AMediaCodec_dequeueInputBuffer(codec, 8000);
    if (inIdx >= 0) {
        size_t cap = 0;
        uint8_t* inBuf = AMediaCodec_getInputBuffer(codec, static_cast<size_t>(inIdx), &cap);
        size_t const needed = yPlaneSize * 3 / 2;
        if (inBuf && cap >= needed) {
            std::memcpy(inBuf, m_yuvScratch.data(), needed);
            AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(inIdx), 0, needed, static_cast<uint64_t>(std::max<int64_t>(0, ptsUs)), 0);
        } else {
            AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(inIdx), 0, 0, 0, 0);
        }
    }

    drainVideoLocked(false);
    return true;
}

bool ObsEncoderAndroid::pushAudioFloat(float const* interleavedStereo, size_t frames, int64_t ptsUs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_active || !m_audioCodec || !interleavedStereo || frames == 0) return false;

    m_pcmScratch.resize(frames * 2);
    for (size_t i = 0; i < frames * 2; ++i) {
        float s = std::clamp(interleavedStereo[i], -1.f, 1.f);
        m_pcmScratch[i] = static_cast<int16_t>(s * 32767.f);
    }

    auto* codec = static_cast<AMediaCodec*>(m_audioCodec);
    size_t offsetBytes = 0;
    size_t const totalBytes = frames * 4;
    uint8_t const* srcBytes = reinterpret_cast<uint8_t const*>(m_pcmScratch.data());

    while (offsetBytes < totalBytes) {
        ssize_t const inIdx = AMediaCodec_dequeueInputBuffer(codec, 4000);
        if (inIdx < 0) break;
        size_t cap = 0;
        uint8_t* inBuf = AMediaCodec_getInputBuffer(codec, static_cast<size_t>(inIdx), &cap);
        if (!inBuf || cap == 0) {
            AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(inIdx), 0, 0, 0, 0);
            break;
        }
        size_t const chunk = std::min(totalBytes - offsetBytes, cap);
        size_t const chunkFrames = chunk / 4;
        if (chunkFrames == 0) {
            AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(inIdx), 0, 0, 0, 0);
            break;
        }
        size_t const alignedBytes = chunkFrames * 4;
        int64_t const chunkPts = ptsUs + static_cast<int64_t>((offsetBytes / 4) * 1'000'000LL / 48000LL);
        std::memcpy(inBuf, srcBytes + offsetBytes, alignedBytes);
        AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(inIdx), 0, alignedBytes, static_cast<uint64_t>(std::max<int64_t>(0, chunkPts)), 0);
        offsetBytes += alignedBytes;
    }

    drainAudioLocked(false);
    return true;
}

void ObsEncoderAndroid::drainVideoLocked(bool eos) {
    if (!m_videoCodec) return;
    auto* codec = static_cast<AMediaCodec*>(m_videoCodec);
    AMediaCodecBufferInfo info{};
    int const maxIter = eos ? 128 : 16;
    int emptyTries = 0;
    for (int iter = 0; iter < maxIter; ++iter) {
        ssize_t const outIdx = AMediaCodec_dequeueOutputBuffer(codec, &info, eos ? 10000 : 0);
        if (outIdx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            emptyTries = 0;
            AMediaFormat* fmt = AMediaCodec_getOutputFormat(codec);
            if (fmt) {
                auto csd = extractCsdFromFormat(fmt);
                if (m_replayRing && !csd.empty()) {
                    m_replayRing->setVideoCsd(csd.data(), csd.size());
                }
                if (m_wantRecord && m_muxer && m_videoTrackIdx < 0) {
                    m_videoTrackIdx = AMediaMuxer_addTrack(static_cast<AMediaMuxer*>(m_muxer), fmt);
                    tryStartMuxerLocked();
                }
                AMediaFormat_delete(fmt);
            }
            continue;
        }
        if (outIdx == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            if (!eos || ++emptyTries >= 12) break;
            continue;
        }
        if (outIdx == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
        if (outIdx < 0) break;
        emptyTries = 0;

        size_t bufSize = 0;
        uint8_t* buf = AMediaCodec_getOutputBuffer(codec, static_cast<size_t>(outIdx), &bufSize);
        if (buf && info.offset >= 0 && info.size > 0 &&
            static_cast<size_t>(info.offset) <= bufSize &&
            static_cast<size_t>(info.size) <= bufSize - static_cast<size_t>(info.offset)) {
            uint8_t const* ptr = buf + info.offset;
            size_t const len = static_cast<size_t>(info.size);
            if (info.flags & kFlagCodecConfig) {
                if (m_replayRing) m_replayRing->setVideoCsd(ptr, len);
            } else {
                bool const isKey = (info.flags & kFlagKeyFrame) != 0;
                m_encodedBytes.fetch_add(len, std::memory_order_relaxed);
                if (m_replayRing) {
                    m_replayRing->pushPacket(true, isKey, info.presentationTimeUs, ptr, len);
                }
                if (m_wantRecord) {
                    writePacketToMuxerLocked(true, isKey, info.presentationTimeUs, ptr, len);
                }
            }
        }

        bool const gotEos = (info.flags & kFlagEos) != 0;
        AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(outIdx), false);
        if (gotEos) break;
    }
}

void ObsEncoderAndroid::drainAudioLocked(bool eos) {
    if (!m_audioCodec) return;
    auto* codec = static_cast<AMediaCodec*>(m_audioCodec);
    AMediaCodecBufferInfo info{};
    int const maxIter = eos ? 128 : 16;
    int emptyTries = 0;
    for (int iter = 0; iter < maxIter; ++iter) {
        ssize_t const outIdx = AMediaCodec_dequeueOutputBuffer(codec, &info, eos ? 10000 : 0);
        if (outIdx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            emptyTries = 0;
            AMediaFormat* fmt = AMediaCodec_getOutputFormat(codec);
            if (fmt) {
                auto csd = extractCsdFromFormat(fmt);
                if (m_replayRing && !csd.empty()) {
                    m_replayRing->setAudioCsd(csd.data(), csd.size());
                }
                if (m_wantRecord && m_muxer && m_audioTrackIdx < 0) {
                    m_audioTrackIdx = AMediaMuxer_addTrack(static_cast<AMediaMuxer*>(m_muxer), fmt);
                    tryStartMuxerLocked();
                }
                AMediaFormat_delete(fmt);
            }
            continue;
        }
        if (outIdx == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            if (!eos || ++emptyTries >= 12) break;
            continue;
        }
        if (outIdx == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
        if (outIdx < 0) break;
        emptyTries = 0;

        size_t bufSize = 0;
        uint8_t* buf = AMediaCodec_getOutputBuffer(codec, static_cast<size_t>(outIdx), &bufSize);
        if (buf && info.offset >= 0 && info.size > 0 &&
            static_cast<size_t>(info.offset) <= bufSize &&
            static_cast<size_t>(info.size) <= bufSize - static_cast<size_t>(info.offset)) {
            uint8_t const* ptr = buf + info.offset;
            size_t const len = static_cast<size_t>(info.size);
            if (info.flags & kFlagCodecConfig) {
                if (m_replayRing) m_replayRing->setAudioCsd(ptr, len);
            } else {
                m_encodedBytes.fetch_add(len, std::memory_order_relaxed);
                if (m_replayRing) {
                    m_replayRing->pushPacket(false, false, info.presentationTimeUs, ptr, len);
                }
                if (m_wantRecord) {
                    writePacketToMuxerLocked(false, false, info.presentationTimeUs, ptr, len);
                }
            }
        }

        bool const gotEos = (info.flags & kFlagEos) != 0;
        AMediaCodec_releaseOutputBuffer(codec, static_cast<size_t>(outIdx), false);
        if (gotEos) break;
    }
}

void ObsEncoderAndroid::stop() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_active && !m_videoCodec && !m_audioCodec && !m_muxer && m_fd < 0) return;
    m_active = false;

    if (m_videoCodec) {
        auto* codec = static_cast<AMediaCodec*>(m_videoCodec);
        ssize_t inIdx = AMediaCodec_dequeueInputBuffer(codec, 10000);
        bool const eosQueued = inIdx >= 0 &&
            AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(inIdx), 0, 0, 0, kFlagEos) == AMEDIA_OK;
        drainVideoLocked(eosQueued);
        AMediaCodec_stop(codec);
        AMediaCodec_delete(codec);
        m_videoCodec = nullptr;
    }

    if (m_audioCodec) {
        auto* codec = static_cast<AMediaCodec*>(m_audioCodec);
        ssize_t inIdx = AMediaCodec_dequeueInputBuffer(codec, 10000);
        bool const eosQueued = inIdx >= 0 &&
            AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(inIdx), 0, 0, 0, kFlagEos) == AMEDIA_OK;
        drainAudioLocked(eosQueued);
        AMediaCodec_stop(codec);
        AMediaCodec_delete(codec);
        m_audioCodec = nullptr;
    }

    if (m_muxer) {
        auto* mux = static_cast<AMediaMuxer*>(m_muxer);
        if (m_muxerStarted) {
            AMediaMuxer_stop(mux);
        }
        AMediaMuxer_delete(mux);
        m_muxer = nullptr;
    }
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
    }
    m_muxerStarted = false;
    m_pendingMux.clear();
}

bool ObsEncoderAndroid::exportReplayClip(
    EncodedReplaySnapshot const& snap,
    std::filesystem::path const& destMp4,
    int width,
    int height,
    bool useHevc
) {
    if (snap.videoCsd.empty() || snap.packets.empty()) return false;

    std::error_code ec;
    std::filesystem::create_directories(destMp4.parent_path(), ec);
    auto tmpPath = destMp4;
    tmpPath.replace_extension(".tmp_clip.mp4");

    int fd = ::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;

    AMediaMuxer* mux = AMediaMuxer_new(fd, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4);
    if (!mux) {
        ::close(fd);
        return false;
    }

    AMediaFormat* vFmt = AMediaFormat_new();
    AMediaFormat_setString(vFmt, AMEDIAFORMAT_KEY_MIME, useHevc ? "video/hevc" : "video/avc");
    AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_WIDTH, std::max(320, width));
    AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_HEIGHT, std::max(240, height));
    AMediaFormat_setBuffer(vFmt, "csd-0", snap.videoCsd.data(), snap.videoCsd.size());
    ssize_t vTrack = AMediaMuxer_addTrack(mux, vFmt);
    AMediaFormat_delete(vFmt);

    ssize_t aTrack = -1;
    if (!snap.audioCsd.empty()) {
        AMediaFormat* aFmt = AMediaFormat_new();
        AMediaFormat_setString(aFmt, AMEDIAFORMAT_KEY_MIME, "audio/mp4a-latm");
        AMediaFormat_setInt32(aFmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, 48000);
        AMediaFormat_setInt32(aFmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, 2);
        AMediaFormat_setBuffer(aFmt, "csd-0", snap.audioCsd.data(), snap.audioCsd.size());
        aTrack = AMediaMuxer_addTrack(mux, aFmt);
        AMediaFormat_delete(aFmt);
    }

    if (vTrack < 0 || AMediaMuxer_start(mux) != AMEDIA_OK) {
        AMediaMuxer_delete(mux);
        ::close(fd);
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    for (auto const& pkt : snap.packets) {
        if (pkt.data.empty()) continue;
        ssize_t tr = pkt.isVideo ? vTrack : aTrack;
        if (tr < 0) continue;
        AMediaCodecBufferInfo info{};
        info.offset = 0;
        info.size = static_cast<int32_t>(pkt.data.size());
        info.presentationTimeUs = pkt.ptsUs;
        info.flags = pkt.isKeyFrame ? kFlagKeyFrame : 0;
        AMediaMuxer_writeSampleData(mux, static_cast<size_t>(tr), pkt.data.data(), &info);
    }

    bool ok = (AMediaMuxer_stop(mux) == AMEDIA_OK);
    AMediaMuxer_delete(mux);
    ::close(fd);

    if (ok) {
        std::filesystem::rename(tmpPath, destMp4, ec);
        ok = !ec;
    }
    if (!ok) {
        std::filesystem::remove(tmpPath, ec);
    }
    return ok;
}

} // namespace paimon::obs

#endif // GEODE_IS_ANDROID
