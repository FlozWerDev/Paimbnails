#include "CaptureMenuPopup.hpp"
#include "CaptureOverlay.hpp"
#include "../../keybinds/ui/ManagerCutPopup.hpp"
#include "../../volume-scroll/ui/ExtendedKeybindEditPopup.hpp"
#include "../../volume-scroll/ui/ScrollKeybindsPopup.hpp"
#include "../../quick-hub/services/QuickHubManager.hpp"
#include "../../quick-hub/ui/RadialConfigPopup.hpp"
#include "../../menu-physics/services/MenuPhysicsManager.hpp"
#include "../../smooth-scroll/ui/SmoothScrollConfigPopup.hpp"
#include "../../../utils/ActivePauseLayer.hpp"
#include "../../../utils/ExtendedKeybind.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../blur/PopupBlurService.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include "../../../ui/PaimonUI.hpp"

using namespace cocos2d;
using namespace geode::prelude;
using paimon::quickhub::QuickHubManager;
using paimon::loc::tx;

namespace {
constexpr float kPopupW   = 368.f;
constexpr float kPopupH   = 212.f;

std::optional<Keybind> currentCaptureMenuKeyboardBind() {
    auto* mod = Mod::get();
    if (!mod || !mod->hasSetting("capture-menu-keybind")) return std::nullopt;
    auto setting = cast::typeinfo_pointer_cast<KeybindSettingV3>(mod->getSetting("capture-menu-keybind"));
    if (!setting) return std::nullopt;
    auto const& binds = setting->getValue();
    if (binds.empty()) return std::nullopt;
    return binds.front();
}

void writeCaptureMenuKeyboardBind(std::optional<Keybind> kb) {
    auto* mod = Mod::get();
    if (!mod || !mod->hasSetting("capture-menu-keybind")) return;
    auto setting = cast::typeinfo_pointer_cast<KeybindSettingV3>(mod->getSetting("capture-menu-keybind"));
    if (!setting) return;
    std::vector<Keybind> out;
    if (kb.has_value() && (kb->key != KEY_None || kb->modifiers != KeyboardModifier::None)) {
        out.push_back(*kb);
    }
    setting->setValue(out);
}

std::string captureMenuTriggerDisplay() {
    auto kb = currentCaptureMenuKeyboardBind();
    auto ext = paimon::keybinds::loadExtendedKeybind("capture-menu-keybind");
    std::string text;
    if (kb.has_value() && (kb->key != KEY_None || kb->modifiers != KeyboardModifier::None)) {
        text = paimon::keybinds::formatKeyboardKeybind(*kb);
    }
    if (!ext.isEmpty()) {
        if (!text.empty()) text += " / ";
        text += ext.toDisplayString();
    }
    if (!text.empty()) return text;
    auto* mod = Mod::get();
    if (mod && mod->hasSetting("capture-menu-rightclick")
        && mod->getSettingValue<bool>("capture-menu-rightclick")) {
        return tx("Clic Derecho", "Right Click");
    }
    return tx("Sin boton", "No button");
}

// flag for popups opened from this menu: only those block right-click toggle.
std::string const& captureChildFlag() {
    static const std::string flag = Mod::get()->getID() + "/capture-menu-child";
    return flag;
}

void markCaptureChild(CCNode* node) {
    if (node) node->setUserFlag(captureChildFlag(), true);
}

ButtonSprite* makeHoldCtrlButtonSprite(bool enabled) {
    char const* bg = enabled ? "GJ_button_01.png" : "GJ_button_06.png";
    auto* spr = ButtonSprite::create(
        "Hold", 72, true, "bigFont.fnt", bg, 18.f, 0.40f);
    return spr;
}
} // namespace

CaptureMenuPopup* CaptureMenuPopup::s_instance = nullptr;

