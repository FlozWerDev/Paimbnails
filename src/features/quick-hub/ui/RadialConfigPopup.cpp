#include "RadialConfigPopup.hpp"
#include "RadialVisuals.hpp"
#include "QuickButtonPopup.hpp"
#include "../services/QuickHubManager.hpp"
#include "../data/QuickHubCategories.hpp"
#if defined(GEODE_IS_MOBILE)
#include "../../keybinds/ui/ManagerCutPopup.hpp"
#endif
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::quickhub {
namespace {

using paimon::loc::tx;

constexpr float kPopupW = 440.f;
constexpr float kPopupH = 336.f;

constexpr float kPreviewSize = 148.f;
constexpr float kPreviewCx   = 104.f;
constexpr float kPreviewCy   = 210.f;

constexpr float kListX = 200.f;
constexpr float kListW = 222.f;
constexpr float kListY = 40.f;
constexpr float kListH = 150.f;

constexpr float kRowH = 30.f;
constexpr float kRowGap = 4.f;

RadialOptionDef const* findOptionById(
    std::vector<RadialOptionDef> const& allOpts,
    std::string const& id
) {
    auto found = std::ranges::find(allOpts, id, &RadialOptionDef::id);
    return found == allOpts.end() ? nullptr : &*found;
}

CCMenuItemSpriteExtra* makeIconButton(
    char const* frame, float scale, std::function<void()> onPress, float rotation = 0.f
) {
    auto* spr = paimon::SpriteHelper::safeCreateWithFrameName(frame);
    if (!spr) return nullptr;
    spr->setScale(scale);
    spr->setRotation(rotation);
    return CCMenuItemExt::createSpriteExtra(spr, [cb = std::move(onPress)](CCMenuItemSpriteExtra*) {
        cb();
    });
}

} // namespace

RadialConfigPopup* RadialConfigPopup::create() {
    auto ret = new RadialConfigPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool RadialConfigPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    this->setTitle(tx("Configurar Quick Hub", "Configure Quick Hub"));
    this->addCorners();
    this->addInfoButton(tx("Configurar Quick Hub", "Configure Quick Hub"),
        tx(
            "Arma tu rueda radial de accesos rapidos.\n\n"
            "<cy>Activos</c> es lo que sale en la rueda; <cj>Añadir</c> lista lo disponible. "
            "Usa las flechas para ordenar, el <co>+</c> para añadir y la papelera para quitar. "
#if defined(GEODE_IS_MOBILE)
            "Manten pulsado en cualquier boton del juego para crear un acceso.\n\n"
            "Elige el <cy>gesto en Gestos (Manager Cut)</c> y la <cy>duracion</c> de la pulsacion. "
#else
            "Haz <cg>click derecho</c> en cualquier boton del juego para crear un acceso.\n\n"
            "Elige el <cy>boton para mantener</c> y la <cy>duracion</c> de la pulsacion. "
#endif
            "Un toque corto cancela la apertura. Estos ajustes se aplican al cambiarlos.\n\n"
            "<cg>Guardar</c> aplica los cambios; <cr>Reset</c> vuelve a los valores por defecto.",
            "Build your quick-access radial wheel.\n\n"
            "<cy>Active</c> shows what appears on the wheel; <cj>Add</c> lists available items. "
            "Use the arrows to reorder, <co>+</c> to add, and the trash icon to remove. "
#if defined(GEODE_IS_MOBILE)
            "Press and hold any game button to create a shortcut.\n\n"
            "Choose the <cy>gesture in Gestures (Manager Cut)</c> and the hold <cy>duration</c>. "
#else
            "<cg>Right-click</c> any game button to create a shortcut.\n\n"
            "Choose the <cy>hold button</c> and the hold <cy>duration</c>. "
#endif
            "A short tap cancels opening. These settings apply immediately.\n\n"
            "<cg>Save</c> applies changes; <cr>Reset</c> restores defaults."
        ));

    namespace ui = paimon::ui;
    auto size = m_mainLayer->getContentSize();
    m_activeIds = QuickHubManager::get().getActiveOptions();

#if defined(GEODE_IS_MOBILE)
    auto* subtitle = ui::makeText(
        tx("Manten pulsado un boton del juego para añadirlo o abre Gestos.",
           "Hold any game button to add it or open Gestures."),
        size.width - 60.f, 0.5f, ui::palette::muted, kCCTextAlignmentCenter);
#else
    auto* subtitle = ui::makeText(
        tx("Click derecho en cualquier boton del juego para añadirlo aqui.",
           "Right-click any game button to add it here."),
        size.width - 60.f, 0.5f, ui::palette::muted, kCCTextAlignmentCenter);
#endif
    subtitle->setPosition({size.width / 2.f, size.height - 38.f});
    m_mainLayer->addChild(subtitle, 2);

    if (auto* panel = ui::makeInset({kPreviewSize + 8.f, kPreviewSize + 8.f}, 110)) {
        panel->setPosition({kPreviewCx - kPreviewSize / 2.f - 4.f,
                            kPreviewCy - kPreviewSize / 2.f - 4.f});
        m_mainLayer->addChild(panel, 0);
    }

    m_previewNode = CCNode::create();
    m_previewNode->setPosition({kPreviewCx, kPreviewCy});
    m_mainLayer->addChild(m_previewNode, 1);

    m_countLabel = ui::makeLabel("", kPreviewSize + 8.f, 0.4f, ui::palette::muted);
    m_countLabel->setPosition({kPreviewCx, kPreviewCy - kPreviewSize / 2.f - 12.f});
    m_mainLayer->addChild(m_countLabel, 2);

    auto* holdRow = paimon::configkit::makeToggleRow(kPreviewSize + 8.f,
        tx("Abrir al mantener", "Hold to open"),
        tx("Usa el boton elegido.", "Uses the chosen button."),
        QuickHubManager::isHoldCtrlEnabled(),
        [](bool v) { QuickHubManager::setHoldCtrlEnabled(v); });
    holdRow->setPosition({kPreviewCx - (kPreviewSize + 8.f) / 2.f, 72.f});
    m_mainLayer->addChild(holdRow, 2);

    auto* timeRow = paimon::configkit::makeSliderRow(kPreviewSize + 8.f,
        tx("Duracion", "Duration"),
        "",
        static_cast<double>(QuickHubManager::holdSeconds()),
        static_cast<double>(QuickHubManager::kHoldSecondsMin),
        static_cast<double>(QuickHubManager::kHoldSecondsMax),
        [](double v) { return fmt::format("{:.1f} s", v); },
        [](double v) { QuickHubManager::setHoldSeconds(static_cast<float>(v)); });
    timeRow->setPosition({kPreviewCx - (kPreviewSize + 8.f) / 2.f, 20.f});
    m_mainLayer->addChild(timeRow, 2);

#if defined(GEODE_IS_MOBILE)
    auto* buttonRow = paimon::configkit::makeButtonRow(kListW,
        tx("Gesto para abrir", "Gesture to open"),
        tx("Configura el gesto en Manager Cut.", "Configure the gesture in Manager Cut."),
        tx("Gestos", "Gestures"),
        [] {
            if (auto* p = paimon::keybinds::ManagerCutPopup::create(
                    paimon::keybinds::ManagerCutPopup::Mode::Gestures)) {
                p->show();
            }
        },
        ui::Btn::Cyan);
#else
    std::vector<std::string> buttonNames;
    int selectedButton = 0;
    auto const selected = QuickHubManager::holdButton();
    auto const& buttons = QuickHubManager::holdButtonOptions();
    for (size_t i = 0; i < buttons.size(); ++i) {
        auto const& button = buttons[i];
        buttonNames.push_back(button.toDisplayString());
        if (button.kind == selected.kind &&
            ((button.kind == paimon::keybinds::ExtendedKind::Keyboard && button.key == selected.key) ||
             (button.kind == paimon::keybinds::ExtendedKind::Mouse && button.button == selected.button))) {
            selectedButton = static_cast<int>(i);
        }
    }
    auto* buttonRow = paimon::configkit::makeSelectRow(kListW,
        tx("Boton para mantener", "Hold button"), "", std::move(buttonNames), selectedButton,
        [](int index) { QuickHubManager::setHoldButton(QuickHubManager::holdButtonOptions().at(index)); });
#endif
    buttonRow->setPosition({kListX, 226.f});
    m_mainLayer->addChild(buttonRow, 2);

    auto* tabs = paimon::configkit::makeTabBar(kListW, {tx("Activos", "Active"), tx("Añadir", "Add")}, m_tab,
        [this](int index) { this->setTab(index); });
    tabs->setPosition({kListX, kListY + kListH + 6.f});
    m_mainLayer->addChild(tabs, 2);

    if (auto* listBg = ui::makeInset({kListW + 8.f, kListH + 8.f}, 110)) {
        listBg->setPosition({kListX - 4.f, kListY - 4.f});
        m_mainLayer->addChild(listBg, 0);
    }

    m_scrollLayer = ScrollLayer::create({kListW, kListH});
    if (m_scrollLayer) m_scrollLayer->setAnchorPoint({0.f, 0.f});
    m_scrollLayer->setPosition({kListX, kListY});
    m_mainLayer->addChild(m_scrollLayer, 1);

    auto* resetBtn = ui::makeButton("Reset", [this] { this->onReset(nullptr); },
        ui::Btn::Red, 0.f, 0.6f);
    m_buttonMenu->addChildAtPosition(resetBtn, Anchor::BottomRight, ccp(-138.f, 18.f));

    auto* saveBtn = ui::makeButton(tx("Guardar", "Save"), [this] { this->onSave(nullptr); },
        ui::Btn::Green, 0.f, 0.6f);
    m_buttonMenu->addChildAtPosition(saveBtn, Anchor::BottomRight, ccp(-58.f, 18.f));

    rebuildList();
    rebuildPreview();

    return true;
}

void RadialConfigPopup::setTab(int tab) {
    if (m_tab == tab) return;
    m_tab = tab;
    rebuildList();
}

void RadialConfigPopup::rebuildPreview() {
    m_previewNode->removeAllChildren();

    int count = static_cast<int>(m_activeIds.size());
    if (m_countLabel) {
        m_countLabel->setString(
            fmt::format(fmt::runtime(tx("{} de {} botones", "{} of {} buttons")), count, MAX_RADIAL_OPTIONS).c_str());
    }

    // same geometry as the real wheel, scaled down.
    constexpr float kBadge = 24.f;
    float radius = count > 1 ? std::clamp((kBadge + 8.f) * count / (2.f * static_cast<float>(M_PI)),
                                          46.f, 62.f)
                             : 46.f;

    float hubRadius = std::max(18.f, radius - kBadge * 0.85f);
    if (auto* hub = makeCircle(hubRadius, kRadialHubFill)) {
        m_previewNode->addChild(hub, 1);
    }

    if (count == 0) {
        auto* empty = CCLabelBMFont::create(tx("Vacio", "Empty"), "chatFont.fnt");
        empty->setScale(0.4f);
        empty->setColor({150, 155, 170});
        m_previewNode->addChild(empty, 3);
        return;
    }

    auto* logo = CCLabelBMFont::create("Quick\nHub", "chatFont.fnt");
    logo->setScale(0.36f);
    logo->setAlignment(kCCTextAlignmentCenter);
    logo->setColor({200, 208, 230});
    m_previewNode->addChild(logo, 3);

    auto allOpts = QuickHubManager::get().getAllRadialOptions();
    auto customButtons = QuickHubManager::get().getCustomButtons();

    for (int i = 0; i < count; i++) {
        auto const* opt = findOptionById(allOpts, m_activeIds[i]);
        if (!opt) continue;

        auto shape = RadialButtonShape::Circle;
        if (opt->custom) {
            auto saved = std::ranges::find(customButtons, opt->id, &CustomQuickButton::id);
            if (saved != customButtons.end()) shape = saved->shape;
        }

        float angleRad = radialAngleFor(i, count) * (static_cast<float>(M_PI) / 180.f);
        auto badge = makeRadialBadge(*opt, shape, kBadge);
        badge.root->setPosition({cosf(angleRad) * radius, sinf(angleRad) * radius});
        m_previewNode->addChild(badge.root, 4);

        auto* numLabel = CCLabelBMFont::create(fmt::format("{}", i + 1).c_str(), "chatFont.fnt");
        numLabel->setScale(0.32f);
        numLabel->setColor(opt->color);
        numLabel->setPosition({cosf(angleRad) * (radius + kBadge * 0.85f),
                               sinf(angleRad) * (radius + kBadge * 0.85f)});
        m_previewNode->addChild(numLabel, 5);
    }
}

void RadialConfigPopup::rebuildList() {
    auto* content = m_scrollLayer->m_contentLayer;
    static int s_lastTab = -1;
    bool tabChanged = (s_lastTab != m_tab) || (content->getChildrenCount() == 0);
    s_lastTab = m_tab;
    float prevMinY = std::min(0.f, m_scrollLayer->getContentSize().height - content->getContentSize().height);
    float savedFromTop = std::max(0.f, content->getPositionY() - prevMinY);
    content->removeAllChildren();

    auto allOpts = QuickHubManager::get().getAllRadialOptions();

    std::vector<RadialOptionDef const*> rows;
    if (m_tab == 0) {
        for (auto const& id : m_activeIds) {
            if (auto const* opt = findOptionById(allOpts, id)) rows.push_back(opt);
        }
    } else {
        for (auto const& opt : allOpts) {
            if (std::ranges::find(m_activeIds, opt.id) == m_activeIds.end()) rows.push_back(&opt);
        }
    }

    float totalH = static_cast<float>(rows.size()) * (kRowH + kRowGap) + 8.f;
    float contentH = std::max(totalH, kListH);
    content->setContentSize({kListW, contentH});

    if (rows.empty()) {
        auto* empty = CCLabelBMFont::create(
            m_tab == 0 ? tx("Añade botones desde la otra pestaña", "Add buttons from the other tab")
                       : tx("Todo esta ya en la rueda", "Everything is already on the wheel"),
            "chatFont.fnt");
        empty->setColor({150, 155, 170});
        empty->limitLabelWidth(kListW - 24.f, 0.42f, 0.2f);
        empty->setPosition({kListW / 2.f, contentH - 24.f});
        content->addChild(empty, 1);
        m_scrollLayer->moveToTop();
        return;
    }

    float yPos = contentH - 4.f;

    for (int i = 0; i < static_cast<int>(rows.size()); i++) {
        auto const* opt = rows[static_cast<size_t>(i)];
        yPos -= kRowH;

        auto* row = CCNode::create();
        row->setContentSize({kListW, kRowH});
        row->setPosition({0.f, yPos});
        content->addChild(row);

        ccColor3B const rowColor = (i % 2 == 0) ? ccColor3B{194, 114, 62} : ccColor3B{161, 88, 44};
        auto* rowBg = CCLayerColor::create(ccc4(rowColor.r, rowColor.g, rowColor.b, 255),
            kListW - 4.f, kRowH - 2.f);
        rowBg->setPosition({2.f, 1.f});
        row->addChild(rowBg, 0);

        float textX = 10.f;

        if (m_tab == 0) {
            auto* posLabel = CCLabelBMFont::create(
                fmt::format("{}", i + 1).c_str(), "goldFont.fnt");
            posLabel->setScale(0.36f);
            posLabel->setAnchorPoint({0.5f, 0.5f});
            posLabel->setPosition({14.f, kRowH / 2.f});
            row->addChild(posLabel, 1);
            textX = 26.f;
        }

        if (auto* icon = makeFittedIcon(opt->icon, 19.f)) {
            icon->setPosition({textX + 10.f, kRowH / 2.f});
            row->addChild(icon, 1);
        }

        auto* nameLabel = CCLabelBMFont::create(opt->name.c_str(), "bigFont.fnt");
        nameLabel->setAnchorPoint({0.f, 0.5f});
        nameLabel->setPosition({textX + 24.f, kRowH / 2.f});
        row->addChild(nameLabel, 1);

        auto* rowMenu = CCMenu::create();
        rowMenu->setPosition({0.f, 0.f});
        rowMenu->setContentSize({kListW, kRowH});
        row->addChild(rowMenu, 2);

        // free width for the name: depends on the row's button count.
        float controlsW = 0.f;
        std::string id = opt->id;

        if (m_tab == 0) {
            int idx = i;
            if (i > 0) {
                if (auto* up = makeIconButton("GJ_arrow_03_001.png", 0.3f,
                                              [this, idx] { this->onMoveUp(idx); }, 90.f)) {
                    up->setPosition({kListW - 46.f, kRowH / 2.f});
                    rowMenu->addChild(up);
                }
            }
            if (i < static_cast<int>(rows.size()) - 1) {
                if (auto* down = makeIconButton("GJ_arrow_03_001.png", 0.3f,
                                                [this, idx] { this->onMoveDown(idx); }, -90.f)) {
                    down->setPosition({kListW - 30.f, kRowH / 2.f});
                    rowMenu->addChild(down);
                }
            }
            if (auto* remove = makeIconButton("GJ_deleteIcon_001.png", 0.36f,
                                              [this, idx] { this->onRemoveOption(idx); })) {
                remove->setPosition({kListW - 13.f, kRowH / 2.f});
                rowMenu->addChild(remove);
            }
            controlsW = 60.f;
        } else {
            float x = kListW - 13.f;
            if (static_cast<int>(m_activeIds.size()) < MAX_RADIAL_OPTIONS) {
                if (auto* add = makeIconButton("GJ_plusBtn_001.png", 0.36f,
                                               [this, id] { this->onAddOption(id); })) {
                    add->setPosition({x, kRowH / 2.f});
                    rowMenu->addChild(add);
                }
            } else {
                auto* full = CCLabelBMFont::create("MAX", "chatFont.fnt");
                full->setScale(0.34f);
                full->setColor({255, 110, 110});
                full->setPosition({x, kRowH / 2.f});
                row->addChild(full, 2);
            }
            x -= 20.f;
            controlsW = 26.f;

            if (opt->custom) {
                if (auto* edit = makeIconButton("GJ_optionsBtn_001.png", 0.3f,
                                                [this, id] { this->onEditCustom(id); })) {
                    edit->setPosition({x, kRowH / 2.f});
                    rowMenu->addChild(edit);
                    x -= 20.f;
                    controlsW += 20.f;
                }
                if (auto* del = makeIconButton("GJ_trashBtn_001.png", 0.28f,
                                               [this, id] { this->onDeleteCustom(id); })) {
                    del->setPosition({x, kRowH / 2.f});
                    rowMenu->addChild(del);
                    controlsW += 20.f;
                }
            }
        }

        nameLabel->limitLabelWidth(kListW - (textX + 24.f) - controlsW - 6.f, 0.34f, 0.14f);

        yPos -= kRowGap;
    }

    if (tabChanged) {
        m_scrollLayer->moveToTop();
    } else {
        float newMinY = std::min(0.f, kListH - contentH);
        content->setPositionY(std::clamp(newMinY + savedFromTop, newMinY, 0.f));
    }
}

void RadialConfigPopup::onMoveUp(int idx) {
    if (idx <= 0 || idx >= static_cast<int>(m_activeIds.size())) return;

    std::swap(m_activeIds[idx], m_activeIds[idx - 1]);
    rebuildList();
    rebuildPreview();
}

void RadialConfigPopup::onMoveDown(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_activeIds.size()) - 1) return;

    std::swap(m_activeIds[idx], m_activeIds[idx + 1]);
    rebuildList();
    rebuildPreview();
}

