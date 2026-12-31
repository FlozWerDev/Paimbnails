#include "../../../utils/FilesystemPath.hpp"
#include "GifImportPopup.hpp"
#include "GifHistoryPopup.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/GIFDecoder.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/WebPDecoder.hpp"
#include "../../../utils/PaimonLoadingOverlay.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/stb_image.h"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../services/GifArtVectorizer.hpp"
#include "../services/GifImportHistory.hpp"
#include "../services/GifImportPipeline.hpp"
#include "../services/GifObjectEmitter.hpp"
#include "../services/GifSourceScaler.hpp"
#include "../services/GifStampLibrary.hpp"
#include "../services/GifSvgImporter.hpp"
#include "../services/GifVideoSource.hpp"
#include "../services/OpenVectorBootstrap.hpp"
#include "../services/OpenVectorRunner.hpp"
#include "../../editor-suite/EditorPopupKit.hpp"

#include "../../../ui/PaimonUI.hpp"

#include <Geode/binding/EditorUI.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/utils/general.hpp>
#include <Geode/utils/web.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <mutex>
#include <optional>
#include <vector>

using namespace geode::prelude;

namespace paimon::gifimport {

using paimon::loc::tx;

namespace kit = paimon::editor::kit;

// workers fill mailboxes; tick applies them on cocos thread.
struct ProcessingProgress {
    std::atomic<float> value = 0.f;
    std::atomic<int> stage = static_cast<int>(BuildStage::Preparing);
    std::atomic<int> pass = 0;
    std::atomic<int> passes = 0;
    std::atomic<bool> vectorizing = false;
    std::atomic<bool> cancelled = false;
    std::atomic<int> vectorizeDone = 0;
    std::atomic<int> vectorizeTotal = 0;
    int vectorizeQuality = 2;
    int vectorizeMaxFrames = 0;
    std::mutex mutex;
    std::optional<BuildResult> result;
    std::vector<SvgFrame> generatedSvgFrames;
    int generatedSvgQuality = -1;
    int generatedSvgMaxFrames = -1;
    int generatedSvgSourceFrames = 0;
    std::shared_ptr<SourceAnimation> generatedFor;
    // half-done drawing arrives in pixels; the main thread only uploads it to texture.
    std::mutex previewMutex;
    std::optional<PreviewImage> preview;
    std::uint64_t previewVersion = 0;
};

struct LoadedSource {
    std::filesystem::path path;
    std::shared_ptr<SourceAnimation> source;
    std::shared_ptr<std::vector<std::uint8_t>> sourceBytes;
    std::string mediaType;
    std::string error;
    bool partial = false;
    bool cancelled = false;
};

struct SourceLoadState {
    std::mutex mutex;
    std::optional<LoadedSource> result;
    std::shared_ptr<VideoProgress> progress;
};

struct HistoryRecordState {
    std::mutex mutex;
    std::string recordedId;
    bool pendingMarkImported = false;
    Options pendingOptions;
};

namespace {

constexpr float kPopupWidth = 500.f;
constexpr float kPopupHeight = 320.f;
constexpr float kLeftX = 14.f;
constexpr float kRightX = 254.f;
constexpr float kColumnWidth = 232.f;
constexpr float kBarY = 246.f;
constexpr float kBarHeight = 24.f;
constexpr float kFileLabelWidth = 140.f;
constexpr float kModeWidth = 180.f;
constexpr float kPreviewY = 108.f;
constexpr float kPreviewHeight = 132.f;
constexpr float kPreviewInset = 3.f;
constexpr float kPreviewCenterX = kLeftX + kColumnWidth * 0.5f;
constexpr float kPreviewCenterY = kPreviewY + kPreviewHeight * 0.5f;
constexpr float kPreviewFitWidth = 220.f;
constexpr float kPreviewFitHeight = 120.f;
constexpr float kStatsY = 60.f;
constexpr float kStatsHeight = 42.f;
constexpr float kOptionRowHeight = 18.f;
constexpr float kToggleHeight = 17.f;
constexpr float kToggleTopY = 93.f;
constexpr float kToggleBottomY = 71.f;
constexpr float kActionY = 38.f;
constexpr float kActionHeight = 26.f;
constexpr std::size_t kMaxFileBytes = 128 * 1024 * 1024;
constexpr std::size_t kDecodeMemory = 128 * 1024 * 1024;
constexpr int kMaxImageDimension = 8192;

bool renderEnabled() {
    return paimon::modules::isEnabled("paimbnails.gifrender.editor");
}

char const* buildStageText(BuildStage stage) {
    switch (stage) {
        case BuildStage::Preparing: return tx("Preparando", "Preparing");
        case BuildStage::Resizing: return tx("Revisando imagen", "Checking image");
        case BuildStage::Palette: return tx("Ajustando colores", "Adjusting colors");
        case BuildStage::Geometry: return tx("Trazando curvas", "Tracing curves");
        case BuildStage::Reviewing: return tx("Comparando resultado", "Comparing result");
        case BuildStage::Refining: return tx("Refinando", "Refining");
        case BuildStage::Done: return tx("Listo", "Done");
    }
    return tx("Procesando", "Processing");
}

char const* svgQualityName(int quality) {
    switch (quality) {
        case 0: return "High";
        case 1: return "Med";
        default: return "Low";
    }
}

struct ModeInfo {
    ImportMode mode;
    char const* es;
    char const* en;
    char const* icon;
};

// cycle order of the mode arrows.
constexpr std::array<ModeInfo, 10> kModes{{
    {ImportMode::Blocks, "Bloques", "Blocks", "paim_gif_modeBlocks.png"},
    {ImportMode::Art, "Art", "Art", "paim_gif_modeArt.png"},
    {ImportMode::Paint, "Pintura", "Paint", "paim_gif_modePaint.png"},
    {ImportMode::Render, "Render", "Render", "paim_gif_modeRender.png"},
    {ImportMode::Free, "Libre", "Free", "paim_gif_modeFree.png"},
    {ImportMode::Circles, "Circulos", "Circles", "paim_gif_modeCircles.png"},
    {ImportMode::Blur, "Blur", "Blur", "paim_gif_modeBlur.png"},
    {ImportMode::Vert, "Vert", "Vert", "paim_gif_modeVert.png"},
    {ImportMode::VertX, "VertX", "VertX", "paim_gif_modeVertX.png"},
    {ImportMode::Svg, "SVG", "SVG", "paim_gif_modePaint.png"},
}};

ModeInfo const& modeInfo(ImportMode mode) {
    for (auto const& info : kModes) {
        if (info.mode == mode) return info;
    }
    return kModes.front();
}

} // namespace

GifImportPopup* GifImportPopup::create() {
    if (!paimon::modules::isEnabled("paimbnails.gifimport.editor")) return nullptr;
    auto* ret = new GifImportPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool GifImportPopup::init() {
    if (!PaimonPopup::init(kPopupWidth, kPopupHeight)) return false;
    setID("gif-import-popup"_spr);
    setTitle(tx("GIF, Video, SVG o Imagen a Objetos", "GIF, Video, SVG or Image to Objects"));
    if (m_title) {
        m_title->setLimitLabelWidth(kPopupWidth - 118.f, 0.7f, 0.2f);
    }
    WeakRef<GifImportPopup> self = this;
    addInfoButton(tx("GIF a objetos", "GIF to objects"),
        tx("Convierte un GIF, video, SVG, WebP o imagen en objetos de GD dentro del editor. "
           "Elige el archivo con <cg>Elegir archivo</c> o recupera uno anterior desde <cb>Historial</c>. "
           "Los archivos <cy>SVG</c> se trazan directo desde vectores; las imagenes, <cy>WebP</c> y "
           "<cy>GIF</c> pasan por el conversor <cg>img -> SVG</c> (OpenVector) en todos los "
           "modos salvo <cy>Bloques</c> (pixel), <cy>Blur</c>, <cy>Circulos</c> y <cy>VertX</c> (triggers 2903), repartiendo "
           "los frames de GIF en paralelo antes de generar los objetos. <cy>Resolucion</c>, "
           "<cy>Colores</c> y <cy>Presupuesto</c> controlan detalle y limite de objetos. "
           "<cg>Importar</c> coloca los objetos en el editor.",
           "Converts a GIF, video, SVG, WebP, or image into GD objects inside the editor. "
           "Pick a file with <cg>Choose file</c> or recover a previous one from <cb>History</c>. "
           "<cy>SVG</c> files are traced directly from vectors; images, <cy>WebP</c>, and "
           "<cy>GIF</c> go through the <cg>img -> SVG</c> converter (OpenVector) in all "
           "modes except <cy>Blocks</c> (pixel), <cy>Blur</c>, <cy>Circles</c>, and <cy>VertX</c> (2903 triggers), splitting "
           "GIF frames in parallel before generating objects. <cy>Resolution</c>, "
           "<cy>Colors</c>, and <cy>Budget</c> control detail and object limit. "
           "<cg>Import</c> places the objects in the editor."));
    {
        float githubScale = 20.f / 30.f;
        if (auto* probe = paimon::SpriteHelper::safeCreateWithFrameName("geode.loader/github.png")) {
            if (probe->getContentSize().height > 0.f) {
                githubScale = 20.f / probe->getContentSize().height;
            }
        }
        if (auto* githubBtn = paimon::ui::makeFrameButton("geode.loader/github.png", githubScale, [self] {
                if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->openSvgCreditsPopup();
            })) {
            githubBtn->setID("openvector-github-button"_spr);
            m_buttonMenu->addChildAtPosition(githubBtn, Anchor::TopRight, {-44.f, -18.f});
        }
    }
    addCorners(SideArtStyle::PopupGold);
    loadOptions();

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(menu, 5);

    buildSourcePanel(menu);
    buildOptionsPanel(menu);

    bool const hasRender = renderEnabled();
    struct Action {
        char const* icon;
        char const* fallback;
        char const* text;
        char const* texture;
        void (GifImportPopup::*run)();
    };
    std::vector<Action> actions{
        {"paim_ui_folder.png", "folderIcon_001.png", tx("Elegir archivo", "Choose file"), "GJ_button_02.png",
            &GifImportPopup::pickSource},
        {"paim_ui_import.png", "GJ_downloadBtn_001.png",
            hasRender ? tx("Importar", "Import") : tx("Importar objetos", "Import objects"), "GJ_button_01.png",
            &GifImportPopup::importObjects},
    };
    if (hasRender) {
        actions.push_back({"paim_ui_clock.png", "GJ_timeIcon_001.png", tx("Segundo plano", "Background"),
            "GJ_button_04.png", &GifImportPopup::runBackground});
    }
    float const actionWidth = hasRender ? 150.f : 200.f;
    float const spacing = (kPopupWidth - 28.f - actionWidth) /
        static_cast<float>(std::max<std::size_t>(actions.size() - 1, 1));
    for (std::size_t i = 0; i < actions.size(); ++i) {
        auto const run = actions[i].run;
        auto button = kit::pill(actions[i].icon, actions[i].fallback, actions[i].text,
            actions[i].texture, {actionWidth, kActionHeight}, [self, run] {
                if (auto popupRef = self.lock(); auto* popup = popupRef.data()) (popup->*run)();
            });
        float const x = hasRender
            ? 14.f + actionWidth * 0.5f + spacing * static_cast<float>(i)
            : (i == 0 ? 130.f : 370.f);
        button.button->setPosition({x, kActionY});
        menu->addChild(button.button);
    }

    refreshControls();
    schedule(schedule_selector(GifImportPopup::tick));
    return true;
}

void GifImportPopup::buildSourcePanel(CCMenu* menu) {
    WeakRef<GifImportPopup> self = this;
    m_mainLayer->addChild(kit::inset({kLeftX, kBarY, kColumnWidth, kBarHeight}, 90));
    auto* folder = kit::glyph("paim_ui_folder.png", "folderIcon_001.png", 13.f, kit::tint::gold);
    folder->setPosition({kLeftX + 13.f, kBarY + kBarHeight * 0.5f});
    m_mainLayer->addChild(folder);
    m_fileLabel = kit::label(tx("Ningun archivo seleccionado", "No file selected"), "goldFont.fnt", 0.42f);
    m_fileLabel->setAnchorPoint({0.f, 0.5f});
    m_fileLabel->setPosition({kLeftX + 24.f, kBarY + kBarHeight * 0.5f + 1.7f});
    m_fileLabel->limitLabelWidth(kFileLabelWidth, 0.42f, 0.2f);
    m_mainLayer->addChild(m_fileLabel);

    auto historyBtn = kit::pill(
        "paim_ui_clock.png", "GJ_timeIcon_001.png", tx("Historial", "History"), "GJ_button_05.png",
        {64.f, 18.f},
        [self] {
            if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->openHistory();
        },
        "goldFont.fnt");
    historyBtn.button->setID("gif-history-button"_spr);
    historyBtn.button->setPosition({kLeftX + kColumnWidth - 35.f, kBarY + kBarHeight * 0.5f});
    if (menu) menu->addChild(historyBtn.button);

    m_mainLayer->addChild(kit::inset({kLeftX, kPreviewY, kColumnWidth, kPreviewHeight}, 220));
    // transparent pixels read as a checkerboard, so a removed background is visible.
    auto* board = kit::checker(
        {kColumnWidth - kPreviewInset * 2.f, kPreviewHeight - kPreviewInset * 2.f},
        8.f, {30, 30, 40}, {44, 44, 56});
    board->setPosition({kLeftX + kPreviewInset, kPreviewY + kPreviewInset});
    m_mainLayer->addChild(board, 1);

    m_previewHint = CCNode::create();
    m_previewHint->setPosition({kPreviewCenterX, kPreviewCenterY});
    auto* hintIcon = kit::glyph("paim_gif_import.png", "GJ_downloadBtn_001.png", 34.f);
    hintIcon->setOpacity(110);
    hintIcon->setPosition({0.f, 12.f});
    m_previewHint->addChild(hintIcon);
    auto* hintText = kit::label(tx("Elige un GIF, video, SVG o imagen", "Choose a GIF, video, SVG or image"), "bigFont.fnt", 0.32f,
        {125, 135, 160});
    hintText->limitLabelWidth(kColumnWidth - 22.f, 0.32f, 0.2f);
    hintText->setPosition({0.f, -17.4f});
    m_previewHint->addChild(hintText);
    m_mainLayer->addChild(m_previewHint, 2);

    float const barWidth = kColumnWidth - kPreviewInset * 2.f - 8.f;
    CCPoint const barOrigin{kLeftX + kPreviewInset + 4.f, kPreviewY + kPreviewInset + 3.f};
    m_progressTrack = CCLayerColor::create({0, 0, 0, 150}, barWidth, 4.f);
    m_progressTrack->ignoreAnchorPointForPosition(false);
    m_progressTrack->setAnchorPoint({0.f, 0.f});
    m_progressTrack->setPosition(barOrigin);
    m_progressTrack->setVisible(false);
    m_mainLayer->addChild(m_progressTrack, 4);

    m_progressFill = CCLayerColor::create({90, 225, 150, 255}, barWidth, 4.f);
    m_progressFill->ignoreAnchorPointForPosition(false);
    m_progressFill->setAnchorPoint({0.f, 0.f});
    m_progressFill->setPosition(barOrigin);
    m_progressFill->setScaleX(0.f);
    m_progressFill->setVisible(false);
    m_mainLayer->addChild(m_progressFill, 5);

    m_mainLayer->addChild(kit::inset({kLeftX, kStatsY, kColumnWidth, kStatsHeight}, 90));
    m_statsLabel = kit::label("", "bigFont.fnt", 0.3f);
    m_statsLabel->setAlignment(kCCTextAlignmentCenter);
    m_statsLabel->setPosition({kPreviewCenterX, kStatsY + kStatsHeight * 0.5f + 0.5f});
    m_mainLayer->addChild(m_statsLabel);
    setStats(tx("La vista previa usa objetos reales de GD", "Preview uses real GD objects"), kit::tint::muted);
}

void GifImportPopup::buildOptionsPanel(CCMenu* menu) {
    WeakRef<GifImportPopup> self = this;

    m_mainLayer->addChild(kit::inset({kRightX, kBarY, kColumnWidth, kBarHeight}, 90));
    float const barY = kBarY + kBarHeight * 0.5f;
    for (int direction : {-1, 1}) {
        auto* arrow = kit::arrowButton(direction > 0, 12.f, [self, direction] {
            if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->cycleMode(direction);
        });
        arrow->setPosition({direction < 0 ? kRightX + 13.f : kRightX + kColumnWidth - 13.f, barY});
        menu->addChild(arrow);
    }
    m_modePill = kit::pill("paim_gif_modeBlocks.png", "GJ_colorBtn_001.png", tx("Modo: Bloques", "Mode: Blocks"),
        nullptr, {kModeWidth, 20.f}, [self] {
            if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->cycleMode(1);
        });
    m_modePill.button->setPosition({kRightX + kColumnWidth * 0.5f, barY});
    menu->addChild(m_modePill.button);

    m_mainLayer->addChild(kit::inset({kRightX, kPreviewY, kColumnWidth, kPreviewHeight}, 70));
    using Adjust = void (GifImportPopup::*)(int);
    struct Row {
        kit::StepperSpec spec;
        CCLabelBMFont** output;
        Adjust adjust;
    };
    std::array<Row, 7> const rows{{
        {{"paim_gif_resolution.png", "GJ_colorBtn_001.png", tx("Resolucion", "Resolution"), kit::tint::cyan},
            &m_resolutionValue, &GifImportPopup::adjustResolution},
        {{"paim_gif_colors.png", "GJ_colorBtn_001.png", tx("Colores", "Colors"), kit::tint::pink},
            &m_colorsValue, &GifImportPopup::adjustColors},
        {{"paim_gif_budget.png", "GJ_colorBtn_001.png", tx("Presupuesto", "Budget"), kit::tint::yellow},
            &m_budgetValue, &GifImportPopup::adjustBudget},
        {{"paim_anim_film.png", "GJ_colorBtn_001.png", tx("Frames max.", "Max frames"), kit::tint::violet},
            &m_framesValue, &GifImportPopup::adjustFrames},
        {{"paim_gif_pixel.png", "GJ_colorBtn_001.png", tx("Tamaño pixel", "Pixel size"), kit::tint::green},
            &m_pixelSizeValue, &GifImportPopup::adjustPixelSize},
        {{"paim_gif_background.png", "GJ_colorBtn_001.png", tx("Fondo", "Background"), kit::tint::silver},
            &m_backgroundValue, &GifImportPopup::stepBackground},
        {{"paim_gif_tolerance.png", "GJ_colorBtn_001.png", tx("Tolerancia", "Tolerance"), kit::tint::red},
            &m_toleranceValue, &GifImportPopup::adjustTolerance},
    }};
    float const top = kPreviewY + kPreviewHeight - 3.f;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        CCRect const area{
            kRightX + 4.f,
            top - kOptionRowHeight * static_cast<float>(i + 1),
            kColumnWidth - 8.f,
            kOptionRowHeight,
        };
        auto const adjust = rows[i].adjust;
        *rows[i].output = kit::stepper(m_mainLayer, menu, rows[i].spec, area, i % 2 == 0,
            [self, adjust](int direction) {
                if (auto popupRef = self.lock(); auto* popup = popupRef.data()) (popup->*adjust)(direction);
            });
    }

    struct Toggle {
        kit::Pill* pill;
        char const* icon;
        void (GifImportPopup::*run)();
    };
    std::array<Toggle, 4> const toggles{{
        {&m_samplingPill, "paim_gif_sampling.png", &GifImportPopup::toggleSampling},
        {&m_ditherPill, "paim_gif_dither.png", &GifImportPopup::toggleDither},
        {&m_loopPill, "paim_anim_loop.png", &GifImportPopup::toggleLoop},
        {&m_glowPill, "paim_gif_glow.png", &GifImportPopup::toggleGlow},
    }};
    float const toggleWidth = (kColumnWidth - 6.f) * 0.5f;
    for (std::size_t i = 0; i < toggles.size(); ++i) {
        auto const run = toggles[i].run;
        *toggles[i].pill = kit::pill(toggles[i].icon, "GJ_colorBtn_001.png", "-",
            "GJ_button_04.png", {toggleWidth, kToggleHeight}, [self, run] {
                if (auto popupRef = self.lock(); auto* popup = popupRef.data()) (popup->*run)();
            }, "bigFont.fnt");
        float const x = kRightX + toggleWidth * 0.5f + (i % 2 == 0 ? 0.f : toggleWidth + 6.f);
        toggles[i].pill->button->setPosition({x, i < 2 ? kToggleTopY : kToggleBottomY});
        menu->addChild(toggles[i].pill->button);
    }
}

void GifImportPopup::loadOptions() {
    auto* mod = Mod::get();
    m_options.maxDimension = std::clamp(static_cast<int>(
        mod->getSavedValue<int64_t>("gif-import-resolution", 320)), 4, kMaxImportDimension);
    m_options.autoResolution = mod->getSavedValue<bool>("gif-import-auto-resolution", true);
    m_options.maxColors = static_cast<int>(mod->getSavedValue<int64_t>("gif-import-colors", 24));
    m_options.objectBudget = static_cast<int>(mod->getSavedValue<int64_t>("gif-import-budget", 12000));
    m_options.maxFrames = static_cast<int>(mod->getSavedValue<int64_t>("gif-import-frames", 90));
    m_options.pixelSize = static_cast<float>(mod->getSavedValue<double>("gif-import-pixel-size", 6.0));
    m_options.background = mod->getSavedValue<bool>("gif-import-remove-bg", true)
        ? BackgroundMode::AutoBorder : BackgroundMode::Keep;
    m_options.backgroundTolerance = static_cast<int>(
        mod->getSavedValue<int64_t>("gif-import-bg-tolerance", 28));
    m_options.sampling = mod->getSavedValue<bool>("gif-import-smooth", true)
        ? SamplingMode::Smooth : SamplingMode::Pixel;
    int const savedMode = static_cast<int>(mod->getSavedValue<int64_t>(
        "gif-import-mode", mod->getSavedValue<bool>("gif-import-art-mode", false) ? 1 : 0));
    m_options.mode = savedMode == 9 ? ImportMode::Svg
        : savedMode == 8 ? ImportMode::VertX
        : savedMode == 7 ? ImportMode::Vert
        : savedMode == 6 ? ImportMode::Blur
        : savedMode == 5 ? ImportMode::Circles
        : savedMode == 4 ? ImportMode::Free
        : savedMode == 3
            ? (renderEnabled() ? ImportMode::Render : ImportMode::Paint)
        : savedMode == 2 ? ImportMode::Paint
        : savedMode == 1 ? ImportMode::Art : ImportMode::Blocks;
    m_options.svgQuality = std::clamp(static_cast<int>(
        mod->getSavedValue<int64_t>("gif-import-svg-quality", 2)), 0, 2);
    m_options.dither = mod->getSavedValue<bool>("gif-import-dither", false);
    m_options.optimize = mod->getSavedValue<bool>("gif-import-optimize", true);
    m_options.loop = mod->getSavedValue<bool>("gif-import-loop", true);
    m_options.glow = static_cast<GlowMode>(std::clamp<int>(
        static_cast<int>(mod->getSavedValue<int64_t>("gif-import-glow", 0)), 0, 2));
    m_options.motion = mod->getSavedValue<bool>("gif-import-motion", true);
    m_options.softBackdrop = mod->getSavedValue<bool>("gif-import-soft-backdrop", true);
    m_options.blurRadius = static_cast<float>(mod->getSavedValue<double>("gif-import-blur-radius", 1.0));
    if (!std::isfinite(m_options.blurRadius)) m_options.blurRadius = 1.f;
    m_options.blurRadius = std::clamp(m_options.blurRadius, 0.f, 1.6f);
    m_options.blurGlowDiameter = static_cast<float>(
        mod->getSavedValue<double>("gif-import-blur-scale", 4.0));
    if (!std::isfinite(m_options.blurGlowDiameter)) m_options.blurGlowDiameter = 4.f;
    m_options.blurGlowDiameter = std::clamp(m_options.blurGlowDiameter, 2.f, 20.f);
    m_options.gradientWash = mod->getSavedValue<bool>("gif-import-gradient-wash", true);
}

void GifImportPopup::saveOptions() const {
    auto* mod = Mod::get();
    mod->setSavedValue<int64_t>("gif-import-resolution", m_options.maxDimension);
    mod->setSavedValue<bool>("gif-import-auto-resolution", m_options.autoResolution);
    mod->setSavedValue<int64_t>("gif-import-colors", m_options.maxColors);
    mod->setSavedValue<int64_t>("gif-import-budget", m_options.objectBudget);
    mod->setSavedValue<int64_t>("gif-import-frames", m_options.maxFrames);
    mod->setSavedValue<double>("gif-import-pixel-size", m_options.pixelSize);
    mod->setSavedValue<bool>("gif-import-remove-bg", m_options.background == BackgroundMode::AutoBorder);
    mod->setSavedValue<int64_t>("gif-import-bg-tolerance", m_options.backgroundTolerance);
    mod->setSavedValue<bool>("gif-import-smooth", m_options.sampling == SamplingMode::Smooth);
    mod->setSavedValue<int64_t>("gif-import-mode", static_cast<int64_t>(m_options.mode));
    mod->setSavedValue<int64_t>("gif-import-svg-quality", m_options.svgQuality);
    mod->setSavedValue<bool>("gif-import-dither", m_options.dither);
    mod->setSavedValue<bool>("gif-import-optimize", m_options.optimize);
    mod->setSavedValue<bool>("gif-import-loop", m_options.loop);
    mod->setSavedValue<int64_t>("gif-import-glow", static_cast<int64_t>(m_options.glow));
    mod->setSavedValue<bool>("gif-import-motion", m_options.motion);
    mod->setSavedValue<double>("gif-import-blur-radius", m_options.blurRadius);
    mod->setSavedValue<double>("gif-import-blur-scale", m_options.blurGlowDiameter);
    mod->setSavedValue<bool>("gif-import-soft-backdrop", m_options.softBackdrop);
    mod->setSavedValue<bool>("gif-import-gradient-wash", m_options.gradientWash);
}

void GifImportPopup::pickSource() {
    if (m_busyOverlay) return;
    WeakRef<GifImportPopup> self = this;
    pt::pickEditorMedia([self](Result<std::optional<std::filesystem::path>> result) {
        auto popup = self.lock();
        if (!popup || !popup->getParent()) return;
        if (result.isErr()) {
            PaimonNotify::show(tx("No se pudo abrir el selector de archivos.", "Could not open file picker."), NotificationIcon::Error);
            return;
        }
        auto path = result.unwrap();
        if (path) {
            popup->m_pendingHistoryId.clear();
            popup->m_pendingHistoryName.clear();
            popup->m_pendingHistoryOriginalPath.clear();
            popup->loadSource(*path);
        }
    });
}

void GifImportPopup::openHistory() {
    if (m_busyOverlay) return;
    WeakRef<GifImportPopup> self = this;
    if (auto* popup = GifHistoryPopup::create(
            [self](HistoryEntry const& entry, bool restoreOptions) {
                if (auto parentRef = self.lock(); auto* parent = parentRef.data()) {
                    parent->loadFromHistory(entry, restoreOptions);
                }
            })) {
        popup->show();
    }
}

void GifImportPopup::loadFromHistory(HistoryEntry const& entry, bool restoreOptions) {
    if (m_busyOverlay) return;
    auto const resolved = historyStore().resolveLoadPath(entry);
    if (resolved.empty()) {
        PaimonNotify::show(
            tx("El archivo ya no esta disponible en disco.", "The file is no longer available on disk."), NotificationIcon::Warning);
        return;
    }
    if (restoreOptions) {
        auto softStamps = std::move(m_options.softStamps);
        auto softMatchErrors = m_options.softMatchErrors;
        m_options = entry.options;
        m_options.softStamps = std::move(softStamps);
        m_options.softMatchErrors = softMatchErrors;
        if (m_options.mode == ImportMode::Render && !renderEnabled()) {
            m_options.mode = ImportMode::Paint;
        }
        saveOptions();
        refreshControls();
    }
    m_pendingHistoryId = entry.id;
    m_pendingHistoryName = entry.fileName;
    m_pendingHistoryOriginalPath = entry.originalPath;
    loadSource(resolved);
}

void GifImportPopup::loadSource(std::filesystem::path const& path) {
    // video decodes from file, not memory.
    if (isVideoFile(path)) {
        loadVideo(path);
        return;
    }
    std::error_code sizeEc;
    auto fileSize = std::filesystem::file_size(path, sizeEc);
    if (sizeEc || fileSize == 0 || fileSize > kMaxFileBytes) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(tx("El archivo esta vacio o es demasiado grande.", "The file is empty or too large."), NotificationIcon::Warning);
        return;
    }
    auto bytesResult = utils::file::readBinary(paimon::paths::toSdkPath(path));
    if (bytesResult.isErr()) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(tx("No se pudo leer el archivo.", "Could not read the file."), NotificationIcon::Error);
        return;
    }
    auto bytes = std::make_shared<std::vector<std::uint8_t>>(bytesResult.unwrap());
    if (bytes->empty() || bytes->size() > kMaxFileBytes) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(tx("El archivo esta vacio o es demasiado grande.", "The file is empty or too large."), NotificationIcon::Warning);
        return;
    }
    if (isSvgFile(path) || isSvgBytes(bytes->data(), bytes->size())) {
        loadSvg(path, std::move(bytes));
        return;
    }
    if (WebPDecoder::isWebP(bytes->data(), bytes->size())) {
        loadWebP(path, std::move(bytes));
        return;
    }
    if (GIFDecoder::isGIF(bytes->data(), bytes->size())) {
        loadAnimated(path, std::move(bytes));
        return;
    }
    loadStill(path, std::move(bytes));
}

