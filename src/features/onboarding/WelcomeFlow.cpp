#include "../../utils/FilesystemPath.hpp"
#include "WelcomeFlow.hpp"

#include "../../core/BanGate.hpp"
#include "../../core/ModAuthFlow.hpp"
#include "../../core/modules/ModuleRegistry.hpp"
#include "../../features/backgrounds/services/LayerBackgroundManager.hpp"
#include "../../features/crash-reports/services/CrashReporter.hpp"
#if defined(GEODE_IS_DESKTOP)
#include "../../features/cursor/services/CursorManager.hpp"
#include "../../features/cursor/ui/CursorConfigPopup.hpp"
#endif
#include "../../features/discord-presence/services/DiscordPresenceManager.hpp"
#include "../../features/dynamic-ambient/services/AmbientRuntime.hpp"
#include "../../features/forum/services/ForumApi.hpp"
#include "../../features/user-status/services/UserStatusService.hpp"
#include "../../features/liquid-glass/services/GlassRuntime.hpp"
#include "../../features/thumb-alerts/services/NewThumbWatcher.hpp"
#include "../../features/thumb-alerts/services/ThumbFeedSocket.hpp"
#include "../../features/updates/services/UpdateChecker.hpp"
#include "../../layers/PaiConfigLayer.hpp"
#include "../../ui/PaimonUI.hpp"
#include "../../utils/Localization.hpp"
#include "../../utils/UnicodeLabel.hpp"
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextArea.hpp>
#include <Geode/utils/file.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <ctime>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

using namespace geode::prelude;

