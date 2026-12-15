#include "DecoderMF.hpp"

#if defined(USE_MEDIA_FOUNDATION)

#include <Geode/loader/Log.hpp>
#include <Geode/utils/general.hpp>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <limits>
#include <cmath>
#include <mutex>
#include <objbase.h>
#include "../../utils/JoinWithWarning.hpp"
#include "../../core/Settings.hpp"
#include <libyuv/planar_functions.h>
#include <libyuv/scale.h>

namespace paimon {

namespace {
// shared device: avoids per-player startup cost.
std::mutex g_d3d11Mutex;
ID3D11Device*        g_sharedD3DDevice = nullptr;
ID3D11DeviceContext* g_sharedD3DCtx    = nullptr;
int                  g_sharedD3DRefs   = 0;
bool                 g_sharedD3DBroken = false; // sticky on creation failure.

// fail closed; software decode is the fallback.
bool acquireSharedD3D11(ID3D11Device*& outDevice, ID3D11DeviceContext*& outCtx) {
    std::lock_guard lk(g_d3d11Mutex);
    if (g_sharedD3DBroken) return false;

    if (g_sharedD3DDevice && g_sharedD3DCtx) {
        outDevice = g_sharedD3DDevice;
        outCtx    = g_sharedD3DCtx;
        ++g_sharedD3DRefs;
        return true;
    }

    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL outLevel;

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        levels, 2, D3D11_SDK_VERSION,
        &g_sharedD3DDevice, &outLevel, &g_sharedD3DCtx);

    if (FAILED(hr) || !g_sharedD3DDevice) {
        geode::log::warn("DecoderMF: shared D3D11CreateDevice failed (hr={:08X})", static_cast<unsigned>(hr));
        g_sharedD3DDevice = nullptr;
        g_sharedD3DCtx    = nullptr;
        g_sharedD3DBroken = true;
        return false;
    }

    {
        ID3D10Multithread* mt = nullptr;
        hr = g_sharedD3DCtx->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void**>(&mt));
        if (SUCCEEDED(hr) && mt) {
            mt->SetMultithreadProtected(TRUE);
            mt->Release();
            geode::log::info("DecoderMF: shared D3D11 multithread protection enabled");
        } else {
            geode::log::warn("DecoderMF: failed to enable shared D3D11 multithread protection");
        }
    }

    outDevice = g_sharedD3DDevice;
    outCtx    = g_sharedD3DCtx;
    ++g_sharedD3DRefs;
    geode::log::info("DecoderMF: created shared D3D11 device (process-wide, DXVA-capable)");
    return true;
}

void releaseSharedD3D11() {
    std::lock_guard lk(g_d3d11Mutex);
    if (g_sharedD3DRefs > 0) --g_sharedD3DRefs;
}

void releaseMfObjectsSafely(ID3D11Texture2D*& stagingTex, IMFSourceReader*& reader) {
    __try {
        if (stagingTex) {
            stagingTex->Release();
            stagingTex = nullptr;
        }
        if (reader) {
            reader->Release();
            reader = nullptr;
        }
    } __except(EXCEPTION_ACCESS_VIOLATION == GetExceptionCode()
               ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        stagingTex = nullptr;
        reader = nullptr;
    }
}

// __try is illegal in functions that require C++ unwinding (/EHsc), so the
// SEH-protected Flush lives in this raw-pointer-only helper, mirroring
// releaseMfObjectsSafely above.
void flushReaderSafely(IMFSourceReader* reader) {
    if (!reader) return;
    __try {
        reader->Flush(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM));
    } __except(EXCEPTION_ACCESS_VIOLATION == GetExceptionCode()
               ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    }
}

}

DecoderMF::State::~State() {
    {
        std::lock_guard lk(g_d3d11Mutex);
        if (m_dxgiMgr) {
            m_dxgiMgr->Release();
            m_dxgiMgr = nullptr;
        }
        if (m_sharedD3D) {
            m_d3dCtx    = nullptr;
            m_d3dDevice = nullptr;
        } else {
            if (m_d3dCtx) {
                m_d3dCtx->Release();
                m_d3dCtx = nullptr;
            }
            if (m_d3dDevice) {
                m_d3dDevice->Release();
                m_d3dDevice = nullptr;
            }
        }
    }
    if (m_sharedD3D) {
        releaseSharedD3D11();
        m_sharedD3D = false;
    }

    // no mfshutdown: process-wide; seh covers unload race.
    // runs on the owner thread normally, or on the orphan worker if a
    // timed-out stop detached it; either way handles outlive the worker.
    releaseMfObjectsSafely(m_stagingTex, m_reader);

    Frame::freeAligned(m_scratch.planeY);
    Frame::freeAligned(m_scratch.planeCb);
    Frame::freeAligned(m_scratch.planeCr);
    m_scratch.planeY = m_scratch.planeCb = m_scratch.planeCr = nullptr;
}

