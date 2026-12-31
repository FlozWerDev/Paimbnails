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
#include <cctype>
#include <chrono>
#include <cstring>
#include <dlfcn.h>
#include <sys/system_properties.h>
#include <utility>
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

std::vector<uint8_t> extractCsdBuffer(AMediaFormat* fmt, char const* key) {
    std::vector<uint8_t> out;
    if (!fmt || !key) return out;
    void* data = nullptr;
    size_t size = 0;
    if (AMediaFormat_getBuffer(fmt, key, &data, &size) && data && size > 0) {
        auto const* bytes = static_cast<uint8_t const*>(data);
        out.insert(out.end(), bytes, bytes + size);
    }
    return out;
}

std::vector<std::pair<size_t, size_t>> splitNalRanges(uint8_t const* data, size_t size) {
    std::vector<std::pair<size_t, size_t>> ranges;
    if (!data || size == 0) return ranges;
    bool atStart = (size >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1) ||
                   (size >= 3 && data[0] == 0 && data[1] == 0 && data[2] == 1);
    if (!atStart) {
        ranges.emplace_back(size_t(0), size);
        return ranges;
    }
    size_t i = 0;
    size_t start = size;
    bool found = false;
    while (i + 2 < size) {
        bool sc4 = i + 3 < size && data[i] == 0 && data[i + 1] == 0 &&
                   data[i + 2] == 0 && data[i + 3] == 1;
        bool sc3 = !sc4 && data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1;
        if (sc4 || sc3) {
            if (found && start < i) ranges.emplace_back(start, i);
            i += sc4 ? 4 : 3;
            start = i;
            found = true;
            continue;
        }
        ++i;
    }
    if (!found) {
        ranges.emplace_back(size_t(0), size);
    } else if (start < size) {
        ranges.emplace_back(start, size);
    }
    return ranges;
}

void appendBe16(std::vector<uint8_t>& out, size_t value) {
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(value & 0xFF));
}

std::vector<uint8_t> buildAvcConfigRecord(
    std::vector<uint8_t> const& csd0,
    std::vector<uint8_t> const& csd1,
    std::vector<uint8_t> const& combined
) {
    std::vector<uint8_t> sps;
    std::vector<uint8_t> pps;
    auto collect = [&](std::vector<uint8_t> const& blob) {
        if (blob.empty()) return;
        auto ranges = splitNalRanges(blob.data(), blob.size());
        for (auto const& range : ranges) {
            if (range.second <= range.first) continue;
            uint8_t type = blob[range.first] & 0x1F;
            if (type == 7 && sps.empty()) {
                sps.assign(blob.begin() + static_cast<ptrdiff_t>(range.first),
                           blob.begin() + static_cast<ptrdiff_t>(range.second));
            } else if (type == 8 && pps.empty()) {
                pps.assign(blob.begin() + static_cast<ptrdiff_t>(range.first),
                           blob.begin() + static_cast<ptrdiff_t>(range.second));
            }
        }
    };
    collect(csd0);
    collect(csd1);
    if (sps.empty() || pps.empty()) {
        sps.clear();
        pps.clear();
        collect(combined);
    }
    if (sps.size() < 4 || pps.empty()) {
        if (combined.size() >= 7 && combined[0] == 1) return combined;
        return {};
    }
    std::vector<uint8_t> record;
    record.reserve(sps.size() + pps.size() + 16);
    record.push_back(1);
    record.push_back(sps[1]);
    record.push_back(sps[2]);
    record.push_back(sps[3]);
    record.push_back(0xFF);
    record.push_back(0xE1);
    appendBe16(record, sps.size());
    record.insert(record.end(), sps.begin(), sps.end());
    record.push_back(1);
    appendBe16(record, pps.size());
    record.insert(record.end(), pps.begin(), pps.end());
    uint8_t profile = sps[1];
    if (profile == 100 || profile == 110 || profile == 122 || profile == 144) {
        record.push_back(0xFD);
        record.push_back(0xF8);
        record.push_back(0xF8);
        record.push_back(0x00);
    }
    return record;
}

