#include "DecoderNDK.hpp"

#if defined(USE_MEDIA_NDK)

#include <Geode/loader/Log.hpp>
#include <Geode/utils/general.hpp>
#include "../../utils/JoinWithWarning.hpp"
#include <libyuv/planar_functions.h>
#include <cstring>
#include <chrono>
#include <algorithm>
#include <array>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <thread>

namespace paimon {

namespace {

// aimagereader is api 24 but geode targets minsdk 23, so bind at runtime
// instead of link time.
struct ImageReaderApi {
    media_status_t (*newReader)(int32_t, int32_t, int32_t, int32_t, AImageReader**) = nullptr;
    void           (*deleteReader)(AImageReader*) = nullptr;
    media_status_t (*getWindow)(AImageReader*, ANativeWindow**) = nullptr;
    media_status_t (*acquireNext)(AImageReader*, AImage**) = nullptr;
    void           (*imageDelete)(AImage*) = nullptr;
    media_status_t (*planeData)(const AImage*, int, uint8_t**, int*) = nullptr;
    media_status_t (*planeRowStride)(const AImage*, int, int32_t*) = nullptr;
    media_status_t (*planePixelStride)(const AImage*, int, int32_t*) = nullptr;
    bool ok = false;
};

const ImageReaderApi& imageReaderApi() {
    static ImageReaderApi api = []() {
        ImageReaderApi a;
        void* lib = dlopen("libmediandk.so", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return a;
        auto sym = [lib](const char* name) { return dlsym(lib, name); };
        a.newReader        = reinterpret_cast<decltype(a.newReader)>(sym("AImageReader_new"));
        a.deleteReader     = reinterpret_cast<decltype(a.deleteReader)>(sym("AImageReader_delete"));
        a.getWindow        = reinterpret_cast<decltype(a.getWindow)>(sym("AImageReader_getWindow"));
        a.acquireNext      = reinterpret_cast<decltype(a.acquireNext)>(sym("AImageReader_acquireNextImage"));
        a.imageDelete      = reinterpret_cast<decltype(a.imageDelete)>(sym("AImage_delete"));
        a.planeData        = reinterpret_cast<decltype(a.planeData)>(sym("AImage_getPlaneData"));
        a.planeRowStride   = reinterpret_cast<decltype(a.planeRowStride)>(sym("AImage_getPlaneRowStride"));
        a.planePixelStride = reinterpret_cast<decltype(a.planePixelStride)>(sym("AImage_getPlanePixelStride"));
        a.ok = a.newReader && a.deleteReader && a.getWindow && a.acquireNext &&
               a.imageDelete && a.planeData && a.planeRowStride && a.planePixelStride;
        if (!a.ok) {
            geode::log::info("DecoderNDK: AImageReader unavailable, using raw output buffers");
        }
        return a;
    }();
    return api;
}

int setExtractorDataSource(AMediaExtractor* extractor, std::string const& path) {
    if (!extractor || path.empty()) return AMEDIA_ERROR_INVALID_PARAMETER;
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        struct stat st{};
        if (::fstat(fd, &st) == 0 && st.st_size > 0) {
            int rc = AMediaExtractor_setDataSourceFd(
                extractor, fd, 0, static_cast<off64_t>(st.st_size));
            ::close(fd);
            if (rc == AMEDIA_OK) return rc;
            geode::log::warn("DecoderNDK: setDataSourceFd failed ({}), trying path fallback", rc);
        } else {
            ::close(fd);
        }
    }
    return AMediaExtractor_setDataSource(extractor, path.c_str());
}

std::array<char const*, 2> softwareDecoderNamesForMime(std::string const& mime) {
    if (mime == "video/avc")            return {"c2.android.avc.decoder",   "OMX.google.h264.decoder"};
    if (mime == "video/hevc")           return {"c2.android.hevc.decoder",  "OMX.google.hevc.decoder"};
    if (mime == "video/x-vnd.on2.vp9")  return {"c2.android.vp9.decoder",   "OMX.google.vp9.decoder"};
    if (mime == "video/x-vnd.on2.vp8")  return {"c2.android.vp8.decoder",   "OMX.google.vp8.decoder"};
    if (mime == "video/av01")           return {"c2.android.av1.decoder",   "c2.android.av1-dav1d.decoder"};
    if (mime == "video/mp4v-es")        return {"c2.android.mpeg4.decoder", "OMX.google.mpeg4.decoder"};
    if (mime == "video/3gpp")           return {"c2.android.h263.decoder",  "OMX.google.h263.decoder"};
    return {nullptr, nullptr};
}

// pixel stride 2 means interleaved nv12 samples.
void copyChromaPlane(const uint8_t* src, int rowStride, int pixelStride,
                     uint8_t* dst, int dstStride, int w, int h) {
    if (pixelStride == 1) {
        for (int r = 0; r < h; ++r) {
            std::memcpy(dst + r * dstStride, src + static_cast<size_t>(r) * rowStride, w);
        }
        return;
    }
    for (int r = 0; r < h; ++r) {
        const uint8_t* srcRow = src + static_cast<size_t>(r) * rowStride;
        uint8_t* dstRow = dst + r * dstStride;
        for (int c = 0; c < w; ++c) {
            dstRow[c] = srcRow[c * pixelStride];
        }
    }
}

}

// local copies of omx color formats; the ndk header is not available everywhere.
static constexpr int kCF_YUV420Planar           = 19;   // omx_color_formatyuv420planar (i420)
static constexpr int kCF_YUV420SemiPlanar       = 21;   // omx_color_formatyuv420semiplanar (nv12)
static constexpr int kCF_YUV420PackedPlanar     = 20;   // omx_color_formatyuv420packedplanar
static constexpr int kCF_YUV420PackedSemiPlanar = 39;   // omx_color_formatyuv420packedsemiplanar
static constexpr int kCF_YUV420Flexible         = 0x7F420888; // color_formatyuv420flexible — semi-planar in practice
static constexpr int kCF_QCOM_YUV420SemiPlanar  = 0x7FA30C00; // qualcomm vendor nv12
static constexpr int kCF_QCOM_YUV420SP32m       = 0x7FA30C04; // qualcomm tiled
static constexpr int kCF_AndroidOpaque          = 0x7F000789; // not cpu-readable

static int getFormatInt32(AMediaFormat* fmt, const char* key, int fallback) {
    int32_t value = fallback;
    if (fmt) AMediaFormat_getInt32(fmt, key, &value);
    return static_cast<int>(value);
}

bool DecoderNDK::State::isSemiPlanar(int colorFormat) const {
    switch (colorFormat) {
        case kCF_YUV420SemiPlanar:
        case kCF_YUV420PackedSemiPlanar:
        case kCF_YUV420Flexible:
        case kCF_QCOM_YUV420SemiPlanar:
            return true;
        default:
            return false;
    }
}

bool DecoderNDK::State::isReadableColorFormat(int colorFormat) const {
    switch (colorFormat) {
        case kCF_YUV420Planar:
        case kCF_YUV420PackedPlanar:
        case kCF_YUV420SemiPlanar:
        case kCF_YUV420PackedSemiPlanar:
        case kCF_YUV420Flexible:
        case kCF_QCOM_YUV420SemiPlanar:
            return true;
        case kCF_QCOM_YUV420SP32m:  // tiled — not trivially readable
        case kCF_AndroidOpaque:     // opaque — would need gl reading
            return false;
        default:
            return false;
    }
}

void DecoderNDK::State::updateOutputFormat() {
    if (!m_codec) return;
    AMediaFormat* fmt = AMediaCodec_getOutputFormat(m_codec);
    if (!fmt) return;
    int fmtW = getFormatInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, m_width);
    int fmtH = getFormatInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, m_height);
    int cropL = std::max(0, getFormatInt32(fmt, "crop-left", 0));
    int cropT = std::max(0, getFormatInt32(fmt, "crop-top", 0));
    int rawStride = getFormatInt32(fmt, "stride", 0);
    int rawSlice = getFormatInt32(fmt, "slice-height", 0);
    m_outputStride = std::max({1, m_width, fmtW, rawStride});
    m_outputSliceHeight = std::max({1, m_height, fmtH, rawSlice});
    m_cropLeft = (cropL + m_width <= m_outputStride) ? cropL : 0;
    m_cropTop = (cropT + m_height <= m_outputSliceHeight) ? cropT : 0;
    int cf = getFormatInt32(fmt, "color-format", m_outputColorFormat);
    m_outputColorFormat = cf;
    m_outputFormatValid.store(true, std::memory_order_release);
    readColorAspects(fmt);

    geode::log::info("DecoderNDK: output format - {}x{} stride={} slice={} crop=({},{}) color-format=0x{:X}",
                     m_width, m_height, m_outputStride, m_outputSliceHeight,
                     m_cropLeft, m_cropTop, static_cast<unsigned>(cf));

    if (!isReadableColorFormat(cf)) {
        geode::log::warn("DecoderNDK: color-format 0x{:X} is not CPU-readable, "
                         "will attempt software decoder fallback", static_cast<unsigned>(cf));
    }
    AMediaFormat_delete(fmt);
}

