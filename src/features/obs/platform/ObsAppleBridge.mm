#include "ObsAppleBridge.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__APPLE__) && (TARGET_OS_OSX || TARGET_OS_IPHONE)

#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#ifndef kAudioObjectPropertyElementMain
#define kAudioObjectPropertyElementMain 0
#endif
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>

#if TARGET_OS_OSX
#import <OpenGL/OpenGL.h>
#else
#import <OpenGLES/EAGL.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

namespace paimon::obs {

void const* appleCurrentGlContextToken() {
#if TARGET_OS_OSX
    return static_cast<void const*>(CGLGetCurrentContext());
#else
    return (__bridge void const*)[EAGLContext currentContext];
#endif
}

bool appleHasMicrophonePermissionDescription() {
    @autoreleasepool {
        id value = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSMicrophoneUsageDescription"];
        return [value isKindOfClass:[NSString class]] && [(NSString*)value length] > 0;
    }
}

bool appleHasCameraPermissionDescription() {
    @autoreleasepool {
        id value = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSCameraUsageDescription"];
        return [value isKindOfClass:[NSString class]] && [(NSString*)value length] > 0;
    }
}

// ---------------------------------------------------------------------------
// Mic Capture via AudioQueue (macOS + iOS)
// ---------------------------------------------------------------------------

namespace {

struct AppleMicState {
    AudioQueueRef queue = nullptr;
    AudioQueueBufferRef buffers[3]{};
    AppleMicSamplesCallback cb;
    std::vector<float> stereoScratch;
    std::atomic<bool> stopping{false};
#if TARGET_OS_IPHONE
    std::string previousAudioCategory;
    std::string previousAudioMode;
#endif
};

void appleMicInputCallback(
    void* inUserData,
    AudioQueueRef inAQ,
    AudioQueueBufferRef inBuffer,
    AudioTimeStamp const* /*inStartTime*/,
    UInt32 inNumberPacketDescriptions,
    AudioStreamPacketDescription const* /*inPacketDescs*/
) {
    auto* st = static_cast<AppleMicState*>(inUserData);
    if (!st || st->stopping.load(std::memory_order_acquire)) return;

    if (inBuffer && inBuffer->mAudioDataByteSize > 0) {
        size_t const frames = inBuffer->mAudioDataByteSize / sizeof(float);
        auto const* mono = static_cast<float const*>(inBuffer->mAudioData);
        if (frames > 0 && st->cb) {
            st->stereoScratch.resize(frames * 2);
            for (size_t i = 0; i < frames; ++i) {
                st->stereoScratch[i * 2 + 0] = mono[i];
                st->stereoScratch[i * 2 + 1] = mono[i];
            }
            st->cb(st->stereoScratch.data(), frames);
        }
    }
    (void)inNumberPacketDescriptions;
    if (!st->stopping.load(std::memory_order_acquire)) {
        AudioQueueEnqueueBuffer(inAQ, inBuffer, 0, nullptr);
    }
}

} // namespace

std::vector<AppleAudioDevice> appleEnumerateAudioInputs() {
    std::vector<AppleAudioDevice> out;
    out.push_back({"", "Default Microphone"});
#if TARGET_OS_OSX
    @autoreleasepool {
        AudioObjectPropertyAddress prop{
            kAudioHardwarePropertyDevices,
            kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain
        };
        UInt32 size = 0;
        if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &prop, 0, nullptr, &size) != noErr || size == 0) {
            return out;
        }
        size_t count = size / sizeof(AudioDeviceID);
        std::vector<AudioDeviceID> devs(count);
        if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &prop, 0, nullptr, &size, devs.data()) != noErr) {
            return out;
        }
        for (AudioDeviceID dev : devs) {
            AudioObjectPropertyAddress inAddr{
                kAudioDevicePropertyStreams,
                kAudioObjectPropertyScopeInput,
                kAudioObjectPropertyElementMain
            };
            UInt32 inSize = 0;
            if (AudioObjectGetPropertyDataSize(dev, &inAddr, 0, nullptr, &inSize) != noErr || inSize == 0) {
                continue;
            }
            CFStringRef nameRef = nullptr;
            UInt32 nameSize = sizeof(CFStringRef);
            AudioObjectPropertyAddress nameAddr{
                kAudioDevicePropertyDeviceNameCFString,
                kAudioObjectPropertyScopeGlobal,
                kAudioObjectPropertyElementMain
            };
            std::string nameStr = "Mic " + std::to_string(dev);
            if (AudioObjectGetPropertyData(dev, &nameAddr, 0, nullptr, &nameSize, &nameRef) == noErr && nameRef) {
                char buf[256] = {};
                if (CFStringGetCString(nameRef, buf, sizeof(buf), kCFStringEncodingUTF8)) {
                    nameStr = buf;
                }
                CFRelease(nameRef);
            }
            CFStringRef uidRef = nullptr;
            UInt32 uidSize = sizeof(CFStringRef);
            AudioObjectPropertyAddress uidAddr{
                kAudioDevicePropertyDeviceUID,
                kAudioObjectPropertyScopeGlobal,
                kAudioObjectPropertyElementMain
            };
            std::string uidStr = std::to_string(dev);
            if (AudioObjectGetPropertyData(dev, &uidAddr, 0, nullptr, &uidSize, &uidRef) == noErr && uidRef) {
                char buf[256] = {};
                if (CFStringGetCString(uidRef, buf, sizeof(buf), kCFStringEncodingUTF8)) {
                    uidStr = buf;
                }
                CFRelease(uidRef);
            }
            out.push_back({uidStr, nameStr});
        }
    }
