#include "SnowConfigPopup.hpp"
#include "../SnowManager.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/General.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::snow {

namespace {

constexpr float kPopupW = 460.f;
constexpr float kPopupH = 300.f;
constexpr float kListW = 384.f;
constexpr float kLeftX = (kPopupW - kListW) * 0.5f;
constexpr float kSummaryH = 38.f;
constexpr float kSummaryY = 223.f;
constexpr float kToolbarY = 201.f;
constexpr float kWellH = 140.f;
constexpr float kWellY = 41.f;
constexpr float kFooterY = 21.f;

constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor4B kRowDark{161, 88, 44, 255};
constexpr ccColor4B kRowLight{194, 114, 62, 255};
constexpr ccColor4B kRowLine{0, 0, 0, 55};

inline bool isEs() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

void updateButtonSkinFixed(CCMenuItemSpriteExtra* item, paimon::ui::Btn skin) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    paimon::ui::setButtonSkin(item, skin);
    item->setScale(baseScale);
    item->m_baseScale = baseScale;
}

} // namespace

SnowConfigPopup* SnowConfigPopup::create() {
    auto* ret = new SnowConfigPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool SnowConfigPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    bool const es = isEs();
    this->setID("paimon-snow-config-popup"_spr);
    paimon::markDynamicPopup(this);
    this->setTitle(es ? "Nieve Interactiva" : "Interactive Snow", "goldFont.fnt", 0.7f, 20.f);
    this->addInfoButton(
        es ? "Nieve Interactiva" : "Interactive Snow",
        es
            ? "<cy>Nieve suave</c> con capas de profundidad que se posa en los botones del menu.\n\n"
              "Pasa el <cg>mouse</c> o desliza el <cg>dedo</c> (Android) sobre cualquier boton "
              "cubierto de nieve para limpiarla con particulas al instante.\n\n"
              "Usa los <cb>presets</c> o ajusta la densidad, viento y acumulacion en vivo."
            : "<cy>Soft parallax snowfall</c> that gently settles onto menu buttons.\n\n"
              "Sweep your <cg>mouse</c> or <cg>finger</c> (Android) across any snowy button "
              "to brush the snow away with live particle bursts.\n\n"
              "Pick a <cb>preset</c> or tune density, wind, and buildup in real time."
    );

    m_work = SnowManager::get().config();

    auto* menu = paimon::ui::makeZeroMenu("snow-config-menu"_spr);
    m_mainLayer->addChild(menu, 10);

    // Zone 1: Top Summary Inset
    {
        auto* summary = paimon::ui::makeInset({kListW, kSummaryH}, 80);
        summary->setPosition({kLeftX, kSummaryY});
        m_mainLayer->addChild(summary, 2);

        if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_snowball_001.png")) {
            icon->setPosition({kLeftX + 19.f, kSummaryY + kSummaryH * 0.5f});
            icon->setScale(std::min(19.f / std::max(1.f, icon->getContentSize().height), 1.f));
            m_mainLayer->addChild(icon, 4);
        } else if (auto* altIcon = paimon::SpriteHelper::safeCreateWithFrameName("particle_01_001.png")) {
            altIcon->setPosition({kLeftX + 19.f, kSummaryY + kSummaryH * 0.5f});
            altIcon->setColor({210, 240, 255});
            altIcon->setScale(0.75f);
            m_mainLayer->addChild(altIcon, 4);
        }

        m_statusLabel = CCLabelBMFont::create("", "bigFont.fnt");
        m_statusLabel->setAnchorPoint({0.f, 0.5f});
        m_statusLabel->setPosition({kLeftX + 36.f, kSummaryY + 25.f});
        m_mainLayer->addChild(m_statusLabel, 4);

        m_statsLabel = CCLabelBMFont::create("", "goldFont.fnt");
        m_statsLabel->setAnchorPoint({0.f, 0.5f});
        m_statsLabel->setPosition({kLeftX + 36.f, kSummaryY + 11.f});
        m_mainLayer->addChild(m_statsLabel, 4);

        m_enableToggle = paimon::ui::makeSwitch(
            this, menu_selector(SnowConfigPopup::onToggleEnabled), m_work.enabled, 0.70f);
        m_enableToggle->setPosition({kLeftX + kListW - 22.f, kSummaryY + kSummaryH * 0.5f});
        menu->addChild(m_enableToggle);
    }

    // Zone 2: Presets + Color Themes toolbar spanning [kLeftX, kLeftX + kListW]
    {
        char const* presetNames[4] = {
            es ? "Suave" : "Soft",
            es ? "Acogedor" : "Cozy",
            es ? "Ventisca" : "Blizzard",
            es ? "Ligero" : "Lite",
        };
        float x = kLeftX;
        constexpr float kPresetW = 54.f;
        for (int i = 0; i < 4; ++i) {
            auto* btn = paimon::ui::makeButton(
                presetNames[i],
                [this, i] { onSelectPreset(i); },
                paimon::ui::Btn::Gray, kPresetW, 0.56f, "goldFont.fnt");
            btn->setPosition({x + kPresetW * 0.5f, kToolbarY});
            menu->addChild(btn);
            m_presetBtns[i] = btn;
            x += kPresetW + 4.f;
        }

        char const* themeNames[3] = {
            es ? "Blanco" : "Pure",
            es ? "Glaciar" : "Glacier",
            "Aurora",
        };
        constexpr float kThemeW = 48.f;
        float tx = kLeftX + kListW - (3.f * kThemeW + 2.f * 4.f);
        for (int i = 0; i < 3; ++i) {
            auto* btn = paimon::ui::makeButton(
                themeNames[i],
                [this, i] { onSelectTheme(i); },
                paimon::ui::Btn::Gray, kThemeW, 0.54f, "goldFont.fnt");
            btn->setPosition({tx + kThemeW * 0.5f, kToolbarY});
            menu->addChild(btn);
            m_themeBtns[i] = btn;
            tx += kThemeW + 4.f;
        }
    }

    // Zone 3: Main Content Well with native alternating GD stripes
    {
        auto* wellBg = CCLayerColor::create(kListColor, kListW, kWellH);
        wellBg->setPosition({kLeftX, kWellY});
        m_mainLayer->addChild(wellBg, 2);

        constexpr float kRowH = 28.f;
        for (int row = 0; row < 5; ++row) {
            float const ry = kWellY + kWellH - static_cast<float>(row + 1) * kRowH;
            auto* stripe = CCLayerColor::create((row % 2 == 0) ? kRowDark : kRowLight, kListW, kRowH);
            stripe->setPosition({kLeftX, ry});
            m_mainLayer->addChild(stripe, 3);

            auto* div = CCLayerColor::create(kRowLine, kListW, 1.f);
            div->setPosition({kLeftX, ry});
            m_mainLayer->addChild(div, 4);
        }

        auto addSliderRow = [&](int rowIdx, char const* labelText, Slider*& slider,
                                CCLabelBMFont*& valLabel, SEL_MenuHandler cb) {
            float const cy = kWellY + kWellH - (static_cast<float>(rowIdx) + 0.5f) * kRowH;
            auto* lbl = CCLabelBMFont::create(labelText, "bigFont.fnt");
            lbl->setAnchorPoint({0.f, 0.5f});
            lbl->setPosition({kLeftX + 12.f, cy});
            lbl->limitLabelWidth(122.f, 0.36f, 0.16f);
            m_mainLayer->addChild(lbl, 5);

            slider = Slider::create(this, cb, 0.72f);
            slider->setPosition({kLeftX + 242.f, cy});
            m_mainLayer->addChild(slider, 6);

            valLabel = CCLabelBMFont::create("", "bigFont.fnt");
            valLabel->setAnchorPoint({1.f, 0.5f});
            valLabel->setScale(0.32f);
            valLabel->setPosition({kLeftX + kListW - 12.f, cy});
            m_mainLayer->addChild(valLabel, 5);
        };

        addSliderRow(0, es ? "Cantidad" : "Snow Density", m_densitySlider, m_densityVal,
                     menu_selector(SnowConfigPopup::onDensityChanged));
        addSliderRow(1, es ? "Viento" : "Wind Drift", m_windSlider, m_windVal,
                     menu_selector(SnowConfigPopup::onWindChanged));
        addSliderRow(2, es ? "Acumulacion" : "Button Buildup", m_accumSlider, m_accumVal,
                     menu_selector(SnowConfigPopup::onAccumChanged));
        addSliderRow(3, es ? "Radio Pincel" : "Brush Size", m_brushSlider, m_brushVal,
                     menu_selector(SnowConfigPopup::onBrushChanged));

        // Row 5: Assets, Sparkles & Pause compact toggle strip
        float const toggleY = kWellY + kRowH * 0.5f;
        auto* aLbl = CCLabelBMFont::create(es ? "Logos y Assets" : "Logos & Assets", "bigFont.fnt");
        aLbl->setAnchorPoint({0.f, 0.5f});
        aLbl->setPosition({kLeftX + 12.f, toggleY});
        aLbl->limitLabelWidth(82.f, 0.32f, 0.15f);
        m_mainLayer->addChild(aLbl, 5);

        m_assetsToggle = paimon::ui::makeSwitch(
            this, menu_selector(SnowConfigPopup::onToggleAssets), m_work.snowOnAssets, 0.54f);
        m_assetsToggle->setPosition({kLeftX + 110.f, toggleY});
        menu->addChild(m_assetsToggle);

        auto* spLbl = CCLabelBMFont::create(es ? "Brillos" : "Sparkles", "bigFont.fnt");
        spLbl->setAnchorPoint({0.f, 0.5f});
        spLbl->setPosition({kLeftX + 136.f, toggleY});
        spLbl->limitLabelWidth(78.f, 0.32f, 0.15f);
        m_mainLayer->addChild(spLbl, 5);

        m_sparklesToggle = paimon::ui::makeSwitch(
            this, menu_selector(SnowConfigPopup::onToggleSparkles), m_work.frostSparkles, 0.54f);
        m_sparklesToggle->setPosition({kLeftX + 230.f, toggleY});
        menu->addChild(m_sparklesToggle);

        auto* pLbl = CCLabelBMFont::create(es ? "Solo Menu" : "Main Menu", "bigFont.fnt");
        pLbl->setAnchorPoint({0.f, 0.5f});
        pLbl->setPosition({kLeftX + 258.f, toggleY});
        pLbl->limitLabelWidth(84.f, 0.32f, 0.15f);
        m_mainLayer->addChild(pLbl, 5);

        m_mainMenuToggle = paimon::ui::makeSwitch(
            this, menu_selector(SnowConfigPopup::onToggleMainMenuOnly), m_work.mainMenuOnly, 0.54f);
        m_mainMenuToggle->setPosition({kLeftX + kListW - 20.f, toggleY});
        menu->addChild(m_mainMenuToggle);

        if (auto* borders = geode::ListBorders::create()) {
            borders->setContentSize({kListW, kWellH});
            borders->setPosition({kLeftX + kListW * 0.5f, kWellY + kWellH * 0.5f});
            m_mainLayer->addChild(borders, 8);
        }
    }

    // Zone 4: Footer
    {
        auto* brushBtn = paimon::ui::makeButton(
            es ? "Limpiar Botones" : "Brush All",
            [this] { onBrushAll(); },
            paimon::ui::Btn::Cyan, 0.f, 0.60f, "goldFont.fnt");
        auto* resetBtn = paimon::ui::makeButton(
            es ? "Reiniciar" : "Reset",
            [this] { onReset(); },
            paimon::ui::Btn::Gray, 0.f, 0.60f, "goldFont.fnt");

        float const rightEdge = kLeftX + kListW;
        float const resetW = resetBtn->getContentSize().width * resetBtn->getScaleX();
        float const brushW = brushBtn->getContentSize().width * brushBtn->getScaleX();
        resetBtn->setPosition({rightEdge - resetW * 0.5f, kFooterY});
        brushBtn->setPosition({rightEdge - resetW - 6.f - brushW * 0.5f, kFooterY});
        menu->addChild(resetBtn);
        menu->addChild(brushBtn);

        float const footerLeftMax = std::max(60.f, brushBtn->getPositionX() - brushW * 0.5f - (kLeftX + 4.f) - 8.f);
        auto* hint = CCLabelBMFont::create(
            es ? "Pasa el mouse o dedo para quitar nieve"
               : "Sweep mouse or touch to brush snow",
            "goldFont.fnt");
        hint->setAnchorPoint({0.f, 0.5f});
        hint->setPosition({kLeftX + 4.f, kFooterY});
        paimon::ui::shrinkLabelToFit(hint, footerLeftMax);
        hint->setScale(std::min(hint->getScale(), 0.42f));
        m_mainLayer->addChild(hint, 5);
    }

    refreshUI();
    refreshStats();
    this->scheduleUpdate();
    return true;
}