DecoderNDK::State::~State() {
    if (m_codec) {
        // never stop an unstarted codec; crashes some mali/powervr drivers.
        if (m_codecStarted) {
            AMediaCodec_stop(m_codec);
        }
        AMediaCodec_delete(m_codec);
        m_codec = nullptr;
    }
    if (m_extractor) {
        AMediaExtractor_delete(m_extractor);
        m_extractor = nullptr;
    }
    releaseImageReader();
}

bool DecoderNDK::State::configureAndStartCodec(char const* codecName, bool setFlexibleColor, bool useImageReader) {
    if (!m_extractor || m_trackIdx < 0 || m_mime.empty()) return false;

    AMediaFormat* trackFmt = AMediaExtractor_getTrackFormat(m_extractor, m_trackIdx);
    if (!trackFmt) return false;

    AMediaCodec* codec = codecName
        ? AMediaCodec_createCodecByName(codecName)
        : AMediaCodec_createDecoderByType(m_mime.c_str());
    if (!codec) {
        AMediaFormat_delete(trackFmt);
        return false;
    }

    ANativeWindow* target = nullptr;
    if (useImageReader) {
        if (!setupImageReader()) {
            AMediaCodec_delete(codec);
            AMediaFormat_delete(trackFmt);
            return false;
        }
        target = m_readerWindow;
    } else if (setFlexibleColor) {
        // avoid opaque output: the raw-buffer path needs cpu-readable planes.
        AMediaFormat_setInt32(trackFmt, "color-format", kCF_YUV420Flexible);
    }

    media_status_t status = AMediaCodec_configure(codec, trackFmt, target, nullptr, 0);
    AMediaFormat_delete(trackFmt);

    if (status != AMEDIA_OK) {
        geode::log::warn("DecoderNDK: configure failed for '{}' (flex={} surface={} err={})",
                         codecName ? codecName : m_mime.c_str(),
                         setFlexibleColor, useImageReader, static_cast<int>(status));
        AMediaCodec_delete(codec);
        if (useImageReader) releaseImageReader();
        return false;
    }

    status = AMediaCodec_start(codec);
    if (status != AMEDIA_OK) {
        geode::log::warn("DecoderNDK: start failed for '{}' (flex={} surface={} err={})",
                         codecName ? codecName : m_mime.c_str(),
                         setFlexibleColor, useImageReader, static_cast<int>(status));
        // never stop an unstarted codec; crashes some mali/powervr drivers.
        AMediaCodec_delete(codec);
        if (useImageReader) releaseImageReader();
        return false;
    }

    m_codec = codec;
    m_codecConfigured = true;
    m_codecStarted = true;
    m_useImageReader = useImageReader;
    m_usingSoftwareDecoder = (codecName != nullptr);
    geode::log::info("DecoderNDK: started '{}' (flex={} surface={} mime={})",
                     codecName ? codecName : "default",
                     setFlexibleColor, useImageReader, m_mime);
    return true;
}

