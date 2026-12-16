#include "ObsAudioEngine.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/loader/Log.hpp>

#ifdef GEODE_IS_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <propidl.h>
#endif

#ifdef GEODE_IS_ANDROID
#include <dlfcn.h>
#endif

#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
#include "../platform/ObsAppleBridge.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

using namespace geode::prelude;

namespace paimon::obs {

namespace {

constexpr int kTargetSampleRate = 48000;
constexpr size_t kFmodMaxFrames = 8192;

float linearToDb(float peak) {
    if (peak <= 1e-4f) return -60.f;
    float db = 20.f * std::log10(peak);
    return std::clamp(db, -60.f, 0.f);
}

float dbToLinear(float db) {
    return std::pow(10.f, db / 20.f);
}

void updateAtomicPeak(std::atomic<float>& atom, float db) {
    float prev = atom.load(std::memory_order_relaxed);
    float next = (db > prev) ? db : (prev * 0.86f + db * 0.14f);
    atom.store(next, std::memory_order_relaxed);
}

#ifdef GEODE_IS_WINDOWS
const PROPERTYKEY kFriendlyNameKey = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
    14
};

std::string wideToUtf8(wchar_t const* w) {
    if (!w || !w[0]) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(std::string const& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (len <= 1) return {};
    std::wstring out(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
    return out;
}

int32_t readInt24(uint8_t const* p) {
    int32_t v = (static_cast<int32_t>(p[0])) |
                (static_cast<int32_t>(p[1]) << 8) |
                (static_cast<int32_t>(static_cast<int8_t>(p[2])) << 16);
    return v;
}
#endif

} // namespace

ObsAudioEngine::~ObsAudioEngine() {
    shutdown();
}

std::vector<AudioDeviceInfo> ObsAudioEngine::enumerateInputDevices() {
    std::vector<AudioDeviceInfo> list;
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    for (auto const& d : appleEnumerateAudioInputs()) {
        list.push_back({d.id, d.name});
    }
    return list;
#else
    list.push_back({"", "Default Microphone"});
#ifdef GEODE_IS_WINDOWS
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool const shouldUninit = SUCCEEDED(hr);

    IMMDeviceEnumerator* enumerator = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) && enumerator) {
        IMMDeviceCollection* collection = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection)) && collection) {
            UINT count = 0;
            collection->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (SUCCEEDED(collection->Item(i, &dev)) && dev) {
                    LPWSTR rawId = nullptr;
                    std::string idStr;
                    if (SUCCEEDED(dev->GetId(&rawId)) && rawId) {
                        idStr = wideToUtf8(rawId);
                        CoTaskMemFree(rawId);
                    }
                    std::string nameStr = "Microphone " + std::to_string(i + 1);
                    IPropertyStore* props = nullptr;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
                        PROPVARIANT pv;
                        PropVariantInit(&pv);
                        if (SUCCEEDED(props->GetValue(kFriendlyNameKey, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                            nameStr = wideToUtf8(pv.pwszVal);
                        }
                        PropVariantClear(&pv);
                        props->Release();
                    }
                    if (!idStr.empty()) {
                        list.push_back({std::move(idStr), std::move(nameStr)});
                    }
                    dev->Release();
                }
            }
            collection->Release();
        }
        enumerator->Release();
    }
    if (shouldUninit) CoUninitialize();
#endif
    return list;
#endif
}

FMOD_RESULT F_CALLBACK ObsAudioEngine::fmodReadCallback(
    FMOD_DSP_STATE* dspState,
    float* inbuffer,
    float* outbuffer,
    unsigned int length,
    int inchannels,
    int* outchannels
) {
    if (outchannels) *outchannels = inchannels;
    if (inbuffer && outbuffer && length > 0 && inchannels > 0) {
        std::memcpy(outbuffer, inbuffer, static_cast<size_t>(length) * static_cast<size_t>(inchannels) * sizeof(float));
    }
    void* ud = nullptr;
    if (dspState && dspState->functions && dspState->functions->getuserdata) {
        dspState->functions->getuserdata(dspState, &ud);
    }
    if (auto* self = static_cast<ObsAudioEngine*>(ud)) {
        self->onFmodSamples(inbuffer, length, inchannels);
    }
    return FMOD_OK;
}