std::vector<uint8_t> buildAvccAccessUnit(uint8_t const* data, size_t size) {
    std::vector<uint8_t> out;
    if (!data || size == 0) return out;
    auto ranges = splitNalRanges(data, size);
    if (ranges.size() == 1 && ranges[0].first == 0 && ranges[0].second == size) {
        out.assign(data, data + size);
        return out;
    }
    out.reserve(size + ranges.size() * 4);
    for (auto const& range : ranges) {
        if (range.second <= range.first) continue;
        uint8_t type = data[range.first] & 0x1F;
        if (type == 7 || type == 8 || type == 9) continue;
        size_t len = range.second - range.first;
        out.push_back(static_cast<uint8_t>((len >> 24) & 0xFF));
        out.push_back(static_cast<uint8_t>((len >> 16) & 0xFF));
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        out.push_back(static_cast<uint8_t>(len & 0xFF));
        out.insert(out.end(), data + range.first, data + range.second);
    }
    return out;
}

void applyVideoFormatTuning(AMediaFormat* fmt, int fps, bool streaming) {
    AMediaFormat_setInt32(fmt, "operating-rate", std::clamp(fps, 15, 120));
    AMediaFormat_setInt32(fmt, "priority", 0);
    AMediaFormat_setInt32(fmt, "max-b-frames", 0);
    if (streaming) {
        AMediaFormat_setInt32(fmt, "bitrate-mode", 2);
    }
}

std::string codecComponentName(AMediaCodec* codec) {
    using GetNameFn = media_status_t (*)(AMediaCodec*, char**);
    using ReleaseNameFn = void (*)(AMediaCodec*, char*);
    static auto getName = reinterpret_cast<GetNameFn>(dlsym(RTLD_DEFAULT, "AMediaCodec_getName"));
    static auto releaseName = reinterpret_cast<ReleaseNameFn>(dlsym(RTLD_DEFAULT, "AMediaCodec_releaseName"));
    if (!codec || !getName) return {};
    char* raw = nullptr;
    if (getName(codec, &raw) != AMEDIA_OK || !raw) return {};
    std::string name(raw);
    if (releaseName) releaseName(codec, raw);
    return name;
}

bool isSoftwareVideoEncoderName(std::string const& name) {
    if (name.empty()) return false;
    std::string lower = name;
    for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    static constexpr char const* kMarkers[] = {
        "c2.android.",
        "c2.google.",
        "omx.google.",
        "omx.ffmpeg.",
        ".sw.",
        "software",
    };
    for (char const* marker : kMarkers) {
        if (lower.find(marker) != std::string::npos) return true;
    }
    return false;
}

bool runningOnAndroidEmulator() {
    static bool const emulator = [] {
        auto isEnabled = [](char const* key) {
            char value[PROP_VALUE_MAX] = {};
            int const len = __system_property_get(key, value);
            if (len <= 0) return false;
            return !(len == 1 && (value[0] == '0' || value[0] == ' '));
        };
        return isEnabled("ro.kernel.qemu") || isEnabled("ro.boot.qemu");
    }();
    return emulator;
}

bool softwareEncoderBudgetAllows(int width, int height, int fps) {
    long long const pixelRate = static_cast<long long>(width) * height * fps;
    long long const budget = runningOnAndroidEmulator()
        ? 1920LL * 1080LL * 60LL
        : 1280LL * 720LL * 30LL;
    return pixelRate <= budget;
}

bool configureVideoFormat(
    AMediaCodec* codec,
    char const* mime,
    int width,
    int height,
    int fps,
    int bitrateKbps,
    int keyframeIntervalSec,
    int32_t colorFmt,
    bool applyTuning = true
) {
    AMediaFormat* fmt = AMediaFormat_new();
    if (!fmt) return false;
    AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, width);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, height);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_BIT_RATE, std::clamp(bitrateKbps, 200, 80000) * 1000);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_FRAME_RATE, std::clamp(fps, 15, 120));
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, std::clamp(keyframeIntervalSec, 1, 10));
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, colorFmt);
    if (applyTuning) applyVideoFormatTuning(fmt, fps, false);
    media_status_t status = AMediaCodec_configure(codec, fmt, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaFormat_delete(fmt);
    return status == AMEDIA_OK;
}

