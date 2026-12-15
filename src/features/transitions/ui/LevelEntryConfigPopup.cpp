#include "LevelEntryConfigPopup.hpp"

#include "../../../ui/PaiConfigKit.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../services/LevelEntryEffects.hpp"

#include <fmt/format.h>

#include <utility>

using namespace cocos2d;
using namespace geode::prelude;

namespace {

namespace kit = paimon::configkit;
using paimon::loc::tx;

int styleIndex(paimon::transitions::LevelEntryStyle style) {
    auto const& styles = paimon::transitions::levelEntryStyles();
    for (size_t i = 0; i < styles.size(); ++i) {
        if (styles[i] == style) return static_cast<int>(i);
    }
    return 0;
}

int exitModeIndex(paimon::transitions::LevelExitMode mode) {
    auto const& modes = paimon::transitions::levelExitModes();
    for (size_t i = 0; i < modes.size(); ++i) {
        if (modes[i] == mode) return static_cast<int>(i);
    }
    return 0;
}

} // namespace

namespace paimon::transitions {

LevelEntryConfigPopup* LevelEntryConfigPopup::create() {
    auto* ret = new LevelEntryConfigPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool LevelEntryConfigPopup::init() {
    if (!PaimonPopup::init(420.f, 300.f)) return false;
    setTitle("Smooth Level Transitions+");
    addInfoButton("Smooth Level Transitions+",
        tx("Coreografia la entrada y la salida de los niveles manteniendo ambas escenas vivas.\n\n"
           "Ajusta la <cy>curva</c>, la <cy>duracion</c> y que capas se animan. Todo se guarda al instante.",
           "Choreographs level entry and exit while keeping both scenes alive.\n\n"
           "Adjust the <cy>easing curve</c>, <cy>duration</c>, and which layers animate. Everything saves instantly."));
    addCorners();
    paimon::markDynamicPopup(this);
    rebuild();
    return true;
}

void LevelEntryConfigPopup::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }

    auto config = getLevelEntryEffectsConfig();

    // every row edits the stored config the same way: load, set one field, save.
    auto setFlag = [](bool LevelEntryEffectsConfig::* field, bool value) {
        auto next = getLevelEntryEffectsConfig();
        next.*field = value;
        saveLevelEntryEffectsConfig(next);
    };
    auto setFloat = [](float LevelEntryEffectsConfig::* field, double value) {
        auto next = getLevelEntryEffectsConfig();
        next.*field = static_cast<float>(value);
        saveLevelEntryEffectsConfig(next);
    };
    auto pickEnum = [](auto const& options, int index, auto field) {
        if (index < 0 || index >= static_cast<int>(options.size())) return;
        auto next = getLevelEntryEffectsConfig();
        next.*field = options[static_cast<size_t>(index)];
        saveLevelEntryEffectsConfig(next);
    };

    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 44.f;
    float innerW = kit::cardInnerWidth(scrollW);

    std::vector<std::string> styleNames;
    for (auto style : levelEntryStyles()) {
        styleNames.push_back(levelEntryStyleName(style));
    }
    auto exitStyleNames = styleNames;
    std::vector<std::string> exitModeNames;
    for (auto mode : levelExitModes()) {
        exitModeNames.push_back(levelExitModeName(mode));
    }

