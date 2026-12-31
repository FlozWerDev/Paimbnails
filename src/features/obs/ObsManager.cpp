#include "ObsManager.hpp"
#include "core/ObsCapabilities.hpp"
#include "core/ObsUtils.hpp"
#include "ui/ObsFloatingHud.hpp"
#ifdef GEODE_IS_ANDROID
#include "encode/ObsEncoderAndroid.hpp"
#include "ui/ObsAndroidFloatingButton.hpp"
#endif
#include "../../core/RuntimeLifecycle.hpp"
#include "../../utils/FilesystemPath.hpp"
#include "../../utils/PaimonNotification.hpp"
#include "../../utils/Localization.hpp"
#include "../../utils/ImageConverter.hpp"
#include "../../utils/ThreadTracker.hpp"

#include <Geode/loader/Loader.hpp>
#include <Geode/loader/Log.hpp>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>

using namespace geode::prelude;

namespace paimon::obs {

namespace {

std::string timestampFilename() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmLocal{};
#ifdef _WIN32
    localtime_s(&tmLocal, &tt);
#else
    localtime_r(&tt, &tmLocal);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tmLocal, "%Y-%m-%d_%H-%M-%S");
    auto const ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count() % 1000;
    oss << fmt::format("_{:03d}", ms);
    return oss.str();
}

std::string tr(char const* es, char const* en) {
    return Localization::get().getLanguage() == Localization::Language::SPANISH ? es : en;
}

#ifdef GEODE_IS_ANDROID
bool adaptAndroidSessionConfig(
    ObsConfig const& base,
    bool wantStream,
    int width,
    int height,
    ObsConfig& sessionCfg,
    int& sessionWidth,
    int& sessionHeight,
    int& sessionFps,
    std::string& error
) {
    sessionCfg = base;
    int desiredBitrate = wantStream ? base.stream.streamBitrateKbps : base.video.bitrateKbps;
    long long const requestedPixelRate = static_cast<long long>(width) * height * base.video.fps;
    int const requestedBudget = static_cast<int>(
        std::clamp<long long>(requestedPixelRate / 6000, 500, 60000));
    desiredBitrate = std::min(desiredBitrate, requestedBudget);
    bool allowHevc = !wantStream && base.video.encoder == EncoderBackend::AndroidMediaCodecHevc;
    AndroidVideoConfig chosen = ObsEncoderAndroid::probeVideoConfig(width, height, base.video.fps, desiredBitrate, allowHevc);
    if (!chosen.found) {
        error = tr("Este dispositivo no soporta un modo de video compatible",
                   "No compatible video mode on this device");
        return false;
    }
    long long const chosenPixelRate = static_cast<long long>(chosen.width) * chosen.height * chosen.fps;
    int const chosenBudget = static_cast<int>(
        std::clamp<long long>(chosenPixelRate / 6000, 500, 60000));
    chosen.bitrateKbps = std::min(chosen.bitrateKbps, chosenBudget);
    sessionWidth = chosen.width;
    sessionHeight = chosen.height;
    sessionFps = chosen.fps;
    sessionCfg.video.fps = chosen.fps;
    sessionCfg.video.bitrateKbps = chosen.bitrateKbps;
    if (wantStream) sessionCfg.stream.streamBitrateKbps = chosen.bitrateKbps;
    if (chosen.hevc) {
        sessionCfg.video.encoder = EncoderBackend::AndroidMediaCodecHevc;
    } else if (sessionCfg.video.encoder == EncoderBackend::AndroidMediaCodecHevc) {
        sessionCfg.video.encoder = EncoderBackend::AndroidMediaCodecH264;
    }
    return true;
}
#endif

} // namespace

ObsManager& ObsManager::get() {
    // Heap-leaked intentionally so shutdown happens deterministically in RuntimeLifecycle.
    static auto* instance = new ObsManager();
    return *instance;
}

void ObsManager::init() {
    if (m_initialized) return;
    m_initialized = true;
    m_config.load();
    m_config.ensureDefaults();

    m_smartClips.setNotifyCallback([this](ObsClipMetadata const& meta) {
        if (m_config.showReplayToasts) {
            PaimonNotify::show(
                fmt::format("Clip: {} ({}% - {})", meta.levelName, meta.percent, meta.triggerReason),
                NotificationIcon::Success
            );
        }
        ObsFloatingHud::notifyClipSaved(meta);
    });
    m_smartClips.setThumbnailCallback([this](std::filesystem::path const& destPng) {
        captureCurrentFrameThumbnail(destPng);
    });

    if (m_config.clips.replayEnabled && platformCaps().supportsReplayBuffer) {
        startReplayBuffer();
    }
}

void ObsManager::shutdown() {
    m_outputExclusion.reset();
    m_wantRec.store(false, std::memory_order_release);
    m_wantStream.store(false, std::memory_order_release);
    m_wantReplay.store(false, std::memory_order_release);
    m_studioOpen.store(false, std::memory_order_release);

    m_smartClips.endRecordingChapters();
    m_streamSession.shutdown();
    m_primarySession.shutdown();
    m_webcam.shutdown();
    m_audio.shutdown();
    m_pipeline.releaseGL(false);
    ObsFloatingHud::shutdown();
#ifdef GEODE_IS_ANDROID
    ObsAndroidFloatingButton::shutdown();
#endif
}

