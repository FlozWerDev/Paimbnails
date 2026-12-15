#include "DeviceStatus.hpp"

#include <Geode/platform/cplatform.h>

#include <algorithm>
#include <cmath>
#include <string>

#if !defined(GEODE_IS_MACOS) && !defined(GEODE_IS_IOS)

#if defined(GEODE_IS_WINDOWS)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <wlanapi.h>
#include <Geode/loader/Mod.hpp>
#elif defined(GEODE_IS_ANDROID)
#include <Geode/cocos/platform/android/jni/JniHelper.h>
#endif

namespace paimon::statusdock {

namespace {

float clamp01(float v) {
    return std::clamp(v, 0.f, 1.f);
}

#if defined(GEODE_IS_WINDOWS)

constexpr char const* kSessionLevelKey = "status-dock-session-volume";

// Wine/Proton exports wine_get_version from ntdll.
bool runningUnderWine() {
    static bool const wine = [] {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        return ntdll && GetProcAddress(ntdll, "wine_get_version") != nullptr;
    }();
    return wine;
}

template <class T>
void releaseCom(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

// Native Windows drives the default device's master volume. Wine's IAudioEndpointVolume
// is a stub (GetMasterVolumeLevelScalar always reports 1.0, the setter returns E_NOTIMPL)
// and cannot reach the Linux mixer, so there the row drives this process' audio session,
// which winepulse/winealsa apply to the game's output. Wine does not persist that level,
// so it is saved and reapplied.
struct Endpoint {
    IMMDeviceEnumerator* enumerator = nullptr;
    IAudioEndpointVolume* volume = nullptr;
    ISimpleAudioVolume* session = nullptr;
    std::wstring deviceId;
    bool comTried = false;
    bool comReady = false;
    bool sessionMode = runningUnderWine();
    float sessionLevel = -1.f;

    bool bound() const {
        return sessionMode ? session != nullptr : volume != nullptr;
    }

    void unbind() {
        releaseCom(volume);
        releaseCom(session);
        deviceId.clear();
    }

    bool initCom() {
        if (!comTried) {
            comTried = true;
            HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            // RPC_E_CHANGED_MODE: this thread already has COM in the other model, still usable.
            comReady = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
        }
        if (comReady && !enumerator) {
            HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
            if (FAILED(hr)) enumerator = nullptr;
        }
        return enumerator != nullptr;
    }

    float savedSessionLevel() {
        if (sessionLevel < 0.f) {
            sessionLevel = clamp01(geode::Mod::get()->getSavedValue<float>(kSessionLevelKey, 1.f));
        }
        return sessionLevel;
    }

    // checkDevice re-resolves the default output so a device switch is followed.
    bool ensure(bool checkDevice) {
        if (bound() && !checkDevice) return true;
        if (!initCom()) return false;

        IMMDevice* device = nullptr;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
            unbind();
            return false;
        }
        std::wstring current;
        LPWSTR id = nullptr;
        if (SUCCEEDED(device->GetId(&id)) && id) {
            current = id;
            CoTaskMemFree(id);
        }
        if (bound() && !current.empty() && current == deviceId) {
            device->Release();
            return true;
        }

        unbind();
        HRESULT hr = E_FAIL;
        if (sessionMode) {
            IAudioSessionManager* manager = nullptr;
            hr = device->Activate(__uuidof(IAudioSessionManager), CLSCTX_ALL, nullptr,
                reinterpret_cast<void**>(&manager));
            if (SUCCEEDED(hr) && manager) {
                hr = manager->GetSimpleAudioVolume(nullptr, FALSE, &session);
                manager->Release();
            }
            if (FAILED(hr)) session = nullptr;
        } else {
            hr = device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                reinterpret_cast<void**>(&volume));
            if (FAILED(hr)) volume = nullptr;
        }
        device->Release();
        if (!bound()) return false;
        deviceId = current;
        if (sessionMode) session->SetMasterVolume(savedSessionLevel(), nullptr);
        return true;
    }

    bool read(float& level) {
        if (!ensure(true)) return false;
        HRESULT const hr = sessionMode
            ? session->GetMasterVolume(&level)
            : volume->GetMasterVolumeLevelScalar(&level);
        if (FAILED(hr)) {
            unbind();
            return false;
        }
        level = clamp01(level);
        return true;
    }