void SnowConfigPopup::cleanup() {
    this->unscheduleUpdate();
    PaimonPopup::cleanup();
}

void SnowConfigPopup::update(float dt) {
    PaimonPopup::update(dt);
    refreshStats();
}

void SnowConfigPopup::onToggleEnabled(CCObject*) {
    m_work.enabled = !m_work.enabled;
    applyAndSync(false);
}

void SnowConfigPopup::onSelectPreset(int preset) {
    applyPreset(m_work, static_cast<SnowPreset>(preset));
    applyAndSync(false);
}

void SnowConfigPopup::onSelectTheme(int theme) {
    m_work.theme = theme;
    applyAndSync(false);
}

void SnowConfigPopup::onDensityChanged(CCObject*) {
    if (!m_densitySlider) return;
    float const v = std::clamp(m_densitySlider->getValue(), 0.f, 1.f);
    m_work.density = 0.2f + v * 1.6f;
    applyAndSync(true);
}

void SnowConfigPopup::onWindChanged(CCObject*) {
    if (!m_windSlider) return;
    float const v = std::clamp(m_windSlider->getValue(), 0.f, 1.f);
    m_work.windStrength = v * 1.5f;
    applyAndSync(true);
}

void SnowConfigPopup::onAccumChanged(CCObject*) {
    if (!m_accumSlider) return;
    float const v = std::clamp(m_accumSlider->getValue(), 0.f, 1.f);
    m_work.accumulationRate = v * 1.8f;
    applyAndSync(true);
}

