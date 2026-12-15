#include "StarterMods.hpp"

namespace paimon::mods {

PmodDocument makeEmptyModTemplate(std::string const& name, std::string const& author, int accountId, bool es) {
    PmodDocument doc;
    doc.manifest.id = sanitizeModId((author.empty() ? "local" : author) + "." + (name.empty() ? "my-mod" : name));
    doc.manifest.name = name.empty() ? (es ? "Mi Paimon Mod" : "My Paimon Mod") : name;
    doc.manifest.version = "1.0.0";
    doc.manifest.author = author.empty() ? "Local" : author;
    doc.manifest.accountId = accountId;
    doc.manifest.tagline = es ? "Creado con PaiForge" : "Created with PaiForge";
    doc.manifest.description = es ? "Mod creado con bloques semanticos en Paimbnails."
                                : "Mod created with semantic blocks in Paimbnails.";
    doc.manifest.category = "visual";
    doc.manifest.tags = {"custom", "paiforge"};

    BlockNode hat;
    hat.id = "hat_loaded";
    hat.kind = "event.mod_loaded";
    BlockNode notify;
    notify.id = "blk_hello";
    notify.kind = "ui.notify";
    notify.inputs["text"] = ExprNode::makeLiteral(es ? "Mod cargado en caliente!" : "Mod hot-loaded!", ValueKind::Text);
    notify.inputs["style"] = ExprNode::makeLiteral("success", ValueKind::Choice);
    hat.body.push_back(std::move(notify));
    doc.scripts.push_back(std::move(hat));
    return doc;
}

std::vector<PmodDocument> getStarterModTemplates(bool es) {
    std::vector<PmodDocument> list;

    // 1. Dramatic Fail FX (Fair Play)
    {
        PmodDocument doc;
        doc.manifest.id = "paimon.dramatic-fail-fx";
        doc.manifest.name = "Dramatic Fail FX";
        doc.manifest.version = "1.0.0";
        doc.manifest.author = "Paimbnails";
        doc.manifest.tagline = es ? "Glitch, sacudida y alerta al morir en porcentajes altos"
                                    : "Glitch, shake & alert when dying at high percentages";
        doc.manifest.description = es ? "Cuando mueres por encima del porcentaje configurado (fuera de practica), activa un pulso de glitch, sacude la camara, suena un SFX y hace reaccionar a tu mascota Paimon."
                                        : "When you die above the configured percentage (outside practice), triggers a glitch pulse, camera shake, SFX and Paimon pet reaction.";
        doc.manifest.category = "visual";
        doc.manifest.tags = {"fx", "death", "fair-play"};

        doc.settings.push_back({"umbral_pct", es ? "Porcentaje minimo (%)" : "Minimum percentage (%)", "number", "70", 0, 99});
        doc.settings.push_back({"shake_power", es ? "Fuerza de sacudida" : "Shake strength", "number", "8", 1, 20});

        BlockNode hat;
        hat.id = "hat_die";
        hat.kind = "event.player_died";

        BlockNode ifHigh;
        ifHigh.id = "blk_if_high";
        ifHigh.kind = "control.if";
        auto cmpPct = ExprNode::makeCall("logic.compare", {
            {"a", ExprNode::makeCall("sensor.percent")},
            {"op", ExprNode::makeLiteral(">=", ValueKind::Choice)},
            {"b", ExprNode::makeCall("data.get_setting", {{"key", ExprNode::makeLiteral("umbral_pct")}})}
        });
        auto notPractice = ExprNode::makeCall("logic.not", {
            {"a", ExprNode::makeCall("sensor.is_practice")}
        });
        ifHigh.inputs["condition"] = ExprNode::makeCall("logic.and", {{"a", cmpPct}, {"b", notPractice}});

        BlockNode fx;
        fx.id = "blk_glitch";
        fx.kind = "visual.shader_fx";
        fx.inputs["effect"] = ExprNode::makeLiteral("glitch", ValueKind::Choice);
        fx.inputs["intensity"] = ExprNode::makeLiteral("0.7", ValueKind::Number);
        fx.inputs["duration"] = ExprNode::makeLiteral("0.45", ValueKind::Number);

        BlockNode shake;
        shake.id = "blk_shake";
        shake.kind = "visual.camera_shake";
        shake.inputs["intensity"] = ExprNode::makeCall("data.get_setting", {{"key", ExprNode::makeLiteral("shake_power")}});
        shake.inputs["duration"] = ExprNode::makeLiteral("0.3", ValueKind::Number);

        BlockNode tint;
        tint.id = "blk_tint";
        tint.kind = "visual.screen_tint";
        tint.inputs["color"] = ExprNode::makeLiteral("#FF2244", ValueKind::Color);
        tint.inputs["opacity"] = ExprNode::makeLiteral("0.28", ValueKind::Number);
        tint.inputs["duration"] = ExprNode::makeLiteral("0.4", ValueKind::Number);

        BlockNode sfx;
        sfx.id = "blk_sfx";
        sfx.kind = "audio.play_sfx";
        sfx.inputs["sound"] = ExprNode::makeLiteral("explode_11.ogg", ValueKind::Choice);
        sfx.inputs["volume"] = ExprNode::makeLiteral("0.85", ValueKind::Number);
        sfx.inputs["pitch"] = ExprNode::makeLiteral("0.85", ValueKind::Number);

        BlockNode note;
        note.id = "blk_notify";
        note.kind = "ui.notify";
        note.inputs["text"] = ExprNode::makeCall("text.concat", {
            {"a", ExprNode::makeLiteral(es ? "Fail doloroso en " : "Painful fail at ", ValueKind::Text)},
            {"b", ExprNode::makeCall("text.concat", {
                {"a", ExprNode::makeCall("sensor.percent")},
                {"b", ExprNode::makeLiteral("%!", ValueKind::Text)}
            })}
        });
        note.inputs["style"] = ExprNode::makeLiteral("warning", ValueKind::Choice);

        BlockNode pet;
        pet.id = "blk_pet";
        pet.kind = "paimon.pet_react";
        pet.inputs["mood"] = ExprNode::makeLiteral("shock", ValueKind::Choice);

        ifHigh.body = {fx, shake, tint, sfx, note, pet};
        hat.body.push_back(std::move(ifHigh));
        doc.scripts.push_back(std::move(hat));
        list.push_back(std::move(doc));
    }

    // 2. Live Session HUD (Fair Play)
    {
        PmodDocument doc;
        doc.manifest.id = "paimon.live-session-hud";
        doc.manifest.name = "Live Session HUD";
        doc.manifest.version = "1.0.0";
        doc.manifest.author = "Paimbnails";
        doc.manifest.tagline = es ? "Muestra intentos y progreso en vivo + celebracion al 100%"
                                    : "Shows live attempts & progress + celebration at 100%";
        doc.manifest.description = es ? "Anade un indicador HUD limpio en la esquina superior izquierda con tu intento actual y celebra al completar un nivel."
                                        : "Adds a clean top-left HUD indicator with your current attempt and celebrates on level completion.";
        doc.manifest.category = "hud";
        doc.manifest.tags = {"hud", "attempts", "fair-play"};

        BlockNode onStart;
        onStart.id = "hat_start";
        onStart.kind = "event.play_started";
        BlockNode hud;
        hud.id = "blk_hud";
        hud.kind = "ui.hud_text";
        hud.inputs["id"] = ExprNode::makeLiteral("session_hud", ValueKind::Text);
        hud.inputs["text"] = ExprNode::makeCall("text.concat", {
            {"a", ExprNode::makeLiteral(es ? "Intento #" : "Attempt #", ValueKind::Text)},
            {"b", ExprNode::makeCall("sensor.attempts")}
        });
        hud.inputs["anchor"] = ExprNode::makeLiteral("top-left", ValueKind::Choice);
        hud.inputs["color"] = ExprNode::makeLiteral("#7CF7FF", ValueKind::Color);
        hud.inputs["scale"] = ExprNode::makeLiteral("0.45", ValueKind::Number);
        onStart.body.push_back(hud);

        BlockNode onDie;
        onDie.id = "hat_die_hud";
        onDie.kind = "event.player_died";
        onDie.body.push_back(hud);

        BlockNode onComplete;
        onComplete.id = "hat_win";
        onComplete.kind = "event.level_completed";
        BlockNode winNote;
        winNote.id = "blk_win_note";
        winNote.kind = "ui.notify";
        winNote.inputs["text"] = ExprNode::makeCall("text.concat", {
            {"a", ExprNode::makeLiteral(es ? "GG! Completado: " : "GG! Completed: ", ValueKind::Text)},
            {"b", ExprNode::makeCall("sensor.level_name")}
        });
        winNote.inputs["style"] = ExprNode::makeLiteral("success", ValueKind::Choice);
        BlockNode winSfx;
        winSfx.id = "blk_win_sfx";
        winSfx.kind = "audio.play_sfx";
        winSfx.inputs["sound"] = ExprNode::makeLiteral("achievement_01.ogg", ValueKind::Choice);
        winSfx.inputs["volume"] = ExprNode::makeLiteral("0.9", ValueKind::Number);
        winSfx.inputs["pitch"] = ExprNode::makeLiteral("1.0", ValueKind::Number);
        onComplete.body = {winNote, winSfx};

        doc.scripts = {onStart, onDie, onComplete};
        list.push_back(std::move(doc));
    }

    // 3. Menu Quick Button Demo (Fair Play)
    {
        PmodDocument doc;
        doc.manifest.id = "paimon.menu-vibe-button";
        doc.manifest.name = "Menu Vibe Button";
        doc.manifest.version = "1.0.0";
        doc.manifest.author = "Paimbnails";
        doc.manifest.tagline = es ? "Anade un boton interactivo al Menu Principal en caliente"
                                    : "Adds a hot-reloaded interactive button to the Main Menu";
        doc.manifest.description = es ? "Ejemplo oficial de botones inyectados por Paimon Mods en MenuLayer que desaparecen limpiamente al desactivar el mod."
                                        : "Official example of buttons injected by Paimon Mods into MenuLayer that cleanly disappear when disabled.";
        doc.manifest.category = "menu";
        doc.manifest.tags = {"menu", "button", "starter"};

        BlockNode onMenu;
        onMenu.id = "hat_menu";
        onMenu.kind = "event.menu_opened";
        BlockNode addBtn;
        addBtn.id = "blk_btn";
        addBtn.kind = "ui.menu_button";
        addBtn.inputs["button_id"] = ExprNode::makeLiteral("vibe_btn", ValueKind::Text);
        addBtn.inputs["label"] = ExprNode::makeLiteral("Vibe!", ValueKind::Text);
        addBtn.inputs["layer"] = ExprNode::makeLiteral("MenuLayer", ValueKind::Choice);
        onMenu.body.push_back(addBtn);

        BlockNode onClick;
        onClick.id = "hat_click";
        onClick.kind = "event.button_clicked";
        onClick.inputs["button_id"] = ExprNode::makeLiteral("vibe_btn", ValueKind::Text);
        BlockNode tint;
        tint.id = "blk_vibe_tint";
        tint.kind = "visual.screen_tint";
        tint.inputs["color"] = ExprNode::makeLiteral("#9B5CFF", ValueKind::Color);
        tint.inputs["opacity"] = ExprNode::makeLiteral("0.22", ValueKind::Number);
        tint.inputs["duration"] = ExprNode::makeLiteral("0.6", ValueKind::Number);
        BlockNode sfx;
        sfx.id = "blk_vibe_sfx";
        sfx.kind = "audio.play_sfx";
        sfx.inputs["sound"] = ExprNode::makeLiteral("crystal01.ogg", ValueKind::Choice);
        sfx.inputs["volume"] = ExprNode::makeLiteral("0.85", ValueKind::Number);
        sfx.inputs["pitch"] = ExprNode::makeLiteral("1.15", ValueKind::Number);
        BlockNode note;
        note.id = "blk_vibe_note";
        note.kind = "ui.notify";
        note.inputs["text"] = ExprNode::makeLiteral(es ? "Paimon Kernel activo en caliente!" : "Paimon Kernel hot-loaded!", ValueKind::Text);
        note.inputs["style"] = ExprNode::makeLiteral("info", ValueKind::Choice);
        onClick.body = {tint, sfx, note};

        doc.scripts = {onMenu, onClick};
        list.push_back(std::move(doc));
    }

    // 4. Low-Gravity Sandbox Fun (Safe Mode automatic!)
    {
        PmodDocument doc;
        doc.manifest.id = "paimon.low-gravity-sandbox";
        doc.manifest.name = "Low-Gravity Sandbox";
        doc.manifest.version = "1.0.0";
        doc.manifest.author = "Paimbnails";
        doc.manifest.tagline = es ? "Modo divertido de baja gravedad con Safe Mode automatico"
                                    : "Fun low-gravity mode with automatic Safe Mode";
        doc.manifest.description = es ? "Mod Sandbox seguro: reduce la velocidad/escala del jugador y activa Safe Mode automatico para que tus records y leaderboards queden 100% protegidos."
                                        : "Safe Sandbox mod: lowers player speed/scale and forces Safe Mode so your records and leaderboards stay 100% protected.";
        doc.manifest.category = "sandbox";
        doc.manifest.tags = {"sandbox", "safe-mode", "fun"};

        doc.settings.push_back({"speed", es ? "Velocidad (0.25..2.0)" : "Speed (0.25..2.0)", "number", "0.8", 0.25, 2.0});
        doc.settings.push_back({"scale", es ? "Escala jugador" : "Player scale", "number", "0.85", 0.4, 2.0});

        BlockNode onPlay;
        onPlay.id = "hat_sandbox";
        onPlay.kind = "event.play_started";

        BlockNode spd;
        spd.id = "blk_spd";
        spd.kind = "gameplay.set_timescale";
        spd.inputs["scale"] = ExprNode::makeCall("data.get_setting", {{"key", ExprNode::makeLiteral("speed")}});

        BlockNode scl;
        scl.id = "blk_scl";
        scl.kind = "gameplay.set_player_scale";
        scl.inputs["scale"] = ExprNode::makeCall("data.get_setting", {{"key", ExprNode::makeLiteral("scale")}});

        BlockNode hud;
        hud.id = "blk_sb_hud";
        hud.kind = "ui.hud_text";
        hud.inputs["id"] = ExprNode::makeLiteral("safe_badge", ValueKind::Text);
        hud.inputs["text"] = ExprNode::makeLiteral(es ? "[SAFE MODE] Sandbox Activo" : "[SAFE MODE] Sandbox Active", ValueKind::Text);
        hud.inputs["anchor"] = ExprNode::makeLiteral("top-center", ValueKind::Choice);
        hud.inputs["color"] = ExprNode::makeLiteral("#FFB84D", ValueKind::Color);
        hud.inputs["scale"] = ExprNode::makeLiteral("0.42", ValueKind::Number);

        onPlay.body = {spd, scl, hud};
        doc.scripts.push_back(std::move(onPlay));
        list.push_back(std::move(doc));
    }

    // 5. New Best Hype & Confetti (Fair Play)
    {
        PmodDocument doc;
        doc.manifest.id = "paimon.new-best-hype";
        doc.manifest.name = "New Best Hype & Confetti";
        doc.manifest.version = "1.0.0";
        doc.manifest.author = "Paimbnails";
        doc.manifest.tagline = es ? "Banner NEW BEST, confeti, HUD arcoiris y animo de Paimon al superar tu record"
                                    : "NEW BEST banner, confetti, rainbow HUD & Paimon cheer on new best";
        doc.manifest.description = es ? "En cuanto superas tu mejor porcentaje normal, lanza un banner cinematografico, explosion de confeti, flash dorado, activa HUD arcoiris y hace que tu mascota Paimon te anime."
                                        : "When you beat your normal best percentage, triggers a cinematic banner, confetti burst, gold flash, rainbow HUD and a Paimon pet cheer.";
        doc.manifest.category = "visual";
        doc.manifest.tags = {"new-best", "confetti", "rainbow", "fair-play"};

        BlockNode onBest;
        onBest.id = "hat_new_best";
        onBest.kind = "event.new_best";

        BlockNode banner;
        banner.id = "blk_banner";
        banner.kind = "ui.banner";
        banner.inputs["title"] = ExprNode::makeLiteral("NEW BEST!!", ValueKind::Text);
        banner.inputs["subtitle"] = ExprNode::makeCall("sensor.level_name");
        banner.inputs["color"] = ExprNode::makeLiteral("#FFD84D", ValueKind::Color);
        banner.inputs["duration"] = ExprNode::makeLiteral("2.4", ValueKind::Number);

        BlockNode burst;
        burst.id = "blk_confetti";
        burst.kind = "visual.particles";
        burst.inputs["preset"] = ExprNode::makeLiteral("confetti", ValueKind::Choice);
        burst.inputs["count"] = ExprNode::makeLiteral("32", ValueKind::Number);
        burst.inputs["color"] = ExprNode::makeLiteral("#FFD84D", ValueKind::Color);

        BlockNode flash;
        flash.id = "blk_flash";
        flash.kind = "visual.flash";
        flash.inputs["color"] = ExprNode::makeLiteral("#FFE680", ValueKind::Color);
        flash.inputs["opacity"] = ExprNode::makeLiteral("0.32", ValueKind::Number);
        flash.inputs["duration"] = ExprNode::makeLiteral("0.35", ValueKind::Number);

        BlockNode rainbow;
        rainbow.id = "blk_rainbow";
        rainbow.kind = "visual.rainbow_hud";
        rainbow.inputs["enabled"] = ExprNode::makeLiteral("true", ValueKind::Choice);
        rainbow.inputs["speed"] = ExprNode::makeLiteral("2.2", ValueKind::Number);

        BlockNode sfx;
        sfx.id = "blk_hype_sfx";
        sfx.kind = "audio.play_sfx";
        sfx.inputs["sound"] = ExprNode::makeLiteral("gold01.ogg", ValueKind::Choice);
        sfx.inputs["volume"] = ExprNode::makeLiteral("0.9", ValueKind::Number);
        sfx.inputs["pitch"] = ExprNode::makeLiteral("1.1", ValueKind::Number);

        BlockNode petSay;
        petSay.id = "blk_pet_say";
        petSay.kind = "paimon.pet_say";
        petSay.inputs["text"] = ExprNode::makeLiteral(es ? "NEW BEST!! No te pongas nervioso!" : "NEW BEST!! Stay calm!", ValueKind::Text);

        onBest.body = {banner, burst, flash, rainbow, sfx, petSay};

        BlockNode onDieReset;
        onDieReset.id = "hat_reset_rainbow";
        onDieReset.kind = "event.player_died";
        BlockNode rainbowOff;
        rainbowOff.id = "blk_rainbow_off";
        rainbowOff.kind = "visual.rainbow_hud";
        rainbowOff.inputs["enabled"] = ExprNode::makeLiteral("false", ValueKind::Choice);
        rainbowOff.inputs["speed"] = ExprNode::makeLiteral("1.0", ValueKind::Number);
        onDieReset.body.push_back(rainbowOff);

        doc.scripts = {onBest, onDieReset};
        list.push_back(std::move(doc));
    }

    // 6. Live FPS & Mode Telemetry HUD (Fair Play)
    {
        PmodDocument doc;
        doc.manifest.id = "paimon.telemetry-hud";
        doc.manifest.name = "Telemetry HUD (FPS + Mode)";
        doc.manifest.version = "1.0.0";
        doc.manifest.author = "Paimbnails";
        doc.manifest.tagline = es ? "Barra visual de progreso + FPS y gamemode actualizados cada 0.25s"
                                    : "Visual progress bar + FPS & gamemode updated every 0.25s";
        doc.manifest.description = es ? "Muestra una barra HUD en vivo con tu porcentaje y un indicador de FPS + gamemode actual que reacciona con un pulso al cambiar de vehiculo."
                                        : "Shows a live percentage HUD bar plus an FPS + gamemode readout that pulses whenever your gamemode changes.";
        doc.manifest.category = "hud";
        doc.manifest.tags = {"hud", "fps", "gamemode", "bar", "fair-play"};

        BlockNode onTick;
        onTick.id = "hat_timer";
        onTick.kind = "event.interval";
        onTick.inputs["seconds"] = ExprNode::makeLiteral("0.25", ValueKind::Number);

        BlockNode ifPlay;
        ifPlay.id = "blk_if_play";
        ifPlay.kind = "control.if";
        ifPlay.inputs["condition"] = ExprNode::makeCall("logic.compare", {
            {"a", ExprNode::makeCall("sensor.screen")},
            {"op", ExprNode::makeLiteral("==", ValueKind::Choice)},
            {"b", ExprNode::makeLiteral("PlayLayer", ValueKind::Text)}
        });

        BlockNode hudTxt;
        hudTxt.id = "blk_fps_txt";
        hudTxt.kind = "ui.hud_text";
        hudTxt.inputs["id"] = ExprNode::makeLiteral("tele_fps", ValueKind::Text);
        hudTxt.inputs["text"] = ExprNode::makeCall("text.concat", {
            {"a", ExprNode::makeCall("text.concat", {
                {"a", ExprNode::makeLiteral("FPS: ", ValueKind::Text)},
                {"b", ExprNode::makeCall("math.unary", {{"fn", ExprNode::makeLiteral("round", ValueKind::Choice)}, {"x", ExprNode::makeCall("sensor.fps")}})}
            })},
            {"b", ExprNode::makeCall("text.concat", {
                {"a", ExprNode::makeLiteral(" | ", ValueKind::Text)},
                {"b", ExprNode::makeCall("text.case", {{"text", ExprNode::makeCall("sensor.gamemode")}, {"mode", ExprNode::makeLiteral("upper", ValueKind::Choice)}})}
            })}
        });
        hudTxt.inputs["anchor"] = ExprNode::makeLiteral("bottom-left", ValueKind::Choice);
        hudTxt.inputs["color"] = ExprNode::makeLiteral("#8CFFE0", ValueKind::Color);
        hudTxt.inputs["scale"] = ExprNode::makeLiteral("0.38", ValueKind::Number);

        BlockNode bar;
        bar.id = "blk_pct_bar";
        bar.kind = "ui.hud_bar";
        bar.inputs["id"] = ExprNode::makeLiteral("tele_bar", ValueKind::Text);
        bar.inputs["label"] = ExprNode::makeCall("sensor.level_name");
        bar.inputs["value"] = ExprNode::makeCall("sensor.percent");
        bar.inputs["max"] = ExprNode::makeLiteral("100", ValueKind::Number);
        bar.inputs["anchor"] = ExprNode::makeLiteral("bottom-right", ValueKind::Choice);
        bar.inputs["color"] = ExprNode::makeLiteral("#55F2FF", ValueKind::Color);

        ifPlay.body = {hudTxt, bar};
        onTick.body.push_back(ifPlay);

        BlockNode onMode;
        onMode.id = "hat_mode";
        onMode.kind = "event.mode_changed";
        BlockNode anim;
        anim.id = "blk_pulse_hud";
        anim.kind = "ui.hud_animate";
        anim.inputs["id"] = ExprNode::makeLiteral("tele_fps", ValueKind::Text);
        anim.inputs["anim"] = ExprNode::makeLiteral("pulse", ValueKind::Choice);
        onMode.body.push_back(anim);

        BlockNode onExit;
        onExit.id = "hat_exit";
        onExit.kind = "event.level_exit";
        BlockNode rm1;
        rm1.id = "blk_rm1";
        rm1.kind = "ui.hud_remove";
        rm1.inputs["id"] = ExprNode::makeLiteral("tele_fps", ValueKind::Text);
        BlockNode rm2;
        rm2.id = "blk_rm2";
        rm2.kind = "ui.hud_remove";
        rm2.inputs["id"] = ExprNode::makeLiteral("tele_bar", ValueKind::Text);
        onExit.body = {rm1, rm2};

        doc.scripts = {onTick, onMode, onExit};
        list.push_back(std::move(doc));
    }

    // 7. Menu Custom Studio Demo (Live Scene Assets + Group Animation + Interactive Button)
    {
        PmodDocument doc;
        doc.manifest.id = "paimon.menu-studio-demo";
        doc.manifest.name = "Menu Custom Studio Demo";
        doc.manifest.version = "1.0.0";
        doc.manifest.author = "Paimbnails";
        doc.manifest.tagline = es ? "Ejemplo visual con assets de GD, animacion por grupo y boton interactivo"
                                    : "Visual example with GD assets, group animation & interactive button";
        doc.manifest.description = es ? "Abre este mod en el Visualizador en Vivo (boton 'Escena' en PaiForge) para mover los assets individualmente o en grupo, activar/desactivar el modo boton o anadir tus propios PNGs."
                                        : "Open this mod in the Live Visualizer ('Scene' button in PaiForge) to move assets individually or by group, toggle button mode or add your own PNGs.";
        doc.manifest.category = "menu";
        doc.manifest.tags = {"scene", "assets", "studio", "button", "fair-play"};

        BlockNode onMenu;
        onMenu.id = "studio_scene_menulayer";
        onMenu.kind = "event.menu_opened";

        BlockNode star;
        star.id = "studio_spawn_1";
        star.kind = "asset.spawn";
        star.inputs["id"] = ExprNode::makeLiteral("estrella_flotante", ValueKind::Text);
        star.inputs["sprite"] = ExprNode::makeLiteral("GJ_starsIcon_001.png", ValueKind::Text);
        star.inputs["layer"] = ExprNode::makeLiteral("MenuLayer", ValueKind::Choice);
        star.inputs["x"] = ExprNode::makeLiteral("86.0", ValueKind::Number);
        star.inputs["y"] = ExprNode::makeLiteral("252.0", ValueKind::Number);
        star.inputs["scale"] = ExprNode::makeLiteral("1.15", ValueKind::Number);
        star.inputs["rotation"] = ExprNode::makeLiteral("0", ValueKind::Number);
        star.inputs["opacity"] = ExprNode::makeLiteral("1.00", ValueKind::Number);
        star.inputs["color"] = ExprNode::makeLiteral("#FFD84D", ValueKind::Color);
        star.inputs["z_order"] = ExprNode::makeLiteral("60", ValueKind::Number);
        star.inputs["group"] = ExprNode::makeLiteral("deco", ValueKind::Text);
        star.inputs["as_button"] = ExprNode::makeLiteral("false", ValueKind::Choice);

        BlockNode gem;
        gem.id = "studio_spawn_2";
        gem.kind = "asset.spawn";
        gem.inputs["id"] = ExprNode::makeLiteral("diamante_boton", ValueKind::Text);
        gem.inputs["sprite"] = ExprNode::makeLiteral("GJ_diamondsIcon_001.png", ValueKind::Text);
        gem.inputs["layer"] = ExprNode::makeLiteral("MenuLayer", ValueKind::Choice);
        gem.inputs["x"] = ExprNode::makeLiteral("124.0", ValueKind::Number);
        gem.inputs["y"] = ExprNode::makeLiteral("252.0", ValueKind::Number);
        gem.inputs["scale"] = ExprNode::makeLiteral("1.15", ValueKind::Number);
        gem.inputs["rotation"] = ExprNode::makeLiteral("0", ValueKind::Number);
        gem.inputs["opacity"] = ExprNode::makeLiteral("1.00", ValueKind::Number);
        gem.inputs["color"] = ExprNode::makeLiteral("#55F2FF", ValueKind::Color);
        gem.inputs["z_order"] = ExprNode::makeLiteral("61", ValueKind::Number);
        gem.inputs["group"] = ExprNode::makeLiteral("deco", ValueKind::Text);
        gem.inputs["as_button"] = ExprNode::makeLiteral("true", ValueKind::Choice);

        BlockNode anim;
        anim.id = "studio_anim_1";
        anim.kind = "asset.animate_loop";
        anim.inputs["target"] = ExprNode::makeLiteral("group:deco", ValueKind::Text);
        anim.inputs["anim"] = ExprNode::makeLiteral("float", ValueKind::Choice);
        anim.inputs["speed"] = ExprNode::makeLiteral("1.20", ValueKind::Number);

        onMenu.body = {star, gem, anim};

        BlockNode onGemClick;
        onGemClick.id = "studio_btn_diamante_boton";
        onGemClick.kind = "event.button_clicked";
        onGemClick.inputs["button_id"] = ExprNode::makeLiteral("diamante_boton", ValueKind::Text);

        BlockNode burst;
        burst.id = "blk_studio_confetti";
        burst.kind = "visual.particles";
        burst.inputs["preset"] = ExprNode::makeLiteral("confetti", ValueKind::Choice);
        burst.inputs["count"] = ExprNode::makeLiteral("24", ValueKind::Number);
        burst.inputs["color"] = ExprNode::makeLiteral("#55F2FF", ValueKind::Color);

        BlockNode note;
        note.id = "blk_studio_note";
        note.kind = "ui.notify";
        note.inputs["text"] = ExprNode::makeLiteral(es ? "Asset interactivo activado desde el Visualizador!" : "Interactive asset triggered from the Visualizer!", ValueKind::Text);
        note.inputs["style"] = ExprNode::makeLiteral("success", ValueKind::Choice);

        onGemClick.body = {burst, note};

        doc.scripts = {onMenu, onGemClick};
        list.push_back(std::move(doc));
    }

    return list;
}

} // namespace paimon::mods