    bool write(float level) {
        if (!ensure(false)) return false;
        if (sessionMode) {
            if (FAILED(session->SetMasterVolume(level, nullptr))) {
                unbind();
                return false;
            }
            sessionLevel = level;
            geode::Mod::get()->setSavedValue<float>(kSessionLevelKey, level);
            return true;
        }
        HRESULT const hr = volume->SetMasterVolumeLevelScalar(level, nullptr);
        if (SUCCEEDED(hr)) return true;
        unbind();
        // Wine builds that hide wine_get_version still have the stubbed endpoint.
        if (hr == E_NOTIMPL) {
            sessionMode = true;
            return write(level);
        }
        return false;
    }
};

Endpoint& endpoint() {
    // Per-thread COM apartment: the dock polls from a worker while volume
    // scroll reads/writes on the main thread.
    static thread_local Endpoint* slot = new Endpoint();
    return *slot;
}

#elif defined(GEODE_IS_ANDROID)

struct LocalRef {
    JNIEnv* env = nullptr;
    jobject obj = nullptr;
    LocalRef(JNIEnv* e, jobject o) : env(e), obj(o) {}
    ~LocalRef() { if (env && obj) env->DeleteLocalRef(obj); }
    LocalRef(LocalRef const&) = delete;
    LocalRef& operator=(LocalRef const&) = delete;
};

bool clearIfException(JNIEnv* env) {
    if (!env || !env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

jobject androidContext(JNIEnv*& env) {
    cocos2d::JniMethodInfo info;
    char const* classes[] = {
        "org/cocos2dx/lib/Cocos2dxActivity",
        "org/cocos2dx/lib/Cocos2dxHelper",
    };
    char const* methods[] = {"getContext", "getActivity"};
    char const* sigs[] = {"()Landroid/content/Context;", "()Landroid/app/Activity;"};
    for (int i = 0; i < 2; ++i) {
        if (!cocos2d::JniHelper::getStaticMethodInfo(info, classes[i], methods[i], sigs[i])) continue;
        env = info.env;
        jobject ctx = env->CallStaticObjectMethod(info.classID, info.methodID);
        env->DeleteLocalRef(info.classID);
        if (clearIfException(env) || !ctx) continue;
        return ctx;
    }
    env = nullptr;
    return nullptr;
}

jobject systemService(JNIEnv* env, jobject context, char const* name) {
    if (!env || !context) return nullptr;
    jclass cls = env->GetObjectClass(context);
    if (!cls) {
        clearIfException(env);
        return nullptr;
    }
    jmethodID get = env->GetMethodID(cls, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    env->DeleteLocalRef(cls);
    if (!get) {
        clearIfException(env);
        return nullptr;
    }
    jstring key = env->NewStringUTF(name);
    jobject service = env->CallObjectMethod(context, get, key);
    env->DeleteLocalRef(key);
    if (clearIfException(env)) return nullptr;
    return service;
}

bool androidHasPermission(JNIEnv* env, jobject context, char const* permission) {
    if (!env || !context || !permission) return false;
    jclass cls = env->GetObjectClass(context);
    if (!cls) {
        clearIfException(env);
        return false;
    }
    jmethodID check = env->GetMethodID(cls, "checkSelfPermission", "(Ljava/lang/String;)I");
    env->DeleteLocalRef(cls);
    if (!check) {
        clearIfException(env);
        return false;
    }
    jstring perm = env->NewStringUTF(permission);
    if (!perm) {
        clearIfException(env);
        return false;
    }
    jint result = env->CallIntMethod(context, check, perm);
    env->DeleteLocalRef(perm);
    if (clearIfException(env)) return false;
    return result == 0; // PackageManager.PERMISSION_GRANTED
}

#endif

} // namespace

PowerInfo readPower() {
    PowerInfo info;
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    info.desktop = false;
#else
    info.desktop = true;
#endif

#if defined(GEODE_IS_WINDOWS)
    SYSTEM_POWER_STATUS status{};
    if (GetSystemPowerStatus(&status)) {
        bool const noBattery = status.BatteryFlag == 128 || status.BatteryLifePercent == 255;
        if (!noBattery) {
            info.hasBattery = true;
            info.percent = std::clamp(static_cast<int>(status.BatteryLifePercent), 0, 100);
            info.charging = status.ACLineStatus == 1 || (status.BatteryFlag & 8) != 0;
        }
    }
#elif defined(GEODE_IS_ANDROID)
    JNIEnv* env = nullptr;
    jobject context = androidContext(env);
    LocalRef contextRef(env, context);
    if (!env || !context) return info;
    jclass filterCls = env->FindClass("android/content/IntentFilter");
    if (!filterCls) {
        clearIfException(env);
        return info;
    }
    LocalRef filterClsRef(env, filterCls);
    jmethodID ctor = env->GetMethodID(filterCls, "<init>", "(Ljava/lang/String;)V");
    if (!ctor) {
        clearIfException(env);
        return info;
    }
    jstring action = env->NewStringUTF("android.intent.action.BATTERY_CHANGED");
    jobject filter = env->NewObject(filterCls, ctor, action);
    env->DeleteLocalRef(action);
    LocalRef filterRef(env, filter);
    if (!filter || clearIfException(env)) return info;
    jclass ctxCls = env->GetObjectClass(context);
    jmethodID reg = ctxCls
        ? env->GetMethodID(ctxCls, "registerReceiver",
            "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)Landroid/content/Intent;")
        : nullptr;
    if (ctxCls) env->DeleteLocalRef(ctxCls);
    if (!reg) {
        clearIfException(env);
        return info;
    }
    jobject intent = env->CallObjectMethod(context, reg, nullptr, filter);
    LocalRef intentRef(env, intent);
    if (!intent || clearIfException(env)) return info;
    jclass intentCls = env->GetObjectClass(intent);
    jmethodID extra = intentCls
        ? env->GetMethodID(intentCls, "getIntExtra", "(Ljava/lang/String;I)I")
        : nullptr;
    if (intentCls) env->DeleteLocalRef(intentCls);
    if (!extra) {
        clearIfException(env);
        return info;
    }
    jstring levelKey = env->NewStringUTF("level");
    jstring scaleKey = env->NewStringUTF("scale");
    jstring statusKey = env->NewStringUTF("status");
    jint level = env->CallIntMethod(intent, extra, levelKey, -1);
    jint scale = env->CallIntMethod(intent, extra, scaleKey, 100);
    jint state = env->CallIntMethod(intent, extra, statusKey, -1);
    env->DeleteLocalRef(levelKey);
    env->DeleteLocalRef(scaleKey);
    env->DeleteLocalRef(statusKey);
    if (clearIfException(env) || level < 0 || scale <= 0) return info;
    info.hasBattery = true;
    info.percent = std::clamp(static_cast<int>(std::lround(100.0 * level / scale)), 0, 100);
    info.charging = state == 2 || state == 5;
#endif
    return info;
}

RadioInfo readRadio() {
    RadioInfo info;
#if defined(GEODE_IS_WINDOWS)
    HANDLE client = nullptr;
    DWORD negotiated = 0;
    if (WlanOpenHandle(2, nullptr, &negotiated, &client) != ERROR_SUCCESS) return info;
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(client, nullptr, &list) != ERROR_SUCCESS || !list) {
        WlanCloseHandle(client, nullptr);
        return info;
    }
    info.known = true;
    for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
        auto const& iface = list->InterfaceInfo[i];
        if (iface.isState != wlan_interface_state_connected) continue;
        PWLAN_CONNECTION_ATTRIBUTES attr = nullptr;
        DWORD size = 0;
        WLAN_OPCODE_VALUE_TYPE opcode{};
        if (WlanQueryInterface(client, &iface.InterfaceGuid, wlan_intf_opcode_current_connection,
                nullptr, &size, reinterpret_cast<PVOID*>(&attr), &opcode) == ERROR_SUCCESS && attr) {
            int quality = static_cast<int>(attr->wlanAssociationAttributes.wlanSignalQuality);
            info.bars = quality >= 70 ? 3 : quality >= 40 ? 2 : 1;
            WlanFreeMemory(attr);
        } else {
            info.bars = 2;
        }
        break;
    }
    WlanFreeMemory(list);
    WlanCloseHandle(client, nullptr);
#elif defined(GEODE_IS_ANDROID)
    JNIEnv* env = nullptr;
    jobject context = androidContext(env);
    LocalRef contextRef(env, context);
    if (!env || !context) return info;
    jobject wifi = systemService(env, context, "wifi");
    LocalRef wifiRef(env, wifi);
    if (!wifi) return info;
    jclass wifiCls = env->GetObjectClass(wifi);
    jmethodID getInfo = wifiCls ? env->GetMethodID(wifiCls, "getConnectionInfo", "()Landroid/net/wifi/WifiInfo;") : nullptr;
    if (wifiCls) env->DeleteLocalRef(wifiCls);
    if (!getInfo) {
        clearIfException(env);
        return info;
    }
    jobject connection = env->CallObjectMethod(wifi, getInfo);
    LocalRef connectionRef(env, connection);
    if (!connection || clearIfException(env)) return info;
    jclass infoCls = env->GetObjectClass(connection);
    jmethodID rssiMethod = infoCls ? env->GetMethodID(infoCls, "getRssi", "()I") : nullptr;
    if (infoCls) env->DeleteLocalRef(infoCls);
    if (!rssiMethod) {
        clearIfException(env);
        return info;
    }
    jint rssi = env->CallIntMethod(connection, rssiMethod);
    if (clearIfException(env)) return info;
    info.known = true;
    if (rssi < 0 && rssi > -110) {
        info.bars = rssi >= -55 ? 3 : rssi >= -67 ? 2 : 1;
    }
#endif
    return info;
}

SystemVolume readSystemVolume() {
    SystemVolume out;
#if defined(GEODE_IS_WINDOWS)
    float level = 0.f;
    if (!endpoint().read(level)) return out;
    out.available = true;
    out.appOnly = endpoint().sessionMode;
    out.level = level;
#elif defined(GEODE_IS_ANDROID)
    JNIEnv* env = nullptr;
    jobject context = androidContext(env);
    LocalRef contextRef(env, context);
    if (!env || !context) return out;
    if (!androidHasPermission(env, context, "android.permission.MODIFY_AUDIO_SETTINGS")) return out;
    jobject audio = systemService(env, context, "audio");
    LocalRef audioRef(env, audio);
    if (!audio) return out;
    jclass cls = env->GetObjectClass(audio);
    if (!cls) {
        clearIfException(env);
        return out;
    }
    jmethodID getCur = env->GetMethodID(cls, "getStreamVolume", "(I)I");
    jmethodID getMax = env->GetMethodID(cls, "getStreamMaxVolume", "(I)I");
    env->DeleteLocalRef(cls);
    if (!getCur || !getMax) {
        clearIfException(env);
        return out;
    }
    constexpr jint kStreamMusic = 3;
    jint cur = env->CallIntMethod(audio, getCur, kStreamMusic);
    jint max = env->CallIntMethod(audio, getMax, kStreamMusic);
    if (clearIfException(env) || max <= 0) return out;
    out.available = true;
    out.level = clamp01(static_cast<float>(cur) / static_cast<float>(max));
#endif
    return out;
}

bool writeSystemVolume(float level) {
    level = clamp01(level);
#if defined(GEODE_IS_WINDOWS)
    return endpoint().write(level);
#elif defined(GEODE_IS_ANDROID)
    JNIEnv* env = nullptr;
    jobject context = androidContext(env);
    LocalRef contextRef(env, context);
    if (!env || !context) return false;
    if (!androidHasPermission(env, context, "android.permission.MODIFY_AUDIO_SETTINGS")) return false;
    jobject audio = systemService(env, context, "audio");
    LocalRef audioRef(env, audio);
    if (!audio) return false;
    jclass cls = env->GetObjectClass(audio);
    if (!cls) {
        clearIfException(env);
        return false;
    }
    jmethodID getMax = env->GetMethodID(cls, "getStreamMaxVolume", "(I)I");
    jmethodID setVol = env->GetMethodID(cls, "setStreamVolume", "(III)V");
    env->DeleteLocalRef(cls);
    if (!getMax || !setVol) {
        clearIfException(env);
        return false;
    }
    constexpr jint kStreamMusic = 3;
    jint max = env->CallIntMethod(audio, getMax, kStreamMusic);
    if (clearIfException(env) || max <= 0) return false;
    jint step = static_cast<jint>(std::lround(level * static_cast<float>(max)));
    step = std::clamp(step, static_cast<jint>(0), max);
    env->CallVoidMethod(audio, setVol, kStreamMusic, step, 0);
    return !clearIfException(env);
#else
    (void)level;
    return false;
#endif
}

} // namespace paimon::statusdock

#endif