bool DecoderNDK::State::openBestCodec() {
    // Tier 1: default/HW decoder in ByteBuffer mode with COLOR_FormatYUV420Flexible.
    if (configureAndStartCodec(nullptr, true, false)) return true;

    // Tier 2: default/HW decoder in ByteBuffer mode without forcing color-format.
    if (configureAndStartCodec(nullptr, false, false)) return true;

    // Tier 3: CTS software decoders in ByteBuffer mode.
    for (char const* name : softwareDecoderNamesForMime(m_mime)) {
        if (!name) continue;
        if (configureAndStartCodec(name, true, false)) return true;
        if (configureAndStartCodec(name, false, false)) return true;
    }

    // Tier 4 (last resort): default decoder backed by AImageReader surface.
    if (configureAndStartCodec(nullptr, false, true)) return true;

    return false;
}

bool DecoderNDK::State::fallbackToSoftwareDecoder() {
    if (m_usingSoftwareDecoder || m_mime.empty() || !m_extractor) return false;

    if (m_codec) {
        if (m_codecStarted) {
            AMediaCodec_stop(m_codec);
        }
        AMediaCodec_delete(m_codec);
        m_codec = nullptr;
    }
    m_codecConfigured = false;
    m_codecStarted = false;
    releaseImageReader();

    AMediaExtractor_seekTo(m_extractor, 0, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);
    m_outputStride = m_width;
    m_outputSliceHeight = m_height;
    m_cropLeft = 0;
    m_cropTop = 0;
    m_outputColorFormat = 0;
    m_outputFormatValid.store(false, std::memory_order_release);

    for (char const* name : softwareDecoderNamesForMime(m_mime)) {
        if (!name) continue;
        if (configureAndStartCodec(name, true, false) ||
            configureAndStartCodec(name, false, false)) {
            geode::log::info("DecoderNDK: switched to software decoder '{}'", name);
            return true;
        }
    }

    geode::log::warn("DecoderNDK: no working software decoder found for {}", m_mime);
    return false;
}