void GifImportPopup::onSpawnFailed() {
    m_sourceLoad.reset();
    m_pendingHistoryId.clear();
    m_pendingHistoryName.clear();
    m_pendingHistoryOriginalPath.clear();
    hideBusy();
    PaimonNotify::show(tx("El juego se esta cerrando.", "The game is closing."), NotificationIcon::Warning);
}

void GifImportPopup::loadAnimated(
    std::filesystem::path const& path,
    std::shared_ptr<std::vector<std::uint8_t>> bytes
) {
    int width = 0;
    int height = 0;
    if (!GIFDecoder::getDimensions(bytes->data(), bytes->size(), width, height)) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(tx("No se pudieron leer las dimensiones del GIF.", "Could not read GIF dimensions."), NotificationIcon::Error);
        return;
    }
    std::size_t const frameBytes = static_cast<std::size_t>(width) * height * 4;
    int const safeFrames = static_cast<int>(std::clamp<std::size_t>(
        kDecodeMemory / std::max<std::size_t>(frameBytes, 1), 1, 120));

    showBusy(tx("Decodificando GIF", "Decoding GIF"));
    cancelSourceLoad();
    m_sourceLoad = std::make_shared<SourceLoadState>();
    auto state = m_sourceLoad;
    bool const started = paimon::ThreadTracker::get().spawn([state, bytes, path, safeFrames] {
        geode::utils::thread::setName("Paimon GIF Decode");
        auto gif = GIFDecoder::decode(bytes->data(), bytes->size(), safeFrames);
        auto source = std::make_shared<SourceAnimation>();
        source->width = gif.width;
        source->height = gif.height;
        source->frames.reserve(gif.frames.size());
        for (auto& frame : gif.frames) {
            source->frames.push_back({frame.delayMs, std::move(frame.pixels)});
        }
        LoadedSource loaded{path, source, bytes, "GIF", {}};
        if (source->frames.empty()) loaded.error = tx("No se pudo decodificar ningun frame.", "Could not decode any frames.");
        std::lock_guard lock(state->mutex);
        state->result = std::move(loaded);
    });
    if (started) return;
    onSpawnFailed();
}

