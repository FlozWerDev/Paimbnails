#include "ObsConfig.hpp"

#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/JsonHelper.hpp"

#include <Geode/loader/Log.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/utils/file.hpp>
#include <matjson.hpp>
#include <algorithm>
#include <filesystem>

using namespace geode::prelude;

namespace paimon::obs {

namespace {

template <typename Enum>
Enum enumOr(matjson::Value const& v, Enum fallback) {
    return static_cast<Enum>(paimon::json::integerOr<int>(v, static_cast<int>(fallback)));
}

bool boolOr(matjson::Value const& value, bool fallback) {
    return value.asBool().unwrapOr(fallback);
}

void writeUiFilter(matjson::Value& o, ObsUiFilterConfig const& f) {
    o["onlyHideInOutput"] = f.onlyHideInOutput;
    o["hideProgressBar"] = f.hideProgressBar;
    o["hidePercentage"] = f.hidePercentage;
    o["hideAttemptLabel"] = f.hideAttemptLabel;
    o["hidePauseButton"] = f.hidePauseButton;
    o["hidePracticeButtons"] = f.hidePracticeButtons;
    o["hidePracticeCheckpoints"] = f.hidePracticeCheckpoints;
    o["hidePlatformerControls"] = f.hidePlatformerControls;
    o["hideInfoLabel"] = f.hideInfoLabel;
    o["hideHitboxesDebug"] = f.hideHitboxesDebug;
    o["hideUITriggerUI"] = f.hideUITriggerUI;
    o["hidePauseMenu"] = f.hidePauseMenu;
    o["hideModOverlays"] = f.hideModOverlays;
    o["hideGlobedPlayers"] = f.hideGlobedPlayers;
    o["hidePaimonOverlays"] = f.hidePaimonOverlays;
    o["hideCustomCursor"] = f.hideCustomCursor;
    o["hidePlayer1"] = f.hidePlayer1;
    o["hidePlayer2"] = f.hidePlayer2;
    o["hideParticlesAndEffects"] = f.hideParticlesAndEffects;
    auto arr = matjson::Value::array();
    for (auto const& id : f.customHiddenIds) arr.push(id);
    o["customHiddenIds"] = arr;
}

void readUiFilter(matjson::Value const& o, ObsUiFilterConfig& f) {
    if (!o.isObject()) return;
    f.onlyHideInOutput = boolOr(o["onlyHideInOutput"], true);
    f.hideProgressBar = boolOr(o["hideProgressBar"], false);
    f.hidePercentage = boolOr(o["hidePercentage"], false);
    f.hideAttemptLabel = boolOr(o["hideAttemptLabel"], false);
    f.hidePauseButton = boolOr(o["hidePauseButton"], false);
    f.hidePracticeButtons = boolOr(o["hidePracticeButtons"], false);
    f.hidePracticeCheckpoints = boolOr(o["hidePracticeCheckpoints"], false);
    f.hidePlatformerControls = boolOr(o["hidePlatformerControls"], false);
    f.hideInfoLabel = boolOr(o["hideInfoLabel"], false);
    f.hideHitboxesDebug = boolOr(o["hideHitboxesDebug"], false);
    f.hideUITriggerUI = boolOr(o["hideUITriggerUI"], false);
    f.hidePauseMenu = boolOr(o["hidePauseMenu"], false);
    f.hideModOverlays = boolOr(o["hideModOverlays"], false);
    f.hideGlobedPlayers = boolOr(o["hideGlobedPlayers"], false);
    f.hidePaimonOverlays = boolOr(o["hidePaimonOverlays"], true);
    f.hideCustomCursor = boolOr(o["hideCustomCursor"], true);
    f.hidePlayer1 = boolOr(o["hidePlayer1"], false);
    f.hidePlayer2 = boolOr(o["hidePlayer2"], false);
    f.hideParticlesAndEffects = boolOr(o["hideParticlesAndEffects"], false);
    f.customHiddenIds.clear();
    paimon::json::forEachInArray(o["customHiddenIds"], [&](matjson::Value const& item) {
        auto s = paimon::json::stringOr(item);
        if (!s.empty()) f.customHiddenIds.push_back(std::move(s));
    });
}

} // namespace

bool ObsUiFilterConfig::anyHidden() const {
    return hideProgressBar || hidePercentage || hideAttemptLabel || hidePauseButton ||
           hidePracticeButtons || hidePracticeCheckpoints || hidePlatformerControls ||
           hideInfoLabel || hideHitboxesDebug || hideUITriggerUI || hidePauseMenu ||
           hideModOverlays || hideGlobedPlayers || hidePaimonOverlays ||
           hidePlayer1 || hidePlayer2 || hideParticlesAndEffects ||
           !customHiddenIds.empty();
}

bool ObsUiFilterConfig::isCustomIdHidden(std::string const& id) const {
    if (id.empty()) return false;
    return std::find(customHiddenIds.begin(), customHiddenIds.end(), id) != customHiddenIds.end();
}

void ObsUiFilterConfig::setCustomIdHidden(std::string const& id, bool hidden) {
    if (id.empty()) return;
    auto it = std::find(customHiddenIds.begin(), customHiddenIds.end(), id);
    if (hidden) {
        if (it == customHiddenIds.end()) customHiddenIds.push_back(id);
    } else if (it != customHiddenIds.end()) {
        customHiddenIds.erase(it);
    }
}

void ObsUiFilterConfig::applyPreset(UiFilterPreset preset) {
    hideProgressBar = false;
    hidePercentage = false;
    hideAttemptLabel = false;
    hidePauseButton = false;
    hidePracticeButtons = false;
    hidePracticeCheckpoints = false;
    hidePlatformerControls = false;
    hideInfoLabel = false;
    hideHitboxesDebug = false;
    hideUITriggerUI = false;
    hidePauseMenu = false;
    hideModOverlays = false;
    hideGlobedPlayers = false;
    hidePaimonOverlays = false;
    hideCustomCursor = true;
    hidePlayer1 = false;
    hidePlayer2 = false;
    hideParticlesAndEffects = false;

    switch (preset) {
        case UiFilterPreset::ShowAll:
            customHiddenIds.clear();
            break;
        case UiFilterPreset::CleanShowcase:
            hideProgressBar = true;
            hidePercentage = true;
            hideAttemptLabel = true;
            hidePauseButton = true;
            hidePracticeButtons = true;
            hidePracticeCheckpoints = true;
            hidePlatformerControls = true;
            hideInfoLabel = true;
            hideHitboxesDebug = true;
            hidePauseMenu = true;
            hideModOverlays = true;
            hideGlobedPlayers = true;
            hidePaimonOverlays = true;
            hideCustomCursor = true;
            break;
        case UiFilterPreset::StreamerHud:
            hidePauseButton = true;
            hidePracticeButtons = true;
            hideInfoLabel = true;
            hideHitboxesDebug = true;
            hidePaimonOverlays = true;
            hideCustomCursor = true;
            break;
        case UiFilterPreset::NoModOverlays:
            hideModOverlays = true;
            hideGlobedPlayers = true;
            hidePaimonOverlays = true;
            hideHitboxesDebug = true;
            hideCustomCursor = true;
            break;
        case UiFilterPreset::InvisiblePractice:
            hidePracticeButtons = true;
            hidePracticeCheckpoints = true;
            hidePauseButton = true;
            hideAttemptLabel = true;
            hideModOverlays = true;
            hidePaimonOverlays = true;
            break;
    }
}

void ObsVideoConfig::applyPreset(ObsPreset p) {
    preset = p;
    switch (p) {
        case ObsPreset::Performance720p60:
            width = 1280;
            height = 720;
            fps = 60;
            rateControl = RateControl::VBR;
            qualityPreset = EncoderQualityPreset::Fastest;
            bitrateKbps = 8000;
            verticalShortsMode = false;
            frameBlendAmount = 0.0f;
            break;
        case ObsPreset::Showcase1080p60:
            width = 1920;
            height = 1080;
            fps = 60;
            rateControl = RateControl::CQP;
            qualityPreset = EncoderQualityPreset::Quality;
            bitrateKbps = 20000;
            cqp = 17;
            verticalShortsMode = false;
            break;
        case ObsPreset::Showcase4K60:
            width = 3840;
            height = 2160;
            fps = 60;
            rateControl = RateControl::CQP;
            qualityPreset = EncoderQualityPreset::Quality;
            bitrateKbps = 45000;
            cqp = 16;
            verticalShortsMode = false;
            break;
        case ObsPreset::Stream936p60:
            width = 1664;
            height = 936;
            fps = 60;
            rateControl = RateControl::CBR;
            qualityPreset = EncoderQualityPreset::Balanced;
            bitrateKbps = 6000;
            keyframeIntervalSec = 2;
            verticalShortsMode = false;
            break;
        case ObsPreset::ShortsVertical:
            width = 1080;
            height = 1920;
            fps = 60;
            rateControl = RateControl::VBR;
            qualityPreset = EncoderQualityPreset::Quality;
            bitrateKbps = 18000;
            verticalShortsMode = true;
            break;
        case ObsPreset::Custom:
            break;
    }
}

void ObsVideoConfig::resetPostFx() {
    frameBlendAmount = 0.0f;
    brightness = 0.0f;
    contrast = 1.0f;
    saturation = 1.0f;
    gamma = 1.0f;
    vignette = 0.0f;
    sharpen = 0.0f;
}

void ObsScenesConfig::ensureDefaults() {
    if (!scenes.empty()) {
        if (!findScene(activeSceneId)) activeSceneId = scenes.front().id;
        return;
    }

    auto makeBaseGameSource = [](std::string const& id) {
        ObsSource s;
        s.id = id;
        s.name = "Geometry Dash Capture";
        s.type = ObsSourceType::GameCapture;
        s.visible = true;
        s.x = 0.f;
        s.y = 0.f;
        s.width = 1.f;
        s.height = 1.f;
        s.zOrder = 0;
        return s;
    };

    ObsScene gameplay;
    gameplay.id = "gameplay";
    gameplay.name = "Gameplay";
    gameplay.sources.push_back(makeBaseGameSource("game_main"));

    ObsSource hud;
    hud.id = "hud_stats";
    hud.name = "GD Run Stats";
    hud.type = ObsSourceType::TextHud;
    hud.visible = false;
    hud.x = 0.02f;
    hud.y = 0.92f;
    hud.width = 0.40f;
    hud.height = 0.06f;
    hud.zOrder = 10;
    hud.textTemplate = "{level} | {percent}% (Best {best}%) | Att {attempt} | {cps} CPS";
    gameplay.sources.push_back(std::move(hud));

    ObsSource inputDisplay;
    inputDisplay.id = "input_display";
    inputDisplay.name = "Input & CPS Overlay";
    inputDisplay.type = ObsSourceType::InputDisplay;
    inputDisplay.visible = false;
    inputDisplay.x = 0.02f;
    inputDisplay.y = 0.04f;
    inputDisplay.width = 0.16f;
    inputDisplay.height = 0.08f;
    inputDisplay.zOrder = 15;
    gameplay.sources.push_back(std::move(inputDisplay));

    ObsSource audioVis;
    audioVis.id = "audio_vis";
    audioVis.name = "Audio Spectrum";
    audioVis.type = ObsSourceType::AudioVisualizer;
    audioVis.visible = false;
    audioVis.x = 0.72f;
    audioVis.y = 0.03f;
    audioVis.width = 0.25f;
    audioVis.height = 0.10f;
    audioVis.zOrder = 12;
    gameplay.sources.push_back(std::move(audioVis));

    ObsScene menu;
    menu.id = "menu";
    menu.name = "Menu / Lobby";
    menu.sources.push_back(makeBaseGameSource("game_menu"));

    ObsScene editor;
    editor.id = "editor";
    editor.name = "Level Editor";
    editor.sources.push_back(makeBaseGameSource("game_editor"));

    ObsScene brb;
    brb.id = "brb";
    brb.name = "Pause / BRB";
    brb.sources.push_back(makeBaseGameSource("game_brb"));

    scenes = {std::move(gameplay), std::move(menu), std::move(editor), std::move(brb)};
    activeSceneId = "gameplay";
}

ObsScene* ObsScenesConfig::findScene(std::string const& id) {
    for (auto& s : scenes) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

ObsScene const* ObsScenesConfig::findScene(std::string const& id) const {
    for (auto const& s : scenes) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

std::string ObsScenesConfig::addScene(std::string const& name) {
    int counter = static_cast<int>(scenes.size()) + 1;
    std::string id = fmt::format("scene_{}", counter);
    while (findScene(id)) {
        ++counter;
        id = fmt::format("scene_{}", counter);
    }

    ObsScene sc;
    sc.id = id;
    sc.name = name.empty() ? fmt::format("Scene {}", counter) : name;

    ObsSource game;
    game.id = "game_" + id;
    game.name = "Geometry Dash Capture";
    game.type = ObsSourceType::GameCapture;
    game.visible = true;
    game.x = 0.f;
    game.y = 0.f;
    game.width = 1.f;
    game.height = 1.f;
    game.zOrder = 0;
    sc.sources.push_back(std::move(game));

    scenes.push_back(std::move(sc));
    return id;
}

bool ObsScenesConfig::removeScene(std::string const& id) {
    if (scenes.size() <= 1) return false;
    auto it = std::find_if(scenes.begin(), scenes.end(), [&](ObsScene const& s) { return s.id == id; });
    if (it == scenes.end()) return false;
    scenes.erase(it);
    if (activeSceneId == id && !scenes.empty()) {
        activeSceneId = scenes.front().id;
    }
    return true;
}

bool ObsScenesConfig::duplicateScene(std::string const& id) {
    auto const* src = findScene(id);
    if (!src) return false;
    ObsScene copy = *src;
    int counter = static_cast<int>(scenes.size()) + 1;
    std::string newId = fmt::format("{}_{}", id, counter);
    while (findScene(newId)) {
        ++counter;
        newId = fmt::format("{}_{}", id, counter);
    }
    copy.id = newId;
    copy.name = src->name + " +";
    scenes.push_back(std::move(copy));
    activeSceneId = newId;
    return true;
}

bool ObsScenesConfig::moveSourceZ(std::string const& sceneId, std::string const& sourceId, int delta) {
    auto* sc = findScene(sceneId);
    if (!sc || delta == 0) return false;
    for (auto& src : sc->sources) {
        if (src.id == sourceId) {
            src.zOrder = std::clamp(src.zOrder + delta, -50, 200);
            return true;
        }
    }
    return false;
}

std::filesystem::path ObsConfig::defaultRecordingsDir() {
    auto* mod = Mod::get();
    auto base = mod ? paimon::paths::toStdPath(mod->getSaveDir()) : std::filesystem::temp_directory_path();
    return base / "obs" / "recordings";
}

std::filesystem::path ObsConfig::defaultClipsDir() {
    auto* mod = Mod::get();
    auto base = mod ? paimon::paths::toStdPath(mod->getSaveDir()) : std::filesystem::temp_directory_path();
    return base / "obs" / "clips";
}

std::filesystem::path ObsConfig::configFilePath() {
    auto* mod = Mod::get();
    auto base = mod ? paimon::paths::toStdPath(mod->getSaveDir()) : std::filesystem::temp_directory_path();
    return base / "obs" / "config.json";
}

void ObsConfig::ensureDefaults() {
    if (video.outputDir.empty()) {
        video.outputDir = paimon::paths::toUtf8(defaultRecordingsDir());
    }
    if (clips.clipsDir.empty()) {
        clips.clipsDir = paimon::paths::toUtf8(defaultClipsDir());
    }
    video.width = std::clamp(video.width, 320, 3840) & ~1;
    video.height = std::clamp(video.height, 240, 2160) & ~1;
    video.fps = std::clamp(video.fps, 15, 240);
    video.bitrateKbps = std::clamp(video.bitrateKbps, 500, 100000);
    video.cqp = std::clamp(video.cqp, 10, 40);
    video.keyframeIntervalSec = std::clamp(video.keyframeIntervalSec, 1, 10);
    video.bFrames = std::clamp(video.bFrames, 0, 4);
    video.maxRecordingMinutes = std::clamp(video.maxRecordingMinutes, 0, 600);
    video.frameBlendAmount = std::clamp(video.frameBlendAmount, 0.f, 0.92f);
    video.brightness = std::clamp(video.brightness, -0.3f, 0.3f);
    video.contrast = std::clamp(video.contrast, 0.7f, 1.5f);
    video.saturation = std::clamp(video.saturation, 0.0f, 1.8f);
    video.gamma = std::clamp(video.gamma, 0.7f, 1.4f);
    video.vignette = std::clamp(video.vignette, 0.0f, 0.8f);
    video.sharpen = std::clamp(video.sharpen, 0.0f, 1.0f);

    stream.streamBitrateKbps = std::clamp(stream.streamBitrateKbps, 500, 50000);
    stream.maxReconnectRetries = std::clamp(stream.maxReconnectRetries, 0, 20);

    audio.game.volume = std::clamp(audio.game.volume, 0.f, 2.f);
    audio.mic.volume = std::clamp(audio.mic.volume, 0.f, 2.f);
    audio.desktop.volume = std::clamp(audio.desktop.volume, 0.f, 2.f);
    audio.micNoiseGateDb = std::clamp(audio.micNoiseGateDb, -60.f, -10.f);
    audio.micGateHoldMs = std::clamp(audio.micGateHoldMs, 20.f, 1000.f);
    audio.audioBitrateKbps = std::clamp(audio.audioBitrateKbps, 64, 320);
    audio.audioOffsetMs = std::clamp(audio.audioOffsetMs, -500, 500);

    clips.replaySeconds = std::clamp(clips.replaySeconds, 5, 300);
    clips.postEventSeconds = std::clamp(clips.postEventSeconds, 0.f, 15.f);
    clips.cooldownSeconds = std::clamp(clips.cooldownSeconds, 1.f, 60.f);
    clips.maxClipRamMB = std::clamp(clips.maxClipRamMB, 32, 1024);

    floatingHudCorner = std::clamp(floatingHudCorner, 0, 3);
    scenes.ensureDefaults();
}

bool ObsConfig::load() {
    ensureDefaults();
    auto path = configFilePath();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return false;
    }

    auto textRes = geode::utils::file::readString(paimon::paths::toSdkPath(path));
    if (!textRes) return false;

    auto parsedRes = matjson::parse(textRes.unwrap());
    if (!parsedRes) return false;

    auto const& root = parsedRes.unwrap();
    if (!root.isObject()) return false;

    if (auto const& v = root["video"]; v.isObject()) {
        video.preset = enumOr(v["preset"], video.preset);
        video.width = paimon::json::integerOr<int>(v["width"], video.width);
        video.height = paimon::json::integerOr<int>(v["height"], video.height);
        video.useNativeWindowSize = boolOr(v["useNativeWindowSize"], video.useNativeWindowSize);
        video.keepAspectRatio = boolOr(v["keepAspectRatio"], video.keepAspectRatio);
        video.fps = paimon::json::integerOr<int>(v["fps"], video.fps);
        video.encoder = enumOr(v["encoder"], video.encoder);
        video.rateControl = enumOr(v["rateControl"], video.rateControl);
        video.qualityPreset = enumOr(v["qualityPreset"], video.qualityPreset);
        video.bitrateKbps = paimon::json::integerOr<int>(v["bitrateKbps"], video.bitrateKbps);
        video.cqp = paimon::json::integerOr<int>(v["cqp"], video.cqp);
        video.keyframeIntervalSec = paimon::json::integerOr<int>(v["keyframeIntervalSec"], video.keyframeIntervalSec);
        video.bFrames = paimon::json::integerOr<int>(v["bFrames"], video.bFrames);
        video.container = enumOr(v["container"], video.container);
        video.autoRemuxMp4 = boolOr(v["autoRemuxMp4"], video.autoRemuxMp4);
        video.maxRecordingMinutes = paimon::json::integerOr<int>(v["maxRecordingMinutes"], video.maxRecordingMinutes);
        auto dir = paimon::json::stringOr(v["outputDir"]);
        if (!dir.empty()) video.outputDir = std::move(dir);
        video.verticalShortsMode = boolOr(v["verticalShortsMode"], video.verticalShortsMode);
        video.frameBlendAmount = paimon::json::floatOr(v["frameBlendAmount"], video.frameBlendAmount);
        video.brightness = paimon::json::floatOr(v["brightness"], video.brightness);
        video.contrast = paimon::json::floatOr(v["contrast"], video.contrast);
        video.saturation = paimon::json::floatOr(v["saturation"], video.saturation);
        video.gamma = paimon::json::floatOr(v["gamma"], video.gamma);
        video.vignette = paimon::json::floatOr(v["vignette"], video.vignette);
        video.sharpen = paimon::json::floatOr(v["sharpen"], video.sharpen);
    }

    if (auto const& s = root["stream"]; s.isObject()) {
        stream.service = enumOr(s["service"], stream.service);
        auto url = paimon::json::stringOr(s["serverUrl"]);
        if (!url.empty()) stream.serverUrl = std::move(url);
        stream.streamKey = paimon::json::stringOr(s["streamKey"], stream.streamKey);
        stream.streamBitrateKbps = paimon::json::integerOr<int>(s["streamBitrateKbps"], stream.streamBitrateKbps);
        stream.lowLatency = boolOr(s["lowLatency"], stream.lowLatency);
        stream.autoReconnect = boolOr(s["autoReconnect"], stream.autoReconnect);
        stream.maxReconnectRetries = paimon::json::integerOr<int>(s["maxReconnectRetries"], stream.maxReconnectRetries);
        stream.simultaneousRecord = boolOr(s["simultaneousRecord"], stream.simultaneousRecord);
    }

    if (auto const& a = root["audio"]; a.isObject()) {
        auto readTrack = [](matjson::Value const& tv, ObsAudioTrackConfig& t) {
            if (!tv.isObject()) return;
            t.enabled = boolOr(tv["enabled"], t.enabled);
            t.muted = boolOr(tv["muted"], t.muted);
            t.volume = paimon::json::floatOr(tv["volume"], t.volume);
            t.trackMask = static_cast<uint8_t>(paimon::json::integerOr<int>(tv["trackMask"], t.trackMask));
        };
        readTrack(a["game"], audio.game);
        readTrack(a["mic"], audio.mic);
        readTrack(a["desktop"], audio.desktop);
        audio.micDeviceId = paimon::json::stringOr(a["micDeviceId"], audio.micDeviceId);
        audio.micPushToTalk = boolOr(a["micPushToTalk"], audio.micPushToTalk);
        audio.micNoiseGateDb = paimon::json::floatOr(a["micNoiseGateDb"], audio.micNoiseGateDb);
        audio.micGateHoldMs = paimon::json::floatOr(a["micGateHoldMs"], audio.micGateHoldMs);
        audio.micCompressor = boolOr(a["micCompressor"], audio.micCompressor);
        audio.gameLimiter = boolOr(a["gameLimiter"], audio.gameLimiter);
        audio.audioBitrateKbps = paimon::json::integerOr<int>(a["audioBitrateKbps"], audio.audioBitrateKbps);
        audio.multiTrackAudio = boolOr(a["multiTrackAudio"], audio.multiTrackAudio);
        audio.audioOffsetMs = paimon::json::integerOr<int>(a["audioOffsetMs"], audio.audioOffsetMs);
    }

    readUiFilter(root["uiFilter"], uiFilter);

    if (auto const& c = root["clips"]; c.isObject()) {
        clips.replayEnabled = boolOr(c["replayEnabled"], clips.replayEnabled);
        clips.replaySeconds = paimon::json::integerOr<int>(c["replaySeconds"], clips.replaySeconds);
        clips.postEventSeconds = paimon::json::floatOr(c["postEventSeconds"], clips.postEventSeconds);
        clips.cooldownSeconds = paimon::json::floatOr(c["cooldownSeconds"], clips.cooldownSeconds);
        clips.maxClipRamMB = paimon::json::integerOr<int>(c["maxClipRamMB"], clips.maxClipRamMB);
        clips.clipOnHotkey = boolOr(c["clipOnHotkey"], clips.clipOnHotkey);
        clips.clipOnNewBest = boolOr(c["clipOnNewBest"], clips.clipOnNewBest);
        clips.newBestMinPercent = paimon::json::integerOr<int>(c["newBestMinPercent"], clips.newBestMinPercent);
        clips.clipOnLevelComplete = boolOr(c["clipOnLevelComplete"], clips.clipOnLevelComplete);
        clips.clipOnHighPercentDeath = boolOr(c["clipOnHighPercentDeath"], clips.clipOnHighPercentDeath);
        clips.highDeathMinPercent = paimon::json::integerOr<int>(c["highDeathMinPercent"], clips.highDeathMinPercent);
        clips.clipOnCoinCollected = boolOr(c["clipOnCoinCollected"], clips.clipOnCoinCollected);
        clips.clipOnMicSpike = boolOr(c["clipOnMicSpike"], clips.clipOnMicSpike);
        clips.micSpikeDb = paimon::json::floatOr(c["micSpikeDb"], clips.micSpikeDb);
        clips.clipOnHighCps = boolOr(c["clipOnHighCps"], clips.clipOnHighCps);
        clips.highCpsThreshold = paimon::json::floatOr(c["highCpsThreshold"], clips.highCpsThreshold);
        clips.clipInPracticeMode = boolOr(c["clipInPracticeMode"], clips.clipInPracticeMode);
        clips.saveClipThumbnail = boolOr(c["saveClipThumbnail"], clips.saveClipThumbnail);
        clips.autoRecordOnLevelStart = boolOr(c["autoRecordOnLevelStart"], clips.autoRecordOnLevelStart);
        clips.autoDiscardLowPercent = boolOr(c["autoDiscardLowPercent"], clips.autoDiscardLowPercent);
        clips.autoDiscardThresholdPct = paimon::json::integerOr<int>(c["autoDiscardThresholdPct"], clips.autoDiscardThresholdPct);
        clips.autoChapterMarkers = boolOr(c["autoChapterMarkers"], clips.autoChapterMarkers);
        auto dir = paimon::json::stringOr(c["clipsDir"]);
        if (!dir.empty()) clips.clipsDir = std::move(dir);
    }

    if (auto const& sc = root["scenes"]; sc.isObject()) {
        scenes.activeSceneId = paimon::json::stringOr(sc["activeSceneId"], scenes.activeSceneId);
        scenes.autoSwitchScenes = boolOr(sc["autoSwitchScenes"], scenes.autoSwitchScenes);
        scenes.gameplaySceneId = paimon::json::stringOr(sc["gameplaySceneId"], scenes.gameplaySceneId);
        scenes.menuSceneId = paimon::json::stringOr(sc["menuSceneId"], scenes.menuSceneId);
        scenes.editorSceneId = paimon::json::stringOr(sc["editorSceneId"], scenes.editorSceneId);
        scenes.pauseSceneId = paimon::json::stringOr(sc["pauseSceneId"], scenes.pauseSceneId);
        scenes.transition = enumOr(sc["transition"], scenes.transition);
        scenes.transitionMs = paimon::json::integerOr<int>(sc["transitionMs"], scenes.transitionMs);
        if (sc["items"].isArray()) {
            std::vector<ObsScene> loadedScenes;
            paimon::json::forEachInArray(sc["items"], [&](matjson::Value const& sv) {
                if (!sv.isObject()) return;
                ObsScene scene;
                scene.id = paimon::json::stringOr(sv["id"]);
                scene.name = paimon::json::stringOr(sv["name"]);
                if (scene.id.empty()) return;
                paimon::json::forEachInArray(sv["sources"], [&](matjson::Value const& srcv) {
                    if (!srcv.isObject()) return;
                    ObsSource src;
                    src.id = paimon::json::stringOr(srcv["id"]);
                    src.name = paimon::json::stringOr(srcv["name"]);
                    src.type = enumOr(srcv["type"], src.type);
                    src.visible = boolOr(srcv["visible"], true);
                    src.locked = boolOr(srcv["locked"], false);
                    src.x = paimon::json::floatOr(srcv["x"], 0.f);
                    src.y = paimon::json::floatOr(srcv["y"], 0.f);
                    src.width = paimon::json::floatOr(srcv["width"], 1.f);
                    src.height = paimon::json::floatOr(srcv["height"], 1.f);
                    src.opacity = paimon::json::floatOr(srcv["opacity"], 1.f);
                    src.rotation = paimon::json::floatOr(srcv["rotation"], 0.f);
                    src.zOrder = paimon::json::integerOr<int>(srcv["zOrder"], 0);
                    src.assetPath = paimon::json::stringOr(srcv["assetPath"]);
                    src.textTemplate = paimon::json::stringOr(srcv["textTemplate"], src.textTemplate);
                    src.colorRgba = static_cast<uint32_t>(paimon::json::integerOr<int64_t>(srcv["colorRgba"], src.colorRgba));
                    src.chromaKey = boolOr(srcv["chromaKey"], false);
                    src.chromaColorRgba = static_cast<uint32_t>(paimon::json::integerOr<int64_t>(srcv["chromaColorRgba"], src.chromaColorRgba));
                    src.chromaTolerance = paimon::json::floatOr(srcv["chromaTolerance"], 0.25f);
                    src.circleMask = boolOr(srcv["circleMask"], false);
                    src.webcamDeviceId = paimon::json::stringOr(srcv["webcamDeviceId"]);
                    scene.sources.push_back(std::move(src));
                });
                loadedScenes.push_back(std::move(scene));
            });
            if (!loadedScenes.empty()) scenes.scenes = std::move(loadedScenes);
        }
    }

    showFloatingHud = boolOr(root["showFloatingHud"], true);
    floatingHudCorner = paimon::json::integerOr<int>(root["floatingHudCorner"], 1);
    showReplayToasts = boolOr(root["showReplayToasts"], true);
    minimizeOverheadWhenIdle = boolOr(root["minimizeOverheadWhenIdle"], true);

    ensureDefaults();
    return true;
}

bool ObsConfig::save() const {
    auto path = configFilePath();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);

    auto root = matjson::Value::object();

    auto v = matjson::Value::object();
    v["preset"] = static_cast<int>(video.preset);
    v["width"] = video.width;
    v["height"] = video.height;
    v["useNativeWindowSize"] = video.useNativeWindowSize;
    v["keepAspectRatio"] = video.keepAspectRatio;
    v["fps"] = video.fps;
    v["encoder"] = static_cast<int>(video.encoder);
    v["rateControl"] = static_cast<int>(video.rateControl);
    v["qualityPreset"] = static_cast<int>(video.qualityPreset);
    v["bitrateKbps"] = video.bitrateKbps;
    v["cqp"] = video.cqp;
    v["keyframeIntervalSec"] = video.keyframeIntervalSec;
    v["bFrames"] = video.bFrames;
    v["container"] = static_cast<int>(video.container);
    v["autoRemuxMp4"] = video.autoRemuxMp4;
    v["maxRecordingMinutes"] = video.maxRecordingMinutes;
    v["outputDir"] = video.outputDir;
    v["verticalShortsMode"] = video.verticalShortsMode;
    v["frameBlendAmount"] = video.frameBlendAmount;
    v["brightness"] = video.brightness;
    v["contrast"] = video.contrast;
    v["saturation"] = video.saturation;
    v["gamma"] = video.gamma;
    v["vignette"] = video.vignette;
    v["sharpen"] = video.sharpen;
    root["video"] = std::move(v);

    auto s = matjson::Value::object();
    s["service"] = static_cast<int>(stream.service);
    s["serverUrl"] = stream.serverUrl;
    s["streamKey"] = stream.streamKey;
    s["streamBitrateKbps"] = stream.streamBitrateKbps;
    s["lowLatency"] = stream.lowLatency;
    s["autoReconnect"] = stream.autoReconnect;
    s["maxReconnectRetries"] = stream.maxReconnectRetries;
    s["simultaneousRecord"] = stream.simultaneousRecord;
    root["stream"] = std::move(s);

    auto writeTrack = [](ObsAudioTrackConfig const& t) {
        auto o = matjson::Value::object();
        o["enabled"] = t.enabled;
        o["muted"] = t.muted;
        o["volume"] = t.volume;
        o["trackMask"] = static_cast<int>(t.trackMask);
        return o;
    };
    auto a = matjson::Value::object();
    a["game"] = writeTrack(audio.game);
    a["mic"] = writeTrack(audio.mic);
    a["desktop"] = writeTrack(audio.desktop);
    a["micDeviceId"] = audio.micDeviceId;
    a["micPushToTalk"] = audio.micPushToTalk;
    a["micNoiseGateDb"] = audio.micNoiseGateDb;
    a["micGateHoldMs"] = audio.micGateHoldMs;
    a["micCompressor"] = audio.micCompressor;
    a["gameLimiter"] = audio.gameLimiter;
    a["audioBitrateKbps"] = audio.audioBitrateKbps;
    a["multiTrackAudio"] = audio.multiTrackAudio;
    a["audioOffsetMs"] = audio.audioOffsetMs;
    root["audio"] = std::move(a);

    auto uif = matjson::Value::object();
    writeUiFilter(uif, uiFilter);
    root["uiFilter"] = std::move(uif);

    auto c = matjson::Value::object();
    c["replayEnabled"] = clips.replayEnabled;
    c["replaySeconds"] = clips.replaySeconds;
    c["postEventSeconds"] = clips.postEventSeconds;
    c["cooldownSeconds"] = clips.cooldownSeconds;
    c["maxClipRamMB"] = clips.maxClipRamMB;
    c["clipOnHotkey"] = clips.clipOnHotkey;
    c["clipOnNewBest"] = clips.clipOnNewBest;
    c["newBestMinPercent"] = clips.newBestMinPercent;
    c["clipOnLevelComplete"] = clips.clipOnLevelComplete;
    c["clipOnHighPercentDeath"] = clips.clipOnHighPercentDeath;
    c["highDeathMinPercent"] = clips.highDeathMinPercent;
    c["clipOnCoinCollected"] = clips.clipOnCoinCollected;
    c["clipOnMicSpike"] = clips.clipOnMicSpike;
    c["micSpikeDb"] = clips.micSpikeDb;
    c["clipOnHighCps"] = clips.clipOnHighCps;
    c["highCpsThreshold"] = clips.highCpsThreshold;
    c["clipInPracticeMode"] = clips.clipInPracticeMode;
    c["saveClipThumbnail"] = clips.saveClipThumbnail;
    c["autoRecordOnLevelStart"] = clips.autoRecordOnLevelStart;
    c["autoDiscardLowPercent"] = clips.autoDiscardLowPercent;
    c["autoDiscardThresholdPct"] = clips.autoDiscardThresholdPct;
    c["autoChapterMarkers"] = clips.autoChapterMarkers;
    c["clipsDir"] = clips.clipsDir;
    root["clips"] = std::move(c);

    auto sc = matjson::Value::object();
    sc["activeSceneId"] = scenes.activeSceneId;
    sc["autoSwitchScenes"] = scenes.autoSwitchScenes;
    sc["gameplaySceneId"] = scenes.gameplaySceneId;
    sc["menuSceneId"] = scenes.menuSceneId;
    sc["editorSceneId"] = scenes.editorSceneId;
    sc["pauseSceneId"] = scenes.pauseSceneId;
    sc["transition"] = static_cast<int>(scenes.transition);
    sc["transitionMs"] = scenes.transitionMs;
    auto sceneArr = matjson::Value::array();
    for (auto const& scene : scenes.scenes) {
        auto sv = matjson::Value::object();
        sv["id"] = scene.id;
        sv["name"] = scene.name;
        auto srcArr = matjson::Value::array();
        for (auto const& src : scene.sources) {
            auto srcv = matjson::Value::object();
            srcv["id"] = src.id;
            srcv["name"] = src.name;
            srcv["type"] = static_cast<int>(src.type);
            srcv["visible"] = src.visible;
            srcv["locked"] = src.locked;
            srcv["x"] = src.x;
            srcv["y"] = src.y;
            srcv["width"] = src.width;
            srcv["height"] = src.height;
            srcv["opacity"] = src.opacity;
            srcv["rotation"] = src.rotation;
            srcv["zOrder"] = src.zOrder;
            srcv["assetPath"] = src.assetPath;
            srcv["textTemplate"] = src.textTemplate;
            srcv["colorRgba"] = static_cast<int64_t>(src.colorRgba);
            srcv["chromaKey"] = src.chromaKey;
            srcv["chromaColorRgba"] = static_cast<int64_t>(src.chromaColorRgba);
            srcv["chromaTolerance"] = src.chromaTolerance;
            srcv["circleMask"] = src.circleMask;
            srcv["webcamDeviceId"] = src.webcamDeviceId;
            srcArr.push(std::move(srcv));
        }
        sv["sources"] = std::move(srcArr);
        sceneArr.push(std::move(sv));
    }
    sc["items"] = std::move(sceneArr);
    root["scenes"] = std::move(sc);

    root["showFloatingHud"] = showFloatingHud;
    root["floatingHudCorner"] = floatingHudCorner;
    root["showReplayToasts"] = showReplayToasts;
    root["minimizeOverheadWhenIdle"] = minimizeOverheadWhenIdle;

    return paimon::file::writeAtomically(path, root.dump(2));
}

char const* presetDisplayName(ObsPreset p) {
    switch (p) {
        case ObsPreset::Performance720p60: return "Perf 720p60";
        case ObsPreset::Showcase1080p60: return "Showcase 1080p60";
        case ObsPreset::Showcase4K60: return "4K60 Ultra";
        case ObsPreset::Stream936p60: return "Stream 936p60";
        case ObsPreset::ShortsVertical: return "Shorts 9:16";
        case ObsPreset::Custom: return "Custom";
    }
    return "Custom";
}

char const* encoderDisplayName(EncoderBackend e) {
    switch (e) {
        case EncoderBackend::Auto: return "Auto (Best GPU)";
        case EncoderBackend::NvencH264: return "NVENC H.264";
        case EncoderBackend::NvencHevc: return "NVENC HEVC";
        case EncoderBackend::NvencAv1: return "NVENC AV1";
        case EncoderBackend::AmfH264: return "AMD AMF H.264";
        case EncoderBackend::AmfHevc: return "AMD AMF HEVC";
        case EncoderBackend::QsvH264: return "Intel QSV H.264";
        case EncoderBackend::QsvHevc: return "Intel QSV HEVC";
        case EncoderBackend::MediaFoundation: return "Win MediaFoundation";
        case EncoderBackend::X264: return "Software x264";
        case EncoderBackend::VideoToolboxH264: return "VideoToolbox H.264";
        case EncoderBackend::VideoToolboxHevc: return "VideoToolbox HEVC";
        case EncoderBackend::AndroidMediaCodecH264: return "MediaCodec H.264";
        case EncoderBackend::AndroidMediaCodecHevc: return "MediaCodec HEVC";
    }
    return "Auto";
}

char const* encoderFfmpegCodec(EncoderBackend e) {
    switch (e) {
        case EncoderBackend::NvencH264: return "h264_nvenc";
        case EncoderBackend::NvencHevc: return "hevc_nvenc";
        case EncoderBackend::NvencAv1: return "av1_nvenc";
        case EncoderBackend::AmfH264: return "h264_amf";
        case EncoderBackend::AmfHevc: return "hevc_amf";
        case EncoderBackend::QsvH264: return "h264_qsv";
        case EncoderBackend::QsvHevc: return "hevc_qsv";
        case EncoderBackend::MediaFoundation: return "h264_mf";
        case EncoderBackend::X264: return "libx264";
        case EncoderBackend::VideoToolboxH264: return "h264_videotoolbox";
        case EncoderBackend::VideoToolboxHevc: return "hevc_videotoolbox";
        case EncoderBackend::AndroidMediaCodecH264: return "h264_mediacodec";
        case EncoderBackend::AndroidMediaCodecHevc: return "hevc_mediacodec";
        case EncoderBackend::Auto: return "libx264";
    }
    return "libx264";
}

char const* streamServiceDefaultUrl(StreamService s) {
    switch (s) {
        case StreamService::Twitch: return "rtmp://live.twitch.tv/app/";
        case StreamService::YouTube: return "rtmp://a.rtmp.youtube.com/live2/";
        case StreamService::Kick: return "rtmps://fa723fc1b171.global-contribute.live-video.net/app/";
        case StreamService::Facebook: return "rtmps://live-api-s.facebook.com:443/rtmp/";
        case StreamService::TikTok: return "rtmp://push.tiktokv.com/live/";
        case StreamService::CustomRTMP: return "rtmp://localhost/live/";
        case StreamService::SRT: return "srt://127.0.0.1:9000?mode=caller";
    }
    return "rtmp://";
}

char const* streamServiceName(StreamService s) {
    switch (s) {
        case StreamService::Twitch: return "Twitch";
        case StreamService::YouTube: return "YouTube";
        case StreamService::Kick: return "Kick";
        case StreamService::Facebook: return "Facebook";
        case StreamService::TikTok: return "TikTok";
        case StreamService::CustomRTMP: return "Custom RTMP";
        case StreamService::SRT: return "SRT";
    }
    return "Custom";
}

char const* containerExtension(OutputContainer c) {
    switch (c) {
        case OutputContainer::MKV: return ".mkv";
        case OutputContainer::FragmentedMP4: return ".mp4";
        case OutputContainer::MP4: return ".mp4";
        case OutputContainer::MOV: return ".mov";
    }
    return ".mkv";
}

} // namespace paimon::obs