bool DecoderMF::open(const std::string& path) {
    closeInternal();
    auto st = std::make_shared<State>();
    st->m_videoPath = path;

    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(hr)) {
        geode::log::warn("DecoderMF: MFStartup failed (hr={})", hr);
        return false;
    }

    if (!st->setupD3D11()) {
        geode::log::warn("DecoderMF: D3D11 setup failed, continuing without HW accel");
    }

    if (!st->setupReader(path)) {
        return false;
    }

    if (!st->m_ring.init(st->m_outWidth, st->m_outHeight)) {
        return false;
    }

    if (st->m_downscaleFactor > 1) {
        int uvW = (st->m_width + 1) / 2;
        int uvH = (st->m_height + 1) / 2;
        st->m_scratch.planeY  = Frame::allocAligned(Frame::alignedSize(st->m_width, st->m_height));
        st->m_scratch.planeCb = Frame::allocAligned(Frame::alignedSize(uvW, uvH));
        st->m_scratch.planeCr = Frame::allocAligned(Frame::alignedSize(uvW, uvH));
        st->m_scratch.strideY  = Frame::alignedStride(st->m_width);
        st->m_scratch.strideCb = Frame::alignedStride(uvW);
        st->m_scratch.strideCr = Frame::alignedStride(uvW);
        st->m_scratch.width  = st->m_width;
        st->m_scratch.height = st->m_height;
        if (!st->m_scratch.planeY || !st->m_scratch.planeCb || !st->m_scratch.planeCr) {
            geode::log::warn("DecoderMF: scratch alloc failed, disabling downscale");
            return false;
        }
    }

    // fresh state: decoding/finished/threadDone already idle.
    m_state = std::move(st);
    return true;
}

bool DecoderMF::State::setupD3D11() {
    if (!acquireSharedD3D11(m_d3dDevice, m_d3dCtx)) {
        return false;
    }

    HRESULT hr = MFCreateDXGIDeviceManager(&m_resetToken, &m_dxgiMgr);
    if (FAILED(hr) || !m_dxgiMgr) {
        geode::log::warn("DecoderMF: MFCreateDXGIDeviceManager failed (hr={:08X})", static_cast<unsigned>(hr));
        releaseSharedD3D11();
        m_d3dDevice = nullptr;
        m_d3dCtx    = nullptr;
        return false;
    }

    hr = m_dxgiMgr->ResetDevice(m_d3dDevice, m_resetToken);
    m_dxvaEnabled = SUCCEEDED(hr);
    if (!m_dxvaEnabled) {
        geode::log::warn("DecoderMF: DXGI manager ResetDevice failed, DXVA unavailable");
    }

    m_sharedD3D = true;
    return true;
}