void GifImportPopup::loadWebP(
    std::filesystem::path const& path,
    std::shared_ptr<std::vector<std::uint8_t>> bytes
) {
    int width = 0;
    int height = 0;
    bool animated = false;
    if (!WebPDecoder::getDimensions(bytes->data(), bytes->size(), width, height, animated) ||
        width <= 0 || height <= 0) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(tx("No se pudieron leer las dimensiones del WebP.", "Could not read WebP dimensions."), NotificationIcon::Error);
        return;
    }
    if (width > kMaxImageDimension || height > kMaxImageDimension) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(
            fmt::format(fmt::runtime(tx("La imagen WebP es demasiado grande (max {} px).", "The WebP image is too large (max {} px).")), kMaxImageDimension),
            NotificationIcon::Warning);
        return;
    }
    std::size_t const frameBytes = static_cast<std::size_t>(width) * height * 4;
    int const safeFrames = animated
        ? static_cast<int>(std::clamp<std::size_t>(
            kDecodeMemory / std::max<std::size_t>(frameBytes, 1), 1, 120))
        : 1;

    showBusy(animated ? tx("Decodificando WebP animado", "Decoding animated WebP") : tx("Decodificando WebP", "Decoding WebP"));
    cancelSourceLoad();
    m_sourceLoad = std::make_shared<SourceLoadState>();
    auto state = m_sourceLoad;
    bool const started = paimon::ThreadTracker::get().spawn([state, bytes, path, safeFrames] {
        geode::utils::thread::setName("Paimon WebP Decode");
        auto webp = WebPDecoder::decode(bytes->data(), bytes->size(), safeFrames, kMaxImageDimension);
        auto source = std::make_shared<SourceAnimation>();
        source->width = webp.width;
        source->height = webp.height;
        source->frames.reserve(webp.frames.size());
        for (auto& frame : webp.frames) {
            source->frames.push_back({frame.delayMs, std::move(frame.pixels)});
        }
        LoadedSource loaded{path, source, bytes, "WEBP", {}};
        if (source->frames.empty()) loaded.error = tx("No se pudo decodificar la imagen WebP.", "Could not decode the WebP image.");
        std::lock_guard lock(state->mutex);
        state->result = std::move(loaded);
    });
    if (started) return;
    onSpawnFailed();
}

void GifImportPopup::loadSvg(
    std::filesystem::path const& path,
    std::shared_ptr<std::vector<std::uint8_t>> bytes
) {
    constexpr std::size_t kMaxSvgBytes = 32 * 1024 * 1024;
    if (bytes->size() > kMaxSvgBytes) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(tx("El archivo SVG es demasiado grande (max 32 MB).", "The SVG file is too large (max 32 MB)."), NotificationIcon::Warning);
        return;
    }
    showBusy(tx("Leyendo SVG", "Reading SVG"));
    cancelSourceLoad();
    m_sourceLoad = std::make_shared<SourceLoadState>();
    auto state = m_sourceLoad;
    bool const started = paimon::ThreadTracker::get().spawn([state, bytes, path] {
        geode::utils::thread::setName("Paimon SVG Load");
        std::string content(reinterpret_cast<char const*>(bytes->data()), bytes->size());
        int width = 0;
        int height = 0;
        LoadedSource loaded{path, nullptr, bytes, "SVG", {}};
        if (!probeSvgDimensions(content, width, height)) {
            loaded.error = tx("El archivo SVG no contiene geometria rellena valida.", "The SVG file contains no valid filled geometry.");
        } else {
            auto source = std::make_shared<SourceAnimation>();
            source->width = width;
            source->height = height;
            source->svgContent = std::move(content);
            loaded.source = std::move(source);
        }
        std::lock_guard lock(state->mutex);
        state->result = std::move(loaded);
    });
    if (started) return;
    onSpawnFailed();
}

