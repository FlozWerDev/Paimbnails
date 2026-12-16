#include "PBOUploader.hpp"
#include "VideoDecoder.hpp"
#include "../core/GLContextReload.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include <Geode/loader/Log.hpp>
#include <Geode/cocos/CCDirector.h>
#include <Geode/cocos/platform/CCEGLViewProtocol.h>
#include <Geode/cocos/platform/CCGL.h>
#include <cstring>
#include <limits>
#include <thread>

// load gl sync functions dynamically on windows.
#if defined(GEODE_IS_WINDOWS)
#include <windows.h>

// msvc's gl header exposes only gl 1.1 types;
typedef GLsync  (GLAPIENTRY* PFN_FENCESYNC)(GLenum, GLbitfield);
typedef GLenum  (GLAPIENTRY* PFN_CLIENTWAITSYNC)(GLsync, GLbitfield, GLuint64);
typedef void    (GLAPIENTRY* PFN_DELETESYNC)(GLsync);
typedef void*   (GLAPIENTRY* PFN_MAPBUFFERRANGE)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
typedef GLboolean (GLAPIENTRY* PFN_UNMAPBUFFER)(GLenum);

static PFN_FENCESYNC       pglFenceSync       = nullptr;
static PFN_CLIENTWAITSYNC  pglClientWaitSync  = nullptr;
static PFN_DELETESYNC      pglDeleteSync      = nullptr;
static PFN_MAPBUFFERRANGE  pglMapBufferRange  = nullptr;
static PFN_UNMAPBUFFER     pglUnmapBuffer     = nullptr;

static void loadGLSyncFunctions() {
    // WGL may return 1, 2, 3 or -1 for unsupported functions. Reload for each
    // context: a graphics-mode change can invalidate previously loaded pointers.
    auto load = []<typename Function>(char const* name) -> Function {
        auto address = wglGetProcAddress(name);
        auto value = reinterpret_cast<std::uintptr_t>(address);
        if (value <= 3 || value == std::numeric_limits<std::uintptr_t>::max()) return nullptr;
        return reinterpret_cast<Function>(address);
    };
    pglMapBufferRange = load.operator()<PFN_MAPBUFFERRANGE>("glMapBufferRange");
    pglUnmapBuffer    = load.operator()<PFN_UNMAPBUFFER>("glUnmapBuffer");
    pglFenceSync      = load.operator()<PFN_FENCESYNC>("glFenceSync");
    pglClientWaitSync = load.operator()<PFN_CLIENTWAITSYNC>("glClientWaitSync");
    pglDeleteSync     = load.operator()<PFN_DELETESYNC>("glDeleteSync");

    if (!pglFenceSync || !pglClientWaitSync || !pglDeleteSync) {
        geode::log::warn("PBOUploader: GL sync functions not available - fence sync disabled");
        pglFenceSync      = nullptr;
        pglClientWaitSync = nullptr;
        pglDeleteSync     = nullptr;
    }
}

#undef glMapBufferRange
#define glMapBufferRange pglMapBufferRange
#undef glUnmapBuffer
#define glUnmapBuffer pglUnmapBuffer
#undef glFenceSync
#undef glClientWaitSync
#undef glDeleteSync
#define glFenceSync       pglFenceSync
#define glClientWaitSync  pglClientWaitSync
#define glDeleteSync      pglDeleteSync
#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define GL_TIMEOUT_EXPIRED            0x911B
#define GL_ALREADY_SIGNALED           0x911A
#define GL_CONDITION_SATISFIED        0x911C

#elif defined(GEODE_IS_ANDROID)
#include <GLES2/gl2ext.h>
#include <EGL/egl.h>

#ifndef GL_PIXEL_UNPACK_BUFFER
#define GL_PIXEL_UNPACK_BUFFER 0x88EC
#endif
#ifndef GL_MAP_WRITE_BIT
#define GL_MAP_WRITE_BIT 0x0002
#endif
#ifndef GL_MAP_INVALIDATE_BUFFER_BIT
#define GL_MAP_INVALIDATE_BUFFER_BIT 0x0008
#endif
#ifndef GL_MAP_UNSYNCHRONIZED_BIT
#define GL_MAP_UNSYNCHRONIZED_BIT 0x0020
#endif
#ifndef GL_SYNC_GPU_COMMANDS_COMPLETE
#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#endif
#ifndef GL_TIMEOUT_EXPIRED
#define GL_TIMEOUT_EXPIRED 0x911B
#endif
#ifndef GL_ALREADY_SIGNALED
#define GL_ALREADY_SIGNALED 0x911A
#endif
#ifndef GL_CONDITION_SATISFIED
#define GL_CONDITION_SATISFIED 0x911C
#endif

