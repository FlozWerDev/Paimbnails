#include "RTXConfigLayer.hpp"

#include "../services/RTXManager.hpp"
#include "../services/RTXRenderer.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace {
namespace kit = paimon::configkit;
using paimon::loc::tx;

constexpr float kPopupW = 440.f;
constexpr float kPopupH = 300.f;

std::string pct(double v)     { return fmt::format("{}%", static_cast<int>(std::lround(v * 100.0))); }
std::string times(double v)   { return fmt::format("x{:.2f}", v); }
std::string count(double v)   { return fmt::format("{}", static_cast<int>(std::lround(v))); }
std::string signedF(double v) { return fmt::format("{:+.2f}", v); }
std::string plain(double v)   { return fmt::format("{:.2f}", v); }
}

namespace paimon::rtx {

RTXConfigLayer* RTXConfigLayer::create() {
    auto* ret = new RTXConfigLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool RTXConfigLayer::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    setTitle("Paimon RTX");
    this->addInfoButton("Paimon RTX",
        tx("Trazado de luz sobre la imagen del juego. Usa <cy>General</c> para calidad y presets, "
           "<cy>Luz</c> para el rebote y la oclusion, <cy>Reflejos</c>, <cy>Color</c> (tono, bloom, balance) "
           "y <cy>Lente</c> (grano, nitidez, ruido). Sube la <cy>resolucion del trazado</c> para mas calidad "
           "o baja los <co>rayos por pixel</c> si pierdes FPS. <cr>Restaurar</c> vuelve a los valores por defecto.",
           "Screen-space light tracing over the game image. Use <cy>General</c> for quality and presets, "
           "<cy>Light</c> for bounce and occlusion, <cy>Reflect</c>, <cy>Color</c> (tonemap, bloom, balance), "
           "and <cy>Lens</c> (grain, sharpen, denoise). Raise <cy>trace resolution</c> for sharper lighting "
           "or lower <co>rays per pixel</c> if FPS drops. <cr>Reset</c> restores the default settings."));

    RTXManager::get().init();
    rebuild();

    auto* resetSpr = ButtonSprite::create(tx("Restaurar", "Reset"), "goldFont.fnt", "GJ_button_06.png", 0.7f);
    if (resetSpr) resetSpr->setScale(0.55f);
    auto* resetBtn = CCMenuItemExt::createSpriteExtra(resetSpr,
        [this](CCMenuItemSpriteExtra*) {
            RTXManager::get().resetToDefaults();
            m_dirty = false;
            scheduleRebuild();
            PaimonNotify::show(tx("Paimon RTX restablecido", "Paimon RTX reset"), NotificationIcon::Success);
        });
    resetBtn->setID("rtx-default-btn"_spr);
    resetBtn->setPosition({m_mainLayer->getContentSize().width - 62.f, 20.f});
    m_buttonMenu->addChild(resetBtn);

    m_statsLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_statsLabel->setAnchorPoint({0.f, 0.5f});
    m_statsLabel->setScale(0.42f);
    m_statsLabel->setColor(kit::kDescColor);
    m_statsLabel->setPosition({14.f, 20.f});
    m_mainLayer->addChild(m_statsLabel);

    schedule(schedule_selector(RTXConfigLayer::refreshStats), 0.25f);
    schedule(schedule_selector(RTXConfigLayer::flush), 1.f);

    return true;
}

void RTXConfigLayer::onClose(CCObject* sender) {
    if (m_dirty) {
        RTXManager::get().saveConfig();
        m_dirty = false;
    }
    Popup::onClose(sender);
}

void RTXConfigLayer::flush(float) {
    if (!m_dirty) return;
    RTXManager::get().saveConfig();
    m_dirty = false;
}

void RTXConfigLayer::refreshStats(float) {
    if (!m_statsLabel) return;

    auto& renderer = RTXRenderer::get();
    if (renderer.isBroken()) {
        m_statsLabel->setString(tx("RTX no disponible en esta GPU", "RTX unavailable on this GPU"));
        m_statsLabel->setColor({255, 130, 130});
        return;
    }

    m_statsLabel->setColor(kit::kDescColor);
    if (!RTXManager::get().shouldRender()) {
        m_statsLabel->setString(tx("En espera (fuera de ambito)", "Standby (out of scope)"));
        return;
    }

    float const ms = renderer.lastFrameMs();
    int const real = renderer.sceneWidth() > 0
        ? static_cast<int>(std::lround(100.0 * renderer.traceWidth() / renderer.sceneWidth()))
        : static_cast<int>(std::lround(renderer.activeScale() * 100.f));
    m_statsLabel->setString(fmt::format(
        fmt::runtime(tx("{:.1f} ms  ~{} FPS  |  trazado {}x{} ({}%)",
                        "{:.1f} ms  ~{} FPS  |  trace {}x{} ({}%)")),
        ms, ms > 0.01f ? static_cast<int>(std::lround(1000.f / ms)) : 0,
        renderer.traceWidth(), renderer.traceHeight(), real).c_str());
}

void RTXConfigLayer::scheduleRebuild() {
    Ref<RTXConfigLayer> self = this;
    Loader::get()->queueInMainThread([self] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (self && self->getParent()) self->rebuild();
    });
}