void GifImportPopup::loadStill(
    std::filesystem::path const& path,
    std::shared_ptr<std::vector<std::uint8_t>> bytes
) {
    int width = 0;
    int height = 0;
    int channels = 0;
    if (!stbi_info_from_memory(
            bytes->data(), static_cast<int>(bytes->size()), &width, &height, &channels) ||
        width <= 0 || height <= 0) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(tx("El archivo no es una imagen valida.", "The file is not a valid image."), NotificationIcon::Warning);
        return;
    }
    if (width > kMaxImageDimension || height > kMaxImageDimension) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(
            fmt::format(fmt::runtime(tx("La imagen es demasiado grande (max {} px).", "The image is too large (max {} px).")), kMaxImageDimension),
            NotificationIcon::Warning);
        return;
    }

    showBusy(tx("Decodificando imagen", "Decoding image"));
    cancelSourceLoad();
    m_sourceLoad = std::make_shared<SourceLoadState>();
    auto state = m_sourceLoad;
    bool const started = paimon::ThreadTracker::get().spawn([state, bytes, path] {
        geode::utils::thread::setName("Paimon Image Decode");
        int decodedWidth = 0;
        int decodedHeight = 0;
        int decodedChannels = 0;
        auto* pixels = stbi_load_from_memory(
            bytes->data(), static_cast<int>(bytes->size()),
            &decodedWidth, &decodedHeight, &decodedChannels, 4);
        auto source = std::make_shared<SourceAnimation>();
        if (pixels) {
            source->width = decodedWidth;
            source->height = decodedHeight;
            source->frames.push_back({
                0,
                std::vector<std::uint8_t>(
                    pixels,
                    pixels + static_cast<std::size_t>(decodedWidth) * decodedHeight * 4)
            });
            stbi_image_free(pixels);
        }
        LoadedSource loaded{path, source, bytes, "IMG", {}};
        if (source->frames.empty()) loaded.error = tx("No se pudo decodificar la imagen.", "Could not decode the image.");
        std::lock_guard lock(state->mutex);
        state->result = std::move(loaded);
    });
    if (started) return;
    onSpawnFailed();
}

void GifImportPopup::loadVideo(std::filesystem::path const& path) {
    showBusy(tx("Decodificando video", "Decoding video"));
    cancelSourceLoad();
    m_sourceLoad = std::make_shared<SourceLoadState>();
    m_sourceLoad->progress = std::make_shared<VideoProgress>();
    auto state = m_sourceLoad;
    auto progress = state->progress;
    int const frames = m_options.maxFrames;
    bool const started = paimon::ThreadTracker::get().spawn([state, progress, path, frames] {
        geode::utils::thread::setName("Paimon GIF Video Decode");
        LoadedSource loaded{path, nullptr, nullptr, "VIDEO", {}};
        // sampling with cumulative marks; long videos fail with a message.
        bool partial = false;
        loaded.source = decodeVideo(path, frames, loaded.error, 30.0, &partial, progress.get());
        loaded.partial = partial;
        // closing aborts without flagging cancel: else the void would apply.
        loaded.cancelled = progress->cancelled.load(std::memory_order_relaxed) ||
            paimon::isRuntimeShuttingDown();
        if (!loaded.source && !loaded.cancelled) loaded.source = std::make_shared<SourceAnimation>();
        std::lock_guard lock(state->mutex);
        state->result = std::move(loaded);
    });
    if (started) return;
    onSpawnFailed();
}

void GifImportPopup::applySource(
    std::filesystem::path const& path,
    std::shared_ptr<SourceAnimation> source,
    std::shared_ptr<std::vector<std::uint8_t>> sourceBytes,
    std::string mediaType
) {
    cancelVectorize();
    if (m_progress) m_progress->cancelled.store(true, std::memory_order_relaxed);
    m_vectorizedFrames.clear();
    m_vectorizedQuality = -1;
    m_vectorizedMaxFrames = -1;
    m_vectorizedSourceFrames = 0;
    m_openVectorPromptDeclined = false;
    m_path = path;
    m_source = std::move(source);
    m_scaled.reset();
    m_scaledFor = 0;
    m_plan.reset();
    m_previewFrame = 0;
    m_previewElapsed = 0.f;

    std::string const pendingId = std::move(m_pendingHistoryId);
    std::string const pendingName = std::move(m_pendingHistoryName);
    std::string const pendingOrigPath = std::move(m_pendingHistoryOriginalPath);
    m_pendingHistoryId.clear();
    m_pendingHistoryName.clear();
    m_pendingHistoryOriginalPath.clear();
    m_activeHistoryId = pendingId;
    m_historyRecordState = std::make_shared<HistoryRecordState>();

    auto name = !pendingName.empty() ? pendingName : paimon::paths::toUtf8(path.filename());
    auto labelName = name;
    if (labelName.size() > 32) labelName = labelName.substr(0, 30) + "..";
    m_fileLabel->setString(labelName.c_str());
    m_fileLabel->limitLabelWidth(kFileLabelWidth, 0.42f, 0.2f);

    recordActiveHistory(path, m_source, sourceBytes, mediaType, pendingId, name, pendingOrigPath);
    requestProcess();
}

void GifImportPopup::recordActiveHistory(
    std::filesystem::path const& path,
    std::shared_ptr<SourceAnimation> const& source,
    std::shared_ptr<std::vector<std::uint8_t>> const& sourceBytes,
    std::string const& mediaType,
    std::string const& existingId,
    std::string const& displayName,
    std::string const& logicalOriginalPath
) {
    if (!source) return;
    HistoryRecordRequest req;
    req.existingId = existingId;
    req.originalPath = !logicalOriginalPath.empty()
        ? paimon::paths::toStdPath(paimon::paths::toSdkPath(logicalOriginalPath))
        : path;
    req.fileName = displayName;
    req.mediaType = !mediaType.empty() ? mediaType
        : (source->isSvg() ? "SVG"
            : isVideoFile(path) ? "VIDEO"
            : (source->frames.size() > 1 ? "GIF" : "IMG"));
    req.width = source->width;
    req.height = source->height;
    req.frameCount = std::max(1, static_cast<int>(source->frames.size()));
    req.options = m_options;

    paimon::SafeNodeHandle<GifImportPopup> self(this);
    auto sourcePtr = source;
    auto bytesPtr = sourceBytes;
    auto recordState = m_historyRecordState;
    paimon::ThreadTracker::get().spawn([self, sourcePtr, bytesPtr, recordState, req = std::move(req)]() mutable {
        geode::utils::thread::setName("Paimon History Save");
        if (bytesPtr && !bytesPtr->empty()) {
            req.fileSize = static_cast<std::uint64_t>(bytesPtr->size());
            req.contentHash = computeHistoryHash(bytesPtr->data(), bytesPtr->size());
            if (bytesPtr->size() <= kMaxHistoryCachedFileBytes) {
                req.sourceBytes = *bytesPtr;
            }
        } else if (!req.originalPath.empty()) {
            std::error_code ec;
            auto const sz = std::filesystem::file_size(req.originalPath, ec);
            if (!ec) req.fileSize = static_cast<std::uint64_t>(sz);
            req.contentHash = computeHistoryHash(
                paimon::paths::toUtf8(req.originalPath) + "#" + std::to_string(req.fileSize));
        }
        if (!sourcePtr->frames.empty()) {
            auto const& first = sourcePtr->frames.front();
            req.thumbPng = encodeThumbnailPng(
                first.rgba.data(), sourcePtr->width, sourcePtr->height);
        }
        std::string const recordedId = historyStore().record(req);
        bool markNow = false;
        Options markOpts;
        if (recordState) {
            std::lock_guard lock(recordState->mutex);
            recordState->recordedId = recordedId;
            if (recordState->pendingMarkImported && !recordedId.empty()) {
                markNow = true;
                markOpts = recordState->pendingOptions;
                recordState->pendingMarkImported = false;
            }
        }
        if (markNow) {
            historyStore().markImported(recordedId, markOpts);
        }
        Loader::get()->queueInMainThread([self, sourcePtr, recordedId] {
            if (paimon::isRuntimeShuttingDown()) return;
            auto popup = self.lock();
            if (!popup || !popup->getParent() || popup->m_source != sourcePtr) return;
            popup->m_activeHistoryId = recordedId;
        });
    });
}

void GifImportPopup::requestProcess() {
    if (m_options.mode == ImportMode::Render && !renderEnabled()) {
        m_options.mode = ImportMode::Paint;
    }
    saveOptions();
    refreshControls();
    if (!m_source) return;
    if (m_processing) {
        if (m_progress && m_progress->vectorizing.load(std::memory_order_relaxed)) {
            int const q = std::clamp(m_options.svgQuality, 0, 2);
            if (!modeUsesSvgConversion(m_options.mode) ||
                m_progress->vectorizeQuality != q ||
                m_progress->vectorizeMaxFrames != m_options.maxFrames) {
                cancelVectorize();
            }
        }
        m_reprocess = true;
        return;
    }
    startProcess();
}

