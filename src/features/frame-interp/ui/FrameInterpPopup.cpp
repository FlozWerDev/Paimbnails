#include "FrameInterpPopup.hpp"

#include "../services/FrameGenRenderer.hpp"
#include "../services/FrameInterpolator.hpp"
#include "../../engine-optimizer/EngineOptimizer.hpp"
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

constexpr float kPopupW = 450.f;
constexpr float kPopupH = 310.f;

char const* tr(char const* english, char const* spanish) {
    return Localization::get().getLanguage() == Localization::Language::SPANISH
        ? spanish : english;
}

std::string pct(double v)   { return fmt::format("{}%", static_cast<int>(std::lround(v * 100.0))); }
std::string count(double v) { return fmt::format("{}", static_cast<int>(std::lround(v))); }
std::string multStr(double v) { return fmt::format("x{}", static_cast<int>(std::lround(v))); }
std::string fpsStr(double v) { return fmt::format("{} FPS", static_cast<int>(std::lround(v))); }
}

namespace paimon::frameinterp {

FrameInterpPopup* FrameInterpPopup::create() {
    auto* ret = new FrameInterpPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool FrameInterpPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    this->setID("frame-interp-popup"_spr);
    this->setTitle(tr("Frame Interpolation", "Interpolacion de Fotogramas"));
    this->addInfoButton(tr("Frame Interpolation", "Interpolacion de Fotogramas"),
        tr("Three-layer motion & optimization engine:\n"
           "1. <cg>GD Engine Optimizer</c>: multithreaded CPU workers, shared CPU/GPU load, "
           "trigger engine dirty-cache & sub-tick coalescing, zero-loss GPU state optimizations.\n"
           "2. <cy>Cubic sub-tick smoothing</c> removes 240Hz micro-stutter.\n"
           "3. <cy>GPU Frame Generation</c> multiplies FPS up to <cg>x20</c>.",
           "Motor de movimiento y optimizacion en tres capas:\n"
           "1. <cg>Optimizador de Motor GD</c>: multihilo CPU, carga compartida CPU/GPU, "
           "cache sucio y coalescencia de triggers, optimizaciones GPU sin perdida visual.\n"
           "2. <cy>Suavizado cubico sub-tick</c> elimina micro-tirones de 240Hz.\n"
           "3. <cy>Generacion de Fotogramas GPU</c> multiplica FPS hasta <cg>x20</c>."));

    FrameInterpolator::get().init();
    rebuild();

    auto* resetSpr = ButtonSprite::create(tr("Reset", "Restaurar"), "goldFont.fnt",
                                          "GJ_button_06.png", 0.7f);
    if (resetSpr) resetSpr->setScale(0.55f);
    auto* resetBtn = CCMenuItemExt::createSpriteExtra(resetSpr,
        [this](CCMenuItemSpriteExtra*) {
            FrameInterpolator::get().resetToDefaults();
            FrameGenRenderer::get().onConfigChanged();
            m_dirty = false;
            scheduleRebuild();
            PaimonNotify::show(
                tr("Frame interpolation reset", "Interpolacion restablecida"),
                NotificationIcon::Success);
        });
    resetBtn->setID("frame-interp-default-btn"_spr);
    resetBtn->setPosition({m_mainLayer->getContentSize().width - 62.f, 20.f});
    m_buttonMenu->addChild(resetBtn);

    m_statsLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_statsLabel->setID("frame-interp-stats"_spr);
    m_statsLabel->setAnchorPoint({0.f, 0.5f});
    m_statsLabel->setScale(0.42f);
    m_statsLabel->setColor(kit::kDescColor);
    m_statsLabel->setPosition({14.f, 20.f});
    m_mainLayer->addChild(m_statsLabel);

    schedule(schedule_selector(FrameInterpPopup::refreshStats), 0.25f);
    schedule(schedule_selector(FrameInterpPopup::flush), 1.f);

    return true;
}

void FrameInterpPopup::onClose(CCObject* sender) {
    if (m_dirty) {
        FrameInterpolator::get().saveConfig();
        FrameGenRenderer::get().onConfigChanged();
        m_dirty = false;
    }
    Popup::onClose(sender);
}

void FrameInterpPopup::touched() {
    m_dirty = true;
    auto& interp = FrameInterpolator::get();
    paimon::engineopt::EngineOptimizer::get().syncConfig(interp.config().engine, interp.config().enabled);
    FrameGenRenderer::get().onConfigChanged();
}

void FrameInterpPopup::flush(float) {
    if (!m_dirty) return;
    FrameInterpolator::get().saveConfig();
    m_dirty = false;
}

void FrameInterpPopup::refreshStats(float) {
    if (!m_statsLabel) return;

    auto& interp = FrameInterpolator::get();
    auto& gen = FrameGenRenderer::get();
    auto& eng = paimon::engineopt::EngineOptimizer::get();
    auto const snap = eng.telemetry();
    if (!interp.config().enabled && !eng.isEffectivelyEnabled()) {
        m_statsLabel->setString(tr("Off", "Apagado"));
        return;
    }
    uint32_t const optsPerFrame = snap.triggerOpsSkipped + snap.colorUpdatesSkipped
        + snap.opacityUpdatesSkipped + snap.emptyMovesSkipped + snap.neutralShaderBypasses;
    uint32_t const vboSavedOps = snap.atlasUploadsSkipped + snap.atlasPartialUploads;
    if (gen.isGenerating() && gen.activeMultiplier() >= 2) {
        auto const line = fmt::format("{:.0f}->{:.0f} FPS (x{}){} | W:{} | Opt:{}/f | VBO:{} ({}KB)",
                                      gen.realFps(), gen.outputFps(), gen.activeMultiplier(),
                                      gen.isVsyncCapped() ? " [VS]" : "",
                                      snap.activeWorkers, optsPerFrame, vboSavedOps, snap.atlasKbSaved);
        m_statsLabel->setString(line.c_str());
        return;
    }
    if (eng.isActive()) {
        char const* bn = snap.bottleneck == 1 ? "CPU" : (snap.bottleneck == 2 ? "GPU" : "BAL");
        auto const line = fmt::format("{} | W:{} | Opt:{}/f | VBO:{} ({}KB) | {:.1f}ms",
                                      bn, snap.activeWorkers, optsPerFrame,
                                      vboSavedOps, snap.atlasKbSaved, snap.totalFrameMs);
        m_statsLabel->setString(line.c_str());
        return;
    }
    if (!interp.isActive()) {
        m_statsLabel->setString(eng.isEffectivelyEnabled()
            ? tr("Engine Opt Ready (enter level)", "Optimizador listo (entra a un nivel)")
            : tr("Waiting (out of scope)", "En espera (fuera de ambito)"));
        return;
    }

    float const alpha = interp.lastAlpha();
    float const ticks = interp.stepsPerFrame();
    int const nodes = interp.trackedCount();
    auto const line = Localization::get().getLanguage() == Localization::Language::SPANISH
        ? fmt::format("mezcla {:.2f}  |  {:.1f} pasos/frame  |  {} nodos", alpha, ticks, nodes)
        : fmt::format("mix {:.2f}  |  {:.1f} ticks/frame  |  {} nodes", alpha, ticks, nodes);
    m_statsLabel->setString(line.c_str());
}

void FrameInterpPopup::scheduleRebuild() {
    Ref<FrameInterpPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (self && self->getParent()) self->rebuild();
    });
}

