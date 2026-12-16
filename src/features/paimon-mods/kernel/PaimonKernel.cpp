#include "PaimonKernel.hpp"
#include "PaimonAssetResolver.hpp"
#include "StarterMods.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../layers/PaimonHubLayer.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/BoundedFileRead.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../pet/services/PetManager.hpp"
#include "../../../blur/BlurSystem.hpp"
#include "../../../blur/PaiblurNode.hpp"
#include "../../../framework/EventBus.hpp"
#include "../../../framework/ModEvents.hpp"
#include "../../menu-music/services/MenuMusicPlayer.hpp"
#include "../../thumbnails/services/LevelColors.hpp"
#include "../../thumbnails/services/LocalThumbs.hpp"
#include "../../thumbnails/services/ThumbnailLoader.hpp"

#include <Geode/binding/CreatorLayer.hpp>
#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GJGarageLayer.hpp>
#include <Geode/binding/LevelSearchLayer.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>
#include <Geode/binding/LevelSelectLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include <Geode/binding/MenuLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/utils/general.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <exception>
#include <mutex>

using namespace geode::prelude;

namespace paimon::mods {

namespace {

using paimon::loc::tx;

class KernelTicker final : public CCObject {
public:
    void onTick(float dt) {
        if (paimon::isRuntimeShuttingDown()) return;
        PaimonKernel::get().onFrameTick(dt);
    }
};

KernelTicker* s_ticker = nullptr;

CCPoint anchorPosition(std::string const& anchor, CCSize const& win, int slotIndex, float spacing = 15.f) {
    float padX = 14.f;
    float padY = 16.f + static_cast<float>(slotIndex) * spacing;
    if (anchor == "top-center")    return {win.width * 0.5f, win.height - padY};
    if (anchor == "top-right")     return {win.width - padX, win.height - padY};
    if (anchor == "bottom-left")   return {padX, padY};
    if (anchor == "bottom-center") return {win.width * 0.5f, padY};
    if (anchor == "bottom-right")  return {win.width - padX, padY};
    return {padX, win.height - padY};
}

CCPoint anchorAlign(std::string const& anchor) {
    if (anchor == "top-center" || anchor == "bottom-center") return {0.5f, 0.5f};
    if (anchor == "top-right" || anchor == "bottom-right")   return {1.0f, 0.5f};
    return {0.0f, 0.5f};
}

} // namespace

PaimonKernel& PaimonKernel::get() {
    static auto* inst = new PaimonKernel();
    return *inst;
}

std::filesystem::path PaimonKernel::modsDirectory() const {
    auto dir = paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "paimon-mods";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

bool PaimonKernel::isKernelModuleEnabled() const {
    return paimon::modules::isEnabled(kModuleId);
}

void PaimonKernel::ensureTickerStarted() {
    if (s_ticker) return;
    s_ticker = new KernelTicker();
    if (auto* sched = CCDirector::get()->getScheduler()) {
        sched->scheduleSelector(schedule_selector(KernelTicker::onTick), s_ticker, 0.f, false);
    }
}

void PaimonKernel::boot() {
    if (m_booted || m_shuttingDown) return;
    m_booted = true;

    // While loading, installFromDocument must not rewrite state.json: doing so used to
    // overwrite the saved enabled flags/settings/persist data before they were read.
    m_loadingDisk = true;
    for (auto& tmpl : getStarterModTemplates(paimon::loc::isSpanish())) {
        installFromDocument(std::move(tmpl), false, "", true);
    }
    loadDiskState();
    m_loadingDisk = false;

    ensureTickerStarted();
    subscribeEcosystemEvents();
    recomputeEventMask();
    if (isKernelModuleEnabled()) {
        for (size_t i = 0; i < m_mods.size(); ++i) {
            auto& m = *m_mods[i];
            if (m.enabled && !m.isQuarantined && m.vm && !m.vm->isFaulted()) {
                safeDispatch(m, {EVT_MOD_LOADED, "", 0.0, {}});
            }
        }
    }
    log::info("[PaimonKernel] Booted with {} mods ({} enabled)", m_mods.size(), enabledCount());
}

void PaimonKernel::shutdown() {
    m_shuttingDown = true;
    m_activeEventMask.store(0, std::memory_order_relaxed);
    if (s_ticker) {
        if (auto* dir = CCDirector::get()) {
            if (auto* sched = dir->getScheduler()) {
                sched->unscheduleSelector(schedule_selector(KernelTicker::onTick), s_ticker);
                sched->setTimeScale(1.f);
            }
            if (auto* scene = dir->getRunningScene()) {
                scene->setScale(1.f);
                scene->setPosition({0.f, 0.f});
            }
        }
    }
    m_stateStack.clearAll();
    applyAudioMix();
    saveDiskState();
    m_hudSpecs.clear();
    m_hudBars.clear();
    m_menuButtons.clear();
    m_spawnedAssets.clear();
    m_sceneLabels.clear();
    m_modifiedNodes.clear();
    m_countdowns.clear();
    m_typewriters.clear();
    m_blurs.clear();
    m_mouseTrails.clear();
    m_musicFades.clear();
    m_globals.clear();
    if (m_busSubscribed) {
        paimon::EventBus::get().unsubscribe(m_thumbBusHandle);
        if (m_musicListenerToken) paimon::menumusic::MenuMusicPlayer::get().removeListener(m_musicListenerToken);
        m_busSubscribed = false;
    }
    clearCustomAssetTextureCache();
    m_fxOverlay.reset();
    m_tryBanner.reset();
    m_activePlayLayer = nullptr;
    m_activeLayerNode.reset();
}

InstalledModEntry* PaimonKernel::findModMut(std::string const& modId) {
    for (auto& m : m_mods) {
        if (m->id == modId) return m.get();
    }
    return nullptr;
}

InstalledModEntry const* PaimonKernel::findMod(std::string const& modId) const {
    for (auto const& m : m_mods) {
        if (m->id == modId) return m.get();
    }
    return nullptr;
}

InstalledModEntry const* PaimonKernel::findByStoreId(std::string const& storeId) const {
    if (storeId.empty()) return nullptr;
    for (auto const& m : m_mods) {
        if (m->storeId == storeId) return m.get();
    }
    return nullptr;
}

std::vector<InstalledModEntry const*> PaimonKernel::listMods() const {
    std::vector<InstalledModEntry const*> out;
    out.reserve(m_mods.size());
    for (auto const& m : m_mods) out.push_back(m.get());
    return out;
}

size_t PaimonKernel::enabledCount() const {
    size_t c = 0;
    for (auto const& m : m_mods) {
        if (m->enabled && !m->isQuarantined) ++c;
    }
    return c;
}

bool PaimonKernel::isSafeModeActive() const {
    if (!isKernelModuleEnabled()) return false;
    if (m_stateStack.composite().safeModeActive) return true;
    for (auto const& m : m_mods) {
        if (m->enabled && !m->isQuarantined && m->requiresSafeMode) return true;
    }
    return false;
}

void PaimonKernel::recomputeEventMask() {
    if (!isKernelModuleEnabled()) {
        m_activeEventMask.store(0, std::memory_order_relaxed);
        return;
    }
    uint64_t mask = 0;
    for (auto const& m : m_mods) {
        if (m->enabled && !m->isQuarantined && m->vm && !m->vm->isFaulted()) {
            mask |= m->vm->program().subscribedEvents;
        }
    }
    m_activeEventMask.store(mask, std::memory_order_relaxed);
}

void PaimonKernel::applyAudioMix() {
    auto* eng = FMODAudioEngine::sharedEngine();
    if (!eng) return;
    auto eff = m_stateStack.composite();
    bool hasMix = eff.musicVolume.has_value() || eff.sfxVolume.has_value() || eff.musicPitch.has_value();

    if (hasMix && !m_hasAudioBaseline) {
        m_baselineMusicVol = eng->getBackgroundMusicVolume();
        m_baselineSfxVol = eng->m_sfxVolume;
        m_hasAudioBaseline = true;
    }

    if (eff.musicVolume.has_value()) {
        eng->setBackgroundMusicVolume(*eff.musicVolume);
    } else if (m_hasAudioBaseline) {
        eng->setBackgroundMusicVolume(m_baselineMusicVol);
    }

    if (eff.sfxVolume.has_value()) {
        eng->setEffectsVolume(*eff.sfxVolume);
    } else if (m_hasAudioBaseline) {
        eng->setEffectsVolume(m_baselineSfxVol);
    }

    if (eng->m_backgroundMusicChannel) {
        eng->m_backgroundMusicChannel->setPitch(eff.musicPitch.value_or(1.f));
    }

    if (!hasMix) {
        m_hasAudioBaseline = false;
    }
}

void PaimonKernel::rollbackModResources(std::string const& modId) {
    m_stateStack.removeMod(modId);

    for (auto& h : m_hudSpecs) {
        if (h.modId == modId) {
            if (auto node = h.node.lock()) node->removeFromParent();
        }
    }
    m_hudSpecs.erase(
        std::remove_if(m_hudSpecs.begin(), m_hudSpecs.end(),
            [&](HudSpec const& h) { return h.modId == modId; }),
        m_hudSpecs.end());

    for (auto& b : m_hudBars) {
        if (b.modId == modId) {
            if (auto node = b.rootNode.lock()) node->removeFromParent();
        }
    }
    m_hudBars.erase(
        std::remove_if(m_hudBars.begin(), m_hudBars.end(),
            [&](HudBarSpec const& b) { return b.modId == modId; }),
        m_hudBars.end());

    for (auto& b : m_menuButtons) {
        if (b.modId == modId) {
            if (auto node = b.node.lock()) node->removeFromParent();
        }
    }
    m_menuButtons.erase(
        std::remove_if(m_menuButtons.begin(), m_menuButtons.end(),
            [&](MenuButtonSpec const& b) { return b.modId == modId; }),
        m_menuButtons.end());

    for (auto& a : m_spawnedAssets) {
        if (a.modId == modId) {
            if (auto node = a.hostNode.lock()) node->removeFromParent();
        }
    }
    m_spawnedAssets.erase(
        std::remove_if(m_spawnedAssets.begin(), m_spawnedAssets.end(),
            [&](SpawnedAssetEntry const& a) { return a.modId == modId; }),
        m_spawnedAssets.end());

    for (auto& sl : m_sceneLabels) {
        if (sl.modId == modId) {
            if (auto node = sl.node.lock()) node->removeFromParent();
        }
    }
    m_sceneLabels.erase(
        std::remove_if(m_sceneLabels.begin(), m_sceneLabels.end(),
            [&](SceneLabelEntry const& sl) { return sl.modId == modId; }),
        m_sceneLabels.end());

    for (auto& mn : m_modifiedNodes) {
        if (mn.modId == modId) {
            restoreModifiedNode(mn);
        }
    }
    m_modifiedNodes.erase(
        std::remove_if(m_modifiedNodes.begin(), m_modifiedNodes.end(),
            [&](ModifiedNodeBackup const& mn) { return mn.modId == modId; }),
        m_modifiedNodes.end());

    auto dropOwned = [&](auto& vec) {
        for (auto& e : vec) {
            if (e.modId == modId) {
                if (auto n = e.node.lock()) n->removeFromParent();
            }
        }
        vec.erase(std::remove_if(vec.begin(), vec.end(), [&](auto const& e) { return e.modId == modId; }), vec.end());
    };
    dropOwned(m_countdowns);
    dropOwned(m_typewriters);
    m_blurs.erase(std::remove_if(m_blurs.begin(), m_blurs.end(), [&](BlurSpec const& b) {
        if (b.modId != modId) return false;
        if (auto n = b.node.lock()) n->removeFromParent();
        return true;
    }), m_blurs.end());
    applyBlurOverlay();
    m_mouseTrails.erase(std::remove_if(m_mouseTrails.begin(), m_mouseTrails.end(),
        [&](MouseTrailSpec const& t) { return t.modId == modId; }), m_mouseTrails.end());
    m_musicFades.erase(std::remove_if(m_musicFades.begin(), m_musicFades.end(),
        [&](MusicFadeSpec const& f) { return f.modId == modId; }), m_musicFades.end());
    if (m_letterboxOwner == modId) {
        if (auto lb = m_letterbox.lock()) lb->removeFromParent();
        m_letterbox.reset();
        m_letterboxOwner.clear();
    }

    auto eff = m_stateStack.composite();
    if (auto* dir = CCDirector::get()) {
        if (auto* sched = dir->getScheduler(); sched && m_ownsTimeScale) {
            sched->setTimeScale(eff.timeScale);
            if (std::fabs(eff.timeScale - 1.f) < 0.001f) m_ownsTimeScale = false;
        }
        if (auto* scene = dir->getRunningScene(); scene && m_ownsSceneTransform) {
            if (!eff.cameraZoom) scene->setScale(1.f);
            if (!eff.cameraShake) scene->setPosition({0.f, 0.f});
            if (!eff.cameraZoom && !eff.cameraShake) m_ownsSceneTransform = false;
        }
    }
    applyAudioMix();

    if (auto* pl = m_activePlayLayer.get()) {
        if (pl->m_player1) {
            pl->m_player1->setScale(eff.playerScale);
            if (!eff.playerTint) pl->m_player1->setColor({255, 255, 255});
            if (!eff.playerOpacity) pl->m_player1->setOpacity(255);
        }
        if (pl->m_percentageLabel) {
            if (!eff.hasHudOpacity) pl->m_percentageLabel->setOpacity(255);
            if (!eff.rainbowHud || !eff.rainbowHud->enabled) pl->m_percentageLabel->setColor({255, 255, 255});
        }
    }
}

KernelOpResult PaimonKernel::installFromDocument(
    PmodDocument doc, bool enableNow, std::string const& storeId, bool isBuiltIn,
    std::string const& localFile) {
    KernelOpResult res;
    doc.manifest.id = sanitizeModId(doc.manifest.id);
    if (doc.manifest.id.empty()) {
        res.error = tx("ID de mod invalido", "Invalid mod ID");
        return res;
    }

    auto compiled = compilePmod(doc);
    if (!compiled.ok) {
        res.error = compiled.error;
        return res;
    }

    auto* existing = findModMut(doc.manifest.id);
    if (existing && existing->vm && existing->vm->isRunning()) {
        res.error = tx("El mod se esta ejecutando ahora mismo; intentalo de nuevo.", "The mod is currently running; please try again.");
        return res;
    }
    std::map<std::string, std::string> prevSettings;
    std::map<std::string, std::string> prevPersist;
    if (existing) {
        if (existing->vm) {
            prevSettings = existing->vm->allSettings();
            prevPersist = existing->vm->persistMap();
        }
        rollbackModResources(existing->id);
        existing->document = std::move(doc);
        if (!storeId.empty()) existing->storeId = storeId;
        existing->isBuiltIn = isBuiltIn && existing->isBuiltIn;
        existing->isEphemeral = false;
        existing->capabilities = compiled.program.capabilities;
        existing->isFairPlay = compiled.program.isFairPlay;
        existing->requiresSafeMode = compiled.program.requiresSafeMode;
        existing->vm = std::make_unique<PaiVMInstance>(std::move(compiled.program));
        for (auto const& [k, v] : prevSettings) existing->vm->setSettingValue(k, v);
        existing->vm->loadPersistMap(prevPersist);
        existing->enabled = enableNow && !existing->isQuarantined;
    } else {
        auto entry = std::make_unique<InstalledModEntry>();
        entry->id = doc.manifest.id;
        entry->storeId = storeId;
        entry->localFile = localFile.empty() ? (entry->id + ".pmod") : localFile;
        entry->document = std::move(doc);
        entry->isBuiltIn = isBuiltIn;
        entry->capabilities = compiled.program.capabilities;
        entry->isFairPlay = compiled.program.isFairPlay;
        entry->requiresSafeMode = compiled.program.requiresSafeMode;
        entry->vm = std::make_unique<PaiVMInstance>(std::move(compiled.program));
        entry->enabled = enableNow;
        existing = entry.get();
        m_mods.push_back(std::move(entry));
    }

    if (!isBuiltIn && !m_loadingDisk) persistSingleMod(*existing);

    recomputeEventMask();
    if (existing->enabled && isKernelModuleEnabled()) {
        ensureTickerStarted();
        std::string idCopy = existing->id;
        safeDispatch(*existing, {EVT_MOD_LOADED, "", 0.0, {}});
        if (auto* again = findModMut(idCopy); again && m_currentScreen == "MenuLayer") {
            safeDispatch(*again, {EVT_MENU_OPENED, "", 0.0, {}});
        }
        if (auto* again = findModMut(idCopy)) {
            safeDispatch(*again, {EVT_SCENE_CHANGED, m_currentScreen, 0.0, {}});
        }
        existing = findModMut(idCopy);
        if (!existing) {
            res.error = tx("El mod se elimino durante la carga", "The mod was removed while loading");
            return res;
        }
    }
    if (!isBuiltIn && !m_loadingDisk) saveDiskState();

    res.ok = true;
    res.modId = existing->id;
    return res;
}

KernelOpResult PaimonKernel::installFromJson(
    std::string_view jsonText, bool enableNow, std::string const& storeId) {
    auto parsed = parsePmodJson(jsonText);
    if (!parsed.ok) return {false, parsed.error, ""};
    return installFromDocument(std::move(parsed.doc), enableNow, storeId, false);
}

KernelOpResult PaimonKernel::importLocalFile(std::filesystem::path const& path, bool enableNow) {
    auto bytes = paimon::file::readBytes(path, AstLimits::kMaxSourceBytes);
    if (bytes.empty()) {
        return {false, tx("No se pudo leer el archivo .pmod (limite 512KB).", "Could not read .pmod file (512KB limit)."), ""};
    }
    std::string text(reinterpret_cast<char const*>(bytes.data()), bytes.size());
    return installFromJson(text, enableNow, "");
}

KernelOpResult PaimonKernel::exportToFile(std::string const& modId, std::filesystem::path const& destPath) const {
    auto const* entry = findMod(modId);
    if (!entry) return {false, tx("Mod no encontrado", "Mod not found"), modId};
    std::string payload = serializePmodJson(entry->document, true);
    if (!paimon::file::writeAtomically(destPath, payload)) {
        return {false, tx("No se pudo escribir el archivo .pmod", "Could not write .pmod file"), modId};
    }
    return {true, "", modId};
}

KernelOpResult PaimonKernel::hotReload(PmodDocument doc) {
    auto id = sanitizeModId(doc.manifest.id);
    bool wasEnabled = true;
    std::string storeId;
    if (auto const* existing = findMod(id)) {
        wasEnabled = existing->enabled;
        storeId = existing->storeId;
    }
    return installFromDocument(std::move(doc), wasEnabled, storeId, false);
}

KernelOpResult PaimonKernel::setEnabled(std::string const& modId, bool enabled) {
    auto* entry = findModMut(modId);
    if (!entry) return {false, tx("Mod no encontrado", "Mod not found"), modId};
    if (enabled && entry->isQuarantined) {
        return {false, tx("Este mod esta en cuarentena por seguridad.", "This mod is quarantined for safety."), modId};
    }
    if (entry->enabled == enabled) return {true, "", modId};

    entry->enabled = enabled;
    if (!enabled) {
        rollbackModResources(modId);
    } else if (entry->vm) {
        entry->vm->clearFault();
        ensureTickerStarted();
        if (isKernelModuleEnabled()) {
            safeDispatch(*entry, {EVT_MOD_LOADED, "", 0.0, {}});
            if (m_currentScreen == "MenuLayer") safeDispatch(*entry, {EVT_MENU_OPENED, "", 0.0, {}});
            safeDispatch(*entry, {EVT_SCENE_CHANGED, m_currentScreen, 0.0, {}});
        }
    }
    recomputeEventMask();
    saveDiskState();
    return {true, "", modId};
}

KernelOpResult PaimonKernel::uninstall(std::string const& modId) {
    auto it = std::find_if(m_mods.begin(), m_mods.end(),
        [&](auto const& m) { return m->id == modId; });
    if (it == m_mods.end()) return {false, tx("Mod no encontrado", "Mod not found"), modId};
    if ((*it)->vm && (*it)->vm->isRunning()) return {false, tx("El mod se esta ejecutando ahora mismo", "The mod is currently running"), modId};

    rollbackModResources(modId);
    if (!(*it)->isBuiltIn && !(*it)->localFile.empty()) {
        std::error_code ec;
        std::filesystem::remove(modsDirectory() / (*it)->localFile, ec);
    }
    if (m_ephemeralId == modId) {
        m_ephemeralId.clear();
        updateTryBanner();
    }
    m_mods.erase(it);
    recomputeEventMask();
    saveDiskState();
    return {true, "", modId};
}

bool PaimonKernel::setStoreId(std::string const& modId, std::string const& storeId) {
    if (modId.empty() || storeId.empty()) return false;
    auto* entry = findModMut(modId);
    if (!entry) return false;
    if (entry->storeId == storeId) return true;
    entry->storeId = storeId;
    if (!entry->isBuiltIn && !entry->isEphemeral && !m_loadingDisk) {
        saveDiskState();
    }
    return true;
}

KernelOpResult PaimonKernel::tryEphemeral(std::string_view jsonText, std::string const& storeId) {
    discardEphemeral();
    auto parsed = parsePmodJson(jsonText);
    if (!parsed.ok) return {false, parsed.error, ""};
    auto compiled = compilePmod(parsed.doc);
    if (!compiled.ok) return {false, compiled.error, ""};

    std::string ephId = "__try__." + sanitizeModId(parsed.doc.manifest.id);
    parsed.doc.manifest.id = ephId;
    compiled.program.manifest.id = ephId;

    auto entry = std::make_unique<InstalledModEntry>();
    entry->id = ephId;
    entry->storeId = storeId;
    entry->document = std::move(parsed.doc);
    entry->enabled = true;
    entry->isEphemeral = true;
    entry->capabilities = compiled.program.capabilities;
    entry->isFairPlay = compiled.program.isFairPlay;
    entry->requiresSafeMode = compiled.program.requiresSafeMode;
    entry->vm = std::make_unique<PaiVMInstance>(std::move(compiled.program));

    m_ephemeralId = ephId;
    auto* raw = entry.get();
    m_mods.push_back(std::move(entry));

    recomputeEventMask();
    ensureTickerStarted();
    if (isKernelModuleEnabled()) {
        safeDispatch(*raw, {EVT_MOD_LOADED, "", 0.0, {}});
    }
    updateTryBanner();
    return {true, "", ephId};
}

KernelOpResult PaimonKernel::commitEphemeral() {
    if (m_ephemeralId.empty()) return {false, tx("No hay prueba activa", "No active trial"), ""};
    auto* eph = findModMut(m_ephemeralId);
    if (!eph) {
        m_ephemeralId.clear();
        updateTryBanner();
        return {false, tx("Prueba no encontrada", "Trial not found"), ""};
    }
    PmodDocument doc = eph->document;
    std::string storeId = eph->storeId;
    if (doc.manifest.id.rfind("__try__.", 0) == 0) {
        doc.manifest.id = doc.manifest.id.substr(8);
    }
    discardEphemeral();
    return installFromDocument(std::move(doc), true, storeId, false);
}

void PaimonKernel::discardEphemeral() {
    if (m_ephemeralId.empty()) return;
    if (auto const* eph = findMod(m_ephemeralId); eph && eph->vm && eph->vm->isRunning()) return;
    std::string id = m_ephemeralId;
    m_ephemeralId.clear();
    rollbackModResources(id);
    m_mods.erase(
        std::remove_if(m_mods.begin(), m_mods.end(),
            [&](auto const& m) { return m->id == id; }),
        m_mods.end());
    recomputeEventMask();
    updateTryBanner();
}

void PaimonKernel::applyQuarantineList(std::vector<std::string> const& storeOrModIds) {
    bool changed = false;
    for (auto const& q : storeOrModIds) {
        for (auto& m : m_mods) {
            if (m->id == q || (!m->storeId.empty() && m->storeId == q)) {
                if (!m->isQuarantined) {
                    m->isQuarantined = true;
                    m->enabled = false;
                    rollbackModResources(m->id);
                    changed = true;
                    PaimonNotify::show(
                        fmt::format(fmt::runtime(tx("Mod '{}' desactivado por cuarentena de seguridad.", "Mod '{}' disabled by safety quarantine.")), m->document.manifest.name),
                        NotificationIcon::Warning);
                }
            }
        }
    }
    if (changed) {
        recomputeEventMask();
        saveDiskState();
    }
}

void PaimonKernel::setModSetting(std::string const& modId, std::string const& key, std::string const& value) {
    auto* entry = findModMut(modId);
    if (!entry || !entry->vm) return;
    ModSettingDef const* def = nullptr;
    for (auto const& s : entry->document.settings) if (s.key == key) def = &s;
    if (!def || !def->userEditable) return; // locked by the creator
    std::string before = entry->vm->getSettingValue(key);
    entry->vm->setSettingValue(key, value);
    std::string after = entry->vm->getSettingValue(key);
    if (before == after) return;
    if (entry->enabled && isKernelModuleEnabled()) {
        safeDispatch(*entry, {EVT_SETTING_CHANGED, key, 0.0, after});
    }
    // Text fields call this on every keystroke; the disk write is debounced.
    markStateDirty();
}

std::string PaimonKernel::getModSetting(std::string const& modId, std::string const& key) const {
    auto const* entry = findMod(modId);
    if (!entry || !entry->vm) return "";
    return entry->vm->getSettingValue(key);
}

void PaimonKernel::dispatchEvent(KernelEventPayload const& evt) {
    if (m_shuttingDown || !isKernelModuleEnabled()) return;
    if (!hasEvent(evt.eventBit)) return;

    // Index loop + re-check: a handler may fault (and roll back) its own mod.
    for (size_t i = 0; i < m_mods.size(); ++i) {
        auto& m = *m_mods[i];
        if (!m.enabled || m.isQuarantined || !m.vm || m.vm->isFaulted()) continue;
        safeDispatch(m, evt);
    }
}

void PaimonKernel::onFrameTick(float dt) {
    if (m_shuttingDown || !isKernelModuleEnabled()) return;
    ++m_frameCounter;
    if (!std::isfinite(dt) || dt < 0.f) dt = 0.f;
    dt = std::min(dt, 0.5f);
    m_lastDt = dt;
    if (dt > 0.0001f) {
        double instFps = std::clamp(1.0 / static_cast<double>(dt), 1.0, 2000.0);
        m_fps = m_fps * 0.9 + instFps * 0.1;
    }
    if (m_alertCooldown > 0.f) m_alertCooldown = std::max(0.f, m_alertCooldown - dt);
    if (m_clipboardCooldown > 0.f) m_clipboardCooldown = std::max(0.f, m_clipboardCooldown - dt);
    if (m_navCooldown > 0.f) m_navCooldown = std::max(0.f, m_navCooldown - dt);

    // Detect scene swaps cleanly (ignoring transient CCTransitionScene wrappers)
    // and sync the real active GD layer even after popScene() returns to an existing layer.
    auto* runningScene = CCDirector::get()->getRunningScene();
    if (runningScene && !typeinfo_cast<CCTransitionScene*>(runningScene) && runningScene != m_lastRunningScene) {
        m_lastRunningScene = runningScene;
        m_ownsSceneTransform = false;
        syncActiveLayerFromScene(runningScene);
        for (auto& spec : m_hudSpecs) applyHudToCurrentScene(spec);
        for (auto& bar : m_hudBars) applyHudBarToCurrentScene(bar);
        remountAssetsForCurrentScene();
        applyBlurOverlay();
        updateTryBanner();
    }

    m_stateStack.tick(dt);

    // Kernel-wide frame budget: every mod gets its own watchdog, but with dozens of
    // mods the sum still matters. Once the budget is spent, the remaining mods get
    // their time on the next frame (round-robin start so nobody starves).
    auto frameStart = std::chrono::steady_clock::now();
    bool anyDirty = false;
    size_t const count = m_mods.size();
    if (count > 0) {
        m_tickCursor %= count;
        bool budgetSpent = false;
        for (size_t n = 0; n < count && n < m_mods.size(); ++n) {
            size_t idx = (m_tickCursor + n) % m_mods.size();
            auto& m = *m_mods[idx];
            if (!m.enabled || m.isQuarantined || !m.vm || m.vm->isFaulted()) continue;
            if (budgetSpent) {
                m.pendingDt = std::min(m.pendingDt + dt, 1.f);
                ++m.skippedFrames;
                continue;
            }
            float stepDt = dt + m.pendingDt;
            m.pendingDt = 0.f;
            auto t0 = std::chrono::steady_clock::now();
            safeTick(m, stepDt);
            if (m.vm && m.vm->persistDirty()) anyDirty = true;
            float us = static_cast<float>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0).count());
            m.avgTickMicros = m.avgTickMicros * 0.95f + us * 0.05f;
            float spent = static_cast<float>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - frameStart).count());
            if (spent > kFrameBudgetMicros) {
                budgetSpent = true;
                m_tickCursor = idx + 1;
            }
        }
        if (!budgetSpent) m_tickCursor = (m_tickCursor + 1) % std::max<size_t>(1, m_mods.size());
    }

    if (hasEvent(EVT_GLOBAL_FRAME)) {
        dispatchEvent({EVT_GLOBAL_FRAME, m_currentScreen, static_cast<double>(dt), {}});
    }

    tickSpawnedAssets(dt);
    tickExtras(dt);
    updateVisualOverlay(dt);
    m_lastFrameMicros = static_cast<float>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - frameStart).count());

    if (anyDirty) {
        m_persistSaveTimer += dt;
        if (m_persistSaveTimer >= 2.0f) {
            m_persistSaveTimer = 0.f;
            for (auto& m : m_mods) {
                if (m->vm) m->vm->clearPersistDirty();
            }
            m_stateDirty = true;
            m_stateSaveTimer = 1.f;
        }
    }
    if (m_stateDirty) {
        m_stateSaveTimer += dt;
        if (m_stateSaveTimer >= 1.0f) {
            m_stateDirty = false;
            m_stateSaveTimer = 0.f;
            saveDiskState();
        }
    }
}