#endif
    return out;
}

void* appleStartMicCapture(std::string const& deviceId, AppleMicSamplesCallback cb) {
    if (!appleHasMicrophonePermissionDescription()) return nullptr;
    @autoreleasepool {
        auto* st = new AppleMicState();
        st->cb = std::move(cb);

#if TARGET_OS_IPHONE
        AVAudioSession* audioSession = [AVAudioSession sharedInstance];
        NSError* sessionError = nil;
        auto copyString = [](NSString* value) -> std::string {
            if (!value) return {};
            char const* utf8 = value.UTF8String;
            return utf8 ? std::string(utf8) : std::string{};
        };
        st->previousAudioCategory = copyString(audioSession.category);
        st->previousAudioMode = copyString(audioSession.mode);
        [audioSession setCategory:AVAudioSessionCategoryPlayAndRecord
                             mode:AVAudioSessionModeDefault
                          options:AVAudioSessionCategoryOptionMixWithOthers |
                                  AVAudioSessionCategoryOptionDefaultToSpeaker
                            error:&sessionError];
        [audioSession setActive:YES error:&sessionError];
#endif

        AudioStreamBasicDescription fmt{};
        fmt.mSampleRate = 48000.0;
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        fmt.mFramesPerPacket = 1;
        fmt.mChannelsPerFrame = 1;
        fmt.mBitsPerChannel = 32;
        fmt.mBytesPerFrame = sizeof(float);
        fmt.mBytesPerPacket = sizeof(float);

        OSStatus err = AudioQueueNewInput(&fmt, &appleMicInputCallback, st, nullptr, nullptr, 0, &st->queue);
        if (err != noErr || !st->queue) {
#if TARGET_OS_IPHONE
            AVAudioSession* audioSession = [AVAudioSession sharedInstance];
            if (!st->previousAudioCategory.empty()) {
                [audioSession setCategory:[NSString stringWithUTF8String:st->previousAudioCategory.c_str()]
                                     mode:[NSString stringWithUTF8String:st->previousAudioMode.c_str()]
                                  options:0 error:nil];
            }
#endif
            delete st;
            return nullptr;
        }

#if TARGET_OS_OSX
        if (!deviceId.empty()) {
            CFStringRef uid = CFStringCreateWithCString(kCFAllocatorDefault, deviceId.c_str(), kCFStringEncodingUTF8);
            if (uid) {
                AudioQueueSetProperty(st->queue, kAudioQueueProperty_CurrentDevice, &uid, sizeof(uid));
                CFRelease(uid);
            }
        }
#else
        (void)deviceId;
#endif

        UInt32 const bufBytes = 1024 * sizeof(float);
        for (int i = 0; i < 3; ++i) {
            if (AudioQueueAllocateBuffer(st->queue, bufBytes, &st->buffers[i]) == noErr) {
                AudioQueueEnqueueBuffer(st->queue, st->buffers[i], 0, nullptr);
            }
        }
        if (AudioQueueStart(st->queue, nullptr) != noErr) {
            AudioQueueDispose(st->queue, true);
#if TARGET_OS_IPHONE
            AVAudioSession* audioSession = [AVAudioSession sharedInstance];
            if (!st->previousAudioCategory.empty()) {
                [audioSession setCategory:[NSString stringWithUTF8String:st->previousAudioCategory.c_str()]
                                     mode:[NSString stringWithUTF8String:st->previousAudioMode.c_str()]
                                  options:0 error:nil];
            }
#endif
            delete st;
            return nullptr;
        }
        return st;
    }
}