void ObsAudioEngine::onFmodSamples(float const* inbuffer, unsigned int frames, int inchannels) {
    if (!inbuffer || frames == 0 || inchannels <= 0) return;
    m_tapCallbacks.fetch_add(1, std::memory_order_acq_rel);
    struct CallbackGuard {
        std::atomic<int>& count;
        ~CallbackGuard() { count.fetch_sub(1, std::memory_order_release); }
    } callbackGuard{m_tapCallbacks};
    if (!m_tapAttached.load(std::memory_order_acquire)) return;

    // Zero-allocation audio callback: use pre-allocated scratch buffers only.
    unsigned int const clampedFrames = std::min<unsigned int>(frames, static_cast<unsigned int>(kFmodMaxFrames));
    if (m_fmodScratch.size() < clampedFrames * 2) return;

    float peak = 0.f;
    for (unsigned int i = 0; i < clampedFrames; ++i) {
        float l = inbuffer[i * static_cast<unsigned int>(inchannels)];
        float r = (inchannels >= 2) ? inbuffer[i * static_cast<unsigned int>(inchannels) + 1] : l;
        m_fmodScratch[i * 2 + 0] = l;
        m_fmodScratch[i * 2 + 1] = r;
        peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
    }
    updateAtomicPeak(m_gamePeakDb, linearToDb(peak));

    // Smooth windowed 32-band pseudo-spectrum energy (zero allocations, O(N) single pass).
    {
        std::array<float, 32> bands{};
        unsigned int const perBand = std::max(1u, clampedFrames / 32u);
        for (int b = 0; b < 32; ++b) {
            unsigned int start = static_cast<unsigned int>(b) * perBand;
            if (start >= clampedFrames) start = clampedFrames - 1;
            unsigned int end = std::min(clampedFrames, start + perBand);
            float acc = 0.f;
            float diffAcc = 0.f;
            float prev = 0.f;
            for (unsigned int s = start; s < end; ++s) {
                float mono = 0.5f * (m_fmodScratch[s * 2] + m_fmodScratch[s * 2 + 1]);
                acc += std::abs(mono);
                diffAcc += std::abs(mono - prev);
                prev = mono;
            }
            float count = static_cast<float>(std::max(1u, end - start));
            float weight = (b < 10) ? (acc / count) : (0.5f * (acc / count) + 0.7f * (diffAcc / count));
            bands[static_cast<size_t>(b)] = std::clamp(weight * 2.1f, 0.f, 1.f);
        }
        if (m_specMutex.try_lock()) {
            for (size_t b = 0; b < 32; ++b) {
                m_spectrum[b] = m_spectrum[b] * 0.62f + bands[b] * 0.38f;
            }
            m_specMutex.unlock();
        }
    }

    if (!m_running.load(std::memory_order_acquire) || m_meteringOnly.load(std::memory_order_relaxed)) {
        return;
    }

    if (m_fmodSampleRate == kTargetSampleRate) {
        m_gameRing.push(m_fmodScratch.data(), clampedFrames);
    } else if (!m_fmodResampled.empty()) {
        size_t const maxOut = m_fmodResampled.size() / 2;
        size_t const produced = m_fmodResampler.process(
            m_fmodScratch.data(), clampedFrames,
            m_fmodSampleRate, kTargetSampleRate,
            m_fmodResampled.data(), maxOut
        );
        if (produced > 0) {
            m_gameRing.push(m_fmodResampled.data(), produced);
        }
    }
}

bool ObsAudioEngine::attachFmodTap() {
    if (m_tapDsp) return true;
    auto* engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system) return false;

    int sr = kTargetSampleRate;
    if (engine->m_system->getSoftwareFormat(&sr, nullptr, nullptr) == FMOD_OK && sr > 8000) {
        m_fmodSampleRate = sr;
    }

    // Pre-allocate buffers BEFORE attaching DSP so the realtime thread never allocates.
    m_fmodScratch.assign(kFmodMaxFrames * 2, 0.f);
    m_fmodResampled.assign(kFmodMaxFrames * 4, 0.f);
    m_fmodResampler.reset();

    FMOD_DSP_DESCRIPTION desc{};
    desc.pluginsdkversion = FMOD_PLUGIN_SDK_VERSION;
    std::strncpy(desc.name, "PaimonOBSTap", sizeof(desc.name) - 1);
    desc.version = 0x00010000;
    desc.numinputbuffers = 1;
    desc.numoutputbuffers = 1;
    desc.read = &ObsAudioEngine::fmodReadCallback;
    desc.userdata = this;

    FMOD::DSP* dsp = nullptr;
    if (engine->m_system->createDSP(&desc, &dsp) != FMOD_OK || !dsp) {
        log::warn("[ObsAudio] Failed to create FMOD tap DSP");
        return false;
    }

    FMOD::ChannelGroup* master = nullptr;
    if (engine->m_system->getMasterChannelGroup(&master) != FMOD_OK || !master) {
        dsp->release();
        return false;
    }

    if (master->addDSP(FMOD_CHANNELCONTROL_DSP_TAIL, dsp) != FMOD_OK) {
        dsp->release();
        return false;
    }

    m_tapDsp = dsp;
    m_tapAttached.store(true, std::memory_order_release);
    return true;
}

