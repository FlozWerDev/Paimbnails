#include "SmoothUIConfigPopup.hpp"
#include "PaiConfigKit.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "PaimonUI.hpp"
#include "../features/transitions/services/TransitionManager.hpp"
#include "../features/transitions/ui/TransitionConfigPopup.hpp"
#include "../features/transitions/ui/DynamicTransitionConfigPopup.hpp"
#include "../platform/PaimSettings.hpp"
#include "../utils/Localization.hpp"

#include <Geode/Geode.hpp>
#include <fmt/format.h>
#include <algorithm>

using namespace cocos2d;
using namespace geode::prelude;

namespace {
namespace kit = paimon::configkit;
using paimon::loc::tx;

template<typename T>
T gset(const char* key) { return paimon::platform::gset<T>(key); }

template<typename T>
void sset(const char* key, T val) { paimon::platform::sset<T>(key, val); }

template<typename T>
T gsaved(const char* key, T def) { return paimon::platform::gsaved<T>(key, def); }

template<typename T>
void ssaved(const char* key, T val) { paimon::platform::ssaved<T>(key, val); }

std::vector<std::string> const kPresetIds = {
    "balanced", "subtle", "silky", "bouncy", "cinematic", "off"
};
std::vector<std::string> const& presetNames() {
    static std::vector<std::string> const esNames = {
        "Equilibrado", "Sutil", "Sedoso", "Con rebote", "Cinematico", "Apagado"
    };
    static std::vector<std::string> const enNames = {
        "Balanced", "Subtle", "Silky", "Bouncy", "Cinematic", "Off"
    };
    return paimon::loc::isSpanish() ? esNames : enNames;
}

int presetIndexFromId(std::string const& id) {
    for (size_t i = 0; i < kPresetIds.size(); ++i) {
        if (kPresetIds[i] == id) return static_cast<int>(i);
    }
    return 0;
}

int popupStyleIndex(std::string const& id) {
    auto const& styles = paimon::ui::popupStyles();
    for (size_t i = 0; i < styles.size(); ++i) {
        if (styles[i] == id) return static_cast<int>(i);
    }
    return 0;
}

} // namespace

