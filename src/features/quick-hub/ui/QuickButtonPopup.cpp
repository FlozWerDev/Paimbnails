#include "../../../ui/PaimonPopup.hpp"
#include "QuickButtonPopup.hpp"

#include "QuickButtonEditKit.hpp"
#include "QuickButtonImagePopup.hpp"
#include "QuickButtonSfxPopup.hpp"
#include "RadialVisuals.hpp"
#include "../services/QuickButtonSfx.hpp"
#include "../services/QuickHubManager.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"

#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/utils/string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <vector>

using namespace geode::prelude;

namespace paimon::quickhub {
namespace {

using paimon::loc::tx;

constexpr float kPopupW = 400.f;
constexpr float kPopupH = 312.f;

// frames validate at list build, so a texture pack missing one just skips it.
std::vector<const char*> const& curatedIconFrames() {
    static const std::vector<const char*> frames = {
        "GJ_optionsBtn_001.png", "GJ_hammerIcon_001.png", "GJ_infoBtn_001.png",
        "GJ_musicOnBtn_001.png", "GJ_paintBtn_001.png", "GJ_starBtn_001.png",
        "GJ_chatBtn_001.png", "GJ_replayBtn_001.png", "gj_heartOn_001.png",
        "GJ_searchBtn_001.png", "GJ_profileButton_001.png", "GJ_storeBtn_001.png",
        "GJ_menuBtn_001.png", "GJ_creatorBtn_001.png", "GJ_likeBtn_001.png",
        "GJ_plusBtn_001.png", "GJ_deleteIcon_001.png", "GJ_trashBtn_001.png",
        "GJ_updateBtn_001.png", "GJ_reportBtn_001.png", "GJ_starsIcon_001.png",
        "GJ_coinsIcon_001.png", "GJ_moonsIcon_001.png", "GJ_downloadsIcon_001.png",
        "GJ_timeIcon_001.png", "GJ_swordIcon_001.png", "GJ_shieldIcon_001.png",
        "GJ_demonIcon_001.png", "GJ_locked_001.png", "GJ_lockGray_001.png",
        "GJ_sFavIcon_001.png", "GJ_sTrendingIcon_001.png", "GJ_sMagicIcon_001.png",
        "GJ_filterIcon_001.png", "GJ_sortIcon_001.png", "GJ_arrow_03_001.png",
        "GJ_playBtn_001.png", "GJ_editBtn_001.png", "GJ_cancelDownloadBtn_001.png",
        "GJ_homeBtn_001.png", "GJ_gauntletBtn_001.png", "GJ_mpBtn_001.png",
    };
    return frames;
}

std::vector<cocos2d::ccColor3B> const& presetColors() {
    static const std::vector<cocos2d::ccColor3B> colors = {
        {120, 200, 255}, {120, 255, 150}, {255, 214, 110}, {255, 130, 140},
        {200, 150, 255}, {255, 165, 220}, {150, 240, 230}, {230, 235, 245},
    };
    return colors;
}

class IconPickerPopup : public PaimonPopup {
public:
    static IconPickerPopup* create(std::string current, std::function<void(std::string)> onPick) {
        auto* ret = new IconPickerPopup();
        ret->m_current = std::move(current);
        ret->m_onPick = std::move(onPick);
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

protected:
    std::string m_current;
    std::function<void(std::string)> m_onPick;

    bool init() {
        if (!PaimonPopup::init(360.f, 250.f)) return false;
        paimon::markDynamicPopup(this);
        this->setTitle(tx("Elegir icono", "Choose icon"));
        this->addCorners();

        auto size = m_mainLayer->getContentSize();

        constexpr float listW = 300.f;
        constexpr float listH = 168.f;
        float listX = (size.width - listW) * 0.5f;
        float listY = 26.f;

        if (auto* panel = paimon::ui::makeInset({listW + 10.f, listH + 10.f}, 110)) {
            panel->setPosition({listX - 5.f, listY - 5.f});
            m_mainLayer->addChild(panel, 0);
        }

        auto scroll = ScrollLayer::create({listW, listH});
        if (scroll) scroll->setAnchorPoint({0.f, 0.f});
        scroll->setPosition({listX, listY});
        m_mainLayer->addChild(scroll, 1);

        auto* content = scroll->m_contentLayer;

        constexpr int cols = 5;
        constexpr float cell = listW / cols; // 60
        const float iconBox = cell - 20.f;

        // captured icon first: almost always the wanted one.
        std::vector<std::string> valid;
        if (!m_current.empty() && paimon::SpriteHelper::safeCreateWithFrameName(m_current.c_str())) {
            valid.push_back(m_current);
        }
        for (auto const* frame : curatedIconFrames()) {
            if (frame == m_current) continue;
            if (paimon::SpriteHelper::safeCreateWithFrameName(frame)) valid.emplace_back(frame);
        }

        int count = static_cast<int>(valid.size());
        int rows = (count + cols - 1) / cols;
        float contentH = std::max(static_cast<float>(rows) * cell, listH);
        content->setContentSize({listW, contentH});

        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        menu->setContentSize({listW, contentH});
        content->addChild(menu);

        for (int i = 0; i < count; ++i) {
            int col = i % cols;
            int row = i / cols;
            float x = col * cell + cell * 0.5f;
            float y = contentH - (row * cell + cell * 0.5f);
            std::string frame = valid[static_cast<size_t>(i)];
            bool isCurrent = (frame == m_current);

            auto holder = CCNode::create();
            holder->setContentSize({cell, cell});

            if (auto* card = paimon::SpriteHelper::safeCreateScale9(
                    isCurrent ? "GJ_button_02.png" : "GJ_button_04.png")) {
                card->setContentSize({cell - 6.f, cell - 6.f});
                card->setPosition({cell * 0.5f, cell * 0.5f});
                holder->addChild(card, 0);
            }

            if (auto* icon = makeFittedIcon(frame, iconBox)) {
                icon->setPosition({cell * 0.5f, cell * 0.5f});
                holder->addChild(icon, 1);
            }

            auto item = CCMenuItemExt::createSpriteExtra(holder, [this, frame](CCMenuItemSpriteExtra*) {
                if (m_onPick) m_onPick(frame);
                this->keyBackClicked();
            });
            item->setPosition({x, y});
            menu->addChild(item);
        }

        scroll->moveToTop();
        return true;
    }
};

} // namespace

QuickButtonPopup* QuickButtonPopup::s_instance = nullptr;

bool QuickButtonPopup::isOpen() {
    return s_instance != nullptr;
}

QuickButtonPopup* QuickButtonPopup::create(CustomQuickButton candidate) {
    auto ret = new QuickButtonPopup();
    ret->m_candidate = std::move(candidate);
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool QuickButtonPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    s_instance = this;

    m_editing = QuickHubManager::get().getCustomButton(m_candidate.id).has_value();
    this->setTitle(m_editing ? tx("Editar boton rapido", "Edit quick button") : tx("Añadir al Quick Hub", "Add to Quick Hub"));
    this->addCorners();
    this->addInfoButton(
        m_editing ? tx("Editar boton rapido", "Edit quick button") : tx("Añadir al Quick Hub", "Add to Quick Hub"),
        tx("Define como se ve y suena un acceso del Quick Hub.\n\n"
           "Elige <cy>icono</c>, <cj>forma</c> y <co>color</c>; opcionalmente una <cg>imagen</c> "
           "propia y un <cg>sonido</c>. La tarjeta de abajo muestra a que boton del juego "
           "apunta el acceso.\n\n"
           "<cg>Guardar</c> lo añade a la rueda si cabe.",
           "Customize how a Quick Hub shortcut looks and sounds.\n\n"
           "Choose <cy>icon</c>, <cj>shape</c>, and <co>color</c>; optionally add a custom <cg>image</c> "
           "and <cg>sound</c>. The card below shows which game button the shortcut targets.\n\n"
           "<cg>Save</c> adds it to the wheel if there is room."));

    namespace ui = paimon::ui;

    constexpr float kPreviewCx = 78.f;
    constexpr float kPreviewCy = 220.f;

    if (auto* panel = ui::makeInset({104.f, 104.f}, 110)) {
        panel->setPosition({kPreviewCx - 52.f, kPreviewCy - 52.f});
        m_mainLayer->addChild(panel, 0);
    }

    m_preview = CCNode::create();
    m_preview->setPosition({kPreviewCx, kPreviewCy});
    m_mainLayer->addChild(m_preview, 2);

    auto* iconButton = ui::makeButton(tx("Icono", "Icon"), [this] { this->onChangeIcon(nullptr); },
        ui::Btn::Cyan, 0.f, 0.5f, "bigFont.fnt");
    iconButton->setPosition({kPreviewCx, kPreviewCy - 68.f});
    m_buttonMenu->addChild(iconButton);

    constexpr float kFieldX = 150.f;
    constexpr float kFieldW = 226.f;

    auto addFieldLabel = [&](char const* text, float y) {
        auto* label = ui::makeTitle(text, 200.f, 0.4f);
        label->setAnchorPoint({0.f, 0.5f});
        label->setPosition({kFieldX, y});
        m_mainLayer->addChild(label, 2);
    };

    addFieldLabel(tx("Nombre", "Name"), 267.f);

    m_nameInput = TextInput::create(kFieldW / 0.8f, tx("Nombre del acceso", "Shortcut name"), "chatFont.fnt");
    m_nameInput->setCommonFilter(CommonFilter::TextEmojis);
    m_nameInput->setMaxCharCount(32);
    m_nameInput->setString(m_candidate.name);
    m_nameInput->setScale(0.8f);
    m_nameInput->setPosition({kFieldX + kFieldW / 2.f, 247.f});
    m_mainLayer->addChild(m_nameInput, 2);

    addFieldLabel(tx("Forma", "Shape"), 219.f);

    // menus center children on their own y: offset just enough to clear the label.
    m_shapeMenu = CCMenu::create();
    m_shapeMenu->setPosition({kFieldX, 196.f});
    m_shapeMenu->setContentSize({kFieldW, 26.f});
    m_mainLayer->addChild(m_shapeMenu, 2);

    addFieldLabel(tx("Color", "Color"), 167.f);

    m_colorMenu = CCMenu::create();
    m_colorMenu->setPosition({kFieldX, 146.f});
    m_colorMenu->setContentSize({kFieldW, 22.f});
    m_mainLayer->addChild(m_colorMenu, 2);

    auto* metaMenu = CCMenu::create();
    metaMenu->setPosition({kFieldX, 118.f});
    metaMenu->setContentSize({kFieldW, 26.f});
    m_mainLayer->addChild(metaMenu, 2);

    auto* imageButton = makeMiniButton(tx("Imagen", "Image"), false, [this] { this->onPickImage(nullptr); });
    imageButton->setPosition({55.f, 0.f});
    metaMenu->addChild(imageButton);

    auto* sfxButton = makeMiniButton(tx("Sonido", "Sound"), false, [this] { this->onEditSfx(nullptr); });
    sfxButton->setPosition({165.f, 0.f});
    metaMenu->addChild(sfxButton);

    auto addStatus = [&](CCLabelBMFont*& slot, float y) {
        slot = CCLabelBMFont::create("", "chatFont.fnt");
        slot->setAnchorPoint({0.f, 0.5f});
        slot->setPosition({kFieldX, y});
        m_mainLayer->addChild(slot, 2);
    };
    addStatus(m_imageStatus, 100.f);
    addStatus(m_sfxStatus, 86.f);

    buildTargetInfo();

    auto* saveButton = paimon::ui::makeButton(tx("Guardar", "Save"), [this] { this->onSave(nullptr); },
        paimon::ui::Btn::Green, 0.f, 0.66f);
    m_buttonMenu->addChildAtPosition(saveButton, Anchor::BottomRight, ccp(-58.f, 22.f));

    rebuildPreview();
    rebuildShapeButtons();
    rebuildColorSwatches();
    refreshMetaLabels();
    return true;
}

void QuickButtonPopup::onExit() {
    stopQuickButtonSfx();
    if (s_instance == this) s_instance = nullptr;
    Popup::onExit();
}

// what got saved from the original button: proof the shortcut points at something concrete.
void QuickButtonPopup::buildTargetInfo() {
    // card leaves the save-button corner free.
    constexpr float kCardX = 22.f;
    constexpr float kCardW = 278.f;
    constexpr float kTextW = kCardW - 16.f;

    if (auto* card = paimon::ui::makeInset({kCardW, 52.f}, 110)) {
        card->setPosition({kCardX, 16.f});
        m_mainLayer->addChild(card, 0);
    }

    std::string target = !m_candidate.targetNodeId.empty() ? m_candidate.targetNodeId
                       : !m_candidate.labelText.empty()    ? m_candidate.labelText
                       : !m_candidate.listenerClass.empty()
                            ? fmt::format(fmt::runtime(tx("{} (sin id)", "{} (no id)")), m_candidate.listenerClass)
                            : std::string(tx("sin identificador", "no identifier"));

    bool navigable = isNavigableScreen(m_candidate.sceneClass);

    auto addLine = [&](std::string const& text, ccColor3B color, float y, float scale) {
        auto* label = CCLabelBMFont::create(text.c_str(), "chatFont.fnt");
        label->setAnchorPoint({0.f, 0.5f});
        label->limitLabelWidth(kTextW, scale, 0.16f);
        label->setPosition({kCardX + 8.f, y});
        label->setColor(color);
        m_mainLayer->addChild(label, 2);
    };

    std::string screen = friendlyScreenName(
        m_candidate.ownerClass.empty() ? m_candidate.sceneClass : m_candidate.ownerClass);

    addLine(fmt::format(fmt::runtime(tx("Pantalla: {}", "Screen: {}")), screen), {190, 200, 220}, navigable ? 56.f : 50.f, 0.42f);
    addLine(fmt::format(fmt::runtime(tx("Boton: {}", "Button: {}")), target), {150, 160, 185}, navigable ? 42.f : 34.f, 0.42f);
    if (navigable) {
        addLine(tx("El radial ira a esa pantalla si no estas en ella.", "The radial will open that screen if you are not on it."), {140, 220, 160}, 27.f, 0.36f);
    }
}

void QuickButtonPopup::setShape(RadialButtonShape shape) {
    m_candidate.shape = shape;
    rebuildPreview();
    rebuildShapeButtons();
}

void QuickButtonPopup::setIcon(std::string frame) {
    m_candidate.icon = std::move(frame);
    rebuildPreview();
}

void QuickButtonPopup::setButtonColor(cocos2d::ccColor3B color) {
    m_candidate.color = color;
    rebuildPreview();
    rebuildColorSwatches();
}

void QuickButtonPopup::onChangeIcon(CCObject*) {
    if (auto* picker = IconPickerPopup::create(m_candidate.icon, [this](std::string frame) {
            this->setIcon(std::move(frame));
        })) {
        picker->show();
    }
}

void QuickButtonPopup::onPickImage(CCObject*) {
    if (auto* editor = QuickButtonImagePopup::create(&m_candidate, [this] {
            this->rebuildPreview();
            this->refreshMetaLabels();
        })) {
        editor->show();
    }
}

void QuickButtonPopup::onEditSfx(CCObject*) {
    if (auto* editor = QuickButtonSfxPopup::create(&m_candidate, [this] {
            this->refreshMetaLabels();
        })) {
        editor->show();
    }
}

void QuickButtonPopup::refreshMetaLabels() {
    if (m_imageStatus) {
        std::string text;
        if (m_candidate.imagePath.empty()) {
            text = tx("Imagen: frame del juego", "Image: game frame");
        } else {
            text = fmt::format(
                fmt::runtime(tx("Imagen: {} ({}%, {} deg)", "Image: {} ({}%, {} deg)")),
                fileNameOf(m_candidate.imagePath),
                static_cast<int>(std::round(m_candidate.imageScale * 100.f)),
                static_cast<int>(std::round(m_candidate.imageRotation)));
        }
        m_imageStatus->setString(text.c_str());
        m_imageStatus->limitLabelWidth(226.f, 0.36f, 0.16f);
    }
    if (m_sfxStatus) {
        std::string text = tx("Sonido: original", "Sound: original");
        auto kind = static_cast<QuickButtonSfxKind>(m_candidate.sfxKind);
        if (kind != QuickButtonSfxKind::None) {
            std::string src = m_candidate.sfxPath;
            if (kind == QuickButtonSfxKind::File) src = fileNameOf(m_candidate.sfxPath);
            if (kind == QuickButtonSfxKind::Online) src = fmt::format("#{}", m_candidate.sfxId);
            text = fmt::format(fmt::runtime(tx("Sonido: {} {}", "Sound: {} {}")), sfxKindName(m_candidate.sfxKind), src);
        }
        m_sfxStatus->setString(text.c_str());
        m_sfxStatus->limitLabelWidth(226.f, 0.36f, 0.16f);
    }
}

void QuickButtonPopup::rebuildShapeButtons() {
    if (!m_shapeMenu) return;
    m_shapeMenu->removeAllChildren();

    struct Option { char const* es; char const* en; RadialButtonShape shape; };
    static const Option options[] = {
        {"Circulo",  "Circle", RadialButtonShape::Circle},
        {"Cuadrado", "Square", RadialButtonShape::Square},
        {"Suelto",   "Icon",   RadialButtonShape::Icon},
    };

    float x = 0.f;
    for (auto const& option : options) {
        bool selected = m_candidate.shape == option.shape;
        auto* spr = ButtonSprite::create(
            tx(option.es, option.en), "bigFont.fnt",
            selected ? "GJ_button_02.png" : "GJ_button_04.png", .8f);
        spr->setScale(0.46f);

        auto shape = option.shape;
        auto* button = CCMenuItemExt::createSpriteExtra(spr, [this, shape](CCMenuItemSpriteExtra*) {
            this->setShape(shape);
        });
        float width = button->getScaledContentSize().width;
        button->setPosition({x + width / 2.f, 0.f});
        m_shapeMenu->addChild(button);
        x += width + 6.f;
    }
}

void QuickButtonPopup::rebuildColorSwatches() {
    if (!m_colorMenu) return;
    m_colorMenu->removeAllChildren();

    constexpr float kSwatch = 20.f;
    constexpr float kGap = 6.f;

    float x = kSwatch / 2.f;
    for (auto const& color : presetColors()) {
        bool selected = color.r == m_candidate.color.r &&
                        color.g == m_candidate.color.g &&
                        color.b == m_candidate.color.b;

        auto* holder = CCNode::create();
        holder->setContentSize({kSwatch, kSwatch});

        if (auto* chip = paimon::SpriteHelper::safeCreateWithFrameName("GJ_colorBtn_001.png")) {
            chip->setColor(color);
            chip->setScale(kSwatch / std::max(chip->getContentSize().width, 1.f));
            chip->setPosition({kSwatch / 2.f, kSwatch / 2.f});
            holder->addChild(chip);
        }
        if (selected) {
            if (auto* ring = paimon::SpriteHelper::createRoundedRectOutline(
                    kSwatch + 3.f, kSwatch + 3.f, 5.f, ccc4f(1.f, 1.f, 1.f, 1.f), 2.f)) {
                ring->setPosition({kSwatch / 2.f, kSwatch / 2.f});
                holder->addChild(ring, 1);
            }
        }

        auto* button = CCMenuItemExt::createSpriteExtra(holder, [this, color](CCMenuItemSpriteExtra*) {
            this->setButtonColor(color);
        });
        button->setPosition({x, 0.f});
        m_colorMenu->addChild(button);
        x += kSwatch + kGap;
    }
}

void QuickButtonPopup::rebuildPreview() {
    if (!m_preview) return;
    m_preview->removeAllChildren();

    auto badge = makeRadialBadge(toRadialDef(m_candidate), m_candidate.shape, 58.f);
    // in preview the ring is the point: always shown.
    if (badge.ring) badge.ring->setVisible(true);
    m_preview->addChild(badge.root);
}

void QuickButtonPopup::onSave(CCObject*) {
    std::string name = m_nameInput ? std::string(m_nameInput->getString()) : std::string();
    if (name.empty()) {
        PaimonNotify::show(tx("Ponle un nombre al acceso.", "Give the shortcut a name."), NotificationIcon::Warning);
        return;
    }

    m_candidate.imageScale = std::clamp(m_candidate.imageScale, 0.2f, 3.f);
    while (m_candidate.imageRotation > 180.f) m_candidate.imageRotation -= 360.f;
    while (m_candidate.imageRotation < -180.f) m_candidate.imageRotation += 360.f;
    if (!m_candidate.imagePath.empty()) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(m_candidate.imagePath, ec) || ec) {
            m_candidate.imagePath.clear();
            PaimonNotify::show(
                tx("La imagen ya no existe: se usa el frame del juego.", "Image no longer exists: using game frame."),
                NotificationIcon::Warning);
        }
    }
    if (m_candidate.sfxKind < 0 || m_candidate.sfxKind > 3) m_candidate.sfxKind = 0;
    m_candidate.sfxVolume = std::clamp(m_candidate.sfxVolume, 0.f, 1.f);
    m_candidate.sfxSpeed = std::clamp(m_candidate.sfxSpeed, 0.4f, 2.5f);
    m_candidate.sfxStartMs = std::max(0, m_candidate.sfxStartMs);
    m_candidate.sfxEndMs = std::max(0, m_candidate.sfxEndMs);
    m_candidate.sfxFadeInMs = std::max(0, m_candidate.sfxFadeInMs);
    m_candidate.sfxFadeOutMs = std::max(0, m_candidate.sfxFadeOutMs);
    if (m_candidate.sfxEndMs != 0 && m_candidate.sfxEndMs <= m_candidate.sfxStartMs) {
        m_candidate.sfxEndMs = 0;
        PaimonNotify::show(
            tx("El fin era menor que el inicio: suena entero.", "End was before start: playing full audio."),
            NotificationIcon::Warning);
    }

