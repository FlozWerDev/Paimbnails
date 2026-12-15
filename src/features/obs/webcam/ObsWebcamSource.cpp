#include "ObsWebcamSource.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include <Geode/loader/Log.hpp>
#include <libyuv/convert_from_argb.h>

#ifdef GEODE_IS_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#elif defined(GEODE_IS_ANDROID)
#include <EGL/egl.h>
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
#include "../platform/ObsAppleBridge.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <cstring>

using namespace geode::prelude;

namespace paimon::obs {

namespace {

void const* currentWebcamGlContext() {
#ifdef GEODE_IS_WINDOWS
    return reinterpret_cast<void const*>(wglGetCurrentContext());
#elif defined(GEODE_IS_ANDROID)
    return reinterpret_cast<void const*>(eglGetCurrentContext());
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    return appleCurrentGlContextToken();
#else
    return reinterpret_cast<void const*>(static_cast<uintptr_t>(1));
#endif
}

#ifdef GEODE_IS_WINDOWS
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
#endif

} // namespace

ObsWebcamSource::~ObsWebcamSource() {
    shutdown();
}

std::vector<WebcamDeviceInfo> ObsWebcamSource::enumerateCameras() {
    std::vector<WebcamDeviceInfo> list;
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    for (auto const& c : appleEnumerateCameras()) {
        list.push_back({c.id, c.name});
    }
#elif defined(GEODE_IS_WINDOWS)
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool shouldUninit = SUCCEEDED(hr);
    bool mfInit = SUCCEEDED(MFStartup(MF_VERSION));
    if (mfInit) {
        IMFAttributes* attrs = nullptr;
        if (SUCCEEDED(MFCreateAttributes(&attrs, 1)) && attrs) {
            attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
            IMFActivate** devices = nullptr;
            UINT32 count = 0;
            if (SUCCEEDED(MFEnumDeviceSources(attrs, &devices, &count))) {
                for (UINT32 i = 0; i < count; ++i) {
                    WCHAR* name = nullptr;
                    WCHAR* sym = nullptr;
                    UINT32 len = 0;
                    devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &len);
                    devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &sym, &len);
                    WebcamDeviceInfo info;
                    info.name = name ? wideToUtf8(name) : ("Camera " + std::to_string(i + 1));
                    info.id = sym ? wideToUtf8(sym) : std::to_string(i);
                    list.push_back(std::move(info));
                    if (name) CoTaskMemFree(name);
                    if (sym) CoTaskMemFree(sym);
                    devices[i]->Release();
                }
                CoTaskMemFree(devices);
            }
            attrs->Release();
        }
        MFShutdown();
    }
    if (shouldUninit) CoUninitialize();
#endif
    return list;
}

bool ObsWebcamSource::start(std::string const& deviceId) {
    stop();
#if defined(GEODE_IS_WINDOWS)
    m_stopRequested.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);
    m_thread = std::thread([this, deviceId]() { captureLoop(deviceId); });
    return true;
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    m_stopRequested.store(false, std::memory_order_release);
    m_appleHandle = appleStartWebcamCapture(deviceId, [this](uint8_t const* rgba, int w, int h) {
        if (!rgba || w <= 0 || h <= 0 || m_stopRequested.load(std::memory_order_acquire)) return;
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_latestRgba.assign(rgba, rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
        m_frameW = w;
        m_frameH = h;
        m_dirty = true;
    });
    bool ok = (m_appleHandle != nullptr);
    m_running.store(ok, std::memory_order_release);
    return ok;
#else
    (void)deviceId;
    return false;
#endif
}

void ObsWebcamSource::stop() {
    // Always join, even when the worker already cleared m_running on its own
    // (failed startup / device unplugged). Leaving a joinable std::thread here
    // makes the next start() assignment or the destructor call std::terminate.
    m_running.store(false, std::memory_order_release);
    m_stopRequested.store(true, std::memory_order_release);
    if (m_thread.joinable()) m_thread.join();
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    if (m_appleHandle) {
        appleStopWebcamCapture(m_appleHandle);
        m_appleHandle = nullptr;
    }
#endif
}

void ObsWebcamSource::shutdown() {
    stop();
    if (m_glTex && currentWebcamGlContext() == m_glContextToken) {
        releaseGL(true);
    } else {
        releaseGL(false);
    }
}

