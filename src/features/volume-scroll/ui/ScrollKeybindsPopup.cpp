#include "ScrollKeybindsPopup.hpp"
#include "ExtendedKeybindEditPopup.hpp"

#include "../../../utils/ExtendedKeybind.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/utils/cocos.hpp>

#include <optional>

using namespace cocos2d;
using namespace geode::prelude;
using paimon::keybinds::ExtendedKeybind;
using paimon::keybinds::ExtendedKind;
using paimon::keybinds::loadExtendedKeybind;
using paimon::keybinds::saveExtendedKeybind;

namespace paimon::volscroll {

namespace {
    using paimon::loc::tx;
    constexpr float kPopupW    = 380.f;
    constexpr float kPopupH    = 260.f;
    constexpr float kScrollPad = 14.f;
    constexpr float kRowGap    = 3.f;
    constexpr float kHeaderH   = 20.f;
    constexpr float kRowH      = 28.f;
    constexpr float kBottomBarH = 30.f;

    constexpr char const* kMusicGameKey   = "volume-music-mod-game";
    constexpr char const* kSFXGameKey     = "volume-sfx-mod-game";
    constexpr char const* kMusicEditorKey = "volume-music-mod-editor";
    constexpr char const* kSFXEditorKey   = "volume-sfx-mod-editor";
    constexpr char const* kSystemGameKey   = "volume-system-mod-game";
    constexpr char const* kSystemEditorKey = "volume-system-mod-editor";

    constexpr char const* kVolumeKeys[] = {
        kMusicGameKey, kSFXGameKey, kMusicEditorKey, kSFXEditorKey,
        kSystemGameKey, kSystemEditorKey
    };

    bool isVolumeKey(std::string_view key) {
        for (auto const* k : kVolumeKeys) {
            if (key == k) return true;
        }
        return false;
    }

    std::optional<Keybind> getFirstKeyboardKeybind(char const* settingKey) {
        auto* mod = Mod::get();
        if (!mod || !mod->hasSetting(settingKey)) return std::nullopt;
        auto setting = cast::typeinfo_pointer_cast<KeybindSettingV3>(
            mod->getSetting(settingKey));
        if (!setting) return std::nullopt;
        auto const& binds = setting->getValue();
        if (binds.empty()) return std::nullopt;
        return binds.front();
    }

    void writeKeyboardKeybind(char const* settingKey, std::optional<Keybind> kb) {
        auto* mod = Mod::get();
        if (!mod || !mod->hasSetting(settingKey)) return;
        auto setting = cast::typeinfo_pointer_cast<KeybindSettingV3>(
            mod->getSetting(settingKey));
        if (!setting) return;

        std::vector<Keybind> newBinds;
        if (kb.has_value() &&
            (kb->key != KEY_None || kb->modifiers != KeyboardModifier::None))
        {
            newBinds.push_back(*kb);
        }
        setting->setValue(newBinds);
    }