typedef void* (*PFN_glMapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
typedef GLboolean (*PFN_glUnmapBuffer)(GLenum);
typedef GLsync (*PFN_glFenceSync)(GLenum, GLbitfield);
typedef GLenum (*PFN_glClientWaitSync)(GLsync, GLbitfield, GLuint64);
typedef void (*PFN_glDeleteSync)(GLsync);

static PFN_glMapBufferRange pglMapBufferRange  = nullptr;
static PFN_glUnmapBuffer   pglUnmapBuffer      = nullptr;
static PFN_glFenceSync     pglFenceSync        = nullptr;
static PFN_glClientWaitSync pglClientWaitSync  = nullptr;
static PFN_glDeleteSync    pglDeleteSync       = nullptr;

// pbo uploads are gles3-only; function pointers alone are not a reliable gate,
// so check the actual context version.
static bool isGLES3Context() {
    static int cached = -1;
    if (cached < 0) {
        if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
            return false;
        }
        const char* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        if (!ver) {
            return false;
        }
        cached = std::strstr(ver, "OpenGL ES 3") ? 1 : 0;
        if (cached == 0) {
            geode::log::info("PBOUploader: GL context is not GLES3 ('{}') - "
                             "PBO uploads disabled, using direct texture upload",
                             ver);
        }
    }
    return cached == 1;
}

static void loadGLSyncFunctions() {
    if (pglMapBufferRange) return;
    pglMapBufferRange  = (PFN_glMapBufferRange)eglGetProcAddress("glMapBufferRange");
    pglUnmapBuffer     = (PFN_glUnmapBuffer)eglGetProcAddress("glUnmapBuffer");
    pglFenceSync       = (PFN_glFenceSync)eglGetProcAddress("glFenceSync");
    pglClientWaitSync  = (PFN_glClientWaitSync)eglGetProcAddress("glClientWaitSync");
    pglDeleteSync      = (PFN_glDeleteSync)eglGetProcAddress("glDeleteSync");

    if (!pglMapBufferRange || !pglUnmapBuffer) {
        geode::log::warn("PBOUploader: glMapBufferRange/glUnmapBuffer not available on this device");
        pglMapBufferRange = nullptr;
        pglUnmapBuffer    = nullptr;
    }
    if (!pglFenceSync || !pglClientWaitSync || !pglDeleteSync) {
        geode::log::warn("PBOUploader: GLES3 fence sync not available; PBO rotation will be unprotected");
        pglFenceSync      = nullptr;
        pglClientWaitSync = nullptr;
        pglDeleteSync     = nullptr;
    }
}

#define glMapBufferRange pglMapBufferRange
#undef glUnmapBuffer
#define glUnmapBuffer    pglUnmapBuffer

#undef glFenceSync
#undef glClientWaitSync
#undef glDeleteSync
#define glFenceSync       pglFenceSync
#define glClientWaitSync  pglClientWaitSync
#define glDeleteSync      pglDeleteSync

#elif defined(GEODE_IS_IOS)

#ifndef GL_PIXEL_UNPACK_BUFFER
#define GL_PIXEL_UNPACK_BUFFER 0x88EC
#endif
#ifndef GL_MAP_WRITE_BIT
#define GL_MAP_WRITE_BIT 0x0002
#endif
#ifndef GL_MAP_INVALIDATE_BUFFER_BIT
#define GL_MAP_INVALIDATE_BUFFER_BIT 0x0008
#endif
#ifndef GL_MAP_UNSYNCHRONIZED_BIT
#define GL_MAP_UNSYNCHRONIZED_BIT 0x0020
#endif
#ifndef GL_SYNC_GPU_COMMANDS_COMPLETE
#define GL_SYNC_GPU_COMMANDS_COMPLETE GL_SYNC_GPU_COMMANDS_COMPLETE_APPLE
#endif
#ifndef GL_TIMEOUT_EXPIRED
#define GL_TIMEOUT_EXPIRED GL_TIMEOUT_EXPIRED_APPLE
#endif
#ifndef GL_ALREADY_SIGNALED
#define GL_ALREADY_SIGNALED GL_ALREADY_SIGNALED_APPLE
#endif
#ifndef GL_CONDITION_SATISFIED
#define GL_CONDITION_SATISFIED GL_CONDITION_SATISFIED_APPLE
#endif