bool probeOneVideo(int width, int height, int fps, int bitrateKbps, bool hevc) {
    char const* mime = hevc ? "video/hevc" : "video/avc";
    AMediaCodec* codec = AMediaCodec_createEncoderByType(mime);
    if (!codec) return false;

    std::string const component = codecComponentName(codec);
    if (isSoftwareVideoEncoderName(component)) {
        if (hevc || !softwareEncoderBudgetAllows(width, height, fps)) {
            AMediaCodec_delete(codec);
            return false;
        }
    }

    bool ok = configureVideoFormat(codec, mime, width, height, fps, bitrateKbps, 2,
                                   kColorFormatYUV420SemiPlanar, true) ||
              configureVideoFormat(codec, mime, width, height, fps, bitrateKbps, 2,
                                   kColorFormatYUV420Planar, true) ||
              configureVideoFormat(codec, mime, width, height, fps, bitrateKbps, 2,
                                   kColorFormatYUV420SemiPlanar, false) ||
              configureVideoFormat(codec, mime, width, height, fps, bitrateKbps, 2,
                                   kColorFormatYUV420Planar, false);
    if (ok) {
        if (AMediaCodec_start(codec) != AMEDIA_OK) {
            ok = false;
        } else {
            AMediaCodec_stop(codec);
        }
    }
    AMediaCodec_delete(codec);
    return ok;
}

AndroidVideoConfig probeVideoConfigImpl(int desiredWidth, int desiredHeight, int desiredFps, int desiredBitrateKbps, bool allowHevc) {
    AndroidVideoConfig result;
    int baseW = std::max(64, desiredWidth & ~1);
    int baseH = std::max(64, desiredHeight & ~1);
    int baseFps = std::clamp(desiredFps, 15, 120);
    int baseBitrate = std::clamp(desiredBitrateKbps, 500, 60000);
    std::vector<std::pair<int, int>> sizes;
    auto addSize = [&](int w, int h) {
        w = std::max(64, w & ~1);
        h = std::max(64, h & ~1);
        for (auto const& size : sizes) {
            if (size.first == w && size.second == h) return;
        }
        sizes.emplace_back(w, h);
    };
    addSize(baseW, baseH);
    auto addScaled = [&](int longEdge) {
        int maxDim = std::max(baseW, baseH);
        if (maxDim <= longEdge) return;
        double ratio = static_cast<double>(longEdge) / static_cast<double>(maxDim);
        addSize(static_cast<int>(baseW * ratio), static_cast<int>(baseH * ratio));
    };
    addScaled(1920);
    addScaled(1280);
    addScaled(960);
    addScaled(640);
    auto tryConfig = [&](int width, int height, int fps, int bitrate, bool hevcFirst) -> bool {
        if (hevcFirst && probeOneVideo(width, height, fps, bitrate, true)) {
            result.width = width;
            result.height = height;
            result.fps = fps;
            result.bitrateKbps = bitrate;
            result.hevc = true;
            result.found = true;
            return true;
        }
        if (probeOneVideo(width, height, fps, bitrate, false)) {
            result.width = width;
            result.height = height;
            result.fps = fps;
            result.bitrateKbps = bitrate;
            result.hevc = false;
            result.found = true;
            return true;
        }
        return false;
    };
    for (size_t i = 0; i < sizes.size(); ++i) {
        int width = sizes[i].first;
        int height = sizes[i].second;
        bool exactSize = width == baseW && height == baseH;
        std::vector<int> fpsList;
        auto addFps = [&](int value) {
            value = std::clamp(value, 15, 120);
            for (int existing : fpsList) {
                if (existing == value) return;
            }
            fpsList.push_back(value);
        };
        addFps(baseFps);
        if (exactSize) {
            if (baseFps > 60) addFps(60);
            if (baseFps > 30) addFps(30);
        } else {
            addFps(std::min(baseFps, 60));
            addFps(30);
        }
        for (int fps : fpsList) {
            bool exact = exactSize && fps == baseFps;
            long long pixels = static_cast<long long>(width) * height;
            long long sensibleRaw = pixels * fps / 4000;
            int sensible = static_cast<int>(std::clamp<long long>(sensibleRaw, 1500, 60000));
            int bitrate = exact ? baseBitrate : std::min(baseBitrate, sensible);
            bool hevcFirst = exact && allowHevc;
            if (tryConfig(width, height, fps, bitrate, hevcFirst)) return result;
            if (bitrate > 8000 && tryConfig(width, height, fps, 8000, hevcFirst)) return result;
        }
    }
    return result;
}

