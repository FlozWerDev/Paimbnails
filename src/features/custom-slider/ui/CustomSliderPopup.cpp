#include "../../../utils/FilesystemPath.hpp"
#include "CustomSliderPopup.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../hooks/SliderThumbHook.hpp"
#include "../services/CustomSliderManager.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/ShapeStencil.hpp"
#include "../../icon-gradients/GradientCache.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <fmt/format.h>

using namespace geode::prelude;
using namespace cocos2d;
using namespace paimon::slider;

namespace {
namespace kit = paimon::configkit;
using paimon::loc::tx;

struct LabelPair {
    const char* es;
    const char* en;
};

constexpr LabelPair kIconTypeNames[] = {
    {"Cubo", "Cube"},
    {"Nave", "Ship"},
    {"Bola", "Ball"},
    {"OVNI", "UFO"},
    {"Onda", "Wave"},
    {"Robot", "Robot"},
    {"Arana", "Spider"},
    {"Swing", "Swing"},
};
constexpr int kIconTypeCount = 8;
constexpr LabelPair kModeNames[] = {
    {"Icono", "Icon"},
    {"Imagen", "Image"},
    {"GIF", "GIF"},
};
constexpr LabelPair kAnimTypeNames[] = {
    {"Ninguna", "None"},
    {"Rebote", "Bounce"},
    {"Girar", "Spin"},
    {"Ambas", "Both"},
};
}

CustomSliderPopup* CustomSliderPopup::create() {
    auto* ret = new CustomSliderPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CustomSliderPopup::init() {
    if (!PaimonPopup::init(400.f, 280.f)) return false;
    paimon::markDynamicPopup(this);
    this->setTitle(tx("Slider Personalizado", "Custom Slider"));
    this->addInfoButton(tx("Slider Personalizado", "Custom Slider"),
        tx("Cambia el puntero de las barras del juego por tu icono, una imagen o un GIF. "
           "La <cy>Vista</c> muestra como se vera. En <cg>Avanzado</c> ajustas la animacion "
           "y en que barras se aplica.",
           "Replace the game slider thumb with your icon, an image, or a GIF. "
           "The <cy>Preview</c> shows how it will look. In <cg>Advanced</c>, configure "
           "drag animation and target sliders."),
        Anchor::TopLeft, {36.f, -18.f});

    auto content = m_mainLayer->getContentSize();

    {
        float px = content.width - 30.f, py = content.height - 26.f;
        auto* bg = paimon::ui::makeInset({34.f, 34.f}, 80);
        bg->setAnchorPoint({0.5f, 0.5f});
        bg->setPosition({px, py});
        m_mainLayer->addChild(bg, 4);
        m_previewNode = CCNode::create();
        m_previewNode->setPosition({px, py});
        m_mainLayer->addChild(m_previewNode, 5);

        auto* lbl = CCLabelBMFont::create(tx("Vista", "Preview"), "chatFont.fnt");
        lbl->setScale(0.4f);
        lbl->setColor(kit::kDescColor);
        lbl->setPosition({px, py - 23.f});
        m_mainLayer->addChild(lbl, 4);
    }

    rebuild();

    auto* resetSpr = ButtonSprite::create(tx("Restaurar", "Reset"), "goldFont.fnt", "GJ_button_06.png", 0.7f);
    if (resetSpr) resetSpr->setScale(0.5f);
    auto* resetBtn = CCMenuItemExt::createSpriteExtra(resetSpr,
        [this](CCMenuItemSpriteExtra*) {
            CustomSliderManager::get().resetToDefaults();
            reapplyAllSliders();
            scheduleRebuild();
        });
    resetBtn->setPosition({content.width / 2.f, 18.f});
    m_buttonMenu->addChild(resetBtn);

    return true;
}

void CustomSliderPopup::onExit() {
    if (m_sliderRefreshPending) {
        this->unschedule(schedule_selector(CustomSliderPopup::applySliderRefresh));
        reapplyAllSliders();
    }
    CustomSliderManager::get().saveConfig();
    Popup::onExit();
}

void CustomSliderPopup::scheduleRebuild() {
    Ref<CustomSliderPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (self && self->getParent()) self->rebuild();
    });
}