void CaptureMenuPopup::toggle() {
    // only this menu's child popups block right-click toggle.
    if (auto* scene = CCDirector::get()->getRunningScene()) {
        for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
            auto* alert = typeinfo_cast<FLAlertLayer*>(child);
            if (alert && alert != s_instance && alert->isVisible()
                && alert->getUserFlag(captureChildFlag())) return;
        }
    }
    if (s_instance) {
        s_instance->onClose(nullptr);
        return;
    }
    if (auto* popup = CaptureMenuPopup::create()) {
        popup->show();
    }
}

CaptureMenuPopup* CaptureMenuPopup::create() {
    auto* ret = new CaptureMenuPopup();
    if (ret && ret->initContents()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CaptureMenuPopup::initContents() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    s_instance = this;

    this->setTitle(tx("Captura de Pantalla", "Screenshot"));
#if defined(GEODE_IS_DESKTOP)
    this->addInfoButton(tx("Captura de Pantalla", "Screenshot"),
        tx(
            "<cg>Capturar</c> toma una foto del nivel. <cy>Atajos</c> configura las teclas.\n"
            "<co>Hold</c> abre Quick Hub al mantener el boton elegido. "
            "El engranaje permite cambiar el boton y la duracion.\n"
            "<cr>Invertir Inputs</c>: clic derecho pasa a ser saltar.",
            "<cg>Capture</c> takes a screenshot of the level. <cy>Shortcuts</c> configures keybinds.\n"
            "<co>Hold</c> opens Quick Hub by holding the chosen button. "
            "The gear lets you change the button and hold duration.\n"
            "<cr>Invert Inputs</c>: right click becomes jump."
        ));
#else
    this->addInfoButton(tx("Captura de Pantalla", "Screenshot"),
        tx(
            "<cg>Capturar</c> toma una foto del nivel. <cy>Atajos</c> abre Manager Cut para ver y editar gestos.\n"
            "<co>Hold</c> abre Quick Hub con un gesto tactil configurado. "
            "El engranaje permite cambiar opciones de Quick Hub y la duracion.",
            "<cg>Capture</c> takes a screenshot of the level. <cy>Shortcuts</c> opens Manager Cut to view and edit gestures.\n"
            "<co>Hold</c> opens Quick Hub with a configured touch gesture. "
            "The gear lets you change Quick Hub options and duration."
        ));
#endif

    auto content = m_mainLayer->getContentSize();

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(menu);

    const float panelTop = content.height - 34.f;
    const float panelBot = 14.f;
    const float panelH = panelTop - panelBot;
    const float gap = 10.f;
    const float sideMargin = 12.f;
    const float leftW = 150.f;
    const float rightW = content.width - sideMargin * 2 - leftW - gap;

    auto* actionPanel = paimon::ui::makePanel({leftW, panelH}, tx("Captura", "Capture"));
    actionPanel->setPosition({sideMargin, panelBot});
    m_mainLayer->addChild(actionPanel);

    auto* optionsPanel = paimon::ui::makePanel({rightW, panelH}, tx("Opciones", "Options"));
    optionsPanel->setPosition({sideMargin + leftW + gap, panelBot});
    m_mainLayer->addChild(optionsPanel);

    const float leftCX = sideMargin + leftW * 0.5f;

    auto* captureBtnSpr = ButtonSprite::create(tx("Capturar", "Capture"), "goldFont.fnt", "GJ_button_01.png", .65f);
    auto* captureBtn = CCMenuItemSpriteExtra::create(
        captureBtnSpr, this, menu_selector(CaptureMenuPopup::onCapture)
    );
    captureBtn->setPosition({leftCX, panelBot + panelH - 46.f});
    menu->addChild(captureBtn);

    auto* shortcutsBtnSpr = ButtonSprite::create(tx("Atajos", "Shortcuts"), "bigFont.fnt", "GJ_button_04.png", .52f);
    auto* shortcutsBtn = CCMenuItemSpriteExtra::create(
        shortcutsBtnSpr, this, menu_selector(CaptureMenuPopup::onOpenShortcuts)
    );
    shortcutsBtn->setPosition({leftCX, panelBot + panelH - 80.f});
    menu->addChild(shortcutsBtn);

    bool const holdCtrlOn = QuickHubManager::isHoldCtrlEnabled();
    m_holdCtrlBtnSpr = makeHoldCtrlButtonSprite(holdCtrlOn);
    auto* holdCtrlBtn = CCMenuItemSpriteExtra::create(
        m_holdCtrlBtnSpr, this, menu_selector(CaptureMenuPopup::onToggleHoldCtrl)
    );
    holdCtrlBtn->setPosition({leftCX, panelBot + panelH - 112.f});
    menu->addChild(holdCtrlBtn);

    auto* holdSettings = paimon::ui::makeFrameButton("GJ_optionsBtn_001.png", .35f, [] {
        QuickHubManager::abortActiveHold();
        if (auto* popup = paimon::quickhub::RadialConfigPopup::create()) {
            markCaptureChild(popup);
            popup->show();
        }
    });
    holdSettings->setPosition({sideMargin + leftW - 14.f, panelBot + panelH - 112.f});
    menu->addChild(holdSettings);

    const float rowX0 = sideMargin + leftW + gap;
    const float toggleX = rowX0 + rightW - 20.f;
    const float labelX = rowX0 + 12.f;
    float rowY = panelBot + panelH - 38.f;
#if defined(GEODE_IS_DESKTOP)
    const float rowStep = 31.f;
#endif

    auto addLabel = [&](char const* text, float y) {
        auto* lbl = CCLabelBMFont::create(text, "bigFont.fnt");
        lbl->setAnchorPoint({0.f, .5f});
        lbl->setPosition({labelX, y});
        lbl->limitLabelWidth(rightW - 56.f, .34f, .1f);
        m_mainLayer->addChild(lbl);
    };

#if defined(GEODE_IS_DESKTOP)
    bool const invertOn = Mod::get()->getSavedValue<bool>("invert-mouse-inputs", false);
    auto* invOff = CCSprite::createWithSpriteFrameName("GJ_checkOff_001.png");
    auto* invOn  = CCSprite::createWithSpriteFrameName("GJ_checkOn_001.png");
    invOff->setScale(.6f);
    invOn->setScale(.6f);
    auto* invertToggle = CCMenuItemToggler::create(
        invOff, invOn, this, menu_selector(CaptureMenuPopup::onToggleInvert)
    );
    invertToggle->toggle(invertOn);
    invertToggle->setPosition({toggleX, rowY});
    menu->addChild(invertToggle);
    addLabel(tx("Invertir Inputs", "Invert Inputs"), rowY);
    rowY -= rowStep;
#endif

    bool const physicsOn = Mod::get()->getSettingValue<bool>("menu-physics-enable");
    auto* phyOff = CCSprite::createWithSpriteFrameName("GJ_checkOff_001.png");
    auto* phyOn  = CCSprite::createWithSpriteFrameName("GJ_checkOn_001.png");
    phyOff->setScale(.6f);
    phyOn->setScale(.6f);
    auto* physicsToggle = CCMenuItemToggler::create(
        phyOff, phyOn, this, menu_selector(CaptureMenuPopup::onTogglePhysics)
    );
    physicsToggle->toggle(physicsOn);
    physicsToggle->setPosition({toggleX, rowY});
    menu->addChild(physicsToggle);
    addLabel("Menu Physics", rowY);
#if defined(GEODE_IS_DESKTOP)
    rowY -= rowStep;

    bool const smoothOn = Mod::get()->hasSetting("smooth-scroll")
        && Mod::get()->getSettingValue<bool>("smooth-scroll");
    auto* smoothOff = CCSprite::createWithSpriteFrameName("GJ_checkOff_001.png");
    auto* smoothOnSpr = CCSprite::createWithSpriteFrameName("GJ_checkOn_001.png");
    smoothOff->setScale(.6f);
    smoothOnSpr->setScale(.6f);
    auto* smoothToggle = CCMenuItemToggler::create(
        smoothOff, smoothOnSpr, this, menu_selector(CaptureMenuPopup::onToggleSmoothScroll)
    );
    smoothToggle->toggle(smoothOn);
    smoothToggle->setPosition({toggleX, rowY});
    menu->addChild(smoothToggle);
    addLabel("Smooth Scroll", rowY);

    auto* gearSpr = CCSprite::createWithSpriteFrameName("GJ_optionsBtn_001.png");
    if (gearSpr) {
        gearSpr->setScale(0.38f);
        auto* gearBtn = CCMenuItemSpriteExtra::create(
            gearSpr, this, menu_selector(CaptureMenuPopup::onOpenSmoothScrollConfig));
        gearBtn->setPosition({toggleX - 26.f, rowY});
        menu->addChild(gearBtn);
    }

    rowY -= rowStep;
    addLabel(tx("Abrir Menu", "Open Menu"), rowY);
    if (auto* bindBtn = paimon::ui::makeButton(
            captureMenuTriggerDisplay().c_str(),
            [this] { this->onEditMenuBind(nullptr); },
            paimon::ui::Btn::Green,
            86.f,
            0.64f,
            "bigFont.fnt")) {
        m_menuBindBtnSpr = typeinfo_cast<ButtonSprite*>(bindBtn->getNormalImage());
        bindBtn->setPosition({rowX0 + rightW - 48.f, rowY});
        menu->addChild(bindBtn);
    }
#endif

    // opt-in to the mod's theme/animations/dynamic blur (dynamicpopuphook).
    paimon::markDynamicPopup(this);

    return true;
}

void CaptureMenuPopup::onExit() {
    geode::Popup::onExit();
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

void CaptureMenuPopup::onCapture(CCObject*) {
    if (paimon::isCaptureInProgress()) {
        PaimonNotify::show(
            Localization::get().getString("pause.capture_busy").c_str(),
            NotificationIcon::Info);
        return;
    }
    // hide popup and drop only its blur; underneath popups keep theirs for the shot.
    this->setVisible(false);
    paimon::popupblur::cleanup(this);
    CaptureOverlay::show();
    this->removeFromParent();
}

void CaptureMenuPopup::onOpenShortcuts(CCObject*) {
    // queue on main thread to avoid modifying scene during touch dispatch.
    geode::Loader::get()->queueInMainThread([]() {
        if (auto* popup = paimon::keybinds::ManagerCutPopup::create()) {
            markCaptureChild(popup);
            popup->show();
        }
    });
    this->onClose(nullptr);
}

void CaptureMenuPopup::onToggleInvert(CCObject*) {
    bool const now = !Mod::get()->getSavedValue<bool>("invert-mouse-inputs", false);
    Mod::get()->setSavedValue<bool>("invert-mouse-inputs", now);
    PaimonNotify::show(
        now ? tx("Inputs invertidos: clic derecho = saltar", "Inputs inverted: right click = jump")
            : tx("Inputs normales restaurados", "Normal inputs restored"),
        NotificationIcon::Info
    );
}

void CaptureMenuPopup::onTogglePhysics(CCObject*) {
    bool const now = !Mod::get()->getSettingValue<bool>("menu-physics-enable");
    Mod::get()->setSettingValue<bool>("menu-physics-enable", now);
    // apply live to scene visible after this popup closes.
    if (now) {
        paimon::menuphysics::MenuPhysicsManager::get().applyToCurrentScene();
    } else {
        paimon::menuphysics::MenuPhysicsManager::get().clearFromCurrentScene();
    }
    PaimonNotify::show(
        now ? tx("Menu Physics activado", "Menu Physics enabled")
            : tx("Menu Physics desactivado", "Menu Physics disabled"),
        NotificationIcon::Info
    );
}

void CaptureMenuPopup::onToggleSmoothScroll(CCObject*) {
    if (!Mod::get()->hasSetting("smooth-scroll")) return;
    bool const now = !Mod::get()->getSettingValue<bool>("smooth-scroll");
    Mod::get()->setSettingValue<bool>("smooth-scroll", now);
    PaimonNotify::show(
        now ? tx("Smooth Scroll activado", "Smooth Scroll enabled")
            : tx("Smooth Scroll desactivado", "Smooth Scroll disabled"),
        NotificationIcon::Info
    );
}

void CaptureMenuPopup::onOpenSmoothScrollConfig(CCObject*) {
    geode::Loader::get()->queueInMainThread([]() {
        if (auto* popup = paimon::smoothscroll::SmoothScrollConfigPopup::create()) {
            markCaptureChild(popup);
            popup->show();
        }
    });
}

void CaptureMenuPopup::refreshHoldCtrlButton() {
    if (!m_holdCtrlBtnSpr) return;
    bool const enabled = QuickHubManager::isHoldCtrlEnabled();
    m_holdCtrlBtnSpr->updateBGImage(enabled ? "GJ_button_01.png" : "GJ_button_06.png");
}

void CaptureMenuPopup::refreshMenuBindButton() {
    if (!m_menuBindBtnSpr) return;
    auto const label = captureMenuTriggerDisplay();
    m_menuBindBtnSpr->setString(label.c_str());
    if (m_menuBindBtnSpr->m_label) {
        float const inner = std::max(8.f, m_menuBindBtnSpr->getContentSize().width - 14.f);
        m_menuBindBtnSpr->m_label->limitLabelWidth(inner, m_menuBindBtnSpr->m_scale, 0.1f);
    }
}

void CaptureMenuPopup::onEditMenuBind(CCObject*) {
    auto kb = currentCaptureMenuKeyboardBind();
    auto ext = paimon::keybinds::loadExtendedKeybind("capture-menu-keybind");
    auto* mod = Mod::get();
    if ((!kb.has_value() || (kb->key == KEY_None && kb->modifiers == KeyboardModifier::None))
        && ext.isEmpty()
        && mod && mod->hasSetting("capture-menu-rightclick")
        && mod->getSettingValue<bool>("capture-menu-rightclick")) {
        ext.kind = paimon::keybinds::ExtendedKind::Mouse;
        ext.button = paimon::keybinds::MouseButton::Right;
    }

    auto* popup = paimon::volscroll::ExtendedKeybindEditPopup::create(
        "capture-menu-keybind",
        tx("Abrir Menu de Captura", "Open Capture Menu"),
        kb,
        ext,
        /*allowScroll=*/true,
        [this](std::optional<Keybind> newKb, paimon::keybinds::ExtendedKeybind newExt) {
            writeCaptureMenuKeyboardBind(newKb);
            paimon::keybinds::saveExtendedKeybind("capture-menu-keybind", newExt);
            bool const hasAny = (newKb.has_value()
                && (newKb->key != KEY_None || newKb->modifiers != KeyboardModifier::None))
                || !newExt.isEmpty();
            if (auto* m = Mod::get(); m && m->hasSetting("capture-menu-rightclick")) {
                // Disable default right-click fallback whenever cleared or replaced by another bind
                bool const isExplicitRight = newExt.kind == paimon::keybinds::ExtendedKind::Mouse
                    && newExt.button == paimon::keybinds::MouseButton::Right
                    && newExt.modifiers.value == 0;
                m->setSettingValue<bool>("capture-menu-rightclick", hasAny && isExplicitRight);
            }
            if (s_instance == this) {
                this->refreshMenuBindButton();
            }
            PaimonNotify::show(
                fmt::format(fmt::runtime(tx("Menu de captura: {}", "Capture menu: {}")), captureMenuTriggerDisplay()).c_str(),
                NotificationIcon::Success);
        }
    );
    if (popup) {
        markCaptureChild(popup);
        popup->show();
    }
}

void CaptureMenuPopup::onToggleHoldCtrl(CCObject*) {
    bool const now = !QuickHubManager::isHoldCtrlEnabled();
    QuickHubManager::setHoldCtrlEnabled(now);
    refreshHoldCtrlButton();
    PaimonNotify::show(
        now ? tx("Hold activado (Quick Hub)", "Hold enabled (Quick Hub)")
            : tx("Hold desactivado", "Hold disabled"),
        NotificationIcon::Info
    );
}
