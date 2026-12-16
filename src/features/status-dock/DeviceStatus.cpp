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
#include <android/api-level.h>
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

JNIEnv* getAttachedJniEnv() {
    JavaVM* vm = cocos2d::JniHelper::getJavaVM();
    if (!vm) return nullptr;
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) {
        return nullptr;
    }
    if (env->ExceptionCheck()) {
        return nullptr;
    }
    return env;
}

jobject unwrapWeakReference(JNIEnv* env, jobject weakRef) {
    if (!env || !weakRef) return nullptr;
    jclass weakCls = env->GetObjectClass(weakRef);
    LocalRef weakClsRef(env, weakCls);
    if (!weakCls || clearIfException(env)) return nullptr;
    jmethodID getMethod = env->GetMethodID(weakCls, "get", "()Ljava/lang/Object;");
    if (!getMethod || clearIfException(env)) return nullptr;
    jobject target = env->CallObjectMethod(weakRef, getMethod);
    if (clearIfException(env) || !target) {
        if (target) env->DeleteLocalRef(target);
        return nullptr;
    }
    return target;
}

enum class ContextStrategy {
    Unknown,
    BaseRobTopGetMe,
    BaseRobTopFieldMe,
    ActivityThread,
    CocosActivity,
    CocosHelper,
    Unavailable,
};

jobject tryContextStrategy(JNIEnv* env, ContextStrategy strategy, bool& methodAvailable) {
    methodAvailable = false;
    switch (strategy) {
        case ContextStrategy::BaseRobTopGetMe: {
            jclass cls = env->FindClass("com/customRobTop/BaseRobTopActivity");
            LocalRef clsRef(env, cls);
            if (!cls || clearIfException(env)) return nullptr;
            jfieldID instanceField = env->GetStaticFieldID(
                cls, "INSTANCE", "Lcom/customRobTop/BaseRobTopActivity;");
            if (!instanceField || clearIfException(env)) return nullptr;
            jmethodID getMe = env->GetMethodID(cls, "getMe", "()Ljava/lang/ref/WeakReference;");
            if (!getMe || clearIfException(env)) return nullptr;
            methodAvailable = true;
            jobject instance = env->GetStaticObjectField(cls, instanceField);
            LocalRef instanceRef(env, instance);
            if (!instance || clearIfException(env)) return nullptr;
            jobject weakRef = env->CallObjectMethod(instance, getMe);
            LocalRef weakRefHolder(env, weakRef);
            if (!weakRef || clearIfException(env)) return nullptr;
            return unwrapWeakReference(env, weakRef);
        }
        case ContextStrategy::BaseRobTopFieldMe: {
            jclass cls = env->FindClass("com/customRobTop/BaseRobTopActivity");
            LocalRef clsRef(env, cls);
            if (!cls || clearIfException(env)) return nullptr;
            jfieldID meField = env->GetStaticFieldID(cls, "me", "Ljava/lang/ref/WeakReference;");
            if (!meField || clearIfException(env)) return nullptr;
            methodAvailable = true;
            jobject weakRef = env->GetStaticObjectField(cls, meField);
            LocalRef weakRefHolder(env, weakRef);
            if (!weakRef || clearIfException(env)) return nullptr;
            return unwrapWeakReference(env, weakRef);
        }
        case ContextStrategy::ActivityThread: {
            jclass cls = env->FindClass("android/app/ActivityThread");
            LocalRef clsRef(env, cls);
            if (!cls || clearIfException(env)) return nullptr;
            jmethodID currentApp = env->GetStaticMethodID(
                cls, "currentApplication", "()Landroid/app/Application;");
            if (!currentApp || clearIfException(env)) return nullptr;
            methodAvailable = true;
            jobject app = env->CallStaticObjectMethod(cls, currentApp);
            if (clearIfException(env) || !app) {
                if (app) env->DeleteLocalRef(app);
                return nullptr;
            }
            return app;
        }
        case ContextStrategy::CocosActivity: {
            jclass cls = env->FindClass("org/cocos2dx/lib/Cocos2dxActivity");
            LocalRef clsRef(env, cls);
            if (!cls || clearIfException(env)) return nullptr;
            jmethodID getContext = env->GetStaticMethodID(
                cls, "getContext", "()Landroid/content/Context;");
            if (!getContext || clearIfException(env)) return nullptr;
            methodAvailable = true;
            jobject ctx = env->CallStaticObjectMethod(cls, getContext);
            if (clearIfException(env) || !ctx) {
                if (ctx) env->DeleteLocalRef(ctx);
                return nullptr;
            }
            return ctx;
        }
        case ContextStrategy::CocosHelper: {
            jclass cls = env->FindClass("org/cocos2dx/lib/Cocos2dxHelper");
            LocalRef clsRef(env, cls);
            if (!cls || clearIfException(env)) return nullptr;
            jmethodID getActivity = env->GetStaticMethodID(
                cls, "getActivity", "()Landroid/app/Activity;");
            if (!getActivity || clearIfException(env)) return nullptr;
            methodAvailable = true;
            jobject act = env->CallStaticObjectMethod(cls, getActivity);
            if (clearIfException(env) || !act) {
                if (act) env->DeleteLocalRef(act);
                return nullptr;
            }
            return act;
        }
        case ContextStrategy::Unknown:
        case ContextStrategy::Unavailable:
            return nullptr;
    }
    return nullptr;
}

