#include "ObsCapabilities.hpp"
#include <Geode/Geode.hpp>

#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
#include "../platform/ObsAppleBridge.hpp"
#endif

#if defined(GEODE_IS_ANDROID)
#include <android/api-level.h>
#include <Geode/utils/permission.hpp>
#endif

namespace paimon::obs {

#if defined(GEODE_IS_ANDROID)
namespace {
bool androidMicAvailable() {
    if (android_get_device_api_level() < 26) {
        return false;
    }
    return geode::utils::permission::getPermissionStatus(
        geode::utils::permission::Permission::RecordAudio
    );
}
} // namespace
#endif

std::vector<EncoderBackend> ObsPlatformCaps::platformEncoders() const {
#if defined(GEODE_IS_WINDOWS)
    return {
        EncoderBackend::Auto,
        EncoderBackend::NvencH264,
        EncoderBackend::NvencHevc,
        EncoderBackend::NvencAv1,
        EncoderBackend::AmfH264,
        EncoderBackend::AmfHevc,
        EncoderBackend::QsvH264,
        EncoderBackend::QsvHevc,
        EncoderBackend::MediaFoundation,
        EncoderBackend::X264,
    };
#elif defined(GEODE_IS_MACOS)
    return {
        EncoderBackend::Auto,
        EncoderBackend::VideoToolboxH264,
        EncoderBackend::VideoToolboxHevc,
        EncoderBackend::X264,
    };
#elif defined(GEODE_IS_IOS)
    return {
        EncoderBackend::Auto,
        EncoderBackend::VideoToolboxH264,
        EncoderBackend::VideoToolboxHevc,
    };
#elif defined(GEODE_IS_ANDROID)
    return {
        EncoderBackend::Auto,
        EncoderBackend::AndroidMediaCodecH264,
        EncoderBackend::AndroidMediaCodecHevc,
    };
#else
    return {
        EncoderBackend::Auto,
        EncoderBackend::NvencH264,
        EncoderBackend::NvencHevc,
        EncoderBackend::X264,
    };
#endif
}

ObsPlatformCaps const& platformCaps() {
    static ObsPlatformCaps const s_caps = []() {
        ObsPlatformCaps c;
#if defined(GEODE_IS_WINDOWS)
        c.supportsFfmpeg = true;
        c.supportsNativeEncoder = true;
        c.supportsStreaming = true;
        c.supportsReplayBuffer = true;
        c.supportsMicCapture = true;
        c.supportsDesktopAudio = true;
        c.supportsWebcam = true;
        c.supportsMultiTrackAudio = true;
        c.platformName = "Windows";
        c.nativeEncoderLabel = "MediaFoundation H.264";
        c.micBackendLabel = "WASAPI";
#elif defined(GEODE_IS_MACOS)
        c.supportsFfmpeg = true;
        c.supportsNativeEncoder = true;
        c.supportsStreaming = true;
        c.supportsReplayBuffer = true;
        c.supportsMicCapture = appleHasMicrophonePermissionDescription();
        c.supportsDesktopAudio = false;
        c.supportsWebcam = appleHasCameraPermissionDescription();
        c.supportsMultiTrackAudio = true;
        c.platformName = "macOS";
        c.nativeEncoderLabel = "Apple VideoToolbox H.264/HEVC";
        c.micBackendLabel = "CoreAudio";
#elif defined(GEODE_IS_IOS)
        c.supportsFfmpeg = false;
        c.supportsNativeEncoder = true;
        c.supportsStreaming = false;
        c.supportsReplayBuffer = false;
        c.supportsMicCapture = appleHasMicrophonePermissionDescription();
        c.supportsDesktopAudio = false;
        c.supportsWebcam = appleHasCameraPermissionDescription();
        c.supportsMultiTrackAudio = false;
        c.platformName = "iOS";
        c.nativeEncoderLabel = "Apple VideoToolbox H.264/HEVC";
        c.micBackendLabel = "AudioQueue";
#elif defined(GEODE_IS_ANDROID)
        bool const androidMic = androidMicAvailable();
        c.supportsFfmpeg = false;
        c.supportsNativeEncoder = true;
        c.supportsStreaming = false;
        c.supportsReplayBuffer = true;
        c.supportsMicCapture = androidMic;
        c.supportsDesktopAudio = false;
        c.supportsWebcam = false;
        c.supportsMultiTrackAudio = false;
        c.platformName = "Android";
        c.nativeEncoderLabel = "Android MediaCodec H.264/HEVC";
        c.micBackendLabel = androidMic ? "AAudio" : "Unavailable (API 26+/RECORD_AUDIO)";
#else
        c.supportsFfmpeg = true;
        c.supportsNativeEncoder = false;
        c.supportsStreaming = true;
        c.supportsReplayBuffer = true;
        c.supportsMicCapture = false;
        c.supportsDesktopAudio = false;
        c.supportsWebcam = false;
        c.supportsMultiTrackAudio = true;
        c.platformName = "Unsupported";
        c.nativeEncoderLabel = "FFmpeg";
        c.micBackendLabel = "None";
#endif
        return c;
    }();
    return s_caps;
}

} // namespace paimon::obs
