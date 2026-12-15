#include "PhysicsPopup.hpp"

#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../smooth-scroll/services/SmoothScrollController.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../services/NativePreview.hpp"
#include "../services/PhysicsObjectArt.hpp"
#include "../services/PhysicsTriggerEmitter.hpp"
#include "PhysicsBodyPopup.hpp"
#include "../../editor-suite/EditorPopupKit.hpp"

#include "../../../ui/PaimonUI.hpp"

#include <Geode/binding/EditorUI.hpp>
#include <Geode/binding/GJGroundLayer.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/LevelSettingsObject.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <ranges>
#include <utility>

using namespace geode::prelude;

namespace paimon::editorphysics {

namespace kit = paimon::editor::kit;

namespace {

using paimon::loc::tx;

constexpr float kPopupWidth = 520.f;
constexpr float kPopupHeight = 315.f;
constexpr float kPreviewX = 14.f;
constexpr float kPreviewY = 136.f;
constexpr float kPreviewWidth = 222.f;
constexpr float kPreviewHeight = 132.f;
constexpr float kPreviewClipInset = 3.f;
constexpr float kFocusBarHeight = 16.f;
constexpr float kRailX = 240.f;
constexpr float kRailWidth = 30.f;
constexpr float kToolSize = 19.f;
constexpr float kToolPitch = 22.f;
constexpr float kLeftWidth = 256.f;
constexpr float kBodiesY = 66.f;
constexpr float kBodiesHeight = 64.f;
constexpr float kBodyARowY = 118.f;
constexpr float kBodyBRowY = 100.f;
constexpr float kCaptureRowY = 78.f;
constexpr float kBodyModeWidth = 70.f;
constexpr float kBodyLabelScale = 0.3f;
constexpr float kBodyALabelWidth = 226.f;
constexpr float kBodyBLabelWidth = 154.f;
constexpr float kWorldX = 280.f;
constexpr float kWorldWidth = 226.f;
constexpr float kWorldRowHeight = 19.f;
constexpr float kActionY = 46.f;
constexpr float kActionHeight = 24.f;
constexpr float kStatusX = 30.f;
constexpr float kStatusY = 10.f;
constexpr float kStatusWidth = 460.f;
constexpr float kStatusHeight = 19.f;
constexpr float kCamFollow = 5.f;
constexpr float kTwoPi = 6.2831853071795864769f;
constexpr float kRadiansToDegrees = 57.29577951308232f;
constexpr float kMinZoom = 0.2f;
constexpr float kMaxZoom = 12.f;
constexpr float kZoomStep = 1.35f;
constexpr float kScrollZoomIn = 1.14f;
constexpr float kScrollZoomOut = 0.88f;
constexpr float kWorldGroundWidth = 30000.f;
constexpr float kWorldGroundHeight = 6000.f;
constexpr int kCircleSegments = 18;
constexpr float kTapSlack = 6.f;

// a level whose background or ground colour is nearly black leaves the panel
// unreadable, so the darkest tints are lifted just enough to tell them apart.
ccColor3B liftDark(ccColor3B color) {
    unsigned char const peak = std::max({color.r, color.g, color.b});
    if (peak >= 70) return color;
    if (peak < 10) return {70, 72, 90};
    float const gain = 70.f / static_cast<float>(peak);
    return {
        static_cast<GLubyte>(std::min(255.f, color.r * gain)),
        static_cast<GLubyte>(std::min(255.f, color.g * gain)),
        static_cast<GLubyte>(std::min(255.f, color.b * gain)),
    };
}

// picking runs on the fixture's bounds: at preview scale that is as precise as
// a finger gets, and it still tells two stacked objects apart.
bool containsPoint(Fixture const& fixture, CCPoint point, float slack) {
    float const dx = std::abs(point.x - fixture.offset.x);
    float const dy = std::abs(point.y - fixture.offset.y);
    if (fixture.radius > 0.f) {
        float const reach = fixture.radius + slack;
        return dx * dx + dy * dy <= reach * reach;
    }
    return dx <= fixture.halfSize.x + slack && dy <= fixture.halfSize.y + slack;
}

std::size_t liveObjectCount(CapturedBody const& body) {
    return std::ranges::count_if(body.objects, [](auto const& object) {
        auto locked = object.lock();
        return locked && locked->getParent();
    });
}

std::string objectIDSummary(ResolvedBody const& body) {
    std::vector<int> ids;
    ids.reserve(body.visuals.size());
    for (auto const& visual : body.visuals) {
        if (visual.objectID > 0) ids.push_back(visual.objectID);
    }
    std::ranges::sort(ids);
    auto const unique = std::ranges::unique(ids);
    ids.erase(unique.begin(), unique.end());
    if (ids.empty()) return tx("sin ID", "no ID");

    std::string text = ids.size() == 1 ? "ID " : "IDs ";
    std::size_t const shown = std::min<std::size_t>(ids.size(), 3);
    for (std::size_t i = 0; i < shown; ++i) {
        if (i) text += ",";
        text += fmt::format("{}", ids[i]);
    }
    if (shown < ids.size()) text += fmt::format(" +{}", ids.size() - shown);
    return text;
}

} // namespace

PhysicsPopup* PhysicsPopup::create() {
    if (!paimon::modules::isEnabled("paimbnails.physics.editor")) return nullptr;
    auto* popup = new PhysicsPopup();
    if (popup && popup->init()) {
        popup->autorelease();
        return popup;
    }
    CC_SAFE_DELETE(popup);
    return nullptr;
}

bool PhysicsPopup::init() {
    if (!PaimonPopup::init(kPopupWidth, kPopupHeight)) return false;
    setID("physics-lab-popup"_spr);
    setTitle(tx("Simulador de Fisicas", "Physics Simulator"));
    addInfoButton(tx("Simulador de fisicas", "Physics simulator"),
        tx(
            "Captura objetos del editor como cuerpos y simula su fisica. "
            "<cg>Elegir A/B</c> definen los dos cuerpos y <cy>+ Din / + Fijo</c> "
            "agregan mas. En la vista toca un objeto para elegirlo, arrastra para "
            "mover la camara y usa la rueda para el zoom. La barra junto a la vista "
            "tiene zoom, encuadre, <cy>hitboxes</c>, el cambio <cy>dinamico/fijo</c> "
            "y el <cy>engranaje</c> con los ajustes de cada cuerpo. <cg>Previsualizar</c> "
            "reproduce la simulacion y <cg>Compilar GD</c> la convierte en objetos nativos.",
            "Capture editor objects as bodies and simulate their physics. "
            "<cg>Pick A/B</c> define the two main bodies and <cy>+ Dyn / + Static</c> "
            "add more. In the preview, tap an object to select it, drag to pan "
            "the camera, and scroll to zoom. The side rail provides zoom, fit, "
            "<cy>hitboxes</c>, the <cy>dynamic/static</c> toggle, and the <cy>gear</c> "
            "for per-body settings. <cg>Preview</c> plays the simulation and "
            "<cg>Bake GD</c> compiles it into native GD objects."
        ));
    addCorners(SideArtStyle::PopupGold);
    m_config = loadConfig();

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(menu, 5);
    WeakRef<PhysicsPopup> self = this;

    buildPreviewPanel(menu);
    buildBodiesPanel(menu);
    buildWorldPanel(menu);

    struct Action {
        char const* icon;
        char const* fallback;
        char const* text;
        char const* texture;
        float x;
        float width;
        void (PhysicsPopup::*run)();
    };
    for (auto const& action : std::array<Action, 4>{{
        {"paim_ui_trash.png", "GJ_trashBtn_001.png", tx("Limpiar", "Clear"), "GJ_button_06.png",
            60.f, 92.f, &PhysicsPopup::clearBodies},
        {"paim_ui_undo.png", "GJ_undoBtn_001.png", tx("Quitar ultimo", "Remove last"), "GJ_button_04.png",
            171.f, 118.f, &PhysicsPopup::removeLast},
        {"paim_ui_play.png", "GJ_playEditorBtn_001.png", tx("Previsualizar", "Preview"), "GJ_button_02.png",
            308.f, 128.f, &PhysicsPopup::preview},
        {"paim_ui_hammer.png", "GJ_hammerIcon_001.png", tx("Compilar GD", "Bake GD"), "GJ_button_01.png",
            442.f, 128.f, &PhysicsPopup::bake},
    }}) {
        auto const run = action.run;
        auto button = kit::pill(action.icon, action.fallback, action.text, action.texture,
            {action.width, kActionHeight}, [self, run] {
                if (auto popup = self.lock()) (popup.data()->*run)();
            });
        button.button->setPosition({action.x, kActionY});
        menu->addChild(button.button);
    }

    m_mainLayer->addChild(kit::inset({kStatusX, kStatusY, kStatusWidth, kStatusHeight}, 90));
    m_statusIcon = kit::glyph("paim_ui_badge.png", "GJ_infoIcon_001.png", 10.f);
    m_statusIcon->setPosition({kStatusX + 11.f, kStatusY + kStatusHeight * 0.5f});
    m_mainLayer->addChild(m_statusIcon, 1);
    m_statusLabel = kit::label("", "bigFont.fnt", 0.3f);
    m_statusLabel->setAlignment(kCCTextAlignmentCenter);
    m_statusLabel->setPosition({
        kStatusX + 20.f + (kStatusWidth - 24.f) * 0.5f,
        kStatusY + kStatusHeight * 0.5f + 0.5f,
    });
    m_mainLayer->addChild(m_statusLabel, 1);

    setMouseEnabled(true);
    refreshBodies();
    refreshValues();
    if (auto captured = PhysicsWorkspace::get().resolve(editorUI(), m_config); captured.isOk()) {
        m_resolved = captured.unwrap();
        rebuildPreview();
        updateFocusLabel();
    }
    if (PhysicsWorkspace::get().empty()) {
        setStatus(
            tx(
                "Sin cuerpos: pulsa Elegir A, selecciona los objetos en el editor y vuelve a abrir.",
                "No bodies: press Pick A, select objects in the editor, and reopen."
            ),
            {255, 205, 95}
        );
    } else {
        setStatus(
            tx(
                "Listo: toca un objeto para elegirlo y afinalo con el engranaje. "
                "Arrastra la vista, usa la rueda para el zoom y la barra lateral para las hitboxes.",
                "Ready: tap an object to select it and tune it with the gear. "
                "Drag to pan, scroll to zoom, and use the side rail for hitboxes."
            ),
            {170, 225, 185}
        );
    }
    schedule(schedule_selector(PhysicsPopup::tick));
    return true;
}

void PhysicsPopup::buildPreviewPanel(CCMenu* menu) {
    WeakRef<PhysicsPopup> self = this;

    m_mainLayer->addChild(kit::inset({kPreviewX, kPreviewY, kPreviewWidth, kPreviewHeight}, 220));

    float const clipWidth = kPreviewWidth - kPreviewClipInset * 2.f;
    float const clipHeight = kPreviewHeight - kPreviewClipInset * 2.f;
    auto* previewClip = CCClippingNode::create();
    previewClip->setPosition({kPreviewX + kPreviewClipInset, kPreviewY + kPreviewClipInset});
    previewClip->setContentSize({clipWidth, clipHeight});
    m_mainLayer->addChild(previewClip, 2);

    auto* stencil = CCLayerColor::create({255, 255, 255, 255}, clipWidth, clipHeight);
    previewClip->setStencil(stencil);

    buildPreviewScenery(previewClip, clipWidth, clipHeight);

    m_previewWorld = CCNode::create();
    previewClip->addChild(m_previewWorld, 3);

    auto* focusBar = CCLayerColor::create({0, 0, 0, 110}, clipWidth, kFocusBarHeight);
    focusBar->setPosition({0.f, clipHeight - kFocusBarHeight});
    previewClip->addChild(focusBar, 5);

    float const focusY = kPreviewY + kPreviewHeight - kPreviewClipInset - kFocusBarHeight * 0.5f;
    m_focusLabel = kit::label(tx("Vista: todos | x1.0", "View: all | x1.0"), "goldFont.fnt", 0.34f);
    m_focusLabel->setPosition({kPreviewX + kPreviewWidth * 0.5f, focusY + 1.4f});
    m_mainLayer->addChild(m_focusLabel, 6);

    for (int direction : {-1, 1}) {
        auto* arrow = kit::arrowButton(direction > 0, 10.f, [self, direction] {
            if (auto popup = self.lock()) popup->cycleFocus(direction);
        });
        arrow->setPosition({
            direction < 0 ? kPreviewX + 12.f : kPreviewX + kPreviewWidth - 12.f,
            focusY,
        });
        menu->addChild(arrow);
    }

    // the rail sits beside the preview so the controls never cover the simulation.
    m_mainLayer->addChild(kit::inset({kRailX, kPreviewY, kRailWidth, kPreviewHeight}, 90));
    std::vector<CCMenuItem*> tools;
    struct Zoom {
        char const* icon;
        char const* fallback;
        float factor;
    };
    for (auto const& zoom : std::array<Zoom, 3>{{
        {"paim_ui_zoomIn.png", "GJ_zoomInBtn_001.png", kZoomStep},
        {"paim_ui_zoomOut.png", "GJ_zoomOutBtn_001.png", 1.f / kZoomStep},
        {"paim_ui_fit.png", "GJ_resetBtn_001.png", 0.f},
    }}) {
        float const factor = zoom.factor;
        tools.push_back(kit::toolButton(zoom.icon, zoom.fallback, EditorBaseColor::LightBlue,
            kToolSize, [self, factor] {
                auto popup = self.lock();
                if (!popup) return;
                if (factor > 0.f) popup->adjustZoom(factor);
                else popup->resetView();
            }));
    }
    tools.push_back(kit::toolToggle("paim_phys_hitbox.png", "GJ_checkOn_001.png",
        EditorBaseColor::Cyan, kToolSize, m_showHitboxes, [self](bool) {
            if (auto popup = self.lock()) popup->toggleHitboxes();
        }));
    tools.push_back(kit::toolButton("paim_phys_ball.png", "GJ_colorBtn_001.png",
        EditorBaseColor::Orange, kToolSize, [self] {
            if (auto popup = self.lock()) popup->toggleFocusedMotion();
        }));
    tools.push_back(kit::toolButton("paim_anim_gear.png", "GJ_optionsBtn_001.png",
        EditorBaseColor::Magenta, kToolSize, [self] {
            if (auto popup = self.lock()) popup->openBodyEditor();
        }));
    for (std::size_t i = 0; i < tools.size(); ++i) {
        if (!tools[i]) continue;
        tools[i]->setPosition({
            kRailX + kRailWidth * 0.5f,
            kPreviewY + kPreviewHeight - 11.f - static_cast<float>(i) * kToolPitch,
        });
        menu->addChild(tools[i]);
    }
}

void PhysicsPopup::buildBodiesPanel(CCMenu* menu) {
    WeakRef<PhysicsPopup> self = this;
    m_mainLayer->addChild(kit::inset({kPreviewX, kBodiesY, kLeftWidth, kBodiesHeight}, 70));

    auto row = [&](char const* icon, ccColor3B color, float y) {
        auto* marker = kit::glyph(icon, "GJ_colorBtn_001.png", 12.f, color);
        marker->setPosition({kPreviewX + 12.f, y});
        m_mainLayer->addChild(marker);
        auto* text = kit::label("-", "bigFont.fnt", kBodyLabelScale, color);
        text->setAnchorPoint({0.f, 0.5f});
        text->setPosition({kPreviewX + 22.f, y + 0.6f});
        m_mainLayer->addChild(text);
        return text;
    };
    m_bodyALabel = row("paim_phys_ball.png", kit::tint::cyan, kBodyARowY);
    m_otherBodiesLabel = row("paim_phys_anchor.png", kit::tint::orange, kBodyBRowY);

    m_bodyMode = kit::pill("paim_phys_anchor.png", "GJ_colorBtn_001.png", tx("B: fijo", "B: static"),
        "GJ_button_05.png", {kBodyModeWidth, 16.f}, [self] {
            if (auto popup = self.lock()) popup->toggleBMotion();
        }, "bigFont.fnt");
    m_bodyMode.button->setPosition({
        kPreviewX + kLeftWidth - 6.f - kBodyModeWidth * 0.5f, kBodyBRowY,
    });
    menu->addChild(m_bodyMode.button);

    struct Capture {
        char const* icon;
        char const* text;
        char const* texture;
        ccColor3B color;
        CaptureRole role;
    };
    float const width = (kLeftWidth - 12.f - 3.f * 4.f) / 4.f;
    float x = kPreviewX + 6.f + width * 0.5f;
    for (auto const& capture : std::array<Capture, 4>{{
        {"paim_phys_capture.png", tx("Elegir A", "Pick A"), "GJ_button_02.png", kit::tint::white,
            CaptureRole::ReplaceA},
        {"paim_phys_capture.png", tx("Elegir B", "Pick B"), "GJ_button_05.png", kit::tint::orange,
            CaptureRole::ReplaceB},
        {"paim_phys_addDyn.png", tx("+ Din", "+ Dyn"), "GJ_button_04.png", kit::tint::cyan,
            CaptureRole::AddDynamic},
        {"paim_phys_addStatic.png", tx("+ Fijo", "+ Static"), "GJ_button_04.png", kit::tint::orange,
            CaptureRole::AddStatic},
    }}) {
        auto const role = capture.role;
        auto button = kit::pill(capture.icon, "GJ_plus2Btn_001.png", capture.text,
            capture.texture, {width, 18.f}, [self, role] {
                if (auto popup = self.lock()) popup->beginCapture(role);
            }, "bigFont.fnt", capture.color);
        button.button->setPosition({x, kCaptureRowY});
        menu->addChild(button.button);
        x += width + 4.f;
    }
}

void PhysicsPopup::buildWorldPanel(CCMenu* menu) {
    WeakRef<PhysicsPopup> self = this;
    float const top = kPreviewY + kPreviewHeight;
    m_mainLayer->addChild(kit::inset({kWorldX, kBodiesY, kWorldWidth, top - kBodiesY}, 70));

    auto* heading = kit::header("paim_phys_world.png", "GJ_infoIcon_001.png", tx("Mundo", "World"),
        kWorldWidth - 8.f);
    heading->setPosition({kWorldX + 4.f, top - 22.f});
    m_mainLayer->addChild(heading);

    std::array<kit::StepperSpec, 9> const rows{{
        {"paim_phys_gravity.png", "GJ_arrow_02_001.png", tx("Gravedad", "Gravity"), kit::tint::red},
        {"paim_phys_bounce.png", "GJ_plus2Btn_001.png", tx("Rebote", "Bounce"), kit::tint::green},
        {"paim_phys_friction.png", "GJ_plus2Btn_001.png", tx("Friccion", "Friction"), kit::tint::yellow},
        {"paim_phys_drag.png", "GJ_plus2Btn_001.png", tx("Arrastre", "Air drag"), kit::tint::sky},
        {"paim_ui_clock.png", "GJ_timeIcon_001.png", tx("Duracion", "Duration"), kit::tint::cream},
        {"paim_phys_velX.png", "GJ_arrow_02_001.png", tx("Velocidad X", "Velocity X"), kit::tint::cyan},
        {"paim_phys_velY.png", "GJ_arrow_02_001.png", tx("Velocidad Y", "Velocity Y"), kit::tint::cyan},
        {"paim_phys_spin.png", "GJ_updateBtn_001.png", tx("Giro inicial", "Initial spin"), kit::tint::violet},
        {"paim_phys_quality.png", "GJ_plus2Btn_001.png", tx("Calidad", "Quality"), kit::tint::pink},
    }};
    float const firstRow = top - 25.f - kWorldRowHeight;
    for (std::size_t field = 0; field < rows.size(); ++field) {
        CCRect const area{
            kWorldX + 4.f,
            firstRow - static_cast<float>(field) * kWorldRowHeight,
            kWorldWidth - 8.f,
            kWorldRowHeight,
        };
        int const index = static_cast<int>(field);
        m_valueLabels[field] = kit::stepper(m_mainLayer, menu, rows[field], area, field % 2 == 0,
            [self, index](int direction) {
                if (auto popup = self.lock()) popup->adjust(index, direction);
            });
    }
}

void PhysicsPopup::onClose(CCObject* sender) {
    saveConfig(m_config);
    Popup::onClose(sender);
}

EditorUI* PhysicsPopup::editorUI() const {
    auto* editor = LevelEditorLayer::get();
    return editor ? editor->m_editorUI : nullptr;
}

void PhysicsPopup::beginCapture(CaptureRole role) {
    PhysicsWorkspace::get().beginCapture(role);
    char const* name = role == CaptureRole::ReplaceA ? "A" :
        role == CaptureRole::ReplaceB ? "B" :
        role == CaptureRole::AddDynamic ? tx("dinamico extra", "extra dynamic") : tx("fijo extra", "extra static");
    PaimonNotify::show(
        fmt::format(fmt::runtime(tx("Selecciona el cuerpo {} y vuelve a abrir Fisicas.", "Select body {} and reopen Physics.")), name),
        NotificationIcon::Info,
        4.f
    );
    onClose(nullptr);
}

void PhysicsPopup::toggleBMotion() {
    auto result = PhysicsWorkspace::get().toggleMotion(1);
    if (result.isErr()) {
        setStatus(result.unwrapErr(), {255, 190, 100});
        return;
    }
    m_playing = false;
    m_trace = {};
    m_resolved.clear();
    m_selectedObject = -1;
    rebuildPreview();
    refreshBodies();
    setStatus(
        result.unwrap() == Motion::Dynamic
            ? tx("B ahora es dinamico; su salida se elige desde el engranaje.", "B is now dynamic; choose its output from the gear.")
            : tx("B ahora funciona como colisionador fijo.", "B now acts as a static collider."),
        {170, 225, 185}
    );
}

void PhysicsPopup::clearBodies() {
    PhysicsWorkspace::get().clear();
    m_resolved.clear();
    m_trace = {};
    m_playing = false;
    m_focusIndex = -1;
    m_selectedObject = -1;
    m_zoom = 1.f;
    m_manualCamera = false;
    rebuildPreview();
    updateFocusLabel();
    refreshBodies();
    setStatus(tx("Cuerpos borrados. Pulsa Elegir A y elige los objetos en el editor.", "Bodies cleared. Press Pick A and select objects in the editor."), {255, 205, 95});
}

void PhysicsPopup::preview() {
    if (!runSimulation()) return;
    m_playing = true;
    m_elapsed = 0.f;
    std::size_t bakedDynamics = std::ranges::count_if(m_resolved, [](auto const& body) {
        return body.spec.motion == Motion::Dynamic &&
            body.native.backend == PhysicsBackend::Baked;
    });
    std::size_t reactiveDynamics = std::ranges::count_if(m_resolved, [](auto const& body) {
        return body.spec.motion == Motion::Dynamic &&
            body.native.backend == PhysicsBackend::Reactive;
    });
    std::size_t const bakedEstimate = bakedDynamics * (m_trace.frames.size() + 1);
    std::vector<NativeBodyInput> nativeInputs;
    nativeInputs.reserve(m_resolved.size());
    for (auto const& body : m_resolved) {
        NativeBodyInput input;
        input.spec = body.spec;
        input.settings = body.native;
        input.objectCount = body.objects.size();
        for (auto const& visual : body.visuals) input.objectOffsets.push_back(visual.offset);
        nativeInputs.push_back(std::move(input));
    }
    auto const nativeEstimate = reactiveDynamics > 0
        ? estimateNativeRequirements(nativeInputs, m_config.gravity, m_config.airDrag)
            .estimatedObjects
        : 0;
    ShapeCounts shapes;
    for (auto const& body : m_resolved) {
        shapes.boxes += body.shapes.boxes;
        shapes.ramps += body.shapes.ramps;
        shapes.rounds += body.shapes.rounds;
        shapes.hulls += body.shapes.hulls;
    }
    // a body on the trigger backend is drawn with the graph's own model, and a
    // preset that waits for the player has nothing to move it in the lab.
    std::size_t const waiting = std::ranges::count_if(m_resolved, [&](auto const& body) {
        return body.spec.motion == Motion::Dynamic &&
            body.native.backend == PhysicsBackend::Reactive &&
            nativeNeedsPlayer(body.native, body.spec, m_config.gravity);
    });
    std::string backends;
    if (reactiveDynamics > 0) {
        backends = fmt::format(fmt::runtime(tx(" | {} con triggers", " | {} with triggers")), reactiveDynamics);
        if (waiting > 0) backends += fmt::format(fmt::runtime(tx(", {} esperan al jugador", ", {} wait for player")), waiting);
    }
    setStatus(
        fmt::format(
            fmt::runtime(tx(
                "{} cuerpos | {} bloques + {} rampas + {} redondos + {} siluetas | {} impactos | "
                "impulso pico {:.1f} | {} frames{} | hasta {} objetos GD ({} baked + ~{} nativos)",
                "{} bodies | {} blocks + {} slopes + {} circles + {} hulls | {} impacts | "
                "peak impulse {:.1f} | {} frames{} | up to {} GD objects ({} baked + ~{} native)"
            )),
            m_resolved.size(), shapes.boxes, shapes.ramps, shapes.rounds, shapes.hulls,
            m_trace.impacts, m_trace.peakImpulse, m_trace.frames.size(), backends,
            bakedEstimate + nativeEstimate, bakedEstimate, nativeEstimate
        ),
        {170, 225, 185}
    );
}

void PhysicsPopup::bake() {
    if (!runSimulation()) return;
    auto result = emitToEditor(editorUI(), m_resolved, m_trace, m_config);
    if (result.isErr()) {
        setStatus(result.unwrapErr(), {255, 120, 120});
        return;
    }
    auto const report = result.unwrap();
    setStatus(
        fmt::format(
            fmt::runtime(tx(
                "Compilado GD: {} keyframes + {} triggers ({} fisica, {} colision) + "
                "{} bloques, {} grupos.",
                "Baked GD: {} keyframes + {} triggers ({} physics, {} collision) + "
                "{} blocks, {} groups."
            )),
            report.keyframes, report.triggers, report.physicsTriggers,
            report.collisionTriggers, report.collisionBlocks, report.groups
        ),
        {135, 255, 150}
    );
    PaimonNotify::show(tx("Fisicas compiladas a objetos nativos de GD.", "Physics compiled to native GD objects."), NotificationIcon::Success);
}

void PhysicsPopup::removeLast() {
    auto result = removeLastEmission(editorUI());
    if (result.isErr()) {
        setStatus(result.unwrapErr(), {255, 190, 100});
        return;
    }
    setStatus(
        fmt::format(fmt::runtime(tx("Se quitaron {} objetos de la ultima salida.", "Removed {} objects from the last output.")), result.unwrap()),
        {170, 225, 185}
    );
}

void PhysicsPopup::adjust(int field, int direction) {
    switch (field) {
        case 0: m_config.gravity = std::clamp(m_config.gravity + direction * 100.f, -2000.f, 2000.f); break;
        case 1: m_config.restitution = std::clamp(m_config.restitution + direction * 0.05f, 0.f, 1.f); break;
        case 2: m_config.friction = std::clamp(m_config.friction + direction * 0.05f, 0.f, 1.f); break;
        case 3: m_config.airDrag = std::clamp(m_config.airDrag + direction * 0.02f, 0.f, 1.f); break;
        case 4: m_config.duration = std::clamp(m_config.duration + direction * 0.5f, 0.5f, 10.f); break;
        case 5: m_config.velocityX = std::clamp(m_config.velocityX + direction * 50.f, -1500.f, 1500.f); break;
        case 6: m_config.velocityY = std::clamp(m_config.velocityY + direction * 50.f, -1500.f, 1500.f); break;
        case 7: m_config.spinDegrees = std::clamp(m_config.spinDegrees + direction * 15.f, -720.f, 720.f); break;
        case 8: m_config.sampleRate = std::clamp(m_config.sampleRate + direction * 10, 10, 40); break;
        default: return;
    }
    saveConfig(m_config);
    refreshValues();
    m_playing = false;
}

bool PhysicsPopup::runSimulation() {
    auto* ui = editorUI();
    auto result = PhysicsWorkspace::get().resolve(ui, m_config);
    if (result.isErr()) {
        setStatus(result.unwrapErr(), {255, 120, 120});
        return false;
    }
    m_resolved = result.unwrap();
    std::vector<BodySpec> specs;
    std::vector<NativeBodySettings> settings;
    specs.reserve(m_resolved.size());
    settings.reserve(m_resolved.size());
    for (auto const& body : m_resolved) {
        specs.push_back(body.spec);
        settings.push_back(body.native);
    }
    m_trace = simulateWorkspace(specs, settings, simulationOptions(m_config));
    if (m_trace.exhausted) {
        m_trace = {};
        m_playing = false;
        setStatus(
            tx(
                "La simulacion pesa demasiado para resolverla sin congelar el editor. "
                "Baja la duracion o la calidad, o captura menos objetos.",
                "The simulation is too heavy to solve without freezing the editor. "
                "Lower duration or quality, or capture fewer objects."
            ),
            {255, 120, 120}
        );
        return false;
    }
    if (m_trace.frames.size() < 2) {
        setStatus(tx("El solver no produjo suficientes frames.", "The solver did not produce enough frames."), {255, 120, 120});
        return false;
    }
    if (m_focusIndex >= static_cast<int>(m_resolved.size())) m_focusIndex = -1;
    rebuildPreview();
    updateFocusLabel();
    return true;
}

void PhysicsPopup::refreshValues() {
    std::array<std::string, 9> const values{
        fmt::format("{:.0f}", m_config.gravity),
        fmt::format("{:.2f}", m_config.restitution),
        fmt::format("{:.2f}", m_config.friction),
        fmt::format("{:.2f}", m_config.airDrag),
        fmt::format("{:.1f} s", m_config.duration),
        fmt::format("{:.0f}", m_config.velocityX),
        fmt::format("{:.0f}", m_config.velocityY),
        fmt::format("{:.0f} deg/s", m_config.spinDegrees),
        fmt::format("{} Hz", m_config.sampleRate),
    };
    for (std::size_t i = 0; i < values.size(); ++i) {
        kit::setValue(m_valueLabels[i], values[i]);
    }
}

void PhysicsPopup::refreshBodies() {
    auto const& bodies = PhysicsWorkspace::get().bodies();
    auto setBodyLabels = [&](std::string const& a, std::string const& others) {
        m_bodyALabel->setString(a.c_str());
        m_bodyALabel->limitLabelWidth(kBodyALabelWidth, kBodyLabelScale, 0.18f);
        m_otherBodiesLabel->setString(others.c_str());
        m_otherBodiesLabel->limitLabelWidth(kBodyBLabelWidth, kBodyLabelScale, 0.18f);
    };
    bool const bDynamic = bodies.size() > 1 && bodies[1].motion == Motion::Dynamic;
    kit::setPillText(m_bodyMode, bDynamic ? tx("B: dinamico", "B: dynamic") : tx("B: fijo", "B: static"));
    kit::setPillIcon(m_bodyMode, bDynamic ? "paim_phys_ball.png" : "paim_phys_anchor.png",
        "GJ_colorBtn_001.png");
    if (bodies.empty()) {
        setBodyLabels(
            tx("A: sin capturar", "A: not captured"),
            tx("B / multiples: sin capturar", "B / extras: not captured")
        );
        return;
    }

    auto const& a = bodies.front();
    auto const bodyA = fmt::format(
        fmt::runtime(tx("A: {} objeto{} | {} | {}", "A: {} object{}{} | {} | {}")),
        liveObjectCount(a), liveObjectCount(a) == 1 ? "" : "s",
        a.exactGroup > 0
            ? fmt::format(fmt::runtime(tx("grupo {}", "group {}")), a.exactGroup)
            : tx("grupo automatico", "auto group"),
        a.motion == Motion::Static
            ? std::string(tx("fijo", "static"))
            : fmt::format("{}:{}", backendName(a.native.backend), presetName(a.native.preset))
    );

    std::size_t dynamicCount = 0;
    std::size_t staticCount = 0;
    std::size_t objectCount = 0;
    for (std::size_t i = 1; i < bodies.size(); ++i) {
        objectCount += liveObjectCount(bodies[i]);
        if (bodies[i].motion == Motion::Dynamic) ++dynamicCount;
        else ++staticCount;
    }
    setBodyLabels(bodyA, fmt::format(
        fmt::runtime(tx("B+: {} fijos + {} dinamicos | {} obj", "B+: {} static + {} dynamic | {} obj")),
        staticCount, dynamicCount, objectCount
    ));
}

// backgrounds are loose files and colours come from the editor's own nodes, so
// the panel matches the level being built.
void PhysicsPopup::buildPreviewScenery(CCNode* clip, float width, float height) {
    auto* editor = LevelEditorLayer::get();
    auto* gameManager = GameManager::sharedState();
    // gd numbers its backgrounds from one; index zero asks for a file that does
    // not exist and the panel stayed black waiting for it.
    int const backgroundIndex = std::max(
        1, editor && editor->m_levelSettings ? editor->m_levelSettings->m_backgroundIndex : 1
    );

    auto* background = paimon::SpriteHelper::safeCreate(gameManager->getBGTexture(backgroundIndex));
    if (!background) {
        log::warn("[PhysicsLab] sin textura de fondo para el indice {}", backgroundIndex);
        background = paimon::SpriteHelper::safeCreate("game_bg_01_001.png");
    }
    if (background) {
        auto const size = background->getContentSize();
        if (size.width > 0.f && size.height > 0.f) {
            background->setScale(std::max(width / size.width, height / size.height));
            background->setPosition({width * 0.5f, height * 0.5f});
            if (editor && editor->m_background) {
                background->setColor(liftDark(editor->m_background->getColor()));
            }
            clip->addChild(background, 0);
        }
    }
    if (editor && editor->m_groundLayer && editor->m_groundLayer->m_ground1Sprite) {
        m_groundColor = liftDark(editor->m_groundLayer->m_ground1Sprite->getColor());
    }

    clip->addChild(CCLayerColor::create({0, 0, 0, 45}, width, height), 2);
}

// the ground sits at y = 0 in level coordinates so it scrolls with the camera;
// glued to the panel bottom, bodies fell straight through it.
void PhysicsPopup::addWorldGround() {
    auto* fill = CCLayerColor::create(
        {m_groundColor.r, m_groundColor.g, m_groundColor.b, 235},
        kWorldGroundWidth, kWorldGroundHeight
    );
    fill->setPosition({-kWorldGroundWidth * 0.5f, -kWorldGroundHeight});
    m_previewWorld->addChild(fill, -3);

    // the level's own ground tile repeated across the world. it is a loose
    // texture rather than a sheet frame, so gl_repeat tiles it directly.
    auto* editor = LevelEditorLayer::get();
    auto* source = editor && editor->m_groundLayer
        ? editor->m_groundLayer->m_ground1Sprite
        : nullptr;
    if (auto* texture = source ? source->getTexture() : nullptr) {
        ccTexParams params{GL_LINEAR, GL_LINEAR, GL_REPEAT, GL_REPEAT};
        texture->setTexParameters(&params);
        auto* tile = CCSprite::createWithTexture(texture);
        tile->setTextureRect({0.f, 0.f, kWorldGroundWidth, texture->getContentSize().height});
        tile->setAnchorPoint({0.5f, 1.f});
        tile->setColor(m_groundColor);
        m_previewWorld->addChild(tile, -2);
    }

    m_groundLine = CCLayerColor::create({255, 255, 255, 120}, kWorldGroundWidth, 1.f);
    m_previewWorld->addChild(m_groundLine, -1);
}

void PhysicsPopup::rebuildPreview() {
    if (!m_previewWorld) return;
    m_previewWorld->removeAllChildren();
    m_bodyContainers.clear();
    m_outlineNodes.clear();
    m_pathDraw = nullptr;
    m_groundLine = nullptr;
    if (m_resolved.empty()) return;

    refreshCameraScale();
    addWorldGround();

    m_pathDraw = CCDrawNode::create();
    m_previewWorld->addChild(m_pathDraw, 0);

    for (std::size_t i = 0; i < m_resolved.size(); ++i) {
        auto const& body = m_resolved[i];
        auto* container = CCNode::create();
        m_previewWorld->addChild(container, body.spec.motion == Motion::Dynamic ? 2 : 1);

        for (auto const& visual : body.visuals) {
            auto* art = buildObjectArt(visual);
            if (!art) continue;
            art->setPosition({visual.offset.x, visual.offset.y});
            container->addChild(art, visual.zOrder);
        }

        auto* outline = CCDrawNode::create();
        container->addChild(outline, 1000);
        m_outlineNodes.push_back(outline);
        m_bodyContainers.push_back(container);
    }

    refreshOverlays();
    drawPreview(playbackTime(), 0.f);
}

void PhysicsPopup::refreshCameraScale() {
    if (m_resolved.empty()) {
        m_camScale = 1.f;
        return;
    }
    float minX = std::numeric_limits<float>::max();
    float minY = std::numeric_limits<float>::max();
    float maxX = std::numeric_limits<float>::lowest();
    float maxY = std::numeric_limits<float>::lowest();
    for (std::size_t i = 0; i < m_resolved.size(); ++i) {
        if (m_focusIndex >= 0 && static_cast<int>(i) != m_focusIndex) continue;
        auto const& spec = m_resolved[i].spec;
        for (auto const& fixture : spec.fixtures) {
            minX = std::min(minX, spec.position.x + fixture.offset.x - fixture.halfSize.x);
            minY = std::min(minY, spec.position.y + fixture.offset.y - fixture.halfSize.y);
            maxX = std::max(maxX, spec.position.x + fixture.offset.x + fixture.halfSize.x);
            maxY = std::max(maxY, spec.position.y + fixture.offset.y + fixture.halfSize.y);
        }
    }
    // the fit covers the bodies' own size only; the trajectory length (and thus
    // the duration) must never shrink the view.
    float const width = std::max(maxX - minX, 1.f);
    float const height = std::max(maxY - minY, 1.f);
    float const usableHeight = kPreviewHeight - kPreviewClipInset * 2.f - 18.f;
    m_camScale = std::clamp(
        std::min((kPreviewWidth - 26.f) / width, usableHeight / height),
        0.004f, 6.f
    );
}

float PhysicsPopup::previewScale() const {
    return std::clamp(m_camScale * m_zoom, 0.002f, 24.f);
}

void PhysicsPopup::adjustZoom(float factor) {
    float const next = std::clamp(m_zoom * factor, kMinZoom, kMaxZoom);
    if (std::abs(next - m_zoom) < 0.0001f) return;
    m_zoom = next;
    refreshOverlays();
    updateFocusLabel();
    drawPreview(playbackTime(), 0.f);
}

void PhysicsPopup::resetView() {
    m_zoom = 1.f;
    m_manualCamera = false;
    refreshCameraScale();
    refreshOverlays();
    updateFocusLabel();
    drawPreview(playbackTime(), 0.f);
}

// widths are divided by the view scale to stay a constant thickness on screen.
void PhysicsPopup::refreshOverlays() {
    for (std::size_t i = 0; i < m_outlineNodes.size(); ++i) drawBodyOutline(i);
    drawTrajectory();
    if (m_groundLine) {
        float const height = 2.f / std::max(previewScale(), 0.001f);
        m_groundLine->setContentSize({kWorldGroundWidth, height});
        m_groundLine->setPosition({-kWorldGroundWidth * 0.5f, -height});
    }
}

void PhysicsPopup::toggleHitboxes() {
    m_showHitboxes = !m_showHitboxes;
    refreshOverlays();
    setStatus(
        m_showHitboxes
            ? tx("Hitboxes a la vista: cada cuerpo muestra la forma con la que choca.", "Hitboxes shown: each body displays its collision shape.")
            : tx("Hitboxes ocultas: la vista queda con los objetos del juego solamente.", "Hitboxes hidden: preview shows game objects only."),
        {170, 225, 185}
    );
}

// the gear reaches the same switch, but flipping a body while watching it fall
// is the thing you want one tap away.
void PhysicsPopup::toggleFocusedMotion() {
    if (m_focusIndex < 0 || static_cast<std::size_t>(m_focusIndex) >= m_resolved.size()) {
        setStatus(
            tx("Toca un cuerpo en la vista para poder cambiarlo entre dinamico y fijo.", "Tap a body in the preview to toggle it between dynamic and static."),
            {255, 205, 95}
        );
        return;
    }
    auto& workspace = PhysicsWorkspace::get();
    std::size_t const index = static_cast<std::size_t>(m_focusIndex);
    auto result = workspace.toggleMotion(index);
    if (result.isErr()) {
        setStatus(result.unwrapErr(), {255, 190, 100});
        return;
    }
    bool const dynamic = result.unwrap() == Motion::Dynamic;
    if (auto* material = workspace.material(index);
        material && dynamic && material->gravityScale <= 0.f) {
        material->gravityScale = 1.f;
    }
    reloadBodies();
    setStatus(
        fmt::format(
            fmt::runtime(tx("Cuerpo {} ahora es {}.", "Body {} is now {}.")),
            bodyName(index), dynamic ? tx("dinamico", "dynamic") : tx("fijo", "static")
        ),
        {170, 225, 185}
    );
}

void PhysicsPopup::openBodyEditor() {
    if (m_focusIndex < 0 || static_cast<std::size_t>(m_focusIndex) >= m_resolved.size()) {
        setStatus(
            tx("Toca un objeto en la vista o usa las flechas para elegir un cuerpo.", "Tap an object in the preview or use the arrows to choose a body."),
            {255, 205, 95}
        );
        return;
    }
    WeakRef<PhysicsPopup> self = this;
    auto* popup = PhysicsBodyPopup::create(
        static_cast<std::size_t>(m_focusIndex), m_selectedObject,
        [self] {
            if (auto popup = self.lock()) popup->reloadBodies();
        }
    );
    if (popup) popup->show();
}

// bodies are drawn where the simulation left them, so the pick runs against the
// containers rather than the captured positions.
void PhysicsPopup::selectAt(CCPoint const& location) {
    if (m_bodyContainers.size() != m_resolved.size()) return;
    float const slack = kTapSlack / std::max(previewScale(), 0.001f);
    for (std::size_t index = m_bodyContainers.size(); index-- > 0;) {
        auto const local = m_bodyContainers[index]->convertToNodeSpace(location);
        auto const& fixtures = m_resolved[index].spec.fixtures;
        for (std::size_t slot = 0; slot < fixtures.size(); ++slot) {
            if (!containsPoint(fixtures[slot], local, slack)) continue;
            m_focusIndex = static_cast<int>(index);
            m_selectedObject = static_cast<int>(slot);
            updateFocusLabel();
            refreshOverlays();
            auto const& body = m_resolved[index];
            int const objectID = slot < body.visuals.size() ? body.visuals[slot].objectID : 0;
            setStatus(
                fmt::format(
                    fmt::runtime(tx(
                        "Cuerpo {} | objeto {} de {} (ID {}) | friccion {:.2f} | rebote {:.2f}. "
                        "Usa el engranaje para cambiarlos.",
                        "Body {} | object {} of {} (ID {}) | friction {:.2f} | bounce {:.2f}. "
                        "Use the gear to change them."
                    )),
                    bodyName(index), slot + 1, fixtures.size(), objectID,
                    fixtures[slot].friction >= 0.f ? fixtures[slot].friction : body.spec.friction,
                    fixtures[slot].restitution >= 0.f
                        ? fixtures[slot].restitution
                        : body.spec.restitution
                ),
                {170, 225, 185}
            );
            return;
        }
    }
    m_selectedObject = -1;
    updateFocusLabel();
    refreshOverlays();
}

void PhysicsPopup::reloadBodies() {
    auto result = PhysicsWorkspace::get().resolve(editorUI(), m_config);
    if (result.isErr()) {
        setStatus(result.unwrapErr(), {255, 190, 100});
        return;
    }
    m_playing = false;
    m_trace = {};
    m_resolved = result.unwrap();
    rebuildPreview();
    refreshBodies();
    updateFocusLabel();
    setStatus(tx("Cuerpo actualizado: previsualiza para ver el cambio.", "Body updated: preview to see the change."), {170, 225, 185});
}

void PhysicsPopup::drawBodyOutline(std::size_t index) {
    if (index >= m_outlineNodes.size() || index >= m_resolved.size()) return;
    auto* draw = m_outlineNodes[index];
    draw->clear();
    bool const dynamic = m_resolved[index].spec.motion == Motion::Dynamic;
    bool const focused = m_focusIndex == static_cast<int>(index);
    // with the hitboxes hidden the preview is nothing but the game's own art,
    // so the only outline left is the one marking what the user picked.
    if (!m_showHitboxes && !focused) return;

    ccColor4F const border = dynamic
        ? ccc4f(0.55f, 0.95f, 1.f, focused ? 0.95f : 0.35f)
        : ccc4f(1.f, 0.82f, 0.4f, focused ? 0.95f : 0.35f);
    ccColor4F const fill = ccc4f(1.f, 1.f, 1.f, focused ? 0.06f : 0.f);
    ccColor4F const pickedBorder = ccc4f(1.f, 1.f, 1.f, 0.95f);
    float const borderWidth = (focused ? 1.4f : 0.9f) / std::max(previewScale(), 0.001f);
    auto const& fixtures = m_resolved[index].spec.fixtures;
    for (std::size_t slot = 0; slot < fixtures.size(); ++slot) {
        auto const& fixture = fixtures[slot];
        bool const picked = focused && static_cast<int>(slot) == m_selectedObject;
        if (!m_showHitboxes && !picked) continue;
        if (fixture.radius > 0.f) {
            std::array<CCPoint, kCircleSegments> circle{};
            for (int i = 0; i < kCircleSegments; ++i) {
                float const angle = kTwoPi * static_cast<float>(i) / kCircleSegments;
                circle[static_cast<std::size_t>(i)] = ccp(
                    fixture.offset.x + std::cos(angle) * fixture.radius,
                    fixture.offset.y + std::sin(angle) * fixture.radius
                );
            }
            draw->drawPolygon(
                circle.data(), kCircleSegments, fill, borderWidth,
                picked ? pickedBorder : border
            );
            continue;
        }
        if (fixture.vertexCount >= 3) {
            CCPoint vertices[kMaxVertices]{};
            int const count = std::min(fixture.vertexCount, kMaxVertices);
            for (int i = 0; i < count; ++i) {
                vertices[i] = ccp(
                    fixture.offset.x + fixture.vertices[i].x,
                    fixture.offset.y + fixture.vertices[i].y
                );
            }
            draw->drawPolygon(
                vertices, static_cast<unsigned int>(count), fill, borderWidth,
                picked ? pickedBorder : border
            );
            continue;
        }
        CCPoint vertices[4]{
            {fixture.offset.x - fixture.halfSize.x, fixture.offset.y - fixture.halfSize.y},
            {fixture.offset.x + fixture.halfSize.x, fixture.offset.y - fixture.halfSize.y},
            {fixture.offset.x + fixture.halfSize.x, fixture.offset.y + fixture.halfSize.y},
            {fixture.offset.x - fixture.halfSize.x, fixture.offset.y + fixture.halfSize.y},
        };
        draw->drawPolygon(vertices, 4, fill, borderWidth, picked ? pickedBorder : border);
    }
}

void PhysicsPopup::drawTrajectory() {
    if (!m_pathDraw) return;
    m_pathDraw->clear();
    if (m_trace.frames.size() < 2 || m_resolved.empty()) return;
    std::size_t index = 0;
    if (m_focusIndex >= 0) {
        index = static_cast<std::size_t>(m_focusIndex);
    } else {
        for (std::size_t i = 0; i < m_resolved.size(); ++i) {
            if (m_resolved[i].spec.motion == Motion::Dynamic) {
                index = i;
                break;
            }
        }
    }
    if (index >= m_trace.frames.front().poses.size()) return;
    float const radius = 0.8f / std::max(previewScale(), 0.001f);
    ccColor4F const color = m_focusIndex >= 0
        ? ccc4f(1.f, 1.f, 1.f, 0.35f)
        : ccc4f(0.6f, 0.9f, 1.f, 0.22f);
    CCPoint last{
        m_trace.frames.front().poses[index].position.x,
        m_trace.frames.front().poses[index].position.y,
    };
    for (std::size_t f = 1; f < m_trace.frames.size(); ++f) {
        auto const& position = m_trace.frames[f].poses[index].position;
        CCPoint const point{position.x, position.y};
        m_pathDraw->drawSegment(last, point, radius, color);
        last = point;
    }
}

void PhysicsPopup::cycleFocus(int direction) {
    int const count = static_cast<int>(m_resolved.size());
    int next = m_focusIndex + direction;
    if (next < -1) next = count - 1;
    if (next >= count) next = -1;
    m_focusIndex = count > 0 ? next : -1;
    m_selectedObject = -1;
    m_manualCamera = false;
    updateFocusLabel();
    if (m_resolved.empty()) return;
    refreshCameraScale();
    refreshOverlays();
    drawPreview(playbackTime(), 0.f);
}

void PhysicsPopup::updateFocusLabel() {
    if (!m_focusLabel) return;
    std::string const zoom = fmt::format("x{:.1f}", m_zoom);
    std::string text;
    if (m_focusIndex < 0 || static_cast<std::size_t>(m_focusIndex) >= m_resolved.size()) {
        text = fmt::format(fmt::runtime(tx("Vista: todos | {}", "View: all | {}")), zoom);
    } else {
        std::size_t const index = static_cast<std::size_t>(m_focusIndex);
        auto const& visuals = m_resolved[index].visuals;
        bool const picked = m_selectedObject >= 0 &&
            static_cast<std::size_t>(m_selectedObject) < visuals.size();
        text = fmt::format(
            fmt::runtime(tx("Vista: {} | {} | {}", "View: {} | {} | {}")),
            bodyName(index),
            picked
                ? fmt::format("ID {}", visuals[static_cast<std::size_t>(m_selectedObject)].objectID)
                : objectIDSummary(m_resolved[index]),
            zoom
        );
    }
    m_focusLabel->setString(text.c_str());
    m_focusLabel->limitLabelWidth(166.f, 0.34f, 0.2f);
}

float PhysicsPopup::playbackTime() const {
    if (m_trace.frames.empty()) return 0.f;
    return std::min(m_elapsed, m_trace.frames.back().time);
}

void PhysicsPopup::drawPreview(float time, float dt) {
    if (!m_previewWorld) return;
    if (m_bodyContainers.size() != m_resolved.size() || m_resolved.empty()) return;

    // without a trace the bodies are drawn where the editor has them, so opening
    // the lab already shows what was captured instead of an empty panel.
    bool const animated = !m_trace.frames.empty();
    std::size_t next = 1;
    std::size_t previous = 0;
    float alpha = 0.f;
    if (animated) {
        while (next < m_trace.frames.size() && m_trace.frames[next].time < time) ++next;
        next = std::min(next, m_trace.frames.size() - 1);
        previous = next > 0 ? next - 1 : 0;
        float const span = m_trace.frames[next].time - m_trace.frames[previous].time;
        alpha = span > 0.0001f
            ? std::clamp((time - m_trace.frames[previous].time) / span, 0.f, 1.f)
            : 0.f;
    }

    Vec2 target{};
    int tracked = 0;
    for (std::size_t i = 0; i < m_resolved.size(); ++i) {
        Vec2 position = m_resolved[i].spec.position;
        float angle = m_resolved[i].spec.angle;
        if (animated) {
            auto const& a = m_trace.frames[previous].poses[i];
            auto const& b = m_trace.frames[next].poses[i];
            position = {
                a.position.x + (b.position.x - a.position.x) * alpha,
                a.position.y + (b.position.y - a.position.y) * alpha,
            };
            angle = a.angle + (b.angle - a.angle) * alpha;
        }

        auto* container = m_bodyContainers[i];
        container->setPosition({position.x, position.y});
        container->setRotation(-angle * kRadiansToDegrees);

        bool const track = m_focusIndex >= 0
            ? static_cast<int>(i) == m_focusIndex
            : m_resolved[i].spec.motion == Motion::Dynamic;
        if (track) {
            target.x += position.x;
            target.y += position.y;
            ++tracked;
        }
    }
    // dragging the preview takes the camera off the bodies until the reset button
    // hands it back.
    if (tracked && !m_manualCamera) {
        float const blend = dt > 0.f ? std::min(1.f, dt * kCamFollow) : 1.f;
        m_camera.x += (target.x / tracked - m_camera.x) * blend;
        m_camera.y += (target.y / tracked - m_camera.y) * blend;
    }

    float const clipWidth = kPreviewWidth - kPreviewClipInset * 2.f;
    float const clipHeight = kPreviewHeight - kPreviewClipInset * 2.f;
    float const scale = previewScale();
    m_previewWorld->setScale(scale);
    m_previewWorld->setPosition({
        clipWidth * 0.5f - m_camera.x * scale,
        clipHeight * 0.5f - m_camera.y * scale,
    });
}

bool PhysicsPopup::ccTouchBegan(CCTouch* touch, CCEvent* event) {
    CCRect const preview{kPreviewX, kPreviewY, kPreviewWidth, kPreviewHeight};
    if (m_mainLayer && preview.containsPoint(m_mainLayer->convertToNodeSpace(touch->getLocation()))) {
        m_panning = true;
        return true;
    }
    return FLAlertLayer::ccTouchBegan(touch, event);
}

void PhysicsPopup::ccTouchMoved(CCTouch* touch, CCEvent* event) {
    if (!m_panning) {
        FLAlertLayer::ccTouchMoved(touch, event);
        return;
    }
    auto const delta = touch->getDelta();
    if (std::abs(delta.x) < 0.01f && std::abs(delta.y) < 0.01f) return;
    float const scale = std::max(previewScale(), 0.001f);
    m_manualCamera = true;
    m_camera.x -= delta.x / scale;
    m_camera.y -= delta.y / scale;
    drawPreview(playbackTime(), 0.f);
}

void PhysicsPopup::ccTouchEnded(CCTouch* touch, CCEvent* event) {
    if (m_panning) {
        m_panning = false;
        // a finger that never left where it started is picking an object, not
        // dragging the view.
        if (ccpDistance(touch->getLocation(), touch->getStartLocation()) <= kTapSlack) {
            selectAt(touch->getLocation());
        }
        return;
    }
    FLAlertLayer::ccTouchEnded(touch, event);
}

void PhysicsPopup::ccTouchCancelled(CCTouch* touch, CCEvent* event) {
    m_panning = false;
    FLAlertLayer::ccTouchCancelled(touch, event);
}

bool PhysicsPopup::scrollWheel(float vertical, float horizontal) {
    float const steps = paimon::smoothscroll::SmoothScrollController::get()
        .filteredZoomSteps(vertical, horizontal);
    if (std::abs(steps) < 0.000001f) return true;

    float const baseFactor = steps > 0.f ? kScrollZoomIn : kScrollZoomOut;
    adjustZoom(std::pow(baseFactor, std::abs(steps)));
    return true;
}

void PhysicsPopup::tick(float dt) {
    if (!m_playing || m_trace.frames.empty()) return;
    m_elapsed += dt;
    float const duration = m_trace.frames.back().time;
    if (m_elapsed > duration + 0.45f) m_elapsed = 0.f;
    drawPreview(playbackTime(), dt);
}

void PhysicsPopup::setStatus(std::string const& text, ccColor3B color) {
    if (!m_statusLabel) return;
    m_statusLabel->setColor(color);
    kit::setWrapped(m_statusLabel, text, {kStatusWidth - 24.f, kStatusHeight - 3.f}, 0.3f, 0.24f);
    if (m_statusIcon) m_statusIcon->setColor(color);
}

} // namespace paimon::editorphysics