void appleStopMicCapture(void* handle) {
    auto* st = static_cast<AppleMicState*>(handle);
    if (!st) return;
    st->stopping.store(true, std::memory_order_release);
    if (st->queue) {
        AudioQueueStop(st->queue, true);
        AudioQueueDispose(st->queue, true);
        st->queue = nullptr;
    }
#if TARGET_OS_IPHONE
    @autoreleasepool {
        AVAudioSession* audioSession = [AVAudioSession sharedInstance];
        if (!st->previousAudioCategory.empty()) {
            [audioSession setCategory:[NSString stringWithUTF8String:st->previousAudioCategory.c_str()]
                                 mode:[NSString stringWithUTF8String:st->previousAudioMode.c_str()]
                              options:0 error:nil];
        }
    }
#endif
    delete st;
}

// ---------------------------------------------------------------------------
// Webcam Capture via AVCaptureSession (macOS + iOS)
// ---------------------------------------------------------------------------

@interface PaimonObsCamDelegate : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
@property (nonatomic, assign) AppleCameraFrameCallback callback;
@end

@implementation PaimonObsCamDelegate
- (void)captureOutput:(AVCaptureOutput*)output
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
       fromConnection:(AVCaptureConnection*)connection {
    (void)output;
    (void)connection;
    if (!self.callback) return;
    CVImageBufferRef img = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!img) return;
    CVPixelBufferLockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
    int const w = static_cast<int>(CVPixelBufferGetWidth(img));
    int const h = static_cast<int>(CVPixelBufferGetHeight(img));
    size_t const stride = CVPixelBufferGetBytesPerRow(img);
    uint8_t const* base = static_cast<uint8_t const*>(CVPixelBufferGetBaseAddress(img));
    if (base && w > 0 && h > 0) {
        std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
        for (int y = 0; y < h; ++y) {
            uint8_t const* row = base + static_cast<size_t>(y) * stride;
            uint8_t* dst = rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
            for (int x = 0; x < w; ++x) {
                // BGRA -> RGBA
                dst[x * 4 + 0] = row[x * 4 + 2];
                dst[x * 4 + 1] = row[x * 4 + 1];
                dst[x * 4 + 2] = row[x * 4 + 0];
                dst[x * 4 + 3] = 255;
            }
        }
        self.callback(rgba.data(), w, h);
    }
    CVPixelBufferUnlockBaseAddress(img, kCVPixelBufferLock_ReadOnly);
}
@end

namespace {
struct AppleCamHolder {
    AVCaptureSession* session = nil;
    PaimonObsCamDelegate* delegate = nil;
    dispatch_queue_t queue = nil;
};

void clearAppleCamDelegateCallback(void* context) {
    if (!context) return;
    PaimonObsCamDelegate* delegate = (__bridge PaimonObsCamDelegate*)context;
    delegate.callback = nullptr;
}
} // namespace

std::vector<AppleCameraDevice> appleEnumerateCameras() {
    std::vector<AppleCameraDevice> out;
    @autoreleasepool {
        AVCaptureDeviceDiscoverySession* ds = [AVCaptureDeviceDiscoverySession
            discoverySessionWithDeviceTypes:@[AVCaptureDeviceTypeBuiltInWideAngleCamera]
            mediaType:AVMediaTypeVideo
            position:AVCaptureDevicePositionUnspecified];
        for (AVCaptureDevice* dev in ds.devices) {
            AppleCameraDevice info;
            info.id = dev.uniqueID ? [dev.uniqueID UTF8String] : "";
            info.name = dev.localizedName ? [dev.localizedName UTF8String] : "Camera";
            out.push_back(std::move(info));
        }
    }
    return out;
}