namespace paimon::onboarding {
namespace {

namespace mods = paimon::modules;

constexpr int kTermsVersion = 1;
constexpr float kWidth = 460.f;
constexpr float kHeight = 320.f;

constexpr char const* kKeyMenuBgDark = "menu-background-dark";
constexpr char const* kKeyBgAdaptive = "bg-adaptive-colors";
constexpr char const* kKeyLiquidGlass = "hub-glass-enabled";
constexpr char const* kKeyCommentCards = "comment-cards-show-others";
constexpr char const* kKeyTranslator = "translator-enabled";
constexpr char const* kKeyThreadImages = "thread-images-enabled";
constexpr char const* kModDynamicAmbient = "paimbnails.dynamicambient.global";
#if defined(GEODE_IS_DESKTOP)
constexpr char const* kModCursor = "paimbnails.cursor.global";
#endif
constexpr char const* kModCrashReports = "paimbnails.crashreports.system";

enum class ItemKind {
    Module,
    CustomToggle,
    Showcase,
};

struct ExtraFeature {
    ItemKind kind;
    mods::Section section;
    char const* key;
    char const* group;
    char const* titleEs;
    char const* titleEn;
    char const* detailEs;
    char const* detailEn;
};

struct FeatureItem {
    ItemKind kind = ItemKind::Showcase;
    mods::Module const* mod = nullptr;
    std::string key;
    std::string group;
    std::string title;
    std::string detail;
    std::string parentKey;
    std::string parentName;
};

struct StepDef {
    bool isWelcome = false;
    std::optional<mods::Section> section;
    char const* titleEs;
    char const* titleEn;
    char const* hintEs;
    char const* hintEn;
};

bool spanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

std::string localized(char const* es, char const* en) {
    return spanish() ? es : en;
}

std::vector<StepDef> const& steps() {
    static std::vector<StepDef> const value = {
        {true, std::nullopt,
            "Bienvenido a Paimbnails", "Welcome to Paimbnails",
            "Elige tu idioma y explora todas las funciones del mod, o salta cuando quieras.",
            "Choose your language and explore every mod feature, or skip anytime."},
        {false, mods::Section::Global,
            "Interfaz y Visuales", "Interface & Visuals",
            "Animaciones, fondos, shaders, RTX, cristal liquido, iconos, audio y atajos globales.",
            "Animations, backgrounds, shaders, RTX, liquid glass, icons, audio and global shortcuts."},
        {false, mods::Section::Menu,
            "Menu y Herramientas", "Menu & Tools",
            "Musica del menu, mascota, guia, creador de iconos, Texture Studio, tienda y comunidad.",
            "Menu music, pet, guide, icon maker, Texture Studio, shop and community tools."},
        {false, mods::Section::Browser,
            "Niveles y Busqueda", "Levels & Search",
            "Miniaturas, vistas previas automaticas, listas, historial, Para Ti y filtros.",
            "Thumbnails, auto previews, lists, search history, For You and filters."},
        {false, mods::Section::Level,
            "Pantalla de Nivel y Audio", "Level Screen & Audio",
            "Fondos de nivel, cancion dinamica, capas de audio, avisos y slots oficiales.",
            "Level backgrounds, dynamic song, audio layers, warnings and official slots."},
        {false, mods::Section::Info,
            "Info Suite", "Info Suite",
            "Estadisticas extendidas, IDs visibles, busqueda avanzada, progreso y mapa de muertes.",
            "Extended stats, visible IDs, advanced search, progress tracking and death heatmap."},
        {false, mods::Section::Gameplay,
            "Jugabilidad y Rendimiento", "Gameplay & Performance",
            "Modo rendimiento con recortes, captura, barra custom, efectos e interpolacion.",
            "Performance mode with visual cuts, capture, custom progress bar, effects and interpolation."},
        {false, mods::Section::Profile,
            "Perfil", "Profile",
            "Rediseno de perfil, musica de perfil, fotos, insignias, niveles y copiar iconos.",
            "Profile redesign, profile music, pictures, badges, profile levels and icon copy."},
        {false, mods::Section::Social,
            "Social y Comentarios", "Social & Comments",
            "Emotes, fuentes, tarjetas, traductor, menciones, mensajes con imagenes y avisos.",
            "Emotes, fonts, comment cards, translator, mentions, message images and alerts."},
        {false, mods::Section::Editor,
            "Editor de Niveles", "Level Editor",
            "GIF a objetos, Paimon Animate, fisicas, referencias, optimizador, MCP y colaborativo.",
            "GIF to objects, Paimon Animate, physics, references, optimizer, MCP and collab."},
        {false, mods::Section::System,
            "Sistema e Integraciones", "System & Integrations",
            "Actualizaciones, caches, Discord, moderacion, diagnostico, logger y compatibilidad.",
            "Updates, caches, Discord, moderation, diagnostics, logger and mod compatibility."},
    };
    return value;
}

std::vector<ExtraFeature> const& extraFeatures() {
    static std::vector<ExtraFeature> const value = {
        // Interface & Visuals extras (beyond ModuleCatalog)
        {ItemKind::CustomToggle, mods::Section::Global, kKeyLiquidGlass, "Skin",
            "Liquid Glass", "Liquid Glass",
            "Efecto cristal liquido con desenfoque y refraccion en popups y botones.",
            "Frosted liquid-glass blur and refraction on popups and buttons."},
        {ItemKind::CustomToggle, mods::Section::Global, kKeyMenuBgDark, "Skin",
            "Oscurecer fondo del menu", "Dim menu background",
            "Capa oscura sobre el fondo del menu para leer mejor los botones.",
            "Dark overlay on the menu background to keep buttons readable."},
        {ItemKind::CustomToggle, mods::Section::Global, kKeyBgAdaptive, "Skin",
            "Colores adaptativos", "Adaptive colors",
            "Ajusta automaticamente los colores del menu al fondo activo.",
            "Automatically matches menu colors to the active background."},
        {ItemKind::Showcase, mods::Section::Global, "showcase-button-skins", "Skin",
            "Skins de Botones", "Button Skins",
            "Personaliza colores, iconos y estilos de los botones del juego.",
            "Customize the colors, icons and styles of game buttons."},
        {ItemKind::Showcase, mods::Section::Global, "showcase-manager-cut", "Shortcuts",
            "Manager Cut (Teclas y Gestos)", "Manager Cut (Keybinds & Gestures)",
            "Configura atajos de teclado y gestos tactiles para todas las funciones del mod.",
            "Configure keyboard shortcuts and touch gestures for all mod features."},

        // Menu & Tools extras
        {ItemKind::Showcase, mods::Section::Menu, "showcase-paimon-shop", "Tools",
            "Paimon Shop", "Paimon Shop",
            "Catalogo de presets de layout, RTX y shaders con vista previa en vivo.",
            "Catalog of layout, RTX and shader presets with live preview."},
        {ItemKind::Showcase, mods::Section::Menu, "showcase-garage-hub", "Tools",
            "Garage Hub", "Garage Hub",
            "Agrupa los botones del mod en el garaje dentro de un unico menu ordenado.",
            "Groups mod buttons in the garage into a single tidy menu."},
        {ItemKind::Showcase, mods::Section::Menu, "showcase-paimon-assistant", "Companion",
            "Paimon Assistant", "Paimon Assistant",
            "Asistente IA en el juego accesible en cualquier pantalla con su atajo.",
            "In-game AI assistant accessible from any screen via its keybind."},
        {ItemKind::Showcase, mods::Section::Menu, "showcase-paimon-base", "Community",
            "Paimon Base", "Paimon Base",
            "Ajustes en la nube, configuraciones compartidas y recursos comunitarios.",
            "Cloud settings, shared presets and community resources."},
        {ItemKind::Showcase, mods::Section::Menu, "showcase-top-news", "Community",
            "Top Noticias", "Top News",
            "Foros de noticias de la comunidad y rankings con votaciones.",
            "Community news forums and upvote rankings."},
        {ItemKind::Showcase, mods::Section::Menu, "showcase-ideas-feedback", "Community",
            "Ideas y Soporte", "Ideas & Feedback",
            "Envia sugerencias, vota ideas de la comunidad y accede al soporte del mod.",
            "Submit suggestions, vote on community ideas and reach mod support."},

        // Level Screen & Audio extras
        {ItemKind::Showcase, mods::Section::Level, "showcase-audio-layers", "Audio",
            "Capas de Audio y Filtros", "Audio Layers & Filters",
            "Musica distinta por pantalla y filtros de audio como cueva, bajo agua o nightcore.",
            "Different music per screen and audio filters like cave, underwater or nightcore."},

        // Social & Comments extras
        {ItemKind::CustomToggle, mods::Section::Social, kKeyCommentCards, "Comments",
            "Tarjetas de Comentarios", "Comment Cards",
            "Muestra fondos y tarjetas personalizadas en los comentarios de otros jugadores.",
            "Shows custom backgrounds and styled cards on comments."},
        {ItemKind::CustomToggle, mods::Section::Social, kKeyTranslator, "Comments",
            "Traductor", "Translator",
            "Traduce comentarios, descripciones y mensajes directamente dentro del juego.",
            "Translates comments, descriptions and messages right inside the game."},
        {ItemKind::CustomToggle, mods::Section::Social, kKeyThreadImages, "Messages",
            "Imagenes en Mensajes", "Images in Messages",
            "Permite enviar y ver imagenes en conversaciones y grupos de mensajes.",
            "Lets you send and view images inside message threads."},

        // System & Integrations extras
        {ItemKind::Showcase, mods::Section::System, "showcase-logger-mode", "Diagnostics",
            "Modo Logger", "Logger Mode",
            "Consola flotante en tiempo real para revisar logs y depurar fallos dentro del juego.",
            "Floating real-time console to inspect logs and debug issues in-game."},
        {ItemKind::Showcase, mods::Section::System, "showcase-compat-mods", "Integrations",
            "Mods Compatibles", "Compatible Mods",
            "Detecta e integra automaticamente mods como More Icons, Level Tags, BetterInfo y Globed.",
            "Automatically detects and integrates with More Icons, Level Tags, BetterInfo and Globed."},
    };
    return value;
}

bool isExtraSupported(ExtraFeature const& extra) {
    if (extra.kind == ItemKind::CustomToggle && std::string_view(extra.key) == kKeyThreadImages) {
        auto* mod = Mod::get();
        return mod && mod->hasSetting(kKeyThreadImages);
    }
    return true;
}

std::vector<FeatureItem> buildSectionItems(mods::Section section) {
    std::vector<FeatureItem> raw;
    for (auto const& mod : mods::all()) {
        if (mod.section != section) continue;
        if (!mods::isSupportedOnThisPlatform(mod)) continue;
        FeatureItem item;
        item.kind = ItemKind::Module;
        item.mod = &mod;
        item.key = mod.id;
        item.group = mods::localizedGroup(mod.group);
        item.title = mods::localizedName(mod);
        item.detail = mods::localizedDescription(mod);
        if (mod.parent && *mod.parent) {
            item.parentKey = mod.parent;
            if (auto const* parent = mods::find(mod.parent)) {
                item.parentName = mods::localizedName(*parent);
            }
        }
        raw.push_back(std::move(item));
    }

    for (auto const& extra : extraFeatures()) {
        if (extra.section != section || !isExtraSupported(extra)) continue;
        FeatureItem item;
        item.kind = extra.kind;
        item.key = extra.key;
        item.group = mods::localizedGroup(extra.group);
        item.title = localized(extra.titleEs, extra.titleEn);
        item.detail = localized(extra.detailEs, extra.detailEn);
        raw.push_back(std::move(item));
    }

    // Group items while preserving the first-seen order of groups and relative order within each group.
    std::vector<std::string> groupOrder;
    for (auto const& item : raw) {
        if (std::find(groupOrder.begin(), groupOrder.end(), item.group) == groupOrder.end()) {
            groupOrder.push_back(item.group);
        }
    }

    std::vector<FeatureItem> ordered;
    ordered.reserve(raw.size());
    for (auto const& grp : groupOrder) {
        for (auto& item : raw) {
            if (item.group == grp) ordered.push_back(std::move(item));
        }
    }
    return ordered;
}

size_t countAllFeatures() {
    size_t total = 0;
    for (auto const& mod : mods::all()) {
        if (mods::isSupportedOnThisPlatform(mod)) ++total;
    }
    for (auto const& extra : extraFeatures()) {
        if (isExtraSupported(extra)) ++total;
    }
    return total;
}

struct TermsPage {
    char const* titleEs;
    char const* titleEn;
    char const* bodyEs;
    char const* bodyEn;
};

std::array<TermsPage, 5> const& termsPages() {
    static std::array<TermsPage, 5> const pages = {{
        {"1. Datos locales", "1. Local data",
            "Paimbnails guarda en tu dispositivo ajustes, recursos descargados, miniaturas, imagenes, musica, iconos, historial de busqueda, progreso, datos de perfil y otros archivos generados por las funciones que uses. Algunas funciones recuerdan nombres de usuario, identificadores de niveles o cuentas y contenido creado por ti. Puedes borrar estos datos desde las opciones del mod o la carpeta de datos de Geode. El modo incognito evita guardar nuevas busquedas; no borra el historial anterior.",
            "Paimbnails stores settings, downloaded resources, thumbnails, images, music, icons, search history, progress, profile data and other files created by features you use on your device. Some features remember usernames, level or account IDs and content you create. You can remove these data through mod options or the Geode data folder. Incognito mode stops saving new searches; it does not erase earlier history."},
        {"2. Red y servidor", "2. Network and server",
            "El mod consulta api.flozwer.org y paimbnailsbot.onrender.com para miniaturas, perfiles, foro, avisos y otras funciones comunitarias. Tras aceptar, la presencia del foro puede enviar tu identidad publica de Geometry Dash y una marca de tiempo. Si subes miniaturas, GIF, videos, imagenes de perfil, dibujos, mensajes o contenido colaborativo, se envian los archivos y datos asociados al servicio correspondiente y pueden hacerse visibles a otros usuarios. Las consultas de red exponen al servidor la direccion IP y datos tecnicos propios de la conexion. Los reportes de fallos solo se envian si activas su opcion; incluyen el registro de Geode y el de la sesion, con rutas comunes de cuenta sustituidas, aunque el contenido puede conservar otros datos escritos en los registros.",
            "The mod contacts api.flozwer.org and paimbnailsbot.onrender.com for thumbnails, profiles, forum, alerts and other community features. After acceptance, forum presence may send your public Geometry Dash identity and a timestamp. If you upload thumbnails, GIFs, videos, profile images, drawings, messages or collaborative content, the files and related data go to the relevant service and may become visible to others. Network requests expose your IP address and connection details to the server. Crash reports are sent only if you enable that option; they include Geode and session logs with common account folder names replaced, though other data written to the logs may remain."},
        {"3. Servicios externos", "3. External services",
            "Segun las funciones que uses, el mod puede conectar con RobTop/Geometry Dash, Geode, GitHub, Codeberg, Discord, Newgrounds, YouTube, SoundCloud, Twitch, Kick, TikTok y su relay, GDHistory, LevelTags, LevelThumbs, Global Icons, rw-designer.com, custom-cursor.com y repositorios de mods. Las imagenes de Discord pueden subirse a 0x0.st o catbox.moe si lo pides. Algunas funciones descargan yt-dlp o FFmpeg bajo tu accion. Discord Rich Presence publica tu actividad si esta habilitado. El editor colaborativo usa un servidor HTTP separado; la voz y los mensajes de una sala se comparten con sus participantes. Cada servicio aplica sus propias condiciones y practicas de datos. Desactiva la funcion correspondiente si no quieres usarlo.",
            "Depending on the features you use, the mod may contact RobTop/Geometry Dash, Geode, GitHub, Codeberg, Discord, Newgrounds, YouTube, SoundCloud, Twitch, Kick, TikTok and its relay, GDHistory, LevelTags, LevelThumbs, Global Icons, rw-designer.com, custom-cursor.com and mod repositories. Discord images may be uploaded to 0x0.st or catbox.moe if you request it. Some features download yt-dlp or FFmpeg at your request. Discord Rich Presence publishes your activity when enabled. The collaborative editor uses a separate HTTP server; room voice and messages are shared with participants. Each service has its own terms and data practices. Disable the corresponding feature if you do not want to use it."},
        {"4. Mods y contenido ajeno", "4. Other mods and content",
            "Paimbnails requiere geode.node-ids y declara compatibilidad opcional con Better Touch Prio, ImagePlus, Texture Loader, More Icons, Level Tags y Globed. Acredita ideas de Mod Previews (Alphalaneous), Message Notifications (BlueToadMaker), Search History (hiimjasmine00), Separate Dual Icons (Weebify), Custom Cursor (Ecuet) y Texture Studio/PackGen (Asterveila y ravexcode). Search History adapta codigo MIT; los avisos completos estan en THIRD-PARTY-NOTICES.md. Las obras, canciones, cursores, mods y recursos de terceros siguen perteneciendo a sus autores. Al subir contenido, confirma que tienes permiso y respeta las reglas del servicio de destino. Paimbnails no representa a esos autores ni servicios.",
            "Paimbnails requires geode.node-ids and declares optional compatibility with Better Touch Prio, ImagePlus, Texture Loader, More Icons, Level Tags and Globed. It credits ideas from Mod Previews (Alphalaneous), Message Notifications (BlueToadMaker), Search History (hiimjasmine00), Separate Dual Icons (Weebify), Custom Cursor (Ecuet) and Texture Studio/PackGen (Asterveila and ravexcode). Search History adapts MIT code; full notices are in THIRD-PARTY-NOTICES.md. Third-party art, songs, cursors, mods and resources remain their authors' property. When uploading content, make sure you have permission and follow the destination service's rules. Paimbnails does not represent those authors or services."},
        {"5. Aceptacion", "5. Acceptance",
            "Al aceptar, confirmas que has leido estas condiciones y decides usar Paimbnails y las funciones que actives. El mod modifica Geometry Dash y puede tener errores, conflictos con otros mods o interrupciones de servicios. Revisa las opciones antes de compartir contenido o activar integraciones. Puedes rechazar cerrando esta ventana; no se guardara la aceptacion y volvera a aparecer en el siguiente inicio. El tutorial se puede saltar, pero la aceptacion es independiente. La aceptacion se guarda localmente en welcome.json junto con la version de estas condiciones. Si el texto cambia de forma importante, se solicitara aceptacion de nuevo.",
            "By accepting, you confirm that you have read these terms and choose to use Paimbnails and the features you enable. The mod changes Geometry Dash and may have bugs, conflicts with other mods or service outages. Check options before sharing content or enabling integrations. You can decline by closing this window; acceptance will not be saved and it will appear again on the next launch. The tutorial is skippable, but acceptance is separate. Acceptance is stored locally in welcome.json with the version of these terms. Material changes to this text will ask for acceptance again."},
    }};
    return pages;
}

std::filesystem::path welcomePath() {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "welcome.json";
}

// -1 unknown, 0 not accepted, 1 accepted. several startup paths ask before the
// menu exists; each answer used to re-read and re-parse welcome.json.
std::atomic<int>& acceptedCache() {
    static auto* value = new std::atomic<int>{-1};
    return *value;
}

void setAcceptedCache(bool accepted) {
    acceptedCache().store(accepted ? 1 : 0, std::memory_order_release);
}

bool readOption(std::string const& key) {
    if (auto const* mod = mods::find(key)) {
        return mods::isSelfEnabled(*mod);
    }
    if (key == kKeyMenuBgDark) return LayerBackgroundManager::get().getConfig("menu").darkMode;
    if (key == kKeyBgAdaptive) return Mod::get()->getSavedValue<bool>(key, false);
    if (key == kKeyLiquidGlass) return Mod::get()->getSavedValue<bool>(key, false);
    if (key == kKeyCommentCards) return Mod::get()->getSavedValue<bool>(key, true);
    if (key == kKeyTranslator) return Mod::get()->getSavedValue<bool>(key, false);
    if (key == kKeyThreadImages) {
        return Mod::get()->hasSetting(key) ? Mod::get()->getSettingValue<bool>(key) : true;
    }
    return Mod::get()->hasSetting(key) ? Mod::get()->getSettingValue<bool>(key) : false;
}

void writeOption(std::string const& key, bool value) {
    if (auto const* mod = mods::find(key)) {
#if defined(GEODE_IS_DESKTOP)
        if (key == kModCursor) {
            auto& cursor = CursorManager::get();
            cursor.config().enabled = value;
            cursor.saveConfig();
            mods::setEnabled(*mod, value);
            cursor.applyConfigLive();
            return;
        }
#endif
        mods::setEnabled(*mod, value);
        if (key == kModDynamicAmbient) {
            paimon::ambient::AmbientRuntime::get().reload();
        }
        return;
    }

    if (key == kKeyMenuBgDark) {
        auto cfg = LayerBackgroundManager::get().getConfig("menu");
        cfg.darkMode = value;
        LayerBackgroundManager::get().saveConfig("menu", cfg);
    } else if (key == kKeyBgAdaptive || key == kKeyCommentCards || key == kKeyTranslator) {
        Mod::get()->setSavedValue<bool>(key, value);
    } else if (key == kKeyLiquidGlass) {
        Mod::get()->setSavedValue<bool>(key, value);
        paimon::glass::GlassRuntime::get().reload();
    } else if (key == kKeyThreadImages) {
        if (Mod::get()->hasSetting(key)) Mod::get()->setSettingValue<bool>(key, value);
    } else if (Mod::get()->hasSetting(key)) {
        Mod::get()->setSettingValue<bool>(key, value);
    }
}

bool effectiveValue(std::string const& key, std::unordered_map<std::string, bool> const& pending) {
    if (auto it = pending.find(key); it != pending.end()) return it->second;
    return readOption(key);
}

bool isParentChainEnabled(mods::Module const& mod, std::unordered_map<std::string, bool> const& pending,
                          std::string& blockingName) {
    char const* parentId = mod.parent;
    for (int depth = 0; parentId && *parentId && depth < 8; ++depth) {
        auto const* parent = mods::find(parentId);
        if (!parent) break;
        if (!effectiveValue(parent->id, pending)) {
            blockingName = mods::localizedName(*parent);
            return false;
        }
        parentId = parent->parent;
    }
    return true;
}

// gold progress bar (track + fill) spanning the content width.
void addProgressBar(CCNode* parent, int current, int total, float y) {
    float const x = 22.f;
    float const w = kWidth - 44.f;
    float const frac = total > 0
        ? std::clamp(static_cast<float>(current) / static_cast<float>(total), 0.f, 1.f) : 0.f;
    auto* track = CCLayerColor::create({0, 0, 0, 110}, w, 6.f);
    track->ignoreAnchorPointForPosition(false);
    track->setAnchorPoint({0.f, 0.5f});
    track->setPosition({x, y});
    parent->addChild(track);
    if (frac > 0.f) {
        auto* fill = CCLayerColor::create({255, 210, 90, 255}, w * frac, 6.f);
        fill->ignoreAnchorPointForPosition(false);
        fill->setAnchorPoint({0.f, 0.5f});
        fill->setPosition({x, y});
        parent->addChild(fill);
    }
}

void addCounterLabel(CCNode* parent, std::string const& text, float x, float y) {
    auto* label = paimon::ui::makeTitle(text.c_str(), 220.f, 0.45f);
    if (!label) return;
    label->setAnchorPoint({0.f, 0.5f});
    label->setPosition({x, y});
    parent->addChild(label);
}

void addFooterDivider(CCNode* parent) {
    auto* divider = paimon::ui::makeDivider(kWidth - 44.f, paimon::ui::palette::gold, 80);
    if (!divider) return;
    divider->setPosition({kWidth / 2.f, 48.f});
    parent->addChild(divider);
}

CCMenuItemSpriteExtra* addFooterButton(CCMenu* menu, std::string const& label,
    paimon::ui::Btn skin, float x, std::function<void()> action) {
    auto* item = paimon::ui::makeButton(label.c_str(), std::move(action), skin, 126.f, 0.55f);
    if (!item) return nullptr;
    item->setPosition({x, 28.f});
    menu->addChild(item);
    return item;
}

} // namespace

bool isAccepted() {
    int cached = acceptedCache().load(std::memory_order_acquire);
    if (cached >= 0) return cached == 1;

    bool accepted = false;
    if (auto result = geode::utils::file::readString(paimon::paths::toSdkPath(welcomePath()))) {
        if (auto parsed = matjson::parse(result.unwrap())) {
            auto const& data = parsed.unwrap();
            accepted = data.isObject() && data.contains("accepted_terms_version") &&
                data["accepted_terms_version"].asInt().unwrapOr(0) == kTermsVersion;
        }
    }

    // only publish if nobody else did: finish() writing the file concurrently
    // must win over a stale "not accepted" read from an older worker.
    int expected = -1;
    acceptedCache().compare_exchange_strong(expected, accepted ? 1 : 0,
        std::memory_order_acq_rel, std::memory_order_acquire);
    return acceptedCache().load(std::memory_order_acquire) == 1;
}

WelcomePopup* WelcomePopup::create() {
    auto* popup = new WelcomePopup();
    if (popup && popup->init()) {
        popup->autorelease();
        return popup;
    }
    CC_SAFE_DELETE(popup);
    return nullptr;
}

bool WelcomePopup::init() {
    if (!PaimonPopup::init(kWidth, kHeight)) return false;
    m_content = CCNode::create();
    m_content->setContentSize({kWidth, kHeight});
    m_content->setPosition({0.f, 0.f});
    m_mainLayer->addChild(m_content);
    addCorners();
    addInfoButton(localized("Bienvenido a Paimbnails", "Welcome to Paimbnails"),
        localized("Este tutorial recorre <cy>todas las funciones</c> del mod organizadas por categoria para que puedas ver y configurar lo que quieras desde el inicio.\n"
                  "<cy>Saltar</c> avanza a la siguiente categoria sin aplicar cambios en la actual.\n"
                  "<cy>Saltar todo</c> omite el resto del tutorial y va directo a los terminos.\n"
                  "Al final se muestran los <cy>terminos</c>: aceptarlos es obligatorio para usar el mod.",
                  "This tutorial walks through <cy>every feature</c> in the mod by category so you can see and configure what you want from the start.\n"
                  "<cy>Skip</c> moves to the next category without applying changes in the current one.\n"
                  "<cy>Skip all</c> skips the rest of the tutorial and goes straight to the terms.\n"
                  "The <cy>terms</c> are shown at the end: accepting them is required to use the mod."));
    std::error_code ec;
    if (std::filesystem::exists(welcomePath(), ec)) {
        m_skippedTutorial = true;
        m_step = static_cast<int>(steps().size());
        showTerms();
    } else {
        showStep(false);
    }
    return true;
}

void WelcomePopup::selectLanguage(std::string const& language) {
    Localization::get().setLanguage(Localization::languageFromId(language));
    showStep(false);
}

void WelcomePopup::toggleOption(std::string const& key) {
    if (key == kModCrashReports && paimon::crash::isBetaBuild()) {
        return;
    }
    if (m_stepScroll && m_stepScroll->m_contentLayer) {
        m_savedScrollY = m_stepScroll->m_contentLayer->getPositionY();
        m_hasSavedScroll = true;
    }
    bool const next = !effectiveValue(key, m_pending);
    m_pending[key] = next;
    // Liquid Glass and Dynamic Ambient are mutually exclusive.
    if (next && key == kKeyLiquidGlass) {
        m_pending[kModDynamicAmbient] = false;
    } else if (next && key == kModDynamicAmbient) {
        m_pending[kKeyLiquidGlass] = false;
    }
    showStep(true);
}

void WelcomePopup::applyStep() {
    for (auto const& [key, value] : m_pending) {
        if (readOption(key) != value) writeOption(key, value);
    }
}

void WelcomePopup::nextStep() {
    ++m_step;
    m_pending.clear();
    m_hasSavedScroll = false;
    if (m_step >= static_cast<int>(steps().size())) showTerms();
    else showStep(false);
}

void WelcomePopup::prevStep() {
    if (m_step <= 0) return;
    --m_step;
    m_pending.clear();
    m_hasSavedScroll = false;
    showStep(false);
}

void WelcomePopup::skipStep() {
    m_pending.clear();
    nextStep();
}

void WelcomePopup::skipAll() {
    m_pending.clear();
    m_hasSavedScroll = false;
    m_skippedTutorial = true;
    m_step = static_cast<int>(steps().size());
    showTerms();
}

void WelcomePopup::showStep(bool preserveScroll) {
    m_stepScroll = nullptr;
    m_content->removeAllChildren();
    auto const& allSteps = steps();
    auto const& step = allSteps.at(m_step);
    setTitle(localized(step.titleEs, step.titleEn).c_str());

    float counterX = 22.f;
    if (m_step > 0) {
        auto* headerMenu = paimon::ui::makeZeroMenu();
        m_content->addChild(headerMenu, 5);
        if (auto* backBtn = paimon::ui::makeFrameButton("GJ_arrow_01_001.png", 0.42f, [this] { prevStep(); })) {
            backBtn->setPosition({29.f, kHeight - 48.f});
            headerMenu->addChild(backBtn);
            counterX = 44.f;
        }
    }

    addCounterLabel(m_content,
        fmt::format("{} {} / {}", localized("Paso", "Step"), m_step + 1, allSteps.size()),
        counterX, kHeight - 48.f);
    addProgressBar(m_content, m_step + 1, static_cast<int>(allSteps.size()), kHeight - 62.f);

    auto* hint = paimon::ui::makeText(localized(step.hintEs, step.hintEn).c_str(),
        kWidth - 44.f, 0.46f, paimon::ui::palette::muted);
    if (hint) {
        hint->setAnchorPoint({0.f, 1.f});
        hint->setPosition({22.f, kHeight - 70.f});
        m_content->addChild(hint);
    }

    // Quick editor shortcuts on Interface & Visuals step.
    if (step.section == mods::Section::Global) {
        auto* detailMenu = paimon::ui::makeZeroMenu();
        m_content->addChild(detailMenu, 5);
        auto* bgEditor = paimon::ui::makeButton(
            localized("Editor Fondos", "BG Editor").c_str(),
            [this] {
                applyStep();
                m_pending.clear();
                PaiConfigLayer::openOverlay();
            }, paimon::ui::Btn::Cyan, 96.f, 0.46f);
        if (bgEditor) {
#if defined(GEODE_IS_DESKTOP)
            bgEditor->setPosition({kWidth - 172.f, kHeight - 48.f});
#else
            bgEditor->setPosition({kWidth - 70.f, kHeight - 48.f});
#endif
            detailMenu->addChild(bgEditor);
        }
#if defined(GEODE_IS_DESKTOP)
        auto* cursorEditor = paimon::ui::makeButton(
            localized("Editor Cursor", "Cursor Editor").c_str(),
            [this] {
                applyStep();
                m_pending.clear();
                if (auto* popup = CursorConfigPopup::create()) popup->show();
            }, paimon::ui::Btn::Cyan, 96.f, 0.46f);
        if (cursorEditor) {
            cursorEditor->setPosition({kWidth - 70.f, kHeight - 48.f});
            detailMenu->addChild(cursorEditor);
        }
#endif
    }

    constexpr float panelW = kWidth - 36.f;
    constexpr float panelH = 154.f;

    if (step.isWelcome) {
        auto* panel = paimon::ui::makePanel({panelW, panelH},
            localized("Idioma y recorrido completo", "Language & full tour").c_str());
        panel->setPosition({18.f, 54.f});
        m_content->addChild(panel);
        if (!preserveScroll) paimon::ui::animateIn(panel);

        size_t const totalFeatures = countAllFeatures();
        size_t const totalCategories = allSteps.size() - 1;
        auto const introText = spanish()
            ? fmt::format("Descubre y configura las {} funciones de Paimbnails repartidas en {} categorias. Puedes revisarlas paso a paso o cambiarlas luego en el Paimon Hub.",
                          totalFeatures, totalCategories)
            : fmt::format("Discover and configure all {} Paimbnails features across {} categories. You can review them step by step or change them later in the Paimon Hub.",
                          totalFeatures, totalCategories);
        if (auto* intro = SimpleTextArea::create(introText, "chatFont.fnt", 0.48f, panelW - 24.f)) {
            intro->setAlignment(kCCTextAlignmentCenter);
            intro->setAnchorPoint({0.5f, 1.f});
            intro->setPosition({panelW / 2.f, panelH - paimon::ui::kPanelHeader - 6.f});
            panel->addChild(intro);
        }

        auto* menu = paimon::ui::makeZeroMenu();
        panel->addChild(menu);
        for (int i = 0; i < 2; ++i) {
            std::string language = i == 0 ? "spanish" : "english";
            std::string label = Localization::languageDisplayName(Localization::languageFromId(language));
            bool selected = Localization::get().getCurrentLanguageId() == language;
            auto* item = paimon::ui::makeButton("",
                [this, language] { selectLanguage(language); },
                selected ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray, 150.f, 0.58f);
            if (!item) continue;
            auto* face = item->getNormalImage();
            auto* caption = paimon::ui::createUnicodeLabel(label + (selected ? "  OK" : ""), "goldFont.fnt");
            if (caption) {
                caption->setLimitLabelWidth(face->getContentWidth() - 14.f, .78f, .4f);
                caption->setPosition(face->getContentSize() / 2.f);
                face->addChild(caption, 2);
            }
            item->setPosition({panelW / 2.f + (i == 0 ? -84.f : 84.f), 54.f});
            menu->addChild(item);
        }

        auto* legend = paimon::ui::makeText(
            localized("Saltar: pasa al siguiente paso  |  Saltar todo: va directo a terminos",
                      "Skip: moves to the next step  |  Skip all: goes straight to terms").c_str(),
            panelW - 20.f, 0.42f, paimon::ui::palette::dim, kCCTextAlignmentCenter);
        if (legend) {
            legend->setAnchorPoint({0.5f, 0.5f});
            legend->setPosition({panelW / 2.f, 18.f});
            panel->addChild(legend);
        }
    } else if (step.section.has_value()) {
        auto items = buildSectionItems(*step.section);
        auto panelTitle = spanish()
            ? fmt::format("Funciones ({})", items.size())
            : fmt::format("Features ({})", items.size());
        auto* panel = paimon::ui::makePanel({panelW, panelH}, panelTitle.c_str());
        panel->setPosition({18.f, 54.f});
        m_content->addChild(panel);
        if (!preserveScroll) paimon::ui::animateIn(panel);

        float const scrollW = panelW - 16.f;
        float const scrollH = panelH - paimon::ui::kPanelHeader - 14.f;
        auto* scroll = ScrollLayer::create({scrollW, scrollH});
        if (scroll) {
            scroll->setAnchorPoint({0.f, 0.f});
            scroll->setPosition({8.f, 7.f});
            panel->addChild(scroll);
            m_stepScroll = scroll;

            constexpr float kGroupH = 19.f;
            constexpr float kTopPad = 4.f;
            constexpr float kBottomPad = 6.f;

            struct BuiltRow {
                bool isGroupHeader = false;
                std::string groupName;
                FeatureItem const* item = nullptr;
                SimpleTextArea* descArea = nullptr;
                float height = 0.f;
                float indent = 0.f;
                bool available = true;
                bool lockedBeta = false;
                bool value = false;
                std::string blockingName;
            };

            std::vector<BuiltRow> rows;
            rows.reserve(items.size() + 8);
            std::string lastGroup;
            float totalH = kTopPad + kBottomPad;

            for (auto const& item : items) {
                if (!item.group.empty() && item.group != lastGroup) {
                    BuiltRow header;
                    header.isGroupHeader = true;
                    header.groupName = item.group;
                    header.height = kGroupH;
                    totalH += kGroupH;
                    rows.push_back(std::move(header));
                    lastGroup = item.group;
                }

                BuiltRow row;
                row.item = &item;
                row.indent = item.parentKey.empty() ? 0.f : 10.f;
                if (item.kind == ItemKind::Module && item.mod) {
                    row.value = effectiveValue(item.key, m_pending);
                    row.available = isParentChainEnabled(*item.mod, m_pending, row.blockingName);
                    row.lockedBeta = (item.key == kModCrashReports && paimon::crash::isBetaBuild());
                } else if (item.kind == ItemKind::CustomToggle) {
                    row.value = effectiveValue(item.key, m_pending);
                    row.available = true;
                }

                std::string descText = item.detail;
                if (!row.available && !row.blockingName.empty()) {
                    descText = spanish()
                        ? fmt::format("Requiere activar: {}. {}", row.blockingName, item.detail)
                        : fmt::format("Requires: {}. {}", row.blockingName, item.detail);
                } else if (row.lockedBeta) {
                    descText = spanish()
                        ? fmt::format("Obligatorio en beta. {}", item.detail)
                        : fmt::format("Required in beta builds. {}", item.detail);
                }

                float const rightReserve = item.kind == ItemKind::Showcase ? 64.f : 48.f;
                float const descW = std::max(140.f, scrollW - 14.f - row.indent - rightReserve);
                row.descArea = SimpleTextArea::create(descText, "chatFont.fnt", 0.40f, descW);
                float const descH = row.descArea ? row.descArea->getContentSize().height : 12.f;
                row.height = std::max(38.f, 20.f + descH + 7.f);
                totalH += row.height;
                rows.push_back(std::move(row));
            }

            float const contentH = std::max(scrollH, totalH);
            scroll->m_contentLayer->setContentSize({scrollW, contentH});
            auto* menu = paimon::ui::makeZeroMenu();
            scroll->m_contentLayer->addChild(menu, 3);

            float y = contentH - kTopPad;
            bool firstItemInGroup = true;
            for (auto const& row : rows) {
                if (row.isGroupHeader) {
                    float const midY = y - kGroupH / 2.f;
                    auto* tick = CCLayerColor::create({255, 210, 90, 220}, 3.f, 9.f);
                    tick->setPosition({4.f, midY - 4.5f});
                    scroll->m_contentLayer->addChild(tick, 2);

                    auto* grpLabel = paimon::ui::makeTitle(row.groupName.c_str(), scrollW - 20.f, 0.36f);
                    if (grpLabel) {
                        grpLabel->setAnchorPoint({0.f, 0.5f});
                        grpLabel->setPosition({11.f, midY});
                        scroll->m_contentLayer->addChild(grpLabel, 2);
                    }
                    auto* line = paimon::ui::makeDivider(scrollW - 8.f, paimon::ui::palette::gold, 55);
                    if (line) {
                        line->setPosition({scrollW / 2.f, y - kGroupH + 1.f});
                        scroll->m_contentLayer->addChild(line, 1);
                    }
                    y -= kGroupH;
                    firstItemInGroup = true;
                    continue;
                }

                if (!firstItemInGroup) {
                    auto* divider = paimon::ui::makeDivider(scrollW - 16.f - row.indent, paimon::ui::palette::gold, 38);
                    if (divider) {
                        divider->setPosition({scrollW / 2.f + row.indent / 2.f, y});
                        scroll->m_contentLayer->addChild(divider, 1);
                    }
                }
                firstItemInGroup = false;

                auto const& item = *row.item;
                float const x = 8.f + row.indent;
                float const rightReserve = item.kind == ItemKind::Showcase ? 64.f : 48.f;
                float const titleW = std::max(120.f, scrollW - x - rightReserve - 4.f);

                if (auto* title = CCLabelBMFont::create(item.title.c_str(), "goldFont.fnt")) {
                    title->setAnchorPoint({0.f, 1.f});
                    title->limitLabelWidth(titleW, 0.48f, 0.24f);
                    if (!row.available) title->setOpacity(150);
                    title->setPosition({x, y - 3.f});
                    scroll->m_contentLayer->addChild(title, 2);
                }

                if (row.descArea) {
                    row.descArea->setAnchorPoint({0.f, 1.f});
                    row.descArea->setPosition({x, y - 18.f});
                    if (!row.available) row.descArea->setColor({255, 175, 130, 230});
                    scroll->m_contentLayer->addChild(row.descArea, 2);
                }

                float const midY = y - row.height / 2.f;
                if (item.kind == ItemKind::Showcase) {
                    auto* badge = CCLabelBMFont::create(localized("Incluido", "Included").c_str(), "bigFont.fnt");
                    if (badge) {
                        badge->setAnchorPoint({1.f, 0.5f});
                        badge->limitLabelWidth(56.f, 0.28f, 0.14f);
                        badge->setColor(paimon::ui::palette::info);
                        badge->setPosition({scrollW - 8.f, midY});
                        scroll->m_contentLayer->addChild(badge, 2);
                    }
                } else {
                    auto* toggler = paimon::ui::makeToggle(row.value,
                        [this, key = item.key](bool) { toggleOption(key); }, 0.65f);
                    if (toggler) {
                        toggler->setPosition({scrollW - 24.f, midY});
                        if (!row.available || row.lockedBeta) {
                            toggler->setEnabled(false);
                            toggler->setOpacity(110);
                        }
                        menu->addChild(toggler);
                    }
                }

                y -= row.height;
            }

            if (preserveScroll && m_hasSavedScroll) {
                float const minY = std::min(0.f, scrollH - contentH);
                scroll->m_contentLayer->setPositionY(std::clamp(m_savedScrollY, minY, 0.f));
            } else {
                scroll->moveToTop();
            }
        }
    }

    addFooterDivider(m_content);
    auto* footer = paimon::ui::makeZeroMenu();
    m_content->addChild(footer, 5);
    addFooterButton(footer, localized("Saltar todo", "Skip all"), paimon::ui::Btn::Gray, 84.f,
        [this] { skipAll(); });
    addFooterButton(footer, localized("Saltar", "Skip"), paimon::ui::Btn::Gray, kWidth / 2.f,
        [this] { skipStep(); });
    addFooterButton(footer, localized("Continuar", "Continue"), paimon::ui::Btn::Green, kWidth - 84.f,
        [this] { applyStep(); nextStep(); });
}

void WelcomePopup::showTerms() {
    m_stepScroll = nullptr;
    m_content->removeAllChildren();
    auto const& page = termsPages().at(m_termsPage);
    setTitle(localized("Terminos y condiciones", "Terms and conditions").c_str());

    addCounterLabel(m_content,
        fmt::format("{} {} / {}", localized("Pagina", "Page"), m_termsPage + 1, termsPages().size()),
        22.f, kHeight - 48.f);
    addProgressBar(m_content, m_termsPage + 1, static_cast<int>(termsPages().size()), kHeight - 62.f);

    constexpr float panelW = kWidth - 36.f;
    constexpr float panelH = 178.f;
    auto* panel = paimon::ui::makePanel({panelW, panelH},
        localized(page.titleEs, page.titleEn).c_str());
    panel->setPosition({18.f, 54.f});
    m_content->addChild(panel);
    paimon::ui::animateIn(panel);

    float const scrollW = panelW - 16.f;
    float const scrollH = panelH - paimon::ui::kPanelHeader - 14.f;
    auto* scroll = ScrollLayer::create({scrollW, scrollH});
    if (scroll) {
        scroll->setAnchorPoint({0.f, 0.f});
        scroll->setPosition({8.f, 7.f});
        panel->addChild(scroll);
        auto* body = SimpleTextArea::create(localized(page.bodyEs, page.bodyEn), "chatFont.fnt", 0.52f, scrollW - 18.f);
        if (body) {
            float contentHeight = std::max(scrollH, body->getContentSize().height + 16.f);
            scroll->m_contentLayer->setContentSize({scrollW, contentHeight});
            body->setAnchorPoint({0.f, 1.f});
            body->setPosition({9.f, contentHeight - 6.f});
            scroll->m_contentLayer->addChild(body);
            scroll->moveToTop();
        }
    }

    addFooterDivider(m_content);
    auto* footer = paimon::ui::makeZeroMenu();
    m_content->addChild(footer, 5);
    addFooterButton(footer, localized("Rechazar", "Decline"), paimon::ui::Btn::Red, 84.f,
        [this] { onClose(nullptr); });
    if (m_termsPage > 0) {
        addFooterButton(footer, localized("Anterior", "Previous"), paimon::ui::Btn::Gray, kWidth / 2.f,
            [this] { --m_termsPage; showTerms(); });
    }
    bool const lastPage = m_termsPage + 1 == static_cast<int>(termsPages().size());
    addFooterButton(footer, lastPage ? localized("Acepto", "I accept") : localized("Siguiente", "Next"),
        paimon::ui::Btn::Green, kWidth - 84.f, [this, lastPage] {
            if (lastPage) finish();
            else { ++m_termsPage; showTerms(); }
        });
}

void WelcomePopup::finish() {
    auto data = matjson::makeObject({
        {"version", 1},
        {"accepted_terms_version", kTermsVersion},
        {"accepted_at", static_cast<int64_t>(std::time(nullptr))},
        {"language", Localization::get().getCurrentLanguageId()},
        {"tutorial_skipped", m_skippedTutorial},
    });
    auto result = geode::utils::file::writeStringSafe(paimon::paths::toSdkPath(welcomePath()), data.dump());
    if (!result) {
        Notification::create(localized("No se pudo guardar welcome.json", "Could not save welcome.json"),
            NotificationIcon::Error)->show();
        return;
    }
    setAcceptedCache(true);
    onClose(nullptr);
    if (paimon::ban::runStartupBanGate()) return;
    paimon::discord::DiscordPresenceManager::get().resumeAfterConsent();
    paimon::thumbalerts::NewThumbWatcher::get().pollNow();
    paimon::thumbalerts::ThumbFeedSocket::get().resumeAfterConsent();
    paimon::status::UserStatusService::get().ensureStarted();
    paimon::modauth::verifyStartupAccount(true);
    paimon::updates::UpdateChecker::get().checkAsync();
    paimon::crash::reportPendingCrashes();
}

}
