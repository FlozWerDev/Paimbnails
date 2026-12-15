#include "PaimonIconsConfigPopup.hpp"

#include "../../../core/Settings.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../icon-maker/ui/IconGalleryLayer.hpp"
#include "../services/IconColorService.hpp"
#include "../services/IconConfigStore.hpp"
#include "../services/IconLockStyler.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/PopupManager.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace geode::prelude;

namespace paimon::icons::ui {

namespace {

using paimon::loc::tx;

constexpr float kPopupW = 460.f;
constexpr float kPopupH = 290.f;
constexpr float kRowW   = 420.f;
constexpr float kRowH   = 26.f;

constexpr float kMakerBandH   = 34.f;
constexpr float kMakerBandPad = 6.f;
constexpr float kMakerExtraH  = 28.f;

constexpr ccColor3B kVanilla1{175, 175, 175};
constexpr ccColor3B kVanilla2{255, 255, 255};

// keep mode metadata in one list; controls are derived from it.

struct ModeInfo {
    ColorMode mode;
    const char* nameEs;
    const char* nameEn;
    const char* descEs;
    const char* descEn;
};
constexpr std::array<ModeInfo, 8> kModes{{
    {ColorMode::Player,       "Tus Colores", "Your Colors",
        "Todos los iconos usan los colores de tu jugador.", "All icons use your player colors."},
    {ColorMode::CustomRGB,    "Color Fijo", "Fixed Color",
        "Todos los iconos con los 3 colores que elijas.", "All icons use the 3 colors you choose."},
    {ColorMode::Gradient,     "Degradado", "Gradient",
        "La lista se pinta de un color a otro.", "The list fades from one color to another."},
    {ColorMode::Rainbow,      "Arcoiris", "Rainbow",
        "Colores animados que cambian solos.", "Animated colors that cycle automatically."},
    {ColorMode::RandomStable, "Aleatorio", "Random",
        "Cada icono con su propio color, siempre el mismo.", "Each icon keeps its own consistent color."},
    {ColorMode::HueShift,     "Tono Girado", "Hue Shift",
        "Tus colores con el tono rotado los grados que marques.", "Your colors rotated by the degrees you set."},
    {ColorMode::Inverted,     "Invertido", "Inverted",
        "Los colores opuestos a los de tu jugador.", "The opposite of your player colors."},
    {ColorMode::Monochrome,   "Monocromo", "Monochrome",
        "Todo en tonos de un solo color base.", "Everything in shades of one base color."},
}};

struct LockInfo {
    LockStyle style;
    const char* nameEs;
    const char* nameEn;
    const char* descEs;
    const char* descEn;
};
constexpr std::array<LockInfo, 5> kLockStyles{{
    {LockStyle::Default,    "Normal", "Default",
        "Los candados se ven como en el juego original.", "Locks look just like the vanilla game."},
    {LockStyle::ShowDimmed, "Icono Visible", "Visible Icon",
        "Se ve el icono bloqueado atenuado, sin candado.", "Shows the dimmed locked icon without a lock."},
    {LockStyle::TintedLock, "Candado Color", "Tinted Lock",
        "Solo el candado, pintado del color que elijas.", "Only the lock, tinted with your chosen color."},
    {LockStyle::Silhouette, "Silueta", "Silhouette",
        "El icono como sombra de un solo color.", "The icon shown as a single-color silhouette."},
    {LockStyle::HideBoth,   "Ocultar", "Hide",
        "Los iconos bloqueados no se muestran.", "Locked icons are completely hidden."},
}};

int modeIndexOf(ColorMode m) {
    for (int i = 0; i < static_cast<int>(kModes.size()); ++i) {
        if (kModes[i].mode == m) return i;
    }
    return 0;
}

int lockIndexOf(LockStyle s) {
    for (int i = 0; i < static_cast<int>(kLockStyles.size()); ++i) {
        if (kLockStyles[i].style == s) return i;
    }
    return 0;
}

// small row builders use centered {kroww x krowh} nodes.

CCLabelBMFont* makeLabel(std::string const& text, const char* font = "bigFont.fnt", float scale = 0.38f) {
    auto* lbl = CCLabelBMFont::create(text.c_str(), font);
    if (lbl) lbl->setScale(scale);
    return lbl;
}

enum class ValueFmt { Int, Percent255, OneDecimal };

std::string formatValue(float v, ValueFmt kind) {
    switch (kind) {
        case ValueFmt::Percent255: return fmt::format("{}%", static_cast<int>(std::lround(v / 255.f * 100.f)));
        case ValueFmt::OneDecimal: return fmt::format("{:.1f}", v);
        case ValueFmt::Int:        break;
    }
    return fmt::format("{}", static_cast<int>(std::lround(v)));
}

CCNode* makeToggleRow(std::string const& label, bool initial, std::function<void(bool)> onChange) {
    auto* row = CCNode::create();
    row->setContentSize({kRowW, kRowH});

    if (auto* lbl = makeLabel(label)) {
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, kRowH / 2});
        lbl->limitLabelWidth(300.f, 0.38f, 0.22f);
        row->addChild(lbl);
    }

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    auto* tog = CCMenuItemExt::createTogglerWithStandardSprites(0.58f,
        [cb = std::move(onChange)](CCMenuItemToggler* t) {
            if (!t) return;
            if (cb) cb(!t->isToggled());
        });
    if (tog) {
        tog->toggle(initial);
        tog->setPosition({398.f, kRowH / 2});
        menu->addChild(tog);
    }
    row->addChild(menu);
    return row;
}

