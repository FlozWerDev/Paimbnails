#include "PhysicsBodyPopup.hpp"

#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/ui/ListView.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <utility>

using namespace geode::prelude;

namespace paimon::editorphysics {

namespace {

namespace ui = paimon::ui;

constexpr float kPopupW   = 460.f;
constexpr float kPopupH   = 300.f;
constexpr float kListW    = 384.f;
constexpr float kListH    = 141.f;
constexpr float kListY    = 41.f;
constexpr float kLeftX    = (kPopupW - kListW) * 0.5f; // 38.f
constexpr float kSummaryH = 38.f;
constexpr float kSummaryY = 223.f;
constexpr float kToolbarY = 203.f;
constexpr float kFooterY  = 22.f;

constexpr float kPropRowH   = 28.f;
constexpr float kNativeRowH = 28.2f; // 5 * 28.2 = 141.f

constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor4B kRowDark  {161, 88, 44, 255};
constexpr ccColor4B kRowLight {194, 114, 62, 255};
constexpr ccColor4B kRowLine  {0, 0, 0, 55};
constexpr ccColor3B kCPColor  {95, 230, 255};
constexpr ccColor3B kHostColor{255, 175, 75};
constexpr ccColor3B kValColor {255, 225, 130};

enum Field {
    FieldMotion = 0,
    FieldMass,
    FieldGravity,
    FieldFriction,
    FieldBounce,
    FieldVelocityX,
    FieldVelocityY,
    FieldSpin,
    FieldObjectFriction,
    FieldObjectBounce,
    FieldCount,
};

using paimon::loc::tx;

struct FieldLabelPair {
    char const* es;
    char const* en;
};

constexpr std::array<FieldLabelPair, FieldCount> kFieldNames{{
    {"Modo", "Mode"},
    {"Masa", "Mass"},
    {"Escala de gravedad", "Gravity scale"},
    {"Friccion", "Friction"},
    {"Rebote", "Bounce"},
    {"Velocidad X", "Velocity X"},
    {"Velocidad Y", "Velocity Y"},
    {"Giro inicial", "Initial spin"},
    {"Friccion del objeto", "Object friction"},
    {"Rebote del objeto", "Object bounce"},
}};

class ViewportClippedMenu : public CCMenu {
public:
    static ViewportClippedMenu* create(CCNode* viewport) {
        auto* ret = new ViewportClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewport;
            ret->setPosition({0.f, 0.f});
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (!touch) return false;
        if (auto vp = m_viewport.lock()) {
            for (CCNode* node = vp.data(); node != nullptr; node = node->getParent()) {
                if (!node->isVisible()) return false;
            }
            auto const pt = touch->getLocation();
            auto const sz = vp->getContentSize();
            auto const bl = vp->convertToWorldSpace({0.f, 0.f});
            auto const tr = vp->convertToWorldSpace({sz.width, sz.height});
            float const minX = std::min(bl.x, tr.x);
            float const maxX = std::max(bl.x, tr.x);
            float const minY = std::min(bl.y, tr.y);
            float const maxY = std::max(bl.y, tr.y);
            if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
                return false;
            }
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    WeakRef<CCNode> m_viewport;
};

void updateButtonInPlace(CCMenuItemSpriteExtra* item, char const* text, ui::Btn skin, bool enabled = true) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    item->setEnabled(enabled);
    if (auto* btn = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (text) btn->setString(text);
        ui::setButtonSkin(item, enabled ? skin : ui::Btn::Gray);
        if (btn->m_label) {
            float const inner = std::max(8.f, btn->getContentSize().width - 14.f);
            btn->m_label->limitLabelWidth(inner, btn->m_scale, 0.1f);
            btn->m_label->setColor(enabled ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170});
        }
    }
    item->updateSprite();
    item->setScale(baseScale);
    item->m_baseScale = baseScale;
}

CCNode* makeStripeRow(int index, float width, float height) {
    auto* row = CCNode::create();
    row->setContentSize({width, height});
    auto* bg = CCLayerColor::create(index % 2 == 0 ? kRowDark : kRowLight, width, height);
    bg->setPosition({0.f, 0.f});
    row->addChild(bg, 0);

    auto* line = CCLayerColor::create(kRowLine, width, 1.f);
    line->setPosition({0.f, 0.f});
    row->addChild(line, 1);
    return row;
}

// below zero the value goes back to whatever the lab sliders say, which is the
// state a body starts in.
float stepMaterial(float value, int direction, float step) {
    float const next = (value < 0.f ? (direction > 0 ? 0.f : -1.f) : value + direction * step);
    return next < 0.f ? -1.f : std::min(next, 1.f);
}

std::string materialText(float value) {
    return value < 0.f ? "lab" : fmt::format("{:.2f}", value);
}

} // namespace

