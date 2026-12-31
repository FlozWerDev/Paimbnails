#include "AndroidGraphicsManager.hpp"

#include "../../core/RuntimeLifecycle.hpp"
#include "../../core/Settings.hpp"
#include "../../utils/Localization.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/ui/Notification.hpp>

using namespace geode::prelude;

namespace paimon::android_graphics {

namespace {

struct AtomicBoolResetGuard {
    std::atomic<bool>& flag;
    explicit AtomicBoolResetGuard(std::atomic<bool>& f) : flag(f) {
        flag.store(true, std::memory_order_release);
    }
    ~AtomicBoolResetGuard() {
        flag.store(false, std::memory_order_release);
    }
};

} // namespace

AndroidGraphicsManager& AndroidGraphicsManager::get() {
    static AndroidGraphicsManager instance;
    return instance;
}

void AndroidGraphicsManager::init() {
#if defined(GEODE_IS_ANDROID)
    if (auto* dir = CCDirector::get()) {
        captureAutoDetectedQuality(static_cast<int>(dir->getLoadedTextureQuality()));
    }
    auto const mode = currentMode();
    if (auto* gm = GameManager::sharedState()) {
        gm->m_texQuality = static_cast<int>(mode);
    }
    if (!m_startupApplied.exchange(true, std::memory_order_acq_rel) && mode != QualityMode::Auto) {
        applyCurrentQuality(true);
    }
#endif
}

QualityMode AndroidGraphicsManager::currentMode() const {
#if defined(GEODE_IS_ANDROID)
    return parseQualityMode(paimon::settings::general::androidGraphicsQuality());
#else
    return QualityMode::Auto;
#endif
}

void AndroidGraphicsManager::captureAutoDetectedQuality(int detectedQuality) {
    if (detectedQuality >= 1 && detectedQuality <= 3) {
        int expected = 0;
        m_autoDetectedQuality.compare_exchange_strong(
            expected, detectedQuality, std::memory_order_acq_rel
        );
    }
}

int AndroidGraphicsManager::autoDetectedQuality() const {
    return m_autoDetectedQuality.load(std::memory_order_acquire);
}

int AndroidGraphicsManager::resolveTargetQuality(QualityMode mode) const {
    CCSize frameSize = CCSizeZero;
    if (auto* dir = CCDirector::get()) {
        if (auto* glView = dir->getOpenGLView()) {
            frameSize = glView->getFrameSize();
        }
    }
    return resolveEffectiveQuality(mode, autoDetectedQuality(), frameSize.width, frameSize.height);
}

bool AndroidGraphicsManager::hasUhdAssets() const {
    auto* fu = CCFileUtils::sharedFileUtils();
    if (!fu) return false;
    auto const pngPath = fu->fullPathForFilename("GJ_GameSheet-uhd.png", true);
    auto const plistPath = fu->fullPathForFilename("GJ_GameSheet-uhd.plist", true);
    if (pngPath.empty() || plistPath.empty()) return false;
    return fu->isFileExist(pngPath) && fu->isFileExist(plistPath);
}

void AndroidGraphicsManager::setQualityMode(QualityMode mode, bool triggerReload) {
#if defined(GEODE_IS_ANDROID)
    {
        AtomicBoolResetGuard guard(m_syncingSetting);
        if (auto* mod = Mod::get(); mod && mod->hasSetting("android-graphics-quality")) {
            mod->setSettingValue<std::string>("android-graphics-quality", qualityModeKey(mode));
        }
        paimon::settings::internal::invalidateSettingsCache();
        if (auto* gm = GameManager::sharedState()) {
            gm->m_texQuality = static_cast<int>(mode);
        }
    }
    if (triggerReload) {
        applyCurrentQuality(true);
    }
#else
    (void)mode;
    (void)triggerReload;
#endif
}

void AndroidGraphicsManager::onSettingChanged() {
#if defined(GEODE_IS_ANDROID)
    if (m_syncingSetting.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
        return;
    }
    if (auto* gm = GameManager::sharedState()) {
        gm->m_texQuality = static_cast<int>(currentMode());
    }
    applyCurrentQuality(true);
#endif
}

void AndroidGraphicsManager::applyCurrentQuality(bool allowReload) {
#if defined(GEODE_IS_ANDROID)
    auto* dir = CCDirector::get();
    auto* gm = GameManager::sharedState();
    if (!dir || !gm) return;

    auto const mode = currentMode();
    gm->m_texQuality = static_cast<int>(mode);

    int const target = resolveTargetQuality(mode);
    int const loaded = static_cast<int>(dir->getLoadedTextureQuality());
    float const scale = dir->getContentScaleFactor();

    if (!needsTextureReload(loaded, scale, target)) {
        m_pendingReload.store(false, std::memory_order_release);
        return;
    }
    if (!allowReload) return;

    if (!canReloadTexturesNow(
            PlayLayer::get() != nullptr,
            LevelEditorLayer::get() != nullptr,
            paimon::isRuntimeShuttingDown())) {
        m_pendingReload.store(true, std::memory_order_release);
        if (!paimon::isRuntimeShuttingDown()) {
            Notification::create(
                paimon::loc::tx(
                    "La calidad grafica se aplicara al volver al menu.",
                    "Graphics quality will apply when you return to the menu."
                ),
                NotificationIcon::Info,
                2.5f
            )->show();
        }
        return;
    }

    if (m_reloading.exchange(true, std::memory_order_acq_rel)) return;
    m_pendingReload.store(false, std::memory_order_release);

    Loader::get()->queueInMainThread([target]() {
        auto& mgr = AndroidGraphicsManager::get();
        if (paimon::isRuntimeShuttingDown()) {
            mgr.m_reloading.store(false, std::memory_order_release);
            return;
        }
        auto* d = CCDirector::get();
        auto* g = GameManager::sharedState();
        if (!d || !g) {
            mgr.m_reloading.store(false, std::memory_order_release);
            return;
        }
        if (!canReloadTexturesNow(
                PlayLayer::get() != nullptr,
                LevelEditorLayer::get() != nullptr,
                false)) {
            mgr.m_reloading.store(false, std::memory_order_release);
            mgr.m_pendingReload.store(true, std::memory_order_release);
            return;
        }
        if (auto* fu = CCFileUtils::sharedFileUtils()) {
            fu->purgeCachedEntries();
        }
        d->updateContentScale(static_cast<cocos2d::TextureQuality>(target));
        if (auto* fu = CCFileUtils::sharedFileUtils()) {
            fu->purgeCachedEntries();
        }
        g->reloadAll(false, false, false, false, true);
    });
#else
    (void)allowReload;
#endif
}

void AndroidGraphicsManager::flushPendingReloadIfSafe() {
#if defined(GEODE_IS_ANDROID)
    if (!m_pendingReload.load(std::memory_order_acquire)) return;
    if (!canReloadTexturesNow(
            PlayLayer::get() != nullptr,
            LevelEditorLayer::get() != nullptr,
            paimon::isRuntimeShuttingDown())) {
        return;
    }
    applyCurrentQuality(true);
#endif
}

void AndroidGraphicsManager::onTexturesLoaded() {
    m_reloading.store(false, std::memory_order_release);
}

} // namespace paimon::android_graphics