bool DecoderNDK::open(const std::string& path) {
    closeInternal();
    auto st = std::make_shared<State>();

    st->m_extractor = AMediaExtractor_new();
    if (!st->m_extractor) {
        geode::log::warn("DecoderNDK: AMediaExtractor_new failed");
        return false;
    }

    int rc = setExtractorDataSource(st->m_extractor, path);
    if (rc != AMEDIA_OK) {
        geode::log::warn("DecoderNDK: setDataSource failed ({})", rc);
        return false;
    }

    if (!st->findVideoTrack()) {
        geode::log::warn("DecoderNDK: no video track found");
        return false;
    }

    AMediaFormat* trackFmt = AMediaExtractor_getTrackFormat(st->m_extractor, st->m_trackIdx);
    if (!trackFmt) {
        return false;
    }
    const char* mime = nullptr;
    AMediaFormat_getString(trackFmt, AMEDIAFORMAT_KEY_MIME, &mime);
    if (!mime) {
        AMediaFormat_delete(trackFmt);
        return false;
    }
    st->m_mime = mime;

    // static container metadata; read before trackfmt is deleted.
    st->m_rotation = ((getFormatInt32(trackFmt, "rotation-degrees", 0) % 360) + 360) % 360;
    st->readColorAspects(trackFmt);
    AMediaFormat_delete(trackFmt);

    if (!st->openBestCodec()) {
        geode::log::warn("DecoderNDK: all codec initialization tiers failed for {}", st->m_mime);
        return false;
    }

    AMediaExtractor_selectTrack(st->m_extractor, st->m_trackIdx);
    st->m_outputStride = st->m_width;
    st->m_outputSliceHeight = st->m_height;
    st->m_cropLeft = 0;
    st->m_cropTop = 0;
    st->m_outputColorFormat = 0;
    st->m_outputFormatValid.store(false, std::memory_order_release);

    if (!st->m_ring.init(st->m_width, st->m_height)) {
        return false;
    }

    // fresh state: decoding/finished/threadDone already idle.
    m_state = std::move(st);
    return true;
}

bool DecoderNDK::State::setupImageReader() {
    const auto& api = imageReaderApi();
    if (!api.ok || m_width <= 0 || m_height <= 0) return false;

    // four slots: enough for the codec to stay ahead without holding the ring.
    if (api.newReader(m_width, m_height, AIMAGE_FORMAT_YUV_420_888, 4, &m_imageReader) != AMEDIA_OK
        || !m_imageReader) {
        m_imageReader = nullptr;
        return false;
    }

    if (api.getWindow(m_imageReader, &m_readerWindow) != AMEDIA_OK || !m_readerWindow) {
        releaseImageReader();
        return false;
    }

    geode::log::info("DecoderNDK: using AImageReader ({}x{}, YUV_420_888)", m_width, m_height);
    return true;
}

void DecoderNDK::State::releaseImageReader() {
    const auto& api = imageReaderApi();
    if (m_imageReader && api.deleteReader) {
        api.deleteReader(m_imageReader);
    }
    m_imageReader = nullptr;
    m_readerWindow = nullptr;
    m_useImageReader = false;
}

bool DecoderNDK::State::drainImageReader(int64_t presentationTimeUs) {
    const auto& api = imageReaderApi();
    if (!m_imageReader) return false;

    AImage* image = nullptr;
    // the buffer lands a moment after releaseoutputbuffer; give it a few tries.
    for (int attempt = 0; attempt < 8 && !image; ++attempt) {
        if (api.acquireNext(m_imageReader, &image) == AMEDIA_OK && image) break;
        image = nullptr;
        if (!m_decoding.load(std::memory_order_relaxed)) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!image) return false;

    auto* slot = m_ring.nextWrite();
    if (!slot) {
        api.imageDelete(image);
        return false;
    }

    uint8_t* yData = nullptr;
    uint8_t* uData = nullptr;
    uint8_t* vData = nullptr;
    int yLen = 0, uLen = 0, vLen = 0;
    int32_t yRow = 0, uRow = 0, vRow = 0;
    int32_t uPix = 1, vPix = 1;

    bool ok = api.planeData(image, 0, &yData, &yLen) == AMEDIA_OK &&
              api.planeData(image, 1, &uData, &uLen) == AMEDIA_OK &&
              api.planeData(image, 2, &vData, &vLen) == AMEDIA_OK &&
              api.planeRowStride(image, 0, &yRow) == AMEDIA_OK &&
              api.planeRowStride(image, 1, &uRow) == AMEDIA_OK &&
              api.planeRowStride(image, 2, &vRow) == AMEDIA_OK &&
              api.planePixelStride(image, 1, &uPix) == AMEDIA_OK &&
              api.planePixelStride(image, 2, &vPix) == AMEDIA_OK;

    if (!ok || !yData || !uData || !vData) {
        api.imageDelete(image);
        return false;
    }

    int uvW = (m_width + 1) / 2;
    int uvH = (m_height + 1) / 2;

    auto validPlane = [](int length, int rowStride, int pixelStride, int width, int height) {
        if (length <= 0 || rowStride <= 0 || pixelStride <= 0 || width <= 0 || height <= 0) return false;
        auto rowBytes = static_cast<int64_t>(width - 1) * pixelStride + 1;
        auto required = static_cast<int64_t>(height - 1) * rowStride + rowBytes;
        return rowBytes <= rowStride && required <= length;
    };
    if (!validPlane(yLen, yRow, 1, m_width, m_height)
        || !validPlane(uLen, uRow, uPix, uvW, uvH)
        || !validPlane(vLen, vRow, vPix, uvW, uvH)) {
        api.imageDelete(image);
        return false;
    }

    for (int r = 0; r < m_height; ++r) {
        std::memcpy(slot->planeY + r * slot->strideY,
                    yData + static_cast<size_t>(r) * yRow, m_width);
    }

    // nv12-backed images expose v as u+1 in one buffer; libyuv splits that fast.
    if (uPix == 2 && vPix == 2 && uRow == vRow && vData == uData + 1
        && static_cast<int64_t>(uvH - 1) * uRow + static_cast<int64_t>(uvW) * 2 <= uLen) {
        libyuv::SplitUVPlane(uData, uRow,
                             slot->planeCb, slot->strideCb,
                             slot->planeCr, slot->strideCr,
                             uvW, uvH);
    } else {
        copyChromaPlane(uData, uRow, uPix, slot->planeCb, slot->strideCb, uvW, uvH);
        copyChromaPlane(vData, vRow, vPix, slot->planeCr, slot->strideCr, uvW, uvH);
    }

    slot->pts = static_cast<double>(presentationTimeUs) / 1000000.0;
    m_ring.commitWrite();
    api.imageDelete(image);
    return true;
}

