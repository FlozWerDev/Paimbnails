#include "../features/custom-hover/CustomHover.hpp"
#include "FeatureConfigPopup.hpp"
#include "SmoothUIConfigPopup.hpp"
#include "PaimonUI.hpp"

#include "../features/settings-panel/services/SettingsPanelManager.hpp"
#include "../features/settings-panel/ui/SettingsControls.hpp"
#include "../features/transitions/services/TransitionManager.hpp"
#include "../features/transitions/ui/TransitionConfigPopup.hpp"
#include "../features/cursor/ui/CursorConfigPopup.hpp"
#include "../features/pet/ui/PetConfigPopup.hpp"
#include "../features/progressbar/ui/ProgressBarConfigPopup.hpp"
#include "../features/custom-slider/ui/CustomSliderPopup.hpp"
#include "../features/discord-presence/ui/DiscordConfigPopup.hpp"
#include "../features/discord-presence/services/DiscordPresenceManager.hpp"
#include "../features/dynamic-songs/ui/DynamicSongPopup.hpp"
#include "../features/profile-music/ui/ProfileMusicPopup.hpp"
#include "../features/scorecell/ScoreCellRefresh.hpp"
#include "../features/scorecell/ui/LeaderboardLayoutPopup.hpp"
#include "../layers/PaiConfigLayer.hpp"
#include "../platform/PaimSettings.hpp"
#include "../utils/Localization.hpp"
#include "../utils/PaimonNotification.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/GeodeUI.hpp>

#include <functional>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

using namespace cocos2d;
using namespace geode::prelude;
using namespace paimon::settings_ui;

namespace {

using paimon::loc::tx;

template<typename T>
T gset(const char* key) { return paimon::platform::gset<T>(key); }

template<typename T>
void sset(const char* key, T val) { paimon::platform::sset<T>(key, val); }

template<typename T>
T gsaved(const char* key, T def) { return paimon::platform::gsaved<T>(key, def); }

template<typename T>
void ssaved(const char* key, T val) { paimon::platform::ssaved<T>(key, val); }

void openNativeSettings() {
    geode::openSettingsPopup(Mod::get(), false);
}

struct FeatureGroup {
    char const* titleEs;
    char const* titleEn;
    char const* subtitleEs;
    char const* subtitleEn;
    std::function<void(CCNode* container, float width)> build;
};

void buildGeneralGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Idioma & Logs", "Language & Logs"), w));

    c->addChild(createDropdownRow("Language",
        gset<std::string>("language"),
        {"english", "spanish"},
        [](std::string const& v) { sset<std::string>("language", v); },
        w));

    c->addChild(createToggleRow("Auto Update",
        gset<bool>("auto-update"),
        [](bool v) { sset<bool>("auto-update", v); },
        w));

    c->addChild(createToggleRow("Debug Logs",
        gset<bool>("enable-debug-logs"),
        [](bool v) { sset<bool>("enable-debug-logs", v); },
        w));

    c->addChild(createSectionHeader(tx("Busqueda Rapida", "Quick Search"), w));

    c->addChild(createToggleRow("Realtime Search Preview",
        gset<bool>("realtime-search-preview"),
        [](bool v) { sset<bool>("realtime-search-preview", v); },
        w));

    c->addChild(createLinkRow(tx("Configurar Quick Search Key (Geode)", "Configure Quick Search Key (Geode)"),
        []() { openNativeSettings(); },
        w));

    c->addChild(createSectionHeader(tx("Atajos", "Keybinds"), w));

    c->addChild(createLinkRow("Settings Panel Keybind",
        []() { openNativeSettings(); },
        w));

    c->addChild(createLinkRow("Layout Editor Keybind",
        []() { openNativeSettings(); },
        w));
}

void buildThumbnailLayoutGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Tamaño y Fondo de Celda", "Cell Size & Background"), w));

    c->addChild(createSliderRow("Thumbnail Size",
        static_cast<float>(gset<double>("level-thumb-width")),
        0.2f, 0.95f,
        [](float v) { sset<double>("level-thumb-width", static_cast<double>(v)); },
        w));

    c->addChild(createDropdownRow("Background Style",
        gsaved<std::string>("levelcell-background-type", "thumbnail"),
        {"gradient", "legacy-gradient", "thumbnail"},
        [](std::string const& v) { ssaved<std::string>("levelcell-background-type", v); },
        w));

    c->addChild(createSliderRow("Background Blur",
        static_cast<float>(gsaved<double>("levelcell-background-blur", 3.0)),
        0.0f, 10.0f,
        [](float v) { ssaved<double>("levelcell-background-blur", static_cast<double>(v)); },
        w));

    c->addChild(createSliderRow("Background Darkness",
        static_cast<float>(gsaved<double>("levelcell-background-darkness", 0.2)),
        0.0f, 1.0f,
        [](float v) { ssaved<double>("levelcell-background-darkness", static_cast<double>(v)); },
        w));

    c->addChild(createSectionHeader(tx("Estructura", "Layout"), w));

    c->addChild(createToggleRow("Show Separator",
        gsaved<bool>("levelcell-show-separator", true),
        [](bool v) { ssaved<bool>("levelcell-show-separator", v); },
        w));

    c->addChild(createToggleRow("Show View Button",
        gsaved<bool>("levelcell-show-view-button", true),
        [](bool v) { ssaved<bool>("levelcell-show-view-button", v); },
        w));

    c->addChild(createToggleRow("Compact Mode",
        gset<bool>("compact-list-mode"),
        [](bool v) { sset<bool>("compact-list-mode", v); },
        w));

    c->addChild(createToggleRow("Show Compact Toggle",
        gsaved<bool>("compact-list-show-toggle", true),
        [](bool v) { ssaved<bool>("compact-list-show-toggle", v); },
        w));
}

void buildThumbnailGalleryGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Galeria en Celda", "Cell Gallery"), w));

    c->addChild(createToggleRow("Auto-Cycle Gallery",
        gsaved<bool>("levelcell-gallery-autocycle", true),
        [](bool v) { ssaved<bool>("levelcell-gallery-autocycle", v); },
        w));

    c->addChild(createDropdownRow("Transition Type",
        gsaved<std::string>("levelcell-gallery-transition", "crossfade"),
        {"crossfade", "slide-left", "slide-right", "slide-up", "slide-down",
         "zoom-in", "zoom-out", "flip-horizontal", "flip-vertical",
         "rotate-cw", "rotate-ccw", "cube", "dissolve", "swipe", "bounce", "random"},
        [](std::string const& v) { ssaved<std::string>("levelcell-gallery-transition", v); },
        w));

    c->addChild(createSliderRow("Transition Duration",
        static_cast<float>(gsaved<double>("levelcell-gallery-transition-duration", 0.6)),
        0.2f, 2.0f,
        [](float v) { ssaved<double>("levelcell-gallery-transition-duration", static_cast<double>(v)); },
        w));
}

void buildThumbnailHoverGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Animacion al Pasar el Mouse", "Hover Animation"), w));

    c->addChild(createToggleRow("Hover Effects",
        gset<bool>("levelcell-hover-effects"),
        [](bool v) { sset<bool>("levelcell-hover-effects", v); },
        w));

    c->addChild(createDropdownRow("Animation Type",
        gsaved<std::string>("levelcell-anim-type", "zoom-slide"),
        {"none", "zoom-slide", "zoom", "slide", "bounce", "rotate",
         "rotate-content", "shake", "pulse", "swing"},
        [](std::string const& v) { ssaved<std::string>("levelcell-anim-type", v); },
        w));

    c->addChild(createSliderRow("Animation Speed",
        static_cast<float>(gsaved<double>("levelcell-anim-speed", 1.0)),
        0.1f, 5.0f,
        [](float v) { ssaved<double>("levelcell-anim-speed", static_cast<double>(v)); },
        w));

    c->addChild(createSectionHeader(tx("Efecto de Color", "Color Effect"), w));

    c->addChild(createDropdownRow("Color Effect",
        gsaved<std::string>("levelcell-anim-effect", "none"),
        {"none", "brightness", "darken", "sepia", "red", "blue", "gold",
         "fade", "grayscale", "blur", "invert", "glitch", "sharpen",
         "edge-detection", "vignette", "pixelate", "posterize", "chromatic",
         "scanlines", "solarize", "rainbow"},
        [](std::string const& v) { ssaved<std::string>("levelcell-anim-effect", v); },
        w));

    c->addChild(createToggleRow("Effect on Background",
        gsaved<bool>("levelcell-effect-on-gradient", false),
        [](bool v) { ssaved<bool>("levelcell-effect-on-gradient", v); },
        w));
}

void buildCaptureGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Captura de Miniatura", "Thumbnail Capture"), w));

    c->addChild(createToggleRow("Enable Capture Button",
        gset<bool>("enable-thumbnail-taking"),
        [](bool v) { sset<bool>("enable-thumbnail-taking", v); },
        w));

    c->addChild(createLinkRow(tx("Configurar Capture Keybind (Geode)", "Configure Capture Keybind (Geode)"),
        []() { openNativeSettings(); },
        w));
}

void buildLevelInfoGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Fondo del Nivel", "Level Background"), w));

    c->addChild(createDropdownRow("Background Style",
        gset<std::string>("levelinfo-background-style"),
        {"normal", "pixel", "blur", "paimonblur", "grayscale", "sepia",
         "vignette", "scanlines", "bloom", "chromatic", "radial-blur",
         "glitch", "posterize", "rain", "matrix", "neon-pulse",
         "wave-distortion", "crt", "shockwave", "vortex", "magnetic", "spotlight",
         "ripple", "plasma-cursor", "freeze", "pixelate-cursor",
         "kaleidoscope", "sonar", "electric-arc", "prism-split",
         "gravity-well", "shatter", "heat-haze", "liquify",
         "ink-spread", "hologram", "time-warp", "underwater", "neon-trail",
         "chromatic-ripple", "black-hole", "aurora-cursor", "starwarp",
         "liquid-glass", "fisheye", "swirl-galaxy", "embers-trail",
         "crystal-glass", "bokeh", "caustics", "glitch-scan",
         "synthwave", "neon-city", "ocean", "galaxy"},
        [](std::string const& v) { sset<std::string>("levelinfo-background-style", v); },
        w));

    c->addChild(createIntSliderRow("Effect Intensity",
        gsaved<int>("levelinfo-effect-intensity", 4),
        1, 10,
        [](int v) { ssaved<int>("levelinfo-effect-intensity", v); },
        w));

    c->addChild(createIntSliderRow("Background Darkness",
        gsaved<int>("levelinfo-bg-darkness", 27),
        0, 50,
        [](int v) { ssaved<int>("levelinfo-bg-darkness", v); },
        w));
}

void buildDynamicSongGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Cancion Dinamica", "Dynamic Song"), w));

    c->addChild(createToggleRow("Play Level Song on Info",
        gset<bool>("dynamic-song"),
        [](bool v) { sset<bool>("dynamic-song", v); },
        w));

    c->addChild(createHintRow(
        tx("Reproduce la cancion del nivel en una posicion aleatoria al ver su info.",
           "Plays the level song at a random position when viewing its info."),
        w));

    c->addChild(createLinkRow(tx("Ajustes de Cancion Dinamica", "Dynamic Song Settings"),
        []() { if (auto* p = paimon::dynsong::DynamicSongPopup::create()) p->show(); },
        w));
}

void buildProfileMusicGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Musica de Perfil", "Profile Music"), w));

    c->addChild(createToggleRow("Enable Profile Music",
        gset<bool>("profile-music-enabled"),
        [](bool v) { sset<bool>("profile-music-enabled", v); },
        w));

    c->addChild(createToggleRow("Crossfade",
        gsaved<bool>("profile-music-crossfade", true),
        [](bool v) { ssaved<bool>("profile-music-crossfade", v); },
        w));

    c->addChild(createSliderRow("Fade Duration",
        static_cast<float>(gsaved<double>("profile-music-fade-duration", 0.3)),
        0.1f, 3.0f,
        [](float v) { ssaved<double>("profile-music-fade-duration", static_cast<double>(v)); },
        w));

    c->addChild(createButtonRow(tx("Editar mi Fragmento", "Edit My Snippet"),
        tx("Abrir", "Open"),
        []() {
            auto* acc = GJAccountManager::sharedState();
            int accountID = acc ? acc->m_accountID : 0;
            if (accountID > 0) {
                if (auto* popup = ProfileMusicPopup::create(accountID)) popup->show();
            } else {
                PaimonNotify::show(tx("Necesitas iniciar sesion.", "You need to log in."), NotificationIcon::Warning);
            }
        },
        w));
}

void buildMenuMusicPlayerGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Reproductor de Musica", "Music Player"), w));

    c->addChild(createToggleRow("Enable Menu Music Player",
        gset<bool>("menuMusicEnable"),
        [](bool v) { sset<bool>("menuMusicEnable", v); },
        w));

    c->addChild(createToggleRow("Autoplay on Startup",
        gsaved<bool>("menuMusicAutoplayOnBoot", false),
        [](bool v) { ssaved<bool>("menuMusicAutoplayOnBoot", v); },
        w));

    c->addChild(createToggleRow("Auto-scroll to Current Song",
        gsaved<bool>("menuLoopAutoScrollCurrent", true),
        [](bool v) { ssaved<bool>("menuLoopAutoScrollCurrent", v); },
        w));

    c->addChild(createToggleRow("Show Playback Progress",
        gset<bool>("menuLoopShowPlaybackProgress"),
        [](bool v) { sset<bool>("menuLoopShowPlaybackProgress", v); },
        w));

    c->addChild(createToggleRow("Menu Music Hotkeys",
        gset<bool>("menuLoopEnableKeyboardShortcuts"),
        [](bool v) { sset<bool>("menuLoopEnableKeyboardShortcuts", v); },
        w));

    c->addChild(createIntSliderRow("Seek Step (ms)",
        static_cast<int>(gset<int64_t>("menuLoopSeekAmountMs")),
        100, 30000,
        [](int v) { sset<int64_t>("menuLoopSeekAmountMs", static_cast<int64_t>(v)); },
        w));
}

void buildMenuLoopGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Bucle del Menu", "Menu Loop"), w));

    c->addChild(createToggleRow("Menu Loop Shuffle",
        gset<bool>("menuLoopConstantShuffle"),
        [](bool v) { sset<bool>("menuLoopConstantShuffle", v); },
        w));

    c->addChild(createToggleRow("Remember Last Menu Loop",
        gset<bool>("menuLoopSaveSongOnGameClose"),
        [](bool v) { sset<bool>("menuLoopSaveSongOnGameClose", v); },
        w));

    c->addChild(createSectionHeader(tx("Al Salir del Nivel", "On Level Exit"), w));

    c->addChild(createToggleRow("Randomize on Level Exit",
        gset<bool>("menuLoopRandomizeOnLevelExit"),
        [](bool v) { sset<bool>("menuLoopRandomizeOnLevelExit", v); },
        w));

    c->addChild(createToggleRow("Restore Position on Level Exit",
        gset<bool>("menuLoopRestoreOnLevelExit"),
        [](bool v) { sset<bool>("menuLoopRestoreOnLevelExit", v); },
        w));

    c->addChild(createSectionHeader(tx("Al Salir del Editor", "On Editor Exit"), w));

    c->addChild(createToggleRow("Randomize on Editor Exit",
        gset<bool>("menuLoopRandomizeOnEditorExit"),
        [](bool v) { sset<bool>("menuLoopRandomizeOnEditorExit", v); },
        w));

    c->addChild(createToggleRow("Restore Position on Editor Exit",
        gset<bool>("menuLoopRestoreOnEditorExit"),
        [](bool v) { sset<bool>("menuLoopRestoreOnEditorExit", v); },
        w));
}

void buildMenuLoopNotificationsGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Notificaciones de Reproduccion", "Playback Notifications"), w));

    c->addChild(createToggleRow("Now Playing Notifications",
        gset<bool>("menuLoopEnableNotification"),
        [](bool v) { sset<bool>("menuLoopEnableNotification", v); },
        w));

    c->addChild(createSliderRow("Notification Duration (s)",
        static_cast<float>(gset<double>("menuLoopNotificationTime")),
        0.5f, 5.0f,
        [](float v) { sset<double>("menuLoopNotificationTime", static_cast<double>(v)); },
        w));

    c->addChild(createDropdownRow("Notification Prefix",
        gset<std::string>("menuLoopCustomPrefix"),
        {"Now Playing", "Current Song", "Looping", "Song", "Music", "Playing", "[Empty]"},
        [](std::string const& v) { sset<std::string>("menuLoopCustomPrefix", v); },
        w));

    c->addChild(createDropdownRow("Notification Animation",
        gset<std::string>("menuLoopNotificationStyle"),
        {"expand", "slide", "bounce", "elastic", "fade", "none"},
        [](std::string const& v) { sset<std::string>("menuLoopNotificationStyle", v); },
        w));

    c->addChild(createSliderRow("Notification Animation Speed (x)",
        static_cast<float>(gset<double>("menuLoopNotificationSpeed")),
        0.25f, 3.0f,
        [](float v) { sset<double>("menuLoopNotificationSpeed", static_cast<double>(v)); },
        w));

    c->addChild(createSliderRow("Notification Animation Intensity",
        static_cast<float>(gset<double>("menuLoopNotificationIntensity")),
        0.0f, 1.0f,
        [](float v) { sset<double>("menuLoopNotificationIntensity", static_cast<double>(v)); },
        w));
}

void buildMenuMusicAllGroup(CCNode* c, float w) {
    buildMenuMusicPlayerGroup(c, w);
    buildMenuLoopGroup(c, w);
    buildMenuLoopNotificationsGroup(c, w);
}

void buildPopupAnimationGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Animacion de Entrada", "Open Animation"), w));

    c->addChild(createToggleRow("Dynamic Popups",
        gset<bool>("dynamic-popup-enabled"),
        [](bool v) { sset<bool>("dynamic-popup-enabled", v); },
        w));

    c->addChild(createDropdownRow("Popup Style",
        gsaved<std::string>("dynamic-popup-style", "paimonUI"),
        paimon::ui::popupStyles(),
        [](std::string const& v) { ssaved<std::string>("dynamic-popup-style", v); },
        w));

    c->addChild(createSliderRow("Popup Speed",
        static_cast<float>(gsaved<double>("dynamic-popup-speed", 1.0)),
        0.3f, 3.0f,
        [](float v) { ssaved<double>("dynamic-popup-speed", static_cast<double>(v)); },
        w));

    c->addChild(createHintRow(
        tx("Aplica a todos los popups de Paimbnails al abrirse.",
           "Applies to all Paimbnails popups when opening."), w));
}

void buildPopupExitGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Animacion de Salida", "Exit Animation"), w));

    c->addChild(createToggleRow("Dynamic Popup Exit",
        gset<bool>("dynamic-exit-enabled"),
        [](bool v) { sset<bool>("dynamic-exit-enabled", v); },
        w));

    c->addChild(createSliderRow("Exit Speed",
        static_cast<float>(gsaved<double>("dynamic-exit-speed", 1.0)),
        0.3f, 3.0f,
        [](float v) { ssaved<double>("dynamic-exit-speed", static_cast<double>(v)); },
        w));

    c->addChild(createHintRow(
        tx("Animacion al cerrar los popups de Paimbnails.",
           "Animation when closing Paimbnails popups."), w));
}

void buildPopupBlurGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Desenfoque de Fondo", "Background Blur"), w));

    c->addChild(createToggleRow("Popup Blur",
        gset<bool>("popup-blur-enabled"),
        [](bool v) { sset<bool>("popup-blur-enabled", v); },
        w));

    c->addChild(createSliderRow("Blur Intensity",
        static_cast<float>(gsaved<double>("popup-blur-intensity", 4.0)),
        0.5f, 10.0f,
        [](float v) { ssaved<double>("popup-blur-intensity", static_cast<double>(v)); },
        w));

    c->addChild(createSliderRow("Blur Darkness",
        static_cast<float>(gsaved<double>("popup-blur-darkness", 0.28)),
        0.0f, 1.0f,
        [](float v) { ssaved<double>("popup-blur-darkness", static_cast<double>(v)); },
        w));

    c->addChild(createSliderRow("Blur Fade Duration",
        static_cast<float>(gsaved<double>("popup-blur-fade-duration", 0.18)),
        0.0f, 0.6f,
        [](float v) { ssaved<double>("popup-blur-fade-duration", static_cast<double>(v)); },
        w));
}

void buildPerformanceGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Descargas y Cache", "Downloads & Cache"), w));

    c->addChild(createIntSliderRow("Download Threads",
        static_cast<int>(gset<int64_t>("thumbnail-concurrent-downloads")),
        1, 40,
        [](int v) { sset<int64_t>("thumbnail-concurrent-downloads", static_cast<int64_t>(v)); },
        w));

    c->addChild(createToggleRow("Disk Cache",
        gset<bool>("enable-disk-cache"),
        [](bool v) { sset<bool>("enable-disk-cache", v); },
        w));

    c->addChild(createToggleRow("Clear Cache on Exit",
        gset<bool>("clear-cache-on-exit"),
        [](bool v) { sset<bool>("clear-cache-on-exit", v); },
        w));

    c->addChild(createSectionHeader(tx("Atajos", "Shortcuts"), w));

    c->addChild(createLinkRow("Open Thumbnails Folder",
        []() {
// folder opens via the "button" setting handler in maintenanceactions.
            openNativeSettings();
        },
        w));
}

