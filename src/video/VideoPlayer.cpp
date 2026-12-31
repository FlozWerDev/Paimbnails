#include "VideoDecoder.hpp"
#include "VideoPlayer.hpp"
#include "../utils/GLSLLoader.hpp"
#include <Geode/loader/Log.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/cocos/misc_nodes/CCRenderTexture.h>
#include "../utils/MainThreadDelay.hpp"
#include "../core/GLContextReload.hpp"
#include "../core/RuntimeLifecycle.hpp"
#if defined(GEODE_IS_ANDROID)
#include <EGL/egl.h>
#endif
#include <cfloat>   // dbl_max
#include <cmath>
#include <algorithm>
#include <thread>

#if defined(GEODE_IS_WINDOWS)
#include <gl/gl.h>
#elif defined(GEODE_IS_ANDROID)
#include <GLES2/gl2.h>
#elif defined(GEODE_IS_IOS)
#include <OpenGLES/ES2/gl.h>
#elif defined(GEODE_IS_MACOS)
#include <OpenGL/gl.h>
#endif

#include <libyuv/convert_argb.h>

#include <Geode/cocos/CCDirector.h>
#include <Geode/cocos/shaders/ccGLStateCache.h>

namespace paimon::video {

namespace {

// backwards pts jump past this means the decoder rewound for a loop.
constexpr double kLoopWrapGuard = 0.5;

static std::thread::id s_mainThreadId;
static std::once_flag s_mainThreadIdInit;
static std::atomic<bool> s_mainThreadIdBound{false};

static bool isOnMainThread() {
    return s_mainThreadIdBound.load(std::memory_order_acquire)
        && std::this_thread::get_id() == s_mainThreadId;
}

static void resyncCocosTexture0() {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    cocos2d::ccGLBindTexture2D(0);
}

}

void VideoPlayer::bindMainThreadId() {
    s_mainThreadId = std::this_thread::get_id();
    s_mainThreadIdBound.store(true, std::memory_order_release);
}

std::unique_ptr<VideoPlayer> VideoPlayer::create(const std::string& videoPath) {
    return create(videoPath, {});
}

std::unique_ptr<VideoPlayer> VideoPlayer::create(const std::string& videoPath, const VideoPlayerCreateOptions& options) {
    auto ret = std::unique_ptr<VideoPlayer>(new (std::nothrow) VideoPlayer());
    if (ret && ret->init(videoPath, options)) {
        return ret;
    }
    return nullptr;
}

VideoPlayer::~VideoPlayer() {
    if (m_gpuInitGate) {
        m_gpuInitGate->fetch_add(1, std::memory_order_release);
    }
    stopAudio(true);

    if (m_decoder) {
        m_decoder->stopDecoding();
        m_decoder.reset();
    }

    if (!isOnMainThread()) {
        geode::log::warn("[VideoPlayer] Destructor called off main thread - deferring GL cleanup");
        uint64_t const dtorEpoch = paimon::glreload::contextEpoch();
        geode::Loader::get()->queueInMainThread([
            tex = m_texture, texY = m_texY, texCb = m_texCb, texCr = m_texCr,
            spr = m_resolveSprite, rt = m_resolveRT, fbo = m_readbackFBO, dtorEpoch
        ]() {
            bool const glSafe = !paimon::isRuntimeShuttingDown()
                && !paimon::glreload::isCleaningLostContext()
                && dtorEpoch == paimon::glreload::contextEpoch();
            if (tex) tex->release();
            if (texY) texY->release();
            if (texCb) texCb->release();
            if (texCr) texCr->release();
            if (spr) spr->release();
            if (rt) rt->release();
            if (fbo && glSafe) glDeleteFramebuffers(1, &fbo);
        });
        m_texture = nullptr;
        m_texY = nullptr;
        m_texCb = nullptr;
        m_texCr = nullptr;
        m_resolveSprite = nullptr;
        m_resolveRT = nullptr;
        m_readbackFBO = 0;
        m_resolvedRGBA = nullptr;
        delete[] m_rgbaBuffer;
        m_rgbaBuffer = nullptr;
        // pbo shutdown stays on the gl thread; context teardown reclaims them.
        return;
    }
    
    auto* director = cocos2d::CCDirector::get();

    delete[] m_rgbaBuffer;
    m_rgbaBuffer = nullptr;
    
    try {
        m_pboUploader.shutdown();
        m_pboUploaderYUV.shutdown();
    } catch (...) {}
    
    if (m_texture) {
        if (director && director->getOpenGLView()) {
            m_texture->release();
        }
        m_texture = nullptr;
    }

    bool canDeleteFbo = director && director->getOpenGLView()
        && !paimon::isRuntimeShuttingDown() && !paimon::glreload::isCleaningLostContext();
#if defined(GEODE_IS_ANDROID)
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) canDeleteFbo = false;
#endif
    if (director && director->getOpenGLView()) {
        if (m_texY)  { m_texY->release();  m_texY = nullptr; }
        if (m_texCb) { m_texCb->release(); m_texCb = nullptr; }
        if (m_texCr) { m_texCr->release(); m_texCr = nullptr; }
        if (m_resolveSprite) { m_resolveSprite->release(); m_resolveSprite = nullptr; }
        if (m_resolveRT) { m_resolveRT->release(); m_resolveRT = nullptr; }
        if (m_readbackFBO) {
            if (canDeleteFbo) glDeleteFramebuffers(1, &m_readbackFBO);
            m_readbackFBO = 0;
        }
    } else {
        m_texY = nullptr;
        m_texCb = nullptr;
        m_texCr = nullptr;
        m_resolveSprite = nullptr;
        m_resolveRT = nullptr;
        m_readbackFBO = 0;
    }
    m_resolvedRGBA = nullptr;
}