void GifImportPopup::startProcess() {
    if (!m_source) return;
    if (m_progress) m_progress->cancelled.store(true, std::memory_order_relaxed);
    m_processing = true;
    m_reprocess = false;
    m_previewVersion = 0;
    m_progress = std::make_shared<ProcessingProgress>();
    m_progressTrack->setVisible(true);
    m_progressFill->setScaleX(0.f);
    m_progressFill->setVisible(true);
    setStats(tx("Procesando y optimizando...", "Processing and optimizing..."), {255, 205, 105});

    if (m_source->isSvg()) {
        auto source = m_source;
        Options const options = m_options;
        auto progress = m_progress;
        bool const started = paimon::ThreadTracker::get().spawn([source, options, progress] {
            geode::utils::thread::setName("Paimon SVG Plan");
            progress->stage.store(static_cast<int>(BuildStage::Geometry), std::memory_order_relaxed);
            progress->value.store(0.25f, std::memory_order_relaxed);
            auto svgRes = buildSvgPlan(source->svgContent, svgOptionsFromImportOptions(options));
            progress->stage.store(static_cast<int>(BuildStage::Done), std::memory_order_relaxed);
            progress->value.store(1.f, std::memory_order_relaxed);
            BuildResult result;
            result.plan = std::move(svgRes.plan);
            result.error = std::move(svgRes.error);
            std::lock_guard lock(progress->mutex);
            progress->result = std::move(result);
        });
        if (started) return;
        m_processing = false;
        m_progress.reset();
        m_progressTrack->setVisible(false);
        m_progressFill->setVisible(false);
        setStats(tx("El juego se esta cerrando.", "The game is closing."), {255, 190, 100});
        return;
    }

    if (modeUsesSvgConversion(m_options.mode)) {
        int const quality = std::clamp(m_options.svgQuality, 0, 2);
        bool const isMultiFrame = m_source->frames.size() > 1;
        bool const cacheHit = !m_vectorizedFrames.empty() &&
            m_vectorizedQuality == quality &&
            (!isMultiFrame || m_vectorizedMaxFrames == m_options.maxFrames);

        if (cacheHit) {
            cancelVectorize();
            m_vectorizeCancel = std::make_shared<std::atomic<bool>>(false);
            auto cancelToken = m_vectorizeCancel;
            auto cachedFrames = std::make_shared<std::vector<SvgFrame>>(m_vectorizedFrames);
            int const sourceFrames = m_vectorizedSourceFrames > 0
                ? m_vectorizedSourceFrames
                : static_cast<int>(m_source->frames.size());
            Options const options = m_options;
            auto progress = m_progress;
            bool const started = paimon::ThreadTracker::get().spawn(
                [cachedFrames, sourceFrames, options, progress, cancelToken] {
                    geode::utils::thread::setName("Paimon OpenVector SVG Plan");
                    progress->stage.store(static_cast<int>(BuildStage::Geometry), std::memory_order_relaxed);
                    progress->value.store(0.20f, std::memory_order_relaxed);
                    auto svgRes = buildAnimatedSvgPlan(
                        *cachedFrames,
                        svgOptionsFromImportOptions(options),
                        options.loop,
                        sourceFrames,
                        [progress](int done, int total) {
                            if (total > 0) {
                                float const frac = static_cast<float>(done) / static_cast<float>(total);
                                progress->value.store(0.20f + frac * 0.78f, std::memory_order_relaxed);
                            }
                        },
                        cancelToken.get(),
                        options.motion);
                    progress->stage.store(static_cast<int>(BuildStage::Done), std::memory_order_relaxed);
                    progress->value.store(1.f, std::memory_order_relaxed);
                    BuildResult result;
                    result.plan = std::move(svgRes.plan);
                    result.error = std::move(svgRes.error);
                    std::lock_guard lock(progress->mutex);
                    progress->result = std::move(result);
                });
            if (started) return;
            m_processing = false;
            m_progress.reset();
            m_progressTrack->setVisible(false);
            m_progressFill->setVisible(false);
            setStats("El juego se esta cerrando.", {255, 190, 100});
            return;
        }

        if (!OpenVectorBootstrap::get().exists()) {
            // On mobile where OpenVector binary is unavailable, fall through to native pipeline.
            if (!OpenVectorBootstrap::releaseUrl().empty()) {
                m_processing = false;
                m_progress.reset();
                m_progressTrack->setVisible(false);
                m_progressFill->setVisible(false);
                displaySource();
                if (!m_openVectorPromptDeclined && !OpenVectorBootstrap::get().isDownloading()) {
                    promptInstallOpenVector();
                } else {
                    setStats(
                        tx("OpenVector no instalado. Usa Bloques/Blur/Circulos o instala OpenVector.",
                           "OpenVector not installed. Use Blocks/Blur/Circles or install OpenVector."),
                        {255, 205, 105});
                }
                return;
            }
        } else {
            cancelVectorize();
            m_vectorizeCancel = std::make_shared<std::atomic<bool>>(false);
            auto cancelToken = m_vectorizeCancel;
            auto source = m_source;
            Options const options = m_options;
            auto progress = m_progress;
            int const maxFrames = options.maxFrames;
            int const expectedFrames = std::clamp(
                maxFrames, 1, std::max(1, static_cast<int>(source->frames.size())));
            progress->vectorizing.store(true, std::memory_order_relaxed);
            progress->vectorizeDone.store(0, std::memory_order_relaxed);
            progress->vectorizeTotal.store(expectedFrames, std::memory_order_relaxed);
            progress->vectorizeQuality = quality;
            progress->vectorizeMaxFrames = maxFrames;
            progress->value.store(0.05f, std::memory_order_relaxed);
            displaySource();
            bool const started = paimon::ThreadTracker::get().spawn(
                [source, options, progress, quality, maxFrames, cancelToken] {
                    geode::utils::thread::setName("Paimon OpenVector");
                    auto vecRes = OpenVectorRunner::vectorizeFramesToSvg(
                        *source,
                        maxFrames,
                        static_cast<OpenVectorQuality>(quality),
                        [progress](int done, int total) {
                            progress->vectorizeDone.store(done, std::memory_order_relaxed);
                            progress->vectorizeTotal.store(total, std::memory_order_relaxed);
                            if (total > 0) {
                                float const frac = static_cast<float>(done) / static_cast<float>(total);
                                progress->value.store(0.05f + frac * 0.65f, std::memory_order_relaxed);
                            }
                        },
                        cancelToken.get());
                    progress->vectorizing.store(false, std::memory_order_relaxed);
                    BuildResult result;
                    std::vector<SvgFrame> generatedFrames;
                    int generatedSourceFrames = 0;
                    if (!vecRes) {
                        result.error = std::move(vecRes.error);
                    } else {
                        progress->stage.store(static_cast<int>(BuildStage::Geometry), std::memory_order_relaxed);
                        progress->value.store(0.72f, std::memory_order_relaxed);
                        auto svgRes = buildAnimatedSvgPlan(
                            vecRes.frames,
                            svgOptionsFromImportOptions(options),
                            options.loop,
                            vecRes.sourceFrames,
                            [progress](int done, int total) {
                                if (total > 0) {
                                    float const frac = static_cast<float>(done) / static_cast<float>(total);
                                    progress->value.store(0.72f + frac * 0.26f, std::memory_order_relaxed);
                                }
                            },
                            cancelToken.get(),
                            options.motion);
                        progress->stage.store(static_cast<int>(BuildStage::Done), std::memory_order_relaxed);
                        progress->value.store(1.f, std::memory_order_relaxed);
                        result.plan = std::move(svgRes.plan);
                        result.error = std::move(svgRes.error);
                        generatedFrames = std::move(vecRes.frames);
                        generatedSourceFrames = vecRes.sourceFrames;
                    }
                    std::lock_guard lock(progress->mutex);
                    progress->generatedSvgFrames = std::move(generatedFrames);
                    progress->generatedSvgQuality = quality;
                    progress->generatedSvgMaxFrames = maxFrames;
                    progress->generatedSvgSourceFrames = generatedSourceFrames;
                    progress->generatedFor = source;
                    progress->result = std::move(result);
                });
            if (started) return;
            m_processing = false;
            m_progress.reset();
            m_progressTrack->setVisible(false);
            m_progressFill->setVisible(false);
            setStats("El juego se esta cerrando.", {255, 190, 100});
            return;
        }
    }

    // free mode may arrive saved without touching the button.
    if (m_options.mode == ImportMode::Free && !stampLibraryReady()) buildStampLibrary();
    // downscaling touches gl: here, not on the thread.
    if (usesSoftGeometry(m_options.mode)) {
        auto library = buildSoftStampLibrary();
        m_options.softStamps = std::move(library.stamps);
        m_options.softMatchErrors = library.errors;
    }
    float const blur = m_options.mode == ImportMode::Blur ? m_options.blurRadius : 0.f;
    int const resolutionLimit = sourceResolutionLimit(m_options);
    if (!m_scaled || m_scaledFor != resolutionLimit || m_scaledBlur != blur) {
        m_scaled = prescaleSource(m_source, resolutionLimit, blur);
        m_scaledFor = resolutionLimit;
        m_scaledBlur = blur;
    }
    auto source = m_scaled;
    Options const options = m_options;
    auto progress = m_progress;
    displaySource();
    bool const started = paimon::ThreadTracker::get().spawn([source, options, progress] {
        geode::utils::thread::setName("Paimon GIF Plan");
        auto result = buildPlan(*source, options, [progress](BuildProgress const& update) {
            progress->value.store(update.value, std::memory_order_relaxed);
            progress->stage.store(static_cast<int>(update.stage), std::memory_order_relaxed);
            progress->pass.store(update.pass, std::memory_order_relaxed);
            progress->passes.store(update.passes, std::memory_order_relaxed);
        }, [progress](PreviewImage image) {
            std::lock_guard lock(progress->previewMutex);
            progress->preview = std::move(image);
            ++progress->previewVersion;
        }, &progress->cancelled);
        std::lock_guard lock(progress->mutex);
        progress->result = std::move(result);
    });
    if (started) return;
    m_processing = false;
    m_progress.reset();
    m_progressTrack->setVisible(false);
    m_progressFill->setVisible(false);
    setStats("El juego se esta cerrando.", {255, 190, 100});
}

void GifImportPopup::applyProcessed(BuildResult result) {
    m_processing = false;
    if (m_reprocess) {
        startProcess();
        return;
    }
    m_progress.reset();
    m_progressTrack->setVisible(false);
    m_progressFill->setVisible(false);
    if (!result) {
        m_plan.reset();
        setStats(result.error, {255, 120, 120});
        return;
    }
    m_plan = std::make_shared<ImportPlan>(std::move(result.plan));
    m_previewFrame = 0;
    m_previewElapsed = 0.f;
    refreshPreview();
    refreshControls();

    if (!m_activeHistoryId.empty()) {
        std::string const historyId = m_activeHistoryId;
        Options const opts = m_options;
        bool const updateSvgThumb = m_source && m_source->isSvg() && !m_plan->frames.empty();
        auto planCopy = updateSvgThumb ? m_plan : nullptr;
        paimon::ThreadTracker::get().spawn([historyId, opts, planCopy] {
            geode::utils::thread::setName("Paimon History Update");
            historyStore().updateOptions(historyId, opts);
            if (planCopy && !planCopy->frames.empty()) {
                int const maxSide = std::max({1, planCopy->width, planCopy->height});
                int const scale = std::clamp(kHistoryThumbMaxDim / maxSide, 1, 4);
                auto pixels = renderPlanFrame(*planCopy, 0, scale, true);
                auto png = encodeThumbnailPng(
                    pixels.data(), planCopy->width * scale, planCopy->height * scale);
                if (!png.empty()) historyStore().updateThumbnail(historyId, png);
            }
        });
    }
}