std::string bodyName(std::size_t index) {
    if (index == 0) return "A";
    if (index == 1) return "B";
    return fmt::format("Extra {}", index - 1);
}

PhysicsBodyPopup* PhysicsBodyPopup::create(
    std::size_t body,
    int object,
    std::function<void()> onChange
) {
    auto* popup = new PhysicsBodyPopup();
    popup->m_body = body;
    popup->m_object = object;
    popup->m_onChange = std::move(onChange);
    if (popup->init()) {
        popup->autorelease();
        return popup;
    }
    CC_SAFE_DELETE(popup);
    return nullptr;
}

bool PhysicsBodyPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    auto& workspace = PhysicsWorkspace::get();
    if (!workspace.material(m_body)) return false;

    paimon::markDynamicPopup(this);
    setID("physics-body-popup"_spr);
    setTitle(fmt::format("{} {}", tx("Cuerpo", "Body"), bodyName(m_body)), "goldFont.fnt", 0.7f, 20.f);
    addInfoButton(tx("Ajustes del cuerpo", "Body Settings"),
        tx(
            "En <cy>Propiedades</c> ajustas los parametros fisicos del cuerpo (masa, "
            "gravedad, friccion, rebote y velocidad inicial); un valor en <cy>lab</c> "
            "usa lo que diga el simulador.\n\n"
            "En <cy>Salida nativa GD</c> configuras el compilador (triggers o keyframes), "
            "el preset, la fuerza, el sensor y a que jugador afecta.\n\n"
            "<cr>Volver al lab</c> descarta los cambios locales de este cuerpo.",
            "In <cy>Properties</c> you adjust the body's physics parameters (mass, "
            "gravity, friction, bounce, and initial velocity); a <cy>lab</c> value "
            "uses the simulator setting.\n\n"
            "In <cy>Native GD Output</c> you configure the compiler (triggers or keyframes), "
            "preset, strength, sensor, and which player is affected.\n\n"
            "<cr>Reset to lab</c> discards local overrides for this body."
        ));

    auto const& captured = workspace.bodies()[m_body];
    WeakRef<PhysicsBodyPopup> self = this;

    // Zone 1: Top Summary Inset (384 x 38 at {38, 223})
    auto* summary = ui::makeInset({kListW, kSummaryH}, 80);
    summary->setPosition({kLeftX, kSummaryY});
    m_mainLayer->addChild(summary, 1);

    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn_001.png")) {
        float const h = std::max(1.f, icon->getContentHeight());
        icon->setScale(20.f / h);
        icon->setPosition({20.f, kSummaryH * 0.5f});
        summary->addChild(icon, 2);
    }

    m_summaryMotionLabel = CCLabelBMFont::create(tx("DINAMICO", "DYNAMIC"), "bigFont.fnt");
    m_summaryMotionLabel->setScale(0.38f);
    m_summaryMotionLabel->setAnchorPoint({1.f, 0.5f});
    m_summaryMotionLabel->setPosition({kListW - 10.f, 25.f});
    summary->addChild(m_summaryMotionLabel, 2);

    m_summaryBackendLabel = CCLabelBMFont::create("KEYFRAMES", "goldFont.fnt");
    m_summaryBackendLabel->setScale(0.34f);
    m_summaryBackendLabel->setAnchorPoint({1.f, 0.5f});
    m_summaryBackendLabel->setPosition({kListW - 10.f, 11.f});
    summary->addChild(m_summaryBackendLabel, 2);

    float const rightEdgeX = std::min(
        m_summaryMotionLabel->getPositionX() - m_summaryMotionLabel->getScaledContentSize().width,
        m_summaryBackendLabel->getPositionX() - m_summaryBackendLabel->getScaledContentSize().width
    );
    float const leftTextX = 38.f;
    float const leftMaxW = std::max(40.f, rightEdgeX - leftTextX - 10.f);

    std::string countTitle = captured.objects.size() == 1
        ? tx("1 objeto en el cuerpo", "1 object in body")
        : fmt::format(fmt::runtime(tx("{} objetos en el cuerpo", "{} objects in body")), captured.objects.size());
    auto* countLbl = CCLabelBMFont::create(countTitle.c_str(), "bigFont.fnt");
    countLbl->setScale(0.44f);
    countLbl->setAnchorPoint({0.f, 0.5f});
    countLbl->setPosition({leftTextX, 25.f});
    ui::shrinkLabelToFit(countLbl, leftMaxW);
    summary->addChild(countLbl, 2);

    std::string subText;
    if (m_object >= 0 && static_cast<std::size_t>(m_object) < captured.objects.size()) {
        auto locked = captured.objects[static_cast<std::size_t>(m_object)].lock();
        subText = fmt::format("{} #{}{}", tx("Objeto", "Object"), m_object + 1, locked ? fmt::format(" (ID {})", locked->m_objectID) : "");
    } else {
        subText = tx("Toca un objeto en la vista para afinarlo", "Tap an object in the preview to fine-tune it");
    }
    auto* subLbl = CCLabelBMFont::create(subText.c_str(), "goldFont.fnt");
    subLbl->setScale(0.36f);
    subLbl->setAnchorPoint({0.f, 0.5f});
    subLbl->setPosition({leftTextX, 11.f});
    ui::shrinkLabelToFit(subLbl, leftMaxW);
    summary->addChild(subLbl, 2);

    // Zone 2: Flush Tab Toolbar (y = 203, exact [38, 422] = 384pt)
    auto* chromeMenu = CCMenu::create();
    chromeMenu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(chromeMenu, 6);

    constexpr float kTabW = 189.f;
    m_tabPropsBtn = ui::makeButton(
        tx("Propiedades", "Properties"), [self] { if (auto p = self.lock()) p->selectTab(0); },
        ui::Btn::Cyan, kTabW, 0.66f, "goldFont.fnt"
    );
    m_tabPropsBtn->setPosition({kLeftX + kTabW * 0.5f, kToolbarY});
    chromeMenu->addChild(m_tabPropsBtn);

    m_tabNativeBtn = ui::makeButton(
        tx("Salida nativa GD", "Native GD Output"), [self] { if (auto p = self.lock()) p->selectTab(1); },
        ui::Btn::Gray, kTabW, 0.66f, "goldFont.fnt"
    );
    m_tabNativeBtn->setPosition({kLeftX + kTabW + 6.f + kTabW * 0.5f, kToolbarY});
    chromeMenu->addChild(m_tabNativeBtn);

    // Zone 3: Main Content Well ({38, 41}, 384 x 141)
    auto* wellBg = CCLayerColor::create(kListColor, kListW, kListH);
    wellBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(wellBg, 2);

    if (auto* borders = geode::ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
        m_mainLayer->addChild(borders, 5);
    }

    // Tab 0: Scrollable Properties List (10 rows x 28pt = 280pt)
    m_propsScroll = geode::ScrollLayer::create({kListW, kListH});
    m_propsScroll->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(m_propsScroll, 3);

    float const propsTotalH = std::max(kListH, static_cast<float>(FieldCount) * kPropRowH);
    m_propsScroll->m_contentLayer->setContentSize({kListW, propsTotalH});

    bool const hasObject = m_object >= 0 && static_cast<std::size_t>(m_object) < captured.objects.size();
    for (int field = 0; field < FieldCount; ++field) {
        float const rowY = propsTotalH - (field + 1) * kPropRowH;
        auto* row = makeStripeRow(field, kListW, kPropRowH);
        row->setPosition({0.f, rowY});
        m_propsScroll->m_contentLayer->addChild(row, 2);

        bool const isObjField = (field == FieldObjectFriction || field == FieldObjectBounce);
        bool const fieldEnabled = !isObjField || hasObject;

        auto* nameLbl = CCLabelBMFont::create(tx(kFieldNames[field].es, kFieldNames[field].en), "bigFont.fnt");
        nameLbl->setAnchorPoint({0.f, 0.5f});
        nameLbl->setScale(0.35f);
        nameLbl->setColor(fieldEnabled ? ccColor3B{255, 255, 255} : ccColor3B{200, 185, 175});
        if (!fieldEnabled) nameLbl->setOpacity(150);
        ui::shrinkLabelToFit(nameLbl, 172.f);
        nameLbl->setPosition({12.f, kPropRowH * 0.5f});
        row->addChild(nameLbl, 2);

        auto* valLbl = CCLabelBMFont::create("-", "bigFont.fnt");
        valLbl->setScale(0.34f);
        valLbl->setColor(fieldEnabled ? kValColor : ccColor3B{190, 175, 165});
        valLbl->setPosition({246.f, kPropRowH * 0.5f});
        row->addChild(valLbl, 2);
        m_valueLabels[static_cast<std::size_t>(field)] = valLbl;

        if (auto* rowMenu = ViewportClippedMenu::create(m_propsScroll)) {
            row->addChild(rowMenu, 4);
            for (int direction : {-1, 1}) {
                auto* btn = ui::makeButton(
                    direction < 0 ? "-" : "+",
                    [self, field, direction] {
                        if (auto p = self.lock()) p->adjust(field, direction);
                    },
                    fieldEnabled ? ui::Btn::Gray : ui::Btn::Gray,
                    24.f, 0.54f, "bigFont.fnt"
                );
                btn->setPosition({direction < 0 ? 328.f : 360.f, kPropRowH * 0.5f});
                updateButtonInPlace(btn, nullptr, ui::Btn::Gray, fieldEnabled);
                rowMenu->addChild(btn);
            }
        }
    }
    m_propsScroll->moveToTop();

    m_propsScrollbar = geode::Scrollbar::create(m_propsScroll);
    if (m_propsScrollbar) {
        m_propsScrollbar->setPosition({kLeftX + kListW + 12.f, kListY + kListH * 0.5f});
        m_mainLayer->addChild(m_propsScrollbar, 6);
    }

    // Tab 1: Native GD Output Panel (5 rows x 28.2pt = 141pt, fits without scroll)
    m_nativePanel = CCNode::create();
    m_nativePanel->setContentSize({kListW, kListH});
    m_nativePanel->setAnchorPoint({0.f, 0.f});
    m_nativePanel->setPosition({kLeftX, kListY});
    m_nativePanel->setVisible(false);
    m_mainLayer->addChild(m_nativePanel, 3);

    auto* nativeMenu = ViewportClippedMenu::create(m_nativePanel);
    m_nativePanel->addChild(nativeMenu, 4);

    std::array<char const*, 5> const nativeNames = {
        tx("Compilador", "Compiler"),
        tx("Preset", "Preset"),
        tx("Fuerza", "Strength"),
        tx("Sensor", "Sensor"),
        tx("Jugador", "Player"),
    };
    std::array<CCNode*, 5> nativeRows{};
    for (int r = 0; r < 5; ++r) {
        float const rowY = kListH - (r + 1) * kNativeRowH;
        auto* row = makeStripeRow(r, kListW, kNativeRowH);
        row->setPosition({0.f, rowY});
        m_nativePanel->addChild(row, 2);
        nativeRows[static_cast<std::size_t>(r)] = row;

        auto* lbl = CCLabelBMFont::create(nativeNames[r], "bigFont.fnt");
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setScale(0.35f);
        lbl->setColor({255, 255, 255});
        ui::shrinkLabelToFit(lbl, 168.f);
        lbl->setPosition({12.f, kNativeRowH * 0.5f});
        row->addChild(lbl, 2);
    }

    auto rowMidY = [&](int r) {
        return kListH - (r + 0.5f) * kNativeRowH;
    };

    m_backendBtn = ui::makeButton(
        "triggers", [self] { if (auto p = self.lock()) p->cycleBackend(); },
        ui::Btn::Green, 128.f, 0.56f, "goldFont.fnt"
    );
    m_backendBtn->setPosition({310.f, rowMidY(0)});
    nativeMenu->addChild(m_backendBtn);

    m_presetBtn = ui::makeButton(
        tx("empujable", "pushable"), [self] { if (auto p = self.lock()) p->cycleNativePreset(1); },
        ui::Btn::Cyan, 128.f, 0.56f, "goldFont.fnt"
    );
    m_presetBtn->setPosition({310.f, rowMidY(1)});
    nativeMenu->addChild(m_presetBtn);

    auto addNativeStepper = [&](int rowIdx, int field, CCLabelBMFont*& outVal) {
        outVal = CCLabelBMFont::create("-", "bigFont.fnt");
        outVal->setScale(0.34f);
        outVal->setColor(kValColor);
        outVal->setPosition({246.f, kNativeRowH * 0.5f});
        nativeRows[static_cast<std::size_t>(rowIdx)]->addChild(outVal, 2);

        for (int direction : {-1, 1}) {
            auto* btn = ui::makeButton(
                direction < 0 ? "-" : "+",
                [self, field, direction] {
                    if (auto p = self.lock()) p->adjustNative(field, direction);
                },
                ui::Btn::Gray, 24.f, 0.54f, "bigFont.fnt"
            );
            btn->setPosition({direction < 0 ? 328.f : 360.f, rowMidY(rowIdx)});
            nativeMenu->addChild(btn);
        }
    };
    addNativeStepper(2, 0, m_strengthLabel);
    addNativeStepper(3, 1, m_sensorLabel);

    m_player1Btn = ui::makeButton(
        "P1 on", [self] { if (auto p = self.lock()) p->toggleNativePlayer(1); },
        ui::Btn::Green, 60.f, 0.54f, "goldFont.fnt"
    );
    m_player1Btn->setPosition({279.f, rowMidY(4)});
    nativeMenu->addChild(m_player1Btn);

    m_player2Btn = ui::makeButton(
        "P2 on", [self] { if (auto p = self.lock()) p->toggleNativePlayer(2); },
        ui::Btn::Green, 60.f, 0.54f, "goldFont.fnt"
    );
    m_player2Btn->setPosition({343.f, rowMidY(4)});
    nativeMenu->addChild(m_player2Btn);

    // Zone 4: Footer (y = 22.f)
    constexpr float kResetW = 112.f;
    auto* resetBtn = ui::makeButton(
        tx("Volver al lab", "Reset to lab"),
        [self] { if (auto p = self.lock()) p->resetOverrides(); },
        ui::Btn::Red, kResetW, 0.62f, "goldFont.fnt"
    );
    float const resetX = kLeftX + kListW - kResetW * 0.5f;
    resetBtn->setPosition({resetX, kFooterY});
    chromeMenu->addChild(resetBtn);

    auto* footerHint = CCLabelBMFont::create(tx("Valores 'lab' siguen al simulador", "'lab' values follow the simulator"), "goldFont.fnt");
    footerHint->setScale(0.40f);
    footerHint->setAnchorPoint({0.f, 0.5f});
    footerHint->setPosition({kLeftX + 4.f, kFooterY});
    ui::shrinkLabelToFit(footerHint, std::max(40.f, resetX - kResetW * 0.5f - (kLeftX + 4.f) - 10.f));
    m_mainLayer->addChild(footerHint, 4);

    selectTab(0);
    refreshValues();
    refreshNativeValues();
    return true;
}

