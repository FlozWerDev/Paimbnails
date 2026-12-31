#include "GameplayPerformancePopup.hpp"

#include "../GameplayPerformance.hpp"
#include "../../engine-optimizer/EngineOptimizer.hpp"
#include "../../frame-interp/ui/FrameInterpPopup.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <fmt/format.h>

#include <array>

using namespace geode::prelude;

namespace paimon::gameplayperf {

namespace {
constexpr float kPopupWidth = 480.f;
constexpr float kPopupHeight = 360.f;

constexpr std::array kOptions = {
    kNativeModeModuleId,
    kGlowModuleId,
    kBackgroundEffectsModuleId,
    kGameplayEffectsModuleId,
    kPlayerEffectsModuleId,
    kDynamicVolumeModuleId,
    kModVisualsModuleId,
    kAutoPreviewModuleId,
    kTransitionsModuleId,
    kBackgroundModuleId,
    kGroundModuleId,
    kDecorationModuleId,
    kGradientsModuleId,
    kShadersModuleId,
    kParticlesModuleId,
    kLevelEffectsModuleId,
};
constexpr size_t kSafeOptionCount = 9;

bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

char const* translated(char const* english, char const* spanish) {
    return isSpanish() ? spanish : english;
}

void addHeader(CCNode* parent, char const* text, CCPoint position, ccColor3B color) {
    auto* label = CCLabelBMFont::create(text, "goldFont.fnt");
    label->setAnchorPoint({0.f, 0.5f});
    label->setScale(0.48f);
    label->setColor(color);
    label->setPosition(position);
    parent->addChild(label);
}
}

GameplayPerformancePopup* GameplayPerformancePopup::create() {
    auto* ret = new GameplayPerformancePopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool GameplayPerformancePopup::init() {
    if (!PaimonPopup::init(kPopupWidth, kPopupHeight)) return false;
    paimon::markDynamicPopup(this);
    this->setID("gameplay-performance-popup"_spr);

    if (auto* module = modules::find(kModuleId)) {
        this->setTitle(modules::localizedName(*module), "goldFont.fnt", 0.75f);
    }

    this->addInfoButton(
        translated("Gameplay Performance", "Rendimiento del juego"),
        translated(
            "Turn things off to gain FPS. <cg>Safe optimizations</c> on the left keep the level looking the "
            "same; <co>visual cuts</c> on the right remove effects to go faster. Changes apply when you enter "
            "the next level.",
            "Apaga cosas para ganar FPS. Las <cg>optimizaciones seguras</c> de la izquierda no cambian como se "
            "ve el nivel; los <co>recortes visuales</c> de la derecha quitan efectos para ir mas rapido. "
            "Los cambios se aplican al entrar al siguiente nivel."
        )
    );

    // Featured banner: redesigned zero-loss GD Engine Optimizer linked to Frame Interpolation
    auto* heroInset = paimon::ui::makeInset({446.f, 44.f}, 115);
    heroInset->setPosition({16.f, 282.f});
    m_mainLayer->addChild(heroInset, -1);

    auto& eng = paimon::engineopt::EngineOptimizer::get();
    bool const engOn = eng.isEffectivelyEnabled();
    auto const snap = eng.telemetry();

    auto* heroTitle = CCLabelBMFont::create(
        translated(
            "GD Engine Optimizer (Zero Visual / Physics Loss)",
            "Optimizador de Motor GD (0% Perdida Visual / Fisicas)"
        ),
        "goldFont.fnt"
    );
    heroTitle->setAnchorPoint({0.f, 0.5f});
    heroTitle->setScale(0.46f);
    heroTitle->setColor({120, 255, 165});
    heroTitle->setPosition({26.f, 311.f});
    m_mainLayer->addChild(heroTitle);

    auto const statusText = isSpanish()
        ? fmt::format("Estado: {}  |  Hilos: {}  |  Vinculado a Interpolacion FPS",
                      engOn ? "ACTIVO" : "EN ESPERA", snap.activeWorkers)
        : fmt::format("Status: {}  |  Workers: {}  |  Linked to FPS Interpolation",
                      engOn ? "ACTIVE" : "STANDBY", snap.activeWorkers);
    auto* heroSub = CCLabelBMFont::create(statusText.c_str(), "chatFont.fnt");
    heroSub->setAnchorPoint({0.f, 0.5f});
    heroSub->setScale(0.48f);
    heroSub->setColor({195, 220, 240});
    heroSub->setPosition({26.f, 294.f});
    m_mainLayer->addChild(heroSub);

    auto* heroMenu = CCMenu::create();
    heroMenu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(heroMenu, 5);

    auto* openSpr = ButtonSprite::create(
        translated("Configure", "Configurar"),
        "goldFont.fnt", "GJ_button_01.png", 0.7f
    );
    if (openSpr) openSpr->setScale(0.55f);
    auto* openBtn = CCMenuItemExt::createSpriteExtra(openSpr, [](CCMenuItemSpriteExtra*) {
        if (auto* p = paimon::frameinterp::FrameInterpPopup::create()) {
            p->show();
        }
    });
    openBtn->setID("open-frame-interp-engine-btn"_spr);
    openBtn->setPosition({410.f, 304.f});
    heroMenu->addChild(openBtn);

    auto* safeInset = paimon::ui::makeInset({216.f, 214.f}, 90);
    safeInset->setPosition({16.f, 40.f});
    m_mainLayer->addChild(safeInset, -1);

    auto* cutsInset = paimon::ui::makeInset({216.f, 214.f}, 90);
    cutsInset->setPosition({246.f, 40.f});
    m_mainLayer->addChild(cutsInset, -1);

    addHeader(
        m_mainLayer,
        translated("Safe optimizations", "Optimizaciones seguras"),
        {24.f, 266.f},
        {120, 255, 150}
    );
    addHeader(
        m_mainLayer,
        translated("Visual cuts", "Recortes visuales"),
        {254.f, 266.f},
        {255, 180, 90}
    );

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    menu->setID("performance-options-menu"_spr);
    m_mainLayer->addChild(menu);

    auto addOption = [this, menu](char const* id, int tag, float x, float y) {
        auto* module = modules::find(id);
        if (!module) return;

        auto* off = CCSprite::createWithSpriteFrameName("GJ_checkOff_001.png");
        auto* on = CCSprite::createWithSpriteFrameName("GJ_checkOn_001.png");
        if (!off || !on) return;
        off->setScale(0.55f);
        on->setScale(0.55f);

        auto* toggle = CCMenuItemToggler::create(
            off, on, this, menu_selector(GameplayPerformancePopup::onToggle)
        );
        toggle->setTag(tag);
        toggle->toggle(modules::isSelfEnabled(*module));
        toggle->setPosition({x, y});
        menu->addChild(toggle);

        auto* label = CCLabelBMFont::create(modules::localizedName(*module), "bigFont.fnt");
        label->setAnchorPoint({0.f, 0.5f});
        label->setScale(0.34f);
        label->limitLabelWidth(184.f, 0.34f, 0.22f);
        label->setPosition({x + 16.f, y});
        m_mainLayer->addChild(label);
    };

    constexpr float kFirstRowY = 238.f;
    constexpr float kRowGap = 23.f;
    for (size_t i = 0; i < kOptions.size(); ++i) {
        bool visualCut = i >= kSafeOptionCount;
        auto row = visualCut ? i - kSafeOptionCount : i;
        addOption(kOptions[i], static_cast<int>(i),
                  visualCut ? 262.f : 32.f, kFirstRowY - kRowGap * row);
    }

    auto* note = CCLabelBMFont::create(
        translated(
            "Changes apply when entering the next level.",
            "Los cambios se aplican al entrar al siguiente nivel."
        ),
        "chatFont.fnt"
    );
    note->setScale(0.5f);
    note->setColor({175, 190, 210});
    note->setPosition({kPopupWidth / 2.f, 24.f});
    m_mainLayer->addChild(note);

    return true;
}

void GameplayPerformancePopup::onToggle(CCObject* sender) {
    auto* toggle = typeinfo_cast<CCMenuItemToggler*>(sender);
    if (!toggle) return;

    auto tag = toggle->getTag();
    if (tag < 0 || tag >= static_cast<int>(kOptions.size())) return;

    auto* module = modules::find(kOptions[tag]);
    if (!module) return;
    modules::setEnabled(*module, !modules::isSelfEnabled(*module));
}

} // namespace paimon::gameplayperf