void GifImportPopup::refreshControls() {
    kit::setValue(m_resolutionValue, m_options.autoResolution
        ? std::string("Auto") : fmt::format("{} px", m_options.maxDimension));
    kit::setValue(m_colorsValue, std::to_string(m_options.maxColors));
    kit::setValue(m_budgetValue, fmt::format("{}k", m_options.objectBudget / 1000.f));
    kit::setValue(m_framesValue, std::to_string(m_options.maxFrames));
    kit::setValue(m_pixelSizeValue, fmt::format("{:.0f} u", m_options.pixelSize));
    kit::setValue(m_backgroundValue,
        m_options.background == BackgroundMode::AutoBorder ? "Auto" : tx("Conservar", "Keep"));
    kit::setValue(m_toleranceValue, std::to_string(m_options.backgroundTolerance));

    bool const svgSource = m_source && m_source->isSvg();
    bool const svgConverted = !svgSource && modeUsesSvgConversion(m_options.mode) &&
        (!OpenVectorBootstrap::releaseUrl().empty() || OpenVectorBootstrap::get().exists());
    auto const& mode = modeInfo(m_options.mode);
    kit::setPillText(m_modePill, svgSource ? tx("Modo: SVG Vector", "Mode: SVG Vector") : fmt::format(fmt::runtime(tx("Modo: {}", "Mode: {}")), tx(mode.es, mode.en)));
    kit::setPillIcon(m_modePill, svgSource ? "paim_gif_modePaint.png" : mode.icon, "GJ_colorBtn_001.png");

    auto setToggle = [](kit::Pill& pill, std::string const& text, bool on, char const* icon) {
        kit::setPillSkin(pill, on ? "GJ_button_01.png" : "GJ_button_04.png");
        kit::setPillIcon(pill, icon, "GJ_colorBtn_001.png");
        kit::setPillText(pill, text);
    };

    bool const blur = !svgSource && m_options.mode == ImportMode::Blur;
    bool const vertX = !svgSource && m_options.mode == ImportMode::VertX;
    bool const samples = !svgSource && !svgConverted && (m_options.mode == ImportMode::Blocks ||
        m_options.mode == ImportMode::Paint || m_options.mode == ImportMode::Render ||
        m_options.mode == ImportMode::Free || vertX);
    bool const smooth = m_options.sampling == SamplingMode::Smooth;
    if (svgSource) {
        setToggle(m_samplingPill, tx("Vector: exacto", "Vector: exact"), true, "paim_gif_sampling.png");
    } else if (svgConverted) {
        setToggle(m_samplingPill, fmt::format(fmt::runtime(tx("Calidad: {}", "Quality: {}")), svgQualityName(m_options.svgQuality)),
            true, "paim_gif_sampling.png");
    } else if (vertX) {
        setToggle(m_samplingPill, smooth ? tx("Suave", "Smooth") : tx("Nitido", "Sharp"), smooth, "paim_gif_sampling.png");
    } else if (samples) {
        setToggle(m_samplingPill, smooth ? tx("Suave", "Smooth") : "Pixel", smooth, "paim_gif_sampling.png");
    } else if (blur) {
        float const radius = m_options.blurRadius;
        setToggle(m_samplingPill,
            radius == 0.f ? tx("Filtro: no", "Filter: off")
            : radius < 0.8f ? tx("Blur: fino", "Blur: fine")
            : radius < 1.3f ? tx("Blur: suave", "Blur: soft") : tx("Blur: alto", "Blur: high"),
            radius > 0.f, "paim_gif_modeBlur.png");
    } else {
        setToggle(m_samplingPill, tx("Suave: fijo", "Smooth: fixed"), false, "paim_gif_sampling.png");
    }

    if (svgSource || svgConverted || m_options.mode == ImportMode::Paint) {
        setToggle(m_ditherPill, m_options.optimize ? tx("Optimiz: si", "Optimiz: on") : tx("Optimiz: no", "Optimiz: off"),
            m_options.optimize, "paim_gif_optimize.png");
    } else if (vertX) {
        setToggle(m_ditherPill, m_options.softBackdrop ? tx("Fondo: grad", "BG: grad") : tx("Fondo: no", "BG: off"),
            m_options.softBackdrop, "paim_gif_background.png");
    } else if (usesSoftGeometry(m_options.mode)) {
        setToggle(m_ditherPill, m_options.softBackdrop ? tx("Base: negra", "Base: black") : tx("Base: nivel", "Base: level"),
            m_options.softBackdrop, "paim_gif_background.png");
    } else {
        bool const dither = m_options.mode == ImportMode::Blocks && m_options.dither;
        setToggle(m_ditherPill, dither ? tx("Dither: si", "Dither: on") : tx("Dither: no", "Dither: off"), dither,
            "paim_gif_dither.png");
    }

    setToggle(m_loopPill, m_options.loop ? tx("Loop: si", "Loop: on") : tx("Loop: no", "Loop: off"), m_options.loop,
        m_options.loop ? "paim_anim_loop.png" : "paim_anim_once.png");

    if (svgConverted) {
        setToggle(m_glowPill, "Conv: SVG", true, "paim_gif_modePaint.png");
    } else if (blur) {
        setToggle(m_glowPill,
            fmt::format("Glow: {}x", static_cast<int>(m_options.blurGlowDiameter)), true,
            "paim_gif_glow.png");
    } else if (m_options.mode == ImportMode::Vert) {
        setToggle(m_glowPill, tx("Grad. vertical", "Vert. grad"), false, "paim_gif_modeVert.png");
    } else if (m_options.mode == ImportMode::VertX) {
        setToggle(m_glowPill, m_options.gradientWash ? "2903: 2D+Add" : "2903: 1D",
            m_options.gradientWash, "paim_gif_modeVertX.png");
    } else {
        setToggle(m_glowPill,
            m_options.glow == GlowMode::Strong ? tx("Glow: alto", "Glow: high")
            : m_options.glow == GlowMode::Soft ? tx("Glow: suave", "Glow: soft") : tx("Glow: no", "Glow: off"),
            m_options.glow != GlowMode::Off, "paim_gif_glow.png");
    }

    if (!m_plan || m_processing) return;
    // fps from real delays after decimation/merge.
    double fps = 0.0;
    if (m_plan->frames.size() > 1) {
        double totalMs = 0.0;
        for (auto const& frame : m_plan->frames) totalMs += std::max(frame.delayMs, 1);
        if (totalMs > 0.0) fps = m_plan->frames.size() * 1000.0 / totalMs;
    }
    std::string review;
    if (svgSource) {
        review = tx(" | vector directo", " | direct vector");
    } else if (svgConverted) {
        review = fmt::format(" | OpenVector ({})", svgQualityName(m_options.svgQuality));
    } else if (m_plan->mode == ImportMode::Render) {
        review = fmt::format(
            fmt::runtime(tx("\nfid {:.1f}% | detalle {:.1f}% | {} pasadas", "\nfid {:.1f}% | detail {:.1f}% | {} passes")),
            m_plan->similarity, m_plan->detailSimilarity, m_plan->renderPasses);
    } else if (usesPaintGeometry(m_plan->mode) || m_plan->mode == ImportMode::Blur ||
               m_plan->mode == ImportMode::VertX) {
        review = fmt::format(fmt::runtime(tx(" | fidelidad {:.1f}%", " | fidelity {:.1f}%")), m_plan->similarity);
    }
    std::string extra;
    if (m_plan->stampObjects > 0) {
        extra += fmt::format(fmt::runtime(tx(", {} deco de {} moldes", ", {} deco from {} templates")),
                             m_plan->stampObjects, m_plan->stamps.size());
    }
    if (m_plan->glowObjects > 0) extra += fmt::format(", {} glow", m_plan->glowObjects);
    if (m_plan->moveTriggers > 0) {
        extra += fmt::format(fmt::runtime(tx(", {} moves en {} pistas", ", {} moves on {} tracks")),
                             m_plan->moveTriggers, m_plan->motionTracks.size());
    }
    std::string adjustments;
    if (m_plan->actualDimension < m_plan->requestedDimension) {
        adjustments += fmt::format(fmt::runtime(tx(" | Auto: de {} px", " | Auto: from {} px")), m_plan->requestedDimension);
    }
    if (m_plan->sampledFrames < std::min(m_options.maxFrames, m_plan->sourceFrames)) {
        adjustments += fmt::format(fmt::runtime(tx(" | muestreo {}/{} frames", " | sampled {}/{} frames")),
            m_plan->sampledFrames, m_plan->sourceFrames);
    }
    if (m_plan->gradientObjects > 0) {
        std::size_t const animTrigs = m_plan->triggerObjects >= m_plan->gradientObjects
            ? m_plan->triggerObjects - m_plan->gradientObjects : 0;
        setStats(fmt::format(
            fmt::runtime(tx(
                "{}x{} | {} frames{} | {} colores | {}{}\n"
                "{} grad 2903 + {} anclas{} = {} obj{}",
                "{}x{} | {} frames{} | {} colors | {}{}\n"
                "{} grad 2903 + {} anchors{} = {} obj{}")),
            m_plan->width, m_plan->height, m_plan->frames.size(),
            fps > 0.0 ? fmt::format(" ({:.1f} fps)", fps) : "",
            m_plan->sourceColorCount > 0
                ? m_plan->sourceColorCount : static_cast<int>(m_plan->palette.size()),
            m_plan->strategy, review,
            m_plan->gradientObjects, m_plan->anchorObjects,
            animTrigs > 0 ? fmt::format(" + {} anim", animTrigs) : "",
            m_plan->totalObjects,
            adjustments
        ), adjustments.empty() ? ccColor3B{135, 230, 170} : ccColor3B{255, 205, 105});
        return;
    }
    setStats(fmt::format(
        fmt::runtime(tx(
            "{}x{} | {} frames{} | {} colores | {}{}\n"
            "{} formas ({} blq, {} traz, {} circ, {} tri{}) + {} triggers = {}{}",
            "{}x{} | {} frames{} | {} colors | {}{}\n"
            "{} shapes ({} blk, {} strk, {} circ, {} tri{}) + {} triggers = {}{}")),
        m_plan->width, m_plan->height, m_plan->frames.size(),
        fps > 0.0 ? fmt::format(" ({:.1f} fps)", fps) : "",
        m_plan->sourceColorCount > 0
            ? m_plan->sourceColorCount : static_cast<int>(m_plan->palette.size()),
        m_plan->strategy, review,
        m_plan->visualObjects, m_plan->blockObjects, m_plan->strokeObjects,
        m_plan->circleObjects, m_plan->triangleObjects, extra,
        m_plan->triggerObjects, m_plan->totalObjects,
        adjustments
    ), adjustments.empty() ? ccColor3B{135, 230, 170} : ccColor3B{255, 205, 105});
}

void GifImportPopup::setStats(std::string const& text, ccColor3B color) {
    if (!m_statsLabel) return;
    m_statsLabel->setColor(color);
    kit::setWrapped(m_statsLabel, text, {kColumnWidth - 10.f, kStatsHeight - 6.f}, 0.3f, 0.26f);
}

void GifImportPopup::pollSourceLoad() {
    if (!m_sourceLoad) return;
    std::optional<LoadedSource> loaded;
    {
        std::lock_guard lock(m_sourceLoad->mutex);
        if (!m_sourceLoad->result) return;
        loaded = std::move(m_sourceLoad->result);
    }
    m_sourceLoad.reset();
    hideBusy();
    // stale attempt: another file or the close cancelled it; the new one wins.
    if (loaded->cancelled) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        return;
    }
    if (!loaded->error.empty()) {
        m_pendingHistoryId.clear();
        m_pendingHistoryName.clear();
        m_pendingHistoryOriginalPath.clear();
        PaimonNotify::show(loaded->error, NotificationIcon::Error);
        return;
    }
    std::size_t const kept = loaded->source ? loaded->source->frames.size() : 0;
    applySource(loaded->path, std::move(loaded->source),
        std::move(loaded->sourceBytes), std::move(loaded->mediaType));
    if (loaded->partial) {
        PaimonNotify::show(
            fmt::format(fmt::runtime(tx("El video se corto al decodificar: solo {} frames.", "Video cut short while decoding: only {} frames.")), kept),
            NotificationIcon::Warning);
    }
}

void GifImportPopup::pollProcessing() {
    if (!m_progress) return;
    std::optional<BuildResult> result;
    std::vector<SvgFrame> generatedFrames;
    int generatedQuality = -1;
    int generatedMaxFrames = -1;
    int generatedSourceFrames = 0;
    std::shared_ptr<SourceAnimation> generatedFor;
    {
        std::lock_guard lock(m_progress->mutex);
        if (!m_progress->result) return;
        result = std::move(m_progress->result);
        generatedFrames = std::move(m_progress->generatedSvgFrames);
        generatedQuality = m_progress->generatedSvgQuality;
        generatedMaxFrames = m_progress->generatedSvgMaxFrames;
        generatedSourceFrames = m_progress->generatedSvgSourceFrames;
        generatedFor = std::move(m_progress->generatedFor);
    }
    if (!generatedFrames.empty() && generatedFor && generatedFor == m_source) {
        m_vectorizedFrames = std::move(generatedFrames);
        m_vectorizedQuality = generatedQuality;
        m_vectorizedMaxFrames = generatedMaxFrames;
        m_vectorizedSourceFrames = generatedSourceFrames;
    }
    applyProcessed(std::move(*result));
}

void GifImportPopup::refreshProgress() {
    if (!m_progress) return;
    float const value = std::clamp(
        m_progress->value.load(std::memory_order_relaxed), 0.f, 1.f);
    m_progressFill->setScaleX(value);
    if (m_progress->vectorizing.load(std::memory_order_relaxed)) {
        int const done = m_progress->vectorizeDone.load(std::memory_order_relaxed);
        int const total = m_progress->vectorizeTotal.load(std::memory_order_relaxed);
        if (total > 1) {
            setStats(fmt::format(fmt::runtime(tx("Vectorizando frames ({}/{}) | OpenVector ({})...", "Vectorizing frames ({}/{}) | OpenVector ({})...")),
                done, total, svgQualityName(m_progress->vectorizeQuality)), {255, 205, 105});
        } else {
            setStats(fmt::format(fmt::runtime(tx("Vectorizando con OpenVector ({})...", "Vectorizing with OpenVector ({})...")),
                svgQualityName(m_progress->vectorizeQuality)), {255, 205, 105});
        }
        return;
    }
    auto const stage = static_cast<BuildStage>(
        m_progress->stage.load(std::memory_order_relaxed));
    int const pass = m_progress->pass.load(std::memory_order_relaxed);
    int const passes = m_progress->passes.load(std::memory_order_relaxed);
    auto const text = passes > 1
        ? fmt::format("Render {}/{} | {} | {:.0f}%", pass, passes,
                      buildStageText(stage), value * 100.f)
        : fmt::format("{} | {:.0f}%", buildStageText(stage), value * 100.f);
    setStats(text, {255, 205, 105});
}

void GifImportPopup::displayPixels(
    std::vector<std::uint8_t> const& pixels, int width, int height, bool alias
) {
    if (width <= 0 || height <= 0 ||
        pixels.size() < static_cast<std::size_t>(width) * height * 4) return;
    if (m_previewSprite) {
        m_previewSprite->removeFromParent();
        m_previewSprite = nullptr;
    }
    auto* texture = new CCTexture2D();
    if (texture->initWithData(
        pixels.data(), kCCTexture2DPixelFormat_RGBA8888,
        width, height,
        {static_cast<float>(width), static_cast<float>(height)}
    )) {
        if (alias) texture->setAliasTexParameters();
        else texture->setAntiAliasTexParameters();
        m_previewSprite = CCSprite::createWithTexture(texture);
        float const scale = std::min(kPreviewFitWidth / width, kPreviewFitHeight / height);
        m_previewSprite->setScale(scale);
        m_previewSprite->setPosition({kPreviewCenterX, kPreviewCenterY});
        m_mainLayer->addChild(m_previewSprite, 3);
        if (m_previewHint) m_previewHint->setVisible(false);
    }
    texture->release();
}