void FrameInterpPopup::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }

    auto& cfg = FrameInterpolator::get().config();

    auto content = m_mainLayer->getContentSize();
    float const scrollW = content.width - 24.f;
    float const scrollH = content.height - 36.f - 38.f;
    float const innerW = kit::cardInnerWidth(scrollW);

    auto* hero = kit::makeHeroToggle(scrollW,
        tr("Frame Interpolation", "Interpolacion de Fotogramas"),
        tr("Cubic sub-tick smoothing + GPU optical flow Frame Generation up to x20 FPS.",
           "Suavizado cubico sub-tick + Generacion de Fotogramas GPU con flujo optico hasta x20 FPS."),
        cfg.enabled,
        [this](bool v) {
            FrameInterpolator::get().setEnabled(v);
            scheduleRebuild();
        });

    std::vector<CCNode*> items = {hero};

    // Card 0: Zero-Loss GD Engine Optimizer (linked inside Frame Interpolation)
    auto& ec = cfg.engine;
    std::vector<CCNode*> engRows = {
        kit::makeToggleRow(innerW,
            tr("GD Engine Optimizer", "Optimizador de Motor GD"),
            tr("Redesigns runtime rendering, triggers & culling with 0% visual or physics loss.",
               "Redisena render, triggers y culling con 0% de perdida visual o fisicas."),
            ec.enabled,
            [this](bool v) {
                FrameInterpolator::get().config().engine.enabled = v;
                touched();
                scheduleRebuild();
            }),
        kit::makeToggleRow(innerW,
            tr("Link to Frame Interpolation", "Vincular con Interpolacion FPS"),
            tr("Auto-enables/disables the engine optimizer with the master switch above.",
               "Activa/desactiva el optimizador automaticamente junto al interruptor principal."),
            ec.linkWithFrameInterp,
            [this](bool v) {
                FrameInterpolator::get().config().engine.linkWithFrameInterp = v;
                touched();
                scheduleRebuild();
            }),
        kit::makeSelectRow(innerW,
            tr("Profile", "Perfil"),
            tr("Preset balancing threads, culling, trigger cache and GPU sharing.",
               "Preajuste de hilos, culling, cache de triggers y carga compartida GPU."),
            {tr("Balanced", "Equilibrado"),
             tr("Max FPS", "FPS Max"),
             tr("Stability", "Estabilidad"),
             tr("Custom", "Personal")},
            std::clamp(ec.profile, 0, 3),
            [this](int idx) {
                auto& c = FrameInterpolator::get().config().engine;
                c.applyProfile(static_cast<paimon::engineopt::OptProfile>(idx));
                touched();
                scheduleRebuild();
            }),
        kit::makeToggleRow(innerW,
            tr("Multithreaded Engine", "Motor Multihilo (CPU)"),
            tr("Persistent worker pool for parallel moving-object Hermite interpolation.",
               "Pool persistente de hilos para interpolacion Hermite paralela de objetos."),
            ec.multithreading,
            [this](bool v) {
                auto& c = FrameInterpolator::get().config().engine;
                c.multithreading = v;
                c.profile = static_cast<int>(paimon::engineopt::OptProfile::Custom);
                touched();
                scheduleRebuild();
            }),
        kit::makeSelectRow(innerW,
            tr("Worker Threads", "Hilos de Trabajo"),
            tr("0 = Auto chooses hardware cores - 1 (capped safely).",
               "Auto elige nucleos disponibles - 1 de forma segura."),
            {"Auto", "2", "4", "6", "8"},
            ec.workerThreads == 0 ? 0 : std::clamp(ec.workerThreads / 2, 1, 4),
            [this](int idx) {
                auto& c = FrameInterpolator::get().config().engine;
                c.workerThreads = (idx == 0) ? 0 : idx * 2;
                c.profile = static_cast<int>(paimon::engineopt::OptProfile::Custom);
                touched();
            }),
        kit::makeToggleRow(innerW,
            tr("Shared CPU + GPU Load", "Carga Compartida CPU + GPU"),
            tr("Balances worker thresholds and GPU optical-flow budget automatically.",
               "Equilibra automaticamente umbrales multihilo y presupuesto GPU."),
            ec.sharedCpuGpuLoad,
            [this](bool v) {
                auto& c = FrameInterpolator::get().config().engine;
                c.sharedCpuGpuLoad = v;
                c.profile = static_cast<int>(paimon::engineopt::OptProfile::Custom);
                touched();
            }),
        kit::makeToggleRow(innerW,
            tr("GPU Engine Acceleration", "Aceleracion GPU del Motor"),
            tr("Cached GL caps, 3-unit state save, one-shot GL error check & shader fast-paths.",
               "Cache de capacidades GL, 3 texturas, error GL unico y fast-path de shaders."),
            ec.gpuEngineAccel,
            [this](bool v) {
                auto& c = FrameInterpolator::get().config().engine;
                c.gpuEngineAccel = v;
                c.profile = static_cast<int>(paimon::engineopt::OptProfile::Custom);
                touched();
            }),
        kit::makeToggleRow(innerW,
            tr("Delta VBO Atlas Streaming", "Streaming Delta de Atlas VBO"),
            tr("Skips unchanged atlas uploads and streams only dirty quad spans with VBO orphaning.",
               "Omite atlas sin cambios y sube solo rangos sucios con VBO orphaning."),
            ec.atlasDeltaStreaming,
            [this](bool v) {
                auto& c = FrameInterpolator::get().config().engine;
                c.atlasDeltaStreaming = v;
                c.profile = static_cast<int>(paimon::engineopt::OptProfile::Custom);
                touched();
            }),
        kit::makeToggleRow(innerW,
            tr("Trigger Engine Accelerator", "Acelerador de Triggers"),
            tr("Empty-effect/move bypass, L1 leaf color dedup & visual sub-tick coalesce.",
               "Omision de efectos/grupos vacios, dedup L1 de color y coalescencia visual."),
            ec.triggerEngineAccel,
            [this](bool v) {
                auto& c = FrameInterpolator::get().config().engine;
                c.triggerEngineAccel = v;
                c.profile = static_cast<int>(paimon::engineopt::OptProfile::Custom);
                touched();
            }),
        kit::makeToggleRow(innerW,
            tr("Parallel Transform & Interp", "Interpolacion y Lotes Paralelos"),
            tr("Runs Hermite moving-object interpolation across CPU workers.",
               "Ejecuta la interpolacion Hermite de objetos moviles en hilos CPU."),
            ec.parallelCullingBatch,
            [this](bool v) {
                auto& c = FrameInterpolator::get().config().engine;
                c.parallelCullingBatch = v;
                c.profile = static_cast<int>(paimon::engineopt::OptProfile::Custom);
                touched();
            }),
        kit::makeToggleRow(innerW,
            tr("Pause Mod Background I/O", "Pausar I/O de Fondo en Nivel"),
            tr("Pauses non-essential mod disk/network tasks during active gameplay.",
               "Pausa tareas secundarias del mod mientras juegas un nivel."),
            ec.pauseModBackgroundIO,
            [this](bool v) {
                auto& c = FrameInterpolator::get().config().engine;
                c.pauseModBackgroundIO = v;
                c.profile = static_cast<int>(paimon::engineopt::OptProfile::Custom);
                touched();
            }),
    };
    items.push_back(kit::makeCard(scrollW,
        tr("GD Engine Optimizer (Zero Loss)", "Optimizador de Motor GD (0% Perdida)"),
        {120, 255, 165}, engRows));

    // Card 1: FPS Multiplier (GPU Frame Generation up to x20)
    auto const genMode = static_cast<GenMode>(std::clamp(cfg.genMode, 0, 2));
    std::vector<CCNode*> fgRows = {
        kit::makeSelectRow(innerW,
            tr("Mode", "Modo"),
            tr("Off keeps 1x sub-tick smoothing. Fixed or Adaptive multiplies FPS up to x20.",
               "Apagado mantiene 1x sub-tick. Fijo o Adaptativo multiplica los FPS hasta x20."),
            {tr("Off (1x)", "Apagado (1x)"),
             tr("Fixed (x2..x20)", "Fijo (x2..x20)"),
             tr("Adaptive FPS", "FPS Adaptativo")},
            std::clamp(cfg.genMode, 0, 2),
            [this](int idx) {
                auto& c = FrameInterpolator::get().config();
                c.genMode = idx;
                if (idx == static_cast<int>(GenMode::Fixed) && c.multiplier < 2) {
                    c.multiplier = 2;
                }
                touched();
                scheduleRebuild();
            }),
    };

    if (genMode == GenMode::Fixed) {
        fgRows.push_back(kit::makeSliderRow(innerW,
            tr("Multiplier", "Multiplicador"),
            tr("Synthesize intermediate frames between real frames (x2 up to x20).",
               "Sintetiza fotogramas intermedios entre frames reales (x2 hasta x20)."),
            std::clamp(cfg.multiplier, 2, kMaxMultiplier), 2.0, static_cast<double>(kMaxMultiplier), multStr,
            [this](double v) {
                FrameInterpolator::get().config().multiplier =
                    std::clamp(static_cast<int>(std::lround(v)), 2, kMaxMultiplier);
                touched();
            }));
    } else if (genMode == GenMode::Adaptive) {
        fgRows.push_back(kit::makeSliderRow(innerW,
            tr("Target FPS", "FPS Objetivo"),
            tr("Automatically chooses x1..x20 to reach this FPS target.",
               "Elige automaticamente entre x1..x20 para alcanzar estos FPS."),
            std::clamp(cfg.targetFps, 60, 1200), 60.0, 1200.0, fpsStr,
            [this](double v) {
                FrameInterpolator::get().config().targetFps =
                    std::clamp(static_cast<int>(std::lround(v)), 60, 1200);
                touched();
            }));
    }

    fgRows.push_back(kit::makeSelectRow(innerW,
        tr("Flow Quality", "Calidad de Flujo"),
        tr("Higher quality uses a finer pyramid and bilateral edge smoothing.",
           "Mayor calidad usa una piramide mas fina y suavizado bilateral de bordes."),
        {tr("Performance", "Rendimiento"), tr("Balanced", "Equilibrado"), tr("Ultra", "Ultra")},
        std::clamp(cfg.quality, 0, 2),
        [this](int idx) {
            FrameInterpolator::get().config().quality = idx;
            touched();
        }));
    fgRows.push_back(kit::makeToggleRow(innerW,
        tr("Unlock FPS Cap", "Desbloquear limite FPS"),
        tr("Scales GD's frame interval by 1/M on desktop while multiplying.",
           "Escala el intervalo de frames de GD por 1/M en PC al multiplicar."),
        cfg.unlockFpsCap,
        [this](bool v) { FrameInterpolator::get().config().unlockFpsCap = v; touched(); }));
    fgRows.push_back(kit::makeToggleRow(innerW,
        tr("HUD Protection", "Proteccion de HUD"),
        tr("Keeps static UI, percentage and menus razor-sharp without warping.",
           "Mantiene la UI estatica, el porcentaje y menus nitidos sin deformar."),
        cfg.hudProtection,
        [this](bool v) { FrameInterpolator::get().config().hudProtection = v; touched(); }));
    fgRows.push_back(kit::makeSliderRow(innerW,
        tr("Edge Sharpness", "Nitidez de bordes"),
        tr("Adaptive sharpening peaking on synthesized mid-frames (0% on real frames).",
           "Nitidez adaptativa en frames intermedios (0% en frames reales)."),
        cfg.sharpness, 0.0, 1.0, pct,
        [this](double v) {
            FrameInterpolator::get().config().sharpness = static_cast<float>(v);
            touched();
        }));
    fgRows.push_back(kit::makeToggleRow(innerW,
        tr("Live FPS Counter", "Contador FPS en vivo"),
        tr("Shows real -> output FPS and active multiplier in the top-left corner.",
           "Muestra FPS reales -> salida y multiplicador en la esquina superior izquierda."),
        cfg.showFpsOverlay,
        [this](bool v) { FrameInterpolator::get().config().showFpsOverlay = v; touched(); }));

    items.push_back(kit::makeCard(scrollW,
        tr("FPS Multiplier (Frame Gen)", "Multiplicador FPS (Frame Gen)"), {110, 235, 255}, fgRows));

    // Card 2: Geometry Sub-Tick Smoothing (Layer 1)
    items.push_back(kit::makeCard(scrollW,
        tr("Geometry Sub-Tick Smoothing", "Suavizado Geometrico Sub-Tick"), {140, 200, 255}, {
        kit::makeSelectRow(innerW,
            tr("Motion Curve", "Curva de movimiento"),
            tr("Cubic uses monotonic Hermite curves with zero bounce overshoot.",
               "Cubico usa curvas Hermite monotonicas sin sobrepaso en rebotes."),
            {tr("Linear", "Lineal"), tr("Cubic (Smooth)", "Cubico (Suave)")},
            std::clamp(cfg.curve, 0, 1),
            [this](int idx) {
                FrameInterpolator::get().config().curve = idx;
                touched();
            }),
        kit::makeToggleRow(innerW,
            tr("Camera", "Camara"),
            tr("Position, zoom and rotation of the level.",
               "Posicion, zoom y rotacion del nivel."),
            cfg.camera,
            [this](bool v) { FrameInterpolator::get().config().camera = v; touched(); }),
        kit::makeToggleRow(innerW,
            tr("Background and ground", "Fondo y suelo"),
            tr("Background, middleground and both ground layers.",
               "Fondo, plano medio y las dos capas de suelo."),
            cfg.scenery,
            [this](bool v) { FrameInterpolator::get().config().scenery = v; touched(); }),
        kit::makeToggleRow(innerW,
            tr("Players", "Jugadores"),
            tr("Icon position, wrapped rotation and scale.",
               "Posicion, rotacion continua y escala del icono."),
            cfg.players,
            [this](bool v) { FrameInterpolator::get().config().players = v; touched(); }),
        kit::makeToggleRow(innerW,
            tr("Moving objects", "Objetos en movimiento"),
            tr("Smooths platforms and objects driven by move/rotate triggers.",
               "Suaviza plataformas y objetos movidos por triggers."),
            cfg.movingObjects,
            [this](bool v) { FrameInterpolator::get().config().movingObjects = v; touched(); }),
        kit::makeSliderRow(innerW,
            tr("Object budget", "Limite de objetos"),
            tr("How many moving objects are smoothed at once.",
               "Cuantos objetos en movimiento se suavizan a la vez."),
            cfg.objectLimit, 0.0, 2000.0, count,
            [this](double v) {
                FrameInterpolator::get().config().objectLimit = static_cast<int>(std::lround(v));
                touched();
            }),
    }));

    // Card 3: Tuning
    items.push_back(kit::makeCard(scrollW, tr("Tuning", "Ajuste"), {255, 210, 120}, {
        kit::makeSelectRow(innerW,
            tr("Latency", "Latencia"),
            tr("How far behind the simulation the picture is allowed to be.",
               "Cuanto puede ir la imagen por detras de la simulacion."),
            {tr("Smooth", "Suave"), tr("Balanced", "Equilibrado"), tr("Instant", "Sin retardo")},
            std::clamp(cfg.latency, 0, 2),
            [this](int idx) {
                FrameInterpolator::get().config().latency = idx;
                touched();
            }),
        kit::makeSliderRow(innerW,
            tr("Strength", "Fuerza"),
            tr("0% draws exactly what the game would; 100% is full interpolation.",
               "0% dibuja lo mismo que el juego; 100% es interpolacion completa."),
            cfg.strength, 0.0, 1.0, pct,
            [this](double v) {
                FrameInterpolator::get().config().strength = static_cast<float>(v);
                touched();
            }),
    }));

    // Card 4: Where
    items.push_back(kit::makeCard(scrollW, tr("Where", "Donde se aplica"), {130, 240, 170}, {
        kit::makeToggleRow(innerW, tr("In levels", "En el nivel"), nullptr, cfg.inGameplay,
            [this](bool v) { FrameInterpolator::get().config().inGameplay = v; touched(); }),
        kit::makeToggleRow(innerW, tr("In the editor", "En el editor"), nullptr, cfg.inEditor,
            [this](bool v) { FrameInterpolator::get().config().inEditor = v; touched(); }),
        kit::makeToggleRow(innerW, tr("In menus", "En los menus"),
            tr("Also run GPU Frame Generation outside gameplay and editor.",
               "Ejecuta Generacion de Fotogramas GPU tambien fuera del nivel."),
            cfg.inMenus,
            [this](bool v) { FrameInterpolator::get().config().inMenus = v; touched(); }),
    }));

    items.push_back(kit::makeHint(scrollW,
        tr("Frame Gen can multiply FPS from x2 up to x20 using hybrid camera + optical flow. "
           "Disable VSync in GD Graphics if your output FPS is capped at your monitor Hz. "
           "Smooth sub-tick adds 1 tick (~4 ms) with zero overshoot; Instant extrapolates the last tick.",
           "Frame Gen puede multiplicar los FPS de x2 hasta x20 usando camara hibrida + flujo optico. "
           "Desactiva VSync en Graficos de GD si tus FPS quedan limitados a los Hz del monitor. "
           "Suave añade 1 paso (~4 ms) sin sobrepaso; Sin retardo extrapola el ultimo paso.")));

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    m_scroll->setID("frame-interp-scroll"_spr);
    m_scroll->setPosition({12.f, 38.f});
    m_mainLayer->addChild(m_scroll);
}

} // namespace paimon::frameinterp