namespace paimon::ui {

void setGlobalTransitionDuration(float duration) {
    auto& tm = TransitionManager::get();
    tm.loadConfig();
    auto cfg = tm.getGlobalConfig();
    cfg.duration = std::clamp(duration, 0.05f, 3.0f);
    tm.setGlobalConfig(cfg);
    tm.saveConfig();
}

void applySmoothUIPreset(std::string const& preset) {
    ssaved<std::string>("smooth-ui-preset", preset);

    auto setBase = [](bool enabled, float globalSpeed, float strength) {
        sset<bool>("smooth-ui-enabled", enabled);
        ssaved<double>("smooth-ui-global-speed", globalSpeed);
        ssaved<double>("smooth-ui-motion-strength", strength);
        ssaved<bool>("smooth-ui-animate-buttons", enabled);
        ssaved<std::string>("smooth-ui-button-scope", enabled ? "all" : "off");
        ssaved<bool>("smooth-ui-reduced-motion", !enabled);
    };

    if (preset == "off") {
        setBase(false, 1.0f, 0.0f);
        sset<bool>("dynamic-popup-enabled", false);
        sset<bool>("dynamic-exit-enabled", false);
        sset<bool>("dynamic-transition-enabled", false);
#if defined(GEODE_IS_DESKTOP)
        sset<bool>("smooth-scroll", false);
#endif
        ssaved<bool>("popup-blur-show-placeholder", true);
        TransitionManager::get().setEnabled(false);
        TransitionManager::get().saveConfig();
        return;
    }

    sset<bool>("dynamic-popup-enabled", true);
    sset<bool>("dynamic-exit-enabled", true);
    sset<bool>("dynamic-transition-enabled", true);
#if defined(GEODE_IS_DESKTOP)
    sset<bool>("smooth-scroll", true);
#endif
    ssaved<bool>("popup-blur-show-placeholder", true);

    // every non-off preset writes the same nine keys; only the values differ.
    struct SmoothPreset {
        char const* id; // nullptr: fallback for unknown preset names
        float globalSpeed;
        float strength;
        char const* popupStyle;
        double popupSpeed;
        double exitSpeed;
        double blurFade;
        double scrollSmoothness;
        double scrollSensitivity;
        double pressScale;
        bool releaseBounce;
        float transitionDuration;
        bool enableTransitionManager; // only cinematic pokes the manager directly
    };
    constexpr SmoothPreset kPresets[] = {
        {"subtle",    1.25f, 0.65f, "zoom-fade",    1.35, 1.45, 0.12, 0.75, 1.55, 0.97, false, 0.25f, false},
        {"silky",     0.88f, 1.15f, "paimonUI",     0.88, 0.95, 0.24, 1.85, 2.0,  0.93, true,  0.48f, false},
        {"bouncy",    0.95f, 1.25f, "jelly",        0.90, 1.05, 0.18, 1.35, 2.15, 0.90, true,  0.40f, false},
        {"cinematic", 0.72f, 1.35f, "elastic-drop", 0.78, 0.85, 0.32, 2.2,  1.8,  0.92, true,  0.65f, true},
    };
    constexpr SmoothPreset kDefaultPreset{
        nullptr, 1.0f, 1.0f, "paimonUI", 1.0, 1.0, 0.18, 1.0, 2.0, 0.94, true, 0.35f, false};

    SmoothPreset const* chosen = &kDefaultPreset;
    for (auto const& candidate : kPresets) {
        if (preset == candidate.id) {
            chosen = &candidate;
            break;
        }
    }

    setBase(true, chosen->globalSpeed, chosen->strength);
    ssaved<std::string>("dynamic-popup-style", chosen->popupStyle);
    ssaved<double>("dynamic-popup-speed", chosen->popupSpeed);
    ssaved<double>("dynamic-exit-speed", chosen->exitSpeed);
    ssaved<double>("popup-blur-fade-duration", chosen->blurFade);
    ssaved<double>("smooth-scroll-smoothness", chosen->scrollSmoothness);
    ssaved<double>("smooth-scroll-sensitivity", chosen->scrollSensitivity);
    ssaved<double>("smooth-ui-button-press-scale", chosen->pressScale);
    ssaved<bool>("smooth-ui-button-release-bounce", chosen->releaseBounce);
    if (chosen->enableTransitionManager) TransitionManager::get().setEnabled(true);
    setGlobalTransitionDuration(chosen->transitionDuration);
}

SmoothUIConfigPopup* SmoothUIConfigPopup::create() {
    auto* ret = new SmoothUIConfigPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool SmoothUIConfigPopup::init() {
    if (!PaimonPopup::init(420.f, 300.f)) return false;
    this->setTitle("Smooth UI");
    this->addInfoButton("Smooth UI",
        tx(
            "Controla el movimiento de toda la interfaz del mod.\n\n"
            "Elige un <cg>preset</c> para ajustar todo de golpe, o entra en "
            "<cy>Avanzado</c> para afinar popups, botones, scroll y blur por separado.\n\n"
            "<co>Reducir movimiento</c> minimiza animaciones si te marean.",
            "Controls the motion of the entire mod interface.\n\n"
            "Pick a <cg>preset</c> to adjust everything at once, or open "
            "<cy>Advanced</c> to fine-tune popups, buttons, scroll, and blur separately.\n\n"
            "<co>Reduce motion</c> minimizes animations if they cause motion sickness."
        ));

    rebuild();
    return true;
}

void SmoothUIConfigPopup::scheduleRebuild() {
    if (paimon::isRuntimeShuttingDown()) return;
// the triggering control still lives in the current scroll, so rebuild next frame.
    geode::Ref<SmoothUIConfigPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (self->getParent()) self->rebuild();
    });
}