bool VideoPlayer::init(const std::string& videoPath, const VideoPlayerCreateOptions& options) {
    m_filePath = videoPath;
    m_createOptions = options;
    m_decoder = IVideoDecoder::create(videoPath);
    if (!m_decoder) {
        geode::log::warn("VideoPlayer: no decoder for {}", videoPath);
        return false;
    }

    int w = m_decoder->getWidth();
    int h = m_decoder->getHeight();

    m_texWidth = w;
    m_texHeight = h;

    if (!initAudio(options) && options.enableAudio) {
        geode::log::warn("[VideoPlayer] Audio init failed for {}", videoPath);
    }

    return true;
}

bool VideoPlayer::initAudio(const VideoPlayerCreateOptions& options) {
    ++(*m_audioFadeGeneration);
    m_audioInitFailed = false;
    m_audio.reset();

    if (!options.enableAudio || m_filePath.empty()) {
        return true;
    }

    m_audio = VideoAudioTrack::create(m_filePath);
    if (!m_audio) {
        m_audioInitFailed = true;
        return false;
    }
    m_audio->setLoop(m_loop);
    m_audio->setVolume(m_volume);
    return true;
}

void VideoPlayer::playAudioFromCurrentTime(bool) {
    if (!m_audio) return;
    m_audio->play(m_playbackTime);
}

void VideoPlayer::pauseAudio() {
    if (m_audio) m_audio->pause();
}

void VideoPlayer::stopAudio(bool stopChannel) {
    if (!m_audio) return;
    ++(*m_audioFadeGeneration);
    if (stopChannel) {
        m_audio->stop();
    } else {
        m_audio->pause();
    }
}

void VideoPlayer::initTexture(int width, int height) {
    if (m_texture) return;

    GLint maxTex = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
    int const cap = std::min<int>(8192, std::max<int>(512, maxTex));
    if (width <= 0 || height <= 0 || width > cap || height > cap) return;

    size_t dataSize = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    auto* data = new (std::nothrow) uint8_t[dataSize]();
    if (!data) return;

    auto* tex = new (std::nothrow) cocos2d::CCTexture2D();
    if (tex && tex->initWithData(data,
            cocos2d::kCCTexture2DPixelFormat_RGBA8888,
            width, height,
            cocos2d::CCSize(static_cast<float>(width),
                            static_cast<float>(height)))) {
        m_texture = tex;
        // the player owns the texture; shared-video sprites may outlive it.
        glBindTexture(GL_TEXTURE_2D, m_texture->getName());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        resyncCocosTexture0();
    } else if (tex) {
        tex->release();
    }
    delete[] data;
}

void VideoPlayer::initYUVTextures(int width, int height) {
    if (m_texY) return;

    GLint maxTex = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
    int const cap = std::min<int>(8192, std::max<int>(512, maxTex));
    if (width <= 0 || height <= 0 || width > cap || height > cap) return;

    int uvW = (width + 1) / 2;
    int uvH = (height + 1) / 2;

    auto createLuminanceTex = [](int w, int h) -> cocos2d::CCTexture2D* {
        auto* tex = new (std::nothrow) cocos2d::CCTexture2D();
        if (!tex) return nullptr;
        auto* data = new (std::nothrow) uint8_t[static_cast<size_t>(w) * static_cast<size_t>(h)]();
        if (!data) { tex->release(); return nullptr; }
        // i8 keeps the plane in .r for the yuv shader.
        bool const ok = tex->initWithData(data, cocos2d::kCCTexture2DPixelFormat_I8, w, h,
                          cocos2d::CCSize(static_cast<float>(w), static_cast<float>(h)));
        delete[] data;
        if (!ok || tex->getName() == 0) {
            tex->release();
            return nullptr;
        }
        glBindTexture(GL_TEXTURE_2D, tex->getName());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        resyncCocosTexture0();
        return tex;
    };

    m_texY  = createLuminanceTex(width, height);
    m_texCb = createLuminanceTex(uvW, uvH);
    m_texCr = createLuminanceTex(uvW, uvH);

    if (!m_texY || !m_texCb || !m_texCr) {
        if (m_texY)  { m_texY->release();  m_texY = nullptr; }
        if (m_texCb) { m_texCb->release(); m_texCb = nullptr; }
        if (m_texCr) { m_texCr->release(); m_texCr = nullptr; }
        geode::log::warn("[VideoPlayer] Failed to create YUV textures, falling back to CPU path");
        return;
    }

    m_yuvShader = paimon::shaders::getYUVShader();
    if (!m_yuvShader) {
        m_texY->release();  m_texY = nullptr;
        m_texCb->release(); m_texCb = nullptr;
        m_texCr->release(); m_texCr = nullptr;
        geode::log::warn("[VideoPlayer] YUV shader not available, falling back to CPU path");
        return;
    }

    m_useGPUYuv = true;
    geode::log::info("[VideoPlayer] GPU YUV->RGB path active ({}x{})", width, height);
}