    std::string buildBindingLabel(
        std::optional<Keybind> const& kb,
        ExtendedKeybind const& ext,
        bool appendScrollHint
    ) {
        std::string text;
        if (kb.has_value() &&
            (kb->key != KEY_None || kb->modifiers != KeyboardModifier::None))
        {
            // modifier-only binds must not read as "ctrl+unknown".
            text = paimon::keybinds::formatKeyboardKeybind(*kb);
        }
        if (!ext.isEmpty()) {
            if (!text.empty()) text += " / ";
            text += ext.toDisplayString();
        }
        if (text.empty()) return tx("(sin asignar)", "(unset)");
        // volume gestures read as "<bind> + scroll".
        if (appendScrollHint) {
            text += " + Scroll";
        }
        return text;
    }
}

ScrollKeybindsPopup* ScrollKeybindsPopup::create() {
    auto ret = new ScrollKeybindsPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ScrollKeybindsPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    this->setTitle(tx("Atajos de Teclado", "Keybinds"));
    this->addInfoButton(
        tx("Atajos de Teclado", "Keybinds"),
        tx("Cada fila muestra su asignacion actual. Pulsa <cg>Fijar</c> para cambiarla "
           "(tecla, mouse o scroll segun el atajo). <cr>Reset Volumen</c> restaura "
           "los atajos de volumen a su valor original.",
           "Each row shows its current binding. Click <cg>Set</c> to change it "
           "(key, mouse, or scroll depending on the bind). <cr>Reset Volume</c> restores "
           "the volume keybinds to their defaults."));

    auto winSize = m_mainLayer->getContentSize();

    auto resetSpr = paimon::ui::makeButtonSprite(
        tx("Reset Volumen", "Reset Volume"), paimon::ui::Btn::Red, 0.f, 0.7f, "bigFont.fnt");
    auto resetBtn = CCMenuItemSpriteExtra::create(
        resetSpr, this, menu_selector(ScrollKeybindsPopup::onResetVolumeDefaults));
    auto bottomMenu = CCMenu::create();
    bottomMenu->addChild(resetBtn);
    bottomMenu->setPosition({winSize.width / 2.f, 14.f});
    m_mainLayer->addChild(bottomMenu);

    float scrollX = kScrollPad;
    float scrollY = kBottomBarH;
    float scrollW = winSize.width - kScrollPad * 2.f;
    float scrollH = winSize.height - kBottomBarH - 38.f;

    auto bg = paimon::ui::makeInset({scrollW + 6.f, scrollH + 6.f}, 90);
    bg->setPosition({scrollX - 3.f, scrollY - 3.f});
    m_mainLayer->addChild(bg, 0);

    m_scrollLayer = ScrollLayer::create({scrollW, scrollH});
    if (m_scrollLayer) m_scrollLayer->setAnchorPoint({0.f, 0.f});
    m_scrollLayer->setPosition({scrollX, scrollY});
    m_mainLayer->addChild(m_scrollLayer, 1);

    auto* content = m_scrollLayer->m_contentLayer;

    std::vector<CCNode*> rows;
    auto addRow = [&](CCNode* n) { if (n) rows.push_back(n); };

    addRow(makeSectionHeader(tx("Scroll de Volumen - Juego", "Volume Scroll - Game"), scrollW));
    addRow(makeKeybindRow(kMusicGameKey,   tx("Volumen de Musica", "Music Volume"),         scrollW, /*allowscroll=*/false));
    addRow(makeKeybindRow(kSFXGameKey,     tx("Volumen de SFX", "SFX Volume"),              scrollW, /*allowscroll=*/false));
    addRow(makeKeybindRow(kSystemGameKey,  tx("Volumen Sistema/Juego", "System/Game Volume"), scrollW, /*allowscroll=*/false));

    addRow(makeSectionHeader(tx("Scroll de Volumen - Editor", "Volume Scroll - Editor"), scrollW));
    addRow(makeKeybindRow(kMusicEditorKey, tx("Volumen de Musica", "Music Volume"),         scrollW, /*allowscroll=*/false));
    addRow(makeKeybindRow(kSFXEditorKey,   tx("Volumen de SFX", "SFX Volume"),              scrollW, /*allowscroll=*/false));
    addRow(makeKeybindRow(kSystemEditorKey,tx("Volumen Sistema/Juego", "System/Game Volume"), scrollW, /*allowscroll=*/false));

#if defined(GEODE_IS_MOBILE)
    // no wheel on touch screens; the three-finger drag replaces it.
    {
        auto hintRow = CCNode::create();
        hintRow->setAnchorPoint({0.f, 0.f});
        hintRow->setContentSize({scrollW, kRowH});
        auto hintBg = CCLayerColor::create({255, 255, 255, 12});
        hintBg->setContentSize({scrollW - 6.f, kRowH - 4.f});
        hintBg->setPosition({3.f, 2.f});
        hintRow->addChild(hintBg, 0);
        auto hint = CCLabelBMFont::create(
            tx("En tactil: arrastra con 3 dedos (vertical = musica, horizontal = SFX)",
               "On touch: drag with 3 fingers (vertical = music, horizontal = SFX)"),
            "chatFont.fnt");
        hint->setScale(0.42f);
        hint->setAnchorPoint({0.5f, 0.5f});
        hint->setPosition({scrollW / 2.f, kRowH / 2.f});
        hint->limitLabelWidth(scrollW - 16.f, 0.42f, 0.2f);
        hintRow->addChild(hint, 1);
        addRow(hintRow);
    }
#endif

    addRow(makeSectionHeader(tx("Captura", "Capture"), scrollW));
    addRow(makeKeybindRow("capture-keybind", tx("Capturar", "Capture"), scrollW, /*allowscroll=*/true));
    addRow(makeKeybindRow("capture-menu-keybind", tx("Abrir Menu Captura", "Open Capture Menu"), scrollW, /*allowscroll=*/true));
    addRow(makeKeybindRow("feedback-keybind", "Paimon Feedback", scrollW, /*allowscroll=*/true));

    addRow(makeSectionHeader(tx("Zoom en Pausa", "Pause Zoom"), scrollW));
    addRow(makeKeybindRow("zoom-in-keybind",          tx("Acercar", "Zoom In"),         scrollW, true));
    addRow(makeKeybindRow("zoom-out-keybind",         tx("Alejar", "Zoom Out"),         scrollW, true));
    addRow(makeKeybindRow("zoom-reset-keybind",       tx("Reiniciar Zoom", "Zoom Reset"), scrollW, true));
    addRow(makeKeybindRow("zoom-toggle-menu-keybind", tx("Alternar Menu", "Toggle Menu"), scrollW, true));

    addRow(makeSectionHeader(tx("General", "General"), scrollW));
    addRow(makeKeybindRow("settings-panel-keybind",   tx("Panel de Ajustes", "Settings Panel"), scrollW, true));
    addRow(makeKeybindRow("status-dock-keybind",      tx("Control Rapido", "Quick Control"),    scrollW, true));
    addRow(makeKeybindRow("main-menu-layout-keybind", tx("Editor de Layout", "Layout Editor"),  scrollW, true));
    addRow(makeKeybindRow("level-search-enter",       tx("Busqueda Rapida", "Quick Search"),    scrollW, true));

    float totalH = 0.f;
    for (auto* r : rows) {
        totalH += r->getContentSize().height + kRowGap;
    }
    if (totalH < scrollH) totalH = scrollH;

    content->setContentSize({scrollW, totalH});

    float y = totalH;
    for (auto* r : rows) {
        float h = r->getContentSize().height;
        r->setAnchorPoint({0.f, 0.f});
        r->setPosition({0.f, y - h});
        content->addChild(r);
        y -= (h + kRowGap);
    }

    m_scrollLayer->scrollToTop();

    return true;
}

CCNode* ScrollKeybindsPopup::makeSectionHeader(char const* title, float width) {
    auto row = CCNode::create();
    row->setContentSize({width, kHeaderH});
    row->setAnchorPoint({0.f, 0.f});

    auto sep = paimon::ui::makeDivider(width - 6.f, paimon::ui::palette::gold, 90);
    sep->setPosition({width / 2.f, kHeaderH - 1.f});
    row->addChild(sep);

    auto label = CCLabelBMFont::create(title, "goldFont.fnt");
    label->setScale(0.36f);
    label->setAnchorPoint({0.f, 0.5f});
    label->setPosition({6.f, kHeaderH / 2.f});
    row->addChild(label);

    return row;
}

CCNode* ScrollKeybindsPopup::makeKeybindRow(
    char const* settingKey,
    char const* displayName,
    float width,
    bool allowScroll
) {
    auto* mod = Mod::get();
    if (!mod || !mod->hasSetting(settingKey)) return nullptr;

    auto row = CCNode::create();
    row->setAnchorPoint({0.f, 0.f});
    row->setContentSize({width, kRowH});

    auto rowBg = CCLayerColor::create({255, 255, 255, 12});
    rowBg->setContentSize({width - 6.f, kRowH - 4.f});
    rowBg->setPosition({3.f, 2.f});
    row->addChild(rowBg, 0);

    auto nameLabel = CCLabelBMFont::create(displayName, "bigFont.fnt");
    nameLabel->setScale(0.38f);
    nameLabel->setAnchorPoint({0.f, 0.5f});
    nameLabel->setPosition({8.f, kRowH / 2.f});
    nameLabel->limitLabelWidth(width * 0.42f, 0.42f, 0.18f);
    row->addChild(nameLabel, 1);

    auto kb = getFirstKeyboardKeybind(settingKey);
    auto ext = loadExtendedKeybind(settingKey);
    bool const isVolumeRow = isVolumeKey(settingKey);
    auto bindingText = buildBindingLabel(kb, ext, /*appendscrollhint=*/isVolumeRow);

    auto bindingLabel = CCLabelBMFont::create(bindingText.c_str(), "chatFont.fnt");
    bindingLabel->setScale(0.48f);
    bindingLabel->setAnchorPoint({0.5f, 0.5f});
    bindingLabel->setPosition({width * 0.62f, kRowH / 2.f});
    bindingLabel->limitLabelWidth(width * 0.34f, 0.5f, 0.26f);
    row->addChild(bindingLabel, 1);

    auto setSpr = paimon::ui::makeButtonSprite(tx("Fijar", "Set"), paimon::ui::Btn::Cyan, 42.f, 0.45f, "bigFont.fnt");

    std::string keyCopy = settingKey;
    std::string nameCopy = displayName;

    auto setBtn = CCMenuItemExt::createSpriteExtra(
        setSpr,
        [this, keyCopy, nameCopy, allowScroll, bindingLabel](CCMenuItemSpriteExtra*) {
            this->openEditPopup(keyCopy, nameCopy, allowScroll, bindingLabel);
        }
    );

    auto btnMenu = CCMenu::create();
    btnMenu->addChild(setBtn);
    btnMenu->setContentSize({44.f, kRowH});
    btnMenu->setAnchorPoint({1.f, 0.5f});
    btnMenu->setPosition({width - 8.f, kRowH / 2.f});
    btnMenu->setLayout(RowLayout::create()->setAxisAlignment(AxisAlignment::End)->setDefaultScaleLimits(0.5f, 1.f));
    btnMenu->updateLayout();
    row->addChild(btnMenu, 1);

    // label + setting key for in-place refreshes.
    row->setUserObject("paimon-binding-label"_spr, bindingLabel);
    row->setUserObject("paimon-binding-key"_spr, CCString::create(settingKey));

    return row;
}

void ScrollKeybindsPopup::openEditPopup(
    std::string settingKey,
    std::string displayName,
    bool allowScroll,
    cocos2d::CCLabelBMFont* labelToRefresh
) {
    auto kb = getFirstKeyboardKeybind(settingKey.c_str());
    auto ext = loadExtendedKeybind(settingKey);

    auto labelRef = Ref<CCLabelBMFont>(labelToRefresh);

    auto popup = ExtendedKeybindEditPopup::create(
        settingKey,
        displayName,
        kb,
        ext,
        allowScroll,
        [settingKey, labelRef](
            std::optional<Keybind> newKb,
            ExtendedKeybind newExt
        ) {
            writeKeyboardKeybind(settingKey.c_str(), newKb);
            saveExtendedKeybind(settingKey, newExt);

            if (auto* l = labelRef.data()) {
                bool const isVolumeRow = isVolumeKey(settingKey);
                auto text = buildBindingLabel(newKb, newExt, /*appendscrollhint=*/isVolumeRow);
                l->setString(text.c_str());
            }
        }
    );

    if (popup) popup->show();
}

void ScrollKeybindsPopup::onResetVolumeDefaults(CCObject*) {
    auto* mod = Mod::get();

    // restore the four volume binds and clear their extended binds.
    for (auto const* key : kVolumeKeys) {
        if (!mod->hasSetting(key)) continue;
        auto setting = cast::typeinfo_pointer_cast<KeybindSettingV3>(
            mod->getSetting(key));
        if (setting) {
            setting->reset();
        }
        saveExtendedKeybind(key, ExtendedKeybind{});
    }

    // re-read every visible label from storage.
    if (m_scrollLayer && m_scrollLayer->m_contentLayer) {
        auto children = m_scrollLayer->m_contentLayer->getChildren();
        if (children) {
            for (int i = 0; i < static_cast<int>(children->count()); ++i) {
                auto* row = typeinfo_cast<CCNode*>(children->objectAtIndex(i));
                if (!row) continue;
                auto* label = typeinfo_cast<CCLabelBMFont*>(
                    row->getUserObject("paimon-binding-label"_spr));
                if (!label) continue;
                auto* keyObj = typeinfo_cast<CCString*>(
                    row->getUserObject("paimon-binding-key"_spr));
                if (!keyObj) continue;
                std::string settingKey = keyObj->getCString();
                auto kb = getFirstKeyboardKeybind(settingKey.c_str());
                auto ext = loadExtendedKeybind(settingKey);
                bool const isVolumeRow = isVolumeKey(settingKey);
                label->setString(buildBindingLabel(kb, ext, /*appendscrollhint=*/isVolumeRow).c_str());
            }
        }
    }

    Notification::create(tx("Atajos de volumen restablecidos", "Volume keybinds reset"), NotificationIcon::Success, 1.5f)->show();
}

}
