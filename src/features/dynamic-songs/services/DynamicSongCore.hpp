#pragma once

#include "DynamicSongConfig.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::dynsong::core {

constexpr float kDryCutoffHz = 22000.f;

inline char const* submergePresetId(SubmergePreset preset) {
    switch (preset) {
        case SubmergePreset::Custom:     return "custom";
        case SubmergePreset::Underwater: return "underwater";
        case SubmergePreset::Muffled:    return "muffled";
        case SubmergePreset::Deep:       return "deep";
        case SubmergePreset::Radio:      return "radio";
        case SubmergePreset::Count:      break;
    }
    return "underwater";
}

inline SubmergePreset submergePresetFromId(std::string_view id) {
    for (int i = 0; i < static_cast<int>(SubmergePreset::Count); ++i) {
        auto preset = static_cast<SubmergePreset>(i);
        if (id == core::submergePresetId(preset)) return preset;
    }
    return SubmergePreset::Underwater;
}

inline char const* startModeId(StartMode mode) {
    switch (mode) {
        case StartMode::Random:    return "random";
        case StartMode::Beginning: return "beginning";
        case StartMode::Resume:    return "resume";
        case StartMode::Count:     break;
    }
    return "random";
}

inline StartMode startModeFromId(std::string_view id) {
    for (int i = 0; i < static_cast<int>(StartMode::Count); ++i) {
        auto mode = static_cast<StartMode>(i);
        if (id == core::startModeId(mode)) return mode;
    }
    return StartMode::Random;
}

inline char const* rotationModeId(RotationMode mode) {
    switch (mode) {
        case RotationMode::Rotate: return "rotate";
        case RotationMode::Random: return "random";
        case RotationMode::First:  return "first";
        case RotationMode::Count:  break;
    }
    return "rotate";
}

inline RotationMode rotationModeFromId(std::string_view id) {
    for (int i = 0; i < static_cast<int>(RotationMode::Count); ++i) {
        auto mode = static_cast<RotationMode>(i);
        if (id == core::rotationModeId(mode)) return mode;
    }
    return RotationMode::Rotate;
}

inline SubmergeConfig submergePresetConfig(SubmergePreset preset) {
    SubmergeConfig cfg;
    cfg.preset = preset;

    switch (preset) {
        case SubmergePreset::Underwater:
            cfg.cutoffHz = 520.f;
            cfg.highpassHz = 20.f;
            cfg.duckDb = -5.f;
            cfg.reverbMix = 22.f;
            cfg.pitch = 0.94f;
            break;
        case SubmergePreset::Muffled:
            cfg.cutoffHz = 900.f;
            cfg.highpassHz = 20.f;
            cfg.duckDb = -4.f;
            cfg.reverbMix = 6.f;
            cfg.pitch = 1.f;
            break;
        case SubmergePreset::Deep:
            cfg.cutoffHz = 280.f;
            cfg.highpassHz = 20.f;
            cfg.duckDb = -9.f;
            cfg.reverbMix = 40.f;
            cfg.pitch = 0.87f;
            break;
        case SubmergePreset::Radio:
            cfg.cutoffHz = 2600.f;
            cfg.highpassHz = 500.f;
            cfg.duckDb = -3.f;
            cfg.reverbMix = 4.f;
            cfg.pitch = 1.f;
            break;
        case SubmergePreset::Custom:
        case SubmergePreset::Count:
            break;
    }
    return cfg;
}