void ObsManager::saveConfig() {
    m_config.ensureDefaults();
    m_config.save();
    m_pipeline.configure(m_config);
    m_audio.updateConfig(m_config.audio);
    syncWebcamState();
}

std::pair<int, int> ObsManager::resolveEffectiveVideoSize() const {
    int w = m_config.video.width;
    int h = m_config.video.height;
    if (m_config.video.useNativeWindowSize) {
        if (auto* glView = cocos2d::CCEGLView::sharedOpenGLView()) {
            auto fs = glView->getFrameSize();
            if (fs.width >= 320.f && fs.height >= 240.f) {
                w = static_cast<int>(fs.width);
                h = static_cast<int>(fs.height);
            }
        }
    }
    w = std::clamp(w, 320, 3840) & ~1;
    h = std::clamp(h, 240, 2160) & ~1;
#ifdef GEODE_IS_ANDROID
    if (h <= w) {
        if (auto* glView = cocos2d::CCEGLView::sharedOpenGLView()) {
            auto const frame = glView->getFrameSize();
            if (frame.width >= 320.f && frame.height >= 240.f) {
                double const scale = std::min(
                    1.0,
                    std::min(static_cast<double>(frame.width) / w, static_cast<double>(frame.height) / h));
                if (scale < 0.999) {
                    w = std::max(320, static_cast<int>(std::lround(w * scale)) & ~1);
                    h = std::max(240, static_cast<int>(std::lround(h * scale)) & ~1);
                }
            }
        }
    }
#endif
    return {w, h};
}

std::filesystem::path ObsManager::nextRecordingPath() const {
    std::filesystem::path dir = m_config.video.outputDir.empty()
        ? ObsConfig::defaultRecordingsDir()
        : paimon::paths::fromUtf8(m_config.video.outputDir);
    std::string lvl;
    {
        std::lock_guard<std::mutex> lock(m_telemetryMutex);
        lvl = m_telemetry.levelName;
    }
    std::string clean = sanitizeObsFilename(lvl.empty() ? "GD" : lvl, 28);
    return dir / fmt::format("{}_{}{}", clean, timestampFilename(), containerExtension(m_config.video.container));
}

void ObsManager::syncWebcamState() {
    if (!platformCaps().supportsWebcam) {
        if (m_webcam.isRunning()) m_webcam.stop();
        return;
    }
    bool const activeSession = m_primarySession.isRunning() || m_streamSession.isRunning() ||
                               m_studioOpen.load(std::memory_order_relaxed);
    bool needWebcam = false;
    std::string camId;
    if (activeSession) {
        if (auto const* sc = m_config.scenes.findScene(m_config.scenes.activeSceneId)) {
            for (auto const& src : sc->sources) {
                if (src.visible && src.type == ObsSourceType::Webcam) {
                    needWebcam = true;
                    camId = src.webcamDeviceId;
                    break;
                }
            }
        }
    }
    if (needWebcam && !m_webcam.isRunning()) {
        m_webcam.start(camId);
    } else if (!needWebcam && m_webcam.isRunning()) {
        m_webcam.stop();
    }
}