void PaimonKernel::markStateDirty() {
    m_stateDirty = true;
    m_stateSaveTimer = 0.f;
}

void PaimonKernel::handleVmException(InstalledModEntry& m, char const* what) {
    log::error("[PaimonKernel] Mod '{}' threw: {}", m.id, what ? what : "unknown");
    if (m.vm && !m.vm->isFaulted() && !m.vm->isRunning()) {
        m.vm->forceFault(std::string(tx("Error interno: ", "Internal error: ")) + (what ? what : "unknown"), *this);
    } else {
        m.enabled = false;
        rollbackModResources(m.id);
        recomputeEventMask();
    }
}

void PaimonKernel::safeDispatch(InstalledModEntry& m, KernelEventPayload const& evt) {
    if (!m.vm) return;
    try {
        m.vm->dispatchEvent(evt, *this);
    } catch (std::exception const& e) {
        handleVmException(m, e.what());
    } catch (...) {
        handleVmException(m, nullptr);
    }
}

void PaimonKernel::safeTick(InstalledModEntry& m, float dt) {
    if (!m.vm) return;
    try {
        m.vm->tick(dt, *this);
    } catch (std::exception const& e) {
        handleVmException(m, e.what());
    } catch (...) {
        handleVmException(m, nullptr);
    }
}

void PaimonKernel::onSceneLayerEntered(std::string const& layerName, CCNode* layerNode) {
    if (m_previewStageActive) return;
    ++m_frameCounter;
    bool const changed = (m_currentScreen != layerName) || (m_activeLayerNode.lock().data() != layerNode);
    m_currentScreen = layerName;
    m_activeLayerNode.reset(layerNode);
    if (layerName == "LevelInfoLayer") {
        if (auto* info = typeinfo_cast<LevelInfoLayer*>(layerNode); info && info->m_level) {
            m_infoLevelId = info->m_level->m_levelID.value();
            m_infoLevelAuthor = info->m_level->m_creatorName;
            m_infoLevelLikes = info->m_level->m_likes;
            m_infoLevelDownloads = info->m_level->m_downloads;
        }
    }

    for (auto& spec : m_hudSpecs) applyHudToCurrentScene(spec);
    for (auto& bar : m_hudBars) applyHudBarToCurrentScene(bar);
    if (layerNode) {
        mountMenuButtonsOnLayer(layerName, layerNode);
        for (auto& mn : m_modifiedNodes) {
            if (mn.layerName.empty() || mn.layerName == layerName) {
                mn.hasCapturedOrig = false;
                mn.node.reset();
                applyModifiedNodeOnLayer(mn, layerNode);
            }
        }
    }
    remountAssetsForCurrentScene();
    updateTryBanner();
    if (changed && hasEvent(EVT_SCENE_CHANGED)) {
        dispatchEvent({EVT_SCENE_CHANGED, layerName, 0.0, {}});
    }
}

std::string PaimonKernel::detectGamemode(PlayerObject* p) {
    if (!p) return "cube";
    if (p->m_isShip) return "ship";
    if (p->m_isBall) return "ball";
    if (p->m_isBird) return "ufo";
    if (p->m_isDart) return "wave";
    if (p->m_isRobot) return "robot";
    if (p->m_isSpider) return "spider";
    if (p->m_isSwing) return "swing";
    return "cube";
}

void PaimonKernel::onPlayLayerInit(PlayLayer* pl) {
    m_activePlayLayer = pl;
    m_currentScreen = "PlayLayer";
    m_newBestTriggeredThisAttempt = false;
    m_baselineBestPct = (pl && pl->m_level) ? pl->m_level->m_normalPercent.value() : 0;
    m_lastGamemode = (pl && pl->m_player1) ? detectGamemode(pl->m_player1) : "cube";
    m_lastPractice = pl && pl->m_isPracticeMode;
    m_lastAttempt = pl ? pl->m_attempts : -1;
    m_attemptSeconds = 0.0;
    m_attemptJumps = 0;
    ++m_frameCounter;

    if (pl && isSafeModeActive()) pl->m_isTestMode = true;
    dispatchEvent({EVT_PLAY_STARTED, "", 0.0, {}});
    if (hasEvent(EVT_ATTEMPT_STARTED)) dispatchEvent({EVT_ATTEMPT_STARTED, "", static_cast<double>(m_lastAttempt), {}});
    if (pl && isSafeModeActive()) pl->m_isTestMode = true;
}

void PaimonKernel::onPlayLayerDeath(PlayLayer* pl) {
    ++m_sessionDeaths;
    m_newBestTriggeredThisAttempt = false;
    if (pl && pl->m_level) {
        m_baselineBestPct = std::max(m_baselineBestPct, pl->m_level->m_normalPercent.value());
    }
    if (hasEvent(EVT_PLAYER_DIED)) {
        double pct = pl ? static_cast<double>(pl->getCurrentPercentInt()) : 0.0;
        dispatchEvent({EVT_PLAYER_DIED, "", pct});
    }
}

void PaimonKernel::onPlayLayerJump() {
    ++m_attemptJumps;
    if (hasEvent(EVT_PLAYER_JUMP)) {
        dispatchEvent({EVT_PLAYER_JUMP, "", static_cast<double>(m_attemptJumps), {}});
    }
}

void PaimonKernel::onKeyPressed(std::string const& keyName) {
    if (hasEvent(EVT_KEY_PRESSED)) {
        dispatchEvent({EVT_KEY_PRESSED, keyName, 0.0});
    }
}

void PaimonKernel::onPlayLayerUpdate(PlayLayer* pl, float dt) {
    if (!pl || !isKernelModuleEnabled()) return;
    if (m_activePlayLayer.get() != pl) {
        m_activePlayLayer = pl;
    }

    ++m_frameCounter;
    int pctInt = pl->getCurrentPercentInt();
    double pct = static_cast<double>(pctInt);
    if (std::isfinite(dt) && dt > 0.f) m_attemptSeconds += static_cast<double>(std::min(dt, 0.5f));

    if (pl->m_attempts != m_lastAttempt) {
        m_lastAttempt = pl->m_attempts;
        m_attemptSeconds = 0.0;
        m_attemptJumps = 0;
        if (hasEvent(EVT_ATTEMPT_STARTED)) dispatchEvent({EVT_ATTEMPT_STARTED, "", static_cast<double>(m_lastAttempt), {}});
    }
    if (pl->m_isPracticeMode != m_lastPractice) {
        m_lastPractice = pl->m_isPracticeMode;
        if (hasEvent(EVT_PRACTICE_TOGGLED)) dispatchEvent({EVT_PRACTICE_TOGGLED, m_lastPractice ? "on" : "off", m_lastPractice ? 1.0 : 0.0, {}});
    }

    // Detect New Best in normal mode (once per attempt)
    if (!pl->m_isPracticeMode && !m_newBestTriggeredThisAttempt && m_baselineBestPct > 0 && pctInt > m_baselineBestPct) {
        m_newBestTriggeredThisAttempt = true;
        if (hasEvent(EVT_NEW_BEST)) {
            dispatchEvent({EVT_NEW_BEST, "", pct});
        }
    }

    // Detect gamemode change
    if (pl->m_player1) {
        std::string curMode = detectGamemode(pl->m_player1);
        if (curMode != m_lastGamemode) {
            m_lastGamemode = curMode;
            if (hasEvent(EVT_MODE_CHANGED)) {
                dispatchEvent({EVT_MODE_CHANGED, curMode, pct});
            }
        }
    }

    if (hasEvent(EVT_PERCENT_REACHED)) {
        dispatchEvent({EVT_PERCENT_REACHED, "", pct});
    }
    if (hasEvent(EVT_PLAY_FRAME)) {
        dispatchEvent({EVT_PLAY_FRAME, "", pct});
    }

    auto eff = m_stateStack.composite();
    if (pl->m_percentageLabel) {
        if (eff.hasHudOpacity) {
            pl->m_percentageLabel->setOpacity(static_cast<GLubyte>(std::clamp(eff.hudOpacity, 0.f, 1.f) * 255.f));
        }
        if (eff.rainbowHud && eff.rainbowHud->enabled) {
            float hue = std::fmod(m_fxAnimPhase * 0.05f * eff.rainbowHud->speed, 1.f);
            pl->m_percentageLabel->setColor(hsvToRgb(hue, 0.85f, 1.f));
        }
    }

    if (eff.safeModeActive || isSafeModeActive()) {
        pl->m_isTestMode = true;
        // Only touch the scheduler when a mod asks for it (speedhack-style mods own it otherwise).
        if (auto* sched = CCDirector::get()->getScheduler();
            sched && (m_ownsTimeScale || std::fabs(eff.timeScale - 1.f) > 0.001f)) {
            sched->setTimeScale(eff.timeScale);
            m_ownsTimeScale = std::fabs(eff.timeScale - 1.f) > 0.001f;
        }
        if (pl->m_player1) {
            pl->m_player1->setScale(eff.playerScale);
            if (eff.playerTint) {
                pl->m_player1->setColor({eff.playerTint->r, eff.playerTint->g, eff.playerTint->b});
            }
            if (eff.playerOpacity) {
                pl->m_player1->setOpacity(static_cast<GLubyte>(std::clamp(*eff.playerOpacity, 0.1f, 1.f) * 255.f));
            }
            if (std::fabs(eff.gravityMult - 1.f) > 0.02f && !pl->m_player1->m_isOnGround) {
                float gravDelta = (eff.gravityMult - 1.f) * -18.f * dt;
                pl->m_player1->m_yVelocity += gravDelta;
            }
        }
    }
}

