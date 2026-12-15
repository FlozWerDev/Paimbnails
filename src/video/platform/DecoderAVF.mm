#import "DecoderAVF.hpp"

#if defined(USE_AV_FOUNDATION)

#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <CoreMedia/CoreMedia.h>
#import <VideoToolbox/VideoToolbox.h>

#include <Geode/loader/Log.hpp>
#include <Geode/utils/general.hpp>
#include "../../utils/JoinWithWarning.hpp"
#include <cstring>
#include <chrono>
#include <algorithm>

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define PAIMON_AVF_HAVE_NEON 1
#endif

namespace paimon {

namespace {bool loadAssetKeysSynchronously(AVAsset* asset, NSArray<NSString*>* keys,
                                NSTimeInterval timeoutSeconds) {
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    __block BOOL loaded = NO;
    [asset loadValuesAsynchronouslyForKeys:keys completionHandler:^{
        BOOL allOk = YES;
        for (NSString* key in keys) {
            NSError* err = nil;
            AVKeyValueStatus st = [asset statusOfValueForKey:key error:&err];
            if (st != AVKeyValueStatusLoaded) {
                allOk = NO;
                break;
            }
        }
        loaded = allOk;
        dispatch_semaphore_signal(sem);
    }];
    dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW,
                                             (int64_t)(timeoutSeconds * NSEC_PER_SEC));
    if (dispatch_semaphore_wait(sem, deadline) != 0) {
        return false;
    }
    return loaded == YES;
}

inline void deinterleaveNV12Row_AVF(const uint8_t* uv, uint8_t* cb, uint8_t* cr, int uvW) {
#if PAIMON_AVF_HAVE_NEON
    int c = 0;
    int vecEnd = uvW & ~15;
    for (; c < vecEnd; c += 16) {
        uint8x16x2_t d = vld2q_u8(uv + c * 2);
        vst1q_u8(cb + c, d.val[0]);
        vst1q_u8(cr + c, d.val[1]);
    }
    for (; c < uvW; ++c) {
        cb[c] = uv[c * 2];
        cr[c] = uv[c * 2 + 1];
    }
#else
    for (int c = 0; c < uvW; ++c) {
        cb[c] = uv[c * 2];
        cr[c] = uv[c * 2 + 1];
    }
#endif
}

} // anon namespace

// container matrix maps +x to +y (down): clockwise on screen.
static int rotationFromTransform(CGAffineTransform t) {
    if (t.a == 0 && t.b == 1 && t.c == -1 && t.d == 0) return 90;
    if (t.a == 0 && t.b == -1 && t.c == 1 && t.d == 0) return 270;
    if (t.a == -1 && t.b == 0 && t.c == 0 && t.d == -1) return 180;
    return 0;
}

void DecoderAVF::State::readTrackMetadata() {
    AVAssetTrack* videoTrack = (__bridge AVAssetTrack*)m_videoTrack;
    if (!videoTrack) return;
    m_rotation = rotationFromTransform(videoTrack.preferredTransform);
    NSArray* descs = videoTrack.formatDescriptions;
    if (descs.count == 0) return;
    CMFormatDescriptionRef fd = (__bridge CMFormatDescriptionRef)descs[0];
    CFDictionaryRef exts = CMFormatDescriptionGetExtensions(fd);
    if (!exts) return;
    CFStringRef matrix = static_cast<CFStringRef>(
        CFDictionaryGetValue(exts, kCMFormatDescriptionExtension_YCbCrMatrix));
    if (matrix) {
        if (CFStringCompare(matrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2, 0) == kCFCompareEqualTo)
            m_colorMatrix = VideoColorMatrix::BT709;
        else if (CFStringCompare(matrix, kCVImageBufferYCbCrMatrix_ITU_R_601_4, 0) == kCFCompareEqualTo)
            m_colorMatrix = VideoColorMatrix::BT601;
    }
    CFBooleanRef full = static_cast<CFBooleanRef>(
        CFDictionaryGetValue(exts, kCMFormatDescriptionExtension_FullRangeVideo));
    if (full) m_fullRange = CFBooleanGetValue(full) == TRUE;
}