void PhysicsBodyPopup::selectTab(int tab) {
    m_activeTab = (tab == 1) ? 1 : 0;
    bool const showProps = (m_activeTab == 0);
    if (m_propsScroll) m_propsScroll->setVisible(showProps);
    if (m_propsScrollbar) m_propsScrollbar->setVisible(showProps);
    if (m_nativePanel) m_nativePanel->setVisible(!showProps);

    updateButtonInPlace(m_tabPropsBtn, tx("Propiedades", "Properties"), showProps ? ui::Btn::Cyan : ui::Btn::Gray);
    updateButtonInPlace(m_tabNativeBtn, tx("Salida nativa GD", "Native GD Output"), !showProps ? ui::Btn::Cyan : ui::Btn::Gray);
}

void PhysicsBodyPopup::adjust(int field, int direction) {
    auto& workspace = PhysicsWorkspace::get();
    auto* material = workspace.material(m_body);
    if (!material) return;

    auto* objectMaterial = m_object >= 0
        ? workspace.objectMaterial(m_body, static_cast<std::size_t>(m_object))
        : nullptr;

    switch (field) {
        case FieldMotion: {
            auto result = workspace.toggleMotion(m_body);
            if (result.isErr()) return;
            if (result.unwrap() == Motion::Dynamic && material->gravityScale <= 0.f) {
                material->gravityScale = 1.f;
            }
            break;
        }
        case FieldMass:
            material->mass = std::clamp(material->mass + direction * 0.5f, 0.f, 500.f);
            break;
        case FieldGravity:
            material->gravityScale = std::clamp(
                material->gravityScale + direction * 0.1f, -3.f, 3.f
            );
            break;
        case FieldFriction:
            material->friction = stepMaterial(material->friction, direction, 0.05f);
            break;
        case FieldBounce:
            material->restitution = stepMaterial(material->restitution, direction, 0.05f);
            break;
        case FieldVelocityX:
            material->launch.x = std::clamp(material->launch.x + direction * 50.f, -1500.f, 1500.f);
            material->customLaunch = true;
            break;
        case FieldVelocityY:
            material->launch.y = std::clamp(material->launch.y + direction * 50.f, -1500.f, 1500.f);
            material->customLaunch = true;
            break;
        case FieldSpin:
            material->spinDegrees = std::clamp(
                material->spinDegrees + direction * 15.f, -720.f, 720.f
            );
            material->customLaunch = true;
            break;
        case FieldObjectFriction:
            if (!objectMaterial) return;
            objectMaterial->friction = stepMaterial(objectMaterial->friction, direction, 0.05f);
            break;
        case FieldObjectBounce:
            if (!objectMaterial) return;
            objectMaterial->restitution = stepMaterial(objectMaterial->restitution, direction, 0.05f);
            break;
        default:
            return;
    }

    refreshValues();
    if (m_onChange) m_onChange();
}

