#include "ObsCapabilities.hpp"
#include <Geode/Geode.hpp>

#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
#include "../platform/ObsAppleBridge.hpp"
#endif

#if defined(GEODE_IS_ANDROID)
#include <Geode/cocos/platform/android/jni/JniHelper.h>
#endif

namespace paimon::obs {

#if defined(GEODE_IS_ANDROID)
namespace {
bool clearException(JNIEnv* env) {
    if (env && env->ExceptionCheck()) {
        env->ExceptionClear();
        return true;
    }
    return false;
}

bool androidMicAvailable() {
    cocos2d::JniMethodInfo info;
    if (!cocos2d::JniHelper::getStaticMethodInfo(
            info, "org/cocos2dx/lib/Cocos2dxActivity", "getContext", "()Landroid/content/Context;")) {
        return false;
    }
    JNIEnv* env = info.env;
    jobject context = env->CallStaticObjectMethod(info.classID, info.methodID);
    env->DeleteLocalRef(info.classID);
    if (!context || clearException(env)) {
        if (context) env->DeleteLocalRef(context);
        return false;
    }

    int sdkInt = 0;
    jclass versionCls = env->FindClass("android/os/Build$VERSION");
    if (versionCls) {
        jfieldID sdkField = env->GetStaticFieldID(versionCls, "SDK_INT", "I");
        if (sdkField && !clearException(env)) {
            sdkInt = env->GetStaticIntField(versionCls, sdkField);
        } else {
            clearException(env);
        }
        env->DeleteLocalRef(versionCls);
    } else {
        clearException(env);
    }
    if (sdkInt < 26) {
        env->DeleteLocalRef(context);
        return false;
    }

    bool granted = false;
    jclass cls = env->GetObjectClass(context);
    jmethodID check = cls ? env->GetMethodID(cls, "checkSelfPermission", "(Ljava/lang/String;)I") : nullptr;
    if (cls) env->DeleteLocalRef(cls);
    if (check && !clearException(env)) {
        jstring perm = env->NewStringUTF("android.permission.RECORD_AUDIO");
        if (perm) {
            jint result = env->CallIntMethod(context, check, perm);
            env->DeleteLocalRef(perm);
            if (!clearException(env)) granted = (result == 0);
        } else {
            clearException(env);
        }
    } else {
        clearException(env);
    }
    env->DeleteLocalRef(context);
    return granted;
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