#define glFenceSync(cond, flags)              glFenceSyncAPPLE(cond, flags)
#define glClientWaitSync(sync, flags, timeout) glClientWaitSyncAPPLE(sync, flags, timeout)
#define glDeleteSync(sync)                    glDeleteSyncAPPLE(sync)

#ifndef glMapBufferRange
#define glMapBufferRange glMapBufferRangeEXT
#endif
#ifndef glUnmapBuffer
#define glUnmapBuffer glUnmapBufferOES
#endif

static void loadGLSyncFunctions() {}

#elif defined(GEODE_IS_MACOS)
#include <dlfcn.h>
#ifndef GL_MAP_WRITE_BIT
#define GL_MAP_WRITE_BIT 0x0002
#endif
#ifndef GL_MAP_INVALIDATE_BUFFER_BIT
#define GL_MAP_INVALIDATE_BUFFER_BIT 0x0008
#endif
#ifndef GL_MAP_UNSYNCHRONIZED_BIT
#define GL_MAP_UNSYNCHRONIZED_BIT 0x0020
#endif
#ifndef GL_PIXEL_UNPACK_BUFFER
#define GL_PIXEL_UNPACK_BUFFER 0x88EC
#endif

typedef void* (*PFN_glMapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
typedef GLboolean (*PFN_glUnmapBuffer)(GLenum);

static PFN_glMapBufferRange pglMapBufferRange = nullptr;
static PFN_glUnmapBuffer   pglUnmapBuffer    = nullptr;

static void loadGLSyncFunctions() {
    if (pglMapBufferRange) return;
    pglMapBufferRange = (PFN_glMapBufferRange)dlsym(RTLD_DEFAULT, "glMapBufferRange");
    pglUnmapBuffer    = (PFN_glUnmapBuffer)dlsym(RTLD_DEFAULT, "glUnmapBuffer");
    if (!pglMapBufferRange || !pglUnmapBuffer) {
        geode::log::warn("PBOUploader: glMapBufferRange/glUnmapBuffer not available on this macOS GL context");
        pglMapBufferRange = nullptr;
        pglUnmapBuffer    = nullptr;
    }
}

#define glMapBufferRange pglMapBufferRange
#undef glUnmapBuffer
#define glUnmapBuffer    pglUnmapBuffer
#endif

namespace paimon::video {

bool PBOUploader::canCallGL() const {
    if (std::this_thread::get_id() != m_ownerThread) return false;
    if (paimon::isRuntimeShuttingDown() || paimon::glreload::isCleaningLostContext()) return false;
    if (m_glEpoch == 0 || m_glEpoch != paimon::glreload::contextEpoch()) return false;
    auto* dir = cocos2d::CCDirector::get();
    if (!dir || !dir->getOpenGLView()) return false;
#if defined(GEODE_IS_WINDOWS)
    if (!wglGetCurrentContext()) return false;
#elif defined(GEODE_IS_ANDROID)
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) return false;
#endif
    return true;
}

bool PBOUploader::checkAndClearFence(int idx) {
    GLsync& fence = m_slots[idx].fence;
    if (!fence) return true;

    if (!canCallGL()) {
        fence = nullptr;
        return true;
    }

#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID) || defined(GEODE_IS_MACOS)
    if (!glFenceSync || !glClientWaitSync || !glDeleteSync) {
        fence = nullptr;
        return true;
    }
#endif

    GLenum result = glClientWaitSync(fence, 0, 0);
    if (result == GL_TIMEOUT_EXPIRED) {
        return false;
    }

    glDeleteSync(fence);
    fence = nullptr;
    return true;
}

bool PBOUploader::isSlotReady(int idx) {
    return checkAndClearFence(idx);
}

int PBOUploader::claimReadySlot() {
    for (int attempt = 0; attempt < m_activeSlots; ++attempt) {
        int idx = (m_uploadIdx + attempt) % m_activeSlots;
        if (checkAndClearFence(idx)) {
            m_uploadIdx = idx;
            return idx;
        }
    }
    return -1;
}

void PBOUploader::deleteAllFences() {
    bool const glSafe = canCallGL();
    for (int i = 0; i < m_activeSlots; ++i) {
        if (m_slots[i].fence) {
            if (glSafe) {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID) || defined(GEODE_IS_MACOS)
                if (glDeleteSync)
#endif
                    glDeleteSync(m_slots[i].fence);
            }
            m_slots[i].fence = nullptr;
        }
    }
}

