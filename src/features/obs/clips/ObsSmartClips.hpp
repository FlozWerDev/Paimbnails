#pragma once

#include "../core/ObsConfig.hpp"
#include "../encode/ObsEncoderSession.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace paimon::obs {

struct PendingClipTrigger {
    std::chrono::steady_clock::time_point fireAt{};
    ObsClipMetadata meta;
    double lookbackSec = 30.0;
    int priority = 0;
};

using ClipNotifyCallback = std::function<void(ObsClipMetadata const&)>;
using ClipThumbnailCallback = std::function<void(std::filesystem::path const& destPng)>;

// Event-driven Smart Clips & Verification Auto-Record manager.
class ObsSmartClips {
public:
    void setNotifyCallback(ClipNotifyCallback cb);
    void setThumbnailCallback(ClipThumbnailCallback cb);

    // Trigger clip manually or from GD gameplay / audio events.
    void triggerManual(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel);
    void onNewBest(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, int newPct, bool isPractice = false);
    void onDeath(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, int deathPct, bool isPractice = false);
    void onLevelComplete(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, bool isPractice = false);
    void onCoinCollected(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel);
    void onAudioMeterSample(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, float micDb);
    void onCpsSample(ObsSmartClipsConfig const& cfg, ObsTelemetry const& tel, float cps);

    // Polled on main thread to flush post-event padded clips.
    void tick(ObsSmartClipsConfig const& cfg, ObsEncoderSession& encoder);

    // Chapter markers for long recordings (pause-aware elapsedSec).
    void beginRecordingChapters(std::filesystem::path const& recordingPath);
    void addChapterMarker(std::string const& label, double elapsedSec);
    void endRecordingChapters();

    // Saved clips library
    static std::vector<ObsClipMetadata> loadSavedClips(std::filesystem::path const& clipsDir);
    static bool deleteClip(ObsClipMetadata const& clip);
    static size_t deleteAllClips(std::filesystem::path const& clipsDir);
    static uint64_t totalClipsBytes(std::vector<ObsClipMetadata> const& clips);

private:
    void scheduleClip(
        ObsSmartClipsConfig const& cfg,
        ObsTelemetry const& tel,
        std::string const& reason,
        double postDelaySec,
        int priority,
        int pctOverride = -1
    );

    std::mutex m_mutex;
    std::optional<PendingClipTrigger> m_pending;
    std::chrono::steady_clock::time_point m_lastClipTime{};
    bool m_hasLastClip = false;

    std::filesystem::path m_chapterFile;
    std::vector<std::string> m_chapters;

    ClipNotifyCallback m_notifyCb;
    ClipThumbnailCallback m_thumbCb;
};

} // namespace paimon::obs