void PaimonKernel::onPlayLayerExit() {
    if (hasEvent(EVT_LEVEL_EXIT)) {
        dispatchEvent({EVT_LEVEL_EXIT, "", 0.0});
    }
    m_activePlayLayer = nullptr;
    if (m_ownsTimeScale) {
        if (auto* dir = CCDirector::get()) {
            if (auto* sched = dir->getScheduler()) sched->setTimeScale(1.f);
        }
        m_ownsTimeScale = false;
    }
}

void PaimonKernel::updateBeatEnergy(double energy) {
    m_beatEnergy = std::clamp(energy, 0.0, 1.0);
    if (m_beatEnergy > 0.72 && !m_beatHigh) {
        m_beatHigh = true;
        dispatchEvent({EVT_BEAT_PULSE, "", m_beatEnergy});
    } else if (m_beatEnergy < 0.5) {
        m_beatHigh = false;
    }
}

KernelSensorSnapshot PaimonKernel::readSensors() const {
    // One snapshot per frame: sensor opcodes in busy loops used to rebuild it each time.
    if (m_sensorFrame == m_frameCounter) return m_sensorCache;
    m_sensorFrame = m_frameCounter;
    auto& snap = m_sensorCache;
    snap = KernelSensorSnapshot{};
    snap.screen = m_currentScreen;
    snap.isEditor = (m_currentScreen == "LevelEditorLayer");
    snap.totalModsActive = static_cast<int>(enabledCount());
    snap.beatEnergy = m_beatEnergy;
    snap.fps = m_fps;
    snap.deathsSession = m_sessionDeaths;
    snap.bestPercent = static_cast<double>(m_baselineBestPct);
    if (auto* dir = CCDirector::get()) {
        auto win = dir->getWinSize();
        snap.winWidth = static_cast<double>(win.width);
        snap.winHeight = static_cast<double>(win.height);
    }
    auto mouse = geode::cocos::getMousePos();
    snap.mouseX = static_cast<double>(mouse.x);
    snap.mouseY = static_cast<double>(mouse.y);
    if (auto* acc = GJAccountManager::sharedState()) {
        snap.username = acc->m_username;
    }
    if (auto* pl = m_activePlayLayer.get()) {
        int pctInt = pl->getCurrentPercentInt();
        snap.percent = static_cast<double>(pctInt);
        snap.attempts = pl->m_attempts;
        snap.isPractice = pl->m_isPracticeMode;
        snap.isNewBest = !pl->m_isPracticeMode && m_baselineBestPct > 0 && pctInt > m_baselineBestPct;
        snap.isDual = pl->m_gameState.m_isDualMode;
        if (pl->m_level) {
            snap.levelName = pl->m_level->m_levelName;
            snap.levelId = pl->m_level->m_levelID.value();
            snap.levelStars = pl->m_level->m_stars.value();
            snap.isDemon = pl->m_level->m_demon.value() > 0;
            snap.isPlatformer = pl->m_level->isPlatformer();
        }
        if (pl->m_player1) {
            auto pos = pl->m_player1->getPosition();
            snap.playerX = static_cast<double>(pos.x);
            snap.playerY = static_cast<double>(pos.y);
            snap.playerVelY = pl->m_player1->m_yVelocity;
            snap.gamemode = detectGamemode(pl->m_player1);
            snap.isMini = pl->m_player1->m_vehicleSize < 0.8f;
            snap.isUpsideDown = pl->m_player1->m_isUpsideDown;
        }
    } else if (m_infoLevelId != 0 && m_currentScreen == "LevelInfoLayer") {
        snap.levelId = m_infoLevelId;
    }
    return snap;
}

bool PaimonKernel::queryNodeExists(std::string const& nodeId) const {
    if (nodeId.empty()) return false;
    if (auto layer = m_activeLayerNode.lock()) {
        if (layer->getChildByIDRecursive(nodeId)) return true;
    }
    if (auto* scene = CCDirector::get()->getRunningScene()) {
        if (scene->getChildByIDRecursive(nodeId)) return true;
    }
    return false;
}

double PaimonKernel::queryAssetX(std::string const& modId, std::string const& assetId) const {
    for (auto const& a : m_spawnedAssets) {
        if (a.modId == modId && a.id == assetId) {
            if (auto node = a.hostNode.lock()) return static_cast<double>(node->getPositionX());
            return static_cast<double>(a.x);
        }
    }
    return 0.0;
}

double PaimonKernel::queryAssetY(std::string const& modId, std::string const& assetId) const {
    for (auto const& a : m_spawnedAssets) {
        if (a.modId == modId && a.id == assetId) {
            if (auto node = a.hostNode.lock()) return static_cast<double>(node->getPositionY());
            return static_cast<double>(a.y);
        }
    }
    return 0.0;
}

bool PaimonKernel::matchesAssetTarget(
    SpawnedAssetEntry const& entry, std::string const& modId, std::string const& target) {
    if (entry.modId != modId) return false;
    if (target == "*" || target == "all") return true;
    if (target.rfind("group:", 0) == 0) {
        return entry.group == target.substr(6);
    }
    return entry.id == target;
}

void PaimonKernel::mountSpawnedAsset(SpawnedAssetEntry& entry, bool forceRebuild) {
    CCNode* targetParent = nullptr;
    if (entry.layer == "Any") {
        targetParent = CCDirector::get()->getRunningScene();
    } else if (entry.layer == m_currentScreen) {
        if (auto layer = m_activeLayerNode.lock()) {
            targetParent = layer.data();
        } else {
            targetParent = CCDirector::get()->getRunningScene();
        }
    }

    auto existing = entry.hostNode.lock();
    if (!targetParent) {
        if (existing) {
            existing->removeFromParent();
            entry.hostNode.reset();
            entry.visualSprite.reset();
        }
        return;
    }

    if (!forceRebuild && existing && existing->getParent() == targetParent) {
        existing->setPosition({entry.x, entry.y});
        existing->setScale(entry.scale);
        existing->setRotation(entry.rotation);
        existing->setVisible(entry.visible);
        existing->setZOrder(std::clamp(entry.zOrder, -100, 945));
        if (auto sp = entry.visualSprite.lock()) {
            sp->setColor(entry.color);
            sp->setOpacity(static_cast<GLubyte>(std::clamp(entry.opacity, 0.f, 1.f) * 255.f));
        }
        return;
    }

    if (existing) {
        existing->removeFromParent();
        entry.hostNode.reset();
        entry.visualSprite.reset();
    }

    auto const* modEntry = findMod(entry.modId);
    CCSprite* sprite = entry.isThumbnail
        ? createThumbnailSprite(entry)
        : createSpriteForAssetSpec(entry.sprite, modEntry ? &modEntry->document : nullptr);
    if (!sprite) return;
    if (entry.flipX) sprite->setFlipX(!sprite->isFlipX());
    if (entry.flipY) sprite->setFlipY(!sprite->isFlipY());
    sprite->setColor(entry.color);
    sprite->setOpacity(static_cast<GLubyte>(std::clamp(entry.opacity, 0.f, 1.f) * 255.f));

    CCNode* host = nullptr;
    if (entry.asButton) {
        auto* menu = CCMenu::create();
        // Zero contentSize + anchor (0,0) so scale/rotation/pulse pivot around the sprite's exact (x,y)!
        menu->setContentSize({0.f, 0.f});
        menu->setAnchorPoint({0.f, 0.f});
        menu->ignoreAnchorPointForPosition(false);
        menu->setPosition({entry.x, entry.y});
        menu->setScale(entry.scale);
        menu->setRotation(entry.rotation);
        menu->setVisible(entry.visible);
        menu->setID(("paimon-asset-btn-" + entry.modId + "-" + entry.id).c_str());

        std::string capturedAssetId = entry.id;
        auto* item = CCMenuItemExt::createSpriteExtra(sprite, [capturedAssetId](CCMenuItemSpriteExtra*) {
            PaimonKernel::get().dispatchEvent({EVT_BUTTON_CLICKED, capturedAssetId, 0.0});
        });
        item->setPosition({0.f, 0.f});
        menu->addChild(item);
        host = menu;
    } else {
        sprite->setPosition({entry.x, entry.y});
        sprite->setScale(entry.scale);
        sprite->setRotation(entry.rotation);
        sprite->setVisible(entry.visible);
        sprite->setID(("paimon-asset-" + entry.modId + "-" + entry.id).c_str());
        host = sprite;
    }

    targetParent->addChild(host, std::clamp(entry.zOrder, -100, 945));
    entry.hostNode.reset(host);
    entry.visualSprite.reset(sprite);
}

void PaimonKernel::mountSceneLabel(SceneLabelEntry& entry, bool forceRebuild) {
    CCNode* targetParent = nullptr;
    if (entry.layer == "Any") {
        targetParent = CCDirector::get()->getRunningScene();
    } else if (entry.layer == m_currentScreen) {
        if (auto layer = m_activeLayerNode.lock()) targetParent = layer.data();
        else targetParent = CCDirector::get()->getRunningScene();
    }

    auto existing = entry.node.lock();
    if (!targetParent) {
        if (existing) {
            existing->removeFromParent();
            entry.node.reset();
        }
        return;
    }

    if (!forceRebuild && existing && existing->getParent() == targetParent) {
        if (entry.text.empty()) {
            existing->setVisible(false);
            return;
        }
        existing->setVisible(true);
        existing->setString(entry.text.c_str());
        existing->setPosition({entry.x, entry.y});
        existing->setScale(entry.scale);
        existing->setColor(entry.color);
        return;
    }
    if (existing) {
        existing->removeFromParent();
        entry.node.reset();
    }
    if (entry.text.empty()) return;

    char const* fnt = "goldFont.fnt";
    if (entry.font == "bigFont.fnt") fnt = "bigFont.fnt";
    else if (entry.font == "chatFont.fnt") fnt = "chatFont.fnt";

    auto* lbl = CCLabelBMFont::create(entry.text.c_str(), fnt);
    if (!lbl) return;
    lbl->setPosition({entry.x, entry.y});
    lbl->setScale(entry.scale);
    lbl->setColor(entry.color);
    lbl->setID(("paimon-scene-label-" + entry.modId + "-" + entry.id).c_str());
    targetParent->addChild(lbl, 85);
    entry.node.reset(lbl);
}

void PaimonKernel::remountAssetsForCurrentScene() {
    for (auto& a : m_spawnedAssets) {
        mountSpawnedAsset(a, false);
    }
    for (auto& sl : m_sceneLabels) {
        mountSceneLabel(sl, false);
    }
}

void PaimonKernel::syncActiveLayerFromScene(CCScene* scene) {
    if (!scene || m_previewStageActive) return;
    auto* children = scene->getChildren();
    if (!children) return;

    std::string detectedName;
    CCNode* detectedNode = nullptr;
    uint64_t detectedEvt = EVT_NONE;

    for (unsigned int i = 0; i < children->count(); ++i) {
        auto* child = typeinfo_cast<CCNode*>(children->objectAtIndex(i));
        if (!child) continue;
        if (typeinfo_cast<MenuLayer*>(child)) {
            detectedName = "MenuLayer";
            detectedNode = child;
            detectedEvt = EVT_MENU_OPENED;
            break;
        }
        if (typeinfo_cast<CreatorLayer*>(child)) {
            detectedName = "CreatorLayer";
            detectedNode = child;
            detectedEvt = EVT_CREATOR_OPENED;
            break;
        }
        if (typeinfo_cast<GJGarageLayer*>(child)) {
            detectedName = "GJGarageLayer";
            detectedNode = child;
            detectedEvt = EVT_GARAGE_OPENED;
            break;
        }
        if (typeinfo_cast<LevelSearchLayer*>(child)) {
            detectedName = "LevelSearchLayer";
            detectedNode = child;
            detectedEvt = EVT_SEARCH_OPENED;
            break;
        }
        if (typeinfo_cast<LevelSelectLayer*>(child)) {
            detectedName = "LevelSelectLayer";
            detectedNode = child;
            break;
        }
        if (typeinfo_cast<PlayLayer*>(child)) {
            detectedName = "PlayLayer";
            detectedNode = child;
            break;
        }
    }

    if (!detectedNode) {
        // Custom layers (PaiForge, Paimon Hub...) keep the last real screen name only
        // if no hook announced a new one; otherwise report "Other".
        if (m_currentScreen != "Other") {
            m_currentScreen = "Other";
            m_activeLayerNode.reset();
            if (hasEvent(EVT_SCENE_CHANGED)) dispatchEvent({EVT_SCENE_CHANGED, "Other", 0.0, {}});
        }
        return;
    }

    bool sameInstance = (m_activeLayerNode.lock().data() == detectedNode && m_currentScreen == detectedName);
    m_currentScreen = detectedName;
    m_activeLayerNode.reset(detectedNode);

    if (!sameInstance) {
        mountMenuButtonsOnLayer(detectedName, detectedNode);
        for (auto& mn : m_modifiedNodes) {
            if (mn.layerName.empty() || mn.layerName == detectedName) {
                mn.hasCapturedOrig = false;
                mn.node.reset();
                applyModifiedNodeOnLayer(mn, detectedNode);
            }
        }
        remountAssetsForCurrentScene();
        if (detectedEvt != EVT_NONE && hasEvent(detectedEvt)) {
            dispatchEvent({detectedEvt, "", 0.0, {}});
        }
        if (hasEvent(EVT_SCENE_CHANGED)) {
            dispatchEvent({EVT_SCENE_CHANGED, detectedName, 0.0, {}});
        }
    }
}

void PaimonKernel::tickSpawnedAssets(float dt) {
    CCPoint mouse{0.f, 0.f};
    bool mouseRead = false;
    auto win = CCDirector::get()->getWinSize();
    for (auto& a : m_spawnedAssets) {
        if (!a.followMode.empty()) {
            auto host = a.hostNode.lock();
            if (host) {
                if (!mouseRead) { mouse = geode::cocos::getMousePos(); mouseRead = true; }
                CCPoint target = mouse;
                if (auto* parent = host->getParent()) target = parent->convertToNodeSpace(mouse);
                float k = 1.f - std::pow(1.f - std::clamp(a.followStrength, 0.01f, 1.f), std::max(dt, 0.f) * 60.f);
                if (a.followMode == "follow") {
                    a.x += (target.x - a.x) * k;
                    a.y += (target.y - a.y) * k;
                    host->setPosition({a.x, a.y});
                } else if (a.followMode == "parallax") {
                    CCPoint off{(mouse.x - win.width * 0.5f) * a.followStrength * 0.2f,
                                (mouse.y - win.height * 0.5f) * a.followStrength * 0.2f};
                    auto cur = host->getPosition();
                    CCPoint want{a.x + off.x, a.y + off.y};
                    host->setPosition({cur.x + (want.x - cur.x) * std::min(1.f, dt * 8.f),
                                       cur.y + (want.y - cur.y) * std::min(1.f, dt * 8.f)});
                } else if (a.followMode == "look_at") {
                    auto pos = host->getPosition();
                    float deg = -std::atan2(target.y - pos.y, target.x - pos.x) * 57.29578f;
                    a.rotation = deg;
                    host->setRotation(deg);
                }
            }
        }
        if (a.loopAnim.empty() || a.loopAnim == "stop") continue;
        auto host = a.hostNode.lock();
        if (!host) continue;
        a.animPhase += dt * std::clamp(a.loopSpeed, 0.1f, 6.f) * 3.0f;
        if (a.loopAnim == "float") {
            host->setPositionY(a.y + std::sin(a.animPhase) * 6.f);
        } else if (a.loopAnim == "pulse") {
            host->setScale(a.scale * (1.f + std::sin(a.animPhase * 1.4f) * 0.12f));
        } else if (a.loopAnim == "spin") {
            host->setRotation(std::fmod(a.rotation + a.animPhase * 35.f, 360.f));
        } else if (a.loopAnim == "wobble") {
            host->setRotation(a.rotation + std::sin(a.animPhase * 1.8f) * 10.f);
        } else if (a.loopAnim == "rainbow") {
            if (auto sp = a.visualSprite.lock()) {
                sp->setColor(hsvToRgb(std::fmod(a.animPhase * 0.08f, 1.f), 0.85f, 1.f));
            }
        }
    }
}

void PaimonKernel::onAssetSpawn(std::string const& modId, AssetSpawnParams const& params) {
    if (params.id.empty()) return;
    auto col = parseHexColor(params.colorHex);
    for (auto& a : m_spawnedAssets) {
        if (a.modId == modId && a.id == params.id) {
            bool needRebuild = (a.sprite != params.sprite || a.asButton != params.asButton || a.layer != params.layer);
            a.group = params.group.empty() ? "default" : params.group;
            a.sprite = params.sprite;
            a.layer = params.layer.empty() ? "MenuLayer" : params.layer;
            a.x = params.x;
            a.y = params.y;
            a.scale = std::clamp(params.scale, 0.05f, 8.f);
            a.rotation = params.rotation;
            a.opacity = std::clamp(params.opacity, 0.f, 1.f);
            a.color = col;
            a.zOrder = std::clamp(params.zOrder, -100, 945);
            a.asButton = params.asButton;
            a.visible = true;
            mountSpawnedAsset(a, needRebuild);
            return;
        }
    }
    if (m_spawnedAssets.size() >= kMaxAssetsTotal || countAssetsFor(modId) >= kMaxAssetsPerMod) return;
    SpawnedAssetEntry entry;
    entry.modId = modId;
    entry.id = params.id;
    entry.group = params.group.empty() ? "default" : params.group;
    entry.sprite = params.sprite;
    entry.layer = params.layer.empty() ? "MenuLayer" : params.layer;
    entry.x = params.x;
    entry.y = params.y;
    entry.scale = std::clamp(params.scale, 0.05f, 8.f);
    entry.rotation = params.rotation;
    entry.opacity = std::clamp(params.opacity, 0.f, 1.f);
    entry.color = col;
    entry.zOrder = std::clamp(params.zOrder, -100, 945);
    entry.asButton = params.asButton;
    entry.visible = true;
    m_spawnedAssets.push_back(std::move(entry));
    mountSpawnedAsset(m_spawnedAssets.back(), true);
}