uint8_t clampByte(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

void convertRgbaToNv12Scalar(uint8_t const* rgba, int width, int height, uint8_t* dst) {
    size_t const ySize = static_cast<size_t>(width) * static_cast<size_t>(height);
    uint8_t* yPlane = dst;
    uint8_t* uvPlane = dst + ySize;
    for (int y = 0; y < height; y += 2) {
        uint8_t const* r0 = rgba + static_cast<size_t>(y) * width * 4;
        uint8_t const* r1 = r0 + static_cast<size_t>(width) * 4;
        uint8_t* y0 = yPlane + static_cast<size_t>(y) * width;
        uint8_t* y1 = y0 + width;
        uint8_t* uv = uvPlane + static_cast<size_t>(y / 2) * width;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
        for (int x = 0; x < width; x += 2) {
            int r00 = r0[x * 4 + 0], g00 = r0[x * 4 + 1], b00 = r0[x * 4 + 2];
            int r01 = r0[x * 4 + 4], g01 = r0[x * 4 + 5], b01 = r0[x * 4 + 6];
            int r10 = r1[x * 4 + 0], g10 = r1[x * 4 + 1], b10 = r1[x * 4 + 2];
            int r11 = r1[x * 4 + 4], g11 = r1[x * 4 + 5], b11 = r1[x * 4 + 6];
            y0[x] = static_cast<uint8_t>(((66 * r00 + 129 * g00 + 25 * b00 + 128) >> 8) + 16);
            y0[x + 1] = static_cast<uint8_t>(((66 * r01 + 129 * g01 + 25 * b01 + 128) >> 8) + 16);
            y1[x] = static_cast<uint8_t>(((66 * r10 + 129 * g10 + 25 * b10 + 128) >> 8) + 16);
            y1[x + 1] = static_cast<uint8_t>(((66 * r11 + 129 * g11 + 25 * b11 + 128) >> 8) + 16);
            int rs = r00 + r01 + r10 + r11;
            int gs = g00 + g01 + g10 + g11;
            int bs = b00 + b01 + b10 + b11;
            int u = ((-38 * rs - 74 * gs + 112 * bs + 512) >> 10) + 128;
            int v = ((112 * rs - 94 * gs - 18 * bs + 512) >> 10) + 128;
            uv[x] = clampByte(u);
            uv[x + 1] = clampByte(v);
        }
    }
}

void convertRgbaToI420Scalar(uint8_t const* rgba, int width, int height, uint8_t* dst) {
    size_t const ySize = static_cast<size_t>(width) * static_cast<size_t>(height);
    uint8_t* yPlane = dst;
    uint8_t* uPlane = dst + ySize;
    uint8_t* vPlane = uPlane + ySize / 4;
    int const uvStride = width / 2;
    for (int y = 0; y < height; y += 2) {
        uint8_t const* r0 = rgba + static_cast<size_t>(y) * width * 4;
        uint8_t const* r1 = r0 + static_cast<size_t>(width) * 4;
        uint8_t* y0 = yPlane + static_cast<size_t>(y) * width;
        uint8_t* y1 = y0 + width;
        uint8_t* uRow = uPlane + static_cast<size_t>(y / 2) * uvStride;
        uint8_t* vRow = vPlane + static_cast<size_t>(y / 2) * uvStride;
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
        for (int x = 0; x < width; x += 2) {
            int r00 = r0[x * 4 + 0], g00 = r0[x * 4 + 1], b00 = r0[x * 4 + 2];
            int r01 = r0[x * 4 + 4], g01 = r0[x * 4 + 5], b01 = r0[x * 4 + 6];
            int r10 = r1[x * 4 + 0], g10 = r1[x * 4 + 1], b10 = r1[x * 4 + 2];
            int r11 = r1[x * 4 + 4], g11 = r1[x * 4 + 5], b11 = r1[x * 4 + 6];
            y0[x] = static_cast<uint8_t>(((66 * r00 + 129 * g00 + 25 * b00 + 128) >> 8) + 16);
            y0[x + 1] = static_cast<uint8_t>(((66 * r01 + 129 * g01 + 25 * b01 + 128) >> 8) + 16);
            y1[x] = static_cast<uint8_t>(((66 * r10 + 129 * g10 + 25 * b10 + 128) >> 8) + 16);
            y1[x + 1] = static_cast<uint8_t>(((66 * r11 + 129 * g11 + 25 * b11 + 128) >> 8) + 16);
            int rs = r00 + r01 + r10 + r11;
            int gs = g00 + g01 + g10 + g11;
            int bs = b00 + b01 + b10 + b11;
            uRow[x / 2] = clampByte(((-38 * rs - 74 * gs + 112 * bs + 512) >> 10) + 128);
            vRow[x / 2] = clampByte(((112 * rs - 94 * gs - 18 * bs + 512) >> 10) + 128);
        }
    }
}

bool scalarConversionFaster(bool planar) {
    constexpr int bw = 640;
    constexpr int bh = 360;
    std::vector<uint8_t> src(static_cast<size_t>(bw) * bh * 4);
    for (size_t i = 0; i < src.size(); i += 4) {
        src[i + 0] = static_cast<uint8_t>(i / 4);
        src[i + 1] = static_cast<uint8_t>((i / 4) * 3);
        src[i + 2] = static_cast<uint8_t>((i / 4) * 7);
        src[i + 3] = 255;
    }
    std::vector<uint8_t> dst(static_cast<size_t>(bw) * bh * 3 / 2);
    size_t const ySize = static_cast<size_t>(bw) * bh;
    auto runScalar = [&] {
        if (planar) convertRgbaToI420Scalar(src.data(), bw, bh, dst.data());
        else convertRgbaToNv12Scalar(src.data(), bw, bh, dst.data());
    };
    auto runLibyuv = [&] {
        if (planar) {
            libyuv::ABGRToI420(src.data(), bw * 4, dst.data(), bw, dst.data() + ySize, bw / 2,
                               dst.data() + ySize + ySize / 4, bw / 2, bw, bh);
        } else {
            libyuv::ABGRToNV12(src.data(), bw * 4, dst.data(), bw, dst.data() + ySize, bw, bw, bh);
        }
    };
    runScalar();
    runLibyuv();
    auto measure = [](auto const& fn) {
        double best = 1e9;
        for (int i = 0; i < 3; ++i) {
            auto const t0 = std::chrono::steady_clock::now();
            fn();
            auto const t1 = std::chrono::steady_clock::now();
            double const ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            if (ms < best) best = ms;
        }
        return best;
    };
    return measure(runScalar) < measure(runLibyuv);
}

} // namespace

