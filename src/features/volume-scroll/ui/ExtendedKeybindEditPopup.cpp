#include "ExtendedKeybindEditPopup.hpp"

#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/Geode.hpp>

using namespace cocos2d;
using namespace geode::prelude;
using paimon::keybinds::ExtendedKeybind;
using paimon::keybinds::ExtendedKind;
using paimon::keybinds::MouseButton;

namespace paimon::volscroll {

namespace {
    using paimon::loc::tx;
    constexpr float kPopupW = 360.f;
    constexpr float kPopupH = 220.f;

    bool isModifierKey(enumKeyCodes k) {
        switch (k) {
            case KEY_Control: case KEY_LeftControl: case KEY_RightContol:
            case KEY_Shift:   case KEY_LeftShift:   case KEY_RightShift:
            case KEY_Alt:     case KEY_LeftMenu:    case KEY_RightMenu:
                return true;
            default:
                return false;
        }
    }
}

ExtendedKeybindEditPopup* ExtendedKeybindEditPopup::create(
    std::string settingKey,
    std::string title,
    std::optional<Keybind> currentKeyboard,
    ExtendedKeybind currentExtended,
    bool allowScroll,
    SaveCallback onSave
) {
    auto ret = new ExtendedKeybindEditPopup();
    if (ret && ret->init(
        std::move(settingKey),
        std::move(title),
        std::move(currentKeyboard),
        std::move(currentExtended),
        allowScroll,
        std::move(onSave)
    )) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ExtendedKeybindEditPopup::init(
    std::string,
    std::string title,
    std::optional<Keybind> currentKeyboard,
    ExtendedKeybind currentExtended,
    bool allowScroll,
    SaveCallback onSave
) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    m_title = std::move(title);
    m_pendingKeyboard = std::move(currentKeyboard);
    m_pendingExtended = std::move(currentExtended);
    m_allowScroll = allowScroll;
    m_onSave = std::move(onSave);

    this->setTitle(m_title.c_str());
    this->addInfoButton(
        tx("Editar atajo", "Edit Keybind"),
        std::string(tx("Pulsa <cg>Grabar</c> y luego una tecla, boton del mouse",
                       "Click <cg>Record</c> and then press a key, mouse button"))
        + (m_allowScroll ? tx(" o <cy>scroll</c>", " or <cy>scroll</c>") : "")
        + tx(" para asignarlo. <cg>Guardar</c> aplica el cambio; "
             "<cr>Borrar</c> lo deja sin asignar.",
             " to bind it. <cg>Save</c> applies the change; "
             "<cr>Clear</c> leaves it unassigned."));
    m_noElasticity = true;

    auto winSize = m_mainLayer->getContentSize();

    CCSize const insetSize{winSize.width - 40.f, 70.f};
    auto inset = paimon::ui::makeInset(insetSize, 90);
    inset->setPosition({(winSize.width - insetSize.width) / 2.f, winSize.height / 2.f - 8.f});
    m_mainLayer->addChild(inset);

    m_displayLabel = CCLabelBMFont::create(tx("(ninguno)", "(none)"), "bigFont.fnt");
    m_displayLabel->setScale(0.6f);
    m_displayLabel->setAnchorPoint({0.5f, 0.5f});
    m_displayLabel->setPosition({winSize.width / 2.f, winSize.height / 2.f + 18.f});
    m_mainLayer->addChild(m_displayLabel);

    auto hintText = m_allowScroll
        ? tx("Pulsa 'Grabar' y luego una tecla, boton del mouse o scroll",
             "Click 'Record' then press a key, mouse button, or scroll")
        : tx("Pulsa 'Grabar' y luego una tecla o boton del mouse",
             "Click 'Record' then press a key or mouse button");
    m_hintLabel = paimon::ui::makeText(hintText, winSize.width - 56.f, 0.5f,
        paimon::ui::palette::muted, kCCTextAlignmentCenter);
    m_hintLabel->setAnchorPoint({0.5f, 0.5f});
    m_hintLabel->setPosition({winSize.width / 2.f, winSize.height / 2.f - 10.f});
    m_mainLayer->addChild(m_hintLabel);

    auto bottomMenu = CCMenu::create();
    bottomMenu->setContentSize({winSize.width - 30.f, 36.f});

    auto clearSpr = paimon::ui::makeButtonSprite(tx("Borrar", "Clear"), paimon::ui::Btn::Red, 0.f, 0.6f);
    auto clearBtn = CCMenuItemSpriteExtra::create(
        clearSpr, this, menu_selector(ExtendedKeybindEditPopup::onClear)
    );
    bottomMenu->addChild(clearBtn);

    auto recordSpr = ButtonSprite::create(tx("Grabar", "Record"), "bigFont.fnt", "GJ_button_03.png", 0.6f);
    m_recordButton = CCMenuItemSpriteExtra::create(
        recordSpr, this, menu_selector(ExtendedKeybindEditPopup::onRecord)
    );
    bottomMenu->addChild(m_recordButton);

    auto saveSpr = paimon::ui::makeButtonSprite(tx("Guardar", "Save"), paimon::ui::Btn::Green, 0.f, 0.6f);
    auto saveBtn = CCMenuItemSpriteExtra::create(
        saveSpr, this, menu_selector(ExtendedKeybindEditPopup::onSave)
    );
    bottomMenu->addChild(saveBtn);

    bottomMenu->setLayout(RowLayout::create()->setGap(10.f));
    bottomMenu->setPosition({winSize.width / 2.f, 26.f});
    m_mainLayer->addChild(bottomMenu);

    this->refreshDisplay();

    return true;
}

void ExtendedKeybindEditPopup::onExit() {
    if (m_isRecording) {
        exitRecordingMode();
    }
    Popup::onExit();
}

void ExtendedKeybindEditPopup::refreshDisplay() {
    if (!m_displayLabel) return;

    std::string text;
    if (m_pendingKeyboard.has_value() &&
        (m_pendingKeyboard->key != KEY_None || m_pendingKeyboard->modifiers != KeyboardModifier::None))
    {
        // modifier-only binds read as "ctrl", not "ctrl+unknown".
        text = paimon::keybinds::formatKeyboardKeybind(*m_pendingKeyboard);
    }
    if (!m_pendingExtended.isEmpty()) {
        if (!text.empty()) text += " / ";
        text += m_pendingExtended.toDisplayString();
    }
    if (text.empty()) text = tx("(ninguno)", "(none)");

    m_displayLabel->setString(text.c_str());
    m_displayLabel->limitLabelWidth(kPopupW - 40.f, 0.7f, 0.2f);

    if (m_hintLabel) {
        if (m_isRecording) {
            m_hintLabel->setString(tx("Pulsa una tecla, boton o haz scroll...", "Press a key, click a button, or scroll..."));
        } else {
            auto def = m_allowScroll
                ? tx("Pulsa 'Grabar' y luego una tecla, boton del mouse o scroll",
                     "Click 'Record' then press a key, mouse button, or scroll")
                : tx("Pulsa 'Grabar' y luego una tecla o boton del mouse",
                     "Click 'Record' then press a key or mouse button");
            m_hintLabel->setString(def);
        }
    }
}

void ExtendedKeybindEditPopup::onRecord(CCObject*) {
    if (m_isRecording) {
        exitRecordingMode();
    } else {
        enterRecordingMode();
    }
    this->refreshDisplay();
}

void ExtendedKeybindEditPopup::onClear(CCObject*) {
    m_pendingKeyboard.reset();
    m_pendingExtended = ExtendedKeybind{};
    this->refreshDisplay();
}

void ExtendedKeybindEditPopup::onSave(CCObject*) {
    if (m_isRecording) exitRecordingMode();
    if (m_onSave) {
        m_onSave(m_pendingKeyboard, m_pendingExtended);
    }
    this->onClose(nullptr);
}