void PaimonKernel::onAssetMove(
    std::string const& modId, std::string const& target, float x, float y, float duration) {
    float dur = std::clamp(duration, 0.f, 5.f);
    for (auto& a : m_spawnedAssets) {
        if (!matchesAssetTarget(a, modId, target)) continue;
        a.x = x;
        a.y = y;
        if (auto host = a.hostNode.lock()) {
            if (dur > 0.01f) {
                host->stopActionByTag(0x5A01);
                auto* action = CCEaseSineInOut::create(CCMoveTo::create(dur, {x, y}));
                action->setTag(0x5A01);
                host->runAction(action);
            } else {
                host->setPosition({x, y});
            }
        }
    }
}

void PaimonKernel::onAssetMoveBy(
    std::string const& modId, std::string const& target, float dx, float dy, float duration) {
    float dur = std::clamp(duration, 0.f, 5.f);
    for (auto& a : m_spawnedAssets) {
        if (!matchesAssetTarget(a, modId, target)) continue;
        a.x += dx;
        a.y += dy;
        if (auto host = a.hostNode.lock()) {
            if (dur > 0.01f) {
                host->stopActionByTag(0x5A01);
                auto* action = CCEaseSineInOut::create(CCMoveTo::create(dur, {a.x, a.y}));
                action->setTag(0x5A01);
                host->runAction(action);
            } else {
                host->setPosition({a.x, a.y});
            }
        }
    }
}

void PaimonKernel::onAssetScale(
    std::string const& modId, std::string const& target, float scale, float duration) {
    float sc = std::clamp(scale, 0.05f, 8.f);
    float dur = std::clamp(duration, 0.f, 5.f);
    for (auto& a : m_spawnedAssets) {
        if (!matchesAssetTarget(a, modId, target)) continue;
        a.scale = sc;
        if (auto host = a.hostNode.lock()) {
            if (dur > 0.01f) {
                host->stopActionByTag(0x5A02);
                auto* action = CCEaseSineInOut::create(CCScaleTo::create(dur, sc));
                action->setTag(0x5A02);
                host->runAction(action);
            } else {
                host->setScale(sc);
            }
        }
    }
}

void PaimonKernel::onAssetRotate(
    std::string const& modId, std::string const& target, float angle, float duration) {
    float dur = std::clamp(duration, 0.f, 5.f);
    for (auto& a : m_spawnedAssets) {
        if (!matchesAssetTarget(a, modId, target)) continue;
        a.rotation = angle;
        if (auto host = a.hostNode.lock()) {
            if (dur > 0.01f) {
                host->stopActionByTag(0x5A03);
                auto* action = CCEaseSineInOut::create(CCRotateTo::create(dur, angle));
                action->setTag(0x5A03);
                host->runAction(action);
            } else {
                host->setRotation(angle);
            }
        }
    }
}

void PaimonKernel::onAssetTint(
    std::string const& modId, std::string const& target, std::string const& colorHex, float opacity) {
    auto col = parseHexColor(colorHex);
    float op = std::clamp(opacity, 0.f, 1.f);
    for (auto& a : m_spawnedAssets) {
        if (!matchesAssetTarget(a, modId, target)) continue;
        a.color = col;
        a.opacity = op;
        if (auto sp = a.visualSprite.lock()) {
            sp->setColor(col);
            sp->setOpacity(static_cast<GLubyte>(op * 255.f));
        }
    }
}

void PaimonKernel::onAssetVisible(std::string const& modId, std::string const& target, bool visible) {
    for (auto& a : m_spawnedAssets) {
        if (!matchesAssetTarget(a, modId, target)) continue;
        a.visible = visible;
        if (auto host = a.hostNode.lock()) {
            host->setVisible(visible);
        }
    }
}

void PaimonKernel::onAssetSetButton(std::string const& modId, std::string const& id, bool asButton) {
    for (auto& a : m_spawnedAssets) {
        if (a.modId == modId && a.id == id) {
            if (a.asButton != asButton) {
                a.asButton = asButton;
                mountSpawnedAsset(a, true);
            }
            return;
        }
    }
}

void PaimonKernel::onAssetSetZ(std::string const& modId, std::string const& target, int zOrder) {
    int clamped = std::clamp(zOrder, -100, 945);
    for (auto& a : m_spawnedAssets) {
        if (!matchesAssetTarget(a, modId, target)) continue;
        a.zOrder = clamped;
        if (auto host = a.hostNode.lock()) {
            host->setZOrder(clamped);
        }
    }
}

void PaimonKernel::onAssetSetSprite(std::string const& modId, std::string const& id, std::string const& sprite) {
    for (auto& a : m_spawnedAssets) {
        if (a.modId == modId && a.id == id) {
            if (a.sprite != sprite) {
                a.sprite = sprite;
                mountSpawnedAsset(a, true);
            }
            return;
        }
    }
}

void PaimonKernel::onAssetLabel(
    std::string const& modId, std::string const& id, std::string const& text,
    std::string const& layer, float x, float y, float scale,
    std::string const& colorHex, std::string const& font) {
    if (id.empty()) return;
    auto col = parseHexColor(colorHex);
    for (auto& sl : m_sceneLabels) {
        if (sl.modId == modId && sl.id == id) {
            bool rebuild = (sl.layer != layer || sl.font != font);
            sl.text = text;
            sl.layer = layer.empty() ? "MenuLayer" : layer;
            sl.x = x;
            sl.y = y;
            sl.scale = std::clamp(scale, 0.1f, 4.f);
            sl.color = col;
            sl.font = font;
            mountSceneLabel(sl, rebuild);
            return;
        }
    }
    if (std::count_if(m_sceneLabels.begin(), m_sceneLabels.end(),
            [&](SceneLabelEntry const& e) { return e.modId == modId; }) >= static_cast<long>(kMaxLabelsPerMod)) return;
    SceneLabelEntry sl;
    sl.modId = modId;
    sl.id = id;
    sl.text = text;
    sl.layer = layer.empty() ? "MenuLayer" : layer;
    sl.x = x;
    sl.y = y;
    sl.scale = std::clamp(scale, 0.1f, 4.f);
    sl.color = col;
    sl.font = font;
    m_sceneLabels.push_back(std::move(sl));
    mountSceneLabel(m_sceneLabels.back(), true);
}

void PaimonKernel::onFloatingText(
    std::string const&, std::string const& text, float x, float y,
    std::string const& colorHex, float duration) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene || text.empty()) return;
    float life = std::clamp(duration, 0.25f, 6.f);
    if (!reserveFloatingText(life)) return;
    auto* lbl = CCLabelBMFont::create(text.substr(0, 200).c_str(), "bigFont.fnt");
    if (!lbl) return;
    lbl->setColor(parseHexColor(colorHex));
    lbl->setScale(0.46f);
    lbl->setPosition({x, y});
    scene->addChild(lbl, 954);
    float dur = std::clamp(duration, 0.25f, 6.f);
    lbl->runAction(CCSequence::create(
        CCSpawn::create(
            CCEaseSineOut::create(CCMoveBy::create(dur, {0.f, 34.f})),
            CCFadeOut::create(dur),
            nullptr),
        CCRemoveSelf::create(),
        nullptr));
}

void PaimonKernel::onClearHuds(std::string const& modId) {
    for (auto& h : m_hudSpecs) {
        if (h.modId == modId) {
            if (auto node = h.node.lock()) node->removeFromParent();
        }
    }
    m_hudSpecs.erase(
        std::remove_if(m_hudSpecs.begin(), m_hudSpecs.end(),
            [&](HudSpec const& h) { return h.modId == modId; }),
        m_hudSpecs.end());
    for (auto& b : m_hudBars) {
        if (b.modId == modId) {
            if (auto node = b.rootNode.lock()) node->removeFromParent();
        }
    }
    m_hudBars.erase(
        std::remove_if(m_hudBars.begin(), m_hudBars.end(),
            [&](HudBarSpec const& b) { return b.modId == modId; }),
        m_hudBars.end());
}

void PaimonKernel::onParticlesAt(
    std::string const&, std::string const& preset, float x, float y,
    int count, std::string const& colorHex) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    auto baseCol = parseHexColor(colorHex);
    int n = std::clamp(count, 6, 50);
    if (preset == "firework") n = std::min(50, n + 10);
    if (!reserveParticles(n, 1.1f)) return;
    for (int i = 0; i < n; ++i) {
        ccColor3B c = baseCol;
        if (preset == "confetti" || preset == "firework") c = hsvToRgb(static_cast<float>(i) / static_cast<float>(n), 0.9f, 1.f);
        else if (preset == "stars") c = {255, 230, 120};
        else if (preset == "snow") c = {235, 248, 255};
        else if (preset == "hearts") c = {255, 95, 160};

        float sz = (preset == "sparks") ? 3.5f : 5.f;
        auto* p = CCLayerColor::create({c.r, c.g, c.b, 240}, sz, preset == "confetti" ? sz * 1.5f : sz);
        p->ignoreAnchorPointForPosition(false);
        p->setAnchorPoint({0.5f, 0.5f});
        p->setPosition({x, y});
        scene->addChild(p, 949);

        float angle = (static_cast<float>(i) / static_cast<float>(n)) * 6.283185f + static_cast<float>(i % 5) * 0.17f;
        float dist = 32.f + static_cast<float>((i * 29) % 80);
        if (preset == "ring") dist = 70.f;
        if (preset == "firework") dist = 55.f + static_cast<float>((i * 13) % 50);
        CCPoint delta{std::cos(angle) * dist, std::sin(angle) * dist};
        if (preset == "confetti") delta.y -= 28.f;
        float dur = 0.45f + static_cast<float>(i % 4) * 0.14f;
        p->runAction(CCSequence::create(
            CCSpawn::create(
                CCEaseSineOut::create(CCMoveBy::create(dur, delta)),
                CCRotateBy::create(dur, (i % 2 == 0 ? 240.f : -240.f)),
                CCFadeOut::create(dur),
                nullptr),
            CCRemoveSelf::create(),
            nullptr));
    }
}

void PaimonKernel::onAssetAnimate(
    std::string const& modId, std::string const& target, std::string const& anim, float speed) {
    for (auto& a : m_spawnedAssets) {
        if (!matchesAssetTarget(a, modId, target)) continue;
        a.loopAnim = (anim == "stop" || anim == "none") ? "" : anim;
        a.loopSpeed = std::clamp(speed, 0.1f, 6.f);
        if (a.loopAnim.empty()) {
            if (auto host = a.hostNode.lock()) {
                host->setPosition({a.x, a.y});
                host->setScale(a.scale);
                host->setRotation(a.rotation);
            }
            if (auto sp = a.visualSprite.lock()) {
                sp->setColor(a.color);
            }
        }
    }
}

void PaimonKernel::onAssetRemove(std::string const& modId, std::string const& target) {
    for (auto& a : m_spawnedAssets) {
        if (matchesAssetTarget(a, modId, target)) {
            if (auto host = a.hostNode.lock()) host->removeFromParent();
        }
    }
    m_spawnedAssets.erase(
        std::remove_if(m_spawnedAssets.begin(), m_spawnedAssets.end(),
            [&](SpawnedAssetEntry const& a) { return matchesAssetTarget(a, modId, target); }),
        m_spawnedAssets.end());
}

void PaimonKernel::applyModifiedNodeOnLayer(ModifiedNodeBackup& mn, CCNode* layerNode) {
    if (!layerNode || mn.nodeId.empty()) return;
    CCNode* target = layerNode->getChildByIDRecursive(mn.nodeId);
    if (!target) return;

    if (!mn.hasCapturedOrig || mn.node.lock().data() != target) {
        // Another mod may already have moved this node: share its captured original so
        // restoring either mod returns the node to its true vanilla state.
        for (auto const& other : m_modifiedNodes) {
            if (&other == &mn || !other.hasCapturedOrig || other.node.lock().data() != target) continue;
            mn.origPos = other.origPos;
            mn.origScaleX = other.origScaleX;
            mn.origScaleY = other.origScaleY;
            mn.origVisible = other.origVisible;
            mn.origHasRgba = other.origHasRgba;
            mn.origOpacity = other.origOpacity;
            mn.origColor = other.origColor;
            mn.hasCapturedOrig = true;
            mn.node.reset(target);
            break;
        }
    }
    if (!mn.hasCapturedOrig || mn.node.lock().data() != target) {
        mn.origPos = target->getPosition();
        mn.origScaleX = target->getScaleX();
        mn.origScaleY = target->getScaleY();
        mn.origVisible = target->isVisible();
        if (auto* rgba = dynamic_cast<CCRGBAProtocol*>(target)) {
            mn.origHasRgba = true;
            mn.origOpacity = rgba->getOpacity();
            mn.origColor = rgba->getColor();
        } else {
            mn.origHasRgba = false;
        }
        mn.hasCapturedOrig = true;
        mn.node.reset(target);
    }

    target->setPosition({mn.origPos.x + mn.dx, mn.origPos.y + mn.dy});
    target->setScaleX(mn.origScaleX * mn.scale);
    target->setScaleY(mn.origScaleY * mn.scale);
    target->setVisible(mn.visible);
    if (auto* rgba = dynamic_cast<CCRGBAProtocol*>(target)) {
        rgba->setOpacity(static_cast<GLubyte>(std::clamp(mn.opacity, 0.f, 1.f) * 255.f));
        if (!(mn.color.r == 255 && mn.color.g == 255 && mn.color.b == 255)) {
            rgba->setColor(mn.color);
        }
    }
}

void PaimonKernel::restoreModifiedNode(ModifiedNodeBackup& mn) {
    if (!mn.hasCapturedOrig) return;
    if (auto target = mn.node.lock()) {
        target->setPosition(mn.origPos);
        target->setScaleX(mn.origScaleX);
        target->setScaleY(mn.origScaleY);
        target->setVisible(mn.origVisible);
        if (mn.origHasRgba) {
            if (auto* rgba = dynamic_cast<CCRGBAProtocol*>(target.data())) {
                rgba->setOpacity(mn.origOpacity);
                rgba->setColor(mn.origColor);
            }
        }
        // Re-apply edits from other mods that still target this node.
        CCNode* raw = target.data();
        for (auto& other : m_modifiedNodes) {
            if (&other == &mn || other.modId == mn.modId || other.node.lock().data() != raw) continue;
            if (auto* parent = raw->getParent()) {
                other.hasCapturedOrig = true;
                other.origPos = mn.origPos;
                raw->setPosition({mn.origPos.x + other.dx, mn.origPos.y + other.dy});
                raw->setScaleX(mn.origScaleX * other.scale);
                raw->setScaleY(mn.origScaleY * other.scale);
                raw->setVisible(other.visible);
                (void)parent;
            }
        }
    }
    mn.hasCapturedOrig = false;
    mn.node.reset();
}

void PaimonKernel::onSceneModifyNode(
    std::string const& modId, std::string const& nodeId, float dx, float dy,
    float scale, float opacity, bool visible, std::string const& colorHex) {
    if (nodeId.empty()) return;
    auto col = parseHexColor(colorHex);
    for (auto& mn : m_modifiedNodes) {
        if (mn.modId == modId && mn.nodeId == nodeId) {
            mn.dx = std::clamp(dx, -600.f, 600.f);
            mn.dy = std::clamp(dy, -400.f, 400.f);
            mn.scale = std::clamp(scale, 0.1f, 5.f);
            mn.opacity = std::clamp(opacity, 0.f, 1.f);
            mn.visible = visible;
            mn.color = col;
            if (auto layer = m_activeLayerNode.lock()) applyModifiedNodeOnLayer(mn, layer.data());
            return;
        }
    }
    if (std::count_if(m_modifiedNodes.begin(), m_modifiedNodes.end(),
            [&](ModifiedNodeBackup const& e) { return e.modId == modId; }) >= static_cast<long>(kMaxNodeEditsPerMod)) return;
    ModifiedNodeBackup mn;
    mn.modId = modId;
    mn.layerName = m_currentScreen;
    mn.nodeId = nodeId;
    mn.dx = std::clamp(dx, -600.f, 600.f);
    mn.dy = std::clamp(dy, -400.f, 400.f);
    mn.scale = std::clamp(scale, 0.1f, 5.f);
    mn.opacity = std::clamp(opacity, 0.f, 1.f);
    mn.visible = visible;
    mn.color = col;
    m_modifiedNodes.push_back(std::move(mn));
    if (auto layer = m_activeLayerNode.lock()) applyModifiedNodeOnLayer(m_modifiedNodes.back(), layer.data());
}

void PaimonKernel::onSceneRestoreNode(std::string const& modId, std::string const& nodeId) {
    for (auto& mn : m_modifiedNodes) {
        if (mn.modId == modId && (nodeId == "*" || mn.nodeId == nodeId)) {
            restoreModifiedNode(mn);
        }
    }
    m_modifiedNodes.erase(
        std::remove_if(m_modifiedNodes.begin(), m_modifiedNodes.end(),
            [&](ModifiedNodeBackup const& mn) {
                return mn.modId == modId && (nodeId == "*" || mn.nodeId == nodeId);
            }),
        m_modifiedNodes.end());
}

bool PaimonKernel::canNavigateNow() const {
    // Replacing the scene from inside a level or the editor skips their exit logic
    // (PlayLayer::onQuit / editor save) and can crash GD.
    if (m_navCooldown > 0.f) return false;
    if (m_currentScreen == "PlayLayer" || m_currentScreen == "LevelEditorLayer" || m_currentScreen == "PauseLayer") return false;
    if (m_activePlayLayer.get()) return false;
    auto* dir = CCDirector::get();
    if (!dir) return false;
    auto* running = dir->getRunningScene();
    if (!running || typeinfo_cast<CCTransitionScene*>(running)) return false;
    if (dir->getNextScene()) return false;
    if (GameManager::sharedState() && GameManager::sharedState()->getEditorLayer()) return false;
    return true;
}