void ObsEncoderAndroid::convertRgbaToYuv(
    uint8_t const* rgba,
    int width,
    int height,
    bool planar,
    uint8_t* out
) {
    static bool const useScalarNv12 = scalarConversionFaster(false);
    static bool const useScalarI420 = scalarConversionFaster(true);
    if (!rgba || !out || width <= 0 || height <= 0) return;
    bool const useScalar = planar ? useScalarI420 : useScalarNv12;
    size_t const ySize = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (useScalar) {
        if (planar) convertRgbaToI420Scalar(rgba, width, height, out);
        else convertRgbaToNv12Scalar(rgba, width, height, out);
        return;
    }
    if (planar) {
        libyuv::ABGRToI420(rgba, width * 4, out, width, out + ySize, width / 2,
                           out + ySize + ySize / 4, width / 2, width, height);
    } else {
        libyuv::ABGRToNV12(rgba, width * 4, out, width, out + ySize, width, width, height);
    }
}

AndroidVideoConfig ObsEncoderAndroid::probeVideoConfig(
    int desiredWidth,
    int desiredHeight,
    int desiredFps,
    int desiredBitrateKbps,
    bool allowHevc
) {
    return probeVideoConfigImpl(desiredWidth, desiredHeight, desiredFps, desiredBitrateKbps, allowHevc);
}

