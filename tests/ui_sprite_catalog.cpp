// tests del catalogo ui (alcance del tinte: solo ui, nunca gameplay).
// comprueba uispritecatalog con el .cpp real (geode-free: solo stl):
//   g++ -std=c++17 -o2 -o /tmp/uicat tests/ui_sprite_catalog.cpp && /tmp/uicat
// cada prueba es una funcion bool. main() las ejecuta todas y devuelve 0 si
// pasan o 1 si alguna falla.

#include <iostream>
#include <string>

#include "../src/features/texture-studio/engine/UiSpriteCatalog.cpp"

using namespace paimon::texture_studio;

namespace {

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::cout << "FAIL " << __func__ << ":" << __LINE__ << ": " #cond "\n"; \
        return false; \
    } \
} while (0)

bool test_sheets() {
    CHECK(UiSpriteCatalog::isUiSheet("GJ_GameSheet03"));
    CHECK(UiSpriteCatalog::isUiSheet("GJ_GameSheet04"));
    CHECK(!UiSpriteCatalog::isUiSheet("GJ_GameSheet"));
    CHECK(!UiSpriteCatalog::isUiSheet("GJ_GameSheet02"));
    CHECK(!UiSpriteCatalog::isUiSheet("GJ_GameSheetIcons"));
    CHECK(!UiSpriteCatalog::isUiSheet("FireSheet_01"));
    CHECK(!UiSpriteCatalog::isUiSheet("PixelSheet_01"));
    CHECK(!UiSpriteCatalog::isUiSheet(""));
    CHECK(!UiSpriteCatalog::isUiSheet("SomeModSheet"));

    CHECK(UiSpriteCatalog::isGameplaySheet("GJ_GameSheet"));
    CHECK(UiSpriteCatalog::isGameplaySheet("GJ_GameSheet02"));
    CHECK(UiSpriteCatalog::isGameplaySheet("GJ_GameSheetIcons"));
    CHECK(UiSpriteCatalog::isGameplaySheet("GJ_GameSheetGlow"));
    CHECK(UiSpriteCatalog::isGameplaySheet("FireSheet_01"));
    CHECK(UiSpriteCatalog::isGameplaySheet("PixelSheet_01"));
    CHECK(!UiSpriteCatalog::isGameplaySheet("GJ_GameSheet03"));
    CHECK(!UiSpriteCatalog::isGameplaySheet("GJ_GameSheet04"));
    CHECK(!UiSpriteCatalog::isGameplaySheet(""));
    CHECK(!UiSpriteCatalog::isGameplaySheet("SomeModSheet"));
    return true;
}

bool test_classify_gameplay_sheet_wins() {
    // en hoja de gameplay todo es gameplay aunque el nombre parezca boton.
    CHECK(UiSpriteCatalog::classify("player_01_001.png", "GJ_GameSheetIcons")
        == SpriteKind::Gameplay);
    CHECK(UiSpriteCatalog::classify("GJ_button_01_001.png", "GJ_GameSheet")
        == SpriteKind::Gameplay);
    CHECK(UiSpriteCatalog::classify("portalshine_001.png", "FireSheet_01")
        == SpriteKind::Gameplay);
    return true;
}

bool test_classify_curated_buttons() {
    // los curados son glifos (flechas, checks, tabs, select): iconos de boton,
    // conservan su color original y nunca se pintan.
    CHECK(UiSpriteCatalog::classify("GJ_arrow_01_001.png", "GJ_GameSheet03")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("backarrowplain_01_001.png", "GJ_GameSheet03")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("GJ_checkon_001.png", "GJ_GameSheet03")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("GJ_tabon_001.png", "GJ_GameSheet03")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("GJ_chrsel_001.png", "GJ_GameSheet03")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("GJ_select_001.png", "GJ_GameSheet03")
        == SpriteKind::Other);
    return true;
}

bool test_classify_button_tokens() {
    // botones sueltos (pngs standalone, sin hoja): el token "button" manda,
    // salvo las skins semanticas (01/02/05/06): su color ES el significado.
    CHECK(UiSpriteCatalog::classify("GJ_button_01-uhd.png", "")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("GJ_button_04-uhd.png", "")
        == SpriteKind::Button);
    // un frame *Btn lleva el icono horneado en la base: no se pinta.
    CHECK(UiSpriteCatalog::classify("someBtnThing.png", "")
        == SpriteKind::Other);
    return true;
}