void ObsAudioEngine::detachFmodTap() {
    m_tapAttached.store(false, std::memory_order_release);
    if (!m_tapDsp) return;
    if (auto* engine = FMODAudioEngine::sharedEngine(); engine && engine->m_system) {
        FMOD::ChannelGroup* master = nullptr;
        if (engine->m_system->getMasterChannelGroup(&master) == FMOD_OK && master) {
            master->removeDSP(m_tapDsp);
        }
    }
    for (int i = 0; i < 100 && m_tapCallbacks.load(std::memory_order_acquire) > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    m_tapDsp->release();
    m_tapDsp = nullptr;
}

void ObsAudioEngine::startCaptureThreads() {
    stopCaptureThreads();
    m_stopThreads.store(false, std::memory_order_release);

    ObsAudioConfig cfgCopy;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        cfgCopy = m_cfg;
    }

#if defined(GEODE_IS_WINDOWS)
    if (cfgCopy.mic.enabled) {
        m_micThread = std::thread([this]() { wasapiCaptureLoop(false); });
    }
    if (cfgCopy.desktop.enabled) {
        m_desktopThread = std::thread([this]() { wasapiCaptureLoop(true); });
    }
#elif defined(GEODE_IS_ANDROID)
    if (cfgCopy.mic.enabled) {
        m_micThread = std::thread([this]() { androidMicLoop(); });
    }
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    if (cfgCopy.mic.enabled) {
        startAppleMic();
    }
#endif
}

void ObsAudioEngine::stopCaptureThreads() {
    m_stopThreads.store(true, std::memory_order_release);
    if (m_micThread.joinable()) m_micThread.join();
    if (m_desktopThread.joinable()) m_desktopThread.join();
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    stopAppleMic();
#endif
}

void ObsAudioEngine::startAppleMic() {
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    stopAppleMic();
    std::string devId;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        devId = m_cfg.micDeviceId;
    }
    m_appleMicHandle = appleStartMicCapture(devId, [this](float const* stereo, size_t frames) {
        if (!stereo || frames == 0 || m_stopThreads.load(std::memory_order_acquire)) return;
        float peak = 0.f;
        for (size_t i = 0; i < frames * 2; ++i) {
            peak = std::max(peak, std::abs(stereo[i]));
        }
        updateAtomicPeak(m_micPeakDb, linearToDb(peak));
        if (!m_meteringOnly.load(std::memory_order_relaxed)) {
            m_micRing.push(stereo, frames);
        }
    });
#endif
}

void ObsAudioEngine::stopAppleMic() {
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    if (m_appleMicHandle) {
        appleStopMicCapture(m_appleMicHandle);
        m_appleMicHandle = nullptr;
    }
#endif
}