bool DecoderMF::State::setupReader(const std::string& path) {
    IMFAttributes* attrs = nullptr;
    HRESULT hr = MFCreateAttributes(&attrs, 3);
    if (FAILED(hr)) return false;

    hr = attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
    if (FAILED(hr)) {
        geode::log::warn("DecoderMF: failed to set MF_LOW_LATENCY");
    }

    if (m_dxvaEnabled && m_dxgiMgr) {
        hr = attrs->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, m_dxgiMgr);
        if (FAILED(hr)) {
            geode::log::warn("DecoderMF: failed to set D3D manager, DXVA disabled");
            m_dxvaEnabled = false;
        } else {
            geode::log::info("DecoderMF: DXVA hardware acceleration enabled");
        }
    }

    std::string normPath = path;
    std::replace(normPath.begin(), normPath.end(), '/', '\\');

    int wLen = MultiByteToWideChar(CP_UTF8, 0, normPath.c_str(), -1, nullptr, 0);
    if (wLen <= 0) { attrs->Release(); return false; }
    auto* wPath = new (std::nothrow) wchar_t[wLen];
    if (!wPath) { attrs->Release(); return false; }
    MultiByteToWideChar(CP_UTF8, 0, normPath.c_str(), -1, wPath, wLen);

    hr = MFCreateSourceReaderFromURL(wPath, attrs, &m_reader);
    delete[] wPath;
    attrs->Release();

    if (FAILED(hr) || !m_reader) {
        geode::log::warn("DecoderMF: MFCreateSourceReaderFromURL failed (hr={})", hr);
        return false;
    }

    if (!setOutputFormat()) {
        geode::log::warn("DecoderMF: failed to set any output format");
        return false;
    }

    IMFMediaType* currentType = nullptr;
    hr = m_reader->GetCurrentMediaType(
        static_cast<UINT32>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &currentType);
    if (FAILED(hr)) return false;

    UINT32 w = 0, h = 0;
    hr = MFGetAttributeSize(currentType, MF_MT_FRAME_SIZE, &w, &h);
    if (FAILED(hr)) { currentType->Release(); return false; }

    GUID actualSubtype = GUID_NULL;
    if (SUCCEEDED(currentType->GetGUID(MF_MT_SUBTYPE, &actualSubtype))) {
        if (actualSubtype != m_pixelFormat) {
            const char* actualName =
                actualSubtype == MFVideoFormat_NV12 ? "NV12" :
                actualSubtype == MFVideoFormat_I420 ? "I420" :
                actualSubtype == MFVideoFormat_YV12 ? "YV12" : "unknown";
            geode::log::warn("DecoderMF: actual output subtype ({}) differs from requested", actualName);
            m_pixelFormat = actualSubtype;
        }
    }
    UINT32 matrix = 0;
    if (SUCCEEDED(currentType->GetUINT32(MF_MT_YUV_MATRIX, &matrix))) {
        if (matrix == MFVideoTransferMatrix_BT709) m_colorMatrix = VideoColorMatrix::BT709;
        else if (matrix == MFVideoTransferMatrix_BT601) m_colorMatrix = VideoColorMatrix::BT601;
    }
    UINT32 nominal = 0;
    if (SUCCEEDED(currentType->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &nominal))) {
        m_fullRange = (nominal == MFNominalRange_Wide);
    }
    UINT32 rotation = 0;
    if (SUCCEEDED(currentType->GetUINT32(MF_MT_VIDEO_ROTATION, &rotation))) {
        // mf counts counterclockwise; the importer rotates clockwise.
        m_rotation = static_cast<int>((360 - rotation) % 360);
    }
    currentType->Release();

    m_width  = static_cast<int>(w);
    m_height = static_cast<int>(h);
    refreshLinearStride();

    // quality cap: integer scale keeps aspect and even 4:2:0 dims.
    m_outWidth  = m_width;
    m_outHeight = m_height;
    m_downscaleFactor = 1;
    int cap = paimon::settings::video::videoMaxDecodeDimension();
    if (cap > 0) {
        int maxDim = std::max(m_width, m_height);
        if (maxDim > cap) {
            int f = std::min((maxDim + cap - 1) / cap, 4);
            if (f >= 2) {
                m_downscaleFactor = f;
                m_outWidth  = std::max(2, (m_width  / f) & ~1);
                m_outHeight = std::max(2, (m_height / f) & ~1);
                geode::log::info("DecoderMF: downscaling {}x{} -> {}x{} (factor {}, quality cap {})",
                    m_width, m_height, m_outWidth, m_outHeight, f, cap);
            }
        }
    }

    PROPVARIANT var;
    hr = m_reader->GetPresentationAttribute(
        static_cast<UINT32>(MF_SOURCE_READER_MEDIASOURCE),
        MF_PD_DURATION, &var);
    if (SUCCEEDED(hr)) {
        if (var.vt == VT_UI8) {
            m_duration = static_cast<double>(var.uhVal.QuadPart) / 10000000.0;
        }
        PropVariantClear(&var);
    }

    return true;
}

bool DecoderMF::State::setOutputFormat() {
    const GUID formatsToTry[] = {
        MFVideoFormat_NV12,
        MFVideoFormat_I420,
        MFVideoFormat_YV12,  // y->cr->cb; swap required.
    };

    for (const auto& fmt : formatsToTry) {
        IMFMediaType* type = nullptr;
        HRESULT hr = MFCreateMediaType(&type);
        if (FAILED(hr)) continue;

        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE, fmt);

        hr = m_reader->SetCurrentMediaType(
            static_cast<UINT32>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
            nullptr, type);
        type->Release();

        if (SUCCEEDED(hr)) {
            m_pixelFormat = fmt;
            const char* name =
                fmt == MFVideoFormat_NV12 ? "NV12" :
                fmt == MFVideoFormat_I420 ? "I420" : "YV12";
            geode::log::info("DecoderMF: output format set to {}", name);
            return true;
        }
    }
    return false;
}

// derive padded y rows from buffer size, not codec alignment guesses.
static int deriveYPlaneRows(size_t bufferSize, int stride, int visibleHeight) {
    int heuristic = (visibleHeight + 15) & ~15;
    if (bufferSize == 0 || stride <= 0 || visibleHeight <= 0) return heuristic;

    long long derived = static_cast<long long>(bufferSize) * 2 /
                        (static_cast<long long>(stride) * 3);

    if (derived >= visibleHeight && derived <= static_cast<long long>(visibleHeight) + 256) {
        return static_cast<int>(derived);
    }
    return heuristic;
}

// nv12 needs same room as cb+cr apart.
static long long planar420Size(int srcStride, int alignedH) {
    long long const uvStride = (static_cast<long long>(srcStride) + 1) / 2;
    long long const alignedUvH = (static_cast<long long>(alignedH) + 1) / 2;
    return static_cast<long long>(srcStride) * alignedH + 2 * uvStride * alignedUvH;
}