bool DecoderNDK::State::findVideoTrack() {
    size_t numTracks = AMediaExtractor_getTrackCount(m_extractor);
    for (size_t i = 0; i < numTracks; ++i) {
        AMediaFormat* fmt = AMediaExtractor_getTrackFormat(m_extractor, i);
        if (!fmt) continue;
        const char* mime = nullptr;
        AMediaFormat_getString(fmt, AMEDIAFORMAT_KEY_MIME, &mime);
        if (mime && (strncmp(mime, "video/", 6) == 0)) {
            m_trackIdx = static_cast<int>(i);

            int32_t w = 0, h = 0;
            AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, &w);
            AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, &h);
            m_width = w;
            m_height = h;

            int64_t dur = 0;
            AMediaFormat_getInt64(fmt, AMEDIAFORMAT_KEY_DURATION, &dur);
            m_duration = static_cast<double>(dur) / 1000000.0;

            AMediaFormat_delete(fmt);
            return true;
        }
        AMediaFormat_delete(fmt);
    }
    return false;
}

void DecoderNDK::startDecoding() {
    auto st = m_state;
    if (!st || !st->m_codec || !st->m_codecStarted) return;
    if (st->m_decoding.load(std::memory_order_relaxed)) return;
    // never run two workers on one state: an orphan detached by a
    // timed-out stop still owns this state until it exits.
    if (!st->m_threadDone.load(std::memory_order_acquire)) {
        geode::log::warn("DecoderNDK: previous worker still draining, start deferred");
        return;
    }
    st->m_decoding.store(true, std::memory_order_relaxed);
    st->m_finished.store(false, std::memory_order_relaxed);
    st->m_threadDone.store(false, std::memory_order_release);
    m_thread = std::thread([st] { st->decodeLoop(); });
}

void DecoderNDK::stopDecoding() {
    auto st = m_state;
    if (!st) {
        if (m_thread.joinable()) m_thread.join();
        return;
    }
    st->m_decoding.store(false, std::memory_order_relaxed);
    st->m_ring.wakeAll();
    // input/output dequeues use 5ms timeouts and drainImageReader re-checks
    // the stop flag, so no read depends on an infinite network stall; the
    // bounded join below detaches instead of hanging the owner.
    if (m_thread.joinable()) {
        paimon::joinOrDetachWithWarning(m_thread, std::chrono::seconds(3), "DecoderNDK", [&] {
            return st->m_threadDone.load(std::memory_order_acquire);
        });
    }
}