CCNode* makeSliderRow(std::string const& label, float minVal, float maxVal, float current,
                      ValueFmt kind, std::function<void(float)> onChange) {
    auto* row = CCNode::create();
    row->setContentSize({kRowW, kRowH});

    if (auto* lbl = makeLabel(label)) {
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, kRowH / 2});
        lbl->limitLabelWidth(155.f, 0.38f, 0.22f);
        row->addChild(lbl);
    }

    auto* valueLbl = makeLabel(formatValue(current, kind), "goldFont.fnt", 0.45f);
    if (valueLbl) {
        valueLbl->setAnchorPoint({1.f, 0.5f});
        valueLbl->setPosition({412.f, kRowH / 2});
        row->addChild(valueLbl);
    }
    Ref<CCLabelBMFont> valueRef = valueLbl;

    Slider* slider = Slider::create(nullptr, nullptr, 0.55f);
    if (slider) {
        if (maxVal > minVal) {
            slider->setValue(std::clamp((current - minVal) / (maxVal - minVal), 0.f, 1.f));
        }
        slider->setPosition({260.f, kRowH / 2});
        row->addChild(slider);

        // slider has no change callback, so poll at 15 hz.
        struct Watcher : public CCNode {
            std::function<void(float)> cb;
            Ref<Slider> slider;
            Ref<CCLabelBMFont> valLbl;
            float minV = 0.f, maxV = 1.f;
            float lastNorm = -1.f;
            ValueFmt kind = ValueFmt::Int;
            void check(float) {
                if (!slider) return;
                float v = slider->getValue();
                if (std::fabs(v - lastNorm) < 1e-4f) return;
                lastNorm = v;
                float mapped = minV + (maxV - minV) * v;
                if (valLbl) valLbl->setString(formatValue(mapped, kind).c_str());
                if (cb) cb(mapped);
            }
        };
        auto* watcher = new Watcher();
        watcher->autorelease();
        watcher->cb     = std::move(onChange);
        watcher->slider = slider;
        watcher->valLbl = valueRef;
        watcher->minV   = minVal;
        watcher->maxV   = maxVal;
        watcher->kind   = kind;
        watcher->schedule(schedule_selector(Watcher::check), 1.f / 15.f);
        row->addChild(watcher);
    }
    return row;
}

CCNode* makeColorRow(std::string const& label, ccColor3B initial,
                     std::function<void(ccColor3B)> onChange) {
    auto* row = CCNode::create();
    row->setContentSize({kRowW, kRowH});

    if (auto* lbl = makeLabel(label)) {
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, kRowH / 2});
        lbl->limitLabelWidth(300.f, 0.38f, 0.22f);
        row->addChild(lbl);
    }

    CCSprite* swatch = CCSprite::createWithSpriteFrameName("GJ_colorBtn_001.png");
    if (!swatch) swatch = ColorChannelSprite::create();
    if (!swatch) return row;
    swatch->setColor(initial);
    swatch->setScale(0.62f);
    Ref<CCSprite> swatchRef = swatch;

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    auto* btn = CCMenuItemExt::createSpriteExtra(swatch,
        [cb = std::move(onChange), swatchRef](CCMenuItemSpriteExtra*) {
            ccColor4B current{255, 255, 255, 255};
            if (swatchRef) {
                auto c = swatchRef->getColor();
                current = {c.r, c.g, c.b, 255};
            }
            auto* picker = ColorPickPopup::create(current);
            if (!picker) return;
            picker->setCallback([cb, swatchRef](ccColor4B const& picked) {
                if (swatchRef) swatchRef->setColor({picked.r, picked.g, picked.b});
                if (cb) cb({picked.r, picked.g, picked.b});
            });
            picker->show();
        });
    btn->setPosition({398.f, kRowH / 2});
    menu->addChild(btn);
    row->addChild(menu);
    return row;
}