// -1 when nothing fits.
static int detectLinearStride(size_t bufLen, int width, int visibleHeight, int hintedStride) {
    auto const fits = [&](int stride) {
        if (stride < width || bufLen == 0) return false;
        return planar420Size(stride, deriveYPlaneRows(bufLen, stride, visibleHeight)) ==
            static_cast<long long>(bufLen);
    };
    if (hintedStride >= width && fits(hintedStride)) return hintedStride;
    for (int stride = width; stride <= width + 64; ++stride) {
        if (stride != hintedStride && fits(stride)) {
            geode::log::info("DecoderMF: linear stride autodetected as {} for {} px rows",
                stride, width);
            return stride;
        }
    }
    // wine pads rows to alignment multiples past width + 64.
    for (int align : {32, 64, 128}) {
        int stride = (width + align - 1) & ~(align - 1);
        if (stride <= width + 64 || stride == hintedStride || !fits(stride)) continue;
        geode::log::info("DecoderMF: linear stride autodetected as {} for {} px rows",
            stride, width);
        return stride;
    }
    // copying with a guessed stride shears the frame, so signal failure.
    return -1;
}

bool DecoderMF::State::copyPlanesToSlot2D(BYTE* scanline0, LONG lStride, Frame& slot, size_t bufferSize) {
    // yuv surfaces are top-down; a negative stride is not a supported layout.
    if (!scanline0 || bufferSize == 0 || m_width <= 0 || m_height <= 0 || lStride < m_width) return false;
    if (!slot.planeY || !slot.planeCb || !slot.planeCr) return false;

    int const uvW = (m_width + 1) / 2;
    int const uvH = (m_height + 1) / 2;
    if (slot.strideY < m_width || slot.strideCb < uvW || slot.strideCr < uvW) return false;

    auto const stride = static_cast<uint64_t>(lStride);
    auto const uvStride = (stride + 1) / 2;
    int const alignedH = deriveYPlaneRows(bufferSize, static_cast<int>(lStride), m_height);
    auto const uvStart = stride * alignedH;
    auto const secondPlane = uvStart + uvStride * ((alignedH + 1) / 2);
    auto const fits = [&](uint64_t offset, uint64_t rowStride, int width, int height) {
        return rowStride >= static_cast<uint64_t>(width) &&
               offset + rowStride * (height - 1) + width <= bufferSize;
    };

    if (!fits(0, stride, m_width, m_height)) return false;
    if (m_pixelFormat == MFVideoFormat_NV12) {
        if (!fits(uvStart, stride, uvW * 2, uvH)) return false;
    } else if (m_pixelFormat == MFVideoFormat_I420 || m_pixelFormat == MFVideoFormat_YV12) {
        if (!fits(uvStart, uvStride, uvW, uvH) ||
            !fits(secondPlane, uvStride, uvW, uvH)) return false;
    } else {
        return false;
    }

    paimon::copyStridedRows(slot.planeY, static_cast<size_t>(slot.strideY), scanline0,
        static_cast<size_t>(stride), static_cast<size_t>(m_width), m_height);

    if (m_pixelFormat == MFVideoFormat_NV12) {
        libyuv::SplitUVPlane(scanline0 + static_cast<size_t>(uvStart), lStride,
                            slot.planeCb, slot.strideCb, slot.planeCr, slot.strideCr, uvW, uvH);
    } else {
        auto* cb = scanline0 + static_cast<size_t>(uvStart);
        auto* cr = scanline0 + static_cast<size_t>(secondPlane);
        if (m_pixelFormat == MFVideoFormat_YV12) std::swap(cb, cr);
        paimon::copyStridedRows(slot.planeCb, static_cast<size_t>(slot.strideCb), cb,
            static_cast<size_t>(uvStride), static_cast<size_t>(uvW), uvH);
        paimon::copyStridedRows(slot.planeCr, static_cast<size_t>(slot.strideCr), cr,
            static_cast<size_t>(uvStride), static_cast<size_t>(uvW), uvH);
    }
    return true;
}

// wine hides imf2dbuffer; padded rows need stride detect.
void DecoderMF::State::refreshLinearStride() {
    m_linearStride = m_width;
    if (!m_reader) return;

    IMFMediaType* type = nullptr;
    HRESULT hr = m_reader->GetCurrentMediaType(
        static_cast<UINT32>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &type);
    if (FAILED(hr) || !type) return;

    LONG stride = 0;
    UINT32 declared = 0;
    if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &declared))) {
        LONG const value = static_cast<LONG>(declared);
        stride = value < 0 ? -value : value;
    } else if (FAILED(MFGetStrideForBitmapInfoHeader(
                   m_pixelFormat.Data1, m_width, &stride))) {
        stride = 0;
    }
    type->Release();

    if (stride > m_width) {
        m_linearStride = static_cast<int>(stride);
        geode::log::info("DecoderMF: linear stride {} for {} px rows",
            m_linearStride, m_width);
    }
}