bool PBOUploader::beginInit() {
    if (m_initialized) shutdown();

    if (paimon::isRuntimeShuttingDown() || paimon::glreload::isCleaningLostContext()) {
        return false;
    }
    m_ownerThread = std::this_thread::get_id();
    m_glEpoch = paimon::glreload::contextEpoch();
#if defined(GEODE_IS_WINDOWS)
    if (!wglGetCurrentContext()) return false;
#elif defined(GEODE_IS_ANDROID)
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) return false;
#endif
    loadGLSyncFunctions();
#if defined(GEODE_IS_WINDOWS)
    if (!(GLEW_VERSION_2_1 || GLEW_ARB_pixel_buffer_object)
        || !(GLEW_VERSION_3_0 || GLEW_ARB_map_buffer_range)
        || !pglMapBufferRange || !pglUnmapBuffer
        || !glGenBuffers || !glBindBuffer || !glBufferData
        || !glBufferSubData || !glDeleteBuffers) {
        geode::log::info("PBOUploader: required GL buffer functions unavailable - using direct texture upload");
        return false;
    }
#elif defined(GEODE_IS_ANDROID)
// gles2 pbo uploads can silently no-op and produce black textures; use direct upload.
    if (!isGLES3Context() || !pglMapBufferRange || !pglUnmapBuffer) {
        return false;
    }
#elif defined(GEODE_IS_MACOS)
// uploadsinglepbo maps unconditionally, so reject legacy contexts here.
    if (!pglMapBufferRange || !pglUnmapBuffer) {
        geode::log::info("PBOUploader: glMapBufferRange unavailable on this macOS GL context - "
                         "using direct texture upload");
        return false;
    }
#endif

    // A lost/broken context must not trap startup in an infinite error loop.
    for (int attempt = 0; attempt < 16; ++attempt) {
        if (glGetError() == GL_NO_ERROR) return true;
    }
    geode::log::warn("PBOUploader: GL errors persist - using direct texture upload");
    return false;
}

int PBOUploader::slotCountFor(int totalBytes, int big, int mid) {
#if defined(GEODE_IS_MOBILE)
    (void)totalBytes;
    (void)big;
    (void)mid;
    return 2;
#else
    if (totalBytes > big) return 3;
    if (totalBytes > mid) return 5;
    return 6;
#endif
}

bool PBOUploader::allocPBOs(GLuint* pbos, int count, int size, char const* label) {
    glGenBuffers(count, pbos);
    for (int i = 0; i < count; ++i) {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbos[i]);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, size, nullptr, GL_STREAM_DRAW);
        if (glGetError() != GL_NO_ERROR) {
            geode::log::warn("PBOUploader: glBufferData failed for {} {}", label, i);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            glDeleteBuffers(count, pbos);
            return false;
        }
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    return true;
}

bool PBOUploader::init(int ySize, int cbSize, int crSize) {
    if (!beginInit()) return false;

    int totalBytes = ySize + cbSize + crSize;
    m_activeSlots = slotCountFor(totalBytes, 12 * 1024 * 1024, 4 * 1024 * 1024);

    m_rgbaMode = false;
    m_ySize  = ySize;
    m_cbSize = cbSize;
    m_crSize = crSize;

    GLuint pboY[kPBOCount], pboCb[kPBOCount], pboCr[kPBOCount];
    if (!allocPBOs(pboY,  m_activeSlots, ySize, "PBO"))  { shutdown(); return false; }
    for (int i = 0; i < m_activeSlots; ++i) {
        m_slots[i].pboY    = pboY[i];
        m_slots[i].pboCb   = 0;
        m_slots[i].pboCr   = 0;
        m_slots[i].pboRGBA = 0;
        m_slots[i].fence   = nullptr;
    }
    m_initialized = true;

    if (!allocPBOs(pboCb, m_activeSlots, cbSize, "PBO")) { shutdown(); return false; }
    for (int i = 0; i < m_activeSlots; ++i) m_slots[i].pboCb = pboCb[i];
    if (!allocPBOs(pboCr, m_activeSlots, crSize, "PBO")) { shutdown(); return false; }
    for (int i = 0; i < m_activeSlots; ++i) m_slots[i].pboCr = pboCr[i];

    m_uploadIdx = 0;

    geode::log::info("PBOUploader: initialized YUV mode (Y={} Cb={} Cr={} bytes, {} slots with fences)",
                     ySize, cbSize, crSize, m_activeSlots);
    return true;
}