CCNode* makeCycleRow(std::string const& label, std::vector<std::string> options,
                     int initialIdx, std::function<void(int)> onChange) {
    auto* row = CCNode::create();
    row->setContentSize({kRowW, kRowH});

    if (auto* lbl = makeLabel(label)) {
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, kRowH / 2});
        lbl->limitLabelWidth(150.f, 0.38f, 0.22f);
        row->addChild(lbl);
    }

    auto* valueLbl = makeLabel(
        initialIdx >= 0 && initialIdx < static_cast<int>(options.size())
            ? options[initialIdx] : "?",
        "bigFont.fnt", 0.38f);
    valueLbl->setPosition({325.f, kRowH / 2});
    valueLbl->limitLabelWidth(100.f, 0.38f, 0.22f);
    row->addChild(valueLbl);
    Ref<CCLabelBMFont> valueRef = valueLbl;

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});

    auto changeBy = [valueRef, options = std::move(options), cb = std::move(onChange),
                     idxPtr = std::make_shared<int>(initialIdx)](int delta) {
        if (options.empty()) return;
        int newIdx = (*idxPtr + delta + static_cast<int>(options.size()))
                   % static_cast<int>(options.size());
        *idxPtr = newIdx;
        if (valueRef) {
            valueRef->setString(options[newIdx].c_str());
            valueRef->limitLabelWidth(100.f, 0.38f, 0.22f);
        }
        if (cb) cb(newIdx);
    };

    auto addArrow = [&](float x, bool flip, int delta) {
        auto* spr = CCSprite::createWithSpriteFrameName("GJ_arrow_03_001.png");
        if (spr) {
            spr->setScale(0.42f);
            spr->setFlipX(flip);
        }
        auto* btn = CCMenuItemExt::createSpriteExtra(
            spr ? static_cast<CCNode*>(spr) : CCSprite::create(),
            [changeBy, delta](CCMenuItemSpriteExtra*) { changeBy(delta); });
        btn->setPosition({x, kRowH / 2});
        menu->addChild(btn);
    };
    addArrow(250.f, false, -1);
    addArrow(400.f, true, 1);
    row->addChild(menu);
    return row;
}

}

PaimonIconsConfigPopup* PaimonIconsConfigPopup::open() {
    auto* p = new PaimonIconsConfigPopup();
    if (p->init()) {
        p->autorelease();
        p->show();
        return p;
    }
    delete p;
    return nullptr;
}

bool PaimonIconsConfigPopup::init() {
    bool const withMaker = paimon::settings::icon_maker::enabled();
    if (!PaimonPopup::init(kPopupW, kPopupH + (withMaker ? kMakerExtraH : 0.f))) return false;
    paimon::markDynamicPopup(this);
    IconConfigStore::get().load();
    setTitle("Paimon Icons");
    this->addInfoButton("Paimon Icons",
        tx("Recolorea tus iconos del juego.\n\n"
           "<cy>Colores</c>: elige el modo de color con las flechas; cada modo tiene "
           "sus propias opciones debajo.\n"
           "<cy>Candados</c>: como se ven los iconos bloqueados.\n"
           "<cy>Donde</c>: en que pantallas se aplica el recolor.\n\n"
           "El interruptor de arriba activa la funcion; <cr>Reset</c> vuelve a los valores por defecto.",
           "Recolor your in-game icons.\n\n"
           "<cy>Colors</c>: pick a color mode with the arrows; each mode has "
           "its own options below.\n"
           "<cy>Locks</c>: how locked icons appear.\n"
           "<cy>Where</c>: which screens use the recolor.\n\n"
           "The top switch toggles the feature; <cr>Reset</c> restores defaults."),
        Anchor::TopLeft, {42.f, -24.f});

    buildHeader();
    buildPreview();
    buildTabs();
    if (withMaker) buildIconMakerSection();

    m_selectorArea = CCNode::create();
    m_selectorArea->setContentSize({kRowW, 52.f});
    m_selectorArea->setAnchorPoint({0.5f, 1.f});
    m_mainLayer->addChildAtPosition(m_selectorArea, Anchor::Top, {0.f, -136.f});

    auto* optionsInset = paimon::ui::makeInset({kRowW + 8.f, 138.f});
    optionsInset->setAnchorPoint({0.5f, 1.f});
    optionsInset->setZOrder(-1);
    m_mainLayer->addChildAtPosition(optionsInset, Anchor::Top, {0.f, -132.f});

    m_controls = CCNode::create();
    m_controls->setContentSize({kRowW, 84.f});
    m_controls->setAnchorPoint({0.5f, 1.f});
    m_mainLayer->addChildAtPosition(m_controls, Anchor::Top, {0.f, -192.f});

    switchTab(Tab::Colors);

    schedule(schedule_selector(PaimonIconsConfigPopup::refreshPreview), 1.f / 10.f);
    return true;
}