bool DecoderMF::State::copyPlanesToSlotLinear(BYTE* data, DWORD bufLen, Frame& slot) {
    if (!data || bufLen == 0) return false;
    int const hinted = std::max(m_width, m_linearStride);
    int const stride = detectLinearStride(bufLen, m_width, m_height, hinted);
    if (stride < 0) return false;
    m_linearStride = stride;
    return copyPlanesToSlot2D(data, stride, slot, bufLen);
}

bool DecoderMF::State::createStagingTexture() {
    if (!m_d3dDevice || m_width <= 0 || m_height <= 0) return false;

    if (m_stagingTex) {
        m_stagingTex->Release();
        m_stagingTex = nullptr;
    }

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = static_cast<UINT>(m_width);
    desc.Height = static_cast<UINT>(m_height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_NV12;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    HRESULT hr = m_d3dDevice->CreateTexture2D(&desc, nullptr, &m_stagingTex);
    if (FAILED(hr) || !m_stagingTex) {
        geode::log::warn("DecoderMF: failed to create staging texture ({}x{})", m_width, m_height);
        return false;
    }
    geode::log::info("DecoderMF: staging texture created ({}x{}, NV12)", m_width, m_height);
    return true;
}

bool DecoderMF::State::copyPlanesFromD3D11(ID3D11Texture2D* srcTexture, UINT subresource, Frame& slot) {
    if (!m_d3dCtx || !srcTexture) return false;

    D3D11_TEXTURE2D_DESC srcDesc = {};
    srcTexture->GetDesc(&srcDesc);

    if (srcDesc.Format == DXGI_FORMAT_420_OPAQUE ||
        srcDesc.Format == DXGI_FORMAT_AI44 ||
        srcDesc.Format == DXGI_FORMAT_IA44 ||
        srcDesc.Format == DXGI_FORMAT_P8 ||
        srcDesc.Format == DXGI_FORMAT_A8P8 ||
        srcDesc.Format == DXGI_FORMAT_UNKNOWN) {
        geode::log::warn("DecoderMF: DXVA output format {} is not CPU-readable, falling back",
            static_cast<int>(srcDesc.Format));
        return false;
    }

    if (!m_stagingTex || m_stagingFormat != srcDesc.Format ||
        m_stagingWidth != srcDesc.Width || m_stagingHeight != srcDesc.Height) {
        if (m_stagingTex) { m_stagingTex->Release(); m_stagingTex = nullptr; }

        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = srcDesc.Width;
        desc.Height = srcDesc.Height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = srcDesc.Format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        HRESULT hr = m_d3dDevice->CreateTexture2D(&desc, nullptr, &m_stagingTex);
        if (FAILED(hr) || !m_stagingTex) {
            geode::log::warn("DecoderMF: failed to create staging texture ({}x{}, format={})",
                srcDesc.Width, srcDesc.Height, static_cast<int>(srcDesc.Format));
            return false;
        }
        m_stagingFormat = srcDesc.Format;
        m_stagingWidth = srcDesc.Width;
        m_stagingHeight = srcDesc.Height;
        geode::log::info("DecoderMF: staging texture created ({}x{}, format={})",
            srcDesc.Width, srcDesc.Height, static_cast<int>(srcDesc.Format));
    }

    // serialize dxva and copy paths for driver safety.
    bool ok = false;
    {
        std::lock_guard<std::mutex> ctxLk(m_d3dCtxMutex);

        m_d3dCtx->CopySubresourceRegion(m_stagingTex, 0, 0, 0, 0, srcTexture, subresource, nullptr);

        D3D11_MAPPED_SUBRESOURCE mapped = {};
        HRESULT hr = m_d3dCtx->Map(m_stagingTex, 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) {
            geode::log::warn("DecoderMF: failed to map staging texture (hr={:08X})", static_cast<unsigned>(hr));
            return false;
        }

        BYTE* scanline0 = static_cast<BYTE*>(mapped.pData);
        LONG lStride = static_cast<LONG>(mapped.RowPitch);

        size_t mappedSize = static_cast<size_t>(mapped.RowPitch) * m_stagingHeight * 3 / 2;
        ok = copyPlanesToSlot2D(scanline0, lStride, slot, mappedSize);

        m_d3dCtx->Unmap(m_stagingTex, 0);
    }
    return ok;
}

void DecoderMF::startDecoding() {
    auto st = m_state;
    if (!st) return;
    if (st->m_decoding.load(std::memory_order_relaxed)) return;
    // never run two workers on one state: an orphan detached by a
    // timed-out stop still owns this state until it exits.
    if (!st->m_threadDone.load(std::memory_order_acquire)) {
        geode::log::warn("DecoderMF: previous worker still draining, start deferred");
        return;
    }
    st->m_decoding.store(true, std::memory_order_relaxed);
    st->m_finished.store(false, std::memory_order_relaxed);
    st->m_threadDone.store(false, std::memory_order_release);
    m_thread = std::thread([st] { st->decodeLoop(); });
}

void DecoderMF::stopDecoding() {
    auto st = m_state;
    if (!st) {
        if (m_thread.joinable()) m_thread.join();
        return;
    }

    st->m_decoding.store(false, std::memory_order_release);
    st->m_ring.wakeAll();

    // flush wakes a worker blocked in ReadSample() so the bounded join below
    // never waits on an infinite network read; corrupt files fail fast in
    // the loop. seh covers force-close after mf unload (see flushReaderSafely:
    // __try cannot live here because shared_ptr<State> requires unwinding).
    // Keep a COM reference while flushing: the worker may swap m_reader in
    // fallbackToSoftwareDecode() on another thread.
    IMFSourceReader* reader = nullptr;
    {
        std::lock_guard<std::mutex> lock(st->m_readerMutex);
        reader = st->m_reader;
        if (reader) reader->AddRef();
    }
    if (reader) {
        flushReaderSafely(reader);
        reader->Release();
    }

    if (m_thread.joinable()) {
        paimon::joinOrDetachWithWarning(m_thread, std::chrono::milliseconds(25), "DecoderMF", [&] {
            return st->m_threadDone.load(std::memory_order_acquire);
        });
    }
}

void DecoderMF::State::decodeLoop() {
    // every exit path below signals threadDone, bounding the join in
    // stopDecoding(); the stop flag is re-checked after each ReadSample.
    ThreadExitSignal exitSignal(m_threadDone);
    geode::utils::thread::setName("PaimonDecodeMF");
    // com must be initialized on the decode thread.
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    int frameCount = 0;
    // last good timestamp; feeds the fallback when a sample carries none.
    double lastPts = -1.0;
    while (m_decoding.load(std::memory_order_relaxed)) {
        if (m_ring.isFull()) {
            m_ring.waitForWritable(50, &m_decoding);
            continue;
        }

        DWORD streamIdx = 0, flags = 0;
        IMFSample* sample = nullptr;
        HRESULT hr = m_reader->ReadSample(
            static_cast<UINT32>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
            0, &streamIdx, &flags, nullptr, &sample);

        if (FAILED(hr) || !m_decoding.load(std::memory_order_relaxed)) {
            if (sample) sample->Release();
            if (FAILED(hr) && m_decoding.load(std::memory_order_relaxed)) {
                geode::log::warn("DecoderMF: ReadSample failed (hr={})", hr);
            }
            m_finished.store(true, std::memory_order_release);
            break;
        }

        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (sample) sample->Release();
            if (m_looping.load(std::memory_order_relaxed)) {
                // rewind in-thread; pts restarts at 0.
                PROPVARIANT pos;
                PropVariantInit(&pos);
                pos.vt = VT_I8;
                pos.hVal.QuadPart = 0;
                HRESULT seekHr = m_reader->SetCurrentPosition(GUID_NULL, pos);
                PropVariantClear(&pos);
                if (SUCCEEDED(seekHr)) continue;
                geode::log::warn("DecoderMF: loop rewind failed (hr={:08X})",
                                 static_cast<unsigned>(seekHr));
            }
            geode::log::info("DecoderMF: end of stream after {} frames", frameCount);
            m_finished.store(true, std::memory_order_release);
            break;
        }

        constexpr DWORD kFlushFlag = 0x200;
        if (flags & kFlushFlag) {
            if (sample) sample->Release();
            continue;
        }

        if (!sample) continue;

        auto* slot = m_ring.nextWrite();
        if (!slot) {
            sample->Release();
            m_ring.waitForWritable(50, &m_decoding);
            continue;
        }

        LONGLONG pts100ns = 0;
        // missing timestamps must not read as pts=0.
        double pts = std::numeric_limits<double>::quiet_NaN();
        if (SUCCEEDED(sample->GetSampleTime(&pts100ns))) {
            pts = static_cast<double>(pts100ns) / 10000000.0;
            lastPts = pts;
        } else if (lastPts >= 0.0) {
            pts = lastPts + 1.0 / 30.0;
            lastPts = pts;
        }
        if (!std::isfinite(pts)) {
            pts = lastPts >= 0.0 ? lastPts + 1.0 / 30.0 : 0.0;
            lastPts = pts;
        }
        slot->pts = pts;

        IMFMediaBuffer* buf = nullptr;
        hr = sample->GetBufferByIndex(0, &buf);
        if (FAILED(hr) || !buf) {
            sample->Release();
            continue;
        }

        DWORD bufLen = 0;
        buf->GetCurrentLength(&bufLen);

        bool copied = false;

        Frame* dst = (m_downscaleFactor > 1) ? &m_scratch : slot;

        if (m_dxvaEnabled && m_d3dCtx) {
            IMFDXGIBuffer* dxgiBuf = nullptr;
            hr = buf->QueryInterface(IID_PPV_ARGS(&dxgiBuf));
            if (SUCCEEDED(hr) && dxgiBuf) {
                ID3D11Texture2D* tex = nullptr;
                UINT subresource = 0;
                hr = dxgiBuf->GetResource(IID_PPV_ARGS(&tex));
                if (SUCCEEDED(hr) && tex) {
                    dxgiBuf->GetSubresourceIndex(&subresource);

                    copied = copyPlanesFromD3D11(tex, subresource, *dst);

                    tex->Release();
                }
                dxgiBuf->Release();
            }
        }

        if (!copied) {
            IMF2DBuffer2* buf2d = nullptr;
            hr = buf->QueryInterface(IID_PPV_ARGS(&buf2d));
            if (SUCCEEDED(hr) && buf2d) {
                BYTE* scanline0 = nullptr;
                BYTE* bufferStart = nullptr;
                LONG lStride = 0;
                DWORD cbBuffer = 0;
                hr = buf2d->Lock2DSize(MF2DBuffer_LockFlags_Read,
                                       &scanline0, &lStride,
                                       &bufferStart, &cbBuffer);
                if (SUCCEEDED(hr)) {
                    if (bufferStart && scanline0 && scanline0 >= bufferStart &&
                        static_cast<size_t>(scanline0 - bufferStart) < cbBuffer) {
                        auto const available = cbBuffer - static_cast<size_t>(scanline0 - bufferStart);
                        copied = copyPlanesToSlot2D(scanline0, lStride, *dst, available);
                    }
                    buf2d->Unlock2D();
                }
                buf2d->Release();
            }
        }

        if (!copied) {
            BYTE* data = nullptr;
            hr = buf->Lock(&data, nullptr, &bufLen);
            if (SUCCEEDED(hr) && data) {
                copied = copyPlanesToSlotLinear(data, bufLen, *dst);
                buf->Unlock();
            }
        }

        buf->Release();
        sample->Release();

        if (copied) {
            if (m_downscaleFactor > 1) {
                downscalePlanes(m_scratch, *slot, m_downscaleFactor);
            }
            m_dxvaReadbackFailures = 0;
            m_ring.commitWrite();
            ++frameCount;
            if (frameCount == 1) {
                geode::log::info("DecoderMF: first frame decoded ({}x{}, format={}, dxva={})", m_width, m_height,
                    m_pixelFormat == MFVideoFormat_I420 ? "I420" :
                    m_pixelFormat == MFVideoFormat_YV12 ? "YV12" : "NV12",
                    m_dxvaEnabled ? "yes" : "no");
            }
        } else if (m_dxvaEnabled) {
            ++m_dxvaReadbackFailures;
            if (m_dxvaReadbackFailures >= 3) {
                geode::log::warn("DecoderMF: DXVA readback failed {} times, falling back to software decode",
                    m_dxvaReadbackFailures);
                if (fallbackToSoftwareDecode(m_videoPath)) {
                    geode::log::info("DecoderMF: switched to software decode, continuing");
                } else {
                    geode::log::warn("DecoderMF: software decode fallback failed, stopping");
                    m_finished.store(true, std::memory_order_release);
                    break;
                }
            }
        }
    }

    CoUninitialize();
}


