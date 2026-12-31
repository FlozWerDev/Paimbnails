#pragma once

// data model for the mashup studio: layered audio clips mixed together by ffmpeg.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace paimon::menumusic {

struct MashupClip {
    std::string id;
    std::string sourcePath;
    std::string title;

    int offsetMs = 0;          // timeline position
    int sourceDurationMs = 0;  // total source length (0 = not probed yet)
    int trimStartMs = 0;       // start inside the source
    int lengthMs = 0;          // used length from trimStartMs (0 = rest of source)

    float volume = 1.0f;         // 0..2
    float pan = 0.0f;            // -1..1
    int fadeInMs = 0;
    int fadeOutMs = 0;
    float speed = 1.0f;          // 0.5..2.0
    float pitchSemitones = 0.f;  // -12..12

    float bassDb = 0.f;          // -12..12
    float trebleDb = 0.f;        // -12..12
    int echoMs = 0;              // 0 = off
    bool reverb = false;
    int lowPassHz = 0;           // 0 = off
    int highPassHz = 0;          // 0 = off

    bool muted = false;
    bool solo = false;
    bool durationEstimated = false;
};

struct MashupProject {
    std::string name = "My Mashup";
    std::vector<MashupClip> clips;
    float masterVolume = 1.0f;
    bool normalize = false;
    int masterFadeInMs = 0;
    int masterFadeOutMs = 0;
};

inline constexpr int kMashupMinClipMs = 100;
inline constexpr int kMashupMaxTimelineMs = 30 * 60 * 1000;
inline constexpr float kMashupMinSpeed = 0.5f;
inline constexpr float kMashupMaxSpeed = 2.0f;

inline void clampMashupClip(MashupClip& clip) {
    clip.offsetMs = std::clamp(clip.offsetMs, 0, kMashupMaxTimelineMs);
    clip.sourceDurationMs = std::max(0, clip.sourceDurationMs);
    clip.trimStartMs = std::max(0, clip.trimStartMs);
    if (clip.sourceDurationMs > 0 && clip.trimStartMs > clip.sourceDurationMs - kMashupMinClipMs) {
        clip.trimStartMs = std::max(0, clip.sourceDurationMs - kMashupMinClipMs);
    }
    clip.lengthMs = std::max(0, clip.lengthMs);
    if (clip.sourceDurationMs > 0 && clip.lengthMs > 0) {
        clip.lengthMs = std::min(clip.lengthMs, std::max(kMashupMinClipMs, clip.sourceDurationMs - clip.trimStartMs));
    }
    clip.volume = std::clamp(clip.volume, 0.0f, 2.0f);
    clip.pan = std::clamp(clip.pan, -1.0f, 1.0f);
    clip.fadeInMs = std::clamp(clip.fadeInMs, 0, 60 * 1000);
    clip.fadeOutMs = std::clamp(clip.fadeOutMs, 0, 60 * 1000);
    clip.speed = std::clamp(clip.speed, kMashupMinSpeed, kMashupMaxSpeed);
    clip.pitchSemitones = std::clamp(clip.pitchSemitones, -12.0f, 12.0f);
    clip.bassDb = std::clamp(clip.bassDb, -12.0f, 12.0f);
    clip.trebleDb = std::clamp(clip.trebleDb, -12.0f, 12.0f);
    clip.echoMs = std::clamp(clip.echoMs, 0, 1000);
    clip.lowPassHz = clip.lowPassHz <= 0 ? 0 : std::clamp(clip.lowPassHz, 200, 20000);
    clip.highPassHz = clip.highPassHz <= 0 ? 0 : std::clamp(clip.highPassHz, 20, 20000);
}

inline void clampMashupProject(MashupProject& project) {
    project.masterVolume = std::clamp(project.masterVolume, 0.0f, 2.0f);
    project.masterFadeInMs = std::clamp(project.masterFadeInMs, 0, 30 * 1000);
    project.masterFadeOutMs = std::clamp(project.masterFadeOutMs, 0, 30 * 1000);
    for (auto& clip : project.clips) clampMashupClip(clip);
}