void PhysicsBodyPopup::cycleBackend() {
    auto* settings = PhysicsWorkspace::get().nativeSettings(m_body);
    if (!settings) return;
    settings->backend = settings->backend == PhysicsBackend::Reactive
        ? PhysicsBackend::Baked : PhysicsBackend::Reactive;
    refreshNativeValues();
    if (m_onChange) m_onChange();
}

void PhysicsBodyPopup::cycleNativePreset(int direction) {
    auto* settings = PhysicsWorkspace::get().nativeSettings(m_body);
    if (!settings) return;
    settings->preset = cyclePreset(settings->preset, direction);
    refreshNativeValues();
    if (m_onChange) m_onChange();
}

void PhysicsBodyPopup::adjustNative(int field, int direction) {
    auto* settings = PhysicsWorkspace::get().nativeSettings(m_body);
    if (!settings) return;
    if (field == 0) {
        settings->strength = std::clamp(settings->strength + direction * 0.25f, 0.25f, 3.f);
    } else if (field == 1) {
        settings->sensorPadding = std::clamp(
            settings->sensorPadding + direction * 1.f, 2.f, 30.f
        );
    } else {
        return;
    }
    refreshNativeValues();
    if (m_onChange) m_onChange();
}

void PhysicsBodyPopup::toggleNativePlayer(int player) {
    auto* settings = PhysicsWorkspace::get().nativeSettings(m_body);
    if (!settings) return;
    if (player == 1) settings->targetPlayer1 = !settings->targetPlayer1;
    else settings->targetPlayer2 = !settings->targetPlayer2;
    refreshNativeValues();
    if (m_onChange) m_onChange();
}