void RadialConfigPopup::onRemoveOption(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_activeIds.size())) return;

    if (m_activeIds.size() <= 1) {
        PaimonNotify::show(tx("Necesitas al menos 1 opcion.", "You need at least 1 option."), NotificationIcon::Warning);
        return;
    }

    m_activeIds.erase(m_activeIds.begin() + idx);
    rebuildList();
    rebuildPreview();
}

void RadialConfigPopup::onAddOption(std::string const& id) {
    if (std::ranges::find(m_activeIds, id) != m_activeIds.end()) return;
    if (static_cast<int>(m_activeIds.size()) >= MAX_RADIAL_OPTIONS) {
        std::string message = fmt::format(fmt::runtime(tx("Maximo {} opciones.", "Maximum {} options.")), MAX_RADIAL_OPTIONS);
        PaimonNotify::show(message.c_str(), NotificationIcon::Warning);
        return;
    }

    m_activeIds.push_back(id);
    rebuildList();
    rebuildPreview();
}

void RadialConfigPopup::onEditCustom(std::string const& id) {
    auto saved = QuickHubManager::get().getCustomButton(id);
    if (!saved) return;

    auto* popup = QuickButtonPopup::create(*saved);
    if (!popup) return;
    popup->setOnSaved([this](std::string const&) {
        rebuildList();
        rebuildPreview();
    });
    popup->show();
}