void buildScoreCellGroup(CCNode* c, float w) {
    c->addChild(createSectionHeader(tx("Estilo de Celdas de Puntuacion", "Score Cell Style"), w));

    c->addChild(createDropdownRow("Score Cell Style",
        gsaved<std::string>("score-cell-style", "default"),
        {"default", "compact", "expanded", "minimal"},
        [](std::string const& v) { ssaved<std::string>("score-cell-style", v); },
        w));

    c->addChild(createLinkRow(tx("Personalizar Layout", "Customize Layout"),
        []() {
            if (auto* popup = paimon::scorecell::LeaderboardLayoutPopup::create()) {
                popup->setOnClose([]() {
                    paimon::scorecell::refreshAllCells();
                });
                popup->show();
            }
        },
        w));

    c->addChild(createHintRow(
        tx("Aplica a las celdas de leaderboards y scores en el juego.",
           "Applies to leaderboard and score cells in-game."), w));
}



void buildSmoothUIGroup(CCNode* c, float w) {
    TransitionManager::get().loadConfig();

    c->addChild(createSectionHeader("Smooth UI Control Center", w));

    c->addChild(createToggleRow("Smooth UI",
        gset<bool>("smooth-ui-enabled"),
        [](bool v) { sset<bool>("smooth-ui-enabled", v); },
        w));

    c->addChild(createDropdownRow("Preset",
        gsaved<std::string>("smooth-ui-preset", "balanced"),
        {"balanced", "subtle", "silky", "bouncy", "cinematic", "off"},
        [](std::string const& v) { paimon::ui::applySmoothUIPreset(v); },
        w));

    c->addChild(createHintRow(
        "Preset changes apply immediately; reopen this popup to refresh slider labels.",
        w));

    c->addChild(createToggleRow("Reduced Motion",
        gsaved<bool>("smooth-ui-reduced-motion", false),
        [](bool v) { ssaved<bool>("smooth-ui-reduced-motion", v); },
        w));

    c->addChild(createSliderRow("Global Speed",
        static_cast<float>(gsaved<double>("smooth-ui-global-speed", 1.0)),
        0.35f, 2.5f,
        [](float v) { ssaved<double>("smooth-ui-global-speed", static_cast<double>(v)); },
        w));

    c->addChild(createSliderRow("Motion Strength",
        static_cast<float>(gsaved<double>("smooth-ui-motion-strength", 1.0)),
        0.0f, 2.0f,
        [](float v) { ssaved<double>("smooth-ui-motion-strength", static_cast<double>(v)); },
        w));

    c->addChild(createSectionHeader("Smooth Popups", w));

    c->addChild(createToggleRow("Smooth Popups",
        gset<bool>("dynamic-popup-enabled"),
        [](bool v) { sset<bool>("dynamic-popup-enabled", v); },
        w));

    c->addChild(createDropdownRow("Popup Style",
        gsaved<std::string>("dynamic-popup-style", "paimonUI"),
        paimon::ui::popupStyles(),
        [](std::string const& v) { ssaved<std::string>("dynamic-popup-style", v); },
        w));

    c->addChild(createSliderRow("Popup Speed",
        static_cast<float>(gsaved<double>("dynamic-popup-speed", 1.0)),
        0.3f, 3.0f,
        [](float v) { ssaved<double>("dynamic-popup-speed", static_cast<double>(v)); },
        w));

    c->addChild(createToggleRow("Smooth Popup Exit",
        gset<bool>("dynamic-exit-enabled"),
        [](bool v) { sset<bool>("dynamic-exit-enabled", v); },
        w));

    c->addChild(createSliderRow("Exit Speed",
        static_cast<float>(gsaved<double>("dynamic-exit-speed", 1.0)),
        0.3f, 3.0f,
        [](float v) { ssaved<double>("dynamic-exit-speed", static_cast<double>(v)); },
        w));

    c->addChild(createSectionHeader("Buttons", w));

    c->addChild(createToggleRow("Button Animations",
        gsaved<bool>("smooth-ui-animate-buttons", true),
        [](bool v) { ssaved<bool>("smooth-ui-animate-buttons", v); },
        w));

    c->addChild(createDropdownRow("Button Scope",
        gsaved<std::string>("smooth-ui-button-scope", "all"),
        {"all", "paimon", "off"},
        [](std::string const& v) { ssaved<std::string>("smooth-ui-button-scope", v); },
        w));

    c->addChild(createSliderRow("Press Scale",
        static_cast<float>(gsaved<double>("smooth-ui-button-press-scale", 0.94)),
        0.80f, 1.05f,
        [](float v) { ssaved<double>("smooth-ui-button-press-scale", static_cast<double>(v)); },
        w));

    c->addChild(createToggleRow("Release Bounce",
        gsaved<bool>("smooth-ui-button-release-bounce", true),
        [](bool v) { ssaved<bool>("smooth-ui-button-release-bounce", v); },
        w));

#if defined(GEODE_IS_DESKTOP)
    c->addChild(createSectionHeader("Scroll & Editor Zoom", w));

    c->addChild(createToggleRow("Smooth Scroll",
        gset<bool>("smooth-scroll"),
        [](bool v) { sset<bool>("smooth-scroll", v); },
        w));

    c->addChild(createSliderRow("Scroll Sensitivity",
        static_cast<float>(gsaved<double>("smooth-scroll-sensitivity", 2.0)),
        0.25f, 5.0f,
        [](float v) { ssaved<double>("smooth-scroll-sensitivity", static_cast<double>(v)); },
        w));

    c->addChild(createSliderRow("Scroll Smoothness",
        static_cast<float>(gsaved<double>("smooth-scroll-smoothness", 1.0)),
        0.25f, 3.0f,
        [](float v) { ssaved<double>("smooth-scroll-smoothness", static_cast<double>(v)); },
        w));

    c->addChild(createToggleRow("Smooth Editor Zoom",
        gsaved<bool>("smooth-scroll-editor-zoom", true),
        [](bool v) { ssaved<bool>("smooth-scroll-editor-zoom", v); },
        w));

    c->addChild(createSliderRow("Editor Zoom Sensitivity",
        static_cast<float>(gsaved<double>("smooth-scroll-editor-zoom-sensitivity", 1.0)),
        0.25f, 3.0f,
        [](float v) { ssaved<double>("smooth-scroll-editor-zoom-sensitivity", static_cast<double>(v)); },
        w));

    c->addChild(createSliderRow("Editor Zoom Smoothness",
        static_cast<float>(gsaved<double>("smooth-scroll-editor-zoom-smoothness", 1.15)),
        0.25f, 3.0f,
        [](float v) { ssaved<double>("smooth-scroll-editor-zoom-smoothness", static_cast<double>(v)); },
        w));
#endif

    c->addChild(createSectionHeader("Blur & Transitions", w));

    c->addChild(createToggleRow("Popup Blur",
        gset<bool>("popup-blur-enabled"),
        [](bool v) { sset<bool>("popup-blur-enabled", v); },
        w));

    c->addChild(createSliderRow("Blur Fade",
        static_cast<float>(gsaved<double>("popup-blur-fade-duration", 0.18)),
        0.0f, 0.8f,
        [](float v) { ssaved<double>("popup-blur-fade-duration", static_cast<double>(v)); },
        w));

    c->addChild(createToggleRow("Scene Transitions",
        TransitionManager::get().isEnabled(),
        [](bool v) {
            TransitionManager::get().setEnabled(v);
            TransitionManager::get().saveConfig();
        },
        w));

    c->addChild(createSliderRow("Transition Duration",
        TransitionManager::get().getGlobalConfig().duration,
        0.05f, 1.5f,
        [](float v) { paimon::ui::setGlobalTransitionDuration(v); },
        w));

    c->addChild(createLinkRow("Advanced Transition Editor",
        []() { if (auto* p = TransitionConfigPopup::create()) p->show(); },
        w));
}