bool ObsManager::ensureActiveSession(bool wantRec, bool wantStream, bool wantReplay) {
    m_wantRec.store(wantRec, std::memory_order_release);
    m_wantStream.store(wantStream, std::memory_order_release);
    m_wantReplay.store(wantReplay, std::memory_order_release);

    if (!wantRec && !wantStream && !wantReplay) {
        m_smartClips.endRecordingChapters();
        m_streamSession.stop();
        m_primarySession.stop();
        m_pipeline.unlockSessionDimensions();
        m_activeSessionFps = 0;
        if (!m_studioOpen.load(std::memory_order_relaxed)) {
            m_audio.stop();
        } else {
            m_audio.setMeteringOnly(true);
        }
        syncWebcamState();
        return true;
    }

    m_audio.setMeteringOnly(false);
    auto [effW, effH] = resolveEffectiveVideoSize();

    // Run Stream independently in m_streamSession whenever Recording or Replay is active
    // so stream network reconnects NEVER interrupt or corrupt local recordings/replay.
    if ((m_primarySession.isRecording() || m_primarySession.isReplayActive()) && (wantRec || wantReplay)) {
        if (wantStream && !m_streamSession.isStreaming()) {
            SessionStartRequest sreq;
            sreq.stream = true;
            sreq.width = m_primarySession.activeWidth();
            sreq.height = m_primarySession.activeHeight();
            ObsConfig streamCfg = m_config;
            if (m_activeSessionFps > 0) streamCfg.video.fps = m_activeSessionFps;
            streamCfg.video.bitrateKbps = m_config.stream.streamBitrateKbps;
            if (!m_streamSession.start(sreq, streamCfg, m_audio)) {
                PaimonNotify::show(m_streamSession.lastError(), NotificationIcon::Error);
                m_wantStream.store(false, std::memory_order_release);
                return false;
            }
        } else if (!wantStream && m_streamSession.isStreaming()) {
            m_streamSession.stop();
        }
        if (wantRec == m_primarySession.isRecording() && wantReplay == m_primarySession.isReplayActive()) {
            syncWebcamState();
            return true;
        }
    }

    m_streamSession.stop();

    ObsConfig sessionCfg = m_config;
    int sessionFps = 0;
#ifdef GEODE_IS_ANDROID
    {
        std::string error;
        if (!adaptAndroidSessionConfig(m_config, wantStream, effW, effH, sessionCfg, effW, effH, sessionFps, error)) {
            m_wantRec.store(false, std::memory_order_release);
            m_wantStream.store(false, std::memory_order_release);
            m_wantReplay.store(false, std::memory_order_release);
            PaimonNotify::show(error, NotificationIcon::Error);
            return false;
        }
    }
#endif

    m_pipeline.lockSessionDimensions(effW, effH, sessionFps);
    m_pipeline.resetSessionClock();
    m_activeSessionFps = sessionFps > 0 ? sessionFps : m_config.video.fps;

    // If both record and stream are starting together, start recording/replay on primary
    // and stream on m_streamSession if autoReconnect is on (isolating stream stability).
    bool splitStream = wantStream && (wantRec || wantReplay);
#ifdef GEODE_IS_ANDROID
    splitStream = false;
#endif

    SessionStartRequest req;
    req.record = wantRec;
    req.stream = wantStream && !splitStream;
    req.replay = wantReplay;
    req.width = effW;
    req.height = effH;
    if (wantRec) {
        req.recordOutputPath = nextRecordingPath();
    }

    bool ok = m_primarySession.start(req, sessionCfg, m_audio);
    if (!ok) {
        m_pipeline.unlockSessionDimensions();
        m_wantRec.store(false, std::memory_order_release);
        m_wantStream.store(false, std::memory_order_release);
        m_wantReplay.store(false, std::memory_order_release);
        PaimonNotify::show(
            m_primarySession.lastError().empty() ? tr("Error iniciando OBS", "Failed to start OBS") : m_primarySession.lastError(),
            NotificationIcon::Error
        );
        return false;
    }

    if (splitStream) {
        SessionStartRequest sreq;
        sreq.stream = true;
        sreq.width = effW;
        sreq.height = effH;
        if (!m_streamSession.start(sreq, sessionCfg, m_audio)) {
            PaimonNotify::show(m_streamSession.lastError(), NotificationIcon::Error);
            m_wantStream.store(false, std::memory_order_release);
        }
    }

    if (wantRec && m_config.clips.autoChapterMarkers) {
        m_smartClips.beginRecordingChapters(m_primarySession.currentRecordPath());
    }
    syncWebcamState();
    return true;
}

bool ObsManager::startRecording() {
    init();
    if (m_primarySession.isRecording()) return true;
    bool ok = ensureActiveSession(true, m_wantStream.load(std::memory_order_relaxed), m_wantReplay.load(std::memory_order_relaxed));
    if (ok) {
        PaimonNotify::show(tr("Grabacion iniciada (OBS)", "Recording started (OBS)"), NotificationIcon::Success);
    }
    return ok;
}

void ObsManager::stopRecording(bool discardIfConfigured) {
    if (!m_primarySession.isRecording()) return;
    auto recPath = m_primarySession.currentRecordPath();
    m_smartClips.endRecordingChapters();
    ensureActiveSession(false, m_wantStream.load(std::memory_order_relaxed), m_wantReplay.load(std::memory_order_relaxed));

    if (discardIfConfigured && !recPath.empty()) {
        std::error_code ec;
        std::filesystem::remove(recPath, ec);
        auto chap = recPath;
        chap.replace_extension(".chapters.txt");
        std::filesystem::remove(chap, ec);
        PaimonNotify::show(tr("Run descartada (< umbral %)", "Low-% run discarded"), NotificationIcon::Info);
    } else {
        PaimonNotify::show(tr("Grabacion guardada", "Recording saved"), NotificationIcon::Success);
    }
}

bool ObsManager::toggleRecording() {
    if (m_primarySession.isRecording()) {
        stopRecording(false);
        return false;
    }
    return startRecording();
}

void ObsManager::togglePauseRecording() {
    if (!m_primarySession.isRecording()) return;
    bool next = !m_primarySession.isPaused();
    m_primarySession.setPaused(next);
    PaimonNotify::show(
        next ? tr("Grabacion en pausa", "Recording paused") : tr("Grabacion reanudada", "Recording resumed"),
        NotificationIcon::Info
    );
}