jobject androidContext(JNIEnv*& env) {
    env = getAttachedJniEnv();
    if (!env) return nullptr;

    static ContextStrategy cachedStrategy = ContextStrategy::Unknown;
    if (cachedStrategy == ContextStrategy::Unavailable) {
        env = nullptr;
        return nullptr;
    }
    if (cachedStrategy != ContextStrategy::Unknown) {
        bool available = false;
        jobject ctx = tryContextStrategy(env, cachedStrategy, available);
        if (ctx) return ctx;
        if (available) {
            env = nullptr;
            return nullptr;
        }
        cachedStrategy = ContextStrategy::Unknown;
    }

    constexpr ContextStrategy kOrder[] = {
        ContextStrategy::BaseRobTopGetMe,
        ContextStrategy::BaseRobTopFieldMe,
        ContextStrategy::ActivityThread,
        ContextStrategy::CocosActivity,
        ContextStrategy::CocosHelper,
    };
    ContextStrategy fallbackAvailable = ContextStrategy::Unavailable;
    for (ContextStrategy strategy : kOrder) {
        bool available = false;
        jobject ctx = tryContextStrategy(env, strategy, available);
        if (ctx) {
            cachedStrategy = strategy;
            return ctx;
        }
        if (available && fallbackAvailable == ContextStrategy::Unavailable) {
            fallbackAvailable = strategy;
        }
    }
    cachedStrategy = fallbackAvailable;
    env = nullptr;
    return nullptr;
}