bool PBOUploader::init(int rgbaSize) {
    if (!beginInit()) return false;

    m_rgbaMode = true;
    m_rgbaSize = rgbaSize;

    m_activeSlots = slotCountFor(rgbaSize, 20 * 1024 * 1024, 6 * 1024 * 1024);

    GLuint pboRGBA[kPBOCount];
    // on failure allocPBOs frees the generated names (m_initialized not set yet).
    if (!allocPBOs(pboRGBA, m_activeSlots, rgbaSize, "RGBA PBO")) return false;

    for (int i = 0; i < m_activeSlots; ++i) {
        m_slots[i].pboY    = 0;
        m_slots[i].pboCb   = 0;
        m_slots[i].pboCr   = 0;
        m_slots[i].pboRGBA = pboRGBA[i];
        m_slots[i].fence   = nullptr;
    }

    m_uploadIdx   = 0;
    m_initialized = true;

    geode::log::info("PBOUploader: initialized RGBA mode ({} bytes, {} slots with fences)",
                     rgbaSize, m_activeSlots);
    return true;
}

void PBOUploader::shutdown() {
    if (!m_initialized) return;

// gl deletion requires the owner thread and a live context from the same GL epoch.
    if (!canCallGL()) {
        for (int i = 0; i < kPBOCount; ++i) {
            m_slots[i] = {};
        }
        m_mappedSlotIdx = -1;
        m_activeSlots = kPBOCount;
        m_glEpoch = 0;
        m_initialized = false;
        return;
    }

    if (m_mappedSlotIdx >= 0) {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, m_slots[m_mappedSlotIdx].pboRGBA);
        glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        m_mappedSlotIdx = -1;
    }

    deleteAllFences();

    if (m_rgbaMode) {
        GLuint pbos[kPBOCount];
        for (int i = 0; i < m_activeSlots; ++i) pbos[i] = m_slots[i].pboRGBA;
        glDeleteBuffers(m_activeSlots, pbos);
    } else {
        GLuint pY[kPBOCount], pCb[kPBOCount], pCr[kPBOCount];
        for (int i = 0; i < m_activeSlots; ++i) {
            pY[i]  = m_slots[i].pboY;
            pCb[i] = m_slots[i].pboCb;
            pCr[i] = m_slots[i].pboCr;
        }
        glDeleteBuffers(m_activeSlots, pY);
        glDeleteBuffers(m_activeSlots, pCb);
        glDeleteBuffers(m_activeSlots, pCr);
    }

    for (int i = 0; i < kPBOCount; ++i) {
        m_slots[i] = {};
    }

    m_activeSlots = kPBOCount;
    m_initialized = false;
}

static void uploadSinglePBO(GLuint pbo, int pboSize, GLuint texId,
                             GLenum format, const uint8_t* data,
                             int stride, int width, int height) {
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
    void* mapped = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, pboSize,
                                     GL_MAP_WRITE_BIT |
                                     GL_MAP_INVALIDATE_BUFFER_BIT |
                                     GL_MAP_UNSYNCHRONIZED_BIT);
    if (mapped && data) {
        int rowBytes = (format == GL_RGBA) ? width * 4 : width;
        paimon::copyStridedRows(static_cast<uint8_t*>(mapped),
            static_cast<size_t>(rowBytes), data, static_cast<size_t>(stride),
            static_cast<size_t>(rowBytes), height);
        glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
    } else {
        // map failed: unmapped path must not fall through to TexSubImage with
        // the pbo still bound (would sample stale gpu memory). unbind first.
        if (mapped) glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        if (data) {
            int rowBytes = (format == GL_RGBA) ? width * 4 : width;
            if (format != GL_RGBA) glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
#ifdef GL_UNPACK_ROW_LENGTH
            glPixelStorei(GL_UNPACK_ROW_LENGTH, stride == rowBytes ? 0 : stride / ((format == GL_RGBA) ? 4 : 1));
            glBindTexture(GL_TEXTURE_2D, texId);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                            format, GL_UNSIGNED_BYTE, data);
            glBindTexture(GL_TEXTURE_2D, 0);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#else
            const uint8_t* uploadPtr = data;
            std::vector<uint8_t> packed;
            if (stride != rowBytes) {
                packed.resize(static_cast<size_t>(rowBytes) * static_cast<size_t>(height));
                paimon::copyStridedRows(packed.data(), static_cast<size_t>(rowBytes),
                    data, static_cast<size_t>(stride), static_cast<size_t>(rowBytes), height);
                uploadPtr = packed.data();
            }
            glBindTexture(GL_TEXTURE_2D, texId);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                            format, GL_UNSIGNED_BYTE, uploadPtr);
            glBindTexture(GL_TEXTURE_2D, 0);
