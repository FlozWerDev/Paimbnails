#include "SmoothScrollConfigPopup.hpp"
#include "../../../core/Settings.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../services/SmoothScrollController.hpp"

#include <fmt/format.h>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
namespace ss = paimon::settings::smoothscroll;
namespace kit = paimon::configkit;
using paimon::loc::tx;
}

namespace paimon::smoothscroll {

SmoothScrollConfigPopup* SmoothScrollConfigPopup::create() {
    auto* ret = new SmoothScrollConfigPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool SmoothScrollConfigPopup::init() {
    if (!PaimonPopup::init(420.f, 300.f)) return false;
    this->setTitle(tx("Scroll Suave", "Smooth Scroll"));
    this->addInfoButton(tx("Scroll Suave", "Smooth Scroll"),
        tx("Agrega <cy>inercia</c> al desplazar menus y al hacer zoom en el editor.\n"
           "<cg>Velocidad</c> controla cuanto avanza cada giro de rueda; "
           "<cg>Suavidad</c> cuanto tarda en frenar.",
           "Adds <cy>inertia</c> when scrolling menus and zooming in the editor.\n"
           "<cg>Speed</c> controls how far each wheel notch moves; "
           "<cg>Smoothness</c> controls how gradually it slows down."));
    paimon::markDynamicPopup(this);

    rebuild();

    auto* resetBtn = paimon::ui::makeButton(tx("Restaurar", "Reset"),
        [this] {
            (void)Mod::get()->setSavedValue<double>("smooth-scroll-sensitivity", ss::kSensitivityDefault);
            (void)Mod::get()->setSavedValue<double>("smooth-scroll-smoothness", ss::kSmoothnessDefault);
            (void)Mod::get()->setSavedValue<bool>("smooth-scroll-editor-zoom", true);
            (void)Mod::get()->setSavedValue<bool>("smooth-scroll-fix-editor", true);
            (void)Mod::get()->setSavedValue<double>(
                "smooth-scroll-editor-zoom-sensitivity", ss::kEditorZoomSensitivityDefault);
            (void)Mod::get()->setSavedValue<double>(
                "smooth-scroll-editor-zoom-smoothness", ss::kEditorZoomSmoothnessDefault);
            this->rebuild();
        }, paimon::ui::Btn::Red, 0.f, 0.6f);
    resetBtn->setPosition({m_mainLayer->getContentSize().width / 2.f, 20.f});
    m_buttonMenu->addChild(resetBtn);

    return true;
}

void SmoothScrollConfigPopup::scheduleRebuild() {
    // deferred a tick so the firing control isn't destroyed while the dispatcher uses it.
    Ref<SmoothScrollConfigPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (self && self->getParent()) self->rebuild();
    });
}

void SmoothScrollConfigPopup::rebuild() {
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }

    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 36.f - 38.f; // title top, button bottom
    float innerW = kit::cardInnerWidth(scrollW);

    auto fmtScrollSpeed = [](double v) {
        return fmt::format("{:.0f} px", v * paimon::smoothscroll::kBasePixelsPerNotch);
    };
    auto fmtZoomSpeed = [](double v) { return fmt::format("x{:.2f}", v); };
    auto fmtPlain = [](double v) { return fmt::format("{:.2f}", v); };

    auto* hero = kit::makeHeroToggle(scrollW,
        tx("Scroll suave", "Smooth Scroll"),
        tx("Desplaza los menus con inercia suave, como en el celular.",
           "Scrolls menus with smooth inertia, like on mobile."),
        ss::enabled(),
        [](bool v) { Mod::get()->setSettingValue<bool>("smooth-scroll", v); });

    auto* tabs = kit::makeTabBar(scrollW, {tx("Basico", "Basic"), tx("Avanzado", "Advanced")}, m_tab,
        [this](int i) {
            m_tab = i;
            scheduleRebuild();
        });

    auto* menusCard = kit::makeCard(scrollW, tx("En los menus", "In Menus"), {120, 210, 255}, {
        kit::makeSliderRow(innerW,
            tx("Velocidad", "Speed"),
            tx("Cuanto avanza cada giro de la rueda.", "How far each wheel notch scrolls."),
            ss::sensitivity(), ss::kSensitivityMin, ss::kSensitivityMax, fmtScrollSpeed,
            [](double v) { (void)Mod::get()->setSavedValue<double>("smooth-scroll-sensitivity", v); }),
        kit::makeSliderRow(innerW,
            tx("Suavidad", "Smoothness"),
            tx("Mas alto = frena mas lento y se siente mas fluido.",
               "Higher = slows down more gradually and feels smoother."),
            ss::smoothness(), ss::kSmoothnessMin, ss::kSmoothnessMax, fmtPlain,
            [](double v) { (void)Mod::get()->setSavedValue<double>("smooth-scroll-smoothness", v); }),
    });

    auto* editorCard = kit::makeCard(scrollW, tx("En el editor", "In Editor"), {130, 240, 170}, {
        kit::makeToggleRow(innerW,
            tx("Zoom suave", "Smooth Zoom"),
            tx("Anima el zoom del editor al usar la rueda.",
               "Animates editor zoom when scrolling the wheel."),
            ss::editorZoomEnabled(),
            [](bool v) { (void)Mod::get()->setSavedValue<bool>("smooth-scroll-editor-zoom", v); }),
        kit::makeSliderRow(innerW,
            tx("Velocidad del zoom", "Zoom Speed"),
            tx("Cuanto acerca o aleja cada giro.", "How much each notch zooms in or out."),
            ss::editorZoomSensitivity(), ss::kEditorZoomSensitivityMin, ss::kEditorZoomSensitivityMax, fmtZoomSpeed,
            [](double v) { (void)Mod::get()->setSavedValue<double>("smooth-scroll-editor-zoom-sensitivity", v); }),
        kit::makeSliderRow(innerW,
            tx("Suavidad del zoom", "Zoom Smoothness"),
            tx("Que tan gradual se siente el acercamiento.", "How gradual the zoom feels."),
            ss::editorZoomSmoothness(), ss::kEditorZoomSmoothnessMin, ss::kEditorZoomSmoothnessMax, fmtPlain,
            [](double v) { (void)Mod::get()->setSavedValue<double>("smooth-scroll-editor-zoom-smoothness", v); }),
        kit::makeToggleRow(innerW,
            tx("Frenar zoom al soltar Ctrl", "Stop zoom on Ctrl release"),
            tx("Corta la inercia del zoom apenas sueltas Ctrl.",
               "Stops zoom inertia as soon as you release Ctrl."),
            ss::fixEditorScroll(),
            [](bool v) { (void)Mod::get()->setSavedValue<bool>("smooth-scroll-fix-editor", v); }),
    });

    std::vector<CCNode*> items = {hero, tabs};
    if (m_tab == 0) {
        items.push_back(menusCard);
        items.push_back(kit::makeHint(scrollW,
            tx("En Avanzado: zoom suave y ajustes del editor de niveles.",
               "In Advanced: smooth zoom and level editor settings.")));
        editorCard->removeAllChildren();
    } else {
        items.push_back(editorCard);
        menusCard->removeAllChildren();
    }

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    m_scroll->setPosition({12.f, 38.f});
    m_mainLayer->addChild(m_scroll);
}

} // namespace paimon::smoothscroll