void ObsAudioEngine::androidMicLoop() {
#ifdef GEODE_IS_ANDROID
    // Dynamically resolve AAudio (API 26+) so ANDROID_PLATFORM=23 links cleanly.
    using AAudioStream = struct AAudioStream;
    using AAudioStreamBuilder = struct AAudioStreamBuilder;
    using FnCreateBuilder = int32_t (*)(AAudioStreamBuilder**);
    using FnDeleteBuilder = int32_t (*)(AAudioStreamBuilder*);
    using FnBuilderSetInt = void (*)(AAudioStreamBuilder*, int32_t);
    using FnOpenStream = int32_t (*)(AAudioStreamBuilder*, AAudioStream**);
    using FnRequestStart = int32_t (*)(AAudioStream*);
    using FnRequestStop = int32_t (*)(AAudioStream*);
    using FnClose = int32_t (*)(AAudioStream*);
    using FnGetRate = int32_t (*)(AAudioStream*);
    using FnGetChan = int32_t (*)(AAudioStream*);
    using FnGetFmt = int32_t (*)(AAudioStream*);
    using FnRead = int32_t (*)(AAudioStream*, void*, int32_t, int64_t);

    static void* const lib = dlopen("libaaudio.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        log::info("[ObsAudio] libaaudio.so not present on this Android device (mic disabled)");
        return;
    }

    auto pCreateBuilder = reinterpret_cast<FnCreateBuilder>(dlsym(lib, "AAudio_createStreamBuilder"));
    auto pDeleteBuilder = reinterpret_cast<FnDeleteBuilder>(dlsym(lib, "AAudioStreamBuilder_delete"));
    auto pSetDir = reinterpret_cast<FnBuilderSetInt>(dlsym(lib, "AAudioStreamBuilder_setDirection"));
    auto pSetRate = reinterpret_cast<FnBuilderSetInt>(dlsym(lib, "AAudioStreamBuilder_setSampleRate"));
    auto pSetChan = reinterpret_cast<FnBuilderSetInt>(dlsym(lib, "AAudioStreamBuilder_setChannelCount"));
    auto pSetFmt = reinterpret_cast<FnBuilderSetInt>(dlsym(lib, "AAudioStreamBuilder_setFormat"));
    auto pSetShare = reinterpret_cast<FnBuilderSetInt>(dlsym(lib, "AAudioStreamBuilder_setSharingMode"));
    auto pOpen = reinterpret_cast<FnOpenStream>(dlsym(lib, "AAudioStreamBuilder_openStream"));
    auto pStart = reinterpret_cast<FnRequestStart>(dlsym(lib, "AAudioStream_requestStart"));
    auto pStop = reinterpret_cast<FnRequestStop>(dlsym(lib, "AAudioStream_requestStop"));
    auto pClose = reinterpret_cast<FnClose>(dlsym(lib, "AAudioStream_close"));
    auto pGetRate = reinterpret_cast<FnGetRate>(dlsym(lib, "AAudioStream_getSampleRate"));
    auto pGetChan = reinterpret_cast<FnGetChan>(dlsym(lib, "AAudioStream_getChannelCount"));
    auto pGetFmt = reinterpret_cast<FnGetFmt>(dlsym(lib, "AAudioStream_getFormat"));
    auto pRead = reinterpret_cast<FnRead>(dlsym(lib, "AAudioStream_read"));

    if (!pCreateBuilder || !pDeleteBuilder || !pSetDir || !pOpen || !pStart || !pStop || !pClose || !pRead) {
        return;
    }

    AAudioStreamBuilder* builder = nullptr;
    if (pCreateBuilder(&builder) != 0 || !builder) {
        return;
    }

    constexpr int32_t kDirInput = 1;
    constexpr int32_t kFmtI16 = 1;
    constexpr int32_t kFmtFloat = 2;
    constexpr int32_t kShareShared = 1;

    pSetDir(builder, kDirInput);
    if (pSetRate) pSetRate(builder, kTargetSampleRate);
    if (pSetChan) pSetChan(builder, 1);
    if (pSetFmt) pSetFmt(builder, kFmtFloat);
    if (pSetShare) pSetShare(builder, kShareShared);

    AAudioStream* stream = nullptr;
    int32_t rc = pOpen(builder, &stream);
    if (rc != 0 || !stream) {
        if (pSetFmt) pSetFmt(builder, kFmtI16);
        rc = pOpen(builder, &stream);
    }
    pDeleteBuilder(builder);

    if (rc != 0 || !stream) {
        log::warn("[ObsAudio] AAudio mic open failed (code {}, RECORD_AUDIO permission may be missing)", rc);
        return;
    }

    if (pStart(stream) != 0) {
        pClose(stream);
        return;
    }

    int32_t const rate = std::clamp<int32_t>(pGetRate ? pGetRate(stream) : kTargetSampleRate, 8000, 192000);
    int32_t const ch = std::clamp<int32_t>(pGetChan ? pGetChan(stream) : 1, 1, 8);
    int32_t const fmt = pGetFmt ? pGetFmt(stream) : kFmtI16;
    if (fmt != kFmtFloat && fmt != kFmtI16) {
        log::warn("[ObsAudio] Unsupported AAudio mic format {} (expected I16 or FLOAT)", fmt);
        pStop(stream);
        pClose(stream);
        return;
    }

    constexpr int32_t kChunk = 512;
    std::vector<float> fBuf(static_cast<size_t>(kChunk) * static_cast<size_t>(ch));
    std::vector<int16_t> iBuf(static_cast<size_t>(kChunk) * static_cast<size_t>(ch));
    std::vector<float> stereo(static_cast<size_t>(kChunk) * 2);
    std::vector<float> resampled(static_cast<size_t>(kChunk) * 4);
    ContinuousStereoResampler resampler;

    while (!m_stopThreads.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
        int32_t got = 0;
        if (fmt == kFmtFloat) {
            got = pRead(stream, fBuf.data(), kChunk, 30'000'000LL);
        } else {
            got = pRead(stream, iBuf.data(), kChunk, 30'000'000LL);
        }
        if (got < 0) {
            if (got == -899 /* AAUDIO_ERROR_DISCONNECTED */) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        if (got == 0) continue;
        got = std::min(got, kChunk);

        float peak = 0.f;
        for (int32_t i = 0; i < got; ++i) {
            float l = 0.f, r = 0.f;
            if (fmt == kFmtFloat) {
                l = fBuf[static_cast<size_t>(i) * static_cast<size_t>(ch)];
                r = (ch >= 2) ? fBuf[static_cast<size_t>(i) * static_cast<size_t>(ch) + 1] : l;
            } else {
                l = iBuf[static_cast<size_t>(i) * static_cast<size_t>(ch)] / 32768.f;
                r = (ch >= 2) ? (iBuf[static_cast<size_t>(i) * static_cast<size_t>(ch) + 1] / 32768.f) : l;
            }
            stereo[static_cast<size_t>(i) * 2 + 0] = l;
            stereo[static_cast<size_t>(i) * 2 + 1] = r;
            peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
        }
        updateAtomicPeak(m_micPeakDb, linearToDb(peak));

        if (!m_meteringOnly.load(std::memory_order_relaxed)) {
            size_t const outN = resampler.process(
                stereo.data(), static_cast<size_t>(got),
                rate, kTargetSampleRate,
                resampled.data(), resampled.size() / 2
            );
            if (outN > 0) {
                m_micRing.push(resampled.data(), outN);
            }
        }
    }

    pStop(stream);
    pClose(stream);
#endif
}

void ObsAudioEngine::wasapiCaptureLoop(bool loopback) {
#ifdef GEODE_IS_WINDOWS
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool const shouldUninit = SUCCEEDED(hrCo);

    while (!m_stopThreads.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        IAudioClient* audioClient = nullptr;
        IAudioCaptureClient* captureClient = nullptr;
        WAVEFORMATEX* mixFmt = nullptr;
        HANDLE eventHandle = nullptr;

        auto cleanup = [&]() {
            if (audioClient) audioClient->Stop();
            if (captureClient) captureClient->Release();
            if (audioClient) audioClient->Release();
            if (device) device->Release();
            if (enumerator) enumerator->Release();
            if (mixFmt) CoTaskMemFree(mixFmt);
            if (eventHandle) CloseHandle(eventHandle);
            audioClient = nullptr;
            captureClient = nullptr;
            device = nullptr;
            enumerator = nullptr;
            mixFmt = nullptr;
            eventHandle = nullptr;
        };

        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) || !enumerator) {
            cleanup();
            break;
        }

        std::string targetId;
        {
            std::lock_guard<std::mutex> lock(m_cfgMutex);
            targetId = loopback ? "" : m_cfg.micDeviceId;
        }

        HRESULT hrDev = E_FAIL;
        if (!loopback && !targetId.empty()) {
            std::wstring wid = utf8ToWide(targetId);
            hrDev = enumerator->GetDevice(wid.c_str(), &device);
        }
        if (FAILED(hrDev) || !device) {
            hrDev = enumerator->GetDefaultAudioEndpoint(loopback ? eRender : eCapture, eConsole, &device);
        }
        if (FAILED(hrDev) || !device) {
            cleanup();
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            continue;
        }

        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(&audioClient))) || !audioClient) {
            cleanup();
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            continue;
        }

        if (FAILED(audioClient->GetMixFormat(&mixFmt)) || !mixFmt) {
            cleanup();
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            continue;
        }

        // Loopback capture on Windows does NOT reliably fire event handles on all drivers
        // (and rejects EVENTCALLBACK on some); use polling for loopback and event for mic.
        bool const useEvents = !loopback;
        DWORD const flags = (useEvents ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0) |
                            (loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0);
        REFERENCE_TIME const bufferDur = 400000; // 40ms
        if (FAILED(audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, bufferDur, 0, mixFmt, nullptr))) {
            cleanup();
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            continue;
        }

        if (useEvents) {
            eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!eventHandle || FAILED(audioClient->SetEventHandle(eventHandle))) {
                cleanup();
                std::this_thread::sleep_for(std::chrono::milliseconds(800));
                continue;
            }
        }

        if (FAILED(audioClient->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&captureClient))) || !captureClient) {
            cleanup();
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            continue;
        }

        if (FAILED(audioClient->Start())) {
            cleanup();
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            continue;
        }

        bool isFloat = (mixFmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
        if (mixFmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mixFmt->cbSize >= 22) {
            auto* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mixFmt);
            static const GUID kSubFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
            isFloat = (std::memcmp(&ext->SubFormat, &kSubFloat, sizeof(GUID)) == 0);
        }
        int const channels = std::max<int>(1, mixFmt->nChannels);
        int const sampleRate = static_cast<int>(mixFmt->nSamplesPerSec);
        int const bits = static_cast<int>(mixFmt->wBitsPerSample);

        ContinuousStereoResampler resampler;
        std::vector<float> stereoRaw;
        std::vector<float> resampled;
        bool deviceLost = false;

        while (!m_stopThreads.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
            if (useEvents) {
                WaitForSingleObject(eventHandle, 25);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            if (m_stopThreads.load(std::memory_order_acquire)) break;

            UINT32 packetLen = 0;
            HRESULT hrNext = captureClient->GetNextPacketSize(&packetLen);
            if (hrNext == AUDCLNT_E_DEVICE_INVALIDATED || hrNext == AUDCLNT_E_SERVICE_NOT_RUNNING) {
                deviceLost = true;
                break;
            }

            while (SUCCEEDED(hrNext) && packetLen > 0) {
                BYTE* data = nullptr;
                UINT32 numFrames = 0;
                DWORD pktFlags = 0;
                HRESULT hrBuf = captureClient->GetBuffer(&data, &numFrames, &pktFlags, nullptr, nullptr);
                if (hrBuf == AUDCLNT_E_DEVICE_INVALIDATED || hrBuf == AUDCLNT_E_SERVICE_NOT_RUNNING) {
                    deviceLost = true;
                    break;
                }
                if (FAILED(hrBuf)) break;

                stereoRaw.resize(static_cast<size_t>(numFrames) * 2);
                float peak = 0.f;
                if ((pktFlags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                    std::fill(stereoRaw.begin(), stereoRaw.end(), 0.f);
                } else if (isFloat && bits == 32) {
                    auto const* f = reinterpret_cast<float const*>(data);
                    for (UINT32 i = 0; i < numFrames; ++i) {
                        float l = f[i * channels];
                        float r = (channels >= 2) ? f[i * channels + 1] : l;
                        stereoRaw[i * 2 + 0] = l;
                        stereoRaw[i * 2 + 1] = r;
                        peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
                    }
                } else if (!isFloat && bits == 16) {
                    auto const* s16 = reinterpret_cast<int16_t const*>(data);
                    for (UINT32 i = 0; i < numFrames; ++i) {
                        float l = s16[i * channels] / 32768.f;
                        float r = (channels >= 2) ? (s16[i * channels + 1] / 32768.f) : l;
                        stereoRaw[i * 2 + 0] = l;
                        stereoRaw[i * 2 + 1] = r;
                        peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
                    }
                } else if (!isFloat && bits == 24) {
                    auto const* b24 = reinterpret_cast<uint8_t const*>(data);
                    for (UINT32 i = 0; i < numFrames; ++i) {
                        uint8_t const* framePtr = b24 + static_cast<size_t>(i) * static_cast<size_t>(channels) * 3;
                        float l = readInt24(framePtr) / 8388608.f;
                        float r = (channels >= 2) ? (readInt24(framePtr + 3) / 8388608.f) : l;
                        stereoRaw[i * 2 + 0] = l;
                        stereoRaw[i * 2 + 1] = r;
                        peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
                    }
                } else if (!isFloat && bits == 32) {
                    auto const* s32 = reinterpret_cast<int32_t const*>(data);
                    for (UINT32 i = 0; i < numFrames; ++i) {
                        float l = static_cast<float>(s32[i * channels] / 2147483648.0);
                        float r = (channels >= 2) ? static_cast<float>(s32[i * channels + 1] / 2147483648.0) : l;
                        stereoRaw[i * 2 + 0] = l;
                        stereoRaw[i * 2 + 1] = r;
                        peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
                    }
                } else {
                    std::fill(stereoRaw.begin(), stereoRaw.end(), 0.f);
                }

                captureClient->ReleaseBuffer(numFrames);

                float const db = linearToDb(peak);
                updateAtomicPeak(loopback ? m_desktopPeakDb : m_micPeakDb, db);

                if (!m_meteringOnly.load(std::memory_order_relaxed) && numFrames > 0) {
                    size_t const maxOut = static_cast<size_t>(std::ceil(numFrames * (48000.0 / std::max(8000, sampleRate)))) + 16;
                    if (resampled.size() < maxOut * 2) resampled.resize(maxOut * 2);
                    size_t const outN = resampler.process(
                        stereoRaw.data(), numFrames,
                        sampleRate, kTargetSampleRate,
                        resampled.data(), maxOut
                    );
                    if (outN > 0) {
                        if (loopback) m_desktopRing.push(resampled.data(), outN);
                        else m_micRing.push(resampled.data(), outN);
                    }
                }
                hrNext = captureClient->GetNextPacketSize(&packetLen);
                if (hrNext == AUDCLNT_E_DEVICE_INVALIDATED || hrNext == AUDCLNT_E_SERVICE_NOT_RUNNING) {
                    deviceLost = true;
                    break;
                }
            }

            if (deviceLost) break;
        }

        cleanup();
        if (!deviceLost) break;
        // Reconnect after brief wait if audio device changed/reset.
        for (int s = 0; s < 10 && !m_stopThreads.load(std::memory_order_acquire); ++s) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    if (shouldUninit) CoUninitialize();
#else
    (void)loopback;
#endif
}

bool ObsAudioEngine::start(ObsAudioConfig const& cfg) {
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        m_cfg = cfg;
    }

    bool const alreadyRunning = m_running.load(std::memory_order_acquire);
    if (!alreadyRunning) {
        m_gameRing.clear();
        m_micRing.clear();
        m_desktopRing.clear();
        {
            std::lock_guard<std::mutex> lock(m_consumersMutex);
            for (auto const& consumer : m_consumers) {
                if (!consumer) continue;
                consumer->m_mixRing.clear();
                consumer->m_gameRing.clear();
                consumer->m_micRing.clear();
                consumer->m_desktopRing.clear();
            }
        }
        m_micGate.reset();
        m_gameDelay.reset();
        m_micDelay.reset();
        m_desktopDelay.reset();
        m_running.store(true, std::memory_order_release);
        attachFmodTap();
        startCaptureThreads();
        startMixer();
    } else {
        updateConfig(cfg);
        if (!m_mixerThread.joinable()) startMixer();
    }
    return true;
}