std::unordered_map<std::string, FeatureGroup> const& featureGroupRegistry() {
    static const std::unordered_map<std::string, FeatureGroup> registry = {
        {"general",
            {"General", "General", "Idioma, updates y atajos.", "Language, updates and shortcuts.", &buildGeneralGroup}},
        {"thumbnail-layout",
            {"Miniaturas - Celda", "Thumbnails - Cell", "Tamaño y fondo de las celdas de niveles.", "Size and background of level cells.", &buildThumbnailLayoutGroup}},
        {"thumbnail-gallery",
            {"Miniaturas - Galeria", "Thumbnails - Gallery", "Auto-cycle y transiciones en celda.", "Auto-cycle and cell transitions.", &buildThumbnailGalleryGroup}},
        {"thumbnail-hover",
            {"Miniaturas - Hover", "Thumbnails - Hover", "Efectos al pasar el mouse.", "Mouse hover effects.", &buildThumbnailHoverGroup}},
        {"capture",
            {"Captura de Miniatura", "Thumbnail Capture", "Boton de pausa y atajos.", "Pause button and shortcuts.", &buildCaptureGroup}},
        {"level-info",
            {"Fondo del Nivel", "Level Background", "Estilo, intensidad y oscuridad.", "Style, intensity and darkness.", &buildLevelInfoGroup}},
        {"dynamic-song",
            {"Cancion Dinamica", "Dynamic Song", "Reproduccion en pantalla de info.", "Playback on level info screen.", &buildDynamicSongGroup}},
        {"profile-music",
            {"Musica de Perfil", "Profile Music", "Crossfade y fragmento personal.", "Crossfade and personal snippet.", &buildProfileMusicGroup}},
        {"menu-music-player",
            {"Reproductor del Menu", "Menu Music Player", "Hotkeys, progreso y skip.", "Hotkeys, progress and skip.", &buildMenuMusicPlayerGroup}},
        {"menu-music-all",
            {"Musica del Menu", "Menu Music", "Reproductor, shuffle, salidas y avisos.", "Player, shuffle, exits and notices.", &buildMenuMusicAllGroup}},
        {"menu-loop",
            {"Bucle del Menu", "Menu Loop", "Shuffle, randomizar y restaurar.", "Shuffle, randomize and restore.", &buildMenuLoopGroup}},
        {"menu-loop-notifications",
            {"Notificaciones Now Playing", "Now Playing Notifications", "Toggle, animacion, duracion y prefijo.", "Toggle, animation, duration and prefix.", &buildMenuLoopNotificationsGroup}},
        {"popup-animation",
            {"Animacion de Popups", "Popup Animation", "Estilo y velocidad de entrada.", "Entry style and speed.", &buildPopupAnimationGroup}},
        {"popup-exit",
            {"Salida de Popups", "Popup Exit", "Animacion al cerrar.", "Closing animation.", &buildPopupExitGroup}},
        {"popup-blur",
            {"Blur de Popups", "Popup Blur", "Estilo, intensidad, oscuridad y fade.", "Style, intensity, darkness and fade.", &buildPopupBlurGroup}},
        {"smooth-ui",
            {"Smooth UI", "Smooth UI", "Popups, botones, scroll, blur y transiciones.", "Popups, buttons, scroll, blur and transitions.", &buildSmoothUIGroup}},
        {"performance",
            {"Rendimiento", "Performance", "Descargas, cache y limpieza.", "Downloads, cache and cleanup.", &buildPerformanceGroup}},
        {"score-cell",
            {"Score Cell", "Score Cell", "Estilo de celdas de puntuacion.", "Score cell style.", &buildScoreCellGroup}},
    };
    return registry;
}