DecoderAVF::State::~State() {
    // runs on the owner thread normally, or on the orphan worker if a
    // timed-out stop detached it; either way the ObjC objects stay alive
    // until the last state copy drops.
    @autoreleasepool {
        if (m_trackOutput) {
            auto* obj = (__bridge_transfer AVAssetReaderTrackOutput*)m_trackOutput;
            obj = nil;
            m_trackOutput = nullptr;
        }
        if (m_reader) {
            auto* obj = (__bridge_transfer AVAssetReader*)m_reader;
            [obj cancelReading];
            obj = nil;
            m_reader = nullptr;
        }
        if (m_asset) {
            auto* obj = (__bridge_transfer AVAsset*)m_asset;
            obj = nil;
            m_asset = nullptr;
        }
        m_videoTrack = nullptr;  // weak ref, no release
    }
}

bool DecoderAVF::open(const std::string& path) {
    closeInternal();
    auto st = std::make_shared<State>();

    @autoreleasepool {
        NSString* nsPath = [NSString stringWithUTF8String:path.c_str()];
        if (!nsPath) {
            geode::log::warn("DecoderAVF: path conversion failed");
            return false;
        }

        NSURL* url = [NSURL fileURLWithPath:nsPath];
        AVAsset* asset = [AVAsset assetWithURL:url];
        if (!asset) {
            geode::log::warn("DecoderAVF: assetWithURL returned nil");
            return false;
        }

        if (!loadAssetKeysSynchronously(asset, @[@"tracks", @"duration", @"readable"], 3.0)) {
            geode::log::warn("DecoderAVF: asset key load timed out/failed");
            return false;
        }

        if (asset.readable == NO) {
            geode::log::warn("DecoderAVF: asset not readable: {}", path);
            return false;
        }

        CMTime dur = asset.duration;
        st->m_duration = CMTimeGetSeconds(dur);

        AVAssetTrack* videoTrack = nil;
        NSArray<AVAssetTrack*>* tracks = [asset tracksWithMediaType:AVMediaTypeVideo];
        if (tracks.count == 0) {
            geode::log::warn("DecoderAVF: no video track");
            return false;
        }
        videoTrack = tracks[0];

        CGSize naturalSize = videoTrack.naturalSize;
        st->m_width  = static_cast<int>(naturalSize.width);
        st->m_height = static_cast<int>(naturalSize.height);
        if (st->m_width <= 0 || st->m_height <= 0) {
            geode::log::warn("DecoderAVF: invalid dimensions {}x{}", st->m_width, st->m_height);
            return false;
        }

        st->m_asset      = (__bridge_retained void*) asset;
        st->m_videoTrack = (__bridge void*) videoTrack;  // weak ref into asset
        st->readTrackMetadata();
    }

    if (!st->m_ring.init(st->m_width, st->m_height)) {
        return false;
    }

    if (!st->buildReader(0.0)) {
        return false;
    }

    // fresh state: decoding/finished/threadDone already idle.
    m_state = std::move(st);
    return true;
}