void PaimonIconsConfigPopup::buildHeader() {
    auto* label = makeLabel(tx("Activado", "Enabled"), "goldFont.fnt", 0.45f);
    if (label) {
        label->setAnchorPoint({1.f, 0.5f});
        m_mainLayer->addChildAtPosition(label, Anchor::TopRight, {-46.f, -24.f});
    }

    auto* tog = CCMenuItemExt::createTogglerWithStandardSprites(0.55f,
        [](CCMenuItemToggler* t) {
            if (!t) return;
            IconConfigStore::get().setFeatureEnabled(!t->isToggled());
        });
    if (tog) {
        tog->toggle(IconConfigStore::get().isFeatureEnabled());
        if (m_buttonMenu) {
            m_buttonMenu->addChildAtPosition(tog, Anchor::TopRight, {-26.f, -24.f});
        }
    }

    auto* spr = ButtonSprite::create("Reset", "goldFont.fnt", "GJ_button_06.png", 0.8f);
    if (!spr) return;
    spr->setScale(0.45f);
    auto* btn = CCMenuItemExt::createSpriteExtra(spr,
        [self = WeakRef<PaimonIconsConfigPopup>(this)](CCMenuItemSpriteExtra*) {
            PopupManager::get().quickPopup("Reset",
                tx("Volver <cy>Paimon Icons</c> a sus valores por defecto?",
                   "Reset <cy>Paimon Icons</c> to default settings?"),
                tx("Cancelar", "Cancel"), "Reset",
                [self](FLAlertLayer*, bool yes) {
                    if (!yes) return;
                    IconConfigStore::get().resetToDefaults();
                    if (auto p = self.lock()) p->switchTab(p->m_tab);
                }).showInstant();
        });
    if (m_buttonMenu) {
        m_buttonMenu->addChildAtPosition(btn, Anchor::TopLeft, {84.f, -24.f});
    }
}

void PaimonIconsConfigPopup::buildPreview() {
    auto* bg = CCScale9Sprite::create("square02b_001.png");
    if (!bg) return;
    bg->setContentSize({424.f, 60.f});
    bg->setColor({0, 0, 0});
    bg->setOpacity(90);
    m_previewPanel = bg;
    m_mainLayer->addChildAtPosition(bg, Anchor::Top, {0.f, -72.f});

    m_previewIcons = CCNode::create();
    m_previewIcons->setContentSize(bg->getContentSize());
    m_previewIcons->setAnchorPoint({0.f, 0.f});
    m_previewIcons->setPosition({0.f, 0.f});
    bg->addChild(m_previewIcons);

    m_disabledLabel = makeLabel(tx("DESACTIVADO", "DISABLED"), "bigFont.fnt", 0.45f);
    if (m_disabledLabel) {
        m_disabledLabel->setColor({255, 110, 110});
        m_disabledLabel->setPosition(bg->getContentSize() / 2);
        m_disabledLabel->setZOrder(10);
        m_disabledLabel->setVisible(false);
        bg->addChild(m_disabledLabel);
    }
}

void PaimonIconsConfigPopup::buildTabs() {
    m_tabMenu = CCMenu::create();
    m_tabMenu->setContentSize({kRowW, 26.f});
    m_tabMenu->ignoreAnchorPointForPosition(false);

    struct TabName { const char* es; const char* en; };
    static constexpr std::array<TabName, 3> kNames{{
        {"Colores", "Colors"},
        {"Candados", "Locks"},
        {"Donde", "Where"},
    }};
    for (int i = 0; i < static_cast<int>(kNames.size()); ++i) {
        auto* btn = paimon::ui::makeButton(tx(kNames[i].es, kNames[i].en),
            [self = WeakRef<PaimonIconsConfigPopup>(this), i] {
                if (auto p = self.lock()) p->switchTab(static_cast<Tab>(i));
            }, paimon::ui::Btn::Gray, 84.f, 0.55f);
        m_tabButtons[i] = btn;
        m_tabMenu->addChild(btn);
    }
    m_tabMenu->setLayout(RowLayout::create()
        ->setGap(5.f)
        ->setAxisAlignment(AxisAlignment::Center));
    m_tabMenu->updateLayout();
    m_mainLayer->addChildAtPosition(m_tabMenu, Anchor::Top, {0.f, -118.f});
}