bool ObsManager::startStreaming() {
    init();
    if (!platformCaps().supportsStreaming) {
        PaimonNotify::show(tr("Streaming no disponible en esta plataforma", "Streaming unavailable on this platform"), NotificationIcon::Warning);
        return false;
    }
    if (m_primarySession.isStreaming() || m_streamSession.isStreaming()) return true;
#ifdef GEODE_IS_ANDROID
    if (m_config.stream.service == StreamService::SRT) {
        PaimonNotify::show(tr("SRT no esta disponible en Android; usa RTMP/RTMPS",
                              "SRT is not available on Android; use RTMP/RTMPS"),
                           NotificationIcon::Warning);
        return false;
    }
#endif
    if (m_config.stream.streamKey.empty() && m_config.stream.service != StreamService::CustomRTMP &&
        m_config.stream.service != StreamService::SRT) {
        PaimonNotify::show(tr("Configura tu Stream Key primero", "Set your Stream Key first"), NotificationIcon::Warning);
        return false;
    }
    bool wantRec = m_wantRec.load(std::memory_order_relaxed) || m_config.stream.simultaneousRecord;
    bool ok = ensureActiveSession(wantRec, true, m_wantReplay.load(std::memory_order_relaxed));
    if (ok) {
        PaimonNotify::show(
            fmt::format("{} {}", tr("En vivo hacia", "Live to"), streamServiceName(m_config.stream.service)),
            NotificationIcon::Success
        );
    }
    return ok;
}

void ObsManager::stopStreaming() {
    if (!m_primarySession.isStreaming() && !m_streamSession.isStreaming()) return;
#ifdef GEODE_IS_ANDROID
    if (m_primarySession.isStreaming() &&
        (m_primarySession.isRecording() || m_primarySession.isReplayActive()) &&
        m_primarySession.stopStreamingNative()) {
        m_wantStream.store(false, std::memory_order_release);
        PaimonNotify::show(tr("Transmision detenida", "Stream stopped"), NotificationIcon::Info);
        return;
    }
#endif
    if (m_streamSession.isStreaming()) {
        m_streamSession.stop();
        m_wantStream.store(false, std::memory_order_release);
        if (!m_primarySession.isRunning()) {
            m_pipeline.unlockSessionDimensions();
        }
    } else {
        ensureActiveSession(m_wantRec.load(std::memory_order_relaxed), false, m_wantReplay.load(std::memory_order_relaxed));
    }
    PaimonNotify::show(tr("Transmision detenida", "Stream stopped"), NotificationIcon::Info);
}

bool ObsManager::toggleStreaming() {
    if (m_primarySession.isStreaming() || m_streamSession.isStreaming()) {
        stopStreaming();
        return false;
    }
    return startStreaming();
}

bool ObsManager::startReplayBuffer() {
    init();
    if (!platformCaps().supportsReplayBuffer) {
        PaimonNotify::show(tr("Replay Buffer no soportado en esta plataforma", "Replay Buffer unsupported on this platform"), NotificationIcon::Warning);
        return false;
    }
    if (m_primarySession.isReplayActive()) return true;
    if (m_primarySession.isRecording()) {
        PaimonNotify::show(tr("Deten la grabacion antes de cambiar el Replay Buffer", "Stop recording before changing the Replay Buffer"), NotificationIcon::Warning);
        return false;
    }
    m_config.clips.replayEnabled = true;
    bool ok = ensureActiveSession(m_wantRec.load(std::memory_order_relaxed), m_wantStream.load(std::memory_order_relaxed), true);
    if (ok) {
        PaimonNotify::show(tr("Replay Buffer activo (Clips)", "Replay Buffer active"), NotificationIcon::Success);
    } else {
        m_config.clips.replayEnabled = false;
    }
    return ok;
}

void ObsManager::stopReplayBuffer() {
    if (m_primarySession.isRecording()) {
        PaimonNotify::show(tr("Deten la grabacion antes de cambiar el Replay Buffer", "Stop recording before changing the Replay Buffer"), NotificationIcon::Warning);
        return;
    }
    m_config.clips.replayEnabled = false;
    if (!m_primarySession.isReplayActive()) return;
    ensureActiveSession(m_wantRec.load(std::memory_order_relaxed), m_wantStream.load(std::memory_order_relaxed), false);
    PaimonNotify::show(tr("Replay Buffer detenido", "Replay Buffer stopped"), NotificationIcon::Info);
}

bool ObsManager::toggleReplayBuffer() {
    if (m_primarySession.isReplayActive()) {
        stopReplayBuffer();
        return false;
    }
    return startReplayBuffer();
}

void ObsManager::saveManualSmartClip() {
    init();
    if (!m_primarySession.isReplayActive()) {
        PaimonNotify::show(tr("Activa el Replay Buffer para guardar clips", "Enable Replay Buffer to save clips"), NotificationIcon::Warning);
        return;
    }
    m_smartClips.triggerManual(m_config.clips, snapshotTelemetry());
}

void ObsManager::takeSnapshot() {
    init();
    m_snapshotRequested.store(true, std::memory_order_release);
    PaimonNotify::show(tr("Captura OBS programada", "OBS Snapshot queued"), NotificationIcon::Info);
}

void ObsManager::captureCurrentFrameThumbnail(std::filesystem::path const& destPng) {
    std::lock_guard<std::mutex> lock(m_thumbMutex);
    m_pendingThumbPath = destPng;
}

void ObsManager::switchScene(std::string const& sceneId) {
    if (m_config.scenes.activeSceneId == sceneId) return;
    if (!m_config.scenes.findScene(sceneId)) return;
    m_config.scenes.activeSceneId = sceneId;
    m_pipeline.notifySceneChanged(m_config.scenes.transition, m_config.scenes.transitionMs);
    syncWebcamState();
}