ObsEncoderAndroid::~ObsEncoderAndroid() {
    stop();
}

std::string ObsEncoderAndroid::lastError() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastError;
}

bool ObsEncoderAndroid::isRtmpReconnecting() const {
    std::lock_guard<std::mutex> lock(m_rtmpMutex);
    return m_rtmp && m_rtmp->isReconnecting();
}

int ObsEncoderAndroid::rtmpReconnectAttempts() const {
    std::lock_guard<std::mutex> lock(m_rtmpMutex);
    return m_rtmp ? m_rtmp->reconnectAttempts() : 0;
}

std::string ObsEncoderAndroid::streamError() const {
    std::lock_guard<std::mutex> lock(m_rtmpMutex);
    return m_rtmp ? m_rtmp->lastError() : std::string();
}

void ObsEncoderAndroid::stopRtmp() {
    std::unique_ptr<ObsRtmpStream> rtmp;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::lock_guard<std::mutex> rtmpLock(m_rtmpMutex);
        rtmp = std::move(m_rtmp);
        m_wantStream = false;
    }
    if (rtmp) rtmp->stop();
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
    ObsEncodedPacketRing* replayRing,
    std::string const& rtmpUrl,
    std::string const& rtmpKey,
    bool rtmpAutoReconnect,
    int rtmpMaxRetries
) {
    stop();
    std::lock_guard<std::mutex> lock(m_mutex);

    m_lastError.clear();
    m_recordPath = recordPath;
    m_wantRecord = !recordPath.empty();
    m_replayRing = replayRing;
    m_width = width;
    m_height = height;
    useHevc = useHevc && rtmpUrl.empty();
    m_useHevc = useHevc;
    m_hasAudio = false;
    m_videoTrackIdx = -1;
    m_audioTrackIdx = -1;
    m_muxerStarted = false;
    m_pendingMux.clear();
    m_encodedBytes.store(0, std::memory_order_relaxed);

    m_wantStream = !rtmpUrl.empty();
    if (m_wantStream) {
        std::lock_guard<std::mutex> rtmpLock(m_rtmpMutex);
        m_rtmp = std::make_unique<ObsRtmpStream>();
        if (!m_rtmp->start(rtmpUrl, rtmpKey, rtmpAutoReconnect, rtmpMaxRetries)) {
            m_lastError = m_rtmp->lastError();
            m_rtmp.reset();
            m_wantStream = false;
            return false;
        }
    }
    auto abortStream = [this]() {
        std::unique_ptr<ObsRtmpStream> stream;
        {
            std::lock_guard<std::mutex> rtmpLock(m_rtmpMutex);
            stream = std::move(m_rtmp);
        }
        if (stream) stream->stop();
        m_wantStream = false;
    };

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
        abortStream();
        return false;
    }

    auto configureVideo = [&](int32_t colorFmt, bool tuning) -> bool {
        AMediaFormat* vFmt = AMediaFormat_new();
        if (!vFmt) return false;
        AMediaFormat_setString(vFmt, AMEDIAFORMAT_KEY_MIME, videoMime);
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_WIDTH, width);
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_HEIGHT, height);
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_BIT_RATE, std::max(500, bitrateKbps) * 1000);
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_FRAME_RATE, std::max(15, fps));
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, std::clamp(keyframeIntervalSec, 1, 10));
        AMediaFormat_setInt32(vFmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, colorFmt);
        if (tuning) applyVideoFormatTuning(vFmt, fps, !rtmpUrl.empty());
        media_status_t st = AMediaCodec_configure(vCodec, vFmt, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
        AMediaFormat_delete(vFmt);
        return st == AMEDIA_OK;
    };

    if (configureVideo(kColorFormatYUV420SemiPlanar, true)) {
        m_useI420 = false;
    } else if (configureVideo(kColorFormatYUV420Planar, true)) {
        m_useI420 = true;
    } else if (configureVideo(kColorFormatYUV420SemiPlanar, false)) {
        m_useI420 = false;
    } else if (configureVideo(kColorFormatYUV420Planar, false)) {
        m_useI420 = true;
    } else {
        AMediaCodec_delete(vCodec);
        m_lastError = "MediaCodec configure failed for NV12 & I420";
        abortStream();
        return false;
    }

    if (AMediaCodec_start(vCodec) != AMEDIA_OK) {
        AMediaCodec_delete(vCodec);
        m_lastError = "MediaCodec video start failed";
        abortStream();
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
            abortStream();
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
            abortStream();
            return false;
        }
    }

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

