#include "AndroidGraphicsPopup.hpp"
#include "../AndroidGraphicsManager.hpp"

#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::android_graphics {

namespace {

ccColor3B colorForMode(QualityMode mode) {
    switch (mode) {
        case QualityMode::Auto:   return paimon::ui::palette::info;
        case QualityMode::Low:    return paimon::ui::palette::warning;
        case QualityMode::Medium: return {255, 220, 100};
        case QualityMode::High:   return paimon::ui::palette::success;
    }
    return paimon::ui::palette::info;
}

} // namespace

AndroidGraphicsPopup* AndroidGraphicsPopup::create() {
    auto* ret = new AndroidGraphicsPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool AndroidGraphicsPopup::init() {
    if (!PaimonPopup::init(330.f, 215.f)) return false;

    auto& mgr = AndroidGraphicsManager::get();
    m_selectedMode = mgr.currentMode();
    m_hasUhd = mgr.hasUhdAssets();

    this->setTitle(paimon::loc::tx("Graficos", "Graphics"));
    this->addInfoButton(
        paimon::loc::tx("Calidad Grafica (Android)", "Graphics Quality (Android)"),
        paimon::loc::tx(
            "Elige la calidad de texturas de Geometry Dash:\n"
            "<cb>Auto</c>: usa la deteccion automatica del juego.\n"
            "<co>Baja</c>: texturas 1x (menos RAM y mas rendimiento).\n"
            "<cy>Media</c>: texturas -hd (2x).\n"
            "<cg>Alta</c>: texturas -uhd (4x; requiere un pack UHD en Texture Loader si el APK no las incluye).\n\n"
            "Este ajuste se sincroniza con <cy>Ajustes del Mod</c>.",
            "Choose Geometry Dash's texture quality:\n"
            "<cb>Auto</c>: uses the game's automatic detection.\n"
            "<co>Low</c>: 1x textures (lower RAM, higher performance).\n"
            "<cy>Medium</c>: -hd (2x) textures.\n"
            "<cg>High</c>: -uhd (4x) textures (requires a UHD pack in Texture Loader if not included in the APK).\n\n"
            "This setting stays synced with <cy>Mod Settings</c>."
        )
    );

    auto const content = m_mainLayer->getContentSize();
    float const cx = content.width * 0.5f;

    float const cardW = content.width - 34.f;
    float const cardH = 118.f;
    float const cardX = 17.f;
    float const cardY = 56.f;
    auto* inset = paimon::ui::makeInset({cardW, cardH});
    inset->setPosition({cardX, cardY});
    m_mainLayer->addChild(inset, 0);

    auto* header = CCLabelBMFont::create(
        paimon::loc::tx("Calidad de Texturas", "Texture Quality"),
        "goldFont.fnt"
    );
    header->setScale(0.55f);
    header->setPosition({cx, cardY + cardH - 18.f});
    paimon::ui::shrinkLabelToFit(header, cardW - 24.f);
    m_mainLayer->addChild(header, 1);

    auto* menu = paimon::ui::makeZeroMenu("paimon-android-graphics-menu"_spr);
    m_mainLayer->addChild(menu, 10);

    float const rowY = cardY + cardH * 0.5f + 6.f;

    auto* prevSpr = CCSprite::createWithSpriteFrameName("navArrowBtn_001.png");
    prevSpr->setFlipX(true);
    prevSpr->setScale(0.55f);
    auto* prevBtn = CCMenuItemSpriteExtra::create(
        prevSpr, this, menu_selector(AndroidGraphicsPopup::onPrev)
    );
    prevBtn->setPosition({cx - 86.f, rowY});
    menu->addChild(prevBtn);

    m_valueLabel = CCLabelBMFont::create("Auto", "bigFont.fnt");
    m_valueLabel->setScale(0.75f);
    m_valueLabel->setPosition({cx, rowY});
    m_mainLayer->addChild(m_valueLabel, 1);

    auto* nextSpr = CCSprite::createWithSpriteFrameName("navArrowBtn_001.png");
    nextSpr->setScale(0.55f);
    auto* nextBtn = CCMenuItemSpriteExtra::create(
        nextSpr, this, menu_selector(AndroidGraphicsPopup::onNext)
    );
    nextBtn->setPosition({cx + 86.f, rowY});
    menu->addChild(nextBtn);

    m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_statusLabel->setScale(0.62f);
    m_statusLabel->setColor(paimon::ui::palette::muted);
    m_statusLabel->setAlignment(kCCTextAlignmentCenter);
    m_statusLabel->setPosition({cx, rowY - 26.f});
    m_mainLayer->addChild(m_statusLabel, 1);

    m_hintLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_hintLabel->setScale(0.56f);
    m_hintLabel->setWidth((cardW - 24.f) / 0.56f);
    m_hintLabel->setAlignment(kCCTextAlignmentCenter);
    m_hintLabel->setPosition({cx, cardY + 20.f});
    m_mainLayer->addChild(m_hintLabel, 1);

    auto* applyBtn = paimon::ui::makeButton(
        paimon::loc::tx("Aplicar", "Apply"),
        [this]() { this->onApply(); },
        paimon::ui::Btn::Green,
        112.f,
        0.8f
    );
    applyBtn->setID("paimon-android-graphics-apply"_spr);
    applyBtn->setPosition({cx, 30.f});
    menu->addChild(applyBtn);

    this->updateLabels();
    paimon::markDynamicPopup(this);
    return true;
}

void AndroidGraphicsPopup::onPrev(CCObject*) {
    m_selectedMode = stepQualityMode(m_selectedMode, -1);
    this->updateLabels();
}

void AndroidGraphicsPopup::onNext(CCObject*) {
    m_selectedMode = stepQualityMode(m_selectedMode, 1);
    this->updateLabels();
}

void AndroidGraphicsPopup::updateLabels() {
    bool const es = paimon::loc::isSpanish();
    auto& mgr = AndroidGraphicsManager::get();

    if (m_valueLabel) {
        m_valueLabel->setString(qualityModeDisplayName(m_selectedMode, es));
        m_valueLabel->setColor(colorForMode(m_selectedMode));
        m_valueLabel->setScale(0.75f);
        paimon::ui::shrinkLabelToFit(m_valueLabel, 130.f);
    }

    if (m_statusLabel) {
        int loadedQ = 2;
        float scale = 2.f;
        if (auto* dir = CCDirector::get()) {
            loadedQ = static_cast<int>(dir->getLoadedTextureQuality());
            scale = dir->getContentScaleFactor();
        }
        auto const loadedMode = modeFromTexQualityInt(loadedQ);
        char const* loadedName = qualityModeDisplayName(loadedMode, es);
        int const scaleInt = static_cast<int>(std::lround(scale));

        std::string status = es
            ? fmt::format("Actual: {} ({}x)", loadedName, scaleInt)
            : fmt::format("Current: {} ({}x)", loadedName, scaleInt);

        if (m_selectedMode == QualityMode::Auto) {
            int const autoTarget = mgr.resolveTargetQuality(QualityMode::Auto);
            char const* autoName = qualityModeDisplayName(modeFromTexQualityInt(autoTarget), es);
            status += fmt::format("  |  Auto -> {}", autoName);
        }

        m_statusLabel->setString(status.c_str());
        m_statusLabel->setScale(0.62f);
        paimon::ui::shrinkLabelToFit(m_statusLabel, 272.f);
    }

    if (m_hintLabel) {
        if (shouldWarnMissingUhd(m_selectedMode, m_hasUhd)) {
            m_hintLabel->setString(paimon::loc::tx(
                "No se detectaron texturas -uhd. Instala un pack UHD en Texture Loader o los sprites podrian verse pequenos.",
                "No -uhd textures detected. Install a UHD pack in Texture Loader or sprites may appear small."
            ));
            m_hintLabel->setColor({255, 150, 90});
        } else {
            m_hintLabel->setString(paimon::loc::tx(
                "Aplicar recarga las texturas del juego.",
                "Apply reloads game textures."
            ));
            m_hintLabel->setColor({180, 180, 190});
        }
    }
}

void AndroidGraphicsPopup::onApply() {
    auto& mgr = AndroidGraphicsManager::get();
    auto const selected = m_selectedMode;
    auto const currentConfigured = mgr.currentMode();
    int const target = mgr.resolveTargetQuality(selected);

    int loadedQ = target;
    float scale = contentScaleForQuality(target);
    if (auto* dir = CCDirector::get()) {
        loadedQ = static_cast<int>(dir->getLoadedTextureQuality());
        scale = dir->getContentScaleFactor();
    }

    if (selected == currentConfigured && !needsTextureReload(loadedQ, scale, target)) {
        this->onClose(nullptr);
        return;
    }

    if (shouldWarnMissingUhd(selected, m_hasUhd)) {
        WeakRef<AndroidGraphicsPopup> self = this;
        geode::createQuickPopup(
            paimon::loc::tx("Texturas -uhd no detectadas", "Missing -uhd textures"),
            paimon::loc::tx(
                "No se encontraron <cy>GJ_GameSheet-uhd</c>. "
                "Sin un pack UHD (Texture Loader), los sprites podrian verse pequenos o fallar.\n"
                "Quieres aplicar <cg>Alta</c> de todas formas?",
                "<cy>GJ_GameSheet-uhd</c> was not found. "
                "Without a UHD pack (Texture Loader), sprites may appear small or fail.\n"
                "Apply <cg>High</c> anyway?"
            ),
            paimon::loc::tx("Cancelar", "Cancel"),
            paimon::loc::tx("Aplicar", "Apply"),
            [self, selected](FLAlertLayer*, bool btn2) {
                if (!btn2) return;
                if (auto popup = self.lock()) {
                    popup->onClose(nullptr);
                }
                AndroidGraphicsManager::get().setQualityMode(selected, true);
            }
        );
        return;
    }

    this->onClose(nullptr);
    mgr.setQualityMode(selected, true);
}

} // namespace paimon::android_graphics