void ObsWebcamSource::captureLoop(std::string deviceId) {
#ifdef GEODE_IS_WINDOWS
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool shouldUninit = SUCCEEDED(hrCo);
    if (FAILED(MFStartup(MF_VERSION))) {
        if (shouldUninit) CoUninitialize();
        m_running.store(false, std::memory_order_release);
        return;
    }

    IMFAttributes* attrs = nullptr;
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    IMFMediaSource* source = nullptr;
    IMFSourceReader* reader = nullptr;

    auto cleanup = [&]() {
        if (reader) reader->Release();
        if (source) { source->Shutdown(); source->Release(); }
        if (devices) {
            for (UINT32 i = 0; i < count; ++i) {
                if (devices[i]) devices[i]->Release();
            }
            CoTaskMemFree(devices);
        }
        if (attrs) attrs->Release();
        MFShutdown();
        if (shouldUninit) CoUninitialize();
        m_running.store(false, std::memory_order_release);
    };

    if (FAILED(MFCreateAttributes(&attrs, 1)) || !attrs) { cleanup(); return; }
    attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(MFEnumDeviceSources(attrs, &devices, &count)) || count == 0) {
        cleanup();
        return;
    }

    UINT32 chosenIdx = 0;
    if (!deviceId.empty()) {
        std::wstring target = utf8ToWide(deviceId);
        for (UINT32 i = 0; i < count; ++i) {
            WCHAR* sym = nullptr;
            UINT32 len = 0;
            if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &sym, &len)) && sym) {
                bool match = (target == sym);
                CoTaskMemFree(sym);
                if (match) { chosenIdx = i; break; }
            }
        }
    }

    if (FAILED(devices[chosenIdx]->ActivateObject(IID_PPV_ARGS(&source))) || !source) {
        cleanup();
        return;
    }

    IMFAttributes* readerAttrs = nullptr;
    MFCreateAttributes(&readerAttrs, 1);
    if (readerAttrs) readerAttrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    HRESULT hrReader = MFCreateSourceReaderFromMediaSource(source, readerAttrs, &reader);
    if (readerAttrs) readerAttrs->Release();
    if (FAILED(hrReader) || !reader) {
        cleanup();
        return;
    }

    IMFMediaType* rgbType = nullptr;
    MFCreateMediaType(&rgbType);
    rgbType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    rgbType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, rgbType);
    rgbType->Release();

    IMFMediaType* curType = nullptr;
    UINT32 w = 640, h = 480;
    if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &curType)) && curType) {
        MFGetAttributeSize(curType, MF_MT_FRAME_SIZE, &w, &h);
        curType->Release();
    }
    if (w == 0 || h == 0) { w = 640; h = 480; }

    std::vector<uint8_t> rgbaTmp;
    int transientErrors = 0;
    while (!m_stopRequested.load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown()) {
        DWORD streamIdx = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample* sample = nullptr;
        HRESULT hrSample = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &streamIdx, &flags, &ts, &sample);
        if (FAILED(hrSample)) {
            if (++transientErrors >= 5) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            continue;
        }
        transientErrors = 0;
        if (flags & MF_SOURCE_READERF_STREAMTICK) {
            if (sample) sample->Release();
            continue;
        }
        if (sample) {
            IMFMediaBuffer* buf = nullptr;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
                BYTE* ptr = nullptr;
                DWORD len = 0;
                size_t const expectedBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
                if (SUCCEEDED(buf->Lock(&ptr, nullptr, &len))) {
                    if (ptr && len >= expectedBytes) {
                        rgbaTmp.resize(expectedBytes);
                        // MF RGB32 is BGRA in memory -> libyuv ARGBToABGR converts BGRA to RGBA via SIMD.
                        libyuv::ARGBToABGR(ptr, static_cast<int>(w * 4), rgbaTmp.data(), static_cast<int>(w * 4), static_cast<int>(w), static_cast<int>(h));
                        auto* px = reinterpret_cast<uint32_t*>(rgbaTmp.data());
                        size_t const pixelCount = static_cast<size_t>(w) * static_cast<size_t>(h);
                        for (size_t i = 0; i < pixelCount; ++i) {
                            px[i] |= 0xFF000000u;
                        }
                        std::lock_guard<std::mutex> lock(m_frameMutex);
                        m_latestRgba.swap(rgbaTmp);
                        m_frameW = static_cast<int>(w);
                        m_frameH = static_cast<int>(h);
                        m_dirty = true;
                    }
                    buf->Unlock();
                }
                buf->Release();
            }
            sample->Release();
        }
    }
    cleanup();
#else
    (void)deviceId;
#endif
}

GLuint ObsWebcamSource::uploadAndGetTexture(int& outW, int& outH) {
    void const* tok = currentWebcamGlContext();
    if (tok != m_glContextToken) {
        if (m_glContextToken) releaseGL(false);
        m_glContextToken = tok;
    }

    int w = 0, h = 0;
    bool hasNew = false;
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        if (m_dirty && !m_latestRgba.empty()) {
            m_uploadScratch.swap(m_latestRgba);
            w = m_frameW;
            h = m_frameH;
            m_dirty = false;
            hasNew = true;
        }
    }

    if (hasNew && !m_uploadScratch.empty() && w > 0 && h > 0) {
        if (!m_glTex) {
            glGenTextures(1, &m_glTex);
        }
        glBindTexture(GL_TEXTURE_2D, m_glTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
        if (m_texW != w || m_texH != h) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, m_uploadScratch.data());
            m_texW = w;
            m_texH = h;
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, m_uploadScratch.data());
        }
    }

    outW = m_texW;
    outH = m_texH;
    return m_glTex;
}

void ObsWebcamSource::releaseGL(bool deleteHandles) {
    if (deleteHandles && m_glTex) {
        glDeleteTextures(1, &m_glTex);
    }
    m_glTex = 0;
    m_texW = 0;
    m_texH = 0;
}

} // namespace paimon::obs