void ObsManager::setStudioOpen(bool open) {
    init();
    m_studioOpen.store(open, std::memory_order_release);
    if (open) {
        if (!m_audio.isRunning()) {
            m_audio.setMeteringOnly(true);
            m_audio.start(m_config.audio);
        }
        syncWebcamState();
    } else {
        if (!m_primarySession.isRunning() && !m_streamSession.isRunning()) {
            m_audio.stop();
        }
        syncWebcamState();
    }
}

void ObsManager::setPushToTalk(bool active) {
    m_audio.setPushToTalkActive(active);
}

void ObsManager::toggleMicMute() {
    m_config.audio.mic.muted = !m_config.audio.mic.muted;
    m_audio.updateConfig(m_config.audio);
    m_config.save();
    PaimonNotify::show(
        m_config.audio.mic.muted ? tr("Microfono silenciado", "Mic muted") : tr("Microfono activo", "Mic unmuted"),
        NotificationIcon::Info
    );
}

void ObsManager::toggleGameMute() {
    m_config.audio.game.muted = !m_config.audio.game.muted;
    m_audio.updateConfig(m_config.audio);
    m_config.save();
    PaimonNotify::show(
        m_config.audio.game.muted ? tr("Audio del juego silenciado", "Game audio muted") : tr("Audio del juego activo", "Game audio unmuted"),
        NotificationIcon::Info
    );
}

void ObsManager::notifyAudioConfigChanged() {
    m_audio.updateConfig(m_config.audio);
}

void ObsManager::savePngFrameAsync(CapturedFrame const& frame, std::filesystem::path outPath, bool showToast) {
    if (!frame.rgba || frame.width <= 0 || frame.height <= 0) return;
    auto copy = *frame.rgba;
    int w = frame.width;
    int h = frame.height;
    paimon::ThreadTracker::get().spawnWithPolicy(
        "obs-snapshot", paimon::ThreadTracker::ShutdownPolicy::BestEffort,
        [copy = std::move(copy), w, h, outPath = std::move(outPath), showToast]() mutable {
            std::error_code ec;
            std::filesystem::create_directories(outPath.parent_path(), ec);
            bool ok = ImageConverter::saveRGBAToPNG(
                copy.data(), static_cast<uint32_t>(w), static_cast<uint32_t>(h), outPath);
            if (ok && showToast) {
                Loader::get()->queueInMainThread([name = outPath.filename().string()]() {
                    if (!paimon::isRuntimeShuttingDown()) {
                        PaimonNotify::show("Snapshot: " + name, NotificationIcon::Success);
                    }
                });
            }
        });
}

void ObsManager::beginFrameExclusion() {
    if (m_outputExclusion || paimon::isRuntimeShuttingDown() || !m_initialized) return;
    bool const encoding = m_primarySession.isRunning() || m_streamSession.isRunning();
    bool const snapDue = m_snapshotRequested.load(std::memory_order_acquire);
    if ((!encoding && !snapDue) || !needsCleanSceneRender(m_config.uiFilter)) return;
    m_outputExclusion = std::make_unique<ScopedUiExclusion>(m_config.uiFilter, true);
}

void ObsManager::endFrameExclusionRedraw() {
    if (!m_outputExclusion) return;
    if (!paimon::isRuntimeShuttingDown()) {
        m_outputExclusion->redrawForPlayer(m_config.uiFilter.onlyHideInOutput);
    }
    m_outputExclusion.reset();
}

void ObsManager::onPreSwapBeforeCursor() {
    if (paimon::isRuntimeShuttingDown()) return;
    if (!m_config.uiFilter.hideCustomCursor) return;
    onPreSwapCommon();
}

void ObsManager::onPreSwapAfterCursor() {
    if (paimon::isRuntimeShuttingDown()) return;
    if (m_config.uiFilter.hideCustomCursor) return;
    onPreSwapCommon();
}