void PaimonKernel::onSceneGotoLayer(std::string const&, std::string const& layer) {
    if (!canNavigateNow()) return;
    auto* dir = CCDirector::get();
    if (!dir) return;
    CCScene* nextScene = nullptr;
    if (layer == "MenuLayer") nextScene = MenuLayer::scene(false);
    else if (layer == "CreatorLayer") nextScene = CreatorLayer::scene();
    else if (layer == "GJGarageLayer") nextScene = GJGarageLayer::scene();
    else if (layer == "LevelSearchLayer") nextScene = LevelSearchLayer::scene(0);
    else if (layer == "LevelSelectLayer") nextScene = LevelSelectLayer::scene(0);
    if (!nextScene) return;
    m_navCooldown = 0.6f;
    dir->replaceScene(CCTransitionFade::create(0.3f, nextScene));
}

void PaimonKernel::onNotify(std::string const&, std::string const& text, std::string const& style) {
    NotificationIcon icon = NotificationIcon::Info;
    if (style == "success") icon = NotificationIcon::Success;
    else if (style == "warning") icon = NotificationIcon::Warning;
    else if (style == "error") icon = NotificationIcon::Error;
    PaimonNotify::show(text, icon);
}

void PaimonKernel::onBanner(
    std::string const&, std::string const& title, std::string const& subtitle,
    std::string const& colorHex, float duration) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    auto win = CCDirector::get()->getWinSize();
    auto col = parseHexColor(colorHex);

    auto* root = CCNode::create();
    root->setContentSize({230.f, 38.f});
    root->setAnchorPoint({0.5f, 1.f});
    root->setPosition({win.width * 0.5f, win.height + 44.f});

    auto* bg = paimon::ui::makeInset({230.f, 38.f}, 210);
    bg->setPosition({0.f, 0.f});
    root->addChild(bg, 0);

    auto* accent = CCLayerColor::create({col.r, col.g, col.b, 230}, 230.f, 3.f);
    accent->setPosition({0.f, 35.f});
    root->addChild(accent, 1);

    auto* tLbl = paimon::ui::makeLabel(title.c_str(), 214.f, 0.44f, col);
    tLbl->setPosition({115.f, 24.f});
    root->addChild(tLbl, 2);

    if (!subtitle.empty()) {
        auto* sLbl = paimon::ui::makeLabel(subtitle.c_str(), 214.f, 0.30f, paimon::ui::palette::text);
        sLbl->setPosition({115.f, 10.f});
        root->addChild(sLbl, 2);
    }

    scene->addChild(root, 955);
    root->runAction(CCSequence::create(
        CCEaseBackOut::create(CCMoveTo::create(0.32f, {win.width * 0.5f, win.height - 8.f})),
        CCDelayTime::create(std::max(0.2f, duration - 0.6f)),
        CCEaseBackIn::create(CCMoveTo::create(0.28f, {win.width * 0.5f, win.height + 46.f})),
        CCRemoveSelf::create(),
        nullptr));
}

void PaimonKernel::applyHudToCurrentScene(HudSpec& spec) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    auto existing = spec.node.lock();
    if (existing && existing->getParent() == scene) {
        existing->setString(spec.text.c_str());
        existing->setColor(spec.color);
        existing->setScale(spec.scale);
        return;
    }
    if (existing) existing->removeFromParent();

    int slotIdx = 0;
    for (auto const& other : m_hudSpecs) {
        if (&other == &spec) break;
        if (other.anchor == spec.anchor) ++slotIdx;
    }

    auto* lbl = CCLabelBMFont::create(spec.text.c_str(), "bigFont.fnt");
    if (!lbl) return;
    auto win = CCDirector::get()->getWinSize();
    lbl->setScale(spec.scale);
    lbl->setColor(spec.color);
    lbl->setAnchorPoint(anchorAlign(spec.anchor));
    lbl->setPosition(anchorPosition(spec.anchor, win, slotIdx));
    lbl->setID(("paimon-mod-hud-" + spec.modId + "-" + spec.id).c_str());
    scene->addChild(lbl, 950);
    spec.node.reset(lbl);
}

void PaimonKernel::onHudText(
    std::string const& modId, std::string const& id, std::string const& text,
    std::string const& anchor, std::string const& colorHex, float scale) {
    auto col = parseHexColor(colorHex);
    for (auto& s : m_hudSpecs) {
        if (s.modId == modId && s.id == id) {
            s.text = text;
            s.anchor = anchor;
            s.color = col;
            s.scale = scale;
            applyHudToCurrentScene(s);
            return;
        }
    }
    if (std::count_if(m_hudSpecs.begin(), m_hudSpecs.end(),
            [&](HudSpec const& e) { return e.modId == modId; }) >= static_cast<long>(kMaxHudsPerMod)) return;
    HudSpec spec;
    spec.modId = modId;
    spec.id = id;
    spec.text = text;
    spec.anchor = anchor;
    spec.color = col;
    spec.scale = scale;
    m_hudSpecs.push_back(std::move(spec));
    applyHudToCurrentScene(m_hudSpecs.back());
}

void PaimonKernel::applyHudBarToCurrentScene(HudBarSpec& spec) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    float frac = std::clamp(spec.value / std::max(0.001f, spec.maxVal), 0.f, 1.f);
    constexpr float kBarW = 112.f;
    constexpr float kBarH = 14.f;

    auto existing = spec.rootNode.lock();
    if (existing && existing->getParent() == scene) {
        if (auto fill = spec.fillNode.lock()) {
            fill->setContentSize({kBarW * frac, kBarH - 4.f});
            fill->setColor(spec.color);
        }
        if (auto lbl = spec.labelNode.lock()) {
            lbl->setString(fmt::format("{} {:.0f}%", spec.label, frac * 100.f).c_str());
        }
        return;
    }
    if (existing) existing->removeFromParent();

    int slotIdx = 0;
    for (auto const& other : m_hudBars) {
        if (&other == &spec) break;
        if (other.anchor == spec.anchor) ++slotIdx;
    }

    auto win = CCDirector::get()->getWinSize();
    auto* root = CCNode::create();
    root->setContentSize({kBarW + 4.f, kBarH});
    root->setAnchorPoint(anchorAlign(spec.anchor));
    root->setPosition(anchorPosition(spec.anchor, win, slotIdx, 20.f));

    auto* track = CCLayerColor::create({15, 18, 28, 190}, kBarW + 4.f, kBarH);
    track->setPosition({0.f, 0.f});
    root->addChild(track, 0);

    auto* fill = CCLayerColor::create({spec.color.r, spec.color.g, spec.color.b, 225}, kBarW * frac, kBarH - 4.f);
    fill->setPosition({2.f, 2.f});
    root->addChild(fill, 1);

    auto* lbl = paimon::ui::makeLabel(
        fmt::format("{} {:.0f}%", spec.label, frac * 100.f).c_str(),
        kBarW - 4.f, 0.28f, paimon::ui::palette::text);
    lbl->setPosition({(kBarW + 4.f) * 0.5f, kBarH * 0.5f});
    root->addChild(lbl, 2);

    scene->addChild(root, 950);
    spec.rootNode.reset(root);
    spec.fillNode.reset(fill);
    spec.labelNode.reset(lbl);
}

void PaimonKernel::onHudBar(
    std::string const& modId, std::string const& id, std::string const& label,
    float value, float maxVal, std::string const& anchor, std::string const& colorHex) {
    auto col = parseHexColor(colorHex);
    for (auto& b : m_hudBars) {
        if (b.modId == modId && b.id == id) {
            b.label = label;
            b.value = value;
            b.maxVal = maxVal;
            b.anchor = anchor;
            b.color = col;
            applyHudBarToCurrentScene(b);
            return;
        }
    }
    if (std::count_if(m_hudBars.begin(), m_hudBars.end(),
            [&](HudBarSpec const& e) { return e.modId == modId; }) >= static_cast<long>(kMaxBarsPerMod)) return;
    HudBarSpec spec;
    spec.modId = modId;
    spec.id = id;
    spec.label = label;
    spec.value = value;
    spec.maxVal = maxVal;
    spec.anchor = anchor;
    spec.color = col;
    m_hudBars.push_back(std::move(spec));
    applyHudBarToCurrentScene(m_hudBars.back());
}

void PaimonKernel::onHudAnimate(std::string const& modId, std::string const& id, std::string const& anim) {
    for (auto& s : m_hudSpecs) {
        if (s.modId != modId || s.id != id) continue;
        auto node = s.node.lock();
        if (!node) continue;
        float base = s.scale;
        if (anim == "bounce") {
            node->runAction(CCSequence::create(
                CCMoveBy::create(0.08f, {0.f, 6.f}),
                CCEaseBounceOut::create(CCMoveBy::create(0.22f, {0.f, -6.f})),
                nullptr));
        } else if (anim == "shake") {
            node->runAction(CCSequence::create(
                CCMoveBy::create(0.04f, {4.f, 0.f}),
                CCMoveBy::create(0.04f, {-8.f, 0.f}),
                CCMoveBy::create(0.04f, {4.f, 0.f}),
                nullptr));
        } else {
            node->runAction(CCSequence::create(
                CCScaleTo::create(0.09f, base * 1.28f),
                CCEaseSineOut::create(CCScaleTo::create(0.16f, base)),
                nullptr));
        }
    }
}

void PaimonKernel::onHudRemove(std::string const& modId, std::string const& id) {
    for (auto& s : m_hudSpecs) {
        if (s.modId == modId && s.id == id) {
            if (auto node = s.node.lock()) node->removeFromParent();
        }
    }
    m_hudSpecs.erase(
        std::remove_if(m_hudSpecs.begin(), m_hudSpecs.end(),
            [&](HudSpec const& s) { return s.modId == modId && s.id == id; }),
        m_hudSpecs.end());

    for (auto& b : m_hudBars) {
        if (b.modId == modId && b.id == id) {
            if (auto node = b.rootNode.lock()) node->removeFromParent();
        }
    }
    m_hudBars.erase(
        std::remove_if(m_hudBars.begin(), m_hudBars.end(),
            [&](HudBarSpec const& b) { return b.modId == modId && b.id == id; }),
        m_hudBars.end());

    auto dropById = [&](auto& vec) {
        vec.erase(std::remove_if(vec.begin(), vec.end(), [&](auto const& e) {
            if (e.modId != modId || e.id != id) return false;
            if (auto n = e.node.lock()) n->removeFromParent();
            return true;
        }), vec.end());
    };
    dropById(m_countdowns);
    dropById(m_typewriters);
}

void PaimonKernel::mountMenuButtonsOnLayer(std::string const& layerName, CCNode* layerNode) {
    if (!layerNode) return;
    auto* menu = typeinfo_cast<CCMenu*>(layerNode->getChildByID("paimon-mods-injected-menu"_spr));
    int index = 0;
    for (auto& spec : m_menuButtons) {
        if (spec.layer != layerName) continue;
        if (auto existing = spec.node.lock(); existing && existing->getParent()) {
            ++index;
            continue;
        }
        if (!menu) {
            menu = CCMenu::create();
            menu->setID("paimon-mods-injected-menu"_spr);
            menu->setPosition({0.f, 0.f});
            layerNode->addChild(menu, 80);
        }
        auto win = CCDirector::get()->getWinSize();
        std::string capturedBtnId = spec.buttonId;
        auto* btn = paimon::ui::makeButton(
            spec.label.c_str(),
            [capturedBtnId] {
                PaimonKernel::get().dispatchEvent({EVT_BUTTON_CLICKED, capturedBtnId, 0.0});
            },
            paimon::ui::Btn::Cyan, 0.f, 0.5f);
        if (!btn) continue;
        btn->setPosition({win.width - 52.f, win.height - 54.f - static_cast<float>(index) * 26.f});
        menu->addChild(btn);
        spec.node.reset(btn);
        ++index;
    }
}

void PaimonKernel::onMenuButton(
    std::string const& modId, std::string const& buttonId,
    std::string const& label, std::string const& layer) {
    for (auto& b : m_menuButtons) {
        if (b.modId == modId && b.buttonId == buttonId) {
            b.label = label;
            b.layer = layer;
            if (auto layerNode = m_activeLayerNode.lock(); layerNode && m_currentScreen == layer) {
                mountMenuButtonsOnLayer(layer, layerNode.data());
            }
            return;
        }
    }
    if (std::count_if(m_menuButtons.begin(), m_menuButtons.end(),
            [&](MenuButtonSpec const& e) { return e.modId == modId; }) >= static_cast<long>(kMaxButtonsPerMod)) return;
    MenuButtonSpec spec;
    spec.modId = modId;
    spec.buttonId = buttonId;
    spec.label = label;
    spec.layer = layer;
    m_menuButtons.push_back(std::move(spec));
    if (auto layerNode = m_activeLayerNode.lock(); layerNode && m_currentScreen == layer) {
        mountMenuButtonsOnLayer(layer, layerNode.data());
    }
}

void PaimonKernel::onHudOpacity(std::string const& modId, float opacity) {
    m_stateStack.layerFor(modId).hudOpacity = std::clamp(opacity, 0.f, 1.f);
}

void PaimonKernel::onAlert(std::string const&, std::string const& title, std::string const& message) {
    if (m_alertCooldown > 0.f) return;
    // A popup in the middle of a run steals input; only allow it while paused or outside levels.
    if (m_activePlayLayer.get() && m_currentScreen != "PauseLayer") return;
    m_alertCooldown = 3.0f;
    FLAlertLayer::create(title.c_str(), message, "OK")->show();
}

void PaimonKernel::onScreenTint(
    std::string const& modId, std::string const& colorHex, float opacity, float duration) {
    auto c = parseHexColor(colorHex);
    ScreenTintState t;
    t.r = c.r; t.g = c.g; t.b = c.b;
    t.opacity = std::clamp(opacity, 0.f, 0.85f);
    t.remainingSec = duration;
    t.totalSec = duration;
    t.timed = duration > 0.f;
    m_stateStack.layerFor(modId).screenTint = t;
}

void PaimonKernel::onFlash(
    std::string const& modId, std::string const& colorHex, float opacity, float duration) {
    auto c = parseHexColor(colorHex);
    ScreenTintState t;
    t.r = c.r; t.g = c.g; t.b = c.b;
    t.opacity = std::clamp(opacity, 0.05f, 0.85f);
    t.remainingSec = duration;
    t.totalSec = std::max(0.05f, duration);
    t.timed = true;
    t.fadeOut = true;
    m_stateStack.layerFor(modId).flash = t;
}

void PaimonKernel::onCameraShake(std::string const& modId, float intensity, float duration) {
    m_stateStack.layerFor(modId).cameraShake = CameraShakeState{intensity, duration};
}

void PaimonKernel::onCameraZoom(std::string const& modId, float zoom, float duration) {
    m_stateStack.layerFor(modId).cameraZoom = CameraZoomState{zoom, duration, std::max(0.1f, duration)};
}

void PaimonKernel::onShaderFx(
    std::string const& modId, std::string const& effect, float intensity, float duration) {
    if (effect == "clear") {
        m_stateStack.layerFor(modId).shaderFx.reset();
        return;
    }
    m_stateStack.layerFor(modId).shaderFx = ShaderFxState{
        effect, std::clamp(intensity, 0.f, 1.f), duration, duration > 0.f
    };
}

void PaimonKernel::onParticles(
    std::string const&, std::string const& preset, int count, std::string const& colorHex) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    auto win = CCDirector::get()->getWinSize();
    auto baseCol = parseHexColor(colorHex);
    int n = std::clamp(count, 6, 50);
    if (!reserveParticles(n, preset == "snow" ? 1.9f : 1.1f)) return;

    for (int i = 0; i < n; ++i) {
        ccColor3B c = baseCol;
        if (preset == "confetti") {
            c = hsvToRgb(static_cast<float>(i) / static_cast<float>(n), 0.9f, 1.f);
        } else if (preset == "snow") {
            c = {235, 248, 255};
        } else if (preset == "hearts") {
            c = {255, 95, 160};
        }

        float sz = (preset == "sparks") ? 3.5f : 5.5f;
        auto* p = CCLayerColor::create({c.r, c.g, c.b, 240}, sz, preset == "confetti" ? sz * 1.6f : sz);
        p->ignoreAnchorPointForPosition(false);
        p->setAnchorPoint({0.5f, 0.5f});

        float angle = (static_cast<float>(i) / static_cast<float>(n)) * 6.283185f + static_cast<float>(i % 5) * 0.13f;
        float dist = 45.f + static_cast<float>((i * 37) % 110);
        CCPoint startPos{win.width * 0.5f, win.height * 0.55f};
        CCPoint delta{std::cos(angle) * dist, std::sin(angle) * dist};
        if (preset == "snow") {
            startPos = CCPoint{static_cast<float>((i * 53) % static_cast<int>(win.width)), win.height + 10.f};
            delta = CCPoint{static_cast<float>((i % 7) - 3) * 18.f, -(win.height + 20.f)};
        } else if (preset == "confetti") {
            delta.y -= 40.f;
        }

        p->setPosition(startPos);
        scene->addChild(p, 948);
        float dur = (preset == "snow") ? 1.8f : (0.55f + static_cast<float>(i % 4) * 0.15f);
        p->runAction(CCSequence::create(
            CCSpawn::create(
                CCEaseSineOut::create(CCMoveBy::create(dur, delta)),
                CCRotateBy::create(dur, (i % 2 == 0 ? 280.f : -280.f)),
                CCFadeOut::create(dur),
                nullptr),
            CCRemoveSelf::create(),
            nullptr));
    }
}

void PaimonKernel::onRainbowHud(std::string const& modId, bool enabled, float speed) {
    m_stateStack.layerFor(modId).rainbowHud = RainbowHudState{enabled, speed};
    if (!enabled) {
        if (auto* pl = m_activePlayLayer.get(); pl && pl->m_percentageLabel) {
            pl->m_percentageLabel->setColor({255, 255, 255});
        }
    }
}

void PaimonKernel::onClearFx(std::string const& modId) {
    m_stateStack.clearVisualFor(modId);
}

void PaimonKernel::onPlaySfx(
    std::string const&, std::string const& sound, float volume, float pitch) {
    if (sound.empty() || !reserveSfx()) return;
    if (auto* engine = FMODAudioEngine::sharedEngine()) {
        engine->playEffect(sound, pitch, 0.f, std::clamp(volume, 0.f, 1.f));
    }
}

void PaimonKernel::onMusicVolume(std::string const& modId, float volume) {
    m_stateStack.layerFor(modId).musicVolume = std::clamp(volume, 0.f, 1.f);
    applyAudioMix();
}

void PaimonKernel::onSfxVolume(std::string const& modId, float volume) {
    m_stateStack.layerFor(modId).sfxVolume = std::clamp(volume, 0.f, 1.f);
    applyAudioMix();
}

void PaimonKernel::onMusicPitch(std::string const& modId, float pitch) {
    m_stateStack.layerFor(modId).musicPitch = std::clamp(pitch, 0.5f, 2.f);
    applyAudioMix();
}

void PaimonKernel::onResetAudioMix(std::string const& modId) {
    m_stateStack.clearAudioFor(modId);
    applyAudioMix();
}

void PaimonKernel::onSetTimeScale(std::string const& modId, float scale) {
    auto& l = m_stateStack.layerFor(modId);
    l.timeScale = std::clamp(scale, 0.25f, 2.5f);
    l.forcesSafeMode = true;
}

