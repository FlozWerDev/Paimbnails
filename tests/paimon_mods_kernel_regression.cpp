#include "../src/features/paimon-mods/kernel/PaiAst.hpp"
#include "../src/features/paimon-mods/kernel/PaiBlockCatalog.hpp"
#include "../src/features/paimon-mods/kernel/PaiCompiler.hpp"
#include "../src/features/paimon-mods/kernel/PaiVM.hpp"
#include "../src/features/paimon-mods/kernel/StarterMods.hpp"
#include "../src/features/paimon-mods/kernel/StateDiffStack.hpp"
#include "../src/features/paimon-mods/forge/PaiGraph.hpp"

#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace paimon::mods;

namespace {

struct MockHost final : IKernelHost {
    KernelSensorSnapshot sensors;
    StateDiffStack state;
    std::vector<std::string> notifications;
    std::vector<std::string> banners;
    std::vector<std::string> hudUpdates;
    std::vector<std::string> hudBars;
    std::vector<std::string> hudAnims;
    std::vector<std::string> menuButtons;
    std::vector<std::string> sfxPlayed;
    std::vector<std::string> particles;
    std::vector<std::string> petMoods;
    std::vector<std::string> petSpeeches;
    std::vector<std::string> logs;
    std::vector<std::string> faults;
    std::vector<AssetSpawnParams> spawnedAssets;
    std::vector<std::string> assetActions;
    std::vector<std::string> modifiedNodes;