bool VideoPlayer::uploadFrameGPU(const IVideoDecoder::Frame& frame) {
    if (!m_texY || !m_texCb || !m_texCr) return false;

    int w = frame.width;
    int h = frame.height;
    int uvW = (w + 1) / 2;
    int uvH = (h + 1) / 2;

    if (m_pboUploaderYUV.isInitialized()) {
        if (m_pboUploaderYUV.upload(
                m_texY->getName(), m_texCb->getName(), m_texCr->getName(),
                frame.planeY, frame.strideY,
                frame.planeCb, frame.strideCb,
                frame.planeCr, frame.strideCr,
                w, h)) {
            m_hasVisibleFrame = true;
            return true;
        }
    }

    auto uploadPlane = [](GLuint texId, const uint8_t* data, int stride, int planeW, int planeH) {
        glBindTexture(GL_TEXTURE_2D, texId);
        if (stride == planeW) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, planeW, planeH,
                            GL_LUMINANCE, GL_UNSIGNED_BYTE, data);
        } else {
            thread_local std::vector<uint8_t> scratch;
            size_t needed = static_cast<size_t>(planeW) * planeH;
            scratch.resize(needed);
            paimon::copyStridedRows(scratch.data(), static_cast<size_t>(planeW), data,
                static_cast<size_t>(stride), static_cast<size_t>(planeW), planeH);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, planeW, planeH,
                            GL_LUMINANCE, GL_UNSIGNED_BYTE, scratch.data());
        }
        glBindTexture(GL_TEXTURE_2D, 0);
    };

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    uploadPlane(m_texY->getName(),  frame.planeY,  frame.strideY,  w, h);
    uploadPlane(m_texCb->getName(), frame.planeCb, frame.strideCb, uvW, uvH);
    uploadPlane(m_texCr->getName(), frame.planeCr, frame.strideCr, uvW, uvH);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    resyncCocosTexture0();

    m_hasVisibleFrame = true;
    return true;
}
// abgr bytes match gl_rgba memory order.
static inline void yuvToRgba(const uint8_t* planeY, int strideY,
                              const uint8_t* planeCb, int strideCb,
                              const uint8_t* planeCr, int strideCr,
                              uint8_t* rgba, int width, int height) {
    // width catches widescreen videos whose height is below 720.
    auto convert = (width >= 1280 || height >= 720) ? libyuv::H420ToABGR
                                                    : libyuv::I420ToABGR;
    convert(planeY, strideY, planeCb, strideCb, planeCr, strideCr,
            rgba, width * 4, width, height);
}

void VideoPlayer::prepareGPUPipeline() {
    if (!s_mainThreadIdBound.load(std::memory_order_acquire)) {
        std::call_once(s_mainThreadIdInit, []() {
            s_mainThreadId = std::this_thread::get_id();
            s_mainThreadIdBound.store(true, std::memory_order_release);
        });
    }
    if (!isOnMainThread()) return;
    if (m_texWidth <= 0 || m_texHeight <= 0) return;

    if (!m_pboInitAttempted) {
        m_pboInitAttempted = true;

        if (!m_createOptions.forceRGBA) {
            initYUVTextures(m_texWidth, m_texHeight);
        }

        if (m_useGPUYuv) {
            int ySize  = m_texWidth * m_texHeight;
            int uvW    = (m_texWidth  + 1) / 2;
            int uvH    = (m_texHeight + 1) / 2;
            int cbSize = uvW * uvH;
            int crSize = uvW * uvH;
            if (!m_pboUploaderYUV.init(ySize, cbSize, crSize)) {
                geode::log::info("[VideoPlayer] YUV PBO init failed, using direct YUV upload");
            }
        } else {
            if (!m_rgbaBuffer) {
                m_rgbaBuffer = new (std::nothrow) uint8_t[
                    static_cast<size_t>(m_texWidth) * m_texHeight * 4];
            }
            if (m_rgbaBuffer) {
                if (!m_pboUploader.init(m_texWidth * m_texHeight * 4)) {
                    geode::log::warn("VideoPlayer: PBO init failed, falling back to direct upload");
                }
            } else {
                // without staging data there is no cpu-upload fallback.
                geode::log::warn("[VideoPlayer] RGBA staging buffer alloc failed in pre-warm "
                                 "({}x{}), will retry on first frame", m_texWidth, m_texHeight);
            }
        }
    }

    if (!m_useGPUYuv && !m_texture) {
        initTexture(m_texWidth, m_texHeight);
    }

    if (m_useGPUYuv && m_texY && m_texCb && m_texCr) {
        ensureResolveTarget();
    }
}