void ObsManager::onPreSwapCommon() {
    bool const encoding = m_primarySession.isRunning() || m_streamSession.isRunning();
    bool const previewOnly = !encoding && m_studioOpen.load(std::memory_order_relaxed);
    bool const snapDue = m_snapshotRequested.load(std::memory_order_acquire);
    if (!encoding && !previewOnly && !snapDue) return;

    int camW = 0, camH = 0;
    GLuint camTex = m_webcam.isRunning() ? m_webcam.uploadAndGetTexture(camW, camH) : 0;
    auto spectrum = m_audio.spectrumSnapshot();
    auto tel = snapshotTelemetry();

    if (encoding) {
        m_pipeline.captureFrameIfDue(
            m_config, tel, spectrum,
            m_p1Pressed.load(std::memory_order_relaxed),
            m_p2Pressed.load(std::memory_order_relaxed),
            camTex, camW, camH,
            frameExclusionActive(),
            m_studioOpen.load(std::memory_order_relaxed),
            [this](CapturedFrame&& frame) {
                if (m_snapshotRequested.exchange(false, std::memory_order_acq_rel) && frame.rgba) {
                    auto dir = m_config.video.outputDir.empty()
                        ? ObsConfig::defaultRecordingsDir()
                        : paimon::paths::fromUtf8(m_config.video.outputDir);
                    auto outPath = dir / "Snapshots" / fmt::format("OBS_{}.png", timestampFilename());
                    m_snapshotCount.fetch_add(1, std::memory_order_relaxed);
                    savePngFrameAsync(frame, std::move(outPath), true);
                }

                std::filesystem::path thumbPath;
                {
                    std::lock_guard<std::mutex> lock(m_thumbMutex);
                    if (!m_pendingThumbPath.empty()) {
                        thumbPath = std::move(m_pendingThumbPath);
                        m_pendingThumbPath.clear();
                    }
                }
                if (!thumbPath.empty() && frame.rgba) {
                    savePngFrameAsync(frame, std::move(thumbPath), false);
                }

                if (m_primarySession.isRunning()) {
                    if (m_streamSession.isRunning()) {
                        CapturedFrame dup = frame;
                        m_streamSession.pushVideoFrame(std::move(dup));
                    }
                    m_primarySession.pushVideoFrame(std::move(frame));
                } else if (m_streamSession.isRunning()) {
                    m_streamSession.pushVideoFrame(std::move(frame));
                }
            }
        );
    } else if (snapDue) {
        m_snapshotRequested.store(false, std::memory_order_release);
        auto snapFrame = m_pipeline.captureSingleSnapshot(
            m_config, tel, spectrum,
            m_p1Pressed.load(std::memory_order_relaxed),
            m_p2Pressed.load(std::memory_order_relaxed),
            camTex, camW, camH,
            frameExclusionActive(),
            m_studioOpen.load(std::memory_order_relaxed)
        );
        if (snapFrame.rgba) {
            auto dir = m_config.video.outputDir.empty()
                ? ObsConfig::defaultRecordingsDir()
                : paimon::paths::fromUtf8(m_config.video.outputDir);
            auto outPath = dir / "Snapshots" / fmt::format("OBS_{}.png", timestampFilename());
            m_snapshotCount.fetch_add(1, std::memory_order_relaxed);
            savePngFrameAsync(snapFrame, std::move(outPath), true);
        }
    } else {
        auto const now = std::chrono::steady_clock::now();
        if (now - m_lastIdlePreview < std::chrono::milliseconds(80)) return;
        m_lastIdlePreview = now;
        m_pipeline.updateIdlePreview(
            m_config, tel, spectrum,
            m_p1Pressed.load(std::memory_order_relaxed),
            m_p2Pressed.load(std::memory_order_relaxed),
            camTex, camW, camH
        );
    }
}

void ObsManager::onPostSwap() {
    if (paimon::isRuntimeShuttingDown() || !m_initialized) return;

    // Clean up any leftover exclusion guard if swapBuffers didn't clear it.
    if (m_outputExclusion) {
        endFrameExclusionRedraw();
    }

    if (m_primarySession.consumeAutoLimitReached()) {
        stopRecording(false);
        PaimonNotify::show(tr("Limite de duracion alcanzado", "Recording duration limit reached"), NotificationIcon::Info);
    }

    // Monitor unexpected encoder exit so UI/state never hangs.
    bool const wantPrim = m_wantRec.load(std::memory_order_relaxed) || m_wantReplay.load(std::memory_order_relaxed);
    if (wantPrim && !m_primarySession.isRunning() && !m_primarySession.isReconnecting()) {
        std::string err = m_primarySession.lastError();
        m_primarySession.stop();
        m_wantRec.store(false, std::memory_order_release);
        m_wantReplay.store(false, std::memory_order_release);
        if (!m_streamSession.isRunning()) {
            m_pipeline.unlockSessionDimensions();
            if (!m_studioOpen.load(std::memory_order_relaxed)) m_audio.stop();
        }
        syncWebcamState();
        if (!err.empty()) {
            PaimonNotify::show("OBS: " + err, NotificationIcon::Error);
        }
    }

    if (m_wantStream.load(std::memory_order_relaxed) &&
        !m_primarySession.isStreaming() &&
        !m_streamSession.isRunning() &&
        !m_streamSession.isReconnecting()) {
        std::string err = m_streamSession.lastError();
        if (err.empty()) err = m_primarySession.lastError();
        m_streamSession.stop();
        if (!m_wantRec.load(std::memory_order_relaxed) && !m_wantReplay.load(std::memory_order_relaxed)) {
            m_primarySession.stop();
        }
        m_wantStream.store(false, std::memory_order_release);
        if (!m_primarySession.isRunning()) {
            m_pipeline.unlockSessionDimensions();
            if (!m_studioOpen.load(std::memory_order_relaxed)) m_audio.stop();
        }
        syncWebcamState();
        if (!err.empty()) {
            PaimonNotify::show("Stream: " + err, NotificationIcon::Error);
        }
    }

    if (m_primarySession.isReplayActive()) {
        updateCpsAndSmartTriggers();
        m_smartClips.tick(m_config.clips, m_primarySession);
    }

    if (m_config.showFloatingHud && (m_primarySession.isRunning() || m_streamSession.isRunning())) {
        ObsFloatingHud::updateTelemetry(snapshotTelemetry(), m_config.floatingHudCorner);
    } else {
        ObsFloatingHud::hideIfIdle();
    }
#ifdef GEODE_IS_ANDROID
    bool const androidCaptureActive =
        m_primarySession.isRecording() || m_primarySession.isStreaming() ||
        m_streamSession.isStreaming() || m_primarySession.isReconnecting() ||
        m_streamSession.isReconnecting();
    ObsAndroidFloatingButton::update(androidCaptureActive);
#endif
}