void* appleStartWebcamCapture(std::string const& deviceId, AppleCameraFrameCallback cb) {
    if (!appleHasCameraPermissionDescription()) return nullptr;
    @autoreleasepool {
        AVCaptureDevice* chosen = nil;
        if (!deviceId.empty()) {
            NSString* uid = [NSString stringWithUTF8String:deviceId.c_str()];
            chosen = [AVCaptureDevice deviceWithUniqueID:uid];
        }
        if (!chosen) {
            chosen = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
        }
        if (!chosen) return nullptr;

        NSError* err = nil;
        AVCaptureDeviceInput* input = [AVCaptureDeviceInput deviceInputWithDevice:chosen error:&err];
        if (!input || err) return nullptr;

        auto* holder = new AppleCamHolder();
        holder->session = [[AVCaptureSession alloc] init];
        if ([holder->session canSetSessionPreset:AVCaptureSessionPreset640x480]) {
            holder->session.sessionPreset = AVCaptureSessionPreset640x480;
        }
        if (![holder->session canAddInput:input]) {
            delete holder;
            return nullptr;
        }
        [holder->session addInput:input];

        AVCaptureVideoDataOutput* output = [[AVCaptureVideoDataOutput alloc] init];
        output.videoSettings = @{
            (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)
        };
        output.alwaysDiscardsLateVideoFrames = YES;

        holder->delegate = [[PaimonObsCamDelegate alloc] init];
        holder->delegate.callback = std::move(cb);
        holder->queue = dispatch_queue_create("paimon.obs.webcam", DISPATCH_QUEUE_SERIAL);
        [output setSampleBufferDelegate:holder->delegate queue:holder->queue];

        if (![holder->session canAddOutput:output]) {
            delete holder;
            return nullptr;
        }
        [holder->session addOutput:output];
        [holder->session startRunning];
        return holder;
    }
}

void appleStopWebcamCapture(void* handle) {
    auto* holder = static_cast<AppleCamHolder*>(handle);
    if (!holder) return;
    @autoreleasepool {
        if (holder->session) {
            [holder->session stopRunning];
            holder->session = nil;
        }
        // Capture callbacks run on holder->queue; clear the callback on that
        // queue after stopping so no in-flight frame races the std::function.
        if (holder->queue && holder->delegate) {
            dispatch_sync_f(holder->queue, (__bridge void*)holder->delegate, &clearAppleCamDelegateCallback);
        } else if (holder->delegate) {
            holder->delegate.callback = nullptr;
        }
        if (holder->delegate) {
            holder->delegate = nil;
        }
        holder->queue = nil;
    }
    delete holder;
}

// ---------------------------------------------------------------------------
// Native VideoToolbox + AVAssetWriter Encoder (macOS + iOS)
// ---------------------------------------------------------------------------

namespace {

struct AppleWriterImpl {
    AVAssetWriter* writer = nil;
    AVAssetWriterInput* videoInput = nil;
    AVAssetWriterInputPixelBufferAdaptor* adaptor = nil;
    AVAssetWriterInput* audioInput = nil;
    CMAudioFormatDescriptionRef audioFmt = nullptr;
    bool sessionStarted = false;
    std::mutex mutex;
};

} // namespace

AppleAssetWriterEncoder::~AppleAssetWriterEncoder() {
    stop();
}