bool ObsEncoderAndroid::pushVideoNv12(uint8_t const* nv12, int width, int height, int64_t ptsUs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_active || !m_videoCodec || !nv12 || width != m_width || height != m_height) return false;

    auto* codec = static_cast<AMediaCodec*>(m_videoCodec);
    size_t const needed = static_cast<size_t>(width) * static_cast<size_t>(height) * 3 / 2;
    ssize_t const inIdx = AMediaCodec_dequeueInputBuffer(codec, 2500);
    bool queued = false;
    if (inIdx >= 0) {
        size_t cap = 0;
        uint8_t* inBuf = AMediaCodec_getInputBuffer(codec, static_cast<size_t>(inIdx), &cap);
        if (inBuf && cap >= needed) {
            std::memcpy(inBuf, nv12, needed);
            queued = AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(inIdx), 0, needed,
                                                  static_cast<uint64_t>(std::max<int64_t>(0, ptsUs)), 0) == AMEDIA_OK;
        } else {
            AMediaCodec_queueInputBuffer(codec, static_cast<size_t>(inIdx), 0, 0, 0, 0);
        }
    }

    drainVideoLocked(false);
    return queued;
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
        ssize_t const inIdx = AMediaCodec_dequeueInputBuffer(codec, 1500);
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
                if (m_rtmp && !m_useHevc) {
                    auto csd0 = extractCsdBuffer(fmt, "csd-0");
                    auto csd1 = extractCsdBuffer(fmt, "csd-1");
                    auto record = buildAvcConfigRecord(csd0, csd1, csd);
                    if (!record.empty()) m_rtmp->setVideoConfig(std::move(record));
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
                if (m_rtmp && !m_useHevc) {
                    auto avcc = buildAvccAccessUnit(ptr, len);
                    if (!avcc.empty()) {
                        m_rtmp->pushVideoPacket(isKey, info.presentationTimeUs, std::move(avcc));
                    }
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
                if (m_rtmp) {
                    auto asc = extractCsdBuffer(fmt, "csd-0");
                    if (!asc.empty()) m_rtmp->setAudioConfig(std::move(asc));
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
                if (m_rtmp) {
                    std::vector<uint8_t> payload(ptr, ptr + len);
                    m_rtmp->pushAudioPacket(info.presentationTimeUs, std::move(payload));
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

    std::unique_ptr<ObsRtmpStream> rtmp;
    {
        std::lock_guard<std::mutex> rtmpLock(m_rtmpMutex);
        rtmp = std::move(m_rtmp);
    }
    if (rtmp) rtmp->stop();
    m_wantStream = false;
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