void PhysicsBodyPopup::resetOverrides() {
    auto& workspace = PhysicsWorkspace::get();
    auto* material = workspace.material(m_body);
    if (!material) return;
    float const gravityScale = material->gravityScale;
    *material = {};
    material->gravityScale = gravityScale;
    if (m_object >= 0) {
        if (auto* objectMaterial =
                workspace.objectMaterial(m_body, static_cast<std::size_t>(m_object))) {
            *objectMaterial = {};
        }
    }
    refreshValues();
    if (m_onChange) m_onChange();
}

void PhysicsBodyPopup::refreshValues() {
    auto& workspace = PhysicsWorkspace::get();
    auto* material = workspace.material(m_body);
    if (!material) return;
    auto* objectMaterial = m_object >= 0
        ? workspace.objectMaterial(m_body, static_cast<std::size_t>(m_object))
        : nullptr;

    bool const isDynamic = workspace.bodies()[m_body].motion == Motion::Dynamic;
    if (m_summaryMotionLabel) {
        m_summaryMotionLabel->setString(isDynamic ? tx("DINAMICO", "DYNAMIC") : tx("FIJO", "STATIC"));
        m_summaryMotionLabel->setColor(isDynamic ? kCPColor : kHostColor);
    }

    std::array<std::string, FieldCount> const values{
        isDynamic ? tx("dinamico", "dynamic") : tx("fijo", "static"),
        material->mass > 0.f ? fmt::format("{:.1f}", material->mass) : "auto",
        fmt::format("x{:.1f}", material->gravityScale),
        materialText(material->friction),
        materialText(material->restitution),
        material->customLaunch ? fmt::format("{:.0f}", material->launch.x) : "lab",
        material->customLaunch ? fmt::format("{:.0f}", material->launch.y) : "lab",
        material->customLaunch ? fmt::format("{:.0f} deg/s", material->spinDegrees) : "lab",
        objectMaterial ? materialText(objectMaterial->friction) : "-",
        objectMaterial ? materialText(objectMaterial->restitution) : "-",
    };
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (m_valueLabels[i]) {
            m_valueLabels[i]->setScale(0.34f);
            m_valueLabels[i]->setString(values[i].c_str());
            ui::shrinkLabelToFit(m_valueLabels[i], 96.f);
        }
    }
}