#endif
            if (format != GL_RGBA) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        }
        return;
    }

    if (format != GL_RGBA) glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, texId);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                    format, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (format != GL_RGBA) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
}

bool PBOUploader::upload(GLuint texY, GLuint texCb, GLuint texCr,
                          const uint8_t* planeY,  int strideY,
                          const uint8_t* planeCb, int strideCb,
                          const uint8_t* planeCr, int strideCr,
                          int width, int height) {
    if (!m_initialized) return false;
    if (claimReadySlot() < 0) return false;

    int uvH = (height + 1) / 2;
    int uvW = (width + 1) / 2;

    uploadSinglePBO(m_slots[m_uploadIdx].pboY, m_ySize, texY,
                    GL_LUMINANCE, planeY, strideY, width, height);
    uploadSinglePBO(m_slots[m_uploadIdx].pboCb, m_cbSize, texCb,
                    GL_LUMINANCE, planeCb, strideCb, uvW, uvH);
    uploadSinglePBO(m_slots[m_uploadIdx].pboCr, m_crSize, texCr,
                    GL_LUMINANCE, planeCr, strideCr, uvW, uvH);

#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID) || defined(GEODE_IS_MACOS)
    if (glFenceSync)
#endif
        m_slots[m_uploadIdx].fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);

    m_uploadIdx = (m_uploadIdx + 1) % m_activeSlots;
    return true;
}

bool PBOUploader::uploadRGBA(GLuint texId, const uint8_t* rgbaData, int width, int height) {
    if (!m_initialized || !m_rgbaMode) return false;
    if (claimReadySlot() < 0) return false;

    uploadSinglePBO(m_slots[m_uploadIdx].pboRGBA, m_rgbaSize, texId,
                    GL_RGBA, rgbaData, width * 4, width, height);

#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID) || defined(GEODE_IS_MACOS)
    if (glFenceSync)
#endif
        m_slots[m_uploadIdx].fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);

    m_uploadIdx = (m_uploadIdx + 1) % m_activeSlots;
    return true;
}

PBOUploader::~PBOUploader() {
    shutdown();
}

uint8_t* PBOUploader::tryBeginRGBAUpload(int width, int height) {
    if (!m_initialized || !m_rgbaMode) return nullptr;
    if (m_mappedSlotIdx >= 0) {
        geode::log::warn("PBOUploader: tryBeginRGBAUpload called while another upload in progress");
        return nullptr;
    }

// keep size math 64-bit to prevent allocation overflow.
    int64_t needed64 = static_cast<int64_t>(width) * static_cast<int64_t>(height) * 4;
    if (needed64 <= 0 || needed64 > static_cast<int64_t>(m_rgbaSize)) return nullptr;

    int chosen = claimReadySlot();
    if (chosen < 0) return nullptr;

    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, m_slots[chosen].pboRGBA);
    void* mapped = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, m_rgbaSize,
                                     GL_MAP_WRITE_BIT |
                                     GL_MAP_INVALIDATE_BUFFER_BIT |
                                     GL_MAP_UNSYNCHRONIZED_BIT);
    if (!mapped) {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        return nullptr;
    }

    m_mappedSlotIdx = chosen;
    return static_cast<uint8_t*>(mapped);
}

void PBOUploader::endRGBAUpload(GLuint texId, int width, int height) {
    if (m_mappedSlotIdx < 0) return;
    int idx = m_mappedSlotIdx;
    m_mappedSlotIdx = -1;

    glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
    glBindTexture(GL_TEXTURE_2D, texId);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                    GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);

#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID) || defined(GEODE_IS_MACOS)
    if (glFenceSync)
#endif
        m_slots[idx].fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);

    m_uploadIdx = (idx + 1) % m_activeSlots;
}

}