struct GranularRoute {
    std::string groupKey;                    // opens a featureconfigpopup.
    std::function<void()> dedicatedAction;   // takes priority over groupkey.
};

GranularRoute routeForGranular(std::string const& englishName) {
    // one table for both route kinds; the dedicated action takes priority
    // over the group key (see GranularRoute), so each name appears once.
    static const std::unordered_map<std::string, GranularRoute> routes = {
        {"Language / Idioma",                 {"general", {}}},
        {"Auto Update",                       {"general", {}}},
        {"Quick Search Key",                  {"general", {}}},
        {"Realtime Search Preview",           {"general", {}}},
        {"Settings Panel Keybind",            {"general", {}}},
        {"Layout Editor Keybind",             {"general", {}}},
        {"Debug Logs",                        {"general", {}}},

        {"Thumbnail Size",                    {"thumbnail-layout", {}}},
        {"Background Style (Cell)",           {"thumbnail-layout", {}}},
        {"Background Blur (Cell)",            {"thumbnail-layout", {}}},
        {"Darkness (Cell)",                   {"thumbnail-layout", {}}},
        {"Show Separator",                    {"thumbnail-layout", {}}},
        {"Show View Button",                  {"thumbnail-layout", {}}},
        {"Compact Mode",                      {"thumbnail-layout", {}}},
        {"Show Compact Toggle",               {"thumbnail-layout", {}}},
        {"Auto-Cycle Gallery",                {"thumbnail-gallery", {}}},
        {"Transition Type",                   {"thumbnail-gallery", {}}},
        {"Transition Duration",               {"thumbnail-gallery", {}}},
        {"Hover Effects",                     {"thumbnail-hover", {}}},
        {"Animation Type",                    {"thumbnail-hover", {}}},
        {"Animation Speed",                   {"thumbnail-hover", {}}},
        {"Color Effect",                      {"thumbnail-hover", {}}},
        {"Effect on Background",              {"thumbnail-hover", {}}},
        {"Enable Capture Button",             {"capture", {}}},
        {"Capture Thumbnail Key",             {"capture", {}}},

        {"Background Style (Level)",          {"level-info", {}}},
        {"Dynamic Song",                      {"dynamic-song", {}}},

        {"Enable Profile Music",              {"profile-music", {}}},
        {"Enable Menu Music Player",          {"menu-music-player", {}}},
        {"Show Playback Progress",            {"menu-music-player", {}}},
        {"Menu Music Hotkeys",                {"menu-music-player", {}}},
        {"Seek Step (ms)",                    {"menu-music-player", {}}},
        {"Menu Loop Shuffle",                 {"menu-loop", {}}},
        {"Remember Last Menu Loop",           {"menu-loop", {}}},
        {"Randomize on Level Exit",           {"menu-loop", {}}},
        {"Restore Position on Level Exit",    {"menu-loop", {}}},
        {"Randomize on Editor Exit",          {"menu-loop", {}}},
        {"Restore Position on Editor Exit",   {"menu-loop", {}}},
        {"Now Playing Notifications",         {"menu-loop-notifications", {}}},
        {"Notification Duration",             {"menu-loop-notifications", {}}},
        {"Notification Prefix",               {"menu-loop-notifications", {}}},
        {"Notification Animation",            {"menu-loop-notifications", {}}},
        {"Notification Animation Speed",      {"menu-loop-notifications", {}}},
        {"Notification Animation Intensity",  {"menu-loop-notifications", {}}},

        {"Score Cell Style",                  {"score-cell", {}}},
        {"Dynamic Popups",                    {"popup-animation", {}}},
        {"Dynamic Popup Exit",                {"popup-exit", {}}},
        {"Popup Blur",                        {"popup-blur", {}}},
        {"Download Threads",                  {"performance", {}}},
        {"Disk Cache",                        {"performance", {}}},
        {"Clear Cache on Exit",               {"performance", {}}},
        {"Open Thumbnails Folder",            {"performance", {}}},

        {"Smooth UI",           {{}, []() { if (auto* p = paimon::ui::SmoothUIConfigPopup::create()) p->show(); }}},
        {"Smooth Popups",       {{}, []() { if (auto* p = paimon::ui::SmoothUIConfigPopup::create()) p->show(); }}},
        {"Button Animations",   {{}, []() { if (auto* p = paimon::ui::SmoothUIConfigPopup::create()) p->show(); }}},
        {"Global UI Speed",     {{}, []() { if (auto* p = paimon::ui::SmoothUIConfigPopup::create()) p->show(); }}},
        {"Reduced Motion",      {{}, []() { if (auto* p = paimon::ui::SmoothUIConfigPopup::create()) p->show(); }}},
        {"Progress Bar",        {{}, []() { if (auto* p = ProgressBarConfigPopup::create()) p->show(); }}},
        {"Enable Pet",          {{}, []() { if (auto* p = PetConfigPopup::create()) p->show(); }}},
        {"Pet Sprite / Pet Type", {{}, []() { if (auto* p = PetConfigPopup::create()) p->show(); }}},
        {"Pet Scale",           {{}, []() { if (auto* p = PetConfigPopup::create()) p->show(); }}},
        {"Pet Opacity",         {{}, []() { if (auto* p = PetConfigPopup::create()) p->show(); }}},
#if defined(GEODE_IS_DESKTOP)
        {"Custom Cursor",       {{}, []() { if (auto* p = CursorConfigPopup::create()) p->show(); }}},
        {"Cursor Trail",        {{}, []() { if (auto* p = CursorConfigPopup::create()) p->show(); }}},
        {"Cursor Scale",        {{}, []() { if (auto* p = CursorConfigPopup::create()) p->show(); }}},
#endif
        {"Custom Hover",        {{}, []() { paimon::hover::open(); }}},
        {"Custom Slider Thumb", {{}, []() { if (auto* p = paimon::slider::CustomSliderPopup::create()) p->show(); }}},
        {"Background Editor",       {{}, []() {
            SettingsPanelManager::get().close();
            PaiConfigLayer::openOverlay();
        }}},
        {"Full Configuration", {{}, []() {
            SettingsPanelManager::get().close();
            PaiConfigLayer::openOverlay();
        }}},
        {"Background Transitions", {{}, []() { if (auto* p = TransitionConfigPopup::create()) p->show(); }}},
        {"Enable Discord Rich Presence", {{}, []() { if (auto* p = paimon::discord::DiscordConfigPopup::create()) p->show(); }}},
        {"Configure Discord RPC",        {{}, []() { if (auto* p = paimon::discord::DiscordConfigPopup::create()) p->show(); }}},
        {"Refresh Discord Status", {{}, []() {
            paimon::discord::DiscordPresenceManager::get().refreshNow(true);
            PaimonNotify::show(tx("Actualizacion de Rich Presence solicitada.", "Rich Presence update requested."), NotificationIcon::Info);
        }}},
    };

    auto it = routes.find(englishName);
    if (it != routes.end()) {
        return it->second;
    }

    return {};
}

}