    KernelSensorSnapshot readSensors() const override { return sensors; }
    bool queryNodeExists(std::string const& nodeId) const override { return nodeId == "main-title"; }
    double queryAssetX(std::string const&, std::string const& assetId) const override {
        for (auto const& a : spawnedAssets) if (a.id == assetId) return a.x;
        return 0.0;
    }
    double queryAssetY(std::string const&, std::string const& assetId) const override {
        for (auto const& a : spawnedAssets) if (a.id == assetId) return a.y;
        return 0.0;
    }
    void onAssetSpawn(std::string const&, AssetSpawnParams const& p) override { spawnedAssets.push_back(p); }
    void onAssetMove(std::string const&, std::string const& t, float x, float y, float) override {
        assetActions.push_back("move:" + t + ":" + std::to_string(static_cast<int>(x)) + "," + std::to_string(static_cast<int>(y)));
    }
    void onAssetVisible(std::string const&, std::string const& t, bool v) override {
        assetActions.push_back("vis:" + t + ":" + (v ? "1" : "0"));
    }
    void onAssetSetButton(std::string const&, std::string const& id, bool b) override {
        assetActions.push_back("btn:" + id + ":" + (b ? "1" : "0"));
    }
    void onAssetAnimate(std::string const&, std::string const& t, std::string const& anim, float) override {
        assetActions.push_back("anim:" + t + ":" + anim);
    }
    void onSceneModifyNode(std::string const&, std::string const& id, float dx, float dy,
                           float, float, bool, std::string const&) override {
        modifiedNodes.push_back(id + ":" + std::to_string(static_cast<int>(dx)) + "," + std::to_string(static_cast<int>(dy)));
    }
    void onAssetMoveBy(std::string const&, std::string const& t, float dx, float dy, float) override {
        assetActions.push_back("moveby:" + t + ":" + std::to_string(static_cast<int>(dx)) + "," + std::to_string(static_cast<int>(dy)));
    }
    void onAssetSetSprite(std::string const&, std::string const& id, std::string const& sp) override {
        assetActions.push_back("sprite:" + id + ":" + sp);
    }
    void onAssetLabel(std::string const&, std::string const& id, std::string const& txt,
                      std::string const&, float, float, float, std::string const&, std::string const&) override {
        assetActions.push_back("label:" + id + ":" + txt);
    }
    void onFloatingText(std::string const&, std::string const& txt, float, float, std::string const&, float) override {
        hudUpdates.push_back("float:" + txt);
    }
    void onParticlesAt(std::string const&, std::string const& pre, float, float, int cnt, std::string const&) override {
        particles.push_back(pre + "@:" + std::to_string(cnt));
    }
    void onNotify(std::string const&, std::string const& text, std::string const& style) override {
        notifications.push_back(style + ":" + text);
    }
    void onBanner(std::string const&, std::string const& title, std::string const& subtitle,
                  std::string const&, float) override {
        banners.push_back(title + "|" + subtitle);
    }
    void onHudText(std::string const&, std::string const& id, std::string const& text,
                   std::string const&, std::string const&, float) override {
        hudUpdates.push_back(id + "=" + text);
    }
    void onHudBar(std::string const&, std::string const& id, std::string const& label,
                  float val, float mx, std::string const&, std::string const&) override {
        hudBars.push_back(id + ":" + label + ":" + std::to_string(static_cast<int>(val)) + "/" + std::to_string(static_cast<int>(mx)));
    }
    void onHudAnimate(std::string const&, std::string const& id, std::string const& anim) override {
        hudAnims.push_back(id + ":" + anim);
    }
    void onHudRemove(std::string const&, std::string const& id) override {
        hudUpdates.push_back("remove:" + id);
    }
    void onMenuButton(std::string const&, std::string const& buttonId,
                      std::string const& label, std::string const& layer) override {
        menuButtons.push_back(layer + ":" + buttonId + ":" + label);
    }
    void onHudOpacity(std::string const& modId, float opacity) override {
        state.layerFor(modId).hudOpacity = opacity;
    }
    void onAlert(std::string const&, std::string const&, std::string const&) override {}
    void onScreenTint(std::string const& modId, std::string const&, float opacity, float duration) override {
        ScreenTintState t; t.opacity = opacity; t.remainingSec = duration; t.totalSec = duration; t.timed = duration > 0.f;
        state.layerFor(modId).screenTint = t;
    }
    void onFlash(std::string const& modId, std::string const&, float opacity, float duration) override {
        ScreenTintState t; t.opacity = opacity; t.remainingSec = duration; t.totalSec = duration; t.timed = true; t.fadeOut = true;
        state.layerFor(modId).flash = t;
    }
    void onCameraShake(std::string const& modId, float intensity, float duration) override {
        state.layerFor(modId).cameraShake = CameraShakeState{intensity, duration};
    }
    void onCameraZoom(std::string const& modId, float zoom, float duration) override {
        state.layerFor(modId).cameraZoom = CameraZoomState{zoom, duration, duration};
    }
    void onShaderFx(std::string const& modId, std::string const& effect, float intensity, float duration) override {
        if (effect == "clear") state.layerFor(modId).shaderFx.reset();
        else state.layerFor(modId).shaderFx = ShaderFxState{effect, intensity, duration, duration > 0.f};
    }
    void onParticles(std::string const&, std::string const& preset, int count, std::string const&) override {
        particles.push_back(preset + ":" + std::to_string(count));
    }
    void onRainbowHud(std::string const& modId, bool enabled, float speed) override {
        state.layerFor(modId).rainbowHud = RainbowHudState{enabled, speed};
    }
    void onClearFx(std::string const& modId) override { state.clearVisualFor(modId); }
    void onPlaySfx(std::string const&, std::string const& sound, float, float) override { sfxPlayed.push_back(sound); }
    void onMusicVolume(std::string const& modId, float v) override { state.layerFor(modId).musicVolume = v; }
    void onSfxVolume(std::string const& modId, float v) override { state.layerFor(modId).sfxVolume = v; }
    void onMusicPitch(std::string const& modId, float p) override { state.layerFor(modId).musicPitch = p; }
    void onResetAudioMix(std::string const& modId) override { state.clearAudioFor(modId); }
    void onSetTimeScale(std::string const& modId, float scale) override {
        auto& l = state.layerFor(modId); l.timeScale = scale; l.forcesSafeMode = true;
    }
    void onSetPlayerScale(std::string const& modId, float scale) override {
        auto& l = state.layerFor(modId); l.playerScale = scale; l.forcesSafeMode = true;
    }
    void onSetGravityMult(std::string const& modId, float mult) override {
        auto& l = state.layerFor(modId); l.gravityMult = mult; l.forcesSafeMode = true;
    }
    void onSetPlayerTint(std::string const& modId, std::string const&) override {
        auto& l = state.layerFor(modId); l.playerTint = RgbTint{85, 255, 255}; l.forcesSafeMode = true;
    }
    void onSetPlayerOpacity(std::string const& modId, float op) override {
        auto& l = state.layerFor(modId); l.playerOpacity = op; l.forcesSafeMode = true;
    }
    void onResetSandbox(std::string const& modId) override { state.clearSandboxFor(modId); }
    void onPetReact(std::string const&, std::string const& mood) override { petMoods.push_back(mood); }
    void onPetSay(std::string const&, std::string const& text) override { petSpeeches.push_back(text); }
    void onCopyClipboard(std::string const&, std::string const&) override {}
    void onOpenHubTab(std::string const&, std::string const&) override {}
    void onLog(std::string const&, std::string const& message) override { logs.push_back(message); }
    void onModFault(std::string const& modId, std::string const& blockId, std::string const& reason) override {
        faults.push_back(modId + "@" + blockId + ":" + reason);
    }
};

void testAll7StartersAnd150BlocksCatalog() {
    assert(getBlockCatalog().size() >= 265);
    auto starters = getStarterModTemplates();
    assert(starters.size() == 7);

    for (auto const& doc : starters) {
        std::string json = serializePmodJson(doc, true);
        auto parsed = parsePmodJson(json);
        assert(parsed.ok);
        auto compiled = compilePmod(parsed.doc);
        assert(compiled.ok);
        assert(!compiled.program.code.empty());
        if (doc.manifest.id == "paimon.low-gravity-sandbox") {
            assert(!compiled.program.isFairPlay);
            assert(compiled.program.requiresSafeMode);
        } else {
            assert(compiled.program.isFairPlay);
            assert(!compiled.program.requiresSafeMode);
        }
    }
}

void testNewBestHypeAndTelemetryInterval() {
    auto starters = getStarterModTemplates();
    // Starter 5: New Best Hype & Confetti
    {
        auto c = compilePmod(starters[4]);
        assert(c.ok);
        PaiVMInstance vm(c.program);
        MockHost host;
        host.sensors.levelName = "Bloodbath";
        vm.dispatchEvent({EVT_NEW_BEST, "", 78.0}, host);
        assert(host.banners.size() == 1 && host.banners[0] == "NEW BEST!!|Bloodbath");
        assert(host.particles.size() == 1 && host.particles[0] == "confetti:32");
        assert(host.petSpeeches.size() == 1);
        assert(host.state.composite().rainbowHud.has_value() && host.state.composite().rainbowHud->enabled);
        assert(host.state.composite().flash.has_value());
    }

    // Starter 6: Live Telemetry HUD (event.interval + math.unary + text.case + ui.hud_bar + mode_changed)
    {
        auto c = compilePmod(starters[5]);
        assert(c.ok);
        PaiVMInstance vm(c.program);
        MockHost host;
        host.sensors.screen = "PlayLayer";
        host.sensors.fps = 239.6;
        host.sensors.gamemode = "wave";
        host.sensors.levelName = "Nine Circles";
        host.sensors.percent = 64.0;

        vm.tick(0.30f, host);
        assert(host.hudUpdates.size() == 1 && host.hudUpdates[0] == "tele_fps=FPS: 240 | WAVE");
        assert(host.hudBars.size() == 1 && host.hudBars[0] == "tele_bar:Nine Circles:64/100");

        vm.dispatchEvent({EVT_MODE_CHANGED, "ship", 65.0}, host);
        assert(host.hudAnims.size() == 1 && host.hudAnims[0] == "tele_fps:pulse");
    }
}

void testHotkeyIncVarMathAudioRollback() {
    PmodDocument doc;
    doc.manifest.id = "test.polish";
    doc.manifest.name = "Polish Suite";

    BlockNode hat;
    hat.id = "h_key";
    hat.kind = "event.key_pressed";
    hat.inputs["key"] = ExprNode::makeLiteral("F6", ValueKind::Choice);

    BlockNode inc;
    inc.id = "b_inc";
    inc.kind = "data.inc_var";
    inc.inputs["name"] = ExprNode::makeLiteral("hits");
    inc.inputs["delta"] = ExprNode::makeCall("math.lerp", {
        {"a", ExprNode::makeLiteral("0", ValueKind::Number)},
        {"b", ExprNode::makeLiteral("10", ValueKind::Number)},
        {"t", ExprNode::makeLiteral("0.5", ValueKind::Number)}
    });

    BlockNode pitch;
    pitch.id = "b_pitch";
    pitch.kind = "audio.music_pitch";
    pitch.inputs["pitch"] = ExprNode::makeLiteral("1.25", ValueKind::Number);

    BlockNode zoom;
    zoom.id = "b_zoom";
    zoom.kind = "visual.camera_zoom";
    zoom.inputs["zoom"] = ExprNode::makeLiteral("1.15", ValueKind::Number);
    zoom.inputs["duration"] = ExprNode::makeLiteral("0.5", ValueKind::Number);

    BlockNode logBlk;
    logBlk.id = "b_log";
    logBlk.kind = "paimon.log";
    logBlk.inputs["message"] = ExprNode::makeCall("data.get_var", {{"name", ExprNode::makeLiteral("hits")}});

    hat.body = {inc, pitch, zoom, logBlk};
    doc.scripts.push_back(hat);

    auto c = compilePmod(doc);
    assert(c.ok);
    assert(c.program.isFairPlay);
    assert((c.program.capabilities & CAP_INPUT_HOTKEY) != 0);
    assert((c.program.capabilities & CAP_AUDIO_MIX) != 0);

    PaiVMInstance vm(c.program);
    MockHost host;

    // Wrong key ignored
    vm.dispatchEvent({EVT_KEY_PRESSED, "F7", 0.0}, host);
    assert(host.logs.empty());

    // Matching key fires
    vm.dispatchEvent({EVT_KEY_PRESSED, "F6", 0.0}, host);
    assert(host.logs.size() == 1 && host.logs[0] == "5");
    assert(host.state.composite().musicPitch.has_value());
    assert(std::fabs(*host.state.composite().musicPitch - 1.25f) < 1e-4f);
    assert(host.state.composite().cameraZoom.has_value());

    // Unload cleanly rolls back audio pitch and camera zoom
    host.state.removeMod("test.polish");
    assert(!host.state.composite().musicPitch.has_value());
    assert(!host.state.composite().cameraZoom.has_value());
}

void testWatchdogKillsInfiniteLoop() {
    PmodDocument doc;
    doc.manifest.id = "test.loop";
    doc.manifest.name = "Loop Stress";
    BlockNode hat; hat.id = "h_loop"; hat.kind = "event.mod_loaded";
    BlockNode rep; rep.id = "b_rep"; rep.kind = "control.repeat";
    rep.inputs["count"] = ExprNode::makeLiteral("100000", ValueKind::Number);
    BlockNode setVar; setVar.id = "b_inc"; setVar.kind = "data.inc_var";
    setVar.inputs["name"] = ExprNode::makeLiteral("x");
    setVar.inputs["delta"] = ExprNode::makeLiteral("1", ValueKind::Number);
    rep.body.push_back(setVar);
    hat.body.push_back(rep);
    doc.scripts.push_back(hat);

    auto c = compilePmod(doc);
    assert(c.ok);
    PaiVMInstance vm(c.program);
    MockHost host;
    vm.dispatchEvent({EVT_MOD_LOADED, "", 0.0}, host);
    assert(vm.isFaulted());
    assert(host.faults.size() == 1);
}

void testSceneAssetsListsSignalsAndText() {
    // 1. Starter 7 (Menu Custom Studio Demo)
    auto starters = getStarterModTemplates();
    {
        auto c = compilePmod(starters[6]);
        assert(c.ok);
        assert(c.program.isFairPlay);
        assert((c.program.capabilities & CAP_SCENE_ASSETS) != 0);
        PaiVMInstance vm(c.program);
        MockHost host;
        vm.dispatchEvent({EVT_MENU_OPENED, "", 0.0}, host);
        assert(host.spawnedAssets.size() == 2);
        assert(host.spawnedAssets[0].id == "estrella_flotante");
        assert(host.spawnedAssets[0].group == "deco");
        assert(!host.spawnedAssets[0].asButton);
        assert(host.spawnedAssets[1].id == "diamante_boton");
        assert(host.spawnedAssets[1].asButton);
        assert(host.assetActions.size() == 1 && host.assetActions[0] == "anim:group:deco:float");
        vm.dispatchEvent({EVT_BUTTON_CLICKED, "diamante_boton", 0.0}, host);
        assert(host.particles.size() == 1 && host.notifications.size() == 1);
    }

    // 2. Lists, signals, bounded while, toggle_var, text.format_time/replace/length, scene.modify_node
    PmodDocument doc;
    doc.manifest.id = "test.pass3";
    doc.manifest.name = "Pass 3 Suite";

    BlockNode onLoad;
    onLoad.id = "h_load";
    onLoad.kind = "event.mod_loaded";

    BlockNode push1; push1.id = "b_p1"; push1.kind = "data.list_push";
    push1.inputs["list"] = ExprNode::makeLiteral("items");
    push1.inputs["value"] = ExprNode::makeCall("text.format_time", {{"seconds", ExprNode::makeLiteral("65.42", ValueKind::Number)}});

    BlockNode push2; push2.id = "b_p2"; push2.kind = "data.list_push";
    push2.inputs["list"] = ExprNode::makeLiteral("items");
    push2.inputs["value"] = ExprNode::makeCall("text.replace", {
        {"text", ExprNode::makeLiteral("Hola GD!", ValueKind::Text)},
        {"from", ExprNode::makeLiteral("GD", ValueKind::Text)},
        {"to", ExprNode::makeLiteral("Paimon", ValueKind::Text)}
    });

    BlockNode tog; tog.id = "b_tog"; tog.kind = "data.toggle_var";
    tog.inputs["name"] = ExprNode::makeLiteral("flag");

    BlockNode wloop; wloop.id = "b_wl"; wloop.kind = "control.while_bounded";
    wloop.inputs["condition"] = ExprNode::makeCall("logic.compare", {
        {"a", ExprNode::makeCall("data.get_var", {{"name", ExprNode::makeLiteral("cnt")}})},
        {"op", ExprNode::makeLiteral("<", ValueKind::Choice)},
        {"b", ExprNode::makeLiteral("3", ValueKind::Number)}
    });
    BlockNode incCnt; incCnt.id = "b_inc_cnt"; incCnt.kind = "data.inc_var";
    incCnt.inputs["name"] = ExprNode::makeLiteral("cnt");
    incCnt.inputs["delta"] = ExprNode::makeLiteral("1", ValueKind::Number);
    wloop.body.push_back(incCnt);

    BlockNode modNode; modNode.id = "b_mn"; modNode.kind = "scene.modify_node";
    modNode.inputs["node_id"] = ExprNode::makeLiteral("main-title");
    modNode.inputs["dx"] = ExprNode::makeLiteral("12", ValueKind::Number);
    modNode.inputs["dy"] = ExprNode::makeLiteral("-8", ValueKind::Number);
    modNode.inputs["scale"] = ExprNode::makeLiteral("1.1", ValueKind::Number);
    modNode.inputs["opacity"] = ExprNode::makeLiteral("1.0", ValueKind::Number);
    modNode.inputs["visible"] = ExprNode::makeLiteral("true", ValueKind::Choice);
    modNode.inputs["color"] = ExprNode::makeLiteral("#FFFFFF", ValueKind::Color);

    BlockNode bcast; bcast.id = "b_bc"; bcast.kind = "control.broadcast";
    bcast.inputs["signal"] = ExprNode::makeLiteral("done_init");

    onLoad.body = {push1, push2, tog, wloop, modNode, bcast};

    BlockNode onSig;
    onSig.id = "h_sig";
    onSig.kind = "event.custom_signal";
    onSig.inputs["signal"] = ExprNode::makeLiteral("done_init");

    BlockNode log1; log1.id = "b_l1"; log1.kind = "paimon.log";
    log1.inputs["message"] = ExprNode::makeCall("data.list_get", {
        {"list", ExprNode::makeLiteral("items")},
        {"index", ExprNode::makeLiteral("0", ValueKind::Number)}
    });
    BlockNode log2; log2.id = "b_l2"; log2.kind = "paimon.log";
    log2.inputs["message"] = ExprNode::makeCall("data.list_get", {
        {"list", ExprNode::makeLiteral("items")},
        {"index", ExprNode::makeLiteral("1", ValueKind::Number)}
    });
    BlockNode log3; log3.id = "b_l3"; log3.kind = "paimon.log";
    log3.inputs["message"] = ExprNode::makeCall("data.list_len", {{"list", ExprNode::makeLiteral("items")}});
    BlockNode log4; log4.id = "b_l4"; log4.kind = "paimon.log";
    log4.inputs["message"] = ExprNode::makeCall("data.get_var", {{"name", ExprNode::makeLiteral("cnt")}});

    onSig.body = {log1, log2, log3, log4};
    doc.scripts = {onLoad, onSig};

    auto c = compilePmod(doc);
    assert(c.ok);
    PaiVMInstance vm(c.program);
    MockHost host;
    vm.dispatchEvent({EVT_MOD_LOADED, "", 0.0}, host);
    assert(host.modifiedNodes.size() == 1 && host.modifiedNodes[0] == "main-title:12,-8");
    assert(host.logs.size() == 4);
    assert(host.logs[0] == "01:05.42");
    assert(host.logs[1] == "Hola Paimon!");
    assert(host.logs[2] == "2");
    assert(host.logs[3] == "3");
}

void testPass4MathTextCooldownAndSceneExtras() {
    PmodDocument doc;
    doc.manifest.id = "test.pass4";
    doc.manifest.name = "Pass 4 Suite";

    BlockNode hat;
    hat.id = "h_p4";
    hat.kind = "event.mod_loaded";

    BlockNode pushA; pushA.id = "b_pa"; pushA.kind = "data.list_push";
    pushA.inputs["list"] = ExprNode::makeLiteral("bag");
    pushA.inputs["value"] = ExprNode::makeLiteral("alpha");

    BlockNode pushB; pushB.id = "b_pb"; pushB.kind = "data.list_push";
    pushB.inputs["list"] = ExprNode::makeLiteral("bag");
    pushB.inputs["value"] = ExprNode::makeLiteral("beta");

    BlockNode lHas; lHas.id = "b_lh"; lHas.kind = "paimon.log";
    lHas.inputs["message"] = ExprNode::makeCall("data.list_contains", {
        {"list", ExprNode::makeLiteral("bag")}, {"value", ExprNode::makeLiteral("beta")}
    });

    BlockNode rm0; rm0.id = "b_rm0"; rm0.kind = "data.list_remove_at";
    rm0.inputs["list"] = ExprNode::makeLiteral("bag");
    rm0.inputs["index"] = ExprNode::makeLiteral("0", ValueKind::Number);

    BlockNode lDist; lDist.id = "b_ld"; lDist.kind = "paimon.log";
    lDist.inputs["message"] = ExprNode::makeCall("math.distance", {
        {"x1", ExprNode::makeLiteral("0", ValueKind::Number)},
        {"y1", ExprNode::makeLiteral("0", ValueKind::Number)},
        {"x2", ExprNode::makeLiteral("3", ValueKind::Number)},
        {"y2", ExprNode::makeLiteral("4", ValueKind::Number)}
    });

    BlockNode lRemap; lRemap.id = "b_lr"; lRemap.kind = "paimon.log";
    lRemap.inputs["message"] = ExprNode::makeCall("math.remap", {
        {"x", ExprNode::makeLiteral("50", ValueKind::Number)},
        {"in_min", ExprNode::makeLiteral("0", ValueKind::Number)},
        {"in_max", ExprNode::makeLiteral("100", ValueKind::Number)},
        {"out_min", ExprNode::makeLiteral("10", ValueKind::Number)},
        {"out_max", ExprNode::makeLiteral("20", ValueKind::Number)}
    });

    BlockNode lSplit; lSplit.id = "b_ls"; lSplit.kind = "paimon.log";
    lSplit.inputs["message"] = ExprNode::makeCall("text.split_get", {
        {"text", ExprNode::makeLiteral("uno,dos,tres")},
        {"sep", ExprNode::makeLiteral(",")},
        {"index", ExprNode::makeLiteral("1", ValueKind::Number)}
    });

    BlockNode lPad; lPad.id = "b_lp"; lPad.kind = "paimon.log";
    lPad.inputs["message"] = ExprNode::makeCall("text.pad_zero", {
        {"value", ExprNode::makeLiteral("7", ValueKind::Number)},
        {"width", ExprNode::makeLiteral("3", ValueKind::Number)}
    });

    BlockNode lCd1; lCd1.id = "b_cd1"; lCd1.kind = "paimon.log";
    lCd1.inputs["message"] = ExprNode::makeCall("control.cooldown_ready", {
        {"id", ExprNode::makeLiteral("ping")}, {"seconds", ExprNode::makeLiteral("2.0", ValueKind::Number)}
    });

    BlockNode lCd2; lCd2.id = "b_cd2"; lCd2.kind = "paimon.log";
    lCd2.inputs["message"] = ExprNode::makeCall("control.cooldown_ready", {
        {"id", ExprNode::makeLiteral("ping")}, {"seconds", ExprNode::makeLiteral("2.0", ValueKind::Number)}
    });

    BlockNode mvBy; mvBy.id = "b_mv"; mvBy.kind = "asset.move_by";
    mvBy.inputs["target"] = ExprNode::makeLiteral("a1");
    mvBy.inputs["dx"] = ExprNode::makeLiteral("15", ValueKind::Number);
    mvBy.inputs["dy"] = ExprNode::makeLiteral("-5", ValueKind::Number);
    mvBy.inputs["duration"] = ExprNode::makeLiteral("0.2", ValueKind::Number);

    BlockNode ftxt; ftxt.id = "b_ft"; ftxt.kind = "ui.floating_text";
    ftxt.inputs["text"] = ExprNode::makeLiteral("CLUTCH!");
    ftxt.inputs["x"] = ExprNode::makeLiteral("100", ValueKind::Number);
    ftxt.inputs["y"] = ExprNode::makeLiteral("120", ValueKind::Number);
    ftxt.inputs["color"] = ExprNode::makeLiteral("#66FF99", ValueKind::Color);
    ftxt.inputs["duration"] = ExprNode::makeLiteral("1.0", ValueKind::Number);

    BlockNode pat; pat.id = "b_pat"; pat.kind = "visual.confetti_at";
    pat.inputs["preset"] = ExprNode::makeLiteral("sparks", ValueKind::Choice);
    pat.inputs["x"] = ExprNode::makeLiteral("200", ValueKind::Number);
    pat.inputs["y"] = ExprNode::makeLiteral("150", ValueKind::Number);
    pat.inputs["count"] = ExprNode::makeLiteral("12", ValueKind::Number);
    pat.inputs["color"] = ExprNode::makeLiteral("#FFD84D", ValueKind::Color);

    hat.body = {pushA, pushB, lHas, rm0, lDist, lRemap, lSplit, lPad, lCd1, lCd2, mvBy, ftxt, pat};
    doc.scripts.push_back(hat);

    auto c = compilePmod(doc);
    assert(c.ok);
    PaiVMInstance vm(c.program);
    MockHost host;
    vm.dispatchEvent({EVT_MOD_LOADED, "", 0.0}, host);

    assert(host.logs.size() == 7);
    assert(host.logs[0] == "true");
    assert(host.logs[1] == "5");
    assert(host.logs[2] == "15");
    assert(host.logs[3] == "dos");
    assert(host.logs[4] == "007");
    assert(host.logs[5] == "true");
    assert(host.logs[6] == "false");
    assert(host.assetActions.size() == 1 && host.assetActions[0] == "moveby:a1:15,-5");
    assert(host.hudUpdates.size() == 1 && host.hudUpdates[0] == "float:CLUTCH!");
    assert(host.particles.size() == 1 && host.particles[0] == "sparks@:12");
}

} // namespace