void ObsManager::updateCpsAndSmartTriggers() {
    auto now = std::chrono::steady_clock::now();
    float cps = 0.f;
    {
        std::lock_guard<std::mutex> lock(m_telemetryMutex);
        while (!m_clickWindow.empty() &&
               std::chrono::duration<double>(now - m_clickWindow.front()).count() > 1.0) {
            m_clickWindow.pop_front();
        }
        cps = static_cast<float>(m_clickWindow.size());
        m_telemetry.currentCps = cps;
    }

    auto tel = snapshotTelemetry();
    m_smartClips.onAudioMeterSample(m_config.clips, tel, m_audio.micPeakDb());
    m_smartClips.onCpsSample(m_config.clips, tel, cps);
}

void ObsManager::onEnterLevel(std::string const& levelName, int levelId, int bestPct) {
    init();
    {
        std::lock_guard<std::mutex> lock(m_telemetryMutex);
        m_telemetry.levelName = levelName;
        m_telemetry.levelId = levelId;
        m_telemetry.bestPercent = bestPct;
        m_telemetry.currentPercent = 0;
        m_telemetry.attempt = 1;
        m_telemetry.clicks = 0;
        m_telemetry.deathsThisSession = 0;
        m_clickWindow.clear();
    }
    m_sessionPeakPercent = 0;
    onSceneChanged("gameplay");

    if (m_config.clips.autoRecordOnLevelStart && !m_primarySession.isRecording()) {
        startRecording();
    }
}

void ObsManager::onExitLevel() {
    if (m_config.clips.autoRecordOnLevelStart && m_primarySession.isRecording()) {
        bool const discard = m_config.clips.autoDiscardLowPercent &&
                             (m_sessionPeakPercent < m_config.clips.autoDiscardThresholdPct);
        stopRecording(discard);
    }
    {
        std::lock_guard<std::mutex> lock(m_telemetryMutex);
        m_telemetry.levelName.clear();
        m_telemetry.levelId = 0;
        m_telemetry.currentPercent = 0;
        m_telemetry.currentCps = 0.f;
    }
    onSceneChanged("menu");
}

void ObsManager::onAttemptStart(int attempt, int bestPct) {
    {
        std::lock_guard<std::mutex> lock(m_telemetryMutex);
        m_telemetry.attempt = attempt;
        m_telemetry.bestPercent = std::max(m_telemetry.bestPercent, bestPct);
        m_telemetry.currentPercent = 0;
    }
    if (m_primarySession.isRecording() && m_config.clips.autoChapterMarkers && (attempt == 1 || attempt % 10 == 0)) {
        m_smartClips.addChapterMarker(fmt::format("Attempt {}", attempt), m_primarySession.recordElapsedSec());
    }
}

void ObsManager::onProgressUpdate(int currentPct, int bestPct) {
    std::lock_guard<std::mutex> lock(m_telemetryMutex);
    m_telemetry.currentPercent = currentPct;
    m_telemetry.bestPercent = std::max(m_telemetry.bestPercent, bestPct);
    m_sessionPeakPercent = std::max(m_sessionPeakPercent, currentPct);
}

void ObsManager::onNewBest(int newPct, bool isPractice) {
    m_sessionPeakPercent = std::max(m_sessionPeakPercent, newPct);
    auto tel = snapshotTelemetry();
    if (m_primarySession.isRecording() && m_config.clips.autoChapterMarkers && !isPractice) {
        m_smartClips.addChapterMarker(fmt::format("New Best {}% (Att {})", newPct, tel.attempt),
                                      m_primarySession.recordElapsedSec());
    }
    if (m_primarySession.isReplayActive()) {
        m_smartClips.onNewBest(m_config.clips, tel, newPct, isPractice);
    }
}

void ObsManager::onPlayerDeath(int deathPct, bool isPractice) {
    {
        std::lock_guard<std::mutex> lock(m_telemetryMutex);
        m_telemetry.deathsThisSession++;
        m_telemetry.currentPercent = deathPct;
    }
    m_sessionPeakPercent = std::max(m_sessionPeakPercent, deathPct);
    if (m_primarySession.isReplayActive()) {
        m_smartClips.onDeath(m_config.clips, snapshotTelemetry(), deathPct, isPractice);
    }
}

void ObsManager::onLevelComplete(bool isPractice) {
    m_sessionPeakPercent = 100;
    auto tel = snapshotTelemetry();
    if (m_primarySession.isRecording() && m_config.clips.autoChapterMarkers && !isPractice) {
        m_smartClips.addChapterMarker(fmt::format("GG 100% (Att {})", tel.attempt),
                                      m_primarySession.recordElapsedSec());
    }
    if (m_primarySession.isReplayActive()) {
        m_smartClips.onLevelComplete(m_config.clips, tel, isPractice);
    }
}