void RTXConfigLayer::touched(bool leavesPreset) {
    if (leavesPreset) {
        RTXManager::get().config().preset = static_cast<int>(Preset::Custom);
    }
    m_dirty = true;
}

void RTXConfigLayer::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }

    auto& cfg = RTXManager::get().config();

    auto content = m_mainLayer->getContentSize();
    float const scrollW = content.width - 24.f;
    float const scrollH = content.height - 36.f - 38.f;
    float const innerW = kit::cardInnerWidth(scrollW);

    auto* hero = kit::makeHeroToggle(scrollW,
        "Paimon RTX",
        tx("Luz rebotada, oclusion y reflejos trazados sobre la imagen del juego.",
           "Bounced light, occlusion, and reflections traced over the game image."),
        cfg.enabled,
        [](bool v) {
            RTXManager::get().setEnabled(v);
        });

    auto* tabs = kit::makeTabBar(scrollW,
        {tx("General", "General"), tx("Luz", "Light"), tx("Reflejos", "Reflect"),
         tx("Color", "Color"), tx("Lente", "Lens")},
        m_tab,
        [this](int i) {
            m_tab = i;
            scheduleRebuild();
        });

    std::vector<CCNode*> items = {hero, tabs};

    if (m_tab == 0) {
        std::vector<std::string> presets;
        for (int i = 0; i <= static_cast<int>(Preset::Custom); ++i) presets.push_back(presetName(i));

        items.push_back(kit::makeCard(scrollW, tx("Calidad", "Quality"), {140, 200, 255}, {
            kit::makeSliderRow(innerW,
                tx("Intensidad", "Intensity"),
                tx("Cuanto se mezcla el resultado con la imagen original.",
                   "How much the result blends with the original image."),
                cfg.intensity, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().intensity = static_cast<float>(v); touched(false); }),
            kit::makeSelectRow(innerW,
                "Preset",
                tx("Ajusta de golpe resolucion, rayos y pases.",
                   "Sets resolution, rays, and passes all at once."),
                presets, std::clamp(cfg.preset, 0, 4),
                [this](int idx) {
                    applyPreset(RTXManager::get().config(), static_cast<Preset>(idx));
                    m_dirty = true;
                    scheduleRebuild();
                }),
            kit::makeSliderRow(innerW,
                tx("Resolucion del trazado", "Trace resolution"),
                tx("Porcentaje de la pantalla al que se traza la luz.",
                   "Screen percentage used to trace lighting."),
                cfg.renderScale, 0.20, 1.0, pct,
                [this](double v) { RTXManager::get().config().renderScale = static_cast<float>(v); touched(true); }),
            kit::makeToggleRow(innerW,
                tx("Calidad adaptativa", "Adaptive quality"),
                tx("Baja la resolucion sola si no llega a los FPS objetivo.",
                   "Automatically lowers resolution if target FPS is not met."),
                cfg.adaptive,
                [this](bool v) { RTXManager::get().config().adaptive = v; touched(false); }),
            kit::makeSliderRow(innerW,
                tx("FPS objetivo", "Target FPS"),
                tx("Presupuesto que persigue la calidad adaptativa.",
                   "Frame rate target used by adaptive quality."),
                cfg.targetFps, 30.0, 240.0, count,
                [this](double v) { RTXManager::get().config().targetFps = static_cast<int>(std::lround(v)); touched(false); }),
            kit::makeSliderRow(innerW,
                tx("Saltar fotogramas", "Frame skip"),
                tx("Traza uno de cada N+1 y ajusta la luz al movimiento actual.",
                   "Traces one every N+1 frames and reprojects light to current motion."),
                cfg.frameSkip, 0.0, 3.0, count,
                [this](double v) { RTXManager::get().config().frameSkip = static_cast<int>(std::lround(v)); touched(true); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Donde se aplica", "Where to apply"), {130, 240, 170}, {
            kit::makeToggleRow(innerW, tx("En el nivel", "In gameplay"), nullptr, cfg.inGameplay,
                [this](bool v) { RTXManager::get().config().inGameplay = v; touched(false); }),
            kit::makeToggleRow(innerW, tx("En los menus", "In menus"), nullptr, cfg.inMenus,
                [this](bool v) { RTXManager::get().config().inMenus = v; touched(false); }),
            kit::makeToggleRow(innerW, tx("En el editor", "In editor"),
                tx("Apagado por defecto: estorba para construir.",
                   "Off by default: gets in the way while building."),
                cfg.inEditor,
                [this](bool v) { RTXManager::get().config().inEditor = v; touched(false); }),
            kit::makeToggleRow(innerW, tx("Pausar en pausa", "Pause when paused"),
                tx("Deja de trazar mientras el nivel esta pausado.",
                   "Stops tracing while the level is paused."),
                cfg.skipWhenPaused,
                [this](bool v) { RTXManager::get().config().skipWhenPaused = v; touched(false); }),
        }));

        items.push_back(kit::makeHint(scrollW,
            tx("El trazado es lo unico que corre a resolucion reducida; el color y "
               "la lente siempre van a pantalla completa.",
               "Only tracing runs at reduced resolution; color grading and "
               "lens effects always run at full screen.")));
    } else if (m_tab == 1) {
        items.push_back(kit::makeCard(scrollW, tx("Rebote de luz", "Light bounce"), {255, 210, 120}, {
            kit::makeSliderRow(innerW, tx("Fuerza", "Strength"),
                tx("Cuanta luz rebotada se suma a la escena.",
                   "How much bounced light is added to the scene."),
                cfg.giStrength, 0.0, 4.0, times,
                [this](double v) { RTXManager::get().config().giStrength = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Color del rebote", "Bounce color"),
                tx("0 = luz blanca, 1 = tinte del objeto que la refleja.",
                   "0 = white light, 1 = tint of the reflecting surface."),
                cfg.giSaturation, 0.0, 2.0, times,
                [this](double v) { RTXManager::get().config().giSaturation = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Umbral de luz", "Light threshold"),
                tx("Brillo a partir del cual un pixel emite.",
                   "Brightness level above which a pixel emits light."),
                cfg.lightThreshold, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().lightThreshold = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Rango del umbral", "Threshold knee"),
                tx("Suavidad del corte entre lo que emite y lo que no.",
                   "Softness of the cutoff between emitting and non-emitting pixels."),
                cfg.lightRange, 0.01, 1.0, pct,
                [this](double v) { RTXManager::get().config().lightRange = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Caida", "Falloff"),
                tx("Cuanto se apaga la luz con la distancia.",
                   "How quickly light fades over distance."),
                cfg.bounceFalloff, 0.1, 10.0, plain,
                [this](double v) { RTXManager::get().config().bounceFalloff = static_cast<float>(v); touched(false); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Trazado", "Ray tracing"), {140, 200, 255}, {
            kit::makeSliderRow(innerW, tx("Rayos por pixel", "Rays per pixel"),
                tx("Mas rayos = menos ruido y mas coste.",
                   "More rays = less noise and higher GPU cost."),
                cfg.rayCount, 1.0, 16.0, count,
                [this](double v) { RTXManager::get().config().rayCount = static_cast<int>(std::lround(v)); touched(true); }),
            kit::makeSliderRow(innerW, tx("Pasos por rayo", "Steps per ray"),
                tx("Cuantas muestras avanza cada rayo antes de rendirse.",
                   "How many samples each ray marches before stopping."),
                cfg.raySteps, 4.0, 32.0, count,
                [this](double v) { RTXManager::get().config().raySteps = static_cast<int>(std::lround(v)); touched(true); }),
            kit::makeSliderRow(innerW, tx("Alcance", "Ray reach"),
                tx("Longitud del rayo en fraccion de pantalla.",
                   "Ray length as a fraction of the screen."),
                cfg.rayDistance, 0.02, 1.0, pct,
                [this](double v) { RTXManager::get().config().rayDistance = static_cast<float>(v); touched(true); }),
            kit::makeSliderRow(innerW, tx("Crecimiento del paso", "Step growth"),
                tx("1.00 reparte los pasos por igual; mas alto los junta cerca y los separa lejos.",
                   "1.00 spaces steps evenly; higher values pack them near and spread them far."),
                cfg.stepGrowth, 1.0, 1.5, plain,
                [this](double v) { RTXManager::get().config().stepGrowth = static_cast<float>(v); touched(true); }),
            kit::makeSliderRow(innerW, tx("Relieve", "Relief"),
                tx("Cuanto relieve se deduce del contraste de la imagen.",
                   "How much surface relief is inferred from image contrast."),
                cfg.normalStrength, 0.5, 24.0, plain,
                [this](double v) { RTXManager::get().config().normalStrength = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Grosor", "Thickness"),
                tx("Margen antes de dar un impacto por valido.",
                   "Margin before counting a ray hit as valid."),
                cfg.thickness, 0.01, 2.0, plain,
                [this](double v) { RTXManager::get().config().thickness = static_cast<float>(v); touched(false); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Oclusion", "Occlusion"), {200, 160, 255}, {
            kit::makeSliderRow(innerW, tx("Fuerza", "Strength"),
                tx("Sombra de contacto en esquinas y huecos.",
                   "Contact shadow in corners and crevices."),
                cfg.aoStrength, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().aoStrength = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Radio", "Radius"),
                tx("Hasta donde cuenta un vecino como oclusor.",
                   "How far a neighbor counts as an occluder."),
                cfg.aoRadius, 0.01, 1.0, pct,
                [this](double v) { RTXManager::get().config().aoRadius = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Dureza", "Hardness"),
                tx("Curva de la sombra: bajo = dura, alto = suave.",
                   "Shadow curve: low = hard, high = soft."),
                cfg.aoPower, 0.2, 4.0, plain,
                [this](double v) { RTXManager::get().config().aoPower = static_cast<float>(v); touched(false); }),
        }));
    } else if (m_tab == 2) {
        items.push_back(kit::makeCard(scrollW, tx("Reflejos", "Reflections"), {120, 230, 255}, {
            kit::makeSliderRow(innerW, tx("Fuerza", "Strength"),
                tx("Reflejo en espacio de pantalla sobre las superficies.",
                   "Screen-space reflection across surfaces."),
                cfg.reflectStrength, 0.0, 2.0, times,
                [this](double v) { RTXManager::get().config().reflectStrength = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Rugosidad", "Roughness"),
                tx("Dispersa el rayo reflejado: 0 = espejo.",
                   "Scatters the reflected ray: 0 = mirror."),
                cfg.reflectRoughness, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().reflectRoughness = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, "Fresnel",
                tx("Cuanto crece el reflejo en angulos rasantes.",
                   "How much reflection grows at grazing angles."),
                cfg.reflectFresnel, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().reflectFresnel = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Desvanecido", "Fadeout"),
                tx("Distancia a la que el reflejo se apaga.",
                   "Distance at which reflections fade out."),
                cfg.reflectFade, 0.01, 1.0, pct,
                [this](double v) { RTXManager::get().config().reflectFade = static_cast<float>(v); touched(false); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Rayos de luz", "God rays"), {255, 220, 140}, {
            kit::makeSliderRow(innerW, tx("Fuerza", "Strength"),
                tx("Haces volumetricos que salen de las zonas brillantes.",
                   "Volumetric beams radiating from bright areas."),
                cfg.godRayStrength, 0.0, 2.0, times,
                [this](double v) { RTXManager::get().config().godRayStrength = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Decaimiento", "Decay"),
                tx("Cuanto se apaga el haz a lo largo del recorrido.",
                   "How quickly the beam fades along its path."),
                cfg.godRayDecay, 0.5, 0.995, plain,
                [this](double v) { RTXManager::get().config().godRayDecay = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Densidad", "Density"),
                tx("Longitud del abanico de rayos.",
                   "Length of the god ray fan."),
                cfg.godRayDensity, 0.05, 2.0, plain,
                [this](double v) { RTXManager::get().config().godRayDensity = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Foco X", "Source X"),
                tx("Posicion horizontal del origen de los haces.",
                   "Horizontal origin of the light beams."),
                cfg.godRayX, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().godRayX = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Foco Y", "Source Y"),
                tx("Posicion vertical del origen de los haces.",
                   "Vertical origin of the light beams."),
                cfg.godRayY, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().godRayY = static_cast<float>(v); touched(false); }),
        }));
    } else if (m_tab == 3) {
        std::vector<std::string> tonemaps;
        for (int i = 0; i <= static_cast<int>(Tonemap::Uncharted2); ++i) tonemaps.push_back(tonemapName(i));

        items.push_back(kit::makeCard(scrollW, tx("Tono", "Tone"), {255, 180, 200}, {
            kit::makeSelectRow(innerW, tx("Mapeo de tonos", "Tonemap"),
                tx("Como se comprime el rango alto tras sumar la luz.",
                   "How high dynamic range is compressed after adding light."),
                tonemaps, std::clamp(cfg.tonemap, 0, 4),
                [this](int idx) { RTXManager::get().config().tonemap = idx; touched(false); }),
            kit::makeSliderRow(innerW, tx("Exposicion", "Exposure"),
                tx("Paradas de luz antes del mapeo de tonos.",
                   "Exposure stops before tone mapping."),
                cfg.exposure, -2.0, 2.0, signedF,
                [this](double v) { RTXManager::get().config().exposure = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Contraste", "Contrast"), nullptr,
                cfg.contrast, 0.5, 2.0, times,
                [this](double v) { RTXManager::get().config().contrast = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Saturacion", "Saturation"), nullptr,
                cfg.saturation, 0.0, 2.0, times,
                [this](double v) { RTXManager::get().config().saturation = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, "Gamma", nullptr,
                cfg.gamma, 0.5, 2.0, plain,
                [this](double v) { RTXManager::get().config().gamma = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Rango alto", "HDR range"),
                tx("Cuantas veces mas brillante que el blanco puede pesar un reflejo al calcular la luz.",
                   "How many times brighter than white a highlight can weigh in light tracing."),
                cfg.hdrRange, 1.0, 16.0, times,
                [this](double v) { RTXManager::get().config().hdrRange = static_cast<float>(v); touched(false); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Exposicion automatica", "Auto exposure"), {255, 200, 120}, {
            kit::makeToggleRow(innerW, tx("Activada", "Enabled"),
                tx("Ajusta el brillo segun lo oscura que este la pantalla, como el ojo.",
                   "Adjusts brightness to screen darkness, like the human eye."),
                cfg.adaptEnabled,
                [this](bool v) { RTXManager::get().config().adaptEnabled = v; touched(false); }),
            kit::makeSliderRow(innerW, tx("Gris medio", "Middle gray"),
                tx("Brillo al que intenta llevar la escena.",
                   "Target brightness the scene adapts toward."),
                cfg.adaptKey, 0.04, 0.60, plain,
                [this](double v) { RTXManager::get().config().adaptKey = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Velocidad", "Speed"),
                tx("Cuanto tarda en acostumbrarse a un cambio de luz.",
                   "How fast exposure adapts to lighting changes."),
                cfg.adaptSpeed, 0.1, 6.0, plain,
                [this](double v) { RTXManager::get().config().adaptSpeed = static_cast<float>(v); touched(false); }),
        }));

        items.push_back(kit::makeCard(scrollW, "Balance", {160, 220, 255}, {
            kit::makeSliderRow(innerW, tx("Temperatura", "Temperature"),
                tx("Negativo = frio, positivo = calido.",
                   "Negative = cool, positive = warm."),
                cfg.temperature, -1.0, 1.0, signedF,
                [this](double v) { RTXManager::get().config().temperature = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Matiz", "Tint"),
                tx("Desplaza el verde contra el magenta.",
                   "Shifts green against magenta."),
                cfg.tint, -1.0, 1.0, signedF,
                [this](double v) { RTXManager::get().config().tint = static_cast<float>(v); touched(false); }),
        }));

        items.push_back(kit::makeCard(scrollW, "Bloom", {255, 235, 150}, {
            kit::makeSliderRow(innerW, tx("Fuerza", "Strength"),
                tx("Halo alrededor de lo que brilla.",
                   "Glow halo around bright elements."),
                cfg.bloomStrength, 0.0, 3.0, times,
                [this](double v) { RTXManager::get().config().bloomStrength = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Umbral", "Threshold"),
                tx("Brillo minimo que entra al bloom.",
                   "Minimum brightness included in bloom."),
                cfg.bloomThreshold, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().bloomThreshold = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Rodilla", "Soft knee"),
                tx("0 = corte seco en el umbral, 1 = lo que ronda el umbral entra poco a poco.",
                   "0 = hard cutoff at threshold, 1 = near-threshold values fade in gradually."),
                cfg.bloomSoftKnee, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().bloomSoftKnee = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Radio", "Radius"),
                tx("Separacion de las muestras al recomponer la cadena.",
                   "Sample spread when recomposing the bloom chain."),
                cfg.bloomRadius, 0.5, 6.0, plain,
                [this](double v) { RTXManager::get().config().bloomRadius = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Anchura", "Spread blend"),
                tx("Cuanto pesa el nivel ancho frente al fino en cada mezcla.",
                   "Weight of wider levels relative to fine levels in each blend."),
                cfg.bloomBlend, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().bloomBlend = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Anamorfico", "Anamorphic"),
                tx("Estira el halo en horizontal, como una lente de cine.",
                   "Stretches the glow horizontally, like a cinema lens."),
                cfg.bloomAnamorphic, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().bloomAnamorphic = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Pases", "Passes"),
                tx("Niveles de la cadena: mas pases = halo mas ancho.",
                   "Bloom chain levels: more passes = wider halo."),
                cfg.bloomPasses, 1.0, 5.0, count,
                [this](double v) { RTXManager::get().config().bloomPasses = static_cast<int>(std::lround(v)); touched(true); }),
        }));

        items.push_back(kit::makeHint(scrollW,
            tx("La luz se suma en <cy>espacio lineal</c>. Para conservar el aspecto original, "
               "deja exposicion en cero, contraste, saturacion y gamma en uno, y desactiva "
               "los efectos de luz y lente.",
               "Light is added in <cy>linear space</c>. To keep the original look, "
               "leave exposure at zero, contrast, saturation, and gamma at one, and disable "
               "lighting and lens effects.")));
    } else {
        items.push_back(kit::makeCard(scrollW, tx("Lente", "Lens"), {255, 170, 170}, {
            kit::makeSliderRow(innerW, tx("Aberracion cromatica", "Chromatic aberration"),
                tx("Separacion de canales hacia los bordes.",
                   "Color channel split toward screen edges."),
                cfg.chromatic, 0.0, 2.0, times,
                [this](double v) { RTXManager::get().config().chromatic = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Viñeteado", "Vignette"),
                tx("Oscurecido de las esquinas.",
                   "Darkening around screen corners."),
                cfg.vignette, 0.0, 2.0, times,
                [this](double v) { RTXManager::get().config().vignette = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Grano", "Film grain"),
                tx("Ruido de pelicula sobre la imagen final.",
                   "Film noise over the final image."),
                cfg.grain, 0.0, 1.0, pct,
                [this](double v) { RTXManager::get().config().grain = static_cast<float>(v); touched(false); }),
            kit::makeSliderRow(innerW, tx("Nitidez", "Sharpen"),
                tx("Realce suave de los bordes de la imagen.",
                   "Subtle edge enhancement across the image."),
                cfg.sharpen, 0.0, 2.0, times,
                [this](double v) { RTXManager::get().config().sharpen = static_cast<float>(v); touched(false); }),
        }));

        items.push_back(kit::makeCard(scrollW, tx("Ruido del trazado", "Trace denoising"), {180, 200, 255}, {
            kit::makeSliderRow(innerW, tx("Pasadas del filtro", "Filter passes"),
                tx("Cada pasada dobla su alcance: 3 cubren 15x15 pixeles.",
                   "Each pass doubles its radius: 3 cover 15x15 pixels."),
                cfg.atrousPasses, 0.0, 5.0, count,
                [this](double v) { RTXManager::get().config().atrousPasses = static_cast<int>(std::lround(v)); touched(true); }),
            kit::makeSliderRow(innerW, tx("Suavizado", "Denoise"),
                tx("Cuanto puede mezclarse la luz a traves de un borde del dibujo.",
                   "How much light can blend across an edge in the scene."),
                cfg.denoise, 0.0, 4.0, plain,
                [this](double v) { RTXManager::get().config().denoise = static_cast<float>(v); touched(true); }),
            kit::makeSliderRow(innerW, tx("Acumulacion temporal", "Temporal blend"),
                tx("Reutiliza el fotograma anterior reproyectado; es lo que mas ruido quita.",
                   "Reuses the reprojected previous frame; removes the most noise."),
                cfg.temporal, 0.0, 0.97, pct,
                [this](double v) { RTXManager::get().config().temporal = static_cast<float>(v); touched(true); }),
            kit::makeToggleRow(innerW, tx("Recorte anti-estela", "Ghosting clamp"),
                tx("Descarta el historial que se salga del vecindario actual.",
                   "Discards history samples outside the current neighborhood."),
                cfg.ghostClamp,
                [this](bool v) { RTXManager::get().config().ghostClamp = v; touched(false); }),
            kit::makeSliderRow(innerW, tx("Dureza del recorte", "Clamp tightness"),
                tx("Desviaciones tipicas que se le permiten al historial. Bajo = sin estela, mas ruido.",
                   "Standard deviations allowed in history. Lower = less ghosting, more noise."),
                cfg.clampSigma, 0.0, 3.0, plain,
                [this](double v) { RTXManager::get().config().clampSigma = static_cast<float>(v); touched(false); }),
        }));

        items.push_back(kit::makeHint(scrollW,
            tx("El historial acompaña a la camara y se descarta cuando cambia la imagen. "
               "Si aun ves rastros, "
               "baja la <cy>dureza del recorte</c> antes que la acumulacion.",
               "History follows the camera and resets when the image changes. "
               "If trails still appear, "
               "lower <cy>clamp tightness</c> before lowering temporal blend.")));
    }

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    m_scroll->setPosition({12.f, 38.f});
    m_mainLayer->addChild(m_scroll);
}

} // namespace paimon::rtx