bool DecoderAVF::State::buildReader(double startTimeSeconds) {
    if (!m_asset || !m_videoTrack) return false;

    releaseReaderOnly();

    @autoreleasepool {
        AVAsset* asset = (__bridge AVAsset*)m_asset;
        AVAssetTrack* videoTrack = (__bridge AVAssetTrack*)m_videoTrack;

        NSError* error = nil;
        AVAssetReader* reader = [[AVAssetReader alloc] initWithAsset:asset error:&error];
        if (!reader || error) {
            geode::log::warn("DecoderAVF: reader init failed");
            return false;
        }

        if (startTimeSeconds > 0.0 && m_duration > 0.0) {
            CMTime start = CMTimeMakeWithSeconds(startTimeSeconds, 600);
            CMTime total = asset.duration;
            if (CMTIME_IS_NUMERIC(total) && CMTIME_IS_NUMERIC(start)) {
                reader.timeRange = CMTimeRangeMake(start, CMTimeSubtract(total, start));
            }
        }

        NSDictionary* bp = @{
            (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
            (id)kCVPixelBufferIOSurfacePropertiesKey: @{}
        };

        AVAssetReaderTrackOutput* trackOutput =
            [[AVAssetReaderTrackOutput alloc] initWithTrack:videoTrack
                                                outputSettings:bp];
        if (!trackOutput) {
            geode::log::warn("DecoderAVF: track output init (NV12) failed, trying planar");
            NSDictionary* planar = @{
                (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8Planar),
                (id)kCVPixelBufferIOSurfacePropertiesKey: @{}
            };
            trackOutput = [[AVAssetReaderTrackOutput alloc] initWithTrack:videoTrack
                                                          outputSettings:planar];
            if (!trackOutput) {
                geode::log::warn("DecoderAVF: track output init (planar) failed");
                return false;
            }
            m_pixelFormat = kCVPixelFormatType_420YpCbCr8Planar;
        } else {
            m_pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
        }

        trackOutput.alwaysCopiesSampleData = NO;
        [reader addOutput:trackOutput];

        if (![reader startReading]) {
            geode::log::warn("DecoderAVF: startReading failed ({})",
                             reader.error.localizedDescription.UTF8String ?: "unknown");
            return false;
        }

        m_reader      = (__bridge_retained void*) reader;
        m_trackOutput = (__bridge_retained void*) trackOutput;
    }

    return true;
}

void DecoderAVF::State::releaseReaderOnly() {
    @autoreleasepool {
        if (m_trackOutput) {
            auto* obj = (__bridge_transfer AVAssetReaderTrackOutput*)m_trackOutput;
            obj = nil;
            m_trackOutput = nullptr;
        }
        if (m_reader) {
            auto* obj = (__bridge_transfer AVAssetReader*)m_reader;
            [obj cancelReading];
            obj = nil;
            m_reader = nullptr;
        }
    }
}

void DecoderAVF::startDecoding() {
    auto st = m_state;
    if (!st || !st->m_reader) return;
    if (st->m_decoding.load(std::memory_order_relaxed)) return;
    // never run two workers on one state: an orphan detached by a
    // timed-out stop still owns this state until it exits.
    if (!st->m_threadDone.load(std::memory_order_acquire)) {
        geode::log::warn("DecoderAVF: previous worker still draining, start deferred");
        return;
    }
    st->m_decoding.store(true, std::memory_order_relaxed);
    st->m_finished.store(false, std::memory_order_relaxed);
    st->m_threadDone.store(false, std::memory_order_release);
    m_thread = std::thread([st] { st->decodeLoop(); });
}

void DecoderAVF::stopDecoding() {
    auto st = m_state;
    if (!st) {
        if (m_thread.joinable()) m_thread.join();
        return;
    }
    st->m_decoding.store(false, std::memory_order_relaxed);
    st->m_ring.wakeAll();
    // copyNextSampleBuffer has no timeout API (local file reads return
    // fast; asset keys already load with a 3s deadline in open()); the
    // reader is deliberately NOT cancelled here so a later startDecoding()
    // can resume it. The bounded join below detaches instead of hanging
    // the owner on a stuck reader.
    if (m_thread.joinable()) {
        paimon::joinOrDetachWithWarning(m_thread, std::chrono::seconds(3), "DecoderAVF", [&] {
            return st->m_threadDone.load(std::memory_order_acquire);
        });
    }
}

void DecoderAVF::State::decodeLoop() {
    // every exit path below (incl. the early return) signals threadDone,
    // bounding the join in stopDecoding().
    ThreadExitSignal exitSignal(m_threadDone);
    geode::utils::thread::setName("PaimonDecodeAVF");
    auto* trackOutput = (__bridge AVAssetReaderTrackOutput*)m_trackOutput;
    auto* reader      = (__bridge AVAssetReader*)m_reader;
    if (!trackOutput || !reader) return;

    while (m_decoding.load(std::memory_order_relaxed)) {
        if (m_ring.isFull()) {
            m_ring.waitForWritable(50, &m_decoding);
            continue;
        }

        @autoreleasepool {
            CMSampleBufferRef sampleBuffer = [trackOutput copyNextSampleBuffer];
            if (!sampleBuffer) {
                bool ended = reader.status == AVAssetReaderStatusCompleted ||
                             reader.status == AVAssetReaderStatusFailed;
// avassetreader cannot rewind; loops need a fresh reader over the asset.
                if (ended && m_looping.load(std::memory_order_relaxed) &&
                    reader.status == AVAssetReaderStatusCompleted && buildReader(0.0)) {
                    trackOutput = (__bridge AVAssetReaderTrackOutput*)m_trackOutput;
                    reader      = (__bridge AVAssetReader*)m_reader;
                    if (trackOutput && reader) continue;
                }
                m_finished.store(true, std::memory_order_release);
                break;
            }

            auto* slot = m_ring.nextWrite();
            if (!slot) {
                CFRelease(sampleBuffer);
                m_ring.waitForWritable(50, &m_decoding);
                continue;
            }

            CMTime ptsTime = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
            slot->pts = CMTimeGetSeconds(ptsTime);

            CVPixelBufferRef pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer);
            if (!pixelBuffer) {
                CFRelease(sampleBuffer);
                continue;
            }

            CVPixelBufferLockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly);

            int const maxRowsY  = slot->height;
            int const maxRowsUV = (slot->height + 1) / 2;
            int const maxColsUV = std::min(slot->strideCb, (slot->width + 1) / 2);

            if (m_pixelFormat == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
                m_pixelFormat == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange) {
                int yWidth   = static_cast<int>(CVPixelBufferGetWidthOfPlane(pixelBuffer, 0));
                int yHeight  = static_cast<int>(CVPixelBufferGetHeightOfPlane(pixelBuffer, 0));
                int uvWidth  = static_cast<int>(CVPixelBufferGetWidthOfPlane(pixelBuffer, 1));
                int uvHeight = static_cast<int>(CVPixelBufferGetHeightOfPlane(pixelBuffer, 1));
                int yStride  = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 0));
                int uvStride = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 1));
                uint8_t* yBase  = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 0));
                uint8_t* uvBase = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 1));

                if (yBase) {
                    int const copy = std::min({slot->strideY, slot->width, yWidth});
                    int const rows = std::min(yHeight, maxRowsY);
                    for (int r = 0; r < rows; ++r) {
                        std::memcpy(slot->planeY + r * slot->strideY,
                                    yBase + r * yStride, copy);
                    }
                }
                if (uvBase) {
                    int const cols = std::min(maxColsUV, uvWidth);
                    int const rows = std::min(uvHeight, maxRowsUV);
                    for (int r = 0; r < rows; ++r) {
                        deinterleaveNV12Row_AVF(uvBase + r * uvStride,
                                                slot->planeCb + r * slot->strideCb,
                                                slot->planeCr + r * slot->strideCr,
                                                cols);
                    }
                }
            } else {
                // planar fallback.
                int yWidth   = static_cast<int>(CVPixelBufferGetWidthOfPlane(pixelBuffer, 0));
                int yHeight  = static_cast<int>(CVPixelBufferGetHeightOfPlane(pixelBuffer, 0));
                int cbWidth  = static_cast<int>(CVPixelBufferGetWidthOfPlane(pixelBuffer, 1));
                int cbHeight = static_cast<int>(CVPixelBufferGetHeightOfPlane(pixelBuffer, 1));
                int crWidth  = static_cast<int>(CVPixelBufferGetWidthOfPlane(pixelBuffer, 2));
                int crHeight = static_cast<int>(CVPixelBufferGetHeightOfPlane(pixelBuffer, 2));

                uint8_t* yBase  = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 0));
                uint8_t* cbBase = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 1));
                uint8_t* crBase = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 2));

                int yStride  = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 0));
                int cbStride = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 1));
                int crStride = static_cast<int>(CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 2));

                if (yBase) {
                    int const copy = std::min({slot->strideY, slot->width, yWidth});
                    int const rows = std::min(yHeight, maxRowsY);
                    for (int r = 0; r < rows; ++r) {
                        std::memcpy(slot->planeY + r * slot->strideY,
                                    yBase + r * yStride, copy);
                    }
                }
                if (cbBase) {
                    int const copy = std::min({slot->strideCb, maxColsUV, cbWidth});
                    int const rows = std::min(cbHeight, maxRowsUV);
                    for (int r = 0; r < rows; ++r) {
                        std::memcpy(slot->planeCb + r * slot->strideCb,
                                    cbBase + r * cbStride, copy);
                    }
                }
                if (crBase) {
                    int const copy = std::min({slot->strideCr, maxColsUV, crWidth});
                    int const rows = std::min(crHeight, maxRowsUV);
                    for (int r = 0; r < rows; ++r) {
                        std::memcpy(slot->planeCr + r * slot->strideCr,
                                    crBase + r * crStride, copy);
                    }
                }
            }

            CVPixelBufferUnlockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly);
            CFRelease(sampleBuffer);

            m_ring.commitWrite();
        }
    }
}