void GifImportPopup::displaySource() {
    auto const& src = (m_scaled && !m_scaled->frames.empty()) ? m_scaled : m_source;
    if (!src || src->frames.empty()) return;
    int const width = src->width;
    int const height = src->height;
    auto const& rgba = src->frames.front().rgba;
    if (width <= 0 || height <= 0 ||
        rgba.size() < static_cast<std::size_t>(width) * height * 4) return;
    // sources can be huge; a thumbnail suffices for the first flash.
    int const stride = std::max(1, std::max(width, height) / 192);
    int const previewWidth = (width + stride - 1) / stride;
    int const previewHeight = (height + stride - 1) / stride;
    std::vector<std::uint8_t> pixels(
        static_cast<std::size_t>(previewWidth) * previewHeight * 4);
    for (int y = 0; y < previewHeight; ++y) {
        for (int x = 0; x < previewWidth; ++x) {
            std::size_t const from =
                (static_cast<std::size_t>(y * stride) * width + x * stride) * 4;
            std::size_t const to =
                (static_cast<std::size_t>(y) * previewWidth + x) * 4;
            for (int c = 0; c < 4; ++c) pixels[to + c] = rgba[from + c];
        }
    }
    displayPixels(pixels, previewWidth, previewHeight, m_options.mode == ImportMode::Blocks);
}

void GifImportPopup::refreshPreview() {
    if (!m_plan || m_plan->frames.empty()) return;
    m_previewFrame = std::clamp(m_previewFrame, 0, static_cast<int>(m_plan->frames.size()) - 1);
    int const previewScale = m_plan->mode == ImportMode::Blocks ? 1 : 2;
    int const previewWidth = m_plan->width * previewScale;
    int const previewHeight = m_plan->height * previewScale;
    auto pixels = renderPlanFrame(*m_plan, m_previewFrame, previewScale, true);
    displayPixels(pixels, previewWidth, previewHeight, m_plan->mode == ImportMode::Blocks);
}

void GifImportPopup::pollPreview() {
    if (!m_progress) return;
    std::optional<PreviewImage> image;
    {
        std::lock_guard lock(m_progress->previewMutex);
        if (m_progress->previewVersion == m_previewVersion || !m_progress->preview) return;
        m_previewVersion = m_progress->previewVersion;
        image = m_progress->preview;
    }
    displayPixels(
        image->rgba, image->width, image->height, m_options.mode == ImportMode::Blocks);
}

void GifImportPopup::tick(float dt) {
    pollSourceLoad();
    if (m_processing) {
        refreshProgress();
        pollPreview();
        pollProcessing();
        return;
    }
    if (!m_plan || m_plan->frames.size() < 2) return;
    m_previewElapsed += dt * 1000.f;
    int guard = 0;
    bool changed = false;
    while (guard++ < static_cast<int>(m_plan->frames.size())) {
        int const delay = std::max(m_plan->frames[static_cast<std::size_t>(m_previewFrame)].delayMs, 10);
        if (m_previewElapsed < delay) break;
        m_previewElapsed -= delay;
        ++m_previewFrame;
        if (m_previewFrame >= static_cast<int>(m_plan->frames.size())) {
            if (!m_options.loop) {
                m_previewFrame = static_cast<int>(m_plan->frames.size()) - 1;
                m_previewElapsed = 0.f;
                break;
            }
            m_previewFrame = 0;
        }
        changed = true;
    }
    if (changed) refreshPreview();
}

void GifImportPopup::runBackground() {
    if (!m_source) {
        PaimonNotify::show(tx("Primero elige un GIF, un video o una imagen.", "Choose a GIF, video, or image first."), NotificationIcon::Warning);
        return;
    }
    auto* editor = LevelEditorLayer::get();
    auto* ui = editor ? editor->m_editorUI : nullptr;
    if (!ui || !editor->m_objectLayer) {
        PaimonNotify::show(tx("El editor ya no esta disponible.", "The editor is no longer available."), NotificationIcon::Error);
        return;
    }

    saveOptions();
    auto const winSize = CCDirector::get()->getWinSize();
    CCPoint const workspaceCenter{winSize.width * 0.5f, winSize.height * 0.4f};
    auto const center = editor->m_objectLayer->convertToNodeSpace(workspaceCenter);
    std::shared_ptr<SourceAnimation> payloadSource = m_source;
    if (!m_source->isSvg()) {
        bool const useSvgConv = modeUsesSvgConversion(m_options.mode) &&
            (!OpenVectorBootstrap::releaseUrl().empty() || OpenVectorBootstrap::get().exists());
        if (useSvgConv) {
            int const quality = std::clamp(m_options.svgQuality, 0, 2);
            bool const isMultiFrame = m_source->frames.size() > 1;
            bool const cacheHit = !m_vectorizedFrames.empty() &&
                m_vectorizedQuality == quality &&
                (!isMultiFrame || m_vectorizedMaxFrames == m_options.maxFrames);
            if (cacheHit) {
                auto cached = std::make_shared<SourceAnimation>();
                cached->width = m_source->width;
                cached->height = m_source->height;
                cached->svgFrames = m_vectorizedFrames;
                cached->sourceFrameCount = m_vectorizedSourceFrames > 0
                    ? m_vectorizedSourceFrames
                    : static_cast<int>(m_source->frames.size());
                if (cached->svgFrames.size() == 1) {
                    cached->svgContent = cached->svgFrames.front().svgContent;
                }
                payloadSource = std::move(cached);
            } else if (!OpenVectorBootstrap::get().exists()) {
                promptInstallOpenVector();
                return;
            }
        } else {
            if (usesSoftGeometry(m_options.mode)) {
                auto library = buildSoftStampLibrary();
                m_options.softStamps = std::move(library.stamps);
                m_options.softMatchErrors = library.errors;
            }
            float const blur = m_options.mode == ImportMode::Blur ? m_options.blurRadius : 0.f;
            int const resolutionLimit = sourceResolutionLimit(m_options);
            if (!m_scaled || m_scaledFor != resolutionLimit || m_scaledBlur != blur) {
                m_scaled = prescaleSource(m_source, resolutionLimit, blur);
                m_scaledFor = resolutionLimit;
                m_scaledBlur = blur;
            }
            payloadSource = m_scaled;
        }
    }
    auto result = startBackgroundImport(ui, payloadSource, m_options, center);
    if (result.isErr()) {
        PaimonNotify::show(result.unwrapErr(), NotificationIcon::Error);
        return;
    }
    markActiveHistoryImported();
    PaimonNotify::show(
        tx("Dibujo ejecutandose en segundo plano.", "Drawing running in background."), NotificationIcon::Info);
    onClose(nullptr);
}

void GifImportPopup::markActiveHistoryImported() {
    if (!m_activeHistoryId.empty()) {
        std::string const historyId = m_activeHistoryId;
        Options const opts = m_options;
        paimon::ThreadTracker::get().spawn([historyId, opts] {
            historyStore().markImported(historyId, opts);
        });
        return;
    }
    if (!m_historyRecordState) return;
    std::lock_guard lock(m_historyRecordState->mutex);
    if (!m_historyRecordState->recordedId.empty()) {
        std::string const historyId = m_historyRecordState->recordedId;
        Options const opts = m_options;
        paimon::ThreadTracker::get().spawn([historyId, opts] {
            historyStore().markImported(historyId, opts);
        });
    } else {
        m_historyRecordState->pendingMarkImported = true;
        m_historyRecordState->pendingOptions = m_options;
    }
}

void GifImportPopup::importObjects() {
    if (m_processing) {
        PaimonNotify::show(tx("Espera a que termine la optimizacion.", "Wait for optimization to finish."), NotificationIcon::Info);
        return;
    }
    if (!m_plan) {
        PaimonNotify::show(tx("Primero elige y procesa un archivo.", "Choose and process a file first."), NotificationIcon::Warning);
        return;
    }
    auto* editor = LevelEditorLayer::get();
    auto* ui = editor ? editor->m_editorUI : nullptr;
    if (!ui || !editor->m_objectLayer) {
        PaimonNotify::show(tx("El editor ya no esta disponible.", "The editor is no longer available."), NotificationIcon::Error);
        return;
    }

    auto const winSize = CCDirector::get()->getWinSize();
    CCPoint const workspaceCenter{winSize.width * 0.5f, winSize.height * 0.4f};
    auto const center = editor->m_objectLayer->convertToNodeSpace(workspaceCenter);
    float const margin = m_options.pixelSize;
    CCPoint const origin{
        center.x - (m_plan->width * m_options.pixelSize + margin) * 0.5f,
        center.y - (m_plan->height * m_options.pixelSize + margin) * 0.5f
    };
    showBusy(tx("Creando objetos", "Creating objects"));
    WeakRef<GifImportPopup> self = this;
    WeakRef<EditorUI> targetUI = ui;
    Loader::get()->queueInMainThread([self, targetUI, origin] {
        auto popupRef = self.lock();
        auto targetRef = targetUI.lock();
        auto* popup = popupRef.data();
        auto* target = targetRef.data();
        auto* currentEditor = LevelEditorLayer::get();
        if (!popup) return;
        if (!target || !currentEditor || currentEditor->m_editorUI != target) {
            popup->hideBusy();
            PaimonNotify::show(tx("El editor ya no esta disponible.", "The editor is no longer available."), NotificationIcon::Error);
            return;
        }
        if (!popup->m_plan) {
            popup->hideBusy();
            return;
        }
        auto result = emitToEditor(target, *popup->m_plan, popup->m_options, origin);
        popup->hideBusy();
        if (result.isErr()) {
            PaimonNotify::show(result.unwrapErr(), NotificationIcon::Error);
            return;
        }
        auto const report = result.unwrap();
        popup->markActiveHistoryImported();
        PaimonNotify::show(
            fmt::format(fmt::runtime(tx("Importado: {} objetos, {} colores, {} grupos", "Imported: {} objects, {} colors, {} groups")),
                        report.objects, report.colors, report.groups),
            NotificationIcon::Success
        );
        popup->onClose(nullptr);
    });
}

void GifImportPopup::adjustResolution(int direction) {
    if (m_options.autoResolution) {
        if (direction >= 0) return;
        m_options.autoResolution = false;
        m_options.maxDimension = kMaxImportDimension;
    } else if (direction > 0 && m_options.maxDimension >= kMaxImportDimension) {
        m_options.autoResolution = true;
    } else {
        int const from = direction < 0 ? m_options.maxDimension - 1 : m_options.maxDimension;
        int const step = from >= 320 ? 32 : from >= 160 ? 16 : from >= 64 ? 8 : 4;
        m_options.maxDimension = std::clamp(
            m_options.maxDimension + direction * step, 4, kMaxImportDimension);
    }
    requestProcess();
}

void GifImportPopup::adjustColors(int direction) {
    m_options.maxColors = std::clamp(m_options.maxColors + direction * 2, 1, 64);
    requestProcess();
}

void GifImportPopup::adjustBudget(int direction) {
    m_options.objectBudget = std::clamp(m_options.objectBudget + direction * 1000, 1000, 50000);
    requestProcess();
}

void GifImportPopup::adjustFrames(int direction) {
    int const before = m_options.maxFrames;
    m_options.maxFrames = std::clamp(m_options.maxFrames + direction * 5, 1, 120);
    // video decodes once: raising the cap forces a re-decode.
    if (m_options.maxFrames > before && m_source && isVideoFile(m_path) &&
        static_cast<int>(m_source->frames.size()) < m_options.maxFrames) {
        m_pendingHistoryId = m_activeHistoryId;
        if (auto entry = historyStore().findById(m_activeHistoryId)) {
            m_pendingHistoryName = entry->fileName;
            m_pendingHistoryOriginalPath = entry->originalPath;
        }
        loadVideo(m_path);
        return;
    }
    requestProcess();
}

void GifImportPopup::adjustPixelSize(int direction) {
    m_options.pixelSize = std::clamp(m_options.pixelSize + direction, 1.f, 30.f);
    requestProcess();
}

void GifImportPopup::adjustTolerance(int direction) {
    m_options.backgroundTolerance = std::clamp(
        m_options.backgroundTolerance + direction * 4, 0, 120);
    requestProcess();
}