bool AppleAssetWriterEncoder::start(
    std::filesystem::path const& outPath,
    int width,
    int height,
    int fps,
    int bitrateKbps,
    int audioBitrateKbps,
    bool useHevc,
    bool isMov
) {
    stop();
    m_lastError.clear();
    m_outPath = outPath;
    m_width = width;
    m_height = height;
    m_fps = std::max(15, fps);

    @autoreleasepool {
        std::error_code ec;
        std::filesystem::remove(outPath, ec);
        NSString* pathStr = [NSString stringWithUTF8String:outPath.string().c_str()];
        NSURL* url = [NSURL fileURLWithPath:pathStr];
        AVFileType ftype = isMov ? AVFileTypeQuickTimeMovie : AVFileTypeMPEG4;

        NSError* err = nil;
        AVAssetWriter* writer = [AVAssetWriter assetWriterWithURL:url fileType:ftype error:&err];
        if (!writer || err) {
            m_lastError = err ? [[err localizedDescription] UTF8String] : "AVAssetWriter init failed";
            return false;
        }

        AVVideoCodecType codecType = AVVideoCodecTypeH264;
        if (useHevc) {
            codecType = AVVideoCodecTypeHEVC;
        }

        NSDictionary* compression = @{
            AVVideoAverageBitRateKey: @(std::max(500, bitrateKbps) * 1000),
            AVVideoExpectedSourceFrameRateKey: @(m_fps),
            AVVideoMaxKeyFrameIntervalKey: @(m_fps * 2),
        };
        NSDictionary* videoSettings = @{
            AVVideoCodecKey: codecType,
            AVVideoWidthKey: @(m_width),
            AVVideoHeightKey: @(m_height),
            AVVideoCompressionPropertiesKey: compression,
        };

        AVAssetWriterInput* vIn = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo
                                                                    outputSettings:videoSettings];
        vIn.expectsMediaDataInRealTime = YES;

        NSDictionary* pbAttrs = @{
            (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
            (id)kCVPixelBufferWidthKey: @(m_width),
            (id)kCVPixelBufferHeightKey: @(m_height),
        };
        AVAssetWriterInputPixelBufferAdaptor* adaptor =
            [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:vIn
                                                                             sourcePixelBufferAttributes:pbAttrs];

        if (![writer canAddInput:vIn]) {
            m_lastError = "AVAssetWriter rejected video input";
            return false;
        }
        [writer addInput:vIn];

        NSDictionary* audioSettings = @{
            AVFormatIDKey: @(kAudioFormatMPEG4AAC),
            AVSampleRateKey: @(48000),
            AVNumberOfChannelsKey: @(2),
            AVEncoderBitRateKey: @(std::clamp(audioBitrateKbps, 64, 320) * 1000),
        };
        AVAssetWriterInput* aIn = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                                                    outputSettings:audioSettings];
        aIn.expectsMediaDataInRealTime = YES;
        if ([writer canAddInput:aIn]) {
            [writer addInput:aIn];
        } else {
            aIn = nil;
        }

        if (![writer startWriting]) {
            m_lastError = writer.error ? [[writer.error localizedDescription] UTF8String] : "AVAssetWriter startWriting failed";
            return false;
        }

        auto* impl = new AppleWriterImpl();
        impl->writer = writer;
        impl->videoInput = vIn;
        impl->adaptor = adaptor;
        impl->audioInput = aIn;

        AudioStreamBasicDescription asbd{};
        asbd.mSampleRate = 48000.0;
        asbd.mFormatID = kAudioFormatLinearPCM;
        asbd.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        asbd.mFramesPerPacket = 1;
        asbd.mChannelsPerFrame = 2;
        asbd.mBitsPerChannel = 32;
        asbd.mBytesPerFrame = 8;
        asbd.mBytesPerPacket = 8;
        CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &asbd, 0, nullptr, 0, nullptr, nullptr, &impl->audioFmt);

        m_impl = impl;
        m_active = true;
        return true;
    }
}