bool VideoPlayer::uploadFrame(const IVideoDecoder::Frame& frame) {
    if (!m_pboInitAttempted) {
        prepareGPUPipeline();
    }

    if (m_useGPUYuv) {
        return uploadFrameGPU(frame);
    }

    if (!m_texture) {
        initTexture(m_texWidth, m_texHeight);
        if (!m_texture) return false;
    }

    if (!m_rgbaBuffer) {
        m_rgbaBuffer = new (std::nothrow) uint8_t[
            static_cast<size_t>(m_texWidth) * m_texHeight * 4];
        if (!m_rgbaBuffer) {
            geode::log::error("[VideoPlayer] RGBA staging buffer allocation failed ({}x{})",
                              m_texWidth, m_texHeight);
            return false;
        }
    }

    int w = frame.width;
    int h = frame.height;

    if (m_pboUploader.isInitialized()) {
        bool isFirstFrame = !m_hasVisibleFrame;

        if (!isFirstFrame) {
            if (uint8_t* mapped = m_pboUploader.tryBeginRGBAUpload(w, h)) {
                yuvToRgba(frame.planeY, frame.strideY,
                          frame.planeCb, frame.strideCb,
                          frame.planeCr, frame.strideCr,
                          mapped, w, h);
                m_pboUploader.endRGBAUpload(m_texture->getName(), w, h);
                m_hasVisibleFrame = true;
                return true;
            }
        }

        yuvToRgba(frame.planeY, frame.strideY,
                  frame.planeCb, frame.strideCb,
                  frame.planeCr, frame.strideCr,
                  m_rgbaBuffer, w, h);
        if (!m_pboUploader.uploadRGBA(m_texture->getName(), m_rgbaBuffer, w, h)) {
            return false;
        }
        m_hasVisibleFrame = true;
        return true;
    }

    yuvToRgba(frame.planeY, frame.strideY,
              frame.planeCb, frame.strideCb,
              frame.planeCr, frame.strideCr,
              m_rgbaBuffer, w, h);

    glBindTexture(GL_TEXTURE_2D, m_texture->getName());
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h,
                    GL_RGBA, GL_UNSIGNED_BYTE, m_rgbaBuffer);
    resyncCocosTexture0();

    m_hasVisibleFrame = true;
    return true;
}

bool VideoPlayer::retryUploadFromRgbaBuffer() {
    if (m_useGPUYuv || !m_texture || !m_rgbaBuffer) {
        m_pendingUpload = false;
        return false;
    }
    if (m_pboUploader.isInitialized()) {
        if (!m_pboUploader.uploadRGBA(m_texture->getName(), m_rgbaBuffer,
                                       m_texWidth, m_texHeight)) {
            return false;
        }
    } else {
        glBindTexture(GL_TEXTURE_2D, m_texture->getName());
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_texWidth, m_texHeight,
                        GL_RGBA, GL_UNSIGNED_BYTE, m_rgbaBuffer);
        resyncCocosTexture0();
    }
    m_hasVisibleFrame = true;
    return true;
}