void GifImportPopup::cycleMode(int direction) {
    if (m_source && m_source->isSvg()) {
        PaimonNotify::show(tx("Los archivos SVG usan conversion vectorial directa.", "SVG files use direct vector conversion."), NotificationIcon::Info);
        return;
    }
    int const count = static_cast<int>(kModes.size());
    int index = 0;
    for (int i = 0; i < count; ++i) {
        if (kModes[static_cast<std::size_t>(i)].mode == m_options.mode) index = i;
    }
    bool const wasSvgConv = modeUsesSvgConversion(m_options.mode);
    int const step = direction < 0 ? -1 : 1;
    do {
        index = ((index + step) % count + count) % count;
    } while (kModes[static_cast<std::size_t>(index)].mode == ImportMode::Render && !renderEnabled());
    m_options.mode = kModes[static_cast<std::size_t>(index)].mode;
    if (modeUsesSvgConversion(m_options.mode) && (!wasSvgConv || m_options.mode == ImportMode::Svg)) {
        m_openVectorPromptDeclined = false;
    }
    // decoration touches gl: only needed if Free runs natively (mobile without OpenVector).
    bool const needsNativeFree = m_options.mode == ImportMode::Free &&
        OpenVectorBootstrap::releaseUrl().empty() && !OpenVectorBootstrap::get().exists();
    if (needsNativeFree && !stampLibraryReady() && !m_processing) {
        refreshControls();
        showBusy(tx("Leyendo la decoracion de GD", "Reading GD decoration"));
        WeakRef<GifImportPopup> self = this;
        Loader::get()->queueInMainThread([self] {
            if (paimon::isRuntimeShuttingDown()) return;
            auto popup = self.lock();
            if (!popup || !popup->getParent()) return;
            if (!popup->m_processing) buildStampLibrary();
            popup->hideBusy();
            popup->requestProcess();
        });
        return;
    }
    requestProcess();
}

void GifImportPopup::stepBackground(int) {
    toggleBackground();
}

void GifImportPopup::toggleBackground() {
    m_options.background = m_options.background == BackgroundMode::AutoBorder
        ? BackgroundMode::Keep : BackgroundMode::AutoBorder;
    requestProcess();
}

void GifImportPopup::toggleSampling() {
    if (m_source && m_source->isSvg()) return;
    bool const svgConverted = modeUsesSvgConversion(m_options.mode) &&
        (!OpenVectorBootstrap::releaseUrl().empty() || OpenVectorBootstrap::get().exists());
    if (svgConverted) {
        // Low (2) -> Med (1) -> High (0) -> Low (2)
        m_options.svgQuality = m_options.svgQuality == 2 ? 1
            : m_options.svgQuality == 1 ? 0 : 2;
        requestProcess();
        return;
    }
    if (m_options.mode == ImportMode::Blur) {
        m_options.blurRadius = m_options.blurRadius == 0.f ? 0.6f
            : m_options.blurRadius < 0.8f ? 1.f
            : m_options.blurRadius < 1.3f ? 1.6f : 0.f;
        requestProcess();
        return;
    }
    if (m_options.mode != ImportMode::Blocks &&
        m_options.mode != ImportMode::Paint &&
        m_options.mode != ImportMode::Render &&
        m_options.mode != ImportMode::Free &&
        m_options.mode != ImportMode::VertX) return;
    m_options.sampling = m_options.sampling == SamplingMode::Smooth
        ? SamplingMode::Pixel : SamplingMode::Smooth;
    requestProcess();
}

void GifImportPopup::toggleDither() {
    bool const svgConverted = modeUsesSvgConversion(m_options.mode) &&
        (!OpenVectorBootstrap::releaseUrl().empty() || OpenVectorBootstrap::get().exists());
    if ((m_source && m_source->isSvg()) ||
        svgConverted ||
        m_options.mode == ImportMode::Paint) {
        m_options.optimize = !m_options.optimize;
        requestProcess();
        return;
    }
    if (usesSoftGeometry(m_options.mode) || usesGradientMesh(m_options.mode)) {
        m_options.softBackdrop = !m_options.softBackdrop;
        requestProcess();
        return;
    }
    if (m_options.mode != ImportMode::Blocks) return;
    m_options.dither = !m_options.dither;
    requestProcess();
}

void GifImportPopup::toggleLoop() {
    m_options.loop = !m_options.loop;
    requestProcess();
}

void GifImportPopup::toggleGlow() {
    bool const svgConverted = !(m_source && m_source->isSvg()) &&
        modeUsesSvgConversion(m_options.mode) &&
        (!OpenVectorBootstrap::releaseUrl().empty() || OpenVectorBootstrap::get().exists());
    if (svgConverted) return;
    if (m_options.mode == ImportMode::Vert) return;
    if (m_options.mode == ImportMode::VertX) {
        m_options.gradientWash = !m_options.gradientWash;
        requestProcess();
        return;
    }
    if (m_options.mode == ImportMode::Blur) {
        m_options.blurGlowDiameter = m_options.blurGlowDiameter == 2.f ? 4.f
            : m_options.blurGlowDiameter == 4.f ? 6.f
            : m_options.blurGlowDiameter == 6.f ? 10.f
            : m_options.blurGlowDiameter == 10.f ? 16.f
            : m_options.blurGlowDiameter == 16.f ? 20.f
            : m_options.blurGlowDiameter == 20.f ? 2.f : 4.f;
        requestProcess();
        return;
    }
    m_options.glow = m_options.glow == GlowMode::Off ? GlowMode::Soft
        : m_options.glow == GlowMode::Soft ? GlowMode::Strong
        : GlowMode::Off;
    requestProcess();
}

void GifImportPopup::showBusy(std::string const& text) {
    if (m_busyOverlay) return;
    auto* overlay = PaimonLoadingOverlay::create(text, 30.f);
    m_busyOverlay = overlay;
    if (overlay) overlay->showLocal(m_mainLayer, 300);
}

void GifImportPopup::hideBusy() {
    auto overlay = m_busyOverlay.lock();
    m_busyOverlay.reset();
    if (overlay) overlay->dismiss();
}

GifImportPopup::~GifImportPopup() {
    cancelSourceLoad();
    cancelVectorize();
    if (m_progress) m_progress->cancelled.store(true, std::memory_order_relaxed);
}

void GifImportPopup::cancelSourceLoad() {
    if (m_sourceLoad && m_sourceLoad->progress) {
        m_sourceLoad->progress->cancelled.store(true, std::memory_order_relaxed);
    }
}

void GifImportPopup::cancelVectorize() {
    if (m_vectorizeCancel) {
        m_vectorizeCancel->store(true, std::memory_order_relaxed);
        m_vectorizeCancel.reset();
    }
}

void GifImportPopup::openSvgCreditsPopup() {
    bool const installed = OpenVectorBootstrap::get().exists();
    std::string const status = installed
        ? tx("<cg>Instalado localmente</c>", "<cg>Installed locally</c>")
        : tx("<cy>No instalado aun</c> (se descarga al usar modo SVG)", "<cy>Not installed yet</c> (downloaded when using SVG mode)");
    std::string const body = fmt::format(
        fmt::runtime(tx(
            "El motor complementario que convierte imagenes a <cy>SVG</c> en local "
            "fue sacado de <cg>OpenVector</c> por <cy>Microck</c> (licencia MIT).\n\n"
            "Repositorio oficial:\n<cb>github.com/Microck/openvector</c>\n\n"
            "Estado: {}\n"
            "Calidad por defecto: <cg>Low</c> (mejor eficiencia y limpieza en GD).",
            "The companion engine that converts images to <cy>SVG</c> locally "
            "comes from <cg>OpenVector</c> by <cy>Microck</c> (MIT license).\n\n"
            "Official repository:\n<cb>github.com/Microck/openvector</c>\n\n"
            "Status: {}\n"
            "Default quality: <cg>Low</c> (best efficiency and cleanliness in GD).")),
        status);
    geode::createQuickPopup(
        tx("Creditos - Motor SVG", "Credits - SVG Engine"),
        body,
        tx("Cerrar", "Close"),
        tx("Abrir GitHub", "Open GitHub"),
        [](auto*, bool openRepo) {
            if (openRepo) {
                geode::utils::web::openLinkInBrowser(OpenVectorBootstrap::kRepoUrl);
            }
        }
    );
}

void GifImportPopup::promptInstallOpenVector() {
    if (OpenVectorBootstrap::get().isDownloading()) {
        PaimonNotify::show(tx("OpenVector ya se esta descargando...", "OpenVector is already downloading..."), NotificationIcon::Info);
        return;
    }
    if (OpenVectorBootstrap::releaseUrl().empty()) {
        PaimonNotify::show(
            tx("OpenVector solo esta disponible en PC. Usa archivos .svg o los modos nativos.",
               "OpenVector is only available on PC. Use .svg files or native modes."),
            NotificationIcon::Warning);
        m_options.mode = ImportMode::Blocks;
        requestProcess();
        return;
    }
    WeakRef<GifImportPopup> self = this;
    geode::createQuickPopup(
        tx("Motor complementario OpenVector", "OpenVector Companion Engine"),
        tx("Todos los modos excepto <cy>Bloques</c>, <cy>Blur</c> y <cy>Circulos</c> usan el "
           "motor local <cg>OpenVector</c> (<cb>Microck/openvector</c>, licencia MIT) para "
           "convertir imagenes y frames de GIF a <cy>SVG</c> antes de crear los objetos.\n\n"
           "Calidad predeterminada: <cg>Low</c> (~23 MB de descarga unica).\n"
           "Deseas descargarlo e instalarlo ahora?",
           "All modes except <cy>Blocks</c>, <cy>Blur</c>, and <cy>Circles</c> use the "
           "local <cg>OpenVector</c> engine (<cb>Microck/openvector</c>, MIT license) to "
           "convert images and GIF frames to <cy>SVG</c> before creating objects.\n\n"
           "Default quality: <cg>Low</c> (~23 MB one-time download).\n"
           "Do you want to download and install it now?"),
        tx("Cancelar", "Cancel"),
        tx("Instalar", "Install"),
        [self](auto*, bool install) {
            auto popupRef = self.lock();
            auto* popup = popupRef.data();
            if (!popup) return;
            if (!install) {
                popup->m_openVectorPromptDeclined = true;
                popup->setStats(
                    tx("OpenVector no instalado. Usa Bloques/Blur/Circulos o instala OpenVector.",
                       "OpenVector not installed. Use Blocks/Blur/Circles or install OpenVector."),
                    {255, 205, 105});
                return;
            }
            popup->showBusy(tx("Instalando OpenVector...", "Installing OpenVector..."));
            if (popup->m_progressTrack && popup->m_progressFill) {
                popup->m_progressTrack->setVisible(true);
                popup->m_progressFill->setVisible(true);
                popup->m_progressFill->setScaleX(0.f);
            }
            popup->setStats(tx("Descargando motor complementario OpenVector...", "Downloading OpenVector companion engine..."), {255, 205, 105});
            OpenVectorBootstrap::get().ensureInstalled(
                [self](OpenVectorBootstrapProgress const& p) {
                    auto ref = self.lock();
                    auto* pop = ref.data();
                    if (!pop) return;
                    if (pop->m_progressFill) {
                        pop->m_progressFill->setScaleX(std::clamp(p.percent, 0.f, 1.f));
                    }
                    if (!p.message.empty()) {
                        pop->setStats(p.message, {255, 205, 105});
                    }
                },
                [self](bool ok, std::string const& pathOrErr) {
                    auto ref = self.lock();
                    auto* pop = ref.data();
                    if (!pop) return;
                    pop->hideBusy();
                    if (pop->m_progressTrack && pop->m_progressFill) {
                        pop->m_progressTrack->setVisible(false);
                        pop->m_progressFill->setVisible(false);
                    }
                    if (!ok) {
                        PaimonNotify::show(pathOrErr, NotificationIcon::Error);
                        pop->setStats(pathOrErr, {255, 120, 120});
                        return;
                    }
                    PaimonNotify::show(tx("Motor SVG OpenVector instalado.", "OpenVector SVG engine installed."), NotificationIcon::Success);
                    pop->requestProcess();
                }
            );
        }
    );
}

} // namespace paimon::gifimport
