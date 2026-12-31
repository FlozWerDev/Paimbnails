#pragma once

// async ffmpeg probing + mixing for mashups. workers live in ThreadTracker;
// every callback returns on the main thread, guarded by the shutdown flag.

#include "MashupMixPlan.hpp"

#include <Geode/Geode.hpp>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace paimon::menumusic {

struct MashupProbeResult {
    bool ok = false;
    int durationMs = 0;
    std::string error;
};

using MashupProbeCallback = std::function<void(MashupProbeResult)>;

struct MashupRenderProgress {
    float percent = 0.f;
    std::string message;
};

struct MashupRenderResult {
    bool success = false;
    bool cancelled = false;
    std::string outputPath;
    std::string error;
    int exitCode = 0;
};

using MashupProgressCallback = std::function<void(MashupRenderProgress)>;
using MashupCompleteCallback = std::function<void(MashupRenderResult)>;

class MashupRenderHandle {
public:
    void cancel() { m_cancel->store(true, std::memory_order_release); }
    bool isCancelled() const { return m_cancel->load(std::memory_order_acquire); }
    std::shared_ptr<std::atomic<bool>> flag() const { return m_cancel; }

private:
    std::shared_ptr<std::atomic<bool>> m_cancel = std::make_shared<std::atomic<bool>>(false);
};

bool mashupPlatformSupportsFfmpeg();
std::filesystem::path mashupResolveFfmpeg();

// resolves the folder where Geometry Dash keeps downloaded custom songs.
std::filesystem::path mashupGdMusicDir();
std::filesystem::path mashupPreviewDir();

// normalized positive song id or empty when invalid.
std::string mashupValidateSongId(std::string const& text);
std::string mashupFindFreeGdSongId();

void mashupProbeDurationAsync(std::filesystem::path const& audioPath, MashupProbeCallback onComplete);

std::shared_ptr<MashupRenderHandle> mashupRenderAsync(
    MashupProject project,
    std::filesystem::path const& outputPath,
    MashupFormat format,
    int bitrateKbps,
    MashupProgressCallback onProgress,
    MashupCompleteCallback onComplete);

} // namespace paimon::menumusic