void CustomSliderPopup::scheduleSliderRefresh() {
    m_sliderRefreshPending = true;
    this->unschedule(schedule_selector(CustomSliderPopup::applySliderRefresh));
    this->scheduleOnce(schedule_selector(CustomSliderPopup::applySliderRefresh), 0.08f);
}

void CustomSliderPopup::applySliderRefresh(float) {
    m_sliderRefreshPending = false;
    reapplyAllSliders();
}

void CustomSliderPopup::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
        m_shapeGridMenu = nullptr;
    }

    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 36.f - 34.f;
    float innerW = kit::cardInnerWidth(scrollW);

    auto& cfg = CustomSliderManager::get().config();

    auto* hero = kit::makeHeroToggle(scrollW,
        tx("Slider personalizado", "Custom Slider"),
        tx("Cambia el puntero de las barras deslizantes del juego.",
           "Customize the thumb of the game's sliders."),
        cfg.enabled,
        [this](bool v) {
            CustomSliderManager::get().config().enabled = v;
            refreshPreview();
            reapplyAllSliders();
        });

    auto* tabs = kit::makeTabBar(scrollW, {tx("Basico", "Basic"), tx("Avanzado", "Advanced")}, m_tab,
        [this](int i) {
            m_tab = i;
            scheduleRebuild();
        });

    std::vector<CCNode*> items = {hero, tabs};
    if (m_tab == 0) {
        for (auto* card : buildBasicCards(scrollW, innerW)) items.push_back(card);
    } else {
        for (auto* card : buildAdvancedCards(scrollW, innerW)) items.push_back(card);
    }

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    m_scroll->setPosition({12.f, 34.f});
    m_mainLayer->addChild(m_scroll);

    refreshPreview();
}