void PhysicsBodyPopup::refreshNativeValues() {
    auto* settings = PhysicsWorkspace::get().nativeSettings(m_body);
    if (!settings) return;
    bool const isReactive = settings->backend == PhysicsBackend::Reactive;
    if (m_summaryBackendLabel) {
        m_summaryBackendLabel->setString(isReactive ? "TRIGGERS" : "KEYFRAMES");
    }
    updateButtonInPlace(m_backendBtn, backendName(settings->backend), isReactive ? ui::Btn::Cyan : ui::Btn::Green);
    updateButtonInPlace(m_presetBtn, presetName(settings->preset), ui::Btn::Cyan);
    if (m_strengthLabel) {
        m_strengthLabel->setScale(0.34f);
        m_strengthLabel->setString(fmt::format("x{:.2f}", settings->strength).c_str());
        ui::shrinkLabelToFit(m_strengthLabel, 96.f);
    }
    if (m_sensorLabel) {
        m_sensorLabel->setScale(0.34f);
        m_sensorLabel->setString(fmt::format("{:.0f} u", settings->sensorPadding).c_str());
        ui::shrinkLabelToFit(m_sensorLabel, 96.f);
    }
    updateButtonInPlace(
        m_player1Btn,
        settings->targetPlayer1 ? "P1 on" : "P1 off",
        settings->targetPlayer1 ? ui::Btn::Green : ui::Btn::Gray
    );
    updateButtonInPlace(
        m_player2Btn,
        settings->targetPlayer2 ? "P2 on" : "P2 off",
        settings->targetPlayer2 ? ui::Btn::Green : ui::Btn::Gray
    );
}

} // namespace paimon::editorphysics