bool DecoderMF::State::fallbackToSoftwareDecode(const std::string& path) {
    m_dxvaEnabled = false;
    m_dxvaReadbackFailures = 0;

    {
        std::lock_guard<std::mutex> ctxLk(m_d3dCtxMutex);
        if (m_stagingTex) {
            m_stagingTex->Release();
            m_stagingTex = nullptr;
        }
    }
    m_stagingFormat = DXGI_FORMAT_UNKNOWN;
    m_stagingWidth = 0;
    m_stagingHeight = 0;

    IMFSourceReader* oldReader = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_readerMutex);
        oldReader = m_reader;
        m_reader = nullptr;
    }
    if (oldReader) oldReader->Release();

    IMFAttributes* attrs = nullptr;
    HRESULT hr = MFCreateAttributes(&attrs, 3);
    if (FAILED(hr)) return false;

    hr = attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
    if (FAILED(hr)) {
        geode::log::warn("DecoderMF: fallback - failed to set MF_LOW_LATENCY");
    }

    hr = attrs->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, TRUE);
    if (FAILED(hr)) {
        geode::log::warn("DecoderMF: fallback - failed to disable DXVA");
    }

    std::string normPath = path;
    std::replace(normPath.begin(), normPath.end(), '/', '\\');

    int wLen = MultiByteToWideChar(CP_UTF8, 0, normPath.c_str(), -1, nullptr, 0);
    if (wLen <= 0) { attrs->Release(); return false; }
    auto* wPath = new (std::nothrow) wchar_t[wLen];
    if (!wPath) { attrs->Release(); return false; }
    MultiByteToWideChar(CP_UTF8, 0, normPath.c_str(), -1, wPath, wLen);

    IMFSourceReader* newReader = nullptr;
    hr = MFCreateSourceReaderFromURL(wPath, attrs, &newReader);
    delete[] wPath;
    attrs->Release();

    if (FAILED(hr) || !newReader) {
        geode::log::warn("DecoderMF: fallback - MFCreateSourceReaderFromURL failed (hr={})", hr);
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_readerMutex);
        m_reader = newReader;
        if (!setOutputFormat()) {
            geode::log::warn("DecoderMF: fallback - failed to set output format");
            m_reader->Release();
            m_reader = nullptr;
            return false;
        }
        refreshLinearStride();
    }

    geode::log::info("DecoderMF: successfully switched to software decode");
    return true;
}