void PaimonKernel::onSetPlayerScale(std::string const& modId, float scale) {
    auto& l = m_stateStack.layerFor(modId);
    l.playerScale = std::clamp(scale, 0.4f, 2.2f);
    l.forcesSafeMode = true;
}

void PaimonKernel::onSetGravityMult(std::string const& modId, float mult) {
    auto& l = m_stateStack.layerFor(modId);
    l.gravityMult = std::clamp(mult, 0.3f, 2.5f);
    l.forcesSafeMode = true;
}

void PaimonKernel::onSetPlayerTint(std::string const& modId, std::string const& colorHex) {
    auto c = parseHexColor(colorHex);
    auto& l = m_stateStack.layerFor(modId);
    l.playerTint = RgbTint{c.r, c.g, c.b};
    l.forcesSafeMode = true;
}

void PaimonKernel::onSetPlayerOpacity(std::string const& modId, float opacity) {
    auto& l = m_stateStack.layerFor(modId);
    l.playerOpacity = std::clamp(opacity, 0.1f, 1.f);
    l.forcesSafeMode = true;
}

void PaimonKernel::onResetSandbox(std::string const& modId) {
    m_stateStack.clearSandboxFor(modId);
}

void PaimonKernel::onPetReact(std::string const&, std::string const& mood) {
    auto& pm = PetManager::get();
    if (!pm.config().enabled) return;
    PetGesture g = PetGesture::Happy;
    if (mood == "spin") g = PetGesture::Spin;
    else if (mood == "shock") g = PetGesture::Surprised;
    else if (mood == "jump" || mood == "celebrate") g = PetGesture::Celebrate;
    else if (mood == "wave") g = PetGesture::Wave;
    else if (mood == "love") g = PetGesture::Love;
    pm.triggerGesture(g);
}

void PaimonKernel::onPetSay(std::string const&, std::string const& text) {
    auto& pm = PetManager::get();
    if (!pm.config().enabled || text.empty()) return;
    pm.showSpeechBubble(text, true);
}

void PaimonKernel::onCopyClipboard(std::string const&, std::string const& text) {
    if (m_clipboardCooldown > 0.f) return;
    m_clipboardCooldown = 1.5f;
    geode::utils::clipboard::write(text);
}

void PaimonKernel::onOpenHubTab(std::string const&, std::string const& tab) {
    if (!canNavigateNow()) return;
    m_navCooldown = 0.6f;
    int idx = 3;
    if (tab == "home") idx = 0;
    else if (tab == "forum") idx = 1;
    else if (tab == "ideas") idx = 2;
    PaimonHubLayer::openAtTab(idx);
}

void PaimonKernel::onLog(std::string const& modId, std::string const& message) {
    log::debug("[PaimonMod:{}] {}", modId, message);
}

void PaimonKernel::onModFault(std::string const& modId, std::string const& blockId, std::string const& reason) {
    log::warn("[PaimonKernel] Mod '{}' faulted at block '{}': {}", modId, blockId, reason);
    rollbackModResources(modId);
    recomputeEventMask();
    PaimonNotify::show(
        fmt::format(fmt::runtime(tx("Mod '{}' detenido por seguridad ({})", "Mod '{}' stopped for safety ({})")), modId, blockId.empty() ? "watchdog" : blockId),
        NotificationIcon::Error);
}

void PaimonKernel::updateVisualOverlay(float dt) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;

    auto eff = m_stateStack.composite();
    m_fxAnimPhase += dt * 18.f;

    // Camera zoom / shake. The scene transform is only reset when a Paimon Mod changed
    // it, so other Geode mods (and GD transitions) keep control of the scene otherwise.
    bool const transition = typeinfo_cast<CCTransitionScene*>(scene) != nullptr;
    bool const zoomActive = eff.cameraZoom && eff.cameraZoom->remainingSec > 0.f;
    bool const shakeActive = eff.cameraShake && eff.cameraShake->remainingSec > 0.f;
    if (!transition && (zoomActive || shakeActive)) {
        m_ownsSceneTransform = true;
        if (zoomActive) {
            float t = std::clamp(eff.cameraZoom->remainingSec / std::max(0.05f, eff.cameraZoom->totalSec), 0.f, 1.f);
            scene->setScale(1.f + (eff.cameraZoom->zoom - 1.f) * t);
        } else {
            scene->setScale(1.f);
        }
        if (shakeActive) {
            float mag = eff.cameraShake->intensity;
            scene->setPosition({std::sin(m_fxAnimPhase * 2.3f) * mag, std::cos(m_fxAnimPhase * 3.1f) * mag * 0.7f});
        } else {
            scene->setPosition({0.f, 0.f});
        }
    } else if (m_ownsSceneTransform) {
        scene->setScale(1.f);
        scene->setPosition({0.f, 0.f});
        m_ownsSceneTransform = false;
    }

    bool needsOverlay = eff.screenTint.has_value() || eff.flash.has_value() || eff.shaderFx.has_value();
    auto overlay = m_fxOverlay.lock();
    if (!needsOverlay) {
        if (overlay) {
            overlay->removeFromParent();
            m_fxOverlay.reset();
        }
        return;
    }

    if (!overlay || overlay->getParent() != scene) {
        if (overlay) overlay->removeFromParent();
        auto* layer = CCLayerColor::create({0, 0, 0, 0});
        layer->setID("paimon-mods-fx-overlay"_spr);
        scene->addChild(layer, 940);
        m_fxOverlay.reset(layer);
        overlay = layer;
    }

    ccColor3B color{255, 255, 255};
    float alpha = 0.f;
    if (eff.screenTint) {
        color = {eff.screenTint->r, eff.screenTint->g, eff.screenTint->b};
        alpha = eff.screenTint->opacity;
    }
    if (eff.shaderFx) {
        float pulse = 0.5f + 0.5f * std::sin(m_fxAnimPhase * 1.7f);
        float fxAlpha = eff.shaderFx->intensity * (0.18f + 0.14f * pulse);
        if (eff.shaderFx->effect == "glitch") {
            color = (pulse > 0.5f) ? ccColor3B{255, 45, 130} : ccColor3B{45, 240, 255};
        } else if (eff.shaderFx->effect == "bloom") {
            color = {255, 245, 210};
        } else if (eff.shaderFx->effect == "vignette") {
            color = {18, 12, 32};
        } else if (eff.shaderFx->effect == "chromatic") {
            color = (pulse > 0.5f) ? ccColor3B{255, 70, 70} : ccColor3B{70, 120, 255};
        } else if (eff.shaderFx->effect == "neon") {
            color = hsvToRgb(std::fmod(m_fxAnimPhase * 0.04f, 1.f), 0.9f, 1.f);
        } else {
            color = {160, 110, 255};
        }
        alpha = std::max(alpha, fxAlpha);
    }
    if (eff.flash && eff.flash->remainingSec > 0.f) {
        float fade = std::clamp(eff.flash->remainingSec / std::max(0.05f, eff.flash->totalSec), 0.f, 1.f);
        float fAlpha = eff.flash->opacity * fade;
        if (fAlpha >= alpha) {
            color = {eff.flash->r, eff.flash->g, eff.flash->b};
            alpha = fAlpha;
        }
    }
    overlay->setColor(color);
    overlay->setOpacity(static_cast<GLubyte>(std::clamp(alpha, 0.f, 0.78f) * 255.f));
}

void PaimonKernel::updateTryBanner() {
    auto existing = m_tryBanner.lock();
    if (m_ephemeralId.empty()) {
        if (existing) {
            existing->removeFromParent();
            m_tryBanner.reset();
        }
        return;
    }
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    if (existing && existing->getParent() == scene) return;
    if (existing) existing->removeFromParent();

    auto const* mod = findMod(m_ephemeralId);
    if (!mod) return;

    auto win = CCDirector::get()->getWinSize();
    auto* bar = CCNode::create();
    bar->setID("paimon-mods-try-banner"_spr);
    bar->setContentSize({290.f, 24.f});
    bar->setAnchorPoint({0.5f, 0.f});
    bar->setPosition({win.width * 0.5f, 6.f});

    auto* bg = paimon::ui::makeInset({290.f, 24.f}, 185);
    bg->setPosition({0.f, 0.f});
    bar->addChild(bg, 0);

    auto* lbl = paimon::ui::makeLabel(
        fmt::format(fmt::runtime(tx("Probando: {}", "Testing: {}")), mod->document.manifest.name).c_str(),
        145.f, 0.34f, paimon::ui::palette::warning);
    lbl->setAnchorPoint({0.f, 0.5f});
    lbl->setPosition({8.f, 12.f});
    bar->addChild(lbl, 1);

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    bar->addChild(menu, 2);

    auto* keepBtn = paimon::ui::makeButton(tx("Instalar", "Install"), [] {
        auto r = PaimonKernel::get().commitEphemeral();
        PaimonNotify::show(r.ok ? tx("Mod instalado en caliente!", "Mod hot-installed!") : r.error,
                           r.ok ? NotificationIcon::Success : NotificationIcon::Error);
    }, paimon::ui::Btn::Green, 58.f, 0.42f);
    keepBtn->setPosition({198.f, 12.f});
    menu->addChild(keepBtn);

    auto* dropBtn = paimon::ui::makeButton(tx("Quitar", "Remove"), [] {
        PaimonKernel::get().discardEphemeral();
        PaimonNotify::show(tx("Prueba descartada y limpiada.", "Trial discarded and cleaned up."), NotificationIcon::Info);
    }, paimon::ui::Btn::Red, 52.f, 0.42f);
    dropBtn->setPosition({258.f, 12.f});
    menu->addChild(dropBtn);

    scene->addChild(bar, 960);
    m_tryBanner.reset(bar);
}

void PaimonKernel::persistSingleMod(InstalledModEntry const& entry) const {
    if (entry.isEphemeral) return;
    std::string fname = entry.localFile.empty() ? (entry.id + ".pmod") : entry.localFile;
    std::string payload = serializePmodJson(entry.document, true);
    paimon::file::writeAtomically(modsDirectory() / fname, payload);
}

void PaimonKernel::loadDiskState() {
    auto dir = modsDirectory();
    std::error_code ec;

    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        auto const& entry = *it;
        std::error_code fileEc;
        if (!entry.is_regular_file(fileEc) || fileEc || entry.path().extension() != ".pmod") continue;
        auto bytes = paimon::file::readBytes(entry.path(), AstLimits::kMaxSourceBytes);
        if (bytes.empty()) continue;
        std::string text(reinterpret_cast<char const*>(bytes.data()), bytes.size());
        auto parsed = parsePmodJson(text);
        if (!parsed.ok) continue;
        installFromDocument(std::move(parsed.doc), false, "", false,
            paimon::paths::toUtf8(entry.path().filename()));
    }

    auto statePath = dir / "state.json";
    auto rawBytes = paimon::file::readBytes(statePath, 1024 * 1024);
    if (rawBytes.empty()) return;
    std::string rawState(reinterpret_cast<char const*>(rawBytes.data()), rawBytes.size());
    auto jsonOpt = PaiJson::parse(rawState);
    if (!jsonOpt || !jsonOpt->isObject()) return;
    auto const* modsObj = jsonOpt->get("mods");
    if (!modsObj || !modsObj->isObject()) return;

    for (auto const& [id, meta] : *modsObj->asObject()) {
        auto* entry = findModMut(id);
        if (!entry || !meta.isObject()) continue;
        if (auto const* sid = meta.get("storeId")) entry->storeId = sid->asString();
        if (auto const* q = meta.get("quarantined")) entry->isQuarantined = q->asBool(false);
        if (auto const* sets = meta.get("settings"); sets && sets->isObject() && entry->vm) {
            for (auto const& [k, v] : *sets->asObject()) entry->vm->setSettingValue(k, v.asString());
        }
        if (auto const* pers = meta.get("persist"); pers && pers->isObject() && entry->vm) {
            std::map<std::string, std::string> pmap;
            for (auto const& [k, v] : *pers->asObject()) pmap[k] = v.asString();
            entry->vm->loadPersistMap(pmap);
        }
        bool en = meta.get("enabled") ? meta.get("enabled")->asBool(false) : false;
        if (en && !entry->isQuarantined) entry->enabled = true;
    }
}

void PaimonKernel::saveDiskState() const {
    PaiJson::Object root;
    PaiJson::Object modsObj;
    for (auto const& m : m_mods) {
        if (m->isEphemeral) continue;
        PaiJson::Object mo;
        mo["enabled"] = PaiJson(m->enabled);
        mo["storeId"] = PaiJson(m->storeId);
        mo["quarantined"] = PaiJson(m->isQuarantined);
        if (m->vm) {
            PaiJson::Object sets;
            for (auto const& [k, v] : m->vm->allSettings()) sets[k] = PaiJson(v);
            mo["settings"] = PaiJson(std::move(sets));
            PaiJson::Object pers;
            for (auto const& [k, v] : m->vm->persistMap()) pers[k] = PaiJson(v);
            mo["persist"] = PaiJson(std::move(pers));
        }
        modsObj[m->id] = PaiJson(std::move(mo));
    }
    root["mods"] = PaiJson(std::move(modsObj));
    auto path = modsDirectory() / "state.json";
    PaiJson snapshot(std::move(root));

    // Serialize and write off the main thread; skip stale snapshots if a newer
    // save was requested while this worker was waiting.
    static std::atomic<uint64_t> s_seq{0};
    static std::atomic<uint64_t> s_latest{0};
    static std::mutex s_writeMutex;
    uint64_t const seq = s_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
    s_latest.store(seq, std::memory_order_release);
    auto write = [path, snapshot = std::move(snapshot), seq]() mutable {
        std::lock_guard<std::mutex> lock(s_writeMutex);
        if (seq != s_latest.load(std::memory_order_acquire)) return;
        paimon::file::writeAtomically(path, snapshot.dump(true));
    };
    if (!paimon::ThreadTracker::get().spawnWithPolicy(
            "PaimonKernelState", paimon::ThreadTracker::ShutdownPolicy::Join, write)) {
        write();
    }
}

ccColor3B PaimonKernel::parseHexColor(std::string const& hex) {
    std::string h = hex;
    if (!h.empty() && h[0] == '#') h.erase(h.begin());
    if (h.size() < 6) return {255, 255, 255};
    auto hexByte = [](std::string_view s) -> uint8_t {
        unsigned int v = 255;
        std::sscanf(std::string(s).c_str(), "%02x", &v);
        return static_cast<uint8_t>(std::min(v, 255u));
    };
    return {hexByte(h.substr(0, 2)), hexByte(h.substr(2, 2)), hexByte(h.substr(4, 2))};
}

ccColor3B PaimonKernel::hsvToRgb(float h, float s, float v) {
    h = std::fmod(std::max(0.f, h), 1.f) * 6.f;
    int i = static_cast<int>(std::floor(h));
    float f = h - static_cast<float>(i);
    float p = v * (1.f - s);
    float q = v * (1.f - f * s);
    float t = v * (1.f - (1.f - f) * s);
    float r = v, g = t, b = p;
    switch (i % 6) {
        case 0: r = v; g = t; b = p; break;
        case 1: r = q; g = v; b = p; break;
        case 2: r = p; g = v; b = t; break;
        case 3: r = p; g = q; b = v; break;
        case 4: r = t; g = p; b = v; break;
        case 5: r = v; g = p; b = q; break;
    }
    return {
        static_cast<uint8_t>(std::clamp(r * 255.f, 0.f, 255.f)),
        static_cast<uint8_t>(std::clamp(g * 255.f, 0.f, 255.f)),
        static_cast<uint8_t>(std::clamp(b * 255.f, 0.f, 255.f))
    };
}

} // namespace paimon::mods

// ─────────────────────── PaiForge pass 5: catalog-driven blocks ───────────────────────

namespace paimon::mods {

namespace {

std::string argStr(std::vector<PaiValue> const& a, size_t i) { return i < a.size() ? a[i].asStr() : std::string(); }
double argNum(std::vector<PaiValue> const& a, size_t i) { return i < a.size() ? a[i].asNum() : 0.0; }
bool argBool(std::vector<PaiValue> const& a, size_t i) { return i < a.size() && a[i].asBool(); }
float argF(std::vector<PaiValue> const& a, size_t i, float lo, float hi) {
    return static_cast<float>(std::clamp(argNum(a, i), static_cast<double>(lo), static_cast<double>(hi)));
}

std::string hexOf(ccColor3B c) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", c.r, c.g, c.b);
    return buf;
}

bool isSafeSoundFile(std::string const& f) {
    if (f.empty() || f.size() > 64) return false;
    if (f.find('/') != std::string::npos || f.find('\\') != std::string::npos || f.find("..") != std::string::npos) return false;
    if (f.find(':') != std::string::npos) return false;
    auto dot = f.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = f.substr(dot);
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".ogg" || ext == ".mp3" || ext == ".wav";
}

} // namespace

size_t PaimonKernel::countAssetsFor(std::string const& modId) const {
    return static_cast<size_t>(std::count_if(m_spawnedAssets.begin(), m_spawnedAssets.end(),
        [&](SpawnedAssetEntry const& a) { return a.modId == modId; }));
}

bool PaimonKernel::reserveParticles(int count, float lifetime) {
    int live = 0;
    while (!m_particleWindows.empty() && m_particleWindows.front().first <= m_clock) m_particleWindows.pop_front();
    for (auto const& w : m_particleWindows) live += w.second;
    if (live + count > kMaxLiveParticles) return false;
    m_particleWindows.emplace_back(m_clock + static_cast<double>(lifetime) + 0.2, count);
    // keep the deque ordered by expiry for cheap pruning
    std::sort(m_particleWindows.begin(), m_particleWindows.end());
    return true;
}

bool PaimonKernel::reserveFloatingText(float lifetime) {
    while (!m_floatWindows.empty() && m_floatWindows.front() <= m_clock) m_floatWindows.pop_front();
    if (static_cast<int>(m_floatWindows.size()) >= kMaxLiveFloatingTexts) return false;
    m_floatWindows.push_back(m_clock + static_cast<double>(lifetime) + 0.2);
    std::sort(m_floatWindows.begin(), m_floatWindows.end());
    return true;
}

bool PaimonKernel::reserveSfx() {
    if (m_sfxFrame != m_frameCounter) {
        m_sfxFrame = m_frameCounter;
        m_sfxThisFrame = 0;
    }
    return ++m_sfxThisFrame <= 8;
}

void PaimonKernel::dispatchToMod(std::string const& modId, KernelEventPayload const& evt) {
    if (m_shuttingDown || !isKernelModuleEnabled()) return;
    auto* m = findModMut(modId);
    if (!m || !m->enabled || m->isQuarantined || !m->vm || m->vm->isFaulted()) return;
    safeDispatch(*m, evt);
}