void PaimonIconsConfigPopup::buildIconMakerSection() {
    auto* band = CCScale9Sprite::create("square02b_001.png");
    if (!band) return;
    band->setContentSize({kRowW + 4.f, kMakerBandH});
    band->setColor({58, 32, 86});
    band->setOpacity(200);
    m_mainLayer->addChildAtPosition(band, Anchor::Bottom,
        {0.f, kMakerBandPad + kMakerBandH / 2.f});

    float const w  = band->getContentSize().width;
    float const cy = kMakerBandH / 2.f;

    constexpr float kAccentH = kMakerBandH - 10.f;
    if (auto* accent = CCLayerColor::create({255, 140, 220, 255}, 3.f, kAccentH)) {
        accent->setPosition({8.f, cy - kAccentH / 2.f});
        band->addChild(accent);
    }
    if (auto* glyph = CCSprite::createWithSpriteFrameName("GJ_editBtn_001.png")) {
        // the circle art used to spill past the band's top and bottom edges.
        float const longest = std::max(glyph->getContentSize().width, glyph->getContentSize().height);
        glyph->setScale((kMakerBandH - 10.f) / std::max(1.f, longest));
        glyph->setPosition({26.f, cy});
        band->addChild(glyph);
    }

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    band->addChild(menu);

    float textMaxW = w - 60.f;
    auto* spr = ButtonSprite::create(tx("Abrir", "Open"), "goldFont.fnt", "GJ_button_01.png", 0.8f);
    if (spr) {
        spr->setScale(0.48f);
        auto* btn = CCMenuItemExt::createSpriteExtra(spr,
            [self = WeakRef<PaimonIconsConfigPopup>(this)](CCMenuItemSpriteExtra*) {
                if (auto p = self.lock()) p->onClose(nullptr);
                paimon::icon_maker::IconGalleryLayer::open();
            });
        float const halfW = btn->getScaledContentSize().width / 2.f;
        btn->setPosition({w - 12.f - halfW, cy});
        menu->addChild(btn);
        textMaxW = w - 60.f - halfW * 2.f - 16.f;
    }

    if (auto* title = makeLabel(tx("Creador de Iconos", "Icon Maker"), "goldFont.fnt", 0.42f)) {
        title->setAnchorPoint({0.f, 0.5f});
        title->setPosition({44.f, cy + 6.f});
        title->limitLabelWidth(textMaxW, 0.42f, 0.25f);
        band->addChild(title);
    }
    if (auto* desc = makeLabel(tx("Crea y edita tus propios iconos.", "Create and edit your own icons."), "chatFont.fnt", 0.4f)) {
        desc->setAnchorPoint({0.f, 0.5f});
        desc->setColor({170, 180, 205});
        desc->setPosition({44.f, cy - 7.f});
        desc->limitLabelWidth(textMaxW, 0.4f, 0.25f);
        band->addChild(desc);
    }
}

