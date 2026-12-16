#include "ObsSmartClips.hpp"
#include "../core/ObsUtils.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/JsonHelper.hpp"

#include <Geode/loader/Loader.hpp>
#include <Geode/loader/Log.hpp>
#include <Geode/utils/file.hpp>
#include <matjson.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

using namespace geode::prelude;

namespace paimon::obs {

namespace {

std::string formatTimestampCompact() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmLocal{};
#ifdef _WIN32
    localtime_s(&tmLocal, &tt);
#else
    localtime_r(&tt, &tmLocal);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tmLocal, "%Y%m%d_%H%M%S");
    return oss.str();
}

void writeClipMetadataSidecar(ObsClipMetadata const& meta) {
    auto jsonPath = paimon::paths::fromUtf8(meta.filePath);
    jsonPath.replace_extension(".json");

    auto o = matjson::Value::object();
    o["id"] = meta.id;
    o["filePath"] = meta.filePath;
    o["thumbnailPath"] = meta.thumbnailPath;
    o["levelName"] = meta.levelName;
    o["levelId"] = meta.levelId;
    o["percent"] = meta.percent;
    o["bestPercent"] = meta.bestPercent;
    o["attempt"] = meta.attempt;
    o["peakCps"] = meta.peakCps;
    o["triggerReason"] = meta.triggerReason;
    o["durationSec"] = meta.durationSec;
    o["fileSizeBytes"] = static_cast<int64_t>(meta.fileSizeBytes);
    o["createdEpochSec"] = meta.createdEpochSec;
    paimon::file::writeAtomically(jsonPath, o.dump(2));
}

} // namespace

void ObsSmartClips::setNotifyCallback(ClipNotifyCallback cb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_notifyCb = std::move(cb);
}

void ObsSmartClips::setThumbnailCallback(ClipThumbnailCallback cb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_thumbCb = std::move(cb);
}

void ObsSmartClips::scheduleClip(
    ObsSmartClipsConfig const& cfg,
    ObsTelemetry const& tel,
    std::string const& reason,
    double postDelaySec,
    int priority,
    int pctOverride
) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto now = std::chrono::steady_clock::now();
    if (reason != "Manual" && m_hasLastClip) {
        double since = std::chrono::duration<double>(now - m_lastClipTime).count();
        if (since < static_cast<double>(cfg.cooldownSeconds)) {
            if (!m_pending.has_value() || priority <= m_pending->priority) {
                return;
            }
        }
    }

    int pct = pctOverride >= 0 ? pctOverride : tel.currentPercent;
    std::string lvl = tel.levelName.empty() ? "Menu" : tel.levelName;
    std::string ts = formatTimestampCompact();
    std::string baseName = fmt::format("{}_{}pct_{}_{}", sanitizeObsFilename(lvl, 36), pct, reason, ts);

    std::filesystem::path dir = cfg.clipsDir.empty()
        ? ObsConfig::defaultClipsDir()
        : paimon::paths::fromUtf8(cfg.clipsDir);

    PendingClipTrigger trig;
    trig.fireAt = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(std::max(0.0, postDelaySec)));
    trig.lookbackSec = static_cast<double>(cfg.replaySeconds);
    trig.priority = priority;
    trig.meta.id = baseName;
    trig.meta.filePath = paimon::paths::toUtf8(dir / (baseName + ".mp4"));
    if (cfg.saveClipThumbnail) {
        trig.meta.thumbnailPath = paimon::paths::toUtf8(dir / (baseName + ".png"));
    }
    trig.meta.levelName = lvl;
    trig.meta.levelId = tel.levelId;
    trig.meta.percent = pct;
    trig.meta.bestPercent = tel.bestPercent;
    trig.meta.attempt = tel.attempt;
    trig.meta.peakCps = tel.currentCps;
    trig.meta.triggerReason = reason;
    trig.meta.createdEpochSec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    if (m_pending.has_value()) {
        if (priority >= m_pending->priority) {
            m_pending = std::move(trig);
        }
    } else {
        m_pending = std::move(trig);
    }
    m_lastClipTime = now;
    m_hasLastClip = true;
}