void VideoPlayer::update(float dt) {
    if (!m_playing || !m_decoder) return;
    auto* director = cocos2d::CCDirector::get();
    if (!director) return;

    auto currentFrame = director->getTotalFrames();
    if (currentFrame == m_lastUpdateFrame) return;
    m_lastUpdateFrame = currentFrame;

    // anchor the clock to the first pts so warm-up does not skip a frame burst.
    if (!m_hasVisibleFrame) {
        if (!m_decoderStalled && !m_pendingUpload) {
            m_timeSincePlay += static_cast<double>(dt);
            if (m_timeSincePlay > 5.0) {
                m_decoderStalled = true;
                geode::log::warn("[VideoPlayer] Decoder stall detected - no frame produced in 5s, "
                                 "stopping playback: {}", m_filePath);
                m_playing = false;
                if (m_decoder) m_decoder->stopDecoding();
                if (m_onFinished) m_onFinished();
                return;
            }
        }

        if (m_pendingUpload) {
            if (retryUploadFromRgbaBuffer()) {
                m_pendingUpload = false;
                m_timeSinceLastUpload = 0.0;
                ++m_frameCounter;
            }
            return;
        }

        if (const IVideoDecoder::Frame* f = m_decoder->peekFrame()) {
            double firstPTS = f->pts;
            bool ok = uploadFrame(*f);
            m_decoder->releaseFrame();
            if (ok) {
                m_playbackTime = firstPTS;
                m_timeSinceLastUpload = 0.0;
                ++m_frameCounter;
            } else {
                m_pendingUpload = true;
            }
        }
        return;
    }

    // cap clock advance after a hitch.
    double advance = std::min(static_cast<double>(dt), 0.1);
    m_timeSinceLastUpload += advance;

    // slave video to the audio clock; drift drops frames instead of audible re-seeks.
    double audioPos = m_audio ? m_audio->positionSeconds() : -1.0;
    if (audioPos >= 0.0 && m_audio->isPlaying()) {
        m_playbackTime = audioPos;
    } else {
        m_playbackTime += advance;
    }

    double minInterval = 1.0 / std::max(m_targetFPS, 1);

    if (m_decoderLoops) {
        double headPTS = m_decoder->peekNextPTS();
        if (headPTS < DBL_MAX && headPTS + kLoopWrapGuard < m_playbackTime) {
            m_playbackTime = headPTS;
            m_timeSinceLastUpload = minInterval;
            playAudioFromCurrentTime(true);
        }
    }

    if (m_pendingUpload) {
        if (retryUploadFromRgbaBuffer()) {
            m_pendingUpload = false;
            ++m_frameCounter;
            m_timeSinceLastUpload = 0.0;
        }
    }

    bool timeToProcess = m_timeSinceLastUpload >= minInterval;

    if (!m_pendingUpload) {
        // keep the newest due frame until it can be displayed. Discarding it
        // between upload ticks starves playback when the decoder runs behind.
        while (true) {
            double headPTS = m_decoder->peekNextPTS();
            if (headPTS > m_playbackTime) break;

            double nextPTS = m_decoder->peekSecondPTS();
            // a backwards timestamp belongs to the next loop. Let that frame
            // become the head so the clock can wrap on the following update.
            if (nextPTS < headPTS || nextPTS > m_playbackTime) break;
            if (!m_decoder->skipFrame()) break;
        }

        if (timeToProcess) {
            if (const auto* frame = m_decoder->peekFrame();
                frame && frame->pts <= m_playbackTime) {
                bool const uploaded = uploadFrame(*frame);
                m_decoder->releaseFrame();
                if (uploaded) {
                    ++m_frameCounter;
                    m_timeSinceLastUpload = 0.0;
                } else {
                    m_pendingUpload = true;
                }
            }
        }
    }

    if (m_decoder->isFinished() && m_decoder->peekNextPTS() >= DBL_MAX) {
        geode::log::info("[VideoPlayer] end of stream reached, loop={}", m_loop);
        if (m_loop) {
            if (m_loopFrameAtLastRestart == m_frameCounter) {
                m_decoderStalled = true;
                m_playing = false;
                stopAudio(true);
                if (m_onFinished) m_onFinished();
                return;
            }
            m_loopFrameAtLastRestart = m_frameCounter;
            m_decoder->seekTo(0.0);
            m_decoder->startDecoding();
            m_playbackTime = 0.0;
            m_pendingUpload = false;
            m_timeSinceLastUpload = 0.0;
            playAudioFromCurrentTime(true);
        } else {
            m_playing = false;
            stopAudio(true);
            if (m_onFinished) m_onFinished();
        }
    }
}

void VideoPlayer::play() {
    if (m_playing) return;
    if (!m_decoder) return;
    m_playing = true;
    m_timeSincePlay = 0.0;
    m_decoderStalled = false;
    m_loopFrameAtLastRestart = ~0ull;
    m_decoder->startDecoding();
    
    if (!m_pboInitAttempted && m_texWidth > 0 && m_texHeight > 0) {
        auto gate = m_gpuInitGate;
        uint64_t const gen = gate->load(std::memory_order_acquire);
        geode::Loader::get()->queueInMainThread([this, gate, gen]() {
            if (paimon::isRuntimeShuttingDown()) return;
            if (gen != gate->load(std::memory_order_acquire)) return;
            if (m_playing && !m_pboInitAttempted) {
                prepareGPUPipeline();
            }
        });
    }
    
    playAudioFromCurrentTime(true);
}

void VideoPlayer::pause() {
    m_playing = false;
    m_pendingUpload = false;
    if (m_decoder) m_decoder->stopDecoding();
    pauseAudio();
}

void VideoPlayer::resume() {
    if (!m_decoder) return;
    if (m_decoder->isFinished() || m_decoder->peekNextPTS() >= DBL_MAX) {
        m_decoder->seekTo(0.0);
        m_playbackTime = 0.0;
        m_hasVisibleFrame = false;
        m_loopFrameAtLastRestart = ~0ull;
        if (m_pboUploader.isInitialized()) {
            m_pboUploader.clearFences();
        }
        if (m_pboUploaderYUV.isInitialized()) {
            m_pboUploaderYUV.clearFences();
        }
    } else {
        double nextPTS = m_decoder->peekNextPTS();
        if (nextPTS < DBL_MAX) {
            m_playbackTime = nextPTS;
        } else {
            m_playbackTime = 0.0;
        }
    }
    
    m_pendingUpload = false;
    m_timeSinceLastUpload = 0.0;

    if (!m_playing) {
        m_playing = true;
        m_decoder->startDecoding();
    }
    playAudioFromCurrentTime(true);
}

void VideoPlayer::stop() {
    m_playing = false;
    m_pendingUpload = false;
    m_timeSinceLastUpload = 0.0;
    if (m_decoder) {
        m_decoder->stopDecoding();
        m_decoder->seekTo(0.0);
    }
    m_playbackTime = 0.0;
    stopAudio(true);
}

void VideoPlayer::forceStop() {
    if (m_gpuInitGate) {
        m_gpuInitGate->fetch_add(1, std::memory_order_release);
    }
    m_playing = false;
    m_pendingUpload = false;
    m_timeSinceLastUpload = 0.0;
    if (m_decoder) {
        m_decoder->stopDecoding();
    }
    m_playbackTime = 0.0;
    stopAudio(true);
}