void DecoderMF::seekTo(double seconds) {
    auto st = m_state;
    if (!st) return;
    bool wasDecoding = st->m_decoding.load(std::memory_order_relaxed);
    stopDecoding();
    // an orphan detached by a timed-out stop still owns the reader.
    if (!st->m_threadDone.load(std::memory_order_acquire)) {
        geode::log::warn("DecoderMF: orphan worker still owns reader, seek skipped");
        return;
    }

    while (st->m_ring.nextRead()) st->m_ring.commitRead();

    PROPVARIANT var;
    var.vt = VT_I8;
    var.hVal.QuadPart = static_cast<LONGLONG>(seconds * 10000000.0);
    {
        std::lock_guard<std::mutex> lock(st->m_readerMutex);
        if (!st->m_reader) {
            PropVariantClear(&var);
            return;
        }
        st->m_reader->SetCurrentPosition(GUID_NULL, var);
    }
    PropVariantClear(&var);

    st->m_finished.store(false, std::memory_order_relaxed);
    if (wasDecoding) startDecoding();
}

void DecoderMF::State::downscalePlanes(const Frame& src, Frame& dst, int) {
    libyuv::ScalePlane(src.planeY, src.strideY, m_width, m_height,
                       dst.planeY, dst.strideY, m_outWidth, m_outHeight,
                       libyuv::kFilterBox);
    int srcUvW = (m_width + 1) / 2,  srcUvH = (m_height + 1) / 2;
    int dstUvW = (m_outWidth + 1) / 2, dstUvH = (m_outHeight + 1) / 2;
    libyuv::ScalePlane(src.planeCb, src.strideCb, srcUvW, srcUvH,
                       dst.planeCb, dst.strideCb, dstUvW, dstUvH,
                       libyuv::kFilterBox);
    libyuv::ScalePlane(src.planeCr, src.strideCr, srcUvW, srcUvH,
                       dst.planeCr, dst.strideCr, dstUvW, dstUvH,
                       libyuv::kFilterBox);
}

