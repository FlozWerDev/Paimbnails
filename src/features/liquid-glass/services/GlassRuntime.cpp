#include "GlassRuntime.hpp"
#include "GlassCapture.hpp"
#include "GlassConfig.hpp"
#include "GlassDecorator.hpp"
#include "../../dynamic-ambient/services/AmbientRuntime.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/Settings.hpp"

#include <Geode/loader/GameEvent.hpp>
#include <Geode/ui/WindowResizeEvent.hpp>

using namespace geode::prelude;

namespace paimon::glass {
namespace {

// frees idle copies once per second. Nothing in the material runs per
// frame unless a plate is actually drawn, apart from the popup watcher:
// a look at the running scene's direct children.
class GlassTicker : public CCObject {
public:
    void tick(float) {
        if (paimon::isRuntimeShuttingDown()) return;
        GlassCapture::get().trimIdle();
        GlassRuntime::get().refreshMotion();
    }

    // runs inside the scheduler, so before the scene is visited and drawn.
    void update(float dt) override {
        if (paimon::isRuntimeShuttingDown()) return;
        m_watchAccum += dt;
        if (m_watchAccum < 0.05f) return;
        m_watchAccum = 0.f;
        watchPopups();
    }
private:
    float m_watchAccum = 0.f;
};

// after the other update targets, so popups they open this frame count.
constexpr int kWatcherPriority = 1000;

geode::Ref<GlassTicker>& s_glassTicker = *new geode::Ref<GlassTicker>();

void startTicker() {
    if (s_glassTicker || paimon::isRuntimeShuttingDown()) return;
    auto* scheduler = CCScheduler::get();
    if (!scheduler) return;
    auto* object = new GlassTicker();
    object->autorelease();
    s_glassTicker = object;
    scheduler->scheduleSelector(
        schedule_selector(GlassTicker::tick), s_glassTicker.data(), 1.f, false);
    scheduler->scheduleUpdateForTarget(s_glassTicker.data(), kWatcherPriority, false);
}

void stopTicker() {
    if (!s_glassTicker) return;
    if (auto* scheduler = CCScheduler::get()) {
        scheduler->unscheduleSelector(
            schedule_selector(GlassTicker::tick), s_glassTicker.data());
        scheduler->unscheduleUpdateForTarget(s_glassTicker.data());
    }
    (void)s_glassTicker.take();
}

} // namespace

void shutdownTicker() {
    stopTicker();
}

GlassRuntime& GlassRuntime::get() {
    static auto* instance = new GlassRuntime();
    return *instance;
}

void GlassRuntime::ensureLoaded() {
    if (!m_loaded) reload();
}

void GlassRuntime::reload() {
    bool const first = !m_loaded;
    m_loaded = true;
    m_settings = loadSettings();
    m_tier = resolveTier(m_settings, isMobilePlatform());
    if (m_tier != GlassTier::Off) {
        paimon::ambient::AmbientRuntime::get().forceDisable();
    }
    m_profile = profileFor(m_tier);
    ++m_revision;
    refreshMotion();
    GlassCapture::get().setProfile(m_profile, blurSpreadFor(m_settings.blur));
    if (first) {
        startTicker();
        // 2.2091 popups can rebuild their content on resize; plates are
        // children of the old background, so decorate the new one.
        m_resizeListener = WindowResizeEvent().listen([](CCSize const&) {
            if (paimon::isRuntimeShuttingDown() || !GlassRuntime::get().active()) return;
            Loader::get()->queueInMainThread([] {
                if (paimon::isRuntimeShuttingDown()) return;
                decorateRunningScene();
            });
        });
    }
}

GlassSettings const& GlassRuntime::settings() {
    ensureLoaded();
    return m_settings;
}

GlassTier GlassRuntime::tier() {
    ensureLoaded();
    return m_tier;
}

GlassProfile const& GlassRuntime::profile() {
    ensureLoaded();
    return m_profile;
}

void GlassRuntime::refreshMotion() {
    m_reducedMotion = paimon::settings::smoothui::reducedMotion();
    m_transparentRows = Mod::get()->getSavedValue<bool>("transparent-list-mode", false);
}

bool GlassRuntime::allows(GlassScope scope) {
    ensureLoaded();
    if (m_tier == GlassTier::Off) return false;
    switch (scope) {
        case GlassScope::Popups: return m_settings.popups;
        case GlassScope::Buttons: return m_settings.buttons;
        case GlassScope::Always: return true;
    }
    return false;
}

} // namespace paimon::glass

// start the ticker (and the popup watcher) even if the first popup shown
// has a native show() and no ButtonSprite has loaded the settings yet.
$on_game(Loaded) {
    (void)paimon::glass::GlassRuntime::get().settings();
}

$on_game(Exiting) {
    paimon::glass::shutdownTicker();
}
