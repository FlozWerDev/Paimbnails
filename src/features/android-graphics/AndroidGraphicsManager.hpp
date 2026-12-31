#pragma once

#include "AndroidGraphicsPolicy.hpp"
#include <atomic>

namespace paimon::android_graphics {

class AndroidGraphicsManager {
public:
    static AndroidGraphicsManager& get();

    void init();

    QualityMode currentMode() const;
    void captureAutoDetectedQuality(int detectedQuality);
    int autoDetectedQuality() const;
    int resolveTargetQuality(QualityMode mode) const;
    bool hasUhdAssets() const;

    void setQualityMode(QualityMode mode, bool triggerReload = true);
    void onSettingChanged();
    void applyCurrentQuality(bool allowReload = true);
    void flushPendingReloadIfSafe();
    void onTexturesLoaded();

private:
    AndroidGraphicsManager() = default;

    std::atomic<int> m_autoDetectedQuality{0};
    std::atomic<bool> m_syncingSetting{false};
    std::atomic<bool> m_pendingReload{false};
    std::atomic<bool> m_reloading{false};
    std::atomic<bool> m_startupApplied{false};
};

} // namespace paimon::android_graphics