void ObsAudioEngine::stop() {
    if (!m_running.exchange(false, std::memory_order_acq_rel)) return;
    stopCaptureThreads();
    detachFmodTap();
    stopMixer();
    m_gamePeakDb.store(-60.f, std::memory_order_relaxed);
    m_micPeakDb.store(-60.f, std::memory_order_relaxed);
    m_desktopPeakDb.store(-60.f, std::memory_order_relaxed);
    if (m_specMutex.try_lock()) {
        m_spectrum.fill(0.f);
        m_specMutex.unlock();
    }
}

void ObsAudioEngine::shutdown() {
    stop();
}

void ObsAudioEngine::updateConfig(ObsAudioConfig const& cfg) {
    bool restartThreads = false;
    {
        std::lock_guard<std::mutex> lock(m_cfgMutex);
        restartThreads = (m_cfg.mic.enabled != cfg.mic.enabled) ||
                         (m_cfg.desktop.enabled != cfg.desktop.enabled) ||
                         (m_cfg.micDeviceId != cfg.micDeviceId);
        m_cfg = cfg;
    }
    if (!cfg.mic.enabled) m_micPeakDb.store(-60.f, std::memory_order_relaxed);
    if (!cfg.desktop.enabled) m_desktopPeakDb.store(-60.f, std::memory_order_relaxed);
    if (m_running.load(std::memory_order_acquire) && restartThreads) {
        startCaptureThreads();
    }
}