void ObsSmartClips::triggerManual(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel) {
    if (!cfg.clipOnHotkey) return;
    scheduleClip(cfg, tel, "Manual", 0.0, 90);
}

void ObsSmartClips::onNewBest(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, int newPct, bool isPractice) {
    if (!cfg.clipOnNewBest) return;
    if (isPractice && !cfg.clipInPracticeMode) return;
    if (newPct < cfg.newBestMinPercent) return;
    scheduleClip(cfg, tel, "NewBest", static_cast<double>(cfg.postEventSeconds), 70, newPct);
}

void ObsSmartClips::onDeath(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, int deathPct, bool isPractice) {
    if (!cfg.clipOnHighPercentDeath) return;
    if (isPractice && !cfg.clipInPracticeMode) return;
    if (deathPct < cfg.highDeathMinPercent) return;
    scheduleClip(cfg, tel, "HighDeath", static_cast<double>(cfg.postEventSeconds), 60, deathPct);
}

void ObsSmartClips::onLevelComplete(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, bool isPractice) {
    if (!cfg.clipOnLevelComplete) return;
    if (isPractice && !cfg.clipInPracticeMode) return;
    scheduleClip(cfg, tel, "Completion", static_cast<double>(cfg.postEventSeconds), 100, 100);
}

void ObsSmartClips::onCoinCollected(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel) {
    if (!cfg.clipOnCoinCollected) return;
    scheduleClip(cfg, tel, "Coin", static_cast<double>(cfg.postEventSeconds), 40);
}

void ObsSmartClips::onAudioMeterSample(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, float micDb) {
    if (!cfg.clipOnMicSpike) return;
    if (micDb >= cfg.micSpikeDb) {
        scheduleClip(cfg, tel, "MicReaction", static_cast<double>(cfg.postEventSeconds), 30);
    }
}

void ObsSmartClips::onCpsSample(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, float cps) {
    if (!cfg.clipOnHighCps) return;
    if (cps >= cfg.highCpsThreshold) {
        scheduleClip(cfg, tel, "HighCPS", 2.0, 20);
    }
}

void ObsSmartClips::tick(ObsSmartClipsConfig const& cfg, ObsEncoderSession& encoder) {
    std::optional<PendingClipTrigger> ready;
    ClipNotifyCallback notify;
    ClipThumbnailCallback thumbCb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_pending.has_value()) return;
        if (std::chrono::steady_clock::now() < m_pending->fireAt) return;
        ready = std::move(m_pending);
        m_pending.reset();
        notify = m_notifyCb;
        thumbCb = m_thumbCb;
    }

    if (!encoder.isReplayActive()) return;

    auto meta = ready->meta;
    if (cfg.saveClipThumbnail && !meta.thumbnailPath.empty() && thumbCb) {
        thumbCb(paimon::paths::fromUtf8(meta.thumbnailPath));
    }

    encoder.exportReplayClipAsync(
        paimon::paths::fromUtf8(meta.filePath),
        ready->lookbackSec,
        [meta, notify](bool ok, std::filesystem::path finalPath, double durSec) mutable {
            if (!ok) return;
            std::error_code ec;
            meta.filePath = paimon::paths::toUtf8(finalPath);
            meta.durationSec = durSec;
            meta.fileSizeBytes = std::filesystem::file_size(finalPath, ec);
            writeClipMetadataSidecar(meta);
            log::info("[ObsSmartClips] Saved smart clip: {} ({:.1f}s)", meta.filePath, durSec);
            if (notify) {
                Loader::get()->queueInMainThread([meta, notify]() {
                    notify(meta);
                });
            }
        }
    );
}

void ObsSmartClips::beginRecordingChapters(std::filesystem::path const& recordingPath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_chapterFile = recordingPath;
    m_chapterFile.replace_extension(".chapters.txt");
    m_chapters.clear();
    m_chapters.push_back("00:00:00 Recording Start");
}

void ObsSmartClips::addChapterMarker(std::string const& label, double elapsedSec) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_chapterFile.empty()) return;
    int totalSec = std::max(0, static_cast<int>(elapsedSec));
    int h = totalSec / 3600;
    int m = (totalSec % 3600) / 60;
    int s = totalSec % 60;
    m_chapters.push_back(fmt::format("{:02}:{:02}:{:02} {}", h, m, s, label));
}