void SnowConfigPopup::onBrushChanged(CCObject*) {
    if (!m_brushSlider) return;
    float const v = std::clamp(m_brushSlider->getValue(), 0.f, 1.f);
    m_work.brushRadius = 18.f + v * 54.f;
    applyAndSync(true);
}

void SnowConfigPopup::onToggleAssets(CCObject*) {
    m_work.snowOnAssets = !m_work.snowOnAssets;
    applyAndSync(false);
}

void SnowConfigPopup::onToggleSparkles(CCObject*) {
    m_work.frostSparkles = !m_work.frostSparkles;
    applyAndSync(true);
}

void SnowConfigPopup::onToggleMainMenuOnly(CCObject*) {
    m_work.mainMenuOnly = !m_work.mainMenuOnly;
    applyAndSync(false);
}

void SnowConfigPopup::onBrushAll() {
    SnowManager::get().blowAllSnowAway();
    refreshStats();
}

void SnowConfigPopup::onReset() {
    bool const keepEnabled = m_work.enabled;
    m_work = SnowConfig{};
    m_work.enabled = keepEnabled;
    applyAndSync(false);
}

void SnowConfigPopup::applyAndSync(bool markCustomPreset) {
    if (markCustomPreset) {
        m_work.preset = static_cast<int>(SnowPreset::Custom);
    }
    sanitizeConfig(m_work);
    SnowManager::get().setConfig(m_work, true);
    refreshUI();
}