void ObsAudioEngine::setPushToTalkActive(bool active) {
    m_pttActive.store(active, std::memory_order_relaxed);
}

void ObsAudioEngine::setMeteringOnly(bool meteringOnly) {
    m_meteringOnly.store(meteringOnly, std::memory_order_relaxed);
}

std::array<float, 32> ObsAudioEngine::spectrumSnapshot() const {
    std::lock_guard<std::mutex> lock(m_specMutex);
    return m_spectrum;
}

std::shared_ptr<ObsAudioConsumer> ObsAudioEngine::createConsumer() {
    auto consumer = std::make_shared<ObsAudioConsumer>();
    std::lock_guard<std::mutex> lock(m_consumersMutex);
    m_consumers.push_back(consumer);
    return consumer;
}

void ObsAudioEngine::removeConsumer(std::shared_ptr<ObsAudioConsumer> const& consumer) {
    if (!consumer) return;
    std::lock_guard<std::mutex> lock(m_consumersMutex);
    m_consumers.erase(
        std::remove_if(m_consumers.begin(), m_consumers.end(),
            [&](std::shared_ptr<ObsAudioConsumer> const& slot) { return slot.get() == consumer.get(); }),
        m_consumers.end()
    );
}

void ObsAudioEngine::startMixer() {
    if (m_mixerThread.joinable()) return;
    m_mixerStop.store(false, std::memory_order_release);
    m_mixerThread = std::thread([this] { mixerLoop(); });
}