std::vector<CCNode*> CustomSliderPopup::buildBasicCards(float scrollW, float innerW) {
    auto& cfg = CustomSliderManager::get().config();

    std::vector<CCNode*> styleRows;
    styleRows.push_back(kit::makeSelectRow(innerW,
        tx("Tipo de puntero", "Thumb Type"),
        tx("Icono del juego, una imagen tuya o un GIF animado.",
           "Game icon, your own image, or an animated GIF."),
        {tx(kModeNames[0].es, kModeNames[0].en),
         tx(kModeNames[1].es, kModeNames[1].en),
         tx(kModeNames[2].es, kModeNames[2].en)},
        static_cast<int>(cfg.thumbMode),
        [this](int v) {
            CustomSliderManager::get().config().thumbMode = static_cast<SliderThumbMode>(v);
            refreshPreview();
            reapplyAllSliders();
            scheduleRebuild(); // cambian las opciones visibles
        }));

    const bool isIconMode = (cfg.thumbMode == SliderThumbMode::Icon);

    if (isIconMode) {
        std::vector<std::string> iconNames;
        iconNames.reserve(kIconTypeCount);
        for (int i = 0; i < kIconTypeCount; ++i) {
            iconNames.emplace_back(tx(kIconTypeNames[i].es, kIconTypeNames[i].en));
        }
        styleRows.push_back(kit::makeSelectRow(innerW,
            tx("Vehiculo", "Gamemode"), nullptr,
            iconNames, static_cast<int>(cfg.iconType),
            [this](int v) {
                CustomSliderManager::get().config().iconType = static_cast<SliderIconType>(v);
                refreshPreview();
                reapplyAllSliders();
            }));
        styleRows.push_back(kit::makeToggleRow(innerW,
            tx("Usar tu icono", "Use your icon"),
            tx("Muestra el icono que llevas equipado en el juego.",
               "Uses the icon you currently have equipped."),
            cfg.usePlayerIcon,
            [this](bool v) {
                CustomSliderManager::get().config().usePlayerIcon = v;
                refreshPreview();
                reapplyAllSliders();
            }));
        styleRows.push_back(kit::makeToggleRow(innerW,
            tx("Usar tus colores", "Use your colors"),
            tx("Pinta el icono con tus colores del juego.",
               "Colors the icon with your player colors."),
            cfg.usePlayerColors,
            [this](bool v) {
                CustomSliderManager::get().config().usePlayerColors = v;
                refreshPreview();
                reapplyAllSliders();
            }));

        bool gradientsReady = paimon::icon_gradients::moduleEnabled();
        styleRows.push_back(kit::makeToggleRow(innerW,
            tx("Usar gradientes", "Use gradients"),
            gradientsReady
                ? tx("Pinta el puntero con los gradientes de tus iconos.",
                     "Colors the thumb using your icon gradients.")
                : tx("Activa Icon Gradients para usar esta opcion.",
                     "Enable Icon Gradients to use this option."),
            cfg.useGradients,
            [this](bool v) {
                CustomSliderManager::get().config().useGradients = v;
                refreshPreview();
                reapplyAllSliders();
            }));
    } else {
        std::string fileName = cfg.customImagePath.empty()
            ? tx("Ningun archivo elegido", "No file chosen")
            : paimon::paths::toUtf8(
                  std::filesystem::path(cfg.customImagePath).filename());
        if (fileName.size() > 28) fileName = fileName.substr(0, 25) + "...";

        styleRows.push_back(kit::makeButtonRow(innerW,
            tx("Imagen", "Image"), fileName.c_str(), tx("Elegir", "Choose"),
            [this] { onPickImage(); }));

        styleRows.push_back(kit::makeToggleRow(innerW,
            tx("Marco", "Frame"),
            tx("Recorta la imagen dentro de una forma.", "Clips the image inside a shape."),
            cfg.containerEnabled,
            [this](bool v) {
                CustomSliderManager::get().config().containerEnabled = v;
                refreshPreview();
                reapplyAllSliders();
                scheduleRebuild(); // muestra/oculta borde y formas
            }));

        if (cfg.containerEnabled) {
            styleRows.push_back(kit::makeToggleRow(innerW,
                tx("Borde del marco", "Frame Border"),
                tx("Dibuja un contorno alrededor de la forma.", "Draws an outline around the shape."),
                cfg.containerBorderEnabled,
                [this](bool v) {
                    CustomSliderManager::get().config().containerBorderEnabled = v;
                    refreshPreview();
                    reapplyAllSliders();
                }));

            {
                constexpr float kCell    = 18.f;
                constexpr int   kCols    = 10;
                constexpr float kGridGap = 2.f;
                const float gridW = kCols * kCell + (kCols - 1) * kGridGap;
                const float gridH = 2.f * kCell + kGridGap;
                const float rowH  = gridH + 18.f;

                auto* row = CCNode::create();
                row->setAnchorPoint({0.f, 0.f});
                row->setContentSize({innerW, rowH});

                auto* title = CCLabelBMFont::create(tx("Forma del marco", "Frame Shape"), "bigFont.fnt");
                title->setAnchorPoint({0.f, 1.f});
                title->limitLabelWidth(innerW - 20.f, 0.40f, 0.1f);
                title->setPosition({10.f, rowH - 2.f});
                row->addChild(title);

                m_shapeGridMenu = CCMenu::create();
                m_shapeGridMenu->setAnchorPoint({0.5f, 0.5f});
                m_shapeGridMenu->ignoreAnchorPointForPosition(false);
                m_shapeGridMenu->setContentSize({gridW, gridH});
                m_shapeGridMenu->setPosition({innerW / 2.f, gridH / 2.f});
                m_shapeGridMenu->setTouchPriority(
                    CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
                m_shapeGridMenu->setLayout(
                    RowLayout::create()
                        ->setGap(kGridGap)
                        ->setGrowCrossAxis(true)
                        ->setCrossAxisOverflow(false)
                        ->setCrossAxisAlignment(AxisAlignment::Center)
                        ->setAutoScale(false)
                );
                row->addChild(m_shapeGridMenu, 5);
                rebuildShapeGrid();

                styleRows.push_back(row);
            }
        }
    }

    auto* styleCard = kit::makeCard(scrollW, tx("Estilo del puntero", "Thumb Style"), {120, 210, 255}, styleRows);

    auto* sizeCard = kit::makeCard(scrollW, tx("Tamaño", "Size"), {255, 200, 100}, {
        kit::makeSliderRow(innerW,
            tx("Tamaño del puntero", "Thumb Size"),
            tx("Que tan grande se ve sobre la barra.", "How large it appears on the slider."),
            cfg.iconScale, 0.10, 1.0,
            [](double v) { return fmt::format("x{:.2f}", v); },
            [this](double v) {
                CustomSliderManager::get().config().iconScale = static_cast<float>(v);
                updatePreviewScale();
                scheduleSliderRefresh();
            }),
    });

    return {styleCard, sizeCard, kit::makeHint(scrollW,
        tx("En Avanzado: animacion al arrastrar y en que barras se aplica.",
           "In Advanced: drag animation and which sliders it applies to."))};
}

std::vector<CCNode*> CustomSliderPopup::buildAdvancedCards(float scrollW, float innerW) {
    auto& cfg = CustomSliderManager::get().config();

    auto* animCard = kit::makeCard(scrollW, tx("Animacion al arrastrar", "Drag Animation"), {255, 140, 220}, {
        kit::makeToggleRow(innerW,
            tx("Animar", "Animate"),
            tx("El puntero reacciona cuando lo arrastras.", "The thumb reacts when you drag it."),
            cfg.animateOnDrag,
            [](bool v) { CustomSliderManager::get().config().animateOnDrag = v; }),
        kit::makeSelectRow(innerW,
            tx("Tipo", "Type"), nullptr,
            {tx(kAnimTypeNames[0].es, kAnimTypeNames[0].en),
             tx(kAnimTypeNames[1].es, kAnimTypeNames[1].en),
             tx(kAnimTypeNames[2].es, kAnimTypeNames[2].en),
             tx(kAnimTypeNames[3].es, kAnimTypeNames[3].en)},
            static_cast<int>(cfg.animType),
            [](int v) { CustomSliderManager::get().config().animType = static_cast<SliderAnimType>(v); }),
        kit::makeSliderRow(innerW,
            tx("Duracion", "Duration"),
            tx("Cuanto dura la animacion.", "How long the animation lasts."),
            cfg.animDuration, 0.05, 0.5,
            [](double v) { return fmt::format("{:.2f}s", v); },
            [](double v) { CustomSliderManager::get().config().animDuration = static_cast<float>(v); }),
        kit::makeSliderRow(innerW,
            tx("Rebote", "Bounce"),
            tx("Cuanto crece el puntero al agarrarlo.", "How much the thumb grows when grabbed."),
            cfg.animBounceScale, 1.0, 2.0,
            [](double v) { return fmt::format("{:.0f}%", (v - 1.0) * 100.0); },
            [](double v) { CustomSliderManager::get().config().animBounceScale = static_cast<float>(v); }),
        kit::makeSliderRow(innerW,
            tx("Giro", "Spin"),
            tx("Cuantos grados gira al moverse.", "How many degrees it rotates while moving."),
            cfg.animRotateDeg, 5.0, 45.0,
            [](double v) { return fmt::format("{:.0f}", v); },
            [](double v) { CustomSliderManager::get().config().animRotateDeg = static_cast<float>(v); }),
    });

    auto* targetsCard = kit::makeCard(scrollW, tx("Donde se aplica", "Where it applies"), {130, 240, 170}, {
        kit::makeToggleRow(innerW,
            tx("Opciones y volumen", "Options & Volume"),
            tx("Barras del menu de opciones y del volumen.", "Sliders in the options and volume menus."),
            cfg.targets.optionsSliders,
            [this](bool v) {
                CustomSliderManager::get().config().targets.optionsSliders = v;
                reapplyAllSliders();
            }),
        kit::makeToggleRow(innerW,
            tx("Editor", "Editor"),
            tx("Barras dentro del editor de niveles.", "Sliders inside the level editor."),
            cfg.targets.editorSliders,
            [this](bool v) {
                CustomSliderManager::get().config().targets.editorSliders = v;
                reapplyAllSliders();
            }),
        kit::makeToggleRow(innerW,
            tx("Garage", "Garage"),
            tx("Barras de la pantalla de iconos.", "Sliders in the icon kit screen."),
            cfg.targets.garageSliders,
            [this](bool v) {
                CustomSliderManager::get().config().targets.garageSliders = v;
                reapplyAllSliders();
            }),
    });

    return {animCard, targetsCard};
}

void CustomSliderPopup::rebuildShapeGrid() {
    if (!m_shapeGridMenu) return;
    m_shapeGridMenu->removeAllChildren();

    auto const& cfg = CustomSliderManager::get().config();
    auto shapes = getGeometricShapes();
    constexpr float kCell = 18.f;

    for (size_t i = 0; i < shapes.size(); i++) {
        auto const& shapeName = shapes[i].first;
        bool selected = (cfg.containerShape == shapeName);

        ccColor3B bgCol = selected ? ccColor3B{40, 120, 40} : paimon::ui::palette::ink;
        GLubyte bgAlpha = selected ? 220 : 140;
        auto* cellBg = paimon::ui::makeInset({kCell, kCell}, bgAlpha, bgCol);

        if (auto* icon = createShapeStencil(shapeName, kCell - 6.f)) {
            icon->setAnchorPoint({0.5f, 0.5f});
            icon->setPosition({kCell * 0.5f, kCell * 0.5f});
            cellBg->addChild(icon);
        }

        std::string shapeCopy = shapeName;
        auto* btn = CCMenuItemExt::createSpriteExtra(cellBg,
            [this, shapeCopy](CCMenuItemSpriteExtra*) {
                CustomSliderManager::get().config().containerShape = shapeCopy;
                rebuildShapeGrid();
                refreshPreview();
                reapplyAllSliders();
            });
        m_shapeGridMenu->addChild(btn);
    }
    m_shapeGridMenu->updateLayout();
}

void CustomSliderPopup::onPickImage() {
    WeakRef<CustomSliderPopup> self = this;
    pt::pickImage([self](geode::Result<std::optional<std::filesystem::path>> result) {
        auto popup = self.lock();
        if (!popup) return;
        auto opt = std::move(result).unwrapOr(std::nullopt);
        if (!opt.has_value() || opt->empty()) return;
        auto path = *opt;
        auto& cfg = CustomSliderManager::get().config();
        auto dest = CustomSliderManager::get().imagesDir() / path.filename();
        std::error_code ec;
        std::filesystem::copy_file(path, dest, std::filesystem::copy_options::overwrite_existing, ec);
        cfg.customImagePath = ec ? paimon::paths::toUtf8(path) : paimon::paths::toUtf8(dest);
        CustomSliderManager::get().invalidateImageCache();
        auto* p = static_cast<CustomSliderPopup*>(popup.data());
        p->reapplyAllSliders();
        p->rebuild(); // refresca el nombre de archivo y la vista previa
    });
}

void CustomSliderPopup::refreshPreview() {
    if (!m_previewNode) return;
    m_previewNode->removeAllChildren();
    m_previewContent = nullptr;

    auto& cfg = CustomSliderManager::get().config();
    if (!cfg.enabled) {
        auto* lbl = CCLabelBMFont::create("OFF", "bigFont.fnt");
        lbl->setScale(0.3f); lbl->setColor({150, 150, 150});
        m_previewNode->addChild(lbl); return;
    }

    auto* content = CustomSliderManager::get().createThumbNode();
    if (!content) {
        auto* lbl = CCLabelBMFont::create("?", "bigFont.fnt");
        lbl->setScale(0.5f);
        lbl->setColor({150, 150, 150});
        m_previewNode->addChild(lbl);
        return;
    }

    content->setPosition({0.f, 0.f});
    m_previewNode->addChild(content);
    m_previewContent = content;
    m_previewScalePerUnit = content->getScale() / std::max(cfg.iconScale, 0.01f);
}

void CustomSliderPopup::updatePreviewScale() {
    if (!m_previewContent) return;
    m_previewContent->setScale(
        m_previewScalePerUnit * CustomSliderManager::get().config().iconScale);
}

void CustomSliderPopup::reapplyAllSliders() {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    refreshCustomSliders(scene);
}