    // single active recorder, owned by recording mode.
namespace {
    ExtendedKeybindEditPopup* g_activeRecorder = nullptr;
}

    // installed once; dormant without a recorder.
$execute {
    KeyboardInputEvent().listen(+[](KeyboardInputData& data) {
        if (g_activeRecorder == nullptr) return false;
        if (!g_activeRecorder->isRecording()) return false;
        if (data.action != KeyboardInputData::Action::Press) return false;
        g_activeRecorder->captureKeyboard(data.key, data.modifiers);
        return true;
    }).leak();

    MouseInputEvent().listen(+[](MouseInputData& data) {
        if (g_activeRecorder == nullptr) return false;
        if (!g_activeRecorder->isRecording()) return false;
        if (data.action != MouseInputData::Action::Press) return false;
        MouseButton btn;
        switch (data.button) {
            case MouseInputData::Button::Left:    btn = MouseButton::Left;    break;
            case MouseInputData::Button::Right:   btn = MouseButton::Right;   break;
            case MouseInputData::Button::Middle:  btn = MouseButton::Middle;  break;
            case MouseInputData::Button::Button4: btn = MouseButton::Button4; break;
            case MouseInputData::Button::Button5: btn = MouseButton::Button5; break;
            default: return false;
        }
        g_activeRecorder->captureMouse(btn, data.modifiers);
        return true;
    }).leak();
}

void ExtendedKeybindEditPopup::enterRecordingMode() {
    if (g_activeRecorder && g_activeRecorder != this) {
        g_activeRecorder->exitRecordingMode();
    }
    g_activeRecorder = this;
    m_isRecording = true;
    paimon::keybinds::setRecordingKeybind(true);
    this->updateRecordButtonAppearance();

    // the hook forwards scroll here before applying it.
    if (m_allowScroll) {
        paimon::keybinds::setScrollCaptor(
            [this](double y, KeyboardModifier mods) -> bool {
                if (!m_isRecording) return false;
                bool up = (y > 0.0);
                this->captureScroll(up, mods);
    return true;
            }
        );
    }
}

void ExtendedKeybindEditPopup::exitRecordingMode() {
    m_isRecording = false;
    paimon::keybinds::setScrollCaptor(nullptr);
    if (g_activeRecorder == this) {
        g_activeRecorder = nullptr;
        paimon::keybinds::setRecordingKeybind(false);
    }
    this->updateRecordButtonAppearance();
}

void ExtendedKeybindEditPopup::updateRecordButtonAppearance() {
    if (!m_recordButton) return;

    char const* asset = m_isRecording ? "GJ_button_02.png" : "GJ_button_03.png";
    char const* label = m_isRecording ? tx("Grabando", "Recording") : tx("Grabar", "Record");

    auto* newSpr = ButtonSprite::create(label, "bigFont.fnt", asset, 0.6f);
    if (!newSpr) return;
    m_recordButton->setNormalImage(newSpr);

    // reflow the parent menu; the label changes size.
    if (auto* parent = m_recordButton->getParent()) {
        if (parent->getLayout()) {
            parent->updateLayout();
        }
    }
}

bool ExtendedKeybindEditPopup::captureKeyboard(enumKeyCodes key, KeyboardModifier mods) {
    if (key == KEY_Escape) {
        // escape exits recording; pending edits survive until save.
        exitRecordingMode();
        this->refreshDisplay();
        return true;
    }

    Keybind kb;
    if (isModifierKey(key)) {
        kb.key = KEY_None;
        kb.modifiers = mods;
        if (kb.modifiers == KeyboardModifier::None) {
            // recover the modifier when the event omitted its flags.
            if (key == KEY_Control || key == KEY_LeftControl || key == KEY_RightContol) {
                kb.modifiers = KeyboardModifier(KeyboardModifier::Control);
            } else if (key == KEY_Shift || key == KEY_LeftShift || key == KEY_RightShift) {
                kb.modifiers = KeyboardModifier(KeyboardModifier::Shift);
            } else if (key == KEY_Alt || key == KEY_LeftMenu || key == KEY_RightMenu) {
                kb.modifiers = KeyboardModifier(KeyboardModifier::Alt);
            }
        }
    } else {
        kb.key = key;
        kb.modifiers = mods;
    }

    if (kb.key == KEY_None && kb.modifiers == KeyboardModifier::None) {
        return false;
    }

    m_pendingKeyboard = kb;
    m_pendingExtended = ExtendedKeybind{};
    exitRecordingMode();
    this->refreshDisplay();
    return true;
}

bool ExtendedKeybindEditPopup::captureMouse(MouseButton btn, KeyboardModifier mods) {
    ExtendedKeybind ext;
    ext.kind = ExtendedKind::Mouse;
    ext.button = btn;
    ext.modifiers = mods;

    m_pendingExtended = ext;
    m_pendingKeyboard.reset();
    exitRecordingMode();
    this->refreshDisplay();
    return true;
}

bool ExtendedKeybindEditPopup::captureScroll(bool up, KeyboardModifier mods) {
    if (!m_allowScroll) return false;

    ExtendedKeybind ext;
    ext.kind = up ? ExtendedKind::ScrollUp : ExtendedKind::ScrollDown;
    ext.modifiers = mods;

    m_pendingExtended = ext;
    m_pendingKeyboard.reset();
    exitRecordingMode();
    this->refreshDisplay();
    return true;
}

}