void ObsSmartClips::endRecordingChapters() {
    std::filesystem::path path;
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_chapterFile.empty() || m_chapters.size() <= 1) {
            m_chapterFile.clear();
            m_chapters.clear();
            return;
        }
        path = std::move(m_chapterFile);
        lines = std::move(m_chapters);
        m_chapterFile.clear();
        m_chapters.clear();
    }
    std::string text;
    for (auto const& l : lines) {
        text += l;
        text += "\n";
    }
    paimon::file::writeAtomically(path, text);
}

std::vector<ObsClipMetadata> ObsSmartClips::loadSavedClips(std::filesystem::path const& clipsDir) {
    std::vector<ObsClipMetadata> clips;
    std::error_code ec;
    if (!std::filesystem::is_directory(clipsDir, ec)) return clips;

    for (std::filesystem::directory_iterator it(clipsDir, ec), end; !ec && it != end; it.increment(ec)) {
        auto const& entry = *it;
        std::error_code fileEc;
        if (!entry.is_regular_file(fileEc) || fileEc) continue;
        auto ext = entry.path().extension().string();
        if (ext != ".mp4" && ext != ".mkv") continue;

        ObsClipMetadata m;
        m.filePath = paimon::paths::toUtf8(entry.path());
        m.id = entry.path().stem().string();
        m.fileSizeBytes = entry.file_size(fileEc);
        if (fileEc) { m.fileSizeBytes = 0; fileEc.clear(); }
        m.triggerReason = "Clip";

        auto sidecar = entry.path();
        sidecar.replace_extension(".json");
        if (std::filesystem::is_regular_file(sidecar, fileEc) && !fileEc) {
            if (auto txt = geode::utils::file::readString(paimon::paths::toSdkPath(sidecar))) {
                if (auto parsed = matjson::parse(txt.unwrap())) {
                    auto const& o = parsed.unwrap();
                    m.thumbnailPath = paimon::json::stringOr(o["thumbnailPath"]);
                    m.levelName = paimon::json::stringOr(o["levelName"]);
                    m.levelId = paimon::json::integerOr<int>(o["levelId"], 0);
                    m.percent = paimon::json::integerOr<int>(o["percent"], 0);
                    m.bestPercent = paimon::json::integerOr<int>(o["bestPercent"], 0);
                    m.attempt = paimon::json::integerOr<int>(o["attempt"], 0);
                    m.peakCps = paimon::json::floatOr(o["peakCps"], 0.f);
                    m.triggerReason = paimon::json::stringOr(o["triggerReason"], "Clip");
                    m.durationSec = paimon::json::floatOr(o["durationSec"], 0.f);
                    m.createdEpochSec = paimon::json::integerOr<int64_t>(o["createdEpochSec"], 0);
                }
            }
        }
        clips.push_back(std::move(m));
    }

    std::sort(clips.begin(), clips.end(), [](ObsClipMetadata const& a, ObsClipMetadata const& b) {
        if (a.createdEpochSec != b.createdEpochSec) return a.createdEpochSec > b.createdEpochSec;
        return a.id > b.id;
    });
    return clips;
}

bool ObsSmartClips::deleteClip(ObsClipMetadata const& clip) {
    std::error_code ec;
    auto p = paimon::paths::fromUtf8(clip.filePath);
    bool ok = std::filesystem::remove(p, ec);
    auto sidecar = p;
    sidecar.replace_extension(".json");
    std::filesystem::remove(sidecar, ec);
    auto thumb = p;
    thumb.replace_extension(".png");
    std::filesystem::remove(thumb, ec);
    return ok;
}

size_t ObsSmartClips::deleteAllClips(std::filesystem::path const& clipsDir) {
    auto clips = loadSavedClips(clipsDir);
    size_t deleted = 0;
    for (auto const& c : clips) {
        if (deleteClip(c)) ++deleted;
    }
    return deleted;
}

uint64_t ObsSmartClips::totalClipsBytes(std::vector<ObsClipMetadata> const& clips) {
    uint64_t total = 0;
    for (auto const& c : clips) total += c.fileSizeBytes;
    return total;
}

} // namespace paimon::obs