    // id derives from the name at creation only; edits keep it so saved order and wheel slots survive.
    if (m_candidate.id.empty()) {
        m_candidate.id = QuickHubManager::get().makeUniqueCustomId(name);
    }

    auto activeOptions = QuickHubManager::get().getActiveOptions();
    bool const isActive = std::ranges::find(activeOptions, m_candidate.id) != activeOptions.end();
    if (!isActive && static_cast<int>(activeOptions.size()) >= MAX_RADIAL_OPTIONS) {
        std::string message = fmt::format(
            fmt::runtime(tx("El Quick Hub admite hasta {} botones.", "Quick Hub supports up to {} buttons.")),
            MAX_RADIAL_OPTIONS);
        PaimonNotify::show(message.c_str(), NotificationIcon::Warning);
        return;
    }

    m_candidate.name = std::move(name);
    if (!QuickHubManager::get().saveCustomButton(m_candidate)) {
        PaimonNotify::show(tx("No se pudo guardar el boton.", "Could not save button."), NotificationIcon::Error);
        return;
    }

    if (!isActive) {
        activeOptions.push_back(m_candidate.id);
        QuickHubManager::get().setActiveOptions(activeOptions);
    }

    if (m_onSaved) m_onSaved(m_candidate.id);

    PaimonNotify::show(
        m_editing ? tx("Boton actualizado!", "Button updated!")
                  : tx("Boton añadido al Quick Hub!", "Button added to Quick Hub!"),
        NotificationIcon::Success);
    this->keyBackClicked();
}

} // namespace paimon::quickhub