inline int mashupClipLengthMs(MashupClip const& clip) {
    if (clip.lengthMs > 0) return clip.lengthMs;
    if (clip.sourceDurationMs > clip.trimStartMs) return clip.sourceDurationMs - clip.trimStartMs;
    return 0;
}

inline double mashupClipEffectiveDurationMs(MashupClip const& clip) {
    double const speed = std::clamp(static_cast<double>(clip.speed), 0.25, 4.0);
    return static_cast<double>(std::max(0, mashupClipLengthMs(clip))) / speed;
}

inline bool mashupProjectHasSolo(MashupProject const& project) {
    for (auto const& clip : project.clips) {
        if (clip.solo) return true;
    }
    return false;
}

inline bool mashupClipAudible(MashupClip const& clip, MashupProject const& project) {
    if (clip.muted || clip.sourcePath.empty()) return false;
    if (mashupProjectHasSolo(project) && !clip.solo) return false;
    return mashupClipEffectiveDurationMs(clip) > 0.5;
}

inline double mashupClipEndMs(MashupClip const& clip) {
    return static_cast<double>(std::max(0, clip.offsetMs)) + mashupClipEffectiveDurationMs(clip);
}

inline double mashupProjectDurationMs(MashupProject const& project) {
    double endMs = 0.0;
    for (auto const& clip : project.clips) {
        if (!mashupClipAudible(clip, project)) continue;
        endMs = std::max(endMs, mashupClipEndMs(clip));
    }
    return endMs;
}

inline int mashupActiveClipCount(MashupProject const& project) {
    int count = 0;
    for (auto const& clip : project.clips) {
        if (mashupClipAudible(clip, project)) ++count;
    }
    return count;
}

enum class MashupFxPreset : int {
    Clean = 0,
    Nightcore,
    SlowedReverb,
    BassBoost,
    RadioLoFi,
    Underwater,
    Crisp8Bit,
    Count
};

inline char const* mashupFxPresetName(MashupFxPreset preset) {
    switch (preset) {
        case MashupFxPreset::Nightcore: return "Nightcore";
        case MashupFxPreset::SlowedReverb: return "Slow+Rev";
        case MashupFxPreset::BassBoost: return "BassBoost";
        case MashupFxPreset::RadioLoFi: return "Radio";
        case MashupFxPreset::Underwater: return "Water";
        case MashupFxPreset::Crisp8Bit: return "8-Bit";
        case MashupFxPreset::Clean:
        default: return "Clean";
    }
}

inline void mashupResetClipFx(MashupClip& clip) {
    clip.speed = 1.0f;
    clip.pitchSemitones = 0.0f;
    clip.bassDb = 0.0f;
    clip.trebleDb = 0.0f;
    clip.echoMs = 0;
    clip.reverb = false;
    clip.lowPassHz = 0;
    clip.highPassHz = 0;
}

inline void mashupResetClipMix(MashupClip& clip) {
    clip.volume = 1.0f;
    clip.pan = 0.0f;
    clip.fadeInMs = 0;
    clip.fadeOutMs = 0;
}

inline void mashupApplyFxPreset(MashupClip& clip, MashupFxPreset preset) {
    mashupResetClipFx(clip);
    switch (preset) {
        case MashupFxPreset::Clean:
            break;
        case MashupFxPreset::Nightcore:
            clip.speed = 1.25f;
            clip.pitchSemitones = 3.0f;
            clip.trebleDb = 2.0f;
            break;
        case MashupFxPreset::SlowedReverb:
            clip.speed = 0.85f;
            clip.pitchSemitones = -2.0f;
            clip.reverb = true;
            clip.bassDb = 3.0f;
            break;
        case MashupFxPreset::BassBoost:
            clip.bassDb = 8.0f;
            clip.trebleDb = 1.0f;
            break;
        case MashupFxPreset::RadioLoFi:
            clip.highPassHz = 400;
            clip.lowPassHz = 3500;
            break;
        case MashupFxPreset::Underwater:
            clip.lowPassHz = 900;
            clip.reverb = true;
            break;
        case MashupFxPreset::Crisp8Bit:
            clip.trebleDb = 7.0f;
            clip.highPassHz = 250;
            break;
        default:
            break;
    }
    clampMashupClip(clip);
}

