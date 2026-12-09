#include "DynamicSongConfig.hpp"
#include "DynamicSongCore.hpp"
#include "DynamicSongManager.hpp"
#include "DynamicSongSubmerge.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>

using namespace geode::prelude;

namespace paimon::dynsong {

namespace {

constexpr char const* kKeyStartMode   = "dynsong-start-mode";
constexpr char const* kKeyRandomMin   = "dynsong-random-min-pct";
constexpr char const* kKeyRandomMax   = "dynsong-random-max-pct";
constexpr char const* kKeyRotation    = "dynsong-rotation-mode";
constexpr char const* kKeyVolume      = "dynsong-volume-pct";
constexpr char const* kKeyFade        = "dynsong-fade-seconds";
constexpr char const* kKeyLevelSelect = "dynsong-in-level-select";
// kept from the first version of the feature so nobody loses their choice.
constexpr char const* kKeyStream      = "dynamic-song-stream-preview";

constexpr char const* kKeySubEnabled  = "dynsong-submerge-enabled";
constexpr char const* kKeySubPreset   = "dynsong-submerge-preset";
constexpr char const* kKeySubCutoff   = "dynsong-submerge-cutoff-hz";
constexpr char const* kKeySubHighpass = "dynsong-submerge-highpass-hz";
constexpr char const* kKeySubDuck     = "dynsong-submerge-duck-db";
constexpr char const* kKeySubReverb   = "dynsong-submerge-reverb-mix";
constexpr char const* kKeySubPitch    = "dynsong-submerge-pitch";
constexpr char const* kKeySubDive     = "dynsong-submerge-dive-seconds";
constexpr char const* kKeySubSurface  = "dynsong-submerge-surface-seconds";
constexpr char const* kKeySubOnExit   = "dynsong-submerge-on-level-exit";
constexpr char const* kKeySubHold     = "dynsong-submerge-hold-seconds";

DynamicSongConfig g_cfg;
bool g_loaded = false;

} // namespace

void normalizeConfig(DynamicSongConfig& cfg) {
    core::normalizeConfig(cfg);
}

char const* submergePresetId(SubmergePreset preset) {
    return core::submergePresetId(preset);
}

SubmergePreset submergePresetFromId(std::string_view id) {
    return core::submergePresetFromId(id);
}

char const* startModeId(StartMode mode) {
    return core::startModeId(mode);
}

StartMode startModeFromId(std::string_view id) {
    return core::startModeFromId(id);
}

char const* rotationModeId(RotationMode mode) {
    return core::rotationModeId(mode);
}

RotationMode rotationModeFromId(std::string_view id) {
    return core::rotationModeFromId(id);
}

SubmergeConfig submergePresetConfig(SubmergePreset preset) {
    return core::submergePresetConfig(preset);
}

void loadConfig() {
    auto* mod = Mod::get();
    DynamicSongConfig cfg;

    cfg.startMode = startModeFromId(
        mod->getSavedValue<std::string>(kKeyStartMode, startModeId(cfg.startMode)));
    cfg.randomMinPct = mod->getSavedValue<int>(kKeyRandomMin, cfg.randomMinPct);
    cfg.randomMaxPct = mod->getSavedValue<int>(kKeyRandomMax, cfg.randomMaxPct);
    cfg.rotationMode = rotationModeFromId(
        mod->getSavedValue<std::string>(kKeyRotation, rotationModeId(cfg.rotationMode)));
    cfg.volumePct     = mod->getSavedValue<int>(kKeyVolume, cfg.volumePct);
    cfg.fadeSeconds   = mod->getSavedValue<float>(kKeyFade, cfg.fadeSeconds);
    cfg.inLevelSelect = mod->getSavedValue<bool>(kKeyLevelSelect, cfg.inLevelSelect);
    cfg.streamPreview = mod->getSavedValue<bool>(kKeyStream, cfg.streamPreview);

    auto& sub = cfg.submerge;
    sub.enabled = mod->getSavedValue<bool>(kKeySubEnabled, sub.enabled);
    sub.preset  = submergePresetFromId(
        mod->getSavedValue<std::string>(kKeySubPreset, submergePresetId(sub.preset)));

    // a named preset owns its tone knobs: reading the stored ones back would
    // resurrect whatever a custom session left behind.
    bool const custom = sub.preset == SubmergePreset::Custom;
    SubmergeConfig const tone = custom ? SubmergeConfig{}
                                       : submergePresetConfig(sub.preset);

    sub.cutoffHz   = custom ? mod->getSavedValue<float>(kKeySubCutoff, tone.cutoffHz) : tone.cutoffHz;
    sub.highpassHz = custom ? mod->getSavedValue<float>(kKeySubHighpass, tone.highpassHz) : tone.highpassHz;
    sub.duckDb     = custom ? mod->getSavedValue<float>(kKeySubDuck, tone.duckDb) : tone.duckDb;
    sub.reverbMix  = custom ? mod->getSavedValue<float>(kKeySubReverb, tone.reverbMix) : tone.reverbMix;
    sub.pitch      = custom ? mod->getSavedValue<float>(kKeySubPitch, tone.pitch) : tone.pitch;

    // timing is the user's either way: a preset is a tone, not a tempo.
    sub.diveSeconds    = mod->getSavedValue<float>(kKeySubDive, sub.diveSeconds);
    sub.surfaceSeconds = mod->getSavedValue<float>(kKeySubSurface, sub.surfaceSeconds);
    sub.onLevelExit    = mod->getSavedValue<bool>(kKeySubOnExit, sub.onLevelExit);
    sub.holdSeconds    = mod->getSavedValue<float>(kKeySubHold, sub.holdSeconds);

    normalizeConfig(cfg);
    g_cfg = cfg;
    g_loaded = true;
}

void saveConfig(DynamicSongConfig cfg) {
    normalizeConfig(cfg);

    auto* mod = Mod::get();
    mod->setSavedValue(kKeyStartMode, std::string(startModeId(cfg.startMode)));
    mod->setSavedValue(kKeyRandomMin, cfg.randomMinPct);
    mod->setSavedValue(kKeyRandomMax, cfg.randomMaxPct);
    mod->setSavedValue(kKeyRotation, std::string(rotationModeId(cfg.rotationMode)));
    mod->setSavedValue(kKeyVolume, cfg.volumePct);
    mod->setSavedValue(kKeyFade, cfg.fadeSeconds);
    mod->setSavedValue(kKeyLevelSelect, cfg.inLevelSelect);
    mod->setSavedValue(kKeyStream, cfg.streamPreview);

    auto const& sub = cfg.submerge;
    mod->setSavedValue(kKeySubEnabled, sub.enabled);
    mod->setSavedValue(kKeySubPreset, std::string(submergePresetId(sub.preset)));
    mod->setSavedValue(kKeySubCutoff, sub.cutoffHz);
    mod->setSavedValue(kKeySubHighpass, sub.highpassHz);
    mod->setSavedValue(kKeySubDuck, sub.duckDb);
    mod->setSavedValue(kKeySubReverb, sub.reverbMix);
    mod->setSavedValue(kKeySubPitch, sub.pitch);
    mod->setSavedValue(kKeySubDive, sub.diveSeconds);
    mod->setSavedValue(kKeySubSurface, sub.surfaceSeconds);
    mod->setSavedValue(kKeySubOnExit, sub.onLevelExit);
    mod->setSavedValue(kKeySubHold, sub.holdSeconds);

    g_cfg = cfg;
    g_loaded = true;

    if (!paimon::isRuntimeShuttingDown()) {
        DynamicSongManager::get()->onConfigChanged();
        SubmergeEffect::get().refreshParameters();
    }
}

DynamicSongConfig const& config() {
    if (!g_loaded) loadConfig();
    return g_cfg;
}

} // namespace paimon::dynsong