void VideoPlayer::setLoop(bool loop) {
    m_loop = loop;
    m_decoderLoops = m_decoder && m_decoder->setLooping(loop);
    if (m_audio) m_audio->setLoop(loop);
}
void VideoPlayer::setVolume(float volume) {
    m_volume = std::clamp(volume, 0.0f, 1.0f);
    if (m_audio) m_audio->setVolume(m_volume);
}
void VideoPlayer::setTargetFPS(int fps) { m_targetFPS = fps; }

bool VideoPlayer::isPlaying() const { return m_playing; }
bool VideoPlayer::hasVisibleFrame() const { return m_hasVisibleFrame; }
uint64_t VideoPlayer::getFrameCounter() const { return m_frameCounter; }

cocos2d::CCTexture2D* VideoPlayer::getCurrentFrameTexture() const {
    if (!m_hasVisibleFrame) return nullptr;
    if (m_useGPUYuv) return m_texY;  // caller must apply the yuv shader
    return m_texture;
}

cocos2d::CCTexture2D* VideoPlayer::getResolvedRGBATexture() {
    if (!m_hasVisibleFrame) return nullptr;

    if (!m_useGPUYuv) return m_texture;

    if (m_resolvedRGBA && m_resolvedAtFrame == m_frameCounter) {
        return m_resolvedRGBA;
    }

    if (resolveYUVToRGBA()) {
        m_resolvedAtFrame = m_frameCounter;
        return m_resolvedRGBA;
    }

    return m_texY;
}

bool VideoPlayer::ensureResolveTarget() {
    if (m_resolveRT) return true;
    m_blitShader = paimon::shaders::getYUVBlitShader();
    if (!m_blitShader || !m_texY) return false;

    auto const texSz = m_texY->getContentSize();
    if (texSz.width <= 0.f || texSz.height <= 0.f) return false;

    float const sf = std::max(1.f, cocos2d::CCDirector::sharedDirector()->getContentScaleFactor());
    GLint glMaxTex = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &glMaxTex);
#if defined(GEODE_IS_MOBILE)
    int const maxAllowedPx = std::max(256, std::min<int>(glMaxTex, 2048));
#else
    int const maxAllowedPx = std::max(256, std::min<int>(glMaxTex, 4096));
#endif
    int pxW = std::max(1, m_texWidth);
    int pxH = std::max(1, m_texHeight);
    int const maxDim = std::max(pxW, pxH);
    if (maxDim > maxAllowedPx) {
        float const down = static_cast<float>(maxAllowedPx) / static_cast<float>(maxDim);
        pxW = std::max(1, static_cast<int>(std::round(pxW * down)));
        pxH = std::max(1, static_cast<int>(std::round(pxH * down)));
    }
    int const ptW = std::max(1, static_cast<int>(std::round(static_cast<float>(pxW) / sf)));
    int const ptH = std::max(1, static_cast<int>(std::round(static_cast<float>(pxH) / sf)));

    m_resolveRT = cocos2d::CCRenderTexture::create(ptW, ptH);
    if (!m_resolveRT || !m_resolveRT->getSprite() || !m_resolveRT->getSprite()->getTexture()) {
        if (m_resolveRT) {
            m_resolveRT->release();
            m_resolveRT = nullptr;
        }
        return false;
    }
    m_resolveRT->retain();

    cocos2d::ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    m_resolveRT->getSprite()->getTexture()->setTexParameters(&params);

    m_resolveSprite = cocos2d::CCSprite::createWithTexture(m_texY);
    if (!m_resolveSprite) {
        m_resolveRT->release();
        m_resolveRT = nullptr;
        return false;
    }
    m_resolveSprite->retain();

    float sx = static_cast<float>(ptW) / texSz.width;
    float sy = static_cast<float>(ptH) / texSz.height;
    m_resolveSprite->setScale(std::max(sx, sy));
    m_resolveSprite->setAnchorPoint({0.5f, 0.5f});
    m_resolveSprite->setPosition({static_cast<float>(ptW) * 0.5f, static_cast<float>(ptH) * 0.5f});
    m_resolveSprite->setFlipY(true);
    m_resolveSprite->setShaderProgram(m_blitShader);

    m_locCb = m_blitShader->getUniformLocationForName("u_textureCb");
    m_locCr = m_blitShader->getUniformLocationForName("u_textureCr");
    m_locY  = m_blitShader->getUniformLocationForName("u_textureY");
    m_locCS = m_blitShader->getUniformLocationForName("u_colorSpace");

    m_colorSpace = (m_texWidth >= 1280 || m_texHeight >= 720) ? 1.0f : 0.0f;

    // sampler units stay fixed; avoid setting them every frame.
    m_blitShader->use();
    if (m_locY  != -1) m_blitShader->setUniformLocationWith1i(m_locY,  0);
    if (m_locCb != -1) m_blitShader->setUniformLocationWith1i(m_locCb, 1);
    if (m_locCr != -1) m_blitShader->setUniformLocationWith1i(m_locCr, 2);
    if (m_locCS != -1) m_blitShader->setUniformLocationWith1f(m_locCS, m_colorSpace);
    return true;
}