inline bool mashupSplitClipAt(
    MashupClip const& clip,
    int playheadMs,
    std::string const& rightId,
    MashupClip& outLeft,
    MashupClip& outRight
) {
    int const origLen = mashupClipLengthMs(clip);
    if (origLen < 2 * kMashupMinClipMs) return false;
    if (playheadMs <= clip.offsetMs) return false;

    double const speed = std::clamp(static_cast<double>(clip.speed),
        static_cast<double>(kMashupMinSpeed), static_cast<double>(kMashupMaxSpeed));
    int const splitSourceMs = static_cast<int>(std::lround(
        static_cast<double>(playheadMs - clip.offsetMs) * speed));
    if (splitSourceMs < kMashupMinClipMs || origLen - splitSourceMs < kMashupMinClipMs) {
        return false;
    }

    outLeft = clip;
    outLeft.lengthMs = splitSourceMs;
    outLeft.fadeOutMs = 0;

    outRight = clip;
    outRight.id = rightId;
    outRight.offsetMs = playheadMs;
    outRight.trimStartMs = clip.trimStartMs + splitSourceMs;
    outRight.lengthMs = origLen - splitSourceMs;
    outRight.fadeInMs = 0;

    clampMashupClip(outLeft);
    clampMashupClip(outRight);
    return true;
}

inline void mashupAutoSequence(MashupProject& project, int crossfadeMs = 1500) {
    MashupClip* prevClip = nullptr;
    double prevEndMs = 0.0;
    double prevEffMs = 0.0;

    for (auto& clip : project.clips) {
        if (clip.muted || clip.sourcePath.empty()) continue;
        double const curEffMs = mashupClipEffectiveDurationMs(clip);
        if (curEffMs <= 0.5) continue;

        if (!prevClip) {
            clip.offsetMs = 0;
        } else {
            int const maxOverlap = static_cast<int>(std::min(prevEffMs, curEffMs) * 0.30);
            int const overlap = std::clamp(crossfadeMs, 0, std::max(0, maxOverlap));
            double const startMs = std::max(0.0, prevEndMs - static_cast<double>(overlap));
            clip.offsetMs = std::clamp(static_cast<int>(std::lround(startMs)), 0, kMashupMaxTimelineMs);
            if (overlap >= 100) {
                prevClip->fadeOutMs = std::max(prevClip->fadeOutMs, overlap);
                clip.fadeInMs = std::max(clip.fadeInMs, overlap);
            }
        }
        prevClip = &clip;
        prevEffMs = curEffMs;
        prevEndMs = static_cast<double>(clip.offsetMs) + curEffMs;
    }

    clampMashupProject(project);
}

