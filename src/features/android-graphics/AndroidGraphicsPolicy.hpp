#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>

namespace paimon::android_graphics {

enum class QualityMode : int {
    Auto = 0,
    Low = 1,
    Medium = 2,
    High = 3,
};

inline constexpr std::array<QualityMode, 4> kAllModes = {
    QualityMode::Auto,
    QualityMode::Low,
    QualityMode::Medium,
    QualityMode::High,
};

inline QualityMode parseQualityMode(std::string_view raw) {
    auto isSpace = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
    };

    size_t start = 0;
    size_t end = raw.size();
    while (start < end && isSpace(static_cast<unsigned char>(raw[start]))) ++start;
    while (end > start && isSpace(static_cast<unsigned char>(raw[end - 1]))) --end;

    std::string normalized;
    normalized.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        normalized.push_back(static_cast<char>(c));
    }

    if (normalized == "low" || normalized == "1") return QualityMode::Low;
    if (normalized == "medium" || normalized == "med" || normalized == "2") return QualityMode::Medium;
    if (normalized == "high" || normalized == "3") return QualityMode::High;
    return QualityMode::Auto;
}

inline char const* qualityModeKey(QualityMode mode) {
    switch (mode) {
        case QualityMode::Low: return "low";
        case QualityMode::Medium: return "medium";
        case QualityMode::High: return "high";
        case QualityMode::Auto:
        default: return "auto";
    }
}

inline char const* qualityModeDisplayName(QualityMode mode, bool spanish) {
    switch (mode) {
        case QualityMode::Low: return spanish ? "Baja" : "Low";
        case QualityMode::Medium: return spanish ? "Media" : "Medium";
        case QualityMode::High: return spanish ? "Alta" : "High";
        case QualityMode::Auto:
        default: return "Auto";
    }
}

inline QualityMode stepQualityMode(QualityMode current, int delta) {
    constexpr int count = static_cast<int>(kAllModes.size());
    int idx = static_cast<int>(current);
    int next = ((idx + delta) % count + count) % count;
    return static_cast<QualityMode>(next);
}

inline QualityMode modeFromTexQualityInt(int texQuality) {
    switch (texQuality) {
        case 1: return QualityMode::Low;
        case 2: return QualityMode::Medium;
        case 3: return QualityMode::High;
        default: return QualityMode::Auto;
    }
}

inline int resolveEffectiveQuality(
    QualityMode mode,
    int autoDetectedQuality,
    float frameWidthPx,
    float frameHeightPx
) {
    if (mode != QualityMode::Auto) {
        return static_cast<int>(mode);
    }
    if (autoDetectedQuality >= 1 && autoDetectedQuality <= 3) {
        return autoDetectedQuality;
    }
    float const minSide = std::min(frameWidthPx, frameHeightPx);
    if (minSide > 0.f && minSide < 500.f) {
        return 1;
    }
    return 2;
}

inline float contentScaleForQuality(int resolvedQuality) {
    switch (resolvedQuality) {
        case 1: return 1.0f;
        case 2: return 2.0f;
        case 3: return 4.0f;
        default: return 2.0f;
    }
}

inline bool needsTextureReload(
    int currentLoadedQuality,
    float currentContentScale,
    int targetResolvedQuality
) {
    return currentLoadedQuality != targetResolvedQuality
        || std::abs(currentContentScale - contentScaleForQuality(targetResolvedQuality)) > 0.01f;
}

inline bool shouldWarnMissingUhd(QualityMode selectedMode, bool hasUhdAssets) {
    return selectedMode == QualityMode::High && !hasUhdAssets;
}

inline bool canReloadTexturesNow(bool inPlayLayer, bool inEditorLayer, bool shuttingDown) {
    return !inPlayLayer && !inEditorLayer && !shuttingDown;
}

} // namespace paimon::android_graphics