bool test_classify_gameplay_effects_and_meaningful_color() {
    CHECK(UiSpriteCatalog::classify("portalshine_001.png", "GJ_GameSheet03")
        == SpriteKind::Gameplay);
    CHECK(UiSpriteCatalog::classify("explosionicon_001.png", "")
        == SpriteKind::Gameplay);
    // color con significado (dificultad, badges): nunca se tinta.
    CHECK(UiSpriteCatalog::classify("difficulty_01_001.png", "GJ_GameSheet03")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("modbadge_001.png", "")
        == SpriteKind::Other);
    return true;
}

bool test_classify_menu_ui_and_fallback() {
    CHECK(UiSpriteCatalog::classify("topbar_001.png", "GJ_GameSheet03")
        == SpriteKind::MenuUi);
    CHECK(UiSpriteCatalog::classify("levelcomplete_001.png", "")
        == SpriteKind::MenuUi);
    // iconos de gameplay fuera de hoja: other (no se pintan).
    CHECK(UiSpriteCatalog::classify("player_01_001.png", "")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("ship_01_001.png", "")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("gameBG_01_001-uhd.png", "")
        == SpriteKind::Other);
    return true;
}

// ground truth del .bro + revision pixel a pixel de las hojas oficiales:
// arte con identidad propia (moneda, recompensas, dificultades, cofres,
// marcas) no se tinta aunque viva en hojas de ui o lo consuma una capa ui.
bool test_classify_content_art_stays_vanilla() {
    auto ui = SpriteKind::MenuUi;
    auto other = SpriteKind::Other;
    // dificultades y demonios.
    CHECK(UiSpriteCatalog::classify("GJ_demonIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("difficulty_01_btn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("diffIcon_01_btn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("difficulty_auto_btn_001.png", "GJ_GameSheet03") == other);
    // moneda y recompensas.
    CHECK(UiSpriteCatalog::classify("currencyOrbIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("currencyDiamondIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("secretCoinUI_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("usercoin_small01_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_coinsIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_diamondsIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_starsIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_sStarsIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_moonsIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_pointsIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_bigStar_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_bigKey_001.png", "GJ_GameSheet03") == other);
    // shards (arte coloreado por tipo; las etiquetas de texto si se tintan).
    CHECK(UiSpriteCatalog::classify("fireShardBig_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("bonusShardSmall_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("shard_glow_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("tier1Icon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("fireShardLabel_001.png", "GJ_GameSheet03") == ui);
    // cofres, cuerdas, coronas, paths: decoracion y recompensas.
    CHECK(UiSpriteCatalog::classify("chest_01_01_001.png", "GJ_ShopSheet") == other);
    CHECK(UiSpriteCatalog::classify("chest_01_03_glow_001.png", "GJ_ShopSheet") == other);
    CHECK(UiSpriteCatalog::classify("chest_glow_bg_001.png", "GJ_ShopSheet") == other);
    CHECK(UiSpriteCatalog::classify("chestPlatform_01_001.png", "TreasureRoomSheet") == other);
    CHECK(UiSpriteCatalog::classify("chestSpecial_01_price_001.png", "TreasureRoomSheet") == other);
    CHECK(UiSpriteCatalog::classify("shopRope2_001.png", "GJ_ShopSheet") == other);
    CHECK(UiSpriteCatalog::classify("chestIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_dailyCrown_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("pathIcon_01_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("storeItemIcon_001.png", "GJ_GameSheet03") == other);
    // marcas sociales, badges de celda, stats con color de estado.
    CHECK(UiSpriteCatalog::classify("gj_discordIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_ytIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_featuredIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_likesIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_completesIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("newMusicIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_hammerIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_smallModeIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("collaborationIcon_001.png", "GJ_GameSheet03") == other);
    // retratos de dialogo y marcas sueltas: contenido, no chrome.
    CHECK(UiSpriteCatalog::classify("dialogIcon_001.png", "") == other);
    CHECK(UiSpriteCatalog::classify("gk-icon.png", "") == other);
    // decoracion coloreada con token de mueble: la escalera de bloques no
    // es cromo neutro (verificado pixel a pixel).
    CHECK(UiSpriteCatalog::classify("GJ_sideArt_001.png", "GJ_GameSheet03") == other);
    // guardianes de la boveda (caras de personaje con ojos que el tinte
    // recolorearia); los candados neutros secretlock01/02/03 siguen en ui.
    CHECK(UiSpriteCatalog::classify("GJ_secretLock_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_secretLock2_001.png", "SecretSheet") == other);
    CHECK(UiSpriteCatalog::classify("GJ_secretLock3_001.png", "SecretSheet") == other);
    CHECK(UiSpriteCatalog::classify("GJ_secretLock4_001.png", "SecretSheet") == other);
    CHECK(UiSpriteCatalog::classify("GJ_secretLock4_eyes_001.png", "SecretSheet") == other);
    // lienzo runtime (.bro: ccscale9sprite::create) y brillo de moneda.
    CHECK(UiSpriteCatalog::classify("GJ_square07.png", "") == other);
    CHECK(UiSpriteCatalog::classify("shineBurst_001.png", "") == other);
    // glow de objetos (.bro: gameobject::addglow): gameplay, que tampoco
    // se tinta en ningun alcance. el token va antes que "lock" porque
    // "block" lo contiene.
    CHECK(UiSpriteCatalog::classify("blockOutline_15new.png", "")
        == SpriteKind::Gameplay);
    return true;
}

// botones con arte pegado en el marco: el cromo se tintaria pero tambien
// el contenido, asi que quedan vainilla (hay override por sprite).
// barrido adversarial + triaje visual marco por marco sobre las hojas
// oficiales (contacto3/contacto4): caras de dificultad, estrellas de rate,
// cubo de jugador, gemas, trofeos, cofres, coronas, logos y nodos de nivel.
bool test_classify_content_baked_buttons_stay_vanilla() {
    auto other = SpriteKind::Other;
    auto btn = SpriteKind::Button;
    CHECK(UiSpriteCatalog::classify("GJ_shardsBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_videoRewardBtn_001.png", "GJ_ShopSheet") == other);

    // botones con el icono horneado en el frame (garage, daily, ach, etc.):
    // pintar el marco recoloreaba el glifo, asi que el frame entero queda
    // vainilla. solo las skins GJ_button_* sin glifo se pintan como Button.
    CHECK(UiSpriteCatalog::classify("GJ_rateDiffBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_starBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_garageBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_checkpointBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_practiceBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_levelLeaderboardBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_achBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_adChestBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_dailyBtn_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("GJ_weeklyBtn_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("GJ_eventBtn_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("GJ_featuredBtn_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("GJ_mapPacksBtn_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("GJ_pathsBtn_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("GJ_highscoreBtn_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("worldLevelBtn_001.png", "WorldSheet") == other);
    CHECK(UiSpriteCatalog::classify("GJ_creatorBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_playBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_optionsBtn_001.png", "GJ_GameSheet03") == other);

    // logos de marcas pegados (permanecen vainilla)
    CHECK(UiSpriteCatalog::classify("GJ_ngBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_gpBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_gpgBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_ncsLibraryBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_everyplayBtn_001.png", "GJ_GameSheet03") == other);

    // pestanas de garage y botones estandar con glifo: el icono es el frame.
    CHECK(UiSpriteCatalog::classify("GJ_unlockBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_iconBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_iconBtn_off_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_shipBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_shipBtn_off_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_ballBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_birdBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_dartBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_robotBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_spiderBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_swingBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_swingBtn_off_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_jetpackBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_streakBtn_on_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_streakBtn_off_001.png", "GJ_GameSheet03") == other);
    // longbtn es una base larga sin glifo (lleva la etiqueta encima): se pinta.
    // el token ngbtn no debe confundirlo con el logo newgrounds (gj_ngbtn).
    CHECK(UiSpriteCatalog::classify("GJ_longBtn01_001.png", "GJ_GameSheet03") == btn);
    CHECK(UiSpriteCatalog::classify("GJ_changeSongBtn_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_deleteSongBtn_001.png", "GJ_GameSheet03") == other);
    return true;
}

// mobiliario de menus verificado visualmente: controles, contenedores,
// cerraduras, seleccion y chrome standalone del .bro.
bool test_classify_menu_furniture() {
    auto ui = SpriteKind::MenuUi;
    CHECK(UiSpriteCatalog::classify("folderIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_deleteIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_deleteAllIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_filterIcon_001.png", "GJ_GameSheet03") == ui);
    // el glifo info lleva el azul como senal: icono de boton, sin pintar.
    CHECK(UiSpriteCatalog::classify("GJ_infoIcon_001.png", "GJ_GameSheet03") == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("GJ_sortIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_sLikeIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_sRecentIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_sTrendingIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_sDownloadIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_sModIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_musicIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_noteIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_timeIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_extendedIcon_001.png", "GJ_GameSheet03") == ui);
    CHECK(UiSpriteCatalog::classify("secretLock01_001.png", "SecretSheet") == ui);
    CHECK(UiSpriteCatalog::classify("secretLock02_001.png", "SecretSheet") == ui);
    CHECK(UiSpriteCatalog::classify("secretLock03_001.png", "SecretSheet") == ui);
    CHECK(UiSpriteCatalog::classify("gauntletLock_001.png", "GauntletSheet") == ui);
    CHECK(UiSpriteCatalog::classify("towerDoor_locked_001.png", "TowerSheet") == ui);
    CHECK(UiSpriteCatalog::classify("towerDoor_unlocked_001.png", "TowerSheet") == ui);
    // puertas interactivas (token "door"): la variante abierta no trae
    // "lock" en el nombre pero es la misma puerta.
    CHECK(UiSpriteCatalog::classify("towerDoor_open_001.png", "TowerSheet") == ui);
    CHECK(UiSpriteCatalog::classify("theTowerDoor_001.png", "GJ_GameSheet04") == ui);
    CHECK(UiSpriteCatalog::classify("secretDoor_closed_001.png", "SecretSheet") == ui);
    CHECK(UiSpriteCatalog::classify("secretDoor_open_001.png", "SecretSheet") == ui);
    CHECK(UiSpriteCatalog::classify("difficultySelected_001.png", "GJ_GameSheet03") == ui);
    // chrome standalone (.bro: slider::create, loading ui, page dots).
    // los rellenos (sliderBar/progressBar) llevan color propio por metrica:
    // el shader los dejaria sin su color, asi que quedan vainilla.
    CHECK(UiSpriteCatalog::classify("sliderBar.png", "") == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("slidergroove.png", "") == ui);
    CHECK(UiSpriteCatalog::classify("sliderthumb.png", "") == ui);
    CHECK(UiSpriteCatalog::classify("sliderthumbsel.png", "") == ui);
    CHECK(UiSpriteCatalog::classify("loadingCircle.png", "") == ui);
    CHECK(UiSpriteCatalog::classify("smallDot.png", "") == ui);
    CHECK(UiSpriteCatalog::classify("GJ_progressBar_001.png", "") == SpriteKind::Other);
    // lienzo de recolor en runtime (.bro: customsongwidget::addextravisuals
    // le aplica setcolor amarillo): pre-tintarlo seria doble tinte.
    CHECK(UiSpriteCatalog::classify("GJ_square07.png", "")
        == SpriteKind::Other);
    // rellenos solidos genericos sin evidencia de uso exclusivo en menus.
    CHECK(UiSpriteCatalog::classify("GJ_square01.png", "")
        == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("GJ_squareB_01.png", "")
        == SpriteKind::Other);
    return true;
}

bool test_should_tint_scopes() {
    using K = SpriteKind;
    using S = TintScope;
    CHECK(UiSpriteCatalog::shouldTint(K::Button, S::ButtonsOnly));
    CHECK(!UiSpriteCatalog::shouldTint(K::MenuUi, S::ButtonsOnly));
    CHECK(!UiSpriteCatalog::shouldTint(K::Gameplay, S::ButtonsOnly));
    CHECK(!UiSpriteCatalog::shouldTint(K::Other, S::ButtonsOnly));

    CHECK(UiSpriteCatalog::shouldTint(K::Button, S::ButtonsAndMenuUi));
    CHECK(UiSpriteCatalog::shouldTint(K::MenuUi, S::ButtonsAndMenuUi));
    CHECK(!UiSpriteCatalog::shouldTint(K::Gameplay, S::ButtonsAndMenuUi));
    CHECK(!UiSpriteCatalog::shouldTint(K::Other, S::ButtonsAndMenuUi));
    return true;
}

bool test_should_tint_legacy_everything_is_ui_only() {
    // everything es legacy: ya no pinta el juego entero. como maximo pinta
    // lo mismo que buttonsandmenuui.
    using K = SpriteKind;
    using S = TintScope;
    CHECK(UiSpriteCatalog::shouldTint(K::Button, S::Everything));
    CHECK(UiSpriteCatalog::shouldTint(K::MenuUi, S::Everything));
    CHECK(!UiSpriteCatalog::shouldTint(K::Gameplay, S::Everything));
    CHECK(!UiSpriteCatalog::shouldTint(K::Other, S::Everything));
    return true;
}

bool test_ui_sheet_unknown_frames_stay_vanilla() {
    // fail-closed: en una hoja UI, lo no listado no se pinta. el fallback
    // generico a MenuUi arrastraba arte con significado no catalogado.
    auto ui = SpriteKind::MenuUi;
    CHECK(UiSpriteCatalog::classify("someChromeThing_001.png", "GJ_GameSheet03") == SpriteKind::Other);
    CHECK(UiSpriteCatalog::classify("shopThing_001.png", "GJ_ShopSheet") == SpriteKind::Other);
    CHECK(!UiSpriteCatalog::shouldTint(SpriteKind::Other, TintScope::ButtonsAndMenuUi));
    CHECK(UiSpriteCatalog::classify("someChromeThing_001.png", "") == SpriteKind::Other);
    // el arte con significado dentro de la hoja UI sigue vainilla.
    auto other = SpriteKind::Other;
    CHECK(UiSpriteCatalog::classify("currencyOrbIcon_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("chest_01_01_001.png", "GJ_ShopSheet") == other);
    CHECK(UiSpriteCatalog::classify("fireShardBig_001.png", "GJ_GameSheet03") == other);
    // pero una etiqueta de texto con token de menu si se pinta.
    CHECK(UiSpriteCatalog::classify("fireShardLabel_001.png", "GJ_GameSheet03") == ui);
    return true;
}

bool test_classify_semantic_identity_stays_vanilla() {
    // identidad por color: skins semanticas, corazon de favorito, dorados
    // de marco, rellenos y marcas nunca se remapean.
    auto other = SpriteKind::Other;
    CHECK(UiSpriteCatalog::classify("GJ_button_02_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_button_05-uhd.png", "") == other);
    CHECK(UiSpriteCatalog::classify("GJ_button_06-uhd.png", "") == other);
    CHECK(UiSpriteCatalog::classify("gj_heartOn_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("gj_heartOff_001.png", "GJ_GameSheet04") == SpriteKind::MenuUi);
    CHECK(UiSpriteCatalog::classify("GJ_commentTop_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("GJ_table_top_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("dailyLevelCorner_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("gj_eventCrown_001.png", "GJ_GameSheet04") == other);
    CHECK(UiSpriteCatalog::classify("GJ_collectible_goldKey_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("exMark_001.png", "GJ_GameSheet03") == other);
    CHECK(UiSpriteCatalog::classify("sliderBar2.png", "") == other);
    return true;
}

bool test_standalone_button_gate() {
    // la puerta del exportador para pngs sueltos: el boton de menu pasa con
    // el alcance por defecto (buttonsonly), el arte de gameplay no.
    auto btn = UiSpriteCatalog::classify("GJ_button_04-uhd.png", "");
    CHECK(btn == SpriteKind::Button);
    // la skin semantica verde queda fuera de todo alcance.
    auto semantic = UiSpriteCatalog::classify("GJ_button_01-uhd.png", "");
    CHECK(semantic == SpriteKind::Other);
    CHECK(!UiSpriteCatalog::shouldTint(semantic, TintScope::ButtonsOnly));
    CHECK(!UiSpriteCatalog::shouldTint(semantic, TintScope::ButtonsAndMenuUi));
    CHECK(UiSpriteCatalog::shouldTint(btn, TintScope::ButtonsOnly));

    auto bg = UiSpriteCatalog::classify("gameBG_01_001-uhd.png", "");
    CHECK(!UiSpriteCatalog::shouldTint(bg, TintScope::ButtonsOnly));
    CHECK(!UiSpriteCatalog::shouldTint(bg, TintScope::ButtonsAndMenuUi));
    CHECK(!UiSpriteCatalog::shouldTint(bg, TintScope::Everything));
    return true;
}

}  // namespace

int main() {
    int ok = 0, total = 0;
#define RUN(fn) do { \
    ++total; \
    if (fn()) { ++ok; std::cout << "OK   " #fn "\n"; } \
    else { std::cout << "FAIL " #fn "\n"; } \
} while (0)

    RUN(test_sheets);
    RUN(test_classify_gameplay_sheet_wins);
    RUN(test_classify_curated_buttons);
    RUN(test_classify_button_tokens);
    RUN(test_classify_gameplay_effects_and_meaningful_color);
    RUN(test_classify_menu_ui_and_fallback);
    RUN(test_classify_content_art_stays_vanilla);
    RUN(test_classify_content_baked_buttons_stay_vanilla);
    RUN(test_classify_menu_furniture);
    RUN(test_should_tint_scopes);
    RUN(test_should_tint_legacy_everything_is_ui_only);
    RUN(test_ui_sheet_unknown_frames_stay_vanilla);
    RUN(test_classify_semantic_identity_stays_vanilla);
    RUN(test_standalone_button_gate);

    std::cout << ok << "/" << total << " OK\n";
    return ok == total ? 0 : 1;
}