namespace paimon::ui {

bool FeatureConfigPopup::hasFeatureKey(std::string const& featureKey) {
    auto const& reg = featureGroupRegistry();
    return reg.find(featureKey) != reg.end();
}

FeatureConfigPopup* FeatureConfigPopup::create(std::string const& featureKey) {
    auto* ret = new FeatureConfigPopup();
    if (ret && ret->init(featureKey)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool FeatureConfigPopup::init(std::string const& featureKey) {
    auto const& reg = featureGroupRegistry();
    auto it = reg.find(featureKey);
    if (it == reg.end()) {
        return false;
    }
    auto const& group = it->second;

    if (!PaimonPopup::init(380.f, 260.f)) return false;

    auto const title = tx(group.titleEs, group.titleEn);
    auto const subtitle = tx(group.subtitleEs, group.subtitleEn);
    this->setTitle(title);
    this->addInfoButton(title,
        tx(
            "Cada fila ajusta una opcion de esta seccion.\n\n"
            "Los <cg>interruptores</c> activan o desactivan; los <cy>deslizadores</c> "
            "fijan un valor; <co>Abrir</c> lleva a su editor dedicado.\n\n"
            "Los cambios se guardan al instante.",
            "Each row adjusts an option in this section.\n\n"
            "<cg>Toggles</c> turn features on or off; <cy>sliders</c> set a value; "
            "<co>Open</c> takes you to its dedicated editor.\n\n"
            "Changes are saved immediately."
        ));

    auto winSize = m_mainLayer->getContentSize();

    if (subtitle && subtitle[0] != '\0') {
        auto* subtitleLbl = CCLabelBMFont::create(subtitle, "chatFont.fnt");
        subtitleLbl->setScale(0.55f);
        subtitleLbl->setColor(paimon::ui::palette::muted);
        subtitleLbl->setAnchorPoint({0.5f, 1.f});
        subtitleLbl->setPosition({winSize.width / 2.f, winSize.height - 28.f});
        m_mainLayer->addChild(subtitleLbl);
    }

    float topOffset = (subtitle && subtitle[0] != '\0') ? 44.f : 28.f;
    float scrollW = winSize.width - 30.f;
    float scrollH = winSize.height - topOffset - 16.f;
    float scrollX = 15.f;
    float scrollY = 8.f;

    auto* listInset = paimon::ui::makeInset({scrollW + 8.f, scrollH + 8.f});
    listInset->setPosition({scrollX - 4.f, scrollY - 4.f});
    m_mainLayer->addChild(listInset);

    m_scroll = ScrollLayer::create({scrollW, scrollH});
    if (m_scroll) m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({scrollX, scrollY});
    m_scroll->setID("paimon-feature-config-scroll"_spr);
    m_mainLayer->addChild(m_scroll);

    auto* contentLayer = m_scroll->m_contentLayer;

    auto* tmp = CCNode::create();
    tmp->setContentSize({scrollW, scrollH});
    group.build(tmp, scrollW);

    std::vector<CCNode*> rows;
    if (auto* children = tmp->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            rows.push_back(child);
        }
    }

    float totalH = 0.f;
    for (auto* r : rows) totalH += r->getContentSize().height;

    float padBottom = 8.f;
    float contentH = std::max(scrollH, totalH + padBottom);
    contentLayer->setContentSize({scrollW, contentH});

    float currentY = contentH;
    for (auto* r : rows) {
        float h = r->getContentSize().height;
        currentY -= h;
        r->retain();
        r->removeFromParent();
        r->setAnchorPoint({0.f, 0.f});
        r->setPosition({0.f, currentY});
        contentLayer->addChild(r);
        r->release();
    }

    m_scroll->moveToTop();
    return true;
}

void openFeatureConfigFor(std::string const& englishGranularName,
                          int fallbackCategoryIndex) {
    auto route = routeForGranular(englishGranularName);

    if (route.dedicatedAction) {
        route.dedicatedAction();
        return;
    }

    if (!route.groupKey.empty() && FeatureConfigPopup::hasFeatureKey(route.groupKey)) {
        if (auto* popup = FeatureConfigPopup::create(route.groupKey)) {
            popup->show();
            return;
        }
    }

    SettingsPanelManager::get().open(fallbackCategoryIndex);
}

}
