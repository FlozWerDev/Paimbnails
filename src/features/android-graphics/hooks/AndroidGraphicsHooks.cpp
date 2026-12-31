#if defined(GEODE_IS_ANDROID)

#include "../AndroidGraphicsManager.hpp"
#include "../ui/AndroidGraphicsPopup.hpp"
#include "../../../framework/HookConventions.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/modify/CCDirector.hpp>
#include <Geode/modify/OptionsLayer.hpp>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;

class $modify(PaimonAndroidQualityDirector, CCDirector) {
    static void onModify(auto& self) {
        (void)self.setHookPriorityPre("cocos2d::CCDirector::updateContentScale", geode::Priority::Late);
    }

    void updateContentScale(cocos2d::TextureQuality quality) {
        using paimon::android_graphics::AndroidGraphicsManager;
        using paimon::android_graphics::QualityMode;
        using paimon::android_graphics::contentScaleForQuality;

        auto& mgr = AndroidGraphicsManager::get();
        int const incoming = static_cast<int>(quality);
        if (incoming >= 1 && incoming <= 3) {
            mgr.captureAutoDetectedQuality(incoming);
        }

        auto const mode = mgr.currentMode();
        if (mode == QualityMode::Auto) {
            auto const effective = (incoming >= 1 && incoming <= 3)
                ? quality
                : static_cast<cocos2d::TextureQuality>(mgr.resolveTargetQuality(QualityMode::Auto));
            CCDirector::updateContentScale(effective);
            mgr.captureAutoDetectedQuality(static_cast<int>(this->getLoadedTextureQuality()));
            return;
        }

        auto const target = static_cast<cocos2d::TextureQuality>(static_cast<int>(mode));
        CCDirector::updateContentScale(target);
        m_eTextureQuality = target;
        float const expected = contentScaleForQuality(static_cast<int>(target));
        if (std::abs(this->getContentScaleFactor() - expected) > 0.01f) {
            this->setContentScaleFactor(expected);
        }
    }
};

class $modify(PaimonAndroidOptionsLayer, OptionsLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "OptionsLayer::customSetup");
    }

    void customSetup() {
        OptionsLayer::customSetup();
        if (!m_mainLayer) return;

        CCMenu* menu = m_optionsMenu;
        if (!menu) {
            menu = typeinfo_cast<CCMenu*>(m_mainLayer->getChildByID("options-menu"));
        }
        if (!menu) return;
        if (menu->getChildByID("paimon-android-graphics-button"_spr)) return;

        bool const hasExistingGraphics = menu->getChildByID("graphics-button") != nullptr;
        char const* label = hasExistingGraphics
            ? paimon::loc::tx("Calidad", "Quality")
            : paimon::loc::tx("Graficos", "Graphics");

        auto* spr = ButtonSprite::create(label, 130, true, "goldFont.fnt", "GJ_button_01.png", 30.f, 0.8f);
        if (!spr) return;

        float refHeight = 0.f;
        float minY = 0.f;
        bool hasChildPos = false;
        if (auto* children = menu->getChildren();
            children && children->data && children->data->arr && children->data->num > 0) {
            for (unsigned int i = 0; i < children->data->num; ++i) {
                auto* node = static_cast<CCNode*>(children->data->arr[i]);
                if (!node) continue;
                float const y = node->getPositionY();
                if (!hasChildPos || y < minY) {
                    minY = y;
                    hasChildPos = true;
                }
                if (refHeight <= 0.f) {
                    if (auto* item = typeinfo_cast<CCMenuItemSpriteExtra*>(node)) {
                        if (auto* normal = item->getNormalImage(); normal && normal->isVisible()) {
                            refHeight = normal->getContentSize().height * normal->getScaleY() * item->getScaleY();
                        }
                    }
                }
            }
        }

        if (refHeight > 0.f && spr->getContentSize().height > 0.f) {
            float const targetScale = std::clamp(refHeight / spr->getContentSize().height, 0.65f, 1.15f);
            if (targetScale < 0.99f) {
                spr->setScale(targetScale);
            }
        }

        auto* btn = CCMenuItemSpriteExtra::create(
            spr, this, menu_selector(PaimonAndroidOptionsLayer::onPaimonAndroidGraphics)
        );
        if (!btn) return;
        btn->setID("paimon-android-graphics-button"_spr);

        if (menu->getLayout()) {
            menu->addChild(btn);
            menu->updateLayout();
        } else {
            btn->setPosition({0.f, hasChildPos ? (minY - 46.f) : -80.f});
            menu->addChild(btn);
        }
    }

    void onPaimonAndroidGraphics(CCObject*) {
        if (auto* popup = paimon::android_graphics::AndroidGraphicsPopup::create()) {
            popup->show();
        }
    }
};

$on_game(TexturesLoaded) {
    paimon::android_graphics::AndroidGraphicsManager::get().onTexturesLoaded();
}

#endif // defined(GEODE_IS_ANDROID)