bool VideoPlayer::resolveYUVToRGBA() {
    if (!m_texY || !m_texCb || !m_texCr) return false;
    if (!ensureResolveTarget()) return false;

    m_blitShader->use();
    m_blitShader->setUniformsForBuiltins();
    if (m_locCS != -1) m_blitShader->setUniformLocationWith1f(m_locCS, m_colorSpace);

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_texCb->getName());

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, m_texCr->getName());

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_texY->getName());

    m_resolveRT->begin();
    m_resolveSprite->visit();
    m_resolveRT->end();

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    resyncCocosTexture0();

    auto* rtSpr = m_resolveRT->getSprite();
    m_resolvedRGBA = rtSpr ? rtSpr->getTexture() : nullptr;
    return m_resolvedRGBA != nullptr;
}

cocos2d::CCGLProgram* VideoPlayer::getYUVShaderProgram() const {
    return m_useGPUYuv ? m_yuvShader : nullptr;
}

void VideoPlayer::releaseGPUResolveCache() {
    if (!m_useGPUYuv) return;

    // gl releases stay on the main thread.
    if (!isOnMainThread()) {
        geode::log::warn("[VideoPlayer] releaseGPUResolveCache called off main thread - skipping");
        return;
    }

    if (m_resolveSprite) {
        m_resolveSprite->release();
        m_resolveSprite = nullptr;
    }
    if (m_resolveRT) {
        m_resolveRT->release();
        m_resolveRT = nullptr;
    }
    if (m_readbackFBO) {
        bool canDeleteFbo = !paimon::isRuntimeShuttingDown() && !paimon::glreload::isCleaningLostContext();
#if defined(GEODE_IS_ANDROID)
        if (eglGetCurrentContext() == EGL_NO_CONTEXT) canDeleteFbo = false;
#endif
        if (canDeleteFbo) glDeleteFramebuffers(1, &m_readbackFBO);
        m_readbackFBO = 0;
    }
    m_resolvedRGBA = nullptr;
    m_resolvedAtFrame = 0;
    m_locCb = -1;
    m_locCr = -1;
    m_locY  = -1;
    m_locCS = -1;
}

void VideoPlayer::invalidateGLResources() {
    // gamemanager::reloadall recreates the gl context: drop every gl name now,
    // while the old context is still alive, so no upload or draw touches dead
    // names afterwards. cpu-side frame state (rgba staging buffer, visible flag,
    // playback clock, decoder) is preserved; textures, the resolve target and
    // pbos are rebuilt lazily by prepareGPUPipeline on the next update.
    if (!isOnMainThread()) {
        geode::log::warn("[VideoPlayer] invalidateGLResources called off main thread - skipping");
        return;
    }

    ++m_glGeneration;

    try { m_pboUploader.shutdown(); } catch (...) {}
    try { m_pboUploaderYUV.shutdown(); } catch (...) {}
    m_pboInitAttempted = false;

    if (m_texture) { m_texture->release(); m_texture = nullptr; }
    if (m_texY)  { m_texY->release();  m_texY = nullptr; }
    if (m_texCb) { m_texCb->release(); m_texCb = nullptr; }
    if (m_texCr) { m_texCr->release(); m_texCr = nullptr; }
    if (m_resolveSprite) { m_resolveSprite->release(); m_resolveSprite = nullptr; }
    if (m_resolveRT) { m_resolveRT->release(); m_resolveRT = nullptr; }
    if (m_readbackFBO) {
        bool canDeleteFbo = !paimon::isRuntimeShuttingDown() && !paimon::glreload::isCleaningLostContext();
#if defined(GEODE_IS_ANDROID)
        if (eglGetCurrentContext() == EGL_NO_CONTEXT) canDeleteFbo = false;
#endif
        if (canDeleteFbo) glDeleteFramebuffers(1, &m_readbackFBO);
        m_readbackFBO = 0;
    }
    m_resolvedRGBA = nullptr;
    m_resolvedAtFrame = 0;
    m_useGPUYuv = false;
    m_yuvShader = nullptr;
    m_blitShader = nullptr;
    m_locCb = m_locCr = m_locY = m_locCS = -1;
    // a pending cpu-side retry references a dead texture; the next update
    // re-uploads a fresh decoder frame instead.
    m_pendingUpload = false;
}

uint64_t VideoPlayer::getGLGeneration() const { return m_glGeneration; }

cocos2d::CCTexture2D* VideoPlayer::getTextureCb() const {
    return m_useGPUYuv ? m_texCb : nullptr;
}

cocos2d::CCTexture2D* VideoPlayer::getTextureCr() const {
    return m_useGPUYuv ? m_texCr : nullptr;
}

bool VideoPlayer::isUsingGPUYuv() const {
    return m_useGPUYuv;
}