bool DecoderMF::skipFrame() {
    auto st = m_state;
    return st ? st->m_ring.skipRead() : false;
}

double DecoderMF::getDuration() const {
    auto st = m_state;
    return st ? st->m_duration : 0.0;
}
int DecoderMF::getWidth()  const {
    auto st = m_state;
    return st ? (st->m_outWidth  > 0 ? st->m_outWidth  : st->m_width) : 0;
}
int DecoderMF::getHeight() const {
    auto st = m_state;
    return st ? (st->m_outHeight > 0 ? st->m_outHeight : st->m_height) : 0;
}
int DecoderMF::getNativeWidth()  const {
    auto st = m_state;
    return st ? st->m_width : 0;
}
int DecoderMF::getNativeHeight() const {
    auto st = m_state;
    return st ? st->m_height : 0;
}
bool DecoderMF::isFinished() const {
    auto st = m_state;
    return st ? st->m_finished.load(std::memory_order_acquire) : false;
}

double DecoderMF::peekNextPTS() const {
    auto st = m_state;
    return st ? st->m_ring.peekNextPTS() : DBL_MAX;
}

double DecoderMF::peekSecondPTS() const {
    auto st = m_state;
    return st ? st->m_ring.peekSecondPTS() : DBL_MAX;
}

const VideoFrame* DecoderMF::peekFrame() {
    auto st = m_state;
    return st ? st->m_ring.peekRead() : nullptr;
}

void DecoderMF::releaseFrame() {
    auto st = m_state;
    if (st && st->m_ring.peekRead()) st->m_ring.commitRead();
}

void DecoderMF::closeInternal() {
    stopDecoding();
    // reader + ring + staging live in State: a detached orphan keeps its
    // copy alive until it exits, so this never frees memory it still writes.
    m_state.reset();
}

}

#endif