void DecoderNDK::State::decodeLoop() {
    // every exit path below signals threadDone, bounding the join in
    // stopDecoding(); the stop flag also gates each dequeue/read below.
    ThreadExitSignal exitSignal(m_threadDone);
    geode::utils::thread::setName("PaimonDecodeNDK");
    static constexpr uint32_t kFlagCodecConfig = 2;
    bool inputDone = false;
    bool pendingLoopFlush = false;
    bool loggedSmallBuf = false;
    int frameCount = 0;
    int skippedBeforeFormat = 0;
    int imageReaderFailures = 0;

    auto resetForFallback = [&]() {
        inputDone = false;
        pendingLoopFlush = false;
        loggedSmallBuf = false;
        skippedBeforeFormat = 0;
        imageReaderFailures = 0;
    };

    while (m_decoding.load(std::memory_order_relaxed)) {
        if (pendingLoopFlush) {
            AMediaCodec_flush(m_codec);
            pendingLoopFlush = false;
        }
        if (!inputDone) {
            ssize_t inputIdx = AMediaCodec_dequeueInputBuffer(m_codec, 5000);
            if (inputIdx >= 0) {
                size_t bufSize = 0;
                uint8_t* inputBuf = AMediaCodec_getInputBuffer(m_codec, inputIdx, &bufSize);
                if (inputBuf) {
                    int sampleSize = AMediaExtractor_readSampleData(m_extractor, inputBuf, bufSize);
                    if (sampleSize < 0 && m_looping.load(std::memory_order_relaxed) && frameCount > 0) {
                        // rewind instead of draining; pts restarts at 0.
                        AMediaExtractor_seekTo(m_extractor, 0, AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);
                        AMediaCodec_queueInputBuffer(m_codec, inputIdx, 0, 0, 0, 0);
                        pendingLoopFlush = true;
                        continue;
                    }
                    if (sampleSize < 0) {
                        AMediaCodec_queueInputBuffer(m_codec, inputIdx, 0, 0, 0,
                                                     AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                        inputDone = true;
                    } else {
                        int64_t presentationTimeUs = AMediaExtractor_getSampleTime(m_extractor);
                        AMediaCodec_queueInputBuffer(m_codec, inputIdx, 0,
                                                     sampleSize, presentationTimeUs, 0);
                        AMediaExtractor_advance(m_extractor);
                    }
                }
            } else if (inputIdx < -3) {
                geode::log::warn("DecoderNDK: dequeueInputBuffer fatal error ({})", inputIdx);
                if (frameCount == 0 && fallbackToSoftwareDecoder()) {
                    resetForFallback();
                    continue;
                }
                m_finished.store(true, std::memory_order_release);
                break;
            }
        }

        if (m_ring.isFull()) {
            m_ring.waitForWritable(50, &m_decoding);
            continue;
        }

        AMediaCodecBufferInfo info;
        ssize_t outputIdx = AMediaCodec_dequeueOutputBuffer(m_codec, &info, 5000);

        if (outputIdx >= 0) {
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                m_finished.store(true, std::memory_order_release);
                break;
            }

            if ((info.flags & kFlagCodecConfig) != 0) {
                AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                continue;
            }

            if (m_useImageReader) {
                int64_t pts = info.presentationTimeUs;
                AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, true);
                if (drainImageReader(pts)) {
                    imageReaderFailures = 0;
                    ++frameCount;
                    if (frameCount == 1) {
                        geode::log::info("DecoderNDK: first frame via AImageReader ({}x{})",
                                         m_width, m_height);
                    }
                } else {
                    ++imageReaderFailures;
                    if (frameCount == 0 && imageReaderFailures >= 5 && fallbackToSoftwareDecoder()) {
                        resetForFallback();
                        continue;
                    }
                }
                continue;
            }

            // do not touch buffers until the output layout is known.
            if (!m_outputFormatValid.load(std::memory_order_acquire)) {
                ++skippedBeforeFormat;
                // some drivers omit info_output_format_changed; query after a few buffers.
                if (skippedBeforeFormat >= 3) {
                    geode::log::info("DecoderNDK: no FORMAT_CHANGED after {} buffers, "
                                     "force-querying output format", skippedBeforeFormat);
                    updateOutputFormat();
                    if (!m_outputFormatValid.load(std::memory_order_acquire)) {
                        AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                        if (frameCount == 0 && fallbackToSoftwareDecoder()) {
                            resetForFallback();
                            continue;
                        }
                        geode::log::warn("DecoderNDK: forced format query still invalid, aborting");
                        m_finished.store(true, std::memory_order_release);
                        break;
                    }
                } else {
                    AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                    continue;
                }
            }

            if (!isReadableColorFormat(m_outputColorFormat)) {
                geode::log::warn("DecoderNDK: unreadable color-format 0x{:X}, stopping",
                                 static_cast<unsigned>(m_outputColorFormat));
                AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                if (frameCount == 0 && fallbackToSoftwareDecoder()) {
                    resetForFallback();
                    continue;
                }
                m_finished.store(true, std::memory_order_release);
                break;
            }

            // older ndk versions return an invalid capacity; bufferinfo.size/offset bound the payload.
            size_t reportedCapacity = 0;
            uint8_t* rawOutBuf = AMediaCodec_getOutputBuffer(m_codec, outputIdx, &reportedCapacity);
            size_t const outOffset = info.offset > 0 ? static_cast<size_t>(info.offset) : 0;
            size_t outSize = info.size > 0 ? static_cast<size_t>(info.size) : 0;
            if (!rawOutBuf || outSize == 0 || info.offset < 0) {
                AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                continue;
            }
            if (reportedCapacity > 0) {
                if (outOffset >= reportedCapacity) {
                    AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                    continue;
                }
                outSize = std::min(outSize, reportedCapacity - outOffset);
            }
            uint8_t* outBuf = rawOutBuf + outOffset;

            auto* slot = m_ring.nextWrite();
            if (!slot) {
                AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                m_ring.waitForWritable(50, &m_decoding);
                continue;
            }

            int stride = std::max(m_width, m_outputStride);
            int cropX = (m_cropLeft >= 0 && m_cropLeft + m_width <= stride) ? m_cropLeft : 0;
            int sliceHeight = std::max(m_height, m_outputSliceHeight);
            int cropY = (m_cropTop >= 0 && m_cropTop + m_height <= sliceHeight) ? m_cropTop : 0;
            int uvH = (m_height + 1) / 2;
            int uvW = (m_width + 1) / 2;
            int cropUvX = cropX / 2;
            int cropUvY = cropY / 2;
            bool semiPlanar = isSemiPlanar(m_outputColorFormat);

            auto computeLayout = [&](int sh, uint64_t& yPlaneBytes, uint64_t& minYBytes,
                                     uint64_t& neededSemi, uint64_t& planarUvStride,
                                     uint64_t& planarUvRows, uint64_t& neededPlanar) {
                yPlaneBytes = static_cast<uint64_t>(stride) * static_cast<uint64_t>(sh);
                minYBytes = static_cast<uint64_t>(stride) * static_cast<uint64_t>(cropY + m_height - 1)
                          + static_cast<uint64_t>(cropX + m_width);
                neededSemi = yPlaneBytes
                           + static_cast<uint64_t>(stride) * static_cast<uint64_t>(cropUvY + uvH - 1)
                           + static_cast<uint64_t>(cropUvX + uvW) * 2;
                planarUvStride = (static_cast<uint64_t>(stride) + 1) / 2;
                planarUvRows = (static_cast<uint64_t>(sh) + 1) / 2;
                neededPlanar = yPlaneBytes
                             + planarUvStride * (planarUvRows + static_cast<uint64_t>(cropUvY + uvH - 1))
                             + static_cast<uint64_t>(cropUvX + uvW);
            };

            uint64_t yPlaneBytes = 0, minYBytes = 0, neededSemi = 0;
            uint64_t planarUvStride = 0, planarUvRows = 0, neededPlanar = 0;
            computeLayout(sliceHeight, yPlaneBytes, minYBytes, neededSemi,
                          planarUvStride, planarUvRows, neededPlanar);

            // some drivers over-report slice-height on compact output buffers.
            uint64_t const minNeeded = semiPlanar ? std::min(neededSemi, neededPlanar) : neededPlanar;
            if (outSize < minNeeded && sliceHeight > m_height + cropY) {
                int compactSlice = m_height + cropY;
                uint64_t cY = 0, cMinY = 0, cSemi = 0, cUvS = 0, cUvR = 0, cPlanar = 0;
                computeLayout(compactSlice, cY, cMinY, cSemi, cUvS, cUvR, cPlanar);
                if (outSize >= (semiPlanar ? std::min(cSemi, cPlanar) : cPlanar)) {
                    sliceHeight = compactSlice;
                    yPlaneBytes = cY;
                    minYBytes = cMinY;
                    neededSemi = cSemi;
                    planarUvStride = cUvS;
                    planarUvRows = cUvR;
                    neededPlanar = cPlanar;
                }
            }

            if (outSize < minYBytes) {
                if (!loggedSmallBuf) {
                    loggedSmallBuf = true;
                    geode::log::warn("DecoderNDK: output buffer too small ({} < {})",
                                     outSize, minYBytes);
                }
                AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                continue;
            }

            // some samsung/mali drivers report semi-planar for planar-sized buffers.
            if (semiPlanar && outSize < neededSemi && outSize >= neededPlanar) {
                semiPlanar = false;
            }

            if (cropX == 0 && cropY == 0 && slot->strideY == stride) {
                std::memcpy(slot->planeY, outBuf, static_cast<size_t>(stride) * m_height);
            } else {
                for (int r = 0; r < m_height; ++r) {
                    std::memcpy(slot->planeY + r * slot->strideY,
                                outBuf + static_cast<size_t>(cropY + r) * stride + cropX,
                                m_width);
                }
            }

            if (semiPlanar && stride >= (cropUvX + uvW) * 2 && outSize >= neededSemi) {
                const uint8_t* uvStart = outBuf
                    + static_cast<size_t>(yPlaneBytes + static_cast<uint64_t>(cropUvY) * stride
                                          + static_cast<uint64_t>(cropUvX) * 2);
                libyuv::SplitUVPlane(uvStart, stride,
                                     slot->planeCb, slot->strideCb,
                                     slot->planeCr, slot->strideCr,
                                     uvW, uvH);
            } else if (!semiPlanar && planarUvStride >= static_cast<uint64_t>(cropUvX + uvW)
                       && outSize >= neededPlanar) {
                // planar formats use i420 order (y, cb, cr).
                const uint8_t* uStart = outBuf + static_cast<size_t>(yPlaneBytes);
                const uint8_t* vStart = uStart + static_cast<size_t>(planarUvStride * planarUvRows);
                for (int r = 0; r < uvH; ++r) {
                    size_t const uvOff = static_cast<size_t>(
                        static_cast<uint64_t>(cropUvY + r) * planarUvStride + cropUvX);
                    std::memcpy(slot->planeCb + r * slot->strideCb, uStart + uvOff, uvW);
                    std::memcpy(slot->planeCr + r * slot->strideCr, vStart + uvOff, uvW);
                }
            } else {
                if (!loggedSmallBuf) {
                    loggedSmallBuf = true;
                    geode::log::warn("DecoderNDK: chroma plane out of bounds (outSize={} semi={} neededSemi={} neededPlanar={})",
                                     outSize, semiPlanar, neededSemi, neededPlanar);
                }
                AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
                continue;
            }

            slot->pts = static_cast<double>(info.presentationTimeUs) / 1000000.0;
            m_ring.commitWrite();
            ++frameCount;
            if (frameCount == 1) {
                geode::log::info("DecoderNDK: first frame decoded ({}x{}, color-format=0x{:X}, layout={})",
                                 m_width, m_height, static_cast<unsigned>(m_outputColorFormat),
                                 semiPlanar ? "semi-planar" : "planar");
            }

            AMediaCodec_releaseOutputBuffer(m_codec, outputIdx, false);
        } else if (outputIdx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            updateOutputFormat();
        } else if (outputIdx < -3) {
            geode::log::warn("DecoderNDK: dequeueOutputBuffer fatal error ({})", outputIdx);
            if (frameCount == 0 && fallbackToSoftwareDecoder()) {
                resetForFallback();
                continue;
            }
            m_finished.store(true, std::memory_order_release);
            break;
        }
    }
}