void RadialConfigPopup::onDeleteCustom(std::string const& id) {
    auto saved = QuickHubManager::get().getCustomButton(id);
    if (!saved) return;

    geode::createQuickPopup(
        tx("Borrar boton", "Delete button"),
        fmt::format(fmt::runtime(tx("Quitar <cy>{}</c> del Quick Hub para siempre?", "Remove <cy>{}</c> from Quick Hub permanently?")), saved->name),
        tx("Cancelar", "Cancel"), tx("Borrar", "Delete"),
        [this, id](auto*, bool confirmed) {
            if (!confirmed) return;
            QuickHubManager::get().deleteCustomButton(id);
            std::erase(m_activeIds, id);
            rebuildList();
            rebuildPreview();
        });
}

void RadialConfigPopup::onSave(CCObject*) {
    QuickHubManager::get().setActiveOptions(m_activeIds);
    PaimonNotify::show(tx("Quick Hub guardado!", "Quick Hub saved!"), NotificationIcon::Success);
    this->keyBackClicked();
}

void RadialConfigPopup::onReset(CCObject*) {
    m_activeIds = getDefaultRadialOrder();
    rebuildList();
    rebuildPreview();
    PaimonNotify::show(tx("Restaurado a valores por defecto.", "Restored to defaults."), NotificationIcon::Success);
}

} // namespace paimon::quickhub