void ObsAudioEngine::stopMixer() {
    m_mixerStop.store(true, std::memory_order_release);
    if (m_mixerThread.joinable()) m_mixerThread.join();
}

void ObsAudioEngine::mixerLoop() {
    constexpr size_t kChunkFrames = 1024;
    constexpr size_t kMaxSkewFrames = kTargetSampleRate / 5; // 200ms
    while (!m_mixerStop.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
        ObsAudioConfig cfg;
        {
            std::lock_guard<std::mutex> lock(m_cfgMutex);
            cfg = m_cfg;
        }

        if (m_micRing.availableFrames() > kMaxSkewFrames) {
            m_micRing.discardOldestKeep(kTargetSampleRate / 20);
        }
        if (m_desktopRing.availableFrames() > kMaxSkewFrames) {
            m_desktopRing.discardOldestKeep(kTargetSampleRate / 20);
        }

        size_t frames = m_gameRing.availableFrames();
        if (frames == 0 && cfg.mic.enabled) frames = m_micRing.availableFrames();
        if (frames == 0 && cfg.desktop.enabled) frames = m_desktopRing.availableFrames();
        frames = std::min(frames, kChunkFrames);
        if (frames == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            continue;
        }

        size_t const samples = frames * 2;
        if (m_mixGameBuf.size() < samples) m_mixGameBuf.resize(samples);
        if (m_mixMicBuf.size() < samples) m_mixMicBuf.resize(samples);
        if (m_mixDeskBuf.size() < samples) m_mixDeskBuf.resize(samples);
        if (m_outMixBuf.size() < samples) m_outMixBuf.resize(samples);
        if (m_outGameBuf.size() < samples) m_outGameBuf.resize(samples);
        if (m_outMicBuf.size() < samples) m_outMicBuf.resize(samples);
        if (m_outDeskBuf.size() < samples) m_outDeskBuf.resize(samples);

        std::fill_n(m_mixGameBuf.begin(), samples, 0.f);
        std::fill_n(m_mixMicBuf.begin(), samples, 0.f);
        std::fill_n(m_mixDeskBuf.begin(), samples, 0.f);

        (void)m_gameRing.pop(m_mixGameBuf.data(), frames);
        if (cfg.mic.enabled) (void)m_micRing.pop(m_mixMicBuf.data(), frames);
        if (cfg.desktop.enabled) (void)m_desktopRing.pop(m_mixDeskBuf.data(), frames);

        int const offsetMs = std::clamp(cfg.audioOffsetMs, -500, 500);
        if (offsetMs > 0) {
            size_t const delayFrames = static_cast<size_t>(offsetMs) * 48u;
            m_gameDelay.process(m_mixGameBuf.data(), frames, delayFrames);
            m_desktopDelay.process(m_mixDeskBuf.data(), frames, delayFrames);
        } else if (offsetMs < 0) {
            size_t const delayFrames = static_cast<size_t>(-offsetMs) * 48u;
            m_micDelay.process(m_mixMicBuf.data(), frames, delayFrames);
        }

        float const gameGain = (cfg.game.enabled && !cfg.game.muted) ? cfg.game.volume : 0.f;
        bool const micAllowed = cfg.mic.enabled && !cfg.mic.muted &&
                                (!cfg.micPushToTalk || m_pttActive.load(std::memory_order_relaxed));
        float const micGain = micAllowed ? cfg.mic.volume : 0.f;
        float const deskGain = (cfg.desktop.enabled && !cfg.desktop.muted) ? cfg.desktop.volume : 0.f;
        float const gateThresh = dbToLinear(cfg.micNoiseGateDb);
        int const holdSamples = static_cast<int>(std::clamp(cfg.micGateHoldMs, 20.f, 1000.f) * 48.f);

        for (size_t i = 0; i < frames; ++i) {
            float gl = m_mixGameBuf[i * 2 + 0] * gameGain;
            float gr = m_mixGameBuf[i * 2 + 1] * gameGain;

            float ml = m_mixMicBuf[i * 2 + 0] * micGain;
            float mr = m_mixMicBuf[i * 2 + 1] * micGain;
            if (micGain > 0.f) {
                m_micGate.processSample(ml, mr, gateThresh, holdSamples, cfg.micCompressor);
            } else {
                float dummyL = 0.f, dummyR = 0.f;
                m_micGate.processSample(dummyL, dummyR, gateThresh, 0, false);
            }

            float dl = m_mixDeskBuf[i * 2 + 0] * deskGain;
            float dr = m_mixDeskBuf[i * 2 + 1] * deskGain;

            m_outGameBuf[i * 2 + 0] = std::tanh(gl);
            m_outGameBuf[i * 2 + 1] = std::tanh(gr);
            m_outMicBuf[i * 2 + 0] = std::tanh(ml);
            m_outMicBuf[i * 2 + 1] = std::tanh(mr);
            m_outDeskBuf[i * 2 + 0] = std::tanh(dl);
            m_outDeskBuf[i * 2 + 1] = std::tanh(dr);

            float l = gl + ml + dl;
            float r = gr + mr + dr;
            if (cfg.gameLimiter) {
                l = std::tanh(l);
                r = std::tanh(r);
            } else {
                l = std::clamp(l, -1.f, 1.f);
                r = std::clamp(r, -1.f, 1.f);
            }
            m_outMixBuf[i * 2 + 0] = l;
            m_outMixBuf[i * 2 + 1] = r;
        }

        std::vector<std::shared_ptr<ObsAudioConsumer>> consumers;
        {
            std::lock_guard<std::mutex> lock(m_consumersMutex);
            consumers = m_consumers;
        }
        for (auto const& consumer : consumers) {
            if (!consumer) continue;
            consumer->m_gameRing.push(m_outGameBuf.data(), frames);
            consumer->m_micRing.push(m_outMicBuf.data(), frames);
            consumer->m_desktopRing.push(m_outDeskBuf.data(), frames);
            consumer->m_mixRing.push(m_outMixBuf.data(), frames);
        }
    }
}