void PaimonKernel::subscribeEcosystemEvents() {
    if (m_busSubscribed) return;
    m_busSubscribed = true;
    m_thumbBusHandle = paimon::EventBus::get().subscribe<paimon::ThumbnailBackgroundChangedEvent>(
        [](paimon::ThumbnailBackgroundChangedEvent const& e) {
            int levelId = e.levelID;
            geode::queueInMainThread([levelId] {
                if (paimon::isRuntimeShuttingDown()) return;
                auto& k = PaimonKernel::get();
                if (k.hasEvent(EVT_THUMB_LOADED)) k.dispatchEvent({EVT_THUMB_LOADED, "", static_cast<double>(levelId), {}});
            });
        });
    m_musicListenerToken = paimon::menumusic::MenuMusicPlayer::get().addListener([](std::string const& trackId) {
        std::string id = trackId;
        // Deferred: a handler that calls "next song" must not recurse into the player.
        geode::queueInMainThread([id] {
            if (paimon::isRuntimeShuttingDown()) return;
            auto& k = PaimonKernel::get();
            if (!k.hasEvent(EVT_MUSIC_TRACK)) return;
            std::string name = id;
            if (auto const* t = paimon::menumusic::MenuMusicPlayer::get().currentTrack()) {
                if (!t->displayName.empty()) name = t->displayName;
            }
            k.dispatchEvent({EVT_MUSIC_TRACK, id, 0.0, name});
        });
    });
}

void PaimonKernel::spawnParticle(CCNode* parent, ccColor3B color, CCPoint pos, CCPoint delta,
                                 float size, float dur, float spin) {
    if (!parent) return;
    auto* p = CCLayerColor::create({color.r, color.g, color.b, 235}, size, size);
    p->ignoreAnchorPointForPosition(false);
    p->setAnchorPoint({0.5f, 0.5f});
    p->setPosition(pos);
    parent->addChild(p, 949);
    p->runAction(CCSequence::create(
        CCSpawn::create(
            CCEaseSineOut::create(CCMoveBy::create(dur, delta)),
            CCRotateBy::create(dur, spin),
            CCFadeOut::create(dur),
            nullptr),
        CCRemoveSelf::create(),
        nullptr));
}

int PaimonKernel::effectiveLevelId() const {
    if (auto* pl = m_activePlayLayer.get(); pl && pl->m_level) return pl->m_level->m_levelID.value();
    return m_infoLevelId;
}

void PaimonKernel::applyBlurOverlay() {
    auto* scene = CCDirector::get()->getRunningScene();
    BlurSpec* strongest = nullptr;
    for (auto& b : m_blurs) {
        if (!strongest || b.intensity > strongest->intensity) strongest = &b;
    }
    // Only one live blur node: drop the ones that are not the strongest.
    for (auto& b : m_blurs) {
        if (&b == strongest) continue;
        if (auto n = b.node.lock()) n->removeFromParent();
        b.node.reset();
    }
    if (!strongest || !scene || typeinfo_cast<CCTransitionScene*>(scene)) return;
    auto existing = strongest->node.lock();
    if (existing && existing->getParent() == scene) return;
    if (existing) existing->removeFromParent();
    auto* node = paimon::paiblur::PaiblurNode::create(CCDirector::get()->getWinSize(),
        std::clamp(strongest->intensity, 0.5f, 10.f), std::clamp(strongest->darkness, 0.f, 0.9f));
    if (!node) return;
    node->setID("paimon-mods-blur"_spr);
    scene->addChild(node, 939);
    strongest->node.reset(static_cast<CCNode*>(node));
}

CCSprite* PaimonKernel::createThumbnailSprite(SpawnedAssetEntry& entry) {
    std::string key = fmt::format("{}:{}", entry.thumbLevelId, static_cast<int>(entry.thumbBlur));
    auto it = m_thumbTextures.find(key);
    if (it == m_thumbTextures.end() || !it->second) {
        requestThumbnailFor(entry);
        return CCSprite::create();
    }
    auto* spr = CCSprite::createWithTexture(it->second);
    if (!spr) return CCSprite::create();
    if (m_thumbFlipY.count(key)) spr->setFlipY(true);
    float w = spr->getContentSize().width;
    if (!entry.thumbScaled && w > 1.f) {
        entry.scale = std::clamp(entry.thumbWidth / w, 0.02f, 8.f);
        entry.thumbScaled = true;
    }
    return spr;
}

void PaimonKernel::requestThumbnailFor(SpawnedAssetEntry& entry) {
    int levelId = entry.thumbLevelId;
    if (levelId <= 0) return;
    int blur = static_cast<int>(entry.thumbBlur);
    std::string key = fmt::format("{}:{}", levelId, blur);
    if (m_thumbTextures.count(key) || m_thumbPending.count(key)) return;
    m_thumbPending.insert(key);

    auto deliver = [key, blur, levelId](CCTexture2D* raw) {
        Ref<CCTexture2D> tex = raw;
        geode::queueInMainThread([key, blur, levelId, tex] {
            if (paimon::isRuntimeShuttingDown()) return;
            auto& k = PaimonKernel::get();
            k.m_thumbPending.erase(key);
            if (!tex) return;
            auto store = [key](CCTexture2D* t, bool flipY) {
                auto& kk = PaimonKernel::get();
                if (!t) return;
                kk.m_thumbTextures[key] = t;
                if (flipY) kk.m_thumbFlipY.insert(key); else kk.m_thumbFlipY.erase(key);
                kk.m_thumbTextureLru.push_back(key);
                while (kk.m_thumbTextureLru.size() > 12) {
                    auto old = kk.m_thumbTextureLru.front();
                    kk.m_thumbTextureLru.pop_front();
                    if (std::find(kk.m_thumbTextureLru.begin(), kk.m_thumbTextureLru.end(), old) == kk.m_thumbTextureLru.end()) {
                        kk.m_thumbTextures.erase(old);
                        kk.m_thumbFlipY.erase(old);
                    }
                }
                for (auto& a : kk.m_spawnedAssets) {
                    if (a.isThumbnail && fmt::format("{}:{}", a.thumbLevelId, static_cast<int>(a.thumbBlur)) == key) {
                        kk.mountSpawnedAsset(a, true);
                    }
                }
            };
            if (blur <= 0) {
                store(tex, false);
                return;
            }
            auto sz = tex->getContentSize();
            BlurSystem::getInstance()->buildGaussianBlurAsync(tex, sz, static_cast<float>(blur),
                fmt::format("pmod-thumb-{}-{}", levelId, blur), [store, tex](CCSprite* spr) {
                    if (paimon::isRuntimeShuttingDown()) return;
                    if (spr && spr->getTexture()) store(spr->getTexture(), spr->isFlipY());
                    else store(tex, false);
                });
        });
    };

    if (ThumbnailLoader::isInitialized()) {
        if (auto* cached = ThumbnailLoader::get().tryGetCachedTexture(levelId)) {
            deliver(cached);
            return;
        }
    }
    if (LocalThumbs::isInitialized() && LocalThumbs::get().has(levelId)) {
        LocalThumbs::get().loadTextureAsync(levelId, [deliver](CCTexture2D* t) { deliver(t); });
        return;
    }
    if (ThumbnailLoader::isInitialized()) {
        ThumbnailLoader::get().requestLoad(levelId, fmt::format("{}.png", levelId),
            [deliver](CCTexture2D* t, bool) { deliver(t); }, ThumbnailLoader::PriorityVisibleCell);
        return;
    }
    m_thumbPending.erase(key);
}

void PaimonKernel::tickExtras(float dt) {
    m_clock += static_cast<double>(dt);
    if (m_musicCtlCooldown > 0.f) m_musicCtlCooldown = std::max(0.f, m_musicCtlCooldown - dt);
    if (m_askCooldown > 0.f) m_askCooldown = std::max(0.f, m_askCooldown - dt);
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene)) return;
    auto win = CCDirector::get()->getWinSize();

    // Countdowns
    std::vector<std::pair<std::string, std::string>> finished;
    for (size_t i = 0; i < m_countdowns.size(); ++i) {
        auto& c = m_countdowns[i];
        c.remaining = std::max(0.f, c.remaining - dt);
        auto node = c.node.lock();
        if (!node || node->getParent() != scene) {
            if (node) node->removeFromParent();
            int slot = 0;
            for (size_t j = 0; j < i; ++j) if (m_countdowns[j].anchor == c.anchor) ++slot;
            auto* lbl = CCLabelBMFont::create("0", "bigFont.fnt");
            lbl->setScale(0.55f);
            lbl->setColor(c.color);
            lbl->setAnchorPoint(anchorAlign(c.anchor));
            lbl->setPosition(anchorPosition(c.anchor, win, slot, 18.f));
            scene->addChild(lbl, 951);
            c.node.reset(lbl);
            node = lbl;
        }
        int secs = static_cast<int>(std::ceil(c.remaining));
        std::string txt = secs >= 60 ? fmt::format("{}:{:02}", secs / 60, secs % 60) : std::to_string(secs);
        node->setString(txt.c_str());
        if (c.remaining <= 0.f) finished.emplace_back(c.modId, c.signal);
    }
    if (!finished.empty()) {
        m_countdowns.erase(std::remove_if(m_countdowns.begin(), m_countdowns.end(), [](CountdownSpec const& c) {
            if (c.remaining > 0.f) return false;
            if (auto n = c.node.lock()) n->removeFromParent();
            return true;
        }), m_countdowns.end());
        for (auto const& [modId, sig] : finished) {
            if (!sig.empty()) dispatchToMod(modId, {EVT_CUSTOM_SIGNAL, sig, 0.0, "done"});
        }
    }

    // Typewriters
    for (auto& t : m_typewriters) {
        auto node = t.node.lock();
        if (!node) continue;
        if (t.shown >= t.chars.size()) continue;
        t.progress += dt * std::clamp(t.speed, 1.f, 200.f);
        size_t want = std::min(t.chars.size(), static_cast<size_t>(t.progress));
        if (want != t.shown) {
            t.shown = want;
            std::string s;
            for (size_t i = 0; i < t.shown; ++i) s += t.chars[i];
            node->setString(s.c_str());
        }
    }

    // Cursor trails
    if (!m_mouseTrails.empty()) {
        auto mouse = geode::cocos::getMousePos();
        for (auto& tr : m_mouseTrails) {
            tr.accum += dt * std::clamp(tr.rate, 5.f, 60.f);
            bool moved = tr.lastPos.x < 0.f || std::hypot(mouse.x - tr.lastPos.x, mouse.y - tr.lastPos.y) > 1.5f;
            while (tr.accum >= 1.f) {
                tr.accum -= 1.f;
                if (!moved || !reserveParticles(1, 0.6f)) continue;
                ccColor3B col{255, 240, 140};
                if (tr.preset == "hearts") col = {255, 95, 160};
                else if (tr.preset == "stars") col = {255, 230, 120};
                else if (tr.preset == "rainbow") col = hsvToRgb(std::fmod(static_cast<float>(m_clock) * 0.5f, 1.f), 0.85f, 1.f);
                float ang = static_cast<float>(std::fmod(m_clock * 7.3, 6.2831));
                spawnParticle(scene, col, mouse, {std::cos(ang) * 10.f, std::sin(ang) * 10.f - 8.f},
                    tr.preset == "sparks" ? 3.f : 4.5f, 0.55f, 180.f);
            }
            tr.lastPos = mouse;
        }
    }

    // Music fades
    if (!m_musicFades.empty()) {
        for (auto& f : m_musicFades) {
            f.elapsed += dt;
            float t = std::clamp(f.elapsed / std::max(0.05f, f.duration), 0.f, 1.f);
            m_stateStack.layerFor(f.modId).musicVolume = f.from + (f.to - f.from) * t;
        }
        m_musicFades.erase(std::remove_if(m_musicFades.begin(), m_musicFades.end(),
            [](MusicFadeSpec const& f) { return f.elapsed >= f.duration; }), m_musicFades.end());
        applyAudioMix();
    }

    // Letterbox survives scene changes
    if (!m_letterboxOwner.empty() && m_letterboxSize > 0.f) {
        auto lb = m_letterbox.lock();
        if (!lb || lb->getParent() != scene) {
            if (lb) lb->removeFromParent();
            float h = win.height * m_letterboxSize;
            auto* root = CCNode::create();
            root->setID("paimon-mods-letterbox"_spr);
            auto* top = CCLayerColor::create({0, 0, 0, 255}, win.width, h);
            top->setPosition({0.f, win.height - h});
            auto* bottom = CCLayerColor::create({0, 0, 0, 255}, win.width, h);
            bottom->setPosition({0.f, 0.f});
            root->addChild(top);
            root->addChild(bottom);
            scene->addChild(root, 945);
            m_letterbox.reset(root);
        }
    }
}