void ObsManager::onCoinCollected() {
    if (m_primarySession.isReplayActive()) {
        m_smartClips.onCoinCollected(m_config.clips, snapshotTelemetry());
    }
}

void ObsManager::onPlayerInput(bool isP2, bool pressed) {
    if (isP2) m_p2Pressed.store(pressed, std::memory_order_relaxed);
    else m_p1Pressed.store(pressed, std::memory_order_relaxed);

    if (pressed) {
        std::lock_guard<std::mutex> lock(m_telemetryMutex);
        m_telemetry.clicks++;
        m_clickWindow.push_back(std::chrono::steady_clock::now());
    }
}

void ObsManager::onSceneChanged(std::string const& sceneKind) {
    if (!m_config.scenes.autoSwitchScenes) return;
    if (sceneKind == "gameplay") switchScene(m_config.scenes.gameplaySceneId);
    else if (sceneKind == "menu") switchScene(m_config.scenes.menuSceneId);
    else if (sceneKind == "editor") switchScene(m_config.scenes.editorSceneId);
    else if (sceneKind == "pause") switchScene(m_config.scenes.pauseSceneId);
}

ObsTelemetry ObsManager::snapshotTelemetry() const {
    ObsTelemetry t;
    {
        std::lock_guard<std::mutex> lock(m_telemetryMutex);
        t = m_telemetry;
    }

    t.recording = m_primarySession.isRecording();
    t.paused = m_primarySession.isPaused();
    t.streaming = m_primarySession.isStreaming() || m_streamSession.isStreaming();
    t.replayActive = m_primarySession.isReplayActive();
    t.reconnecting = m_primarySession.isReconnecting() || m_streamSession.isReconnecting();
    t.usingMediaFoundationFallback = m_primarySession.isUsingMfFallback();
    t.reconnectAttempts = m_streamSession.isReconnecting()
        ? m_streamSession.reconnectAttempts()
        : m_primarySession.reconnectAttempts();
    t.snapshotCount = m_snapshotCount.load(std::memory_order_relaxed);
    t.activeWidth = m_pipeline.outputWidth();
    t.activeHeight = m_pipeline.outputHeight();
    t.encoderHealthy = !((m_wantRec.load(std::memory_order_relaxed) && !t.recording) ||
                         (m_wantStream.load(std::memory_order_relaxed) && !t.streaming && !t.reconnecting));

    t.recordElapsedSec = m_primarySession.recordElapsedSec();
    t.streamElapsedSec = m_streamSession.isStreaming()
        ? m_streamSession.streamElapsedSec()
        : m_primarySession.streamElapsedSec();
    t.replayBufferedSec = m_primarySession.replayBufferedSec();
    t.replayRamBytes = m_primarySession.replayRamBytes();

    t.encodedFps = m_primarySession.isRunning()
        ? m_primarySession.encodedFps()
        : m_streamSession.encodedFps();
    t.encodedFrames = m_primarySession.encodedFrames() + m_streamSession.encodedFrames();
    t.droppedFrames = m_primarySession.droppedFrames() + m_streamSession.droppedFrames();
    t.captureAvgMs = m_pipeline.lastCaptureMs();
    t.encodeAvgMs = m_primarySession.isRunning()
        ? m_primarySession.encodeAvgMs()
        : m_streamSession.encodeAvgMs();
    t.outputBytes = m_primarySession.outputBytes();
    if (t.recordElapsedSec > 0.5 && t.outputBytes > 0) {
        t.currentBitrateKbps = static_cast<float>((t.outputBytes * 8.0 / 1000.0) / t.recordElapsedSec);
    }

    t.gamePeakDb = m_audio.gamePeakDb();
    t.micPeakDb = m_audio.micPeakDb();
    t.desktopPeakDb = m_audio.desktopPeakDb();

    t.activeEncoderName = m_primarySession.isRunning()
        ? m_primarySession.activeEncoderName()
        : (m_streamSession.isRunning() ? m_streamSession.activeEncoderName() : "idle");

    if (t.reconnecting) t.activeStatusText = "RECONNECTING";
    else if (t.recording && t.streaming) t.activeStatusText = "REC + LIVE";
    else if (t.recording) t.activeStatusText = t.paused ? "PAUSED" : "REC";
    else if (t.streaming) t.activeStatusText = "LIVE";
    else if (t.replayActive) t.activeStatusText = "REPLAY";
    else t.activeStatusText = "IDLE";

    t.lastError = !m_primarySession.lastError().empty()
        ? m_primarySession.lastError()
        : m_streamSession.lastError();
    return t;
}

std::vector<ObsClipMetadata> ObsManager::loadClips() const {
    auto dir = m_config.clips.clipsDir.empty()
        ? ObsConfig::defaultClipsDir()
        : paimon::paths::fromUtf8(m_config.clips.clipsDir);
    return ObsSmartClips::loadSavedClips(dir);
}

} // namespace paimon::obs