bool AppleAssetWriterEncoder::pushNv12Frame(uint8_t const* nv12Data, int width, int height, double ptsSec) {
    auto* impl = static_cast<AppleWriterImpl*>(m_impl);
    if (!impl || !m_active || !nv12Data) return false;
    std::lock_guard<std::mutex> lock(impl->mutex);

    @autoreleasepool {
        if (impl->writer.status != AVAssetWriterStatusWriting) return false;
        CMTime pts = CMTimeMakeWithSeconds(std::max(0.0, ptsSec), 90000);
        if (!impl->sessionStarted) {
            [impl->writer startSessionAtSourceTime:pts];
            impl->sessionStarted = true;
        }
        if (!impl->videoInput.readyForMoreMediaData) return true; // drop cleanly without stalling

        CVPixelBufferRef pb = nullptr;
        CVReturn cr = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, impl->adaptor.pixelBufferPool, &pb);
        if (cr != kCVReturnSuccess || !pb) return false;

        CVPixelBufferLockBaseAddress(pb, 0);
        uint8_t* yDst = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
        size_t yStride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
        uint8_t* uvDst = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
        size_t uvStride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);

        uint8_t const* ySrc = nv12Data;
        uint8_t const* uvSrc = nv12Data + static_cast<size_t>(width) * static_cast<size_t>(height);

        for (int r = 0; r < height; ++r) {
            std::memcpy(yDst + static_cast<size_t>(r) * yStride,
                        ySrc + static_cast<size_t>(r) * static_cast<size_t>(width),
                        static_cast<size_t>(width));
        }
        for (int r = 0; r < height / 2; ++r) {
            std::memcpy(uvDst + static_cast<size_t>(r) * uvStride,
                        uvSrc + static_cast<size_t>(r) * static_cast<size_t>(width),
                        static_cast<size_t>(width));
        }
        CVPixelBufferUnlockBaseAddress(pb, 0);

        BOOL ok = [impl->adaptor appendPixelBuffer:pb withPresentationTime:pts];
        CVPixelBufferRelease(pb);
        return ok == YES;
    }
}

bool AppleAssetWriterEncoder::pushPcmFloat(float const* interleavedStereo, size_t frames, double ptsSec) {
    auto* impl = static_cast<AppleWriterImpl*>(m_impl);
    if (!impl || !m_active || !impl->audioInput || !impl->audioFmt || !interleavedStereo || frames == 0) return false;
    std::lock_guard<std::mutex> lock(impl->mutex);

    @autoreleasepool {
        if (!impl->sessionStarted || impl->writer.status != AVAssetWriterStatusWriting) return true;
        if (!impl->audioInput.readyForMoreMediaData) return true;

        size_t const bytes = frames * 2 * sizeof(float);
        CMBlockBufferRef block = nullptr;
        if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, bytes, kCFAllocatorDefault,
                                               nullptr, 0, bytes, 0, &block) != kCMBlockBufferNoErr || !block) {
            return false;
        }
        CMBlockBufferReplaceDataBytes(interleavedStereo, block, 0, bytes);

        CMTime pts = CMTimeMakeWithSeconds(std::max(0.0, ptsSec), 48000);
        CMSampleBufferRef sample = nullptr;
        OSStatus sr = CMAudioSampleBufferCreateWithPacketDescriptions(
            kCFAllocatorDefault, block, TRUE, nullptr, nullptr,
            impl->audioFmt, static_cast<CMItemCount>(frames), pts, nullptr, &sample);
        CFRelease(block);
        if (sr != noErr || !sample) return false;

        BOOL ok = [impl->audioInput appendSampleBuffer:sample];
        CFRelease(sample);
        return ok == YES;
    }
}

void AppleAssetWriterEncoder::stop() {
    auto* impl = static_cast<AppleWriterImpl*>(m_impl);
    if (!impl) {
        m_active = false;
        return;
    }
    m_active = false;
    m_impl = nullptr;

    @autoreleasepool {
        if (impl->writer && impl->writer.status == AVAssetWriterStatusWriting) {
            [impl->videoInput markAsFinished];
            if (impl->audioInput) [impl->audioInput markAsFinished];
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [impl->writer finishWritingWithCompletionHandler:^{
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 4 * NSEC_PER_SEC));
        }
        if (impl->audioFmt) {
            CFRelease(impl->audioFmt);
            impl->audioFmt = nullptr;
        }
        impl->adaptor = nil;
        impl->videoInput = nil;
        impl->audioInput = nil;
        impl->writer = nil;
    }
    delete impl;
}

uint64_t AppleAssetWriterEncoder::outputBytes() const {
    if (m_outPath.empty()) return 0;
    std::error_code ec;
    auto sz = std::filesystem::file_size(m_outPath, ec);
    return ec ? 0 : static_cast<uint64_t>(sz);
}

} // namespace paimon::obs

#endif // __APPLE__