void DecoderNDK::seekTo(double seconds) {
    auto st = m_state;
    if (!st || !st->m_extractor) return;
    bool wasDecoding = st->m_decoding.load(std::memory_order_relaxed);
    stopDecoding();
    // an orphan detached by a timed-out stop still owns codec/extractor.
    if (!st->m_threadDone.load(std::memory_order_acquire)) {
        geode::log::warn("DecoderNDK: orphan worker still owns codec, seek skipped");
        return;
    }

    while (st->m_ring.nextRead()) st->m_ring.commitRead();

    AMediaExtractor_seekTo(st->m_extractor,
                           static_cast<int64_t>(seconds * 1000000.0),
                           AMEDIAEXTRACTOR_SEEK_CLOSEST_SYNC);

    if (st->m_codec && st->m_codecStarted) {
        AMediaCodec_flush(st->m_codec);
    }
    st->m_finished.store(false, std::memory_order_relaxed);

    if (wasDecoding) startDecoding();
}

bool DecoderNDK::skipFrame() {
    auto st = m_state;
    return st ? st->m_ring.skipRead() : false;
}

double DecoderNDK::getDuration() const {
    auto st = m_state;
    return st ? st->m_duration : 0.0;
}
int DecoderNDK::getWidth()  const {
    auto st = m_state;
    return st ? st->m_width : 0;
}
int DecoderNDK::getHeight() const {
    auto st = m_state;
    return st ? st->m_height : 0;
}