bool VideoPlayer::copyCurrentFramePixels(std::vector<uint8_t>& outPixels, int& outW, int& outH) const {
    if (!m_hasVisibleFrame) return false;
    if (m_useGPUYuv) {
        if (m_resolvedRGBA && m_resolvedAtFrame == m_frameCounter) {
            outW = m_texWidth;
            outH = m_texHeight;
            size_t sz = static_cast<size_t>(outW) * outH * 4;
            outPixels.resize(sz);

            GLint oldFBO = 0;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &oldFBO);
            if (m_readbackFBO == 0) {
                glGenFramebuffers(1, &m_readbackFBO);
            }
            glBindFramebuffer(GL_FRAMEBUFFER, m_readbackFBO);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                   m_resolvedRGBA->getName(), 0);
            glReadPixels(0, 0, outW, outH, GL_RGBA, GL_UNSIGNED_BYTE, outPixels.data());
            glBindFramebuffer(GL_FRAMEBUFFER, oldFBO);
            return true;
        }
        return false;
    }
    if (!m_rgbaBuffer) return false;
    outW = m_texWidth;
    outH = m_texHeight;
    size_t sz = static_cast<size_t>(outW) * outH * 4;
    outPixels.assign(m_rgbaBuffer, m_rgbaBuffer + sz);
    return true;
}

int VideoPlayer::getWidth()  const { return m_decoder ? m_decoder->getWidth() : 0; }
int VideoPlayer::getHeight() const { return m_decoder ? m_decoder->getHeight() : 0; }
double VideoPlayer::getDuration() const { return m_decoder ? m_decoder->getDuration() : 0.0; }

size_t VideoPlayer::getEstimatedRAMBytes() const {
    if (!m_decoder) return 0;
    int w = m_decoder->getWidth();
    int h = m_decoder->getHeight();
    if (m_useGPUYuv) {
        size_t yTex  = static_cast<size_t>(w) * h;
        size_t uvTex = static_cast<size_t>((w + 1) / 2) * ((h + 1) / 2) * 2;
        size_t pbo   = (yTex + uvTex) * 3;
        return yTex + uvTex + pbo;
    }
    size_t rgbaTex = static_cast<size_t>(w) * h * 4;
    size_t rgbaBuf = rgbaTex;
    size_t pbo = rgbaTex * 3;
    return rgbaTex + rgbaBuf + pbo;
}

std::string const& VideoPlayer::getFilePath() const { return m_filePath; }

void VideoPlayer::setOnFinished(std::function<void()> cb) {
    m_onFinished = std::move(cb);
}

void VideoPlayer::runAudioFade(float duration, std::function<float(float)> volumeAt,
                               std::function<void()> onFinish) {
    auto generation = ++(*m_audioFadeGeneration);
    int totalSteps = std::max(1, static_cast<int>(std::ceil(std::max(0.01f, duration) / 0.05f)));
    auto fadeGeneration = m_audioFadeGeneration;
    auto finish = std::make_shared<std::function<void()>>(std::move(onFinish));
    auto* track = m_audio.get();

    auto fadeStep = std::make_shared<std::function<void(int)>>();
    std::weak_ptr<std::function<void(int)>> weakFadeStep = fadeStep;
    *fadeStep = [generation, totalSteps, volumeAt = std::move(volumeAt), weakFadeStep, finish, track, fadeGeneration](int step) {
        if (generation != fadeGeneration->load(std::memory_order_acquire)) return;

        float t = static_cast<float>(step) / static_cast<float>(totalSteps);
        track->setVolume(std::clamp(volumeAt(t), 0.0f, 1.0f));
        if (step >= totalSteps) {
            if (*finish) {
                auto cb = std::move(*finish);
                cb();
            }
            return;
        }

        if (auto strong = weakFadeStep.lock()) {
            paimon::scheduleMainThreadDelay(0.05f, [strong, step]() {
                (*strong)(step + 1);
            });
        }
    };

    (*fadeStep)(0);
}

void VideoPlayer::fadeAudioIn(float duration) {
    if (!m_audio) return;

    float targetVolume = std::clamp(m_volume > 0.0f ? m_volume : 1.0f, 0.0f, 1.0f);

    // bump the generation before play() so a stale fade cannot touch the track.
    ++(*m_audioFadeGeneration);
    m_audio->setVolume(0.0f);
    m_audio->play(m_playbackTime);

    if (!m_audio->isPlaying()) return;

    runAudioFade(duration,
        [targetVolume](float t) { return targetVolume * t; }, nullptr);
}

void VideoPlayer::fadeAudioOut(float duration, std::function<void()> onComplete) {
    if (!m_audio || !m_audio->isPlaying()) {
        if (onComplete) onComplete();
        return;
    }

    if (duration <= 0.0f) {
        ++(*m_audioFadeGeneration);
        m_audio->stop();
        if (onComplete) onComplete();
        return;
    }

    float startVol = m_audio->getVolume();
    auto* track = m_audio.get();
    runAudioFade(duration,
        [startVol](float t) { return startVol * (1.0f - t); },
        [track, callback = std::move(onComplete)]() mutable {
            track->stop();
            if (callback) callback();
        });
}

bool VideoPlayer::hasAudio() const { return m_audio != nullptr; }
bool VideoPlayer::isAudioPlaying() const { return m_audio && m_audio->isPlaying(); }
bool VideoPlayer::didAudioInitFail() const { return m_createOptions.enableAudio && m_audioInitFailed; }

}
