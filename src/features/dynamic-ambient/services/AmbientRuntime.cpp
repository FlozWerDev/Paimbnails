#include "AmbientRuntime.hpp"
#include "AmbientAnalyzer.hpp"
#include "AmbientConfig.hpp"
#include "AmbientDecorator.hpp"
#include "../../liquid-glass/services/GlassRuntime.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include <Geode/loader/GameEvent.hpp>
#include <Geode/ui/WindowResizeEvent.hpp>

using namespace geode::prelude;

namespace paimon::ambient {
namespace {

class AmbientTicker : public CCObject {
public:
    void update(float dt) override {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!AmbientRuntime::get().active()) return;
        AmbientAnalyzer::get().advanceFrame(dt);
        m_watchAccum += dt;
        if (m_watchAccum < 0.1f) return;
        m_watchAccum = 0.f;
        watchPopups();
    }
private:
    float m_watchAccum = 0.f;
};

// Same late priority tier as GlassTicker so popups opened this frame are caught before draw.
constexpr int kWatcherPriority = 1001;

geode::Ref<AmbientTicker>& s_ambientTicker = *new geode::Ref<AmbientTicker>();

void startTicker() {
    if (s_ambientTicker || paimon::isRuntimeShuttingDown()) return;
    auto* scheduler = CCScheduler::get();
    if (!scheduler) return;
    auto* object = new AmbientTicker();
    object->autorelease();
    s_ambientTicker = object;
    scheduler->scheduleUpdateForTarget(s_ambientTicker.data(), kWatcherPriority, false);
}

void stopTicker() {
    if (!s_ambientTicker) return;
    if (auto* scheduler = CCScheduler::get()) {
        scheduler->unscheduleUpdateForTarget(s_ambientTicker.data());
    }
    (void)s_ambientTicker.take();
}

} // namespace

void shutdownTicker() {
    stopTicker();
}

AmbientRuntime& AmbientRuntime::get() {
    static auto* instance = new AmbientRuntime();
    return *instance;
}

void AmbientRuntime::ensureLoaded() {
    if (!m_loaded) reload();
}

void AmbientRuntime::reload() {
    bool const first = !m_loaded;
    m_loaded = true;
    m_settings = loadSettings();
    // Enforce mutual exclusion: Dynamic Ambient cannot stay active with Liquid Glass on.
    if (m_settings.enabled && isBlockedByGlass()) {
        m_settings.enabled = false;
        saveSettings(m_settings);
    }
    ++m_revision;
    if (first) {
        startTicker();
        m_resizeListener = WindowResizeEvent().listen([](CCSize const&) {
            if (paimon::isRuntimeShuttingDown() || !AmbientRuntime::get().active()) return;
            Loader::get()->queueInMainThread([] {
                if (paimon::isRuntimeShuttingDown()) return;
                decorateRunningScene();
            });
        });
    }
}

AmbientSettings const& AmbientRuntime::settings() {
    ensureLoaded();
    return m_settings;
}

bool AmbientRuntime::isBlockedByGlass() const {
    return paimon::glass::GlassRuntime::get().active();
}

bool AmbientRuntime::active() {
    ensureLoaded();
    return m_settings.enabled && !isBlockedByGlass();
}

bool AmbientRuntime::allows(AmbientScope scope) {
    if (!active()) return false;
    switch (scope) {
        case AmbientScope::Buttons: return m_settings.affectButtons;
        case AmbientScope::Panels:  return m_settings.affectPanels;
        case AmbientScope::Assets:  return m_settings.affectAssets;
        case AmbientScope::Always:  return true;
    }
    return false;
}

bool AmbientRuntime::setEnabled(bool enabled) {
    ensureLoaded();
    if (enabled && isBlockedByGlass()) {
        return false;
    }
    m_settings.enabled = enabled;
    saveSettings(m_settings);
    ++m_revision;
    if (enabled) decorateRunningScene();
    return true;
}

void AmbientRuntime::forceDisable() {
    ensureLoaded();
    if (!m_settings.enabled) return;
    m_settings.enabled = false;
    saveSettings(m_settings);
    ++m_revision;
}

} // namespace paimon::ambient

$on_game(Loaded) {
    (void)paimon::ambient::AmbientRuntime::get().settings();
}

$on_game(Exiting) {
    paimon::ambient::shutdownTicker();
}