    std::vector<CCNode*> items;
    items.push_back(kit::makeHeroToggle(
        scrollW,
        tx("Transicion real al nivel", "Live level transition"),
        tx("Mantiene ambas escenas vivas y coreografia el nivel antes de empezar.",
           "Keeps both scenes alive and choreographs the level before gameplay starts."),
        config.enabled,
        [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::enabled, value); }
    ));

    items.push_back(kit::makeCard(scrollW, tx("Movimiento", "Motion"), {255, 202, 105}, {
        kit::makeSelectRow(
            innerW,
            tx("Curva de entrada", "Entry curve"),
            tx("Smooth+ es fiel al mod original, con una llegada mas limpia.",
               "Smooth+ stays faithful to the original mod with a cleaner settle."),
            std::move(styleNames),
            styleIndex(config.style),
            [pickEnum](int index) { pickEnum(levelEntryStyles(), index, &LevelEntryEffectsConfig::style); }
        ),
        kit::makeSliderRow(
            innerW,
            tx("Duracion", "Duration"),
            tx("Un segundo reproduce el ritmo del original.",
               "One second matches the pacing of the original mod."),
            config.duration, .35, 1.8,
            [](double value) { return fmt::format("{:.2f}s", value); },
            [setFloat](double value) { setFloat(&LevelEntryEffectsConfig::duration, value); }
        ),
        kit::makeSliderRow(
            innerW,
            tx("Intensidad", "Intensity"),
            tx("Ajusta distancias, giro y profundidad sin cambiar la duracion.",
               "Scales distances, rotation, and depth without changing duration."),
            config.intensity, .25, 1.5,
            [](double value) { return fmt::format("x{:.2f}", value); },
            [setFloat](double value) { setFloat(&LevelEntryEffectsConfig::intensity, value); }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Cascada de objetos", "Object stagger"),
            tx("Escalona los bloques visibles de izquierda a derecha.",
               "Staggers visible blocks from left to right."),
            config.staggerObjects,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::staggerObjects, value); }
        ),
    }));

    items.push_back(kit::makeCard(scrollW, tx("Salida del nivel", "Level exit"), {255, 155, 130}, {
        kit::makeSelectRow(
            innerW,
            tx("Al salir", "On exit"),
            tx("Puede invertir la entrada o usar una personalidad independiente.",
               "Can reverse the entry or use a separate style."),
            std::move(exitModeNames),
            exitModeIndex(config.exitMode),
            [pickEnum](int index) { pickEnum(levelExitModes(), index, &LevelEntryEffectsConfig::exitMode); }
        ),
        kit::makeSelectRow(
            innerW,
            tx("Estilo diferente", "Separate style"),
            tx("Se usa cuando Al salir esta en Estilo diferente.",
               "Used when On exit is set to Separate style."),
            std::move(exitStyleNames),
            styleIndex(config.exitStyle),
            [pickEnum](int index) { pickEnum(levelEntryStyles(), index, &LevelEntryEffectsConfig::exitStyle); }
        ),
        kit::makeSliderRow(
            innerW,
            tx("Duracion de salida", "Exit duration"),
            tx("Solo afecta al estilo diferente.", "Only affects Separate style."),
            config.exitDuration, .25, 1.8,
            [](double value) { return fmt::format("{:.2f}s", value); },
            [setFloat](double value) { setFloat(&LevelEntryEffectsConfig::exitDuration, value); }
        ),
        kit::makeSliderRow(
            innerW,
            tx("Intensidad de salida", "Exit intensity"),
            tx("Solo afecta al estilo diferente.", "Only affects Separate style."),
            config.exitIntensity, .25, 1.5,
            [](double value) { return fmt::format("x{:.2f}", value); },
            [setFloat](double value) { setFloat(&LevelEntryEffectsConfig::exitIntensity, value); }
        ),
    }));

    items.push_back(kit::makeCard(scrollW, tx("Escena", "Scene"), {115, 215, 255}, {
        kit::makeToggleRow(
            innerW,
            tx("Pantalla anterior", "Previous screen"),
            tx("Saca controles y decoraciones al entrar, y recibe el pause y la pagina de destino al salir.",
               "Slides out controls and decor on entry, and receives pause and the target page on exit."),
            config.animatePage,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::animatePage, value); }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Fondo", "Background"),
            tx("Revela el fondo durante la segunda mitad.",
               "Reveals the background during the second half."),
            config.animateBackground,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::animateBackground, value); }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Suelos opuestos", "Opposing grounds"),
            tx("Los dos suelos entran desde direcciones contrarias.",
               "Both grounds enter from opposite directions."),
            config.animateGround,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::animateGround, value); }
        ),
        kit::makeToggleRow(
            innerW,
            "Middleground",
            tx("Trae la decoracion intermedia desde la derecha.",
               "Brings the middleground decoration in from the right."),
            config.animateMiddleground,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::animateMiddleground, value); }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Gradientes", "Gradients"),
            tx("Hace aparecer gradualmente los gradientes del nivel.",
               "Gradually fades in the level gradients."),
            config.animateGradients,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::animateGradients, value); }
        ),
    }));

    items.push_back(kit::makeCard(scrollW, tx("Gameplay congelado", "Frozen gameplay"), {170, 235, 155}, {
        kit::makeToggleRow(
            innerW,
            "HUD",
            tx("Escala controles y desliza intento, progreso e informacion.",
               "Scales controls and slides in attempt, progress, and info."),
            config.animateHud,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::animateHud, value); }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Jugador", "Player"),
            tx("El icono entra desde fuera de pantalla segun su modo.",
               "The icon enters from offscreen based on its gamemode."),
            config.animatePlayer,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::animatePlayer, value); }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Objetos visibles", "Visible objects"),
            tx("Bloques activos suben, giran, escalan y recuperan su opacidad.",
               "Active blocks rise, rotate, scale, and fade in."),
            config.animateObjects,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::animateObjects, value); }
        ),
        kit::makeToggleRow(
            innerW,
            tx("Movimiento reducido", "Reduced motion"),
            tx("Respeta el ajuste global y deja solo un revelado corto.",
               "Respects the global setting and leaves only a brief fade."),
            config.respectReducedMotion,
            [setFlag](bool value) { setFlag(&LevelEntryEffectsConfig::respectReducedMotion, value); }
        ),
    }));

    items.push_back(kit::makeHint(
        scrollW,
        tx("La entrada mantiene la fisica detenida hasta terminar. Reflejar entrada reproduce la misma "
           "personalidad en sentido inverso al abandonar el nivel: el pause o la pantalla de final se "
           "despiden con el nivel y la pagina de destino se arma detras. Al desactivar la coreografia, "
           "vuelve a usarse el tipo de transicion seleccionado en la pantalla anterior.",
           "Entry pauses physics until finished. Match entry plays the same style in reverse when "
           "leaving the level: pause or the end screen exits with the level while the target page "
           "assembles behind it. Turning choreography off restores the transition selected on the previous screen.")
    ));

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    m_scroll->setPosition({12.f, 8.f});
    m_mainLayer->addChild(m_scroll);
}

} // namespace paimon::transitions