inline void normalizeConfig(DynamicSongConfig& cfg) {
    cfg.randomMinPct = std::clamp(cfg.randomMinPct, 0, 90);
    cfg.randomMaxPct = std::clamp(cfg.randomMaxPct, 5, 100);
    if (cfg.randomMaxPct <= cfg.randomMinPct) {
        cfg.randomMaxPct = std::min(100, cfg.randomMinPct + 5);
        if (cfg.randomMaxPct <= cfg.randomMinPct) cfg.randomMinPct = cfg.randomMaxPct - 5;
    }

    cfg.volumePct   = std::clamp(cfg.volumePct, 20, 120);
    cfg.fadeSeconds = std::clamp(cfg.fadeSeconds, 0.05f, 3.0f);

    auto& sub = cfg.submerge;
    sub.cutoffHz       = std::clamp(sub.cutoffHz, 120.f, 6000.f);
    sub.highpassHz     = std::clamp(sub.highpassHz, 20.f, 1600.f);
    sub.duckDb         = std::clamp(sub.duckDb, -24.f, 0.f);
    sub.reverbMix      = std::clamp(sub.reverbMix, 0.f, 100.f);
    sub.pitch          = std::clamp(sub.pitch, 0.5f, 1.5f);
    sub.diveSeconds    = std::clamp(sub.diveSeconds, 0.05f, 4.0f);
    sub.surfaceSeconds = std::clamp(sub.surfaceSeconds, 0.05f, 6.0f);
    sub.holdSeconds    = std::clamp(sub.holdSeconds, 0.1f, 5.0f);
}

inline float wetLevelDb(float percent) {
    if (percent <= 0.01f) return -80.f;
    return std::clamp(20.f * std::log10(percent / 100.f), -80.f, 0.f);
}

inline float glideHz(float dry, float wetHz, float t) {
    if (t <= 0.f) return dry;
    if (t >= 1.f) return wetHz;
    return dry * std::pow(wetHz / dry, t);
}

inline float easeInOutQuad(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return (t < 0.5f) ? (2.f * t * t) : (1.f - std::pow(-2.f * t + 2.f, 2.f) / 2.f);
}

inline std::string fileName(std::string_view path) {
    auto pos = path.find_last_of("/\\");
    return (pos != std::string_view::npos) ? std::string(path.substr(pos + 1)) : std::string(path);
}

inline bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

inline bool sameAudioFile(std::string_view a, std::string_view b, bool caseInsensitive =
#ifdef _WIN32
    true
#else
    false
#endif
) {
    if (a.empty() || b.empty()) return false;
    if (a == b) return true;
    auto baseA = fileName(a);
    auto baseB = fileName(b);
    return caseInsensitive ? equalsIgnoreCaseAscii(baseA, baseB) : (baseA == baseB);
}

inline int resolveLocalLevelKey(std::string_view levelName, int songID, int audioTrack) {
    std::uint32_t hash = 2166136261u;
    auto mixByte = [&](unsigned char b) {
        hash ^= b;
        hash *= 16777619u;
    };
    auto mixInt = [&](int v) {
        auto uv = static_cast<std::uint32_t>(v);
        mixByte(static_cast<unsigned char>(uv & 0xffu));
        mixByte(static_cast<unsigned char>((uv >> 8) & 0xffu));
        mixByte(static_cast<unsigned char>((uv >> 16) & 0xffu));
        mixByte(static_cast<unsigned char>((uv >> 24) & 0xffu));
        mixByte('|');
    };
    for (unsigned char c : levelName) mixByte(c);
    mixByte('|');
    mixInt(songID);
    mixInt(audioTrack);
    return -static_cast<int>((hash & 0x7fffffffu) | 1u);
}

inline std::string popNextRotationSong(
    std::vector<std::string>& queue,
    std::vector<std::string> const& allPaths,
    std::string_view activeSongPath
) {
    if (allPaths.empty()) return "";
    if (allPaths.size() == 1) return allPaths[0];

    std::erase_if(queue, [&](std::string const& cached) {
        return std::none_of(allPaths.begin(), allPaths.end(), [&](std::string const& valid) {
            return sameAudioFile(cached, valid);
        });
    });

    if (queue.empty()) {
        queue = allPaths;
    }

    if (queue.size() > 1 && sameAudioFile(queue.front(), activeSongPath)) {
        std::rotate(queue.begin(), queue.begin() + 1, queue.end());
    }

    std::string next = queue.front();
    queue.erase(queue.begin());
    return next;
}

} // namespace paimon::dynsong::core