void PaimonKernel::onGenericCall(std::string const& modId, std::string const& kind, std::vector<PaiValue> const& a) {
    auto* scene = CCDirector::get()->getRunningScene();
    auto win = CCDirector::get()->getWinSize();

    auto forTargets = [&](std::string const& target, auto&& fn) {
        for (auto& asset : m_spawnedAssets) {
            if (matchesAssetTarget(asset, modId, target)) fn(asset);
        }
    };

    // ── Scene assets ──
    if (kind == "asset.fade") {
        float op = argF(a, 1, 0.f, 1.f);
        float dur = argF(a, 2, 0.f, 10.f);
        forTargets(argStr(a, 0), [&](SpawnedAssetEntry& e) {
            e.opacity = op;
            if (auto sp = e.visualSprite.lock()) {
                sp->stopActionByTag(0x5A04);
                if (dur > 0.01f) {
                    auto* act = CCFadeTo::create(dur, static_cast<GLubyte>(op * 255.f));
                    act->setTag(0x5A04);
                    sp->runAction(act);
                } else {
                    sp->setOpacity(static_cast<GLubyte>(op * 255.f));
                }
            }
        });
        return;
    }
    if (kind == "asset.bounce") {
        float h = argF(a, 1, -200.f, 200.f);
        float dur = argF(a, 2, 0.05f, 5.f);
        forTargets(argStr(a, 0), [&](SpawnedAssetEntry& e) {
            if (auto host = e.hostNode.lock()) {
                host->stopActionByTag(0x5A05);
                host->setPosition({e.x, e.y});
                auto* act = CCJumpBy::create(dur, {0.f, 0.f}, h, 1);
                act->setTag(0x5A05);
                host->runAction(act);
            }
        });
        return;
    }
    if (kind == "asset.shake") {
        float mag = argF(a, 1, 0.5f, 20.f);
        float dur = argF(a, 2, 0.05f, 3.f);
        forTargets(argStr(a, 0), [&](SpawnedAssetEntry& e) {
            if (auto host = e.hostNode.lock()) {
                host->stopActionByTag(0x5A06);
                host->setPosition({e.x, e.y});
                int steps = std::clamp(static_cast<int>(dur / 0.04f), 2, 40);
                auto* arr = CCArray::create();
                for (int i = 0; i < steps; ++i) {
                    float k = 1.f - static_cast<float>(i) / static_cast<float>(steps);
                    float ox = ((i % 2) ? 1.f : -1.f) * mag * k;
                    float oy = ((i % 3) - 1) * mag * 0.5f * k;
                    arr->addObject(CCMoveTo::create(dur / static_cast<float>(steps + 1), {e.x + ox, e.y + oy}));
                }
                arr->addObject(CCMoveTo::create(dur / static_cast<float>(steps + 1), {e.x, e.y}));
                auto* seq = CCSequence::create(arr);
                seq->setTag(0x5A06);
                host->runAction(seq);
            }
        });
        return;
    }
    if (kind == "asset.pulse_once") {
        float peak = argF(a, 1, 0.1f, 4.f);
        float dur = argF(a, 2, 0.05f, 3.f);
        forTargets(argStr(a, 0), [&](SpawnedAssetEntry& e) {
            if (auto host = e.hostNode.lock()) {
                host->stopActionByTag(0x5A02);
                host->setScale(e.scale);
                auto* seq = CCSequence::create(
                    CCScaleTo::create(dur * 0.4f, e.scale * peak),
                    CCEaseSineOut::create(CCScaleTo::create(dur * 0.6f, e.scale)),
                    nullptr);
                seq->setTag(0x5A02);
                host->runAction(seq);
            }
        });
        return;
    }
    if (kind == "asset.flip") {
        bool fx = argBool(a, 1), fy = argBool(a, 2);
        forTargets(argStr(a, 0), [&](SpawnedAssetEntry& e) {
            if (e.flipX != fx || e.flipY != fy) {
                e.flipX = fx;
                e.flipY = fy;
                mountSpawnedAsset(e, true);
            }
        });
        return;
    }
    if (kind == "asset.follow_mouse") {
        auto mode = argStr(a, 1);
        float strength = argF(a, 2, 0.01f, 1.f);
        forTargets(argStr(a, 0), [&](SpawnedAssetEntry& e) {
            e.followMode = (mode == "follow" || mode == "parallax" || mode == "look_at") ? mode : "";
            e.followStrength = strength;
            if (e.followMode.empty()) {
                if (auto host = e.hostNode.lock()) {
                    host->setPosition({e.x, e.y});
                    host->setRotation(e.rotation);
                }
            }
        });
        return;
    }
    if (kind == "asset.clone") {
        auto src = argStr(a, 0), newId = argStr(a, 1);
        if (newId.empty() || src == newId) return;
        SpawnedAssetEntry const* found = nullptr;
        for (auto const& e : m_spawnedAssets) if (e.modId == modId && e.id == src) found = &e;
        if (!found) return;
        for (auto const& e : m_spawnedAssets) if (e.modId == modId && e.id == newId) return;
        if (m_spawnedAssets.size() >= kMaxAssetsTotal || countAssetsFor(modId) >= kMaxAssetsPerMod) return;
        SpawnedAssetEntry copy = *found;
        copy.id = newId;
        copy.x += static_cast<float>(argNum(a, 2));
        copy.y += static_cast<float>(argNum(a, 3));
        copy.hostNode.reset();
        copy.visualSprite.reset();
        m_spawnedAssets.push_back(std::move(copy));
        mountSpawnedAsset(m_spawnedAssets.back(), true);
        return;
    }

    // ── UI ──
    if (kind == "ui.ask") {
        if (m_askCooldown > 0.f) return;
        if (m_activePlayLayer.get() && m_currentScreen != "PauseLayer") return;
        m_askCooldown = 1.5f;
        std::string signal = argStr(a, 4);
        std::string mid = modId;
        std::string yes = argStr(a, 2).substr(0, 24), no = argStr(a, 3).substr(0, 24);
        if (yes.empty()) yes = tx("Si", "Yes");
        if (no.empty()) no = "No";
        createQuickPopup(argStr(a, 0).substr(0, 60).c_str(), argStr(a, 1).substr(0, 400), no.c_str(), yes.c_str(),
            [mid, signal](FLAlertLayer*, bool yesPressed) {
                if (paimon::isRuntimeShuttingDown()) return;
                PaimonKernel::get().dispatchToMod(mid, {EVT_CUSTOM_SIGNAL, signal, yesPressed ? 1.0 : 0.0, yesPressed ? "yes" : "no"});
            });
        return;
    }
    if (kind == "ui.caption") {
        if (!scene) return;
        float dur = argF(a, 2, 0.5f, 12.f);
        if (!reserveFloatingText(dur)) return;
        auto* root = CCNodeRGBA::create();
        root->setCascadeOpacityEnabled(true);
        auto* lbl = paimon::ui::makeLabel(argStr(a, 0).substr(0, 160).c_str(), win.width - 80.f, 0.42f, parseHexColor(argStr(a, 1)));
        float w = std::min(win.width - 60.f, lbl->getScaledContentSize().width + 24.f);
        auto* bg = paimon::ui::makeInset({w, 22.f}, 170);
        bg->setPosition({-w * 0.5f, -11.f});
        root->addChild(bg, 0);
        root->addChild(lbl, 1);
        root->setPosition({win.width * 0.5f, 34.f});
        root->setID("paimon-mods-caption"_spr);
        scene->addChild(root, 956);
        root->setScale(0.9f);
        root->runAction(CCSequence::create(
            CCEaseBackOut::create(CCScaleTo::create(0.2f, 1.f)),
            CCDelayTime::create(std::max(0.1f, dur - 0.5f)),
            CCFadeOut::create(0.3f),
            CCRemoveSelf::create(),
            nullptr));
        return;
    }
    if (kind == "ui.countdown") {
        auto id = argStr(a, 0);
        if (id.empty()) return;
        for (auto& c : m_countdowns) {
            if (c.modId == modId && c.id == id) {
                c.remaining = argF(a, 1, 0.f, 3600.f);
                c.anchor = argStr(a, 2);
                c.color = parseHexColor(argStr(a, 3));
                c.signal = argStr(a, 4);
                if (auto n = c.node.lock()) n->setColor(c.color);
                return;
            }
        }
        if (std::count_if(m_countdowns.begin(), m_countdowns.end(), [&](CountdownSpec const& c) { return c.modId == modId; }) >= 6) return;
        CountdownSpec c;
        c.modId = modId;
        c.id = id;
        c.remaining = argF(a, 1, 0.f, 3600.f);
        c.anchor = argStr(a, 2);
        c.color = parseHexColor(argStr(a, 3));
        c.signal = argStr(a, 4);
        m_countdowns.push_back(std::move(c));
        return;
    }
    if (kind == "ui.typewriter") {
        if (!scene) return;
        auto id = argStr(a, 0);
        if (id.empty()) return;
        std::string text = argStr(a, 1).substr(0, 400);
        std::vector<std::string> chars;
        for (size_t i = 0; i < text.size();) {
            unsigned char c = static_cast<unsigned char>(text[i]);
            size_t len = (c < 0x80) ? 1 : ((c >> 5) == 0x6) ? 2 : ((c >> 4) == 0xE) ? 3 : ((c >> 3) == 0x1E) ? 4 : 1;
            chars.emplace_back(text.substr(i, len));
            i += len;
        }
        TypewriterSpec* spec = nullptr;
        for (auto& t : m_typewriters) if (t.modId == modId && t.id == id) spec = &t;
        if (!spec) {
            if (std::count_if(m_typewriters.begin(), m_typewriters.end(), [&](TypewriterSpec const& t) { return t.modId == modId; }) >= 8) return;
            m_typewriters.push_back({});
            spec = &m_typewriters.back();
            spec->modId = modId;
            spec->id = id;
        }
        spec->chars = std::move(chars);
        spec->progress = 0.f;
        spec->shown = 0;
        spec->speed = argF(a, 4, 1.f, 200.f);
        auto node = spec->node.lock();
        if (!node || node->getParent() != scene) {
            if (node) node->removeFromParent();
            auto* lbl = CCLabelBMFont::create("", "chatFont.fnt", win.width - 40.f, kCCTextAlignmentCenter);
            scene->addChild(lbl, 955);
            spec->node.reset(lbl);
            node = lbl;
        }
        node->setString("");
        node->setPosition({static_cast<float>(argNum(a, 2)), static_cast<float>(argNum(a, 3))});
        node->setColor(parseHexColor(argStr(a, 5)));
        return;
    }

    // ── Visual ──
    if (kind == "visual.letterbox") {
        float size = argF(a, 0, 0.f, 0.25f);
        float dur = argF(a, 1, 0.f, 3.f);
        auto old = m_letterbox.lock();
        if (old) {
            old->removeFromParent();
            m_letterbox.reset();
        }
        if (size <= 0.001f) {
            m_letterboxOwner.clear();
            m_letterboxSize = 0.f;
            return;
        }
        m_letterboxOwner = modId;
        m_letterboxSize = size;
        if (!scene) return;
        float h = win.height * size;
        auto* root = CCNode::create();
        root->setID("paimon-mods-letterbox"_spr);
        auto* top = CCLayerColor::create({0, 0, 0, 255}, win.width, h);
        auto* bottom = CCLayerColor::create({0, 0, 0, 255}, win.width, h);
        top->setPosition({0.f, win.height});
        bottom->setPosition({0.f, -h});
        root->addChild(top);
        root->addChild(bottom);
        scene->addChild(root, 945);
        top->runAction(CCEaseSineOut::create(CCMoveTo::create(std::max(0.01f, dur), {0.f, win.height - h})));
        bottom->runAction(CCEaseSineOut::create(CCMoveTo::create(std::max(0.01f, dur), {0.f, 0.f})));
        m_letterbox.reset(root);
        return;
    }
    if (kind == "visual.mouse_trail") {
        bool en = argBool(a, 0);
        m_mouseTrails.erase(std::remove_if(m_mouseTrails.begin(), m_mouseTrails.end(),
            [&](MouseTrailSpec const& t) { return t.modId == modId; }), m_mouseTrails.end());
        if (en) {
            MouseTrailSpec t;
            t.modId = modId;
            t.preset = argStr(a, 1);
            t.rate = argF(a, 2, 5.f, 60.f);
            m_mouseTrails.push_back(std::move(t));
        }
        return;
    }
    if (kind == "visual.screen_fade") {
        if (!scene) return;
        auto col = parseHexColor(argStr(a, 0));
        float in = argF(a, 1, 0.f, 5.f), hold = argF(a, 2, 0.f, 5.f), out = argF(a, 3, 0.f, 5.f);
        if (!reserveFloatingText(in + hold + out)) return;
        auto* layer = CCLayerColor::create({col.r, col.g, col.b, 0});
        layer->setID("paimon-mods-screen-fade"_spr);
        scene->addChild(layer, 958);
        layer->runAction(CCSequence::create(
            CCFadeTo::create(std::max(0.01f, in), 255),
            CCDelayTime::create(hold),
            CCFadeTo::create(std::max(0.01f, out), 0),
            CCRemoveSelf::create(),
            nullptr));
        return;
    }

    // ── Audio ──
    if (kind == "audio.play_sfx_file") {
        auto file = argStr(a, 0);
        if (!isSafeSoundFile(file) || !reserveSfx()) return;
        if (auto* engine = FMODAudioEngine::sharedEngine()) {
            engine->playEffect(file, argF(a, 2, 0.5f, 2.f), 0.f, argF(a, 1, 0.f, 1.f));
        }
        return;
    }
    if (kind == "audio.fade_music") {
        MusicFadeSpec f;
        f.modId = modId;
        auto eff = m_stateStack.composite();
        float current = eff.musicVolume.value_or(m_hasAudioBaseline ? m_baselineMusicVol : 1.f);
        if (!eff.musicVolume && FMODAudioEngine::sharedEngine()) current = FMODAudioEngine::sharedEngine()->getBackgroundMusicVolume();
        f.from = current;
        f.to = argF(a, 0, 0.f, 1.f);
        f.duration = argF(a, 1, 0.05f, 30.f);
        m_musicFades.erase(std::remove_if(m_musicFades.begin(), m_musicFades.end(),
            [&](MusicFadeSpec const& o) { return o.modId == modId; }), m_musicFades.end());
        m_musicFades.push_back(f);
        return;
    }

    // ── Mods bridge ──
    if (kind == "control.broadcast_global") {
        if (m_signalFrame != m_frameCounter) { m_signalFrame = m_frameCounter; m_signalsThisFrame = 0; }
        if (++m_signalsThisFrame > 64) return;
        auto sig = argStr(a, 0);
        if (sig.empty() || sig.size() > 64) return;
        dispatchEvent({EVT_GLOBAL_SIGNAL, sig, argNum(a, 1), argStr(a, 1).substr(0, 512)});
        return;
    }
    if (kind == "data.global_set") {
        auto key = argStr(a, 0);
        if (key.empty() || key.size() > 64) return;
        if (m_globals.size() >= 256 && !m_globals.count(key)) return;
        PaiValue v = a.size() > 1 ? a[1] : PaiValue::nil();
        if (v.type == PaiValue::Type::Text && v.s.size() > 512) v.s.resize(512);
        m_globals[key] = std::move(v);
        return;
    }

    // ── Paimbnails ──
    if (kind == "paimon.blur_screen") {
        float intensity = argF(a, 0, 0.f, 10.f);
        float fade = argF(a, 2, 0.f, 3.f);
        if (intensity <= 0.01f) {
            onGenericCall(modId, "paimon.blur_clear", {PaiValue::fromNum(fade)});
            return;
        }
        BlurSpec* spec = nullptr;
        for (auto& b : m_blurs) if (b.modId == modId) spec = &b;
        if (!spec) {
            m_blurs.push_back({});
            spec = &m_blurs.back();
            spec->modId = modId;
        }
        bool changed = std::fabs(spec->intensity - intensity) > 0.05f || std::fabs(spec->darkness - argF(a, 1, 0.f, 0.9f)) > 0.01f;
        spec->intensity = intensity;
        spec->darkness = argF(a, 1, 0.f, 0.9f);
        if (changed) {
            if (auto n = spec->node.lock()) n->removeFromParent();
            spec->node.reset();
        }
        bool hadNode = static_cast<bool>(spec->node.lock());
        applyBlurOverlay();
        if (!hadNode) {
            for (auto& b : m_blurs) {
                if (auto n = b.node.lock()) {
                    if (auto* pb = typeinfo_cast<paimon::paiblur::PaiblurNode*>(n.data()); pb && fade > 0.01f) pb->fadeIn(fade);
                }
            }
        }
        return;
    }
    if (kind == "paimon.blur_clear") {
        float fade = argF(a, 0, 0.f, 3.f);
        m_blurs.erase(std::remove_if(m_blurs.begin(), m_blurs.end(), [&](BlurSpec const& b) {
            if (b.modId != modId) return false;
            if (auto n = b.node.lock()) {
                if (fade > 0.01f) {
                    n->runAction(CCSequence::create(CCFadeOut::create(fade), CCRemoveSelf::create(), nullptr));
                } else {
                    n->removeFromParent();
                }
            }
            return true;
        }), m_blurs.end());
        applyBlurOverlay();
        return;
    }
    if (kind == "paimon.show_thumbnail") {
        auto id = argStr(a, 0);
        if (id.empty()) return;
        int levelId = static_cast<int>(argNum(a, 1));
        if (levelId <= 0) levelId = effectiveLevelId();
        if (levelId <= 0) return;
        SpawnedAssetEntry* entry = nullptr;
        for (auto& e : m_spawnedAssets) if (e.modId == modId && e.id == id) entry = &e;
        if (!entry) {
            if (m_spawnedAssets.size() >= kMaxAssetsTotal || countAssetsFor(modId) >= kMaxAssetsPerMod) return;
            m_spawnedAssets.push_back({});
            entry = &m_spawnedAssets.back();
            entry->modId = modId;
            entry->id = id;
        }
        entry->isThumbnail = true;
        entry->sprite = fmt::format("thumbnail:{}", levelId);
        entry->thumbLevelId = levelId;
        entry->layer = argStr(a, 2).empty() ? "LevelInfoLayer" : argStr(a, 2);
        entry->x = static_cast<float>(argNum(a, 3));
        entry->y = static_cast<float>(argNum(a, 4));
        entry->thumbWidth = argF(a, 5, 8.f, 2000.f);
        entry->thumbBlur = std::round(argF(a, 6, 0.f, 10.f));
        entry->opacity = argF(a, 7, 0.f, 1.f);
        entry->zOrder = static_cast<int>(std::clamp(argNum(a, 8), -100.0, 900.0));
        entry->thumbScaled = false;
        entry->scale = 1.f;
        entry->visible = true;
        entry->thumbToken = ++m_thumbTokenSeq;
        mountSpawnedAsset(*entry, true);
        return;
    }
    if (kind == "paimon.pet_hide_speech") {
        auto& pm = PetManager::get();
        if (pm.config().enabled) pm.hideSpeechBubble();
        return;
    }
    if (kind == "paimon.pet_reaction") {
        auto ev = argStr(a, 0);
        if (ev != "level_complete" && ev != "death" && ev != "practice_exit") return;
        auto& pm = PetManager::get();
        if (pm.config().enabled) pm.triggerReaction(ev);
        return;
    }
    if (kind == "paimon.music_control") {
        if (m_musicCtlCooldown > 0.f) return;
        if (m_activePlayLayer.get() || m_currentScreen == "LevelEditorLayer") return;
        m_musicCtlCooldown = 0.5f;
        auto action = argStr(a, 0);
        auto& player = paimon::menumusic::MenuMusicPlayer::get();
        if (action == "next") player.playNext();
        else if (action == "previous") player.playPrevious();
        else if (action == "pause") player.pause();
        else if (action == "resume") player.resume();
        return;
    }

    log::debug("[PaimonKernel] unhandled generic call {} from {}", kind, modId);
}

PaiValue PaimonKernel::onGenericQuery(std::string const& modId, std::string const& kind, std::vector<PaiValue> const& a) {
    auto findAsset = [&](std::string const& id) -> SpawnedAssetEntry const* {
        for (auto const& e : m_spawnedAssets) if (e.modId == modId && e.id == id) return &e;
        return nullptr;
    };
    auto* pl = m_activePlayLayer.get();

    if (kind == "sensor.asset_exists") return PaiValue::fromBool(findAsset(argStr(a, 0)) != nullptr);
    if (kind == "sensor.asset_hovered") {
        auto const* e = findAsset(argStr(a, 0));
        if (!e) return PaiValue::fromBool(false);
        auto sp = e->visualSprite.lock();
        if (!sp || !sp->isVisible() || !sp->getParent()) return PaiValue::fromBool(false);
        auto local = sp->convertToNodeSpace(geode::cocos::getMousePos());
        auto sz = sp->getContentSize();
        return PaiValue::fromBool(local.x >= 0.f && local.y >= 0.f && local.x <= sz.width && local.y <= sz.height);
    }
    if (kind == "sensor.asset_count") {
        auto group = argStr(a, 0);
        int n = 0;
        for (auto const& e : m_spawnedAssets) {
            if (e.modId == modId && (group == "*" || group.empty() || e.group == group)) ++n;
        }
        return PaiValue::fromNum(n);
    }
    if (kind == "sensor.time_in_attempt") return PaiValue::fromNum(pl ? m_attemptSeconds : 0.0);
    if (kind == "sensor.jumps_attempt") return PaiValue::fromNum(pl ? m_attemptJumps : 0);
    if (kind == "sensor.player_rotation") {
        return PaiValue::fromNum((pl && pl->m_player1) ? static_cast<double>(pl->m_player1->getRotation()) : 0.0);
    }
    if (kind == "sensor.is_on_ground") return PaiValue::fromBool(pl && pl->m_player1 && pl->m_player1->m_isOnGround);
    if (kind == "sensor.level_author") {
        if (pl && pl->m_level) return PaiValue::fromStr(pl->m_level->m_creatorName);
        return PaiValue::fromStr(m_currentScreen == "LevelInfoLayer" ? m_infoLevelAuthor : std::string());
    }
    if (kind == "sensor.level_likes") {
        if (pl && pl->m_level) return PaiValue::fromNum(pl->m_level->m_likes);
        return PaiValue::fromNum(m_currentScreen == "LevelInfoLayer" ? m_infoLevelLikes : 0);
    }
    if (kind == "sensor.level_downloads") {
        if (pl && pl->m_level) return PaiValue::fromNum(pl->m_level->m_downloads);
        return PaiValue::fromNum(m_currentScreen == "LevelInfoLayer" ? m_infoLevelDownloads : 0);
    }
    if (kind == "sensor.is_paused") {
        if (!pl) return PaiValue::fromBool(false);
        auto* scene = CCDirector::get()->getRunningScene();
        return PaiValue::fromBool(scene && scene->getChildByType<PauseLayer>(0) != nullptr);
    }
    if (kind == "sensor.language") {
        return PaiValue::fromStr(Localization::get().getLanguage() == Localization::Language::SPANISH ? "es" : "en");
    }
    if (kind == "sensor.platform") {
#if defined(GEODE_IS_WINDOWS)
        return PaiValue::fromStr("windows");
#elif defined(GEODE_IS_ANDROID)
        return PaiValue::fromStr("android");
#elif defined(GEODE_IS_IOS)
        return PaiValue::fromStr("ios");
#elif defined(GEODE_IS_MACOS)
        return PaiValue::fromStr("mac");
#else
        return PaiValue::fromStr("other");
#endif
    }
    if (kind == "sensor.is_safe_mode") return PaiValue::fromBool(isSafeModeActive());
    if (kind == "data.global_get") {
        if (auto it = m_globals.find(argStr(a, 0)); it != m_globals.end()) return it->second;
        return a.size() > 1 ? a[1] : PaiValue::nil();
    }
    if (kind == "paimon.has_thumbnail") {
        int levelId = static_cast<int>(argNum(a, 0));
        if (levelId <= 0) levelId = effectiveLevelId();
        if (levelId <= 0) return PaiValue::fromBool(false);
        bool has = (ThumbnailLoader::isInitialized() && ThumbnailLoader::get().isLoaded(levelId))
            || (LocalThumbs::isInitialized() && LocalThumbs::get().has(levelId));
        return PaiValue::fromBool(has);
    }
    if (kind == "paimon.thumb_color") {
        int levelId = static_cast<int>(argNum(a, 0));
        if (levelId <= 0) levelId = effectiveLevelId();
        if (levelId > 0 && LevelColors::isInitialized()) {
            if (auto pair = LevelColors::get().getPair(levelId)) {
                return PaiValue::fromStr(hexOf(argStr(a, 1) == "b" ? pair->b : pair->a));
            }
        }
        return PaiValue::fromStr("#FFFFFF");
    }
    if (kind == "paimon.pet_affection") return PaiValue::fromNum(PetManager::get().affectionLevel());
    if (kind == "paimon.pet_enabled") return PaiValue::fromBool(PetManager::get().config().enabled);
    if (kind == "paimon.music_track") {
        if (auto const* t = paimon::menumusic::MenuMusicPlayer::get().currentTrack()) {
            return PaiValue::fromStr(t->displayName.empty() ? t->id : t->displayName);
        }
        return PaiValue::fromStr("");
    }
    if (kind == "paimon.music_paused") return PaiValue::fromBool(paimon::menumusic::MenuMusicPlayer::get().isPaused());

    return PaiValue::nil();
}

} // namespace paimon::mods