void PaimonIconsConfigPopup::switchTab(Tab tab) {
    m_tab = tab;
    // update the active tab in place; the buttons are never rebuilt.
    for (int i = 0; i < static_cast<int>(m_tabButtons.size()); ++i) {
        paimon::ui::setButtonSkin(m_tabButtons[i],
            i == static_cast<int>(tab) ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
    }
    paimon::ui::matchButtonLabels(
        std::vector<CCMenuItemSpriteExtra*>(m_tabButtons.begin(), m_tabButtons.end()));
    rebuildPreviewSlots();
    rebuildSelector();
    rebuildControls();
    refreshPreview(0.f);
}

void PaimonIconsConfigPopup::rebuildPreviewSlots() {
    if (!m_previewIcons) return;
    m_previewIcons->removeAllChildren();
    m_slots.clear();

    auto size = m_previewIcons->getContentSize();

    struct Def { SlotRole role; const char* es; const char* en; };
    std::vector<Def> defs;
    if (m_tab == Tab::Locks) {
        defs = {{SlotRole::Colored,      "Normal",    "Normal"},
                {SlotRole::Locked,       "Bloqueado", "Locked"},
                {SlotRole::Unobtainable, "Imposible", "Unobtainable"}};
    } else {
        defs.assign(5, {SlotRole::Colored, nullptr, nullptr});
    }
    bool const withCaptions = m_tab == Tab::Locks;
    float const iconY = withCaptions ? size.height / 2 + 6.f : size.height / 2;

    static constexpr std::array<int, 5> kPreviewCubes{1, 7, 22, 34, 48};

    int n = static_cast<int>(defs.size());
    for (int i = 0; i < n; ++i) {
        float x = size.width * (i + 0.5f) / n;

        PreviewSlot slot;
        slot.role         = defs[i].role;
        slot.iconID       = kPreviewCubes[i % kPreviewCubes.size()];
        slot.displayIndex = i;

        auto* sp = SimplePlayer::create(slot.iconID);
        if (!sp) continue;
        sp->setPosition({x, iconY});
        sp->setScale(0.85f);
        m_previewIcons->addChild(sp);
        slot.player = sp;

        if (auto* lock = CCSprite::createWithSpriteFrameName("GJ_lock_001.png")) {
            lock->setPosition({x, iconY});
            lock->setScale(0.6f);
            lock->setVisible(false);
            m_previewIcons->addChild(lock, 5);
            slot.lock = lock;
        }

        if (defs[i].es) {
            if (auto* cap = makeLabel(tx(defs[i].es, defs[i].en), "chatFont.fnt", 0.45f)) {
                cap->setPosition({x, 9.f});
                cap->setColor({200, 200, 200});
                m_previewIcons->addChild(cap);
            }
        }
        m_slots.push_back(slot);
    }
}

void PaimonIconsConfigPopup::rebuildSelector() {
    if (!m_selectorArea) return;
    m_selectorArea->removeAllChildren();

    auto const& cfg = IconConfigStore::get().config();
    float const w     = m_selectorArea->getContentSize().width;
    float const rowY  = 36.f;
    float const descY = 10.f;

    auto* desc = makeLabel("", "chatFont.fnt", 0.5f);
    if (!desc) return;
    desc->setPosition({w / 2, descY});
    desc->setColor({185, 205, 255});
    m_selectorArea->addChild(desc);
    Ref<CCLabelBMFont> descRef = desc;

    if (m_tab == Tab::Areas) {
        if (auto* head = makeLabel(tx("Donde se aplica", "Where it applies"), "bigFont.fnt", 0.45f)) {
            head->setColor({255, 210, 80});
            head->setPosition({w / 2, rowY});
            m_selectorArea->addChild(head);
        }
        desc->setString(tx("El recolor solo toca los lugares que actives.",
                           "Recolor only affects the places you enable."));
        desc->limitLabelWidth(400.f, 0.5f, 0.3f);
        return;
    }

    auto* name = makeLabel("", "bigFont.fnt", 0.48f);
    if (!name) return;
    name->setColor({255, 210, 80});
    name->setPosition({w / 2, rowY});
    m_selectorArea->addChild(name);
    Ref<CCLabelBMFont> nameRef = name;

    auto setTexts = [nameRef, descRef](const char* n, const char* d) {
        if (nameRef) {
            nameRef->setString(n);
            nameRef->limitLabelWidth(170.f, 0.48f, 0.3f);
        }
        if (descRef) {
            descRef->setString(d);
            descRef->limitLabelWidth(400.f, 0.5f, 0.3f);
        }
    };

    // arrow callbacks update labels and controls, not the selector row.
    std::function<void(int)> step;
    if (m_tab == Tab::Colors) {
        auto idx = std::make_shared<int>(modeIndexOf(cfg.mode));
        setTexts(tx(kModes[*idx].nameEs, kModes[*idx].nameEn), tx(kModes[*idx].descEs, kModes[*idx].descEn));
        step = [this, idx, setTexts](int delta) {
            *idx = (*idx + delta + static_cast<int>(kModes.size()))
                 % static_cast<int>(kModes.size());
            IconConfigStore::get().update([&](PaimonIconConfig& c) {
                c.mode = kModes[*idx].mode;
            });
            setTexts(tx(kModes[*idx].nameEs, kModes[*idx].nameEn), tx(kModes[*idx].descEs, kModes[*idx].descEn));
            rebuildControls();
        };
    } else {
        auto idx = std::make_shared<int>(lockIndexOf(cfg.lockStyle));
        setTexts(tx(kLockStyles[*idx].nameEs, kLockStyles[*idx].nameEn),
                 tx(kLockStyles[*idx].descEs, kLockStyles[*idx].descEn));
        step = [this, idx, setTexts](int delta) {
            *idx = (*idx + delta + static_cast<int>(kLockStyles.size()))
                 % static_cast<int>(kLockStyles.size());
            IconConfigStore::get().update([&](PaimonIconConfig& c) {
                c.lockStyle = kLockStyles[*idx].style;
            });
            setTexts(tx(kLockStyles[*idx].nameEs, kLockStyles[*idx].nameEn),
                     tx(kLockStyles[*idx].descEs, kLockStyles[*idx].descEn));
            rebuildControls();
        };
    }

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    auto addArrow = [&](float x, bool flip, int delta) {
        auto* spr = CCSprite::createWithSpriteFrameName("GJ_arrow_03_001.png");
        if (spr) {
            spr->setScale(0.45f);
            spr->setFlipX(flip);
        }
        auto* btn = CCMenuItemExt::createSpriteExtra(
            spr ? static_cast<CCNode*>(spr) : CCSprite::create(),
            [step, delta](CCMenuItemSpriteExtra*) { if (step) step(delta); });
        btn->setPosition({x, rowY});
        menu->addChild(btn);
    };
    addArrow(105.f, false, -1);
    addArrow(w - 105.f, true, 1);
    m_selectorArea->addChild(menu);
}

void PaimonIconsConfigPopup::rebuildControls() {
    if (!m_controls) return;
    m_controls->removeAllChildren();

    auto const& cfg = IconConfigStore::get().config();
    float const w = m_controls->getContentSize().width;
    float y = m_controls->getContentSize().height - kRowH / 2;

    auto addRow = [&](CCNode* row) {
        if (!row) return;
        row->setAnchorPoint({0.5f, 0.5f});
        row->ignoreAnchorPointForPosition(false);
        row->setPosition({w / 2, y});
        m_controls->addChild(row);
        y -= kRowH;
    };
    auto addHint = [&](const char* text) {
        if (auto* lbl = makeLabel(text, "chatFont.fnt", 0.5f)) {
            lbl->setColor({140, 150, 170});
            lbl->setPosition({w / 2, y});
            m_controls->addChild(lbl);
            y -= kRowH;
        }
    };
    auto set = [](auto&& mutator) {
        IconConfigStore::get().update(mutator);
    };

    switch (m_tab) {
        case Tab::Colors: {
            switch (cfg.mode) {
                case ColorMode::Player:
                case ColorMode::Inverted:
                    addHint(tx("Este modo no tiene opciones extra.", "This mode has no extra options."));
                    break;
                case ColorMode::CustomRGB:
                    addRow(makeColorRow("Color 1", cfg.custom1, [set](ccColor3B c) {
                        set([&](PaimonIconConfig& g) { g.custom1 = c; });
                    }));
                    addRow(makeColorRow("Color 2", cfg.custom2, [set](ccColor3B c) {
                        set([&](PaimonIconConfig& g) { g.custom2 = c; });
                    }));
                    addRow(makeColorRow("Glow", cfg.customGlow, [set](ccColor3B c) {
                        set([&](PaimonIconConfig& g) { g.customGlow = c; });
                    }));
                    break;
                case ColorMode::HueShift:
                    addRow(makeSliderRow(tx("Giro de tono", "Hue Shift"), 0.f, 360.f, cfg.hueShiftDegrees,
                        ValueFmt::Int, [set](float v) {
                            set([&](PaimonIconConfig& g) { g.hueShiftDegrees = v; });
                        }));
                    break;
                case ColorMode::Rainbow:
                    addRow(makeSliderRow(tx("Velocidad", "Speed"), 0.1f, 3.f, cfg.rainbowSpeed,
                        ValueFmt::OneDecimal, [set](float v) {
                            set([&](PaimonIconConfig& g) { g.rainbowSpeed = v; });
                        }));
                    addRow(makeSliderRow(tx("Variedad", "Spread"), 0.f, 180.f, cfg.rainbowSpread,
                        ValueFmt::Int, [set](float v) {
                            set([&](PaimonIconConfig& g) { g.rainbowSpread = v; });
                        }));
                    break;
                case ColorMode::Gradient:
                    addRow(makeColorRow(tx("Color inicial", "Start Color"), cfg.gradientStart, [set](ccColor3B c) {
                        set([&](PaimonIconConfig& g) { g.gradientStart = c; });
                    }));
                    addRow(makeColorRow(tx("Color final", "End Color"), cfg.gradientEnd, [set](ccColor3B c) {
                        set([&](PaimonIconConfig& g) { g.gradientEnd = c; });
                    }));
                    break;
                case ColorMode::RandomStable:
                    addRow(makeCycleRow(tx("Paleta", "Palette"),
                        {tx("Vibrante", "Vibrant"), tx("Pastel", "Pastel"), tx("Neon", "Neon"), tx("Tierra", "Earth")},
                        static_cast<int>(cfg.randomPalette), [set](int i) {
                            set([&](PaimonIconConfig& g) {
                                g.randomPalette = static_cast<RandomPalette>(i);
                            });
                        }));
                    break;
                case ColorMode::Monochrome:
                    addRow(makeColorRow(tx("Color base", "Base Color"), cfg.monochromeBase, [set](ccColor3B c) {
                        set([&](PaimonIconConfig& g) { g.monochromeBase = c; });
                    }));
                    break;
            }
            break;
        }
        case Tab::Locks: {
            bool showUnobtainable = true;
            switch (cfg.lockStyle) {
                case LockStyle::Default:
                case LockStyle::HideBoth:
                    addHint(tx("Este estilo no tiene opciones extra.", "This style has no extra options."));
                    showUnobtainable = false;
                    break;
                case LockStyle::ShowDimmed:
                    addRow(makeSliderRow(tx("Opacidad", "Opacity"), 0.f, 255.f, static_cast<float>(cfg.dimOpacity),
                        ValueFmt::Percent255, [set](float v) {
                            set([&](PaimonIconConfig& g) { g.dimOpacity = static_cast<int>(v); });
                        }));
                    break;
                case LockStyle::TintedLock:
                    addRow(makeColorRow(tx("Color del candado", "Lock Color"), cfg.lockTint, [set](ccColor3B c) {
                        set([&](PaimonIconConfig& g) { g.lockTint = c; });
                    }));
                    break;
                case LockStyle::Silhouette:
                    addRow(makeColorRow(tx("Color de la silueta", "Silhouette Color"), cfg.silhouetteColor, [set](ccColor3B c) {
                        set([&](PaimonIconConfig& g) { g.silhouetteColor = c; });
                    }));
                    break;
            }
            if (showUnobtainable) {
                addRow(makeToggleRow(tx("Oscurecer imposibles", "Dim unobtainable"), cfg.dimUnobtainable, [set](bool v) {
                    set([&](PaimonIconConfig& g) { g.dimUnobtainable = v; });
                }));
                addRow(makeSliderRow(tx("Opacidad imposibles", "Unobtainable opacity"), 0.f, 255.f,
                    static_cast<float>(cfg.unobtainableOpacity),
                    ValueFmt::Percent255, [set](float v) {
                        set([&](PaimonIconConfig& g) { g.unobtainableOpacity = static_cast<int>(v); });
                    }));
            }
            break;
        }
        case Tab::Areas: {
            addRow(makeToggleRow(tx("Garage (kit de iconos)", "Garage (icon kit)"), cfg.apply.kit, [set](bool v) {
                set([&](PaimonIconConfig& g) { g.apply.kit = v; });
            }));
            addRow(makeToggleRow(tx("Tiendas", "Shops"), cfg.apply.shops, [set](bool v) {
                set([&](PaimonIconConfig& g) { g.apply.shops = v; });
            }));
            break;
        }
    }
}

void PaimonIconsConfigPopup::refreshPreview(float) {
    auto& store = IconConfigStore::get();
    bool const enabled = store.isFeatureEnabled();
    if (m_disabledLabel) m_disabledLabel->setVisible(!enabled);

    auto const& cfg = store.config();
    auto& svc = IconColorService::get();

    int totalColored = 0;
    for (auto const& s : m_slots) {
        if (s.role == SlotRole::Colored) ++totalColored;
    }
    totalColored = std::max(1, totalColored);

    for (auto& slot : m_slots) {
        auto* sp = slot.player;
        if (!sp) continue;

        sp->setVisible(true);
        IconLockStyler::fadeAllParts(sp, 255);
        if (slot.lock) slot.lock->setVisible(false);

        if (slot.role == SlotRole::Colored) {
            if (!enabled) {
                sp->setColors(kVanilla1, kVanilla2);
                sp->disableGlowOutline();
                continue;
            }
            IconDescriptor desc;
            desc.unlockTypeRaw = static_cast<int>(UnlockType::Cube);
            desc.iconID        = slot.iconID;
            desc.displayIndex  = slot.displayIndex;
            desc.totalCount    = totalColored;
            auto t = svc.resolve(desc);
            sp->setColors(t.primary, t.secondary);
            if (t.hasGlow) sp->setGlowOutline(t.glow);
            else           sp->disableGlowOutline();
            continue;
        }

        // locked samples mirror iconlockstyler on plain preview nodes.
        sp->setColors(kVanilla1, kVanilla2);
        sp->disableGlowOutline();
        bool const unob = slot.role == SlotRole::Unobtainable && cfg.dimUnobtainable;
        LockStyle const style = enabled ? cfg.lockStyle : LockStyle::Default;

        switch (style) {
            case LockStyle::Default:
                IconLockStyler::fadeAllParts(sp, 120);
                if (slot.lock) {
                    slot.lock->setVisible(true);
                    slot.lock->setColor({255, 255, 255});
                }
                break;
            case LockStyle::ShowDimmed:
                IconLockStyler::fadeAllParts(sp, static_cast<unsigned char>(std::clamp(
                    unob ? cfg.unobtainableOpacity : cfg.dimOpacity, 0, 255)));
                if (unob) IconLockStyler::tintAllParts(sp, cfg.unobtainableTint);
                break;
            case LockStyle::TintedLock:
                sp->setVisible(false);
                if (slot.lock) {
                    slot.lock->setVisible(true);
                    slot.lock->setColor(unob ? cfg.unobtainableTint : cfg.lockTint);
                }
                break;
            case LockStyle::Silhouette:
                IconLockStyler::fadeAllParts(sp, 230);
                IconLockStyler::tintAllParts(sp, unob ? cfg.unobtainableTint : cfg.silhouetteColor);
                break;
            case LockStyle::HideBoth:
                sp->setVisible(false);
                break;
        }
    }
}

}