void DecoderAVF::seekTo(double seconds) {
    auto st = m_state;
    if (!st) return;
    bool wasDecoding = st->m_decoding.load(std::memory_order_relaxed);
    stopDecoding();
    // an orphan detached by a timed-out stop still owns the reader.
    if (!st->m_threadDone.load(std::memory_order_acquire)) {
        geode::log::warn("DecoderAVF: orphan worker still owns reader, seek skipped");
        return;
    }

    while (st->m_ring.nextRead()) st->m_ring.commitRead();

    if (!st->buildReader(std::max(0.0, seconds))) {
        geode::log::warn("DecoderAVF: seekTo({}) - buildReader failed", seconds);
        st->m_finished.store(true, std::memory_order_release);
        return;
    }
    st->m_finished.store(false, std::memory_order_relaxed);
    if (wasDecoding) startDecoding();
}

bool DecoderAVF::skipFrame() {
    auto st = m_state;
    return st ? st->m_ring.skipRead() : false;
}

double DecoderAVF::getDuration() const {
    auto st = m_state;
    return st ? st->m_duration : 0.0;
}
int DecoderAVF::getWidth()  const {
    auto st = m_state;
    return st ? st->m_width : 0;
}
int DecoderAVF::getHeight() const {
    auto st = m_state;
    return st ? st->m_height : 0;
}
bool DecoderAVF::isFinished() const {
    auto st = m_state;
    return st ? st->m_finished.load(std::memory_order_acquire) : false;
}

double DecoderAVF::peekNextPTS() const {
    auto st = m_state;
    return st ? st->m_ring.peekNextPTS() : DBL_MAX;
}

double DecoderAVF::peekSecondPTS() const {
    auto st = m_state;
    return st ? st->m_ring.peekSecondPTS() : DBL_MAX;
}

const paimon::VideoFrame* DecoderAVF::peekFrame() {
    auto st = m_state;
    return st ? st->m_ring.peekRead() : nullptr;
}

void DecoderAVF::releaseFrame() {
    auto st = m_state;
    if (st && st->m_ring.peekRead()) st->m_ring.commitRead();
}

void DecoderAVF::closeInternal() {
    stopDecoding();
    // reader + asset + ring live in State: a detached orphan keeps its copy
    // alive until it exits, so this never frees memory it still uses.
    m_state.reset();
}

} // namespace paimon

#endif // use_av_foundation