void DecoderNDK::State::readColorAspects(AMediaFormat* fmt) {
    // mediaformat values also work with ndk headers for older api levels.
    switch (getFormatInt32(fmt, "color-standard", 0)) {
        case 1:         m_colorMatrix = VideoColorMatrix::BT709; break;
        case 2: case 4: m_colorMatrix = VideoColorMatrix::BT601; break;
        default: break;
    }
    switch (getFormatInt32(fmt, "color-range", 0)) {
        case 1: m_fullRange = true;  break;
        case 2: m_fullRange = false; break;
        default: break;
    }
}
bool DecoderNDK::isFinished() const {
    auto st = m_state;
    return st ? st->m_finished.load(std::memory_order_acquire) : false;
}

double DecoderNDK::peekNextPTS() const {
    auto st = m_state;
    return st ? st->m_ring.peekNextPTS() : DBL_MAX;
}

double DecoderNDK::peekSecondPTS() const {
    auto st = m_state;
    return st ? st->m_ring.peekSecondPTS() : DBL_MAX;
}

const VideoFrame* DecoderNDK::peekFrame() {
    auto st = m_state;
    return st ? st->m_ring.peekRead() : nullptr;
}

void DecoderNDK::releaseFrame() {
    auto st = m_state;
    if (st && st->m_ring.peekRead()) st->m_ring.commitRead();
}

void DecoderNDK::closeInternal() {
    stopDecoding();
    // codec + extractor + ring live in State: a detached orphan keeps its
    // copy alive until it exits, so this never frees memory it still uses.
    m_state.reset();
}

}

#endif