void SmoothUIConfigPopup::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }

    TransitionManager::get().loadConfig();

    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 44.f;
    float innerW = kit::cardInnerWidth(scrollW);

    auto fmtTimes = [](double v) { return fmt::format("x{:.2f}", v); };
    auto fmtPlain = [](double v) { return fmt::format("{:.2f}", v); };
    auto fmtSecs  = [](double v) { return fmt::format("{:.2f}s", v); };

    auto* hero = kit::makeHeroToggle(scrollW,
        tx("Animaciones suaves", "Smooth animations"),
        tx("Popups, botones y scroll con movimiento fluido.", "Fluid motion for popups, buttons, and scroll."),
        gset<bool>("smooth-ui-enabled"),
        [](bool v) { sset<bool>("smooth-ui-enabled", v); });

    auto* presetCard = kit::makeCard(scrollW, tx("Preset rapido", "Quick preset"), {255, 200, 100}, {
        kit::makeSelectRow(innerW,
            tx("Estilo general", "Overall style"),
            tx("Ajusta todo de golpe. Luego puedes afinar en Avanzado.", "Adjusts everything at once. You can fine-tune in Advanced later."),
            presetNames(),
            presetIndexFromId(gsaved<std::string>("smooth-ui-preset", "balanced")),
            [this](int idx) {
                if (idx >= 0 && idx < static_cast<int>(kPresetIds.size())) {
                    applySmoothUIPreset(kPresetIds[static_cast<size_t>(idx)]);
                    scheduleRebuild();
                }
            }),
    });

    auto* tabs = kit::makeTabBar(scrollW, {tx("Basico", "Basic"), tx("Avanzado", "Advanced")}, m_tab,
        [this](int i) {
            m_tab = i;
            scheduleRebuild();
        });

    std::vector<CCNode*> items = {hero, presetCard, tabs};
    items.push_back(kit::makeCard(scrollW, "Dynamic Transition", {115, 210, 255}, {
        kit::makeToggleRow(innerW,
            tx("Abrir layers como apps", "Open layers like apps"),
            tx("El layer se expande desde el boton pulsado.", "The layer expands from the pressed button."),
            gset<bool>("dynamic-transition-enabled"),
            [](bool value) { sset<bool>("dynamic-transition-enabled", value); }),
        kit::makeButtonRow(innerW,
            tx("Configuracion y vista previa", "Settings and preview"),
            tx("Estilo, curvas, duracion, fondo y regreso.", "Style, curves, duration, backdrop, and return."),
            tx("Configurar", "Configure"), [] {
                if (auto* popup = paimon::transitions::dynamic::DynamicTransitionConfigPopup::create()) popup->show();
            }),
    }));

    if (m_tab == 0) {
        items.push_back(kit::makeCard(scrollW, tx("Lo esencial", "Essentials"), {120, 210, 255}, {
            kit::makeSliderRow(innerW,
                tx("Velocidad general", "Global speed"),
                tx("Mas alto = animaciones mas rapidas.", "Higher = faster animations."),
                gsaved<double>("smooth-ui-global-speed", 1.0), 0.35, 2.5, fmtTimes,
                [](double v) { ssaved<double>("smooth-ui-global-speed", v); }),
            kit::makeSliderRow(innerW,
                tx("Fuerza del movimiento", "Motion strength"),
                tx("Cuanto se nota cada animacion.", "How pronounced each animation feels."),
                gsaved<double>("smooth-ui-motion-strength", 1.0), 0.0, 2.0, fmtPlain,
                [](double v) { ssaved<double>("smooth-ui-motion-strength", v); }),
            kit::makeToggleRow(innerW,
                tx("Reducir movimiento", "Reduce motion"),
                tx("Minimiza las animaciones si te distraen o marean.", "Minimizes animations if they distract or cause motion sickness."),
                gsaved<bool>("smooth-ui-reduced-motion", false),
                [](bool v) { ssaved<bool>("smooth-ui-reduced-motion", v); }),
        }));
        items.push_back(kit::makeHint(scrollW,
            tx("Con el preset y estos tres ajustes basta para la mayoria. "
               "En Avanzado puedes afinar popups, botones, scroll y blur.",
               "The preset and these three settings are enough for most users. "
               "In Advanced you can fine-tune popups, buttons, scroll, and blur.")));
    } else {
        items.push_back(kit::makeCard(scrollW, "Popups", {120, 210, 255}, {
            kit::makeToggleRow(innerW,
                tx("Animar al abrir", "Animate on open"),
                tx("Los popups entran con animacion.", "Popups animate in when opening."),
                gset<bool>("dynamic-popup-enabled"),
                [](bool v) { sset<bool>("dynamic-popup-enabled", v); }),
            kit::makeSelectRow(innerW,
                tx("Estilo de entrada", "Entry style"),
                tx("Como aparece cada popup.", "How each popup appears."),
                paimon::ui::popupStyles(),
                popupStyleIndex(gsaved<std::string>("dynamic-popup-style", "paimonUI")),
                [](int idx) {
                    auto const& styles = paimon::ui::popupStyles();
                    if (idx >= 0 && idx < static_cast<int>(styles.size())) {
                        ssaved<std::string>("dynamic-popup-style", styles[static_cast<size_t>(idx)]);
                    }
                }),
            kit::makeSliderRow(innerW,
                tx("Velocidad de entrada", "Entry speed"),
                tx("Mas alto = abre mas rapido.", "Higher = opens faster."),
                gsaved<double>("dynamic-popup-speed", 1.0), 0.3, 3.0, fmtTimes,
                [](double v) { ssaved<double>("dynamic-popup-speed", v); }),
            kit::makeToggleRow(innerW,
                tx("Animar al cerrar", "Animate on close"),
                tx("Los popups salen con animacion.", "Popups animate out when closing."),
                gset<bool>("dynamic-exit-enabled"),
                [](bool v) { sset<bool>("dynamic-exit-enabled", v); }),
            kit::makeSliderRow(innerW,
                tx("Velocidad de salida", "Exit speed"),
                tx("Mas alto = cierra mas rapido.", "Higher = closes faster."),
                gsaved<double>("dynamic-exit-speed", 1.0), 0.3, 3.0, fmtTimes,
                [](double v) { ssaved<double>("dynamic-exit-speed", v); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Botones", "Buttons"), {130, 240, 170}, {
            kit::makeToggleRow(innerW,
                tx("Animar botones", "Animate buttons"),
                tx("Los botones se encogen al presionarlos.", "Buttons shrink when pressed."),
                gsaved<bool>("smooth-ui-animate-buttons", true),
                [](bool v) { ssaved<bool>("smooth-ui-animate-buttons", v); }),
            kit::makeSelectRow(innerW,
                tx("Donde aplica", "Apply to"),
                tx("Todos, solo los del mod, o ninguno.", "All buttons, mod only, or none."),
                {tx("Todos", "All"), tx("Solo del mod", "Mod only"), tx("Ninguno", "None")},
                [] {
                    auto cur = gsaved<std::string>("smooth-ui-button-scope", "all");
                    if (cur == "paimon") return 1;
                    if (cur == "off") return 2;
                    return 0;
                }(),
                [](int idx) {
                    char const* scopes[] = {"all", "paimon", "off"};
                    if (idx >= 0 && idx < 3) {
                        ssaved<std::string>("smooth-ui-button-scope", scopes[idx]);
                    }
                }),
            kit::makeSliderRow(innerW,
                tx("Encogimiento al presionar", "Press scale"),
                tx("Mas bajo = se hunde mas.", "Lower = presses deeper."),
                gsaved<double>("smooth-ui-button-press-scale", 0.94), 0.80, 1.05, fmtTimes,
                [](double v) { ssaved<double>("smooth-ui-button-press-scale", v); }),
            kit::makeToggleRow(innerW,
                tx("Rebotar al soltar", "Release bounce"),
                tx("Pequeño rebote al soltar el boton.", "Small bounce when releasing a button."),
                gsaved<bool>("smooth-ui-button-release-bounce", true),
                [](bool v) { ssaved<bool>("smooth-ui-button-release-bounce", v); }),
        }));

#if defined(GEODE_IS_DESKTOP)
        items.push_back(kit::makeCard(scrollW, tx("Scroll y zoom del editor", "Scroll & editor zoom"), {255, 170, 120}, {
            kit::makeToggleRow(innerW,
                tx("Scroll suave", "Smooth scroll"),
                tx("Los menus se desplazan con inercia.", "Menus scroll with inertia."),
                gset<bool>("smooth-scroll"),
                [](bool v) { sset<bool>("smooth-scroll", v); }),
            kit::makeSliderRow(innerW,
                tx("Velocidad del scroll", "Scroll speed"),
                tx("Cuanto avanza cada giro de la rueda.", "Distance per wheel tick."),
                gsaved<double>("smooth-scroll-sensitivity", 2.0), 0.25, 5.0, fmtTimes,
                [](double v) { ssaved<double>("smooth-scroll-sensitivity", v); }),
            kit::makeSliderRow(innerW,
                tx("Suavidad del scroll", "Scroll smoothness"),
                tx("Mas alto = frena mas lento.", "Higher = decelerates more slowly."),
                gsaved<double>("smooth-scroll-smoothness", 1.0), 0.25, 3.0, fmtPlain,
                [](double v) { ssaved<double>("smooth-scroll-smoothness", v); }),
            kit::makeToggleRow(innerW,
                tx("Zoom suave en el editor", "Smooth editor zoom"),
                tx("Filtra cada giro para evitar saltos de zoom.", "Smooths wheel steps to avoid jumpy zooming."),
                gsaved<bool>("smooth-scroll-editor-zoom", true),
                [](bool v) { ssaved<bool>("smooth-scroll-editor-zoom", v); }),
            kit::makeSliderRow(innerW,
                tx("Velocidad del zoom", "Zoom speed"),
                tx("Cuanto acerca o aleja cada giro.", "How much each tick zooms in or out."),
                gsaved<double>("smooth-scroll-editor-zoom-sensitivity", 1.0), 0.25, 3.0, fmtTimes,
                [](double v) { ssaved<double>("smooth-scroll-editor-zoom-sensitivity", v); }),
            kit::makeSliderRow(innerW,
                tx("Suavidad del zoom", "Zoom smoothness"),
                tx("Que tan gradual se siente.", "How gradual zooming feels."),
                gsaved<double>("smooth-scroll-editor-zoom-smoothness", 1.15), 0.25, 3.0, fmtPlain,
                [](double v) { ssaved<double>("smooth-scroll-editor-zoom-smoothness", v); }),
        }));
#endif

        items.push_back(kit::makeCard(scrollW, tx("Blur y transiciones", "Blur & transitions"), {200, 180, 255}, {
            kit::makeToggleRow(innerW,
                tx("Desenfocar el fondo", "Blur background"),
                tx("Difumina lo que hay detras de cada popup.", "Blurs what is behind each popup."),
                gset<bool>("popup-blur-enabled"),
                [](bool v) { sset<bool>("popup-blur-enabled", v); }),
            kit::makeSliderRow(innerW,
                tx("Aparicion del blur", "Blur fade-in"),
                tx("Segundos que tarda en difuminarse.", "Seconds it takes to fade in."),
                gsaved<double>("popup-blur-fade-duration", 0.18), 0.0, 0.8, fmtSecs,
                [](double v) { ssaved<double>("popup-blur-fade-duration", v); }),
            kit::makeToggleRow(innerW,
                tx("Transiciones entre pantallas", "Scene transitions"),
                tx("Animaciones al cambiar de escena.", "Animations when switching scenes."),
                TransitionManager::get().isEnabled(),
                [](bool v) {
                    TransitionManager::get().setEnabled(v);
                    TransitionManager::get().saveConfig();
                }),
            kit::makeSliderRow(innerW,
                tx("Duracion de la transicion", "Transition duration"),
                tx("Segundos entre pantalla y pantalla.", "Seconds between scenes."),
                static_cast<double>(TransitionManager::get().getGlobalConfig().duration),
                0.05, 1.5, fmtSecs,
                [](double v) { setGlobalTransitionDuration(static_cast<float>(v)); }),
            kit::makeButtonRow(innerW,
                tx("Editor de transiciones", "Transition editor"),
                tx("Configura cada transicion por separado.", "Configure each transition separately."),
                tx("Abrir", "Open"),
                [] { if (auto* p = TransitionConfigPopup::create()) p->show(); }),
        }));
    }

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    m_scroll->setPosition({12.f, 8.f});
    m_mainLayer->addChild(m_scroll);
}

} // namespace paimon::ui