jobject systemService(JNIEnv* env, jobject context, char const* name) {
    if (!env || !context) return nullptr;
    jclass cls = env->GetObjectClass(context);
    LocalRef clsRef(env, cls);
    if (!cls || clearIfException(env)) return nullptr;
    jmethodID get = env->GetMethodID(cls, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    if (!get || clearIfException(env)) return nullptr;
    jstring key = env->NewStringUTF(name);
    LocalRef keyRef(env, key);
    if (!key || clearIfException(env)) return nullptr;
    jobject service = env->CallObjectMethod(context, get, key);
    if (clearIfException(env) || !service) {
        if (service) env->DeleteLocalRef(service);
        return nullptr;
    }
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

    if (jobject battery = systemService(env, context, "batterymanager")) {
        LocalRef batteryRef(env, battery);
        jclass batteryCls = env->GetObjectClass(battery);
        LocalRef batteryClsRef(env, batteryCls);
        if (batteryCls && !clearIfException(env)) {
            jmethodID getIntProp = env->GetMethodID(batteryCls, "getIntProperty", "(I)I");
            if (getIntProp && !clearIfException(env)) {
                constexpr jint kBatteryPropertyCapacity = 4; // BatteryManager.BATTERY_PROPERTY_CAPACITY
                jint cap = env->CallIntMethod(battery, getIntProp, kBatteryPropertyCapacity);
                if (!clearIfException(env) && cap >= 0 && cap <= 100) {
                    bool charging = false;
                    jmethodID isCharging = env->GetMethodID(batteryCls, "isCharging", "()Z");
                    if (isCharging && !clearIfException(env)) {
                        jboolean res = env->CallBooleanMethod(battery, isCharging);
                        if (!clearIfException(env)) {
                            charging = (res == JNI_TRUE);
                        }
                    } else {
                        clearIfException(env);
                    }
                    info.hasBattery = true;
                    info.percent = std::clamp(static_cast<int>(cap), 0, 100);
                    info.charging = charging;
                    return info;
                }
            } else {
                clearIfException(env);
            }
        } else {
            clearIfException(env);
        }
    }

    jclass filterCls = env->FindClass("android/content/IntentFilter");
    LocalRef filterClsRef(env, filterCls);
    if (!filterCls || clearIfException(env)) return info;
    jmethodID ctor = env->GetMethodID(filterCls, "<init>", "(Ljava/lang/String;)V");
    if (!ctor || clearIfException(env)) return info;
    jstring action = env->NewStringUTF("android.intent.action.BATTERY_CHANGED");
    LocalRef actionRef(env, action);
    if (!action || clearIfException(env)) return info;
    jobject filter = env->NewObject(filterCls, ctor, action);
    LocalRef filterRef(env, filter);
    if (!filter || clearIfException(env)) return info;
    jclass ctxCls = env->GetObjectClass(context);
    LocalRef ctxClsRef(env, ctxCls);
    if (!ctxCls || clearIfException(env)) return info;

    jobject intent = nullptr;
    if (android_get_device_api_level() >= 33) {
        jmethodID regFlags = env->GetMethodID(ctxCls, "registerReceiver",
            "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;I)Landroid/content/Intent;");
        if (regFlags && !clearIfException(env)) {
            constexpr jint kReceiverExported = 2; // Context.RECEIVER_EXPORTED
            intent = env->CallObjectMethod(context, regFlags, nullptr, filter, kReceiverExported);
            if (clearIfException(env)) {
                if (intent) env->DeleteLocalRef(intent);
                intent = nullptr;
            }
        } else {
            clearIfException(env);
        }
    }
    if (!intent) {
        jmethodID reg = env->GetMethodID(ctxCls, "registerReceiver",
            "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)Landroid/content/Intent;");
        if (!reg || clearIfException(env)) return info;
        intent = env->CallObjectMethod(context, reg, nullptr, filter);
        if (clearIfException(env)) {
            if (intent) env->DeleteLocalRef(intent);
            return info;
        }
    }
    LocalRef intentRef(env, intent);
    if (!intent) return info;
    jclass intentCls = env->GetObjectClass(intent);
    LocalRef intentClsRef(env, intentCls);
    if (!intentCls || clearIfException(env)) return info;
    jmethodID extra = env->GetMethodID(intentCls, "getIntExtra", "(Ljava/lang/String;I)I");
    if (!extra || clearIfException(env)) return info;
    jstring levelKey = env->NewStringUTF("level");
    LocalRef levelKeyRef(env, levelKey);
    if (!levelKey || clearIfException(env)) return info;
    jint level = env->CallIntMethod(intent, extra, levelKey, -1);
    if (clearIfException(env) || level < 0) return info;

    jstring scaleKey = env->NewStringUTF("scale");
    LocalRef scaleKeyRef(env, scaleKey);
    if (!scaleKey || clearIfException(env)) return info;
    jint scale = env->CallIntMethod(intent, extra, scaleKey, 100);
    if (clearIfException(env) || scale <= 0) return info;

    jstring statusKey = env->NewStringUTF("status");
    LocalRef statusKeyRef(env, statusKey);
    if (!statusKey || clearIfException(env)) return info;
    jint state = env->CallIntMethod(intent, extra, statusKey, -1);
    if (clearIfException(env)) return info;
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
    if (!getCur || clearIfException(env)) {
        env->DeleteLocalRef(cls);
        return out;
    }
    jmethodID getMax = env->GetMethodID(cls, "getStreamMaxVolume", "(I)I");
    env->DeleteLocalRef(cls);
    if (!getMax || clearIfException(env)) {
        return out;
    }
    constexpr jint kStreamMusic = 3;
    jint cur = env->CallIntMethod(audio, getCur, kStreamMusic);
    if (clearIfException(env)) return out;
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
    if (!getMax || clearIfException(env)) {
        env->DeleteLocalRef(cls);
        return false;
    }
    jmethodID setVol = env->GetMethodID(cls, "setStreamVolume", "(III)V");
    env->DeleteLocalRef(cls);
    if (!setVol || clearIfException(env)) {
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