namespace {

struct ReentrantHost final : IKernelHost {
    MockHost inner;
    PaiVMInstance* vm = nullptr;
    int reentries = 0;
    KernelSensorSnapshot readSensors() const override { return inner.sensors; }
    void onNotify(std::string const& modId, std::string const& text, std::string const& style) override {
        inner.onNotify(modId, text, style);
        // Simulates a host call that synchronously fires another event into the same VM
        // (scene change hooks, popups). Must not invalidate the running fiber.
        if (vm && reentries < 3) {
            ++reentries;
            vm->dispatchEvent({EVT_CUSTOM_SIGNAL, "again", 0.0, {}}, *this);
        }
    }
    void onBanner(std::string const& a, std::string const& b, std::string const& c, std::string const& d, float e) override { inner.onBanner(a, b, c, d, e); }
    void onHudText(std::string const& a, std::string const& b, std::string const& c, std::string const& d, std::string const& e, float f) override { inner.onHudText(a, b, c, d, e, f); }
    void onHudBar(std::string const& a, std::string const& b, std::string const& c, float d, float e, std::string const& f, std::string const& g) override { inner.onHudBar(a, b, c, d, e, f, g); }
    void onHudAnimate(std::string const&, std::string const&, std::string const&) override {}
    void onHudRemove(std::string const&, std::string const&) override {}
    void onMenuButton(std::string const&, std::string const&, std::string const&, std::string const&) override {}
    void onHudOpacity(std::string const&, float) override {}
    void onAlert(std::string const&, std::string const&, std::string const&) override {}
    void onScreenTint(std::string const&, std::string const&, float, float) override {}
    void onFlash(std::string const&, std::string const&, float, float) override {}
    void onCameraShake(std::string const&, float, float) override {}
    void onCameraZoom(std::string const&, float, float) override {}
    void onShaderFx(std::string const&, std::string const&, float, float) override {}
    void onParticles(std::string const&, std::string const&, int, std::string const&) override {}
    void onRainbowHud(std::string const&, bool, float) override {}
    void onClearFx(std::string const&) override {}
    void onPlaySfx(std::string const&, std::string const&, float, float) override {}
    void onMusicVolume(std::string const&, float) override {}
    void onSfxVolume(std::string const&, float) override {}
    void onMusicPitch(std::string const&, float) override {}
    void onResetAudioMix(std::string const&) override {}
    void onSetTimeScale(std::string const&, float) override {}
    void onSetPlayerScale(std::string const&, float) override {}
    void onSetGravityMult(std::string const&, float) override {}
    void onSetPlayerTint(std::string const&, std::string const&) override {}
    void onSetPlayerOpacity(std::string const&, float) override {}
    void onResetSandbox(std::string const&) override {}
    void onPetReact(std::string const&, std::string const&) override {}
    void onPetSay(std::string const&, std::string const&) override {}
    void onCopyClipboard(std::string const&, std::string const&) override {}
    void onOpenHubTab(std::string const&, std::string const&) override {}
    void onLog(std::string const& a, std::string const& m) override { inner.onLog(a, m); }
    void onModFault(std::string const& a, std::string const& b, std::string const& c) override { inner.onModFault(a, b, c); }
};

PmodDocument docFromCode(std::string const& code) {
    auto r = parsePaiLang(code);
    if (!r.ok) {
        std::cerr << "PaiLang error line " << r.errorLine << ": " << r.error << "\n";
        assert(false);
    }
    return r.doc;
}

void testReentrantDispatchIsSafe() {
    auto doc = docFromCode(R"(
mod "Reentry" {
  when event.mod_loaded {
    ui.notify(text: "a", style: "info")
    ui.notify(text: "b", style: "info")
    control.broadcast(signal: "again")
  }
  when event.custom_signal(signal: "again") {
    paimon.log(message: "got " .. sensor.event_text())
  }
}
)");
    auto c = compilePmod(doc);
    assert(c.ok);
    PaiVMInstance vm(c.program);
    ReentrantHost host;
    host.vm = &vm;
    vm.dispatchEvent({EVT_MOD_LOADED, "", 0.0, {}}, host);
    assert(!vm.isFaulted());
    assert(host.inner.notifications.size() == 2);
    // 2 re-entrant dispatches + 1 broadcast (+1 from the third notify-less path) all ran
    assert(host.inner.logs.size() >= 3);
    for (auto const& l : host.inner.logs) assert(l == "got again");
}

void testNewControlBlocksAndInternals() {
    auto doc = docFromCode(R"(
mod "Pass5" {
  setting velocidad: slider = 250 (label: "Velocidad", min: 0, max: 100, step: 5)
  setting secreto: text = "fijo" (editable: false)
  when event.mod_loaded {
    $total = 0
    control.for_range(var: "i", from: 1, to: 5, step: 1) {
      $total += $i
    }
    paimon.log(message: $total)
    paimon.log(message: @velocidad)
    paimon.log(message: text.substring(text: "Paimbnails", start: 0, length: 4))
    paimon.log(message: text.reverse(text: "hola"))
    paimon.log(message: color.rgb(r: 255, g: 0, b: 128))
    paimon.log(message: color.mix(a: "#000000", b: "#FFFFFF", t: 0.5))
    paimon.log(message: math.round_to(x: 3.14159, decimals: 2))
    paimon.log(message: logic.ternary(condition: 3 > 2, a: "si", b: "no"))
    data.list_from_text(list: "c", text: "3,1,2", sep: ",")
    data.list_sort(list: "c", order: "asc")
    paimon.log(message: data.list_join(list: "c", sep: "-"))
    repeat 3 {
      $r += 1
    }
    paimon.log(message: $r)
    control.repeat_until(condition: $r >= 10, max_iter: 100) {
      $r += 1
    }
    paimon.log(message: $r)
    control.wait_until(condition: $flag == 1, timeout: 5)
    paimon.log(message: "despues de esperar")
  }
  when event.interval(seconds: 0.5) {
    $flag = 1
  }
  when event.timeout(seconds: 1) {
    paimon.log(message: "timeout")
  }
}
)");
    auto c = compilePmod(doc);
    assert(c.ok);
    PaiVMInstance vm(c.program);
    MockHost host;
    vm.dispatchEvent({EVT_MOD_LOADED, "", 0.0, {}}, host);
    assert(!vm.isFaulted());
    std::vector<std::string> expect = {"15", "100", "Paim", "aloh", "#FF0080", "#808080", "3.14", "si", "1-2-3", "3", "10"};
    assert(host.logs.size() == expect.size());
    for (size_t i = 0; i < expect.size(); ++i) {
        if (host.logs[i] != expect[i]) std::cerr << "log " << i << ": " << host.logs[i] << " != " << expect[i] << "\n";
        assert(host.logs[i] == expect[i]);
    }
    // Locked setting ignores user values
    vm.setSettingValue("secreto", "hackeado");
    assert(vm.getSettingValue("secreto") == "fijo");
    vm.setSettingValue("velocidad", "42");
    assert(vm.getSettingValue("velocidad") == "40" || vm.getSettingValue("velocidad") == "45");

    for (int i = 0; i < 30; ++i) vm.tick(0.05f, host); // 1.5s: interval sets flag, wait_until resumes, timeout fires
    assert(!vm.isFaulted());
    bool waited = false, timedOut = false;
    for (auto const& l : host.logs) { waited = waited || l == "despues de esperar"; timedOut = timedOut || l == "timeout"; }
    assert(waited && timedOut);
    int timeouts = 0;
    for (int i = 0; i < 40; ++i) vm.tick(0.05f, host);
    for (auto const& l : host.logs) timeouts += l == "timeout";
    assert(timeouts == 1);
}

void testForeverYieldsEachFrame() {
    auto doc = docFromCode(R"(
mod "Forever" {
  when event.mod_loaded {
    siempre {
      $n += 1
      si $n >= 5 {
        paimon.log(message: "cinco")
        control.stop()
      }
    }
  }
}
)");
    auto c = compilePmod(doc);
    assert(c.ok);
    PaiVMInstance vm(c.program);
    MockHost host;
    vm.dispatchEvent({EVT_MOD_LOADED, "", 0.0, {}}, host);
    assert(host.logs.empty()); // only one iteration ran this frame
    for (int i = 0; i < 10; ++i) vm.tick(0.016f, host);
    assert(!vm.isFaulted());
    assert(host.logs.size() == 1 && host.logs[0] == "cinco");
}

void testConcurrentRepeatCountersDoNotShare() {
    auto doc = docFromCode(R"(
mod "Concurrent" {
  when event.custom_signal(signal: "go") {
    repeat 3 {
      $hits += 1
      control.wait(seconds: 0.1)
    }
  }
  when event.custom_signal(signal: "report") {
    paimon.log(message: $hits)
  }
}
)");
    auto c = compilePmod(doc);
    assert(c.ok);
    PaiVMInstance vm(c.program);
    MockHost host;
    vm.dispatchEvent({EVT_CUSTOM_SIGNAL, "go", 0.0, {}}, host);
    vm.tick(0.05f, host);
    vm.dispatchEvent({EVT_CUSTOM_SIGNAL, "go", 0.0, {}}, host);
    for (int i = 0; i < 20; ++i) vm.tick(0.05f, host);
    vm.dispatchEvent({EVT_CUSTOM_SIGNAL, "report", 0.0, {}}, host);
    assert(!vm.isFaulted());
    // With the old shared __loop counter the coroutines corrupted each other's count.
    assert(host.logs.size() == 1 && host.logs[0] == "6");
}

void testPaiLangRoundTripStartersAndWorkspace() {
    for (auto const& doc : getStarterModTemplates()) {
        auto code = formatPaiLang(doc, true);
        auto parsed = parsePaiLang(code, &doc);
        if (!parsed.ok) std::cerr << doc.manifest.id << " line " << parsed.errorLine << ": " << parsed.error << "\n" << code;
        assert(parsed.ok);
        auto a = compilePmod(doc);
        auto b = compilePmod(parsed.doc);
        assert(a.ok && b.ok);
        assert(a.program.code.size() == b.program.code.size());
        // English keywords produce the same program
        auto codeEn = formatPaiLang(doc, false);
        auto parsedEn = parsePaiLang(codeEn, &doc);
        assert(parsedEn.ok);
        assert(compilePmod(parsedEn.doc).program.code.size() == a.program.code.size());
        // Code -> blocks keeps ids where the structure matches
        assert(parsed.doc.scripts.size() == doc.scripts.size());
        for (size_t i = 0; i < doc.scripts.size(); ++i) assert(parsed.doc.scripts[i].id == doc.scripts[i].id);
    }

    auto bad = parsePaiLang("mod \"x\" {\n  when event.mod_loaded {\n    ui.notify(texto: \"hola\")\n  }\n}\n");
    assert(!bad.ok && bad.errorLine == 3);

    PmodDocument doc = docFromCode(R"(mod "WS" { when event.mod_loaded { paimon.log(message: 1) } })");
    doc.workspace.notes.push_back({"n1", "Hola nota", "#FFE27A", 10.f, 20.f});
    doc.workspace.groupColors[doc.scripts[0].id] = "#FF66CC";
    BlockNode loose;
    loose.id = "loose1";
    loose.kind = "ui.notify";
    loose.x = 300.f;
    doc.workspace.looseChains.push_back({loose});
    ExprNode looseExpr = ExprNode::makeCall("sensor.fps");
    looseExpr.x = 50.f;
    doc.workspace.looseExprs.push_back(looseExpr);
    doc.workspace.zoom = 1.4f;
    auto json = serializePmodJson(doc, false);
    auto back = parsePmodJson(json);
    assert(back.ok);
    assert(back.doc.workspace.notes.size() == 1 && back.doc.workspace.notes[0].text == "Hola nota");
    assert(back.doc.workspace.groupColors.size() == 1);
    assert(back.doc.workspace.looseChains.size() == 1 && back.doc.workspace.looseChains[0][0].kind == "ui.notify");
    assert(back.doc.workspace.looseExprs.size() == 1);
    assert(std::fabs(back.doc.workspace.zoom - 1.4f) < 0.01f);
    // workspace does not change the fingerprint
    PmodDocument noWs = doc;
    noWs.workspace = PmodWorkspace{};
    assert(computeAstFingerprint(doc) == computeAstFingerprint(noWs));
}

void testEveryCatalogBlockCompiles() {
    // Every block, with its default parameters, must compile (catches catalog/compiler drift).
    for (auto const& def : getBlockCatalog()) {
        PmodDocument doc;
        doc.manifest.id = "test.catalog";
        doc.manifest.name = "Catalog";
        BlockNode hat;
        hat.id = generateBlockId();
        if (def.shape == BlockShape::Hat) {
            hat.kind = def.kind;
            for (auto const& p : def.params) hat.inputs[p.name] = ExprNode::makeLiteral(p.defaultValue, p.kind);
        } else {
            hat.kind = "event.mod_loaded";
            BlockNode b;
            b.id = generateBlockId();
            if (isExpressionShape(def.shape)) {
                b.kind = "paimon.log";
                ExprNode e = ExprNode::makeCall(def.kind);
                for (auto const& p : def.params) e.args[p.name] = ExprNode::makeLiteral(p.defaultValue, p.kind);
                b.inputs["message"] = e;
            } else {
                b.kind = def.kind;
                for (auto const& p : def.params) b.inputs[p.name] = ExprNode::makeLiteral(p.defaultValue, p.kind);
            }
            hat.body.push_back(b);
        }
        doc.scripts.push_back(hat);
        auto c = compilePmod(doc);
        if (!c.ok) std::cerr << def.kind << ": " << c.error << "\n";
        assert(c.ok);
        PaiVMInstance vm(c.program);
        MockHost host;
        vm.dispatchEvent({EVT_MOD_LOADED, "", 0.0, {}}, host);
        for (int i = 0; i < 3; ++i) vm.tick(0.016f, host);
        // and round-trips through PaiLang
        auto code = formatPaiLang(doc, true);
        auto parsed = parsePaiLang(code, &doc);
        if (!parsed.ok) std::cerr << def.kind << " -> " << parsed.error << "\n" << code;
        assert(parsed.ok);
    }
}

void testForgeGraphRoundTripAndEditing() {
    using namespace paimon::mods::forge;
    for (auto const& doc : getStarterModTemplates()) {
        auto g = graphFromDoc(doc);
        auto back = docFromGraph(g, doc);
        auto a = compilePmod(doc);
        auto b = compilePmod(back);
        assert(a.ok && b.ok);
        assert(a.program.code.size() == b.program.code.size());
        assert(back.scripts.size() == doc.scripts.size());
        for (auto const& n : g.nodes) assert(!(n.x == 0.f && n.y == 0.f) || n.role == NodeRole::Note);
        // second round trip keeps positions stable
        auto g2 = graphFromDoc(back);
        auto back2 = docFromGraph(g2, back);
        assert(serializePmodJson(back, false) == serializePmodJson(back2, false));
    }

    PmodDocument base;
    base.manifest.id = "test.graph";
    base.manifest.name = "Graph";
    Graph g;
    GNode hat; hat.role = NodeRole::Hat; hat.kind = "event.mod_loaded";
    int h = g.add(hat);
    auto mk = [&](char const* kind) { GNode n; n.role = NodeRole::Stmt; n.kind = kind; return g.add(n); };
    int a = mk("paimon.log");
    int b = mk("paimon.log");
    int c = mk("control.if");
    assert(g.connectStmt(h, Slot::Next, a));
    assert(g.connectStmt(h, Slot::Next, b));          // insert before a
    assert(g.find(h)->next == b && g.find(b)->next == a);
    assert(g.connectStmt(a, Slot::Next, c));
    assert(!g.connectStmt(c, Slot::Next, b));         // b is an ancestor: cycle refused
    assert(g.connectStmt(c, Slot::Body, mk("paimon.log")));
    assert(!g.connectStmt(a, Slot::Body, c));          // log has no body
    GNode setting; setting.role = NodeRole::Setting; setting.kind = "setting";
    setting.setting.key = "velocidad"; setting.setting.type = "slider"; setting.setting.defaultValue = "7";
    setting.setting.minVal = 0; setting.setting.maxVal = 10;
    int st = g.add(setting);
    assert(g.connectValue(st, a, "message"));
    GNode fps; fps.role = NodeRole::Expr; fps.kind = "sensor.fps";
    int f = g.add(fps);
    assert(g.connectValue(f, b, "message"));
    assert(g.connectValue(f, c, "condition"));        // fan-out
    assert(!g.connectValue(st, h, "message"));        // hats have no runtime params
    assert(g.groupOf(f) == h);

    auto doc = docFromGraph(g, base);
    assert(doc.settings.size() == 1);
    assert(doc.scripts.size() == 1 && doc.scripts[0].body.size() == 3);
    auto comp = compilePmod(doc);
    assert(comp.ok);
    PaiVMInstance vm(comp.program);
    MockHost host;
    host.sensors.fps = 60.0;
    vm.dispatchEvent({EVT_MOD_LOADED, "", 0.0, {}}, host);
    assert(host.logs.size() == 3 && host.logs[0] == "60" && host.logs[1] == "7");

    // deleting the middle block splices the chain
    g.remove(b);
    assert(g.find(h)->next == a);
    // detaching leaves a loose block that is saved in the workspace but never compiled
    g.detachStmt(c);
    auto doc2 = docFromGraph(g, base);
    assert(doc2.scripts[0].body.size() == 1);
    assert(doc2.workspace.looseChains.size() == 1);
    auto g3 = graphFromDoc(parsePmodJson(serializePmodJson(doc2, false)).doc);
    assert(g3.blockCount() == g.blockCount());
    assert(!graphWarnings(g3, true).empty());
}

} // namespace

int main() {
    testAll7StartersAnd150BlocksCatalog();
    testNewBestHypeAndTelemetryInterval();
    testHotkeyIncVarMathAudioRollback();
    testWatchdogKillsInfiniteLoop();
    testSceneAssetsListsSignalsAndText();
    testPass4MathTextCooldownAndSceneExtras();
    testReentrantDispatchIsSafe();
    testNewControlBlocksAndInternals();
    testForeverYieldsEachFrame();
    testConcurrentRepeatCountersDoNotShare();
    testPaiLangRoundTripStartersAndWorkspace();
    testEveryCatalogBlockCompiles();
    testForgeGraphRoundTripAndEditing();
    std::cout << "paimon_mods_kernel_regression: ALL PASSED (" << getBlockCatalog().size() << " blocks)\n";
    return 0;
}
