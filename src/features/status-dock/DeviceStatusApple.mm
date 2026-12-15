#include <Geode/platform/cplatform.h>

#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)

#include "DeviceStatus.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <dispatch/dispatch.h>

#if defined(GEODE_IS_MACOS)
#include <CoreAudio/CoreAudio.h>
#ifndef kAudioObjectPropertyElementMain
#define kAudioObjectPropertyElementMain 0
#endif
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/ps/IOPSKeys.h>
#endif

#if defined(GEODE_IS_IOS)
#import <UIKit/UIKit.h>
#endif

namespace paimon::statusdock {

namespace {

float clamp01(float v) {
    return std::clamp(v, 0.f, 1.f);
}

#if defined(GEODE_IS_MACOS)

AudioDeviceID defaultOutput() {
    AudioDeviceID device = kAudioObjectUnknown;
    UInt32 size = sizeof(device);
    AudioObjectPropertyAddress addr{
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, &device) != noErr) {
        return kAudioObjectUnknown;
    }
    return device;
}

// Many outputs (built-in speakers, USB DACs) expose no main volume element, only one per
// channel (1 = left, 2 = right). Those are read as an average and written together so the
// balance is kept and both sides change.
bool deviceVolume(AudioDeviceID device, bool write, float& level) {
    if (device == kAudioObjectUnknown) return false;
    AudioObjectPropertyAddress addr{
        kAudioDevicePropertyVolumeScalar,
        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    UInt32 elements[2] = {};
    int count = 0;
    if (AudioObjectHasProperty(device, &addr)) {
        elements[count++] = kAudioObjectPropertyElementMain;
    } else {
        for (UInt32 channel = 1; channel <= 2; ++channel) {
            addr.mElement = channel;
            if (AudioObjectHasProperty(device, &addr)) elements[count++] = channel;
        }
    }
    if (count == 0) return false;

    if (!write) {
        float sum = 0.f;
        int samples = 0;
        for (int i = 0; i < count; ++i) {
            addr.mElement = elements[i];
            Float32 value = 0.f;
            UInt32 size = sizeof(value);
            if (AudioObjectGetPropertyData(device, &addr, 0, nullptr, &size, &value) != noErr) continue;
            sum += value;
            ++samples;
        }
        if (samples == 0) return false;
        level = clamp01(sum / static_cast<float>(samples));
        return true;
    }

    Float32 const value = clamp01(level);
    bool wrote = false;
    for (int i = 0; i < count; ++i) {
        addr.mElement = elements[i];
        Boolean settable = false;
        if (AudioObjectIsPropertySettable(device, &addr, &settable) != noErr || !settable) continue;
        if (AudioObjectSetPropertyData(device, &addr, 0, nullptr, sizeof(value), &value) == noErr) wrote = true;
    }
    return wrote;
}

#endif

} // namespace

PowerInfo readPower() {
    PowerInfo info;
#if defined(GEODE_IS_IOS)
    info.desktop = false;
    UIDevice* device = UIDevice.currentDevice;
    device.batteryMonitoringEnabled = YES;
    float level = device.batteryLevel;
    if (level >= 0.f) {
        info.hasBattery = true;
        info.percent = std::clamp(static_cast<int>(std::lround(level * 100.f)), 0, 100);
        auto state = device.batteryState;
        info.charging = state == UIDeviceBatteryStateCharging || state == UIDeviceBatteryStateFull;
    }
#else
    info.desktop = true;
    CFTypeRef blob = IOPSCopyPowerSourcesInfo();
    if (!blob) return info;
    CFArrayRef list = IOPSCopyPowerSourcesList(blob);
    if (!list) {
        CFRelease(blob);
        return info;
    }
    CFIndex count = CFArrayGetCount(list);
    for (CFIndex i = 0; i < count; ++i) {
        CFTypeRef source = CFArrayGetValueAtIndex(list, i);
        CFDictionaryRef desc = IOPSGetPowerSourceDescription(blob, source);
        if (!desc) continue;
        CFStringRef type = static_cast<CFStringRef>(CFDictionaryGetValue(desc, CFSTR(kIOPSTypeKey)));
        if (!type || CFStringCompare(type, CFSTR(kIOPSInternalBatteryType), 0) != kCFCompareEqualTo) continue;
        CFNumberRef cap = static_cast<CFNumberRef>(CFDictionaryGetValue(desc, CFSTR(kIOPSCurrentCapacityKey)));
        CFNumberRef max = static_cast<CFNumberRef>(CFDictionaryGetValue(desc, CFSTR(kIOPSMaxCapacityKey)));
        int current = 0;
        int maximum = 0;
        if (cap) CFNumberGetValue(cap, kCFNumberIntType, &current);
        if (max) CFNumberGetValue(max, kCFNumberIntType, &maximum);
        if (maximum <= 0) continue;
        info.hasBattery = true;
        info.percent = std::clamp(static_cast<int>(std::lround(100.0 * current / maximum)), 0, 100);
        CFStringRef state = static_cast<CFStringRef>(CFDictionaryGetValue(desc, CFSTR(kIOPSPowerSourceStateKey)));
        info.charging = state && CFStringCompare(state, CFSTR(kIOPSACPowerValue), 0) == kCFCompareEqualTo;
        break;
    }
    CFRelease(list);
    CFRelease(blob);
#endif
    return info;
}

RadioInfo readRadio() {
    RadioInfo info;
    // SCNetworkReachabilityGetFlags can block on DNS for name-based targets.
    // Keep one session-wide probe scheduled on a background queue and only
    // read the cached result from the render thread.
    static dispatch_queue_t radioQueue = nil;
    static SCNetworkReachabilityRef radioTarget = nullptr;
    static std::mutex radioMutex;
    static bool radioStarted = false;
    static bool radioKnown = false;
    static int radioBars = 0;

    auto applyFlags = [](SCNetworkReachabilityFlags flags) {
        bool const reachable = (flags & kSCNetworkReachabilityFlagsReachable) != 0;
        bool const needsConnection = (flags & kSCNetworkReachabilityFlagsConnectionRequired) != 0;
        std::lock_guard<std::mutex> lock(radioMutex);
        radioKnown = true;
        radioBars = (reachable && !needsConnection) ? 3 : 0;
    };
    (void)applyFlags;

    struct Context {
        void (*apply)(SCNetworkReachabilityFlags);
    };
    static Context context{applyFlags};

    {
        std::lock_guard<std::mutex> lock(radioMutex);
        if (!radioStarted) {
            radioStarted = true;
            SCNetworkReachabilityRef target = SCNetworkReachabilityCreateWithName(nullptr, "www.boomlings.com");
            if (!target) {
                radioStarted = false;
            } else {
                SCNetworkReachabilityContext cbCtx{0, &context, nullptr, nullptr, nullptr};
                auto callback = +[](SCNetworkReachabilityRef, SCNetworkReachabilityFlags flags, void* info) {
                    if (!info) return;
                    auto* ctx = static_cast<Context*>(info);
                    if (ctx && ctx->apply) ctx->apply(flags);
                };
                if (SCNetworkReachabilitySetCallback(target, callback, &cbCtx)) {
                    dispatch_queue_t queue = dispatch_queue_create("com.paimbnails.radio", DISPATCH_QUEUE_SERIAL);
                    if (queue) {
                        radioQueue = queue;
                        SCNetworkReachabilitySetDispatchQueue(target, queue);
                    } else {
                        SCNetworkReachabilityScheduleWithRunLoop(target, CFRunLoopGetMain(), kCFRunLoopDefaultMode);
                    }
                    radioTarget = target; // session-wide, released with the process
                } else {
                    CFRelease(target);
                    radioStarted = false;
                }
            }
        }
        info.known = radioKnown;
        info.bars = radioBars;
        (void)radioQueue;
        (void)radioTarget;
    }
    return info;
}

SystemVolume readSystemVolume() {
    SystemVolume out;
#if defined(GEODE_IS_MACOS)
    float level = 0.f;
    if (!deviceVolume(defaultOutput(), false, level)) return out;
    out.available = true;
    out.level = level;
#endif
    return out;
}

bool writeSystemVolume(float level) {
#if defined(GEODE_IS_MACOS)
    return deviceVolume(defaultOutput(), true, level);
#else
    (void)level;
    return false;
#endif
}

} // namespace paimon::statusdock

#endif