size_t ObsAudioConsumer::popMixedStereo(float* outInterleaved, size_t maxFrames) {
    if (!outInterleaved || maxFrames == 0) return 0;
    size_t const avail = m_mixRing.availableFrames();
    if (avail == 0) return 0;
    size_t frames = std::min(avail, maxFrames);
    frames = m_mixRing.pop(outInterleaved, frames);
    if (frames > 0) {
        (void)m_gameRing.skip(frames);
        (void)m_micRing.skip(frames);
        (void)m_desktopRing.skip(frames);
    }
    return frames;
}

size_t ObsAudioConsumer::popSeparateTracks(
    float* outMix,
    float* outGame,
    float* outMic,
    float* outDesktop,
    size_t maxFrames
) {
    if (maxFrames == 0) return 0;
    size_t const avail = m_mixRing.availableFrames();
    if (avail == 0) return 0;
    size_t const frames = std::min(avail, maxFrames);
    if (outMix) (void)m_mixRing.pop(outMix, frames);
    else (void)m_mixRing.skip(frames);
    if (outGame) (void)m_gameRing.pop(outGame, frames);
    else (void)m_gameRing.skip(frames);
    if (outMic) (void)m_micRing.pop(outMic, frames);
    else (void)m_micRing.skip(frames);
    if (outDesktop) (void)m_desktopRing.pop(outDesktop, frames);
    else (void)m_desktopRing.skip(frames);
    return frames;
}

} // namespace paimon::obs