inline void mashupAutoBalance(MashupProject& project) {
    struct Event {
        long long timeMs = 0;
        int delta = 0;
    };
    std::vector<Event> events;
    events.reserve(project.clips.size() * 2);

    for (auto const& clip : project.clips) {
        if (!mashupClipAudible(clip, project)) continue;
        long long const start = std::max(0, clip.offsetMs);
        long long const end = static_cast<long long>(std::lround(mashupClipEndMs(clip)));
        if (end <= start) continue;
        events.push_back({start, +1});
        events.push_back({end, -1});
    }

    std::sort(events.begin(), events.end(), [](Event const& a, Event const& b) {
        if (a.timeMs != b.timeMs) return a.timeMs < b.timeMs;
        return a.delta < b.delta; // end (-1) before start (+1) on ties
    });

    int active = 0;
    int maxOverlap = 0;
    for (auto const& ev : events) {
        active += ev.delta;
        if (active > maxOverlap) maxOverlap = active;
    }

    if (maxOverlap <= 1) {
        for (auto& clip : project.clips) {
            if (!mashupClipAudible(clip, project)) continue;
            clip.volume = 1.0f;
        }
        return;
    }

    float const target = std::clamp(
        std::round((1.0f / std::sqrt(static_cast<float>(maxOverlap))) * 20.0f) / 20.0f,
        0.35f, 1.0f);
    for (auto& clip : project.clips) {
        if (!mashupClipAudible(clip, project)) continue;
        clip.volume = target;
    }
}

inline int mashupSnapOffsetMs(
    MashupProject const& project,
    int movingIndex,
    int rawOffsetMs,
    int playheadMs,
    int gridMs,
    int toleranceMs,
    int* outSnapGuideMs = nullptr
) {
    int const clampedRaw = std::clamp(rawOffsetMs, 0, kMashupMaxTimelineMs);
    if (outSnapGuideMs) *outSnapGuideMs = -1;
    if (toleranceMs <= 0) return clampedRaw;

    long long movingDur = 0;
    if (movingIndex >= 0 && movingIndex < static_cast<int>(project.clips.size())) {
        movingDur = static_cast<long long>(
            std::lround(mashupClipEffectiveDurationMs(project.clips[static_cast<std::size_t>(movingIndex)])));
    }

    std::vector<long long> anchors;
    anchors.reserve(project.clips.size() * 2 + 2);
    anchors.push_back(0);
    if (playheadMs > 0) anchors.push_back(playheadMs);

    for (std::size_t i = 0; i < project.clips.size(); ++i) {
        if (static_cast<int>(i) == movingIndex) continue;
        auto const& other = project.clips[i];
        anchors.push_back(std::max(0, other.offsetMs));
        anchors.push_back(static_cast<long long>(std::lround(mashupClipEndMs(other))));
    }

    bool found = false;
    long long bestDist = static_cast<long long>(toleranceMs) + 1;
    int bestOffset = clampedRaw;
    int bestGuide = -1;

    long long const rawStart = clampedRaw;
    long long const rawEnd = rawStart + movingDur;

    for (long long anchor : anchors) {
        long long const distStart = std::abs(rawStart - anchor);
        if (distStart <= toleranceMs && distStart < bestDist && anchor >= 0 && anchor <= kMashupMaxTimelineMs) {
            bestDist = distStart;
            bestOffset = static_cast<int>(anchor);
            bestGuide = static_cast<int>(anchor);
            found = true;
        }
        if (movingDur > 0) {
            long long const candidateOffset = anchor - movingDur;
            long long const distEnd = std::abs(rawEnd - anchor);
            if (distEnd <= toleranceMs && distEnd < bestDist &&
                candidateOffset >= 0 && candidateOffset <= kMashupMaxTimelineMs) {
                bestDist = distEnd;
                bestOffset = static_cast<int>(candidateOffset);
                bestGuide = static_cast<int>(anchor);
                found = true;
            }
        }
    }

    if (!found && gridMs > 0) {
        long long const snapped = static_cast<long long>(
            std::llround(static_cast<double>(clampedRaw) / static_cast<double>(gridMs))) * gridMs;
        if (snapped >= 0 && snapped <= kMashupMaxTimelineMs && std::abs(snapped - clampedRaw) <= toleranceMs) {
            bestOffset = static_cast<int>(snapped);
            bestGuide = static_cast<int>(snapped);
            found = true;
        }
    }

    if (outSnapGuideMs) *outSnapGuideMs = found ? bestGuide : -1;
    return bestOffset;
}

} // namespace paimon::menumusic