void SnowConfigPopup::refreshUI() {
    bool const es = isEs();

    if (m_enableToggle) m_enableToggle->toggle(m_work.enabled);
    if (m_assetsToggle) m_assetsToggle->toggle(m_work.snowOnAssets);
    if (m_sparklesToggle) m_sparklesToggle->toggle(m_work.frostSparkles);
    if (m_mainMenuToggle) m_mainMenuToggle->toggle(m_work.mainMenuOnly);

    if (m_statusLabel) {
        m_statusLabel->setString(m_work.enabled
            ? (es ? "Nieve Activa" : "Snow Active")
            : (es ? "Nieve Pausada" : "Snow Paused"));
        m_statusLabel->setColor(m_work.enabled ? ccColor3B{95, 230, 255} : ccColor3B{220, 220, 220});
        m_statusLabel->limitLabelWidth(290.f, 0.46f, 0.22f);
    }

    for (int i = 0; i < 4; ++i) {
        updateButtonSkinFixed(
            m_presetBtns[i],
            m_work.preset == i ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray);
    }
    for (int i = 0; i < 3; ++i) {
        updateButtonSkinFixed(
            m_themeBtns[i],
            m_work.theme == i ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray);
    }

    if (m_densitySlider) m_densitySlider->setValue(std::clamp((m_work.density - 0.2f) / 1.6f, 0.f, 1.f));
    if (m_windSlider) m_windSlider->setValue(std::clamp(m_work.windStrength / 1.5f, 0.f, 1.f));
    if (m_accumSlider) m_accumSlider->setValue(std::clamp(m_work.accumulationRate / 1.8f, 0.f, 1.f));
    if (m_brushSlider) m_brushSlider->setValue(std::clamp((m_work.brushRadius - 18.f) / 54.f, 0.f, 1.f));

    char buf[32]{};
    if (m_densityVal) {
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(m_work.density * 100.f)));
        m_densityVal->setString(buf);
    }
    if (m_windVal) {
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(m_work.windStrength * 100.f)));
        m_windVal->setString(buf);
    }
    if (m_accumVal) {
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(m_work.accumulationRate * 100.f)));
        m_accumVal->setString(buf);
    }
    if (m_brushVal) {
        std::snprintf(buf, sizeof(buf), "%dpt", static_cast<int>(std::lround(m_work.brushRadius)));
        m_brushVal->setString(buf);
    }

    refreshStats();
}

void SnowConfigPopup::refreshStats() {
    if (!m_statsLabel) return;
    bool const es = isEs();
    auto const& sm = SnowManager::get();
    char buf[96]{};
    if (es) {
        std::snprintf(buf, sizeof(buf), "Copos: %d  |  Botones con nieve: %d",
                      sm.activeFlakeCount(), sm.snowyButtonCount());
    } else {
        std::snprintf(buf, sizeof(buf), "Flakes: %d  |  Snowy buttons: %d",
                      sm.activeFlakeCount(), sm.snowyButtonCount());
    }
    m_statsLabel->setString(buf);
    m_statsLabel->limitLabelWidth(290.f, 0.36f, 0.18f);
}

} // namespace paimon::snow
