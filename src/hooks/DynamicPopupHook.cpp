#include "../framework/HookConventions.hpp"
#include <Geode/modify/FLAlertLayer.hpp>
#include <Geode/modify/CCNode.hpp>
#include <Geode/modify/ProfilePage.hpp>
#include <Geode/modify/SetupTriggerPopup.hpp>
#include <Geode/modify/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/EditorUI.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/loader/Mod.hpp>
#include "../utils/DynamicPopupRegistry.hpp"
#include "../blur/PopupBlurService.hpp"
#include "../core/Settings.hpp"
#include "../utils/EditorContext.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "../utils/MainThreadDelay.hpp"
#include "../utils/SafeNodeHandle.hpp"
#include "../features/transitions/services/DynamicTransitionManager.hpp"
#include "../features/transitions/services/DynamicPanelTransitions.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
bool isEditorContextActive() {
    return paimon::isEditorScene();
}

void disablePopupControls(CCNode* node) {
    if (!node) return;
    if (auto* layer = typeinfo_cast<CCLayer*>(node)) layer->setTouchEnabled(false);
    paimon::forEachChild(node, [](CCNode* child) { disablePopupControls(child); });
}
}

// capture before selected() (may destroy popup)
// geode dispara los callbacks de ajuste en cualquier hilo, asi que este flag
// se escribe fuera del hilo principal mientras selected() lo lee: tiene que
// ser atomico.
static std::atomic<bool> s_originCaptureEnabled{false};

$execute {
    s_originCaptureEnabled.store(
        Mod::get()->getSettingValue<bool>("dynamic-popup-enabled"),
        std::memory_order_release
    );
    geode::listenForSettingChanges<bool>("dynamic-popup-enabled", [](bool v) {
        s_originCaptureEnabled.store(v, std::memory_order_release);
    });
}

class $modify(PaimonButtonOriginCapture, CCMenuItemSpriteExtra) {
    static void onModify(auto& self) {
        // veryearly keeps original button position.
        (void)self.setHookPriorityPre("CCMenuItemSpriteExtra::selected", geode::Priority::VeryEarly);
    }

    $override
    void selected() {
        if (!paimon::isRuntimeShuttingDown() && !isEditorContextActive()) {
            if (s_originCaptureEnabled.load(std::memory_order_acquire) && this->getParent()) {
                auto sz = this->getContentSize();
                if (sz.width > 0.f && sz.height > 0.f) {
                    paimon::storeButtonOrigin(
                        this->convertToWorldSpace({sz.width / 2.f, sz.height / 2.f})
                    );
                }
            }
        }
        CCMenuItemSpriteExtra::selected();
    }
};

class $modify(PaimonDynamicPopupHook, FLAlertLayer) {

    struct Fields {
        bool    m_exiting = false;
        CCPoint m_origin  = {-1.f, -1.f};
        CCPoint m_finalPos = {0.f, 0.f};
        float m_finalScaleX = 1.f;
        float m_finalScaleY = 1.f;
        Ref<CCNode> m_blurNode = nullptr;
        FLAlertLayer* m_self = nullptr;

        // blur cleanup here: onexit not bound on flalertlayer
        ~Fields() {
            if (paimon::isRuntimeShuttingDown()) return;
            if (Ref<CCNode> blur = m_blurNode) {
                geode::Loader::get()->queueInMainThread([blur]() {
                    if (auto* node = blur.data(); node && node->getParent()) {
                        node->removeFromParent();
                    }
                });
            }
            m_blurNode = nullptr;
            if (m_self) paimon::popupblur::cleanup(m_self);
        }
    };

    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "FLAlertLayer::show");
        paimon::hooks::afterNodeIdsOrLate(self, "FLAlertLayer::keyBackClicked");
    }

    bool isPaimonPopup() {
        return paimon::isDynamicPopup(this);
    }

    bool isAnyGamePopup() {
        return this->m_mainLayer != nullptr;
    }

    bool shouldAnimatePopup() {
        return isPaimonPopup()
            && !isEditorContextActive()
            && paimon::settings::smoothui::enabled()
            && !paimon::settings::smoothui::reducedMotion()
            && paimon::settings::dynamicpopup::enabled();
    }

    bool shouldAnimateExit() {
        return shouldAnimatePopup() && paimon::settings::dynamicpopup::exitEnabled();
    }

    bool shouldApplyPopupBlur() {
        return isPaimonPopup() && paimon::popupblur::getConfig().enabled && !isEditorContextActive();
    }

    float sanitizedSpeed(double raw) {
        float speed = static_cast<float>(raw);
        if (!std::isfinite(speed) || speed <= 0.f) speed = 1.0f;
        if (paimon::settings::smoothui::enabled()) {
            auto globalSpeed = paimon::settings::smoothui::globalSpeed();
            if (!std::isfinite(globalSpeed)) globalSpeed = 1.0;
            speed *= static_cast<float>(std::clamp(globalSpeed, 0.35, 2.5));
        }
        return std::max(0.1f, speed);
    }

    float getSpeed() {
        return sanitizedSpeed(paimon::settings::dynamicpopup::popupSpeed());
    }

    float getExitSpeed() {
        return sanitizedSpeed(paimon::settings::dynamicpopup::exitSpeed());
    }

    std::string getStyle() {
        return paimon::settings::dynamicpopup::style();
    }

    // unregister now; fade removes the node later
    void fadeOutAndRemoveBlur(float duration) {
        paimon::popupblur::cleanupWithFade(this, duration);

        if (!m_fields->m_blurNode) {
            return;
        }
        auto* node = m_fields->m_blurNode.data();
        m_fields->m_blurNode = nullptr;

        if (!node || !node->getParent()) return;

        if (duration <= 0.01f) {
            Ref<CCNode> keepAlive = Ref<CCNode>(node);
            geode::Loader::get()->queueInMainThread([keepAlive]() {
                if (auto* n = keepAlive.data(); n && n->getParent()) {
                    n->removeFromParent();
                }
            });
            return;
        }

        node->stopAllActions();
        node->runAction(CCSequence::create(
            CCFadeTo::create(duration, 0),
            CCCallFunc::create(node, callfunc_selector(CCNode::removeFromParent)),
            nullptr
        ));
    }

    CCPoint worldToMLParent(CCPoint wp) {
        if (!m_mainLayer) return wp;
        auto* p = m_mainLayer->getParent();
        return p ? p->convertToNodeSpace(wp) : wp;
    }

    CCPoint resolveOrigin(CCPoint const& fallback) {
        CCPoint o = fallback;
        if (paimon::hasButtonOrigin())
            o = worldToMLParent(paimon::consumeButtonOrigin());
        else
            paimon::consumeButtonOrigin();
        m_fields->m_origin = o;
        return o;
    }

    void runEntryAnimation() {
        auto* ml = m_mainLayer;
        if (!ml) return;
        m_fields->m_finalScaleX = ml->getScaleX();
        m_fields->m_finalScaleY = ml->getScaleY();
        auto scaleTo = [this](float duration, float x, float y = -1.f) {
            return CCScaleTo::create(duration, x * m_fields->m_finalScaleX,
                (y < 0.f ? x : y) * m_fields->m_finalScaleY);
        };
        auto setScale = [this, ml](float value) {
            ml->setScaleX(value * m_fields->m_finalScaleX);
            ml->setScaleY(value * m_fields->m_finalScaleY);
        };
        ml->stopAllActions();

        float       spd = getSpeed();
        std::string sty = getStyle();
        CCPoint     fp  = ml->getPosition();
        m_fields->m_finalPos = fp;

        if (sty == "paimonUI") {
            resolveOrigin(fp);
            setScale(0.96f);
            ml->setPosition(fp + CCPoint{0.f, -7.f});
            float const duration = 0.24f / spd;
            ml->runAction(CCSpawn::create(
                CCEaseSineOut::create(scaleTo(duration, 1.f)),
                CCEaseSineOut::create(CCMoveTo::create(duration, fp)), nullptr));

        } else if (sty == "jelly") {
            resolveOrigin(fp);
            ml->setScaleX(0.0f * m_fields->m_finalScaleX);
            ml->setScaleY(0.0f * m_fields->m_finalScaleY);
            ml->setPosition(fp);

            float dur = 0.55f / spd;
            auto jellySeq = CCSequence::create(
                CCEaseExponentialOut::create(scaleTo(dur * 0.35f, 1.14f, 0.86f)),
                CCEaseSineInOut::create(scaleTo(dur * 0.22f, 0.92f, 1.07f)),
                CCEaseSineInOut::create(scaleTo(dur * 0.20f, 1.03f, 0.97f)),
                CCEaseSineOut::create(scaleTo(dur * 0.23f, 1.00f, 1.00f)),
                nullptr
            );
            ml->runAction(jellySeq);

        } else if (sty == "spiral") {
            resolveOrigin(fp);
            setScale(0.0f);
            ml->setPosition(fp);
            ml->setRotation(-180.f);

            float dur = 0.48f / spd;
            ml->runAction(CCEaseBackOut::create(scaleTo(dur, 1.00f)));
            ml->runAction(CCEaseExponentialOut::create(CCRotateTo::create(dur, 0.f)));

        } else if (sty == "drop-bounce") {
            resolveOrigin(fp);
            ml->setPosition(fp + CCPoint(0.f, 260.f));
            ml->setScaleX(0.88f * m_fields->m_finalScaleX);
            ml->setScaleY(1.15f * m_fields->m_finalScaleY);

            float dur = 0.58f / spd;
            ml->runAction(CCEaseBounceOut::create(CCMoveTo::create(dur, fp)));
            auto scaleSeq = CCSequence::create(
                CCEaseSineOut::create(scaleTo(dur * 0.50f, 1.04f, 0.96f)),
                CCEaseSineInOut::create(scaleTo(dur * 0.30f, 0.98f, 1.02f)),
                CCEaseSineOut::create(scaleTo(dur * 0.20f, 1.00f, 1.00f)),
                nullptr
            );
            ml->runAction(scaleSeq);

        } else if (sty == "skew-pop") {
            resolveOrigin(fp);
            setScale(0.0f);
            ml->setPosition(fp);
            ml->setSkewX(22.f);
            ml->setSkewY(12.f);

            float dur = 0.45f / spd;
            ml->runAction(CCEaseBackOut::create(scaleTo(dur, 1.00f)));
            ml->runAction(CCEaseExponentialOut::create(CCSkewTo::create(dur, 0.f, 0.f)));

        } else if (sty == "slide-left") {
            resolveOrigin(fp);
            ml->setPosition(fp + CCPoint(-160.f, 0.f));
            setScale(0.92f);

            float dur = 0.42f / spd;
            ml->runAction(CCEaseBackOut::create(CCMoveTo::create(dur, fp)));
            ml->runAction(CCEaseExponentialOut::create(scaleTo(dur, 1.00f)));

        } else if (sty == "slide-right") {
            resolveOrigin(fp);
            ml->setPosition(fp + CCPoint(160.f, 0.f));
            setScale(0.92f);

            float dur = 0.42f / spd;
            ml->runAction(CCEaseBackOut::create(CCMoveTo::create(dur, fp)));
            ml->runAction(CCEaseExponentialOut::create(scaleTo(dur, 1.00f)));

        } else if (sty == "slide-up") {
            resolveOrigin(fp);
            setScale(0.92f);
            ml->setPosition(fp + CCPoint(0.f, -80.f));

            float dur = 0.42f / spd;
            ml->runAction(CCEaseBackOut::create(CCMoveTo::create(dur, fp)));
            ml->runAction(CCEaseExponentialOut::create(scaleTo(dur, 1.00f)));

        } else if (sty == "slide-down") {
            resolveOrigin(fp);
            setScale(0.92f);
            ml->setPosition(fp + CCPoint(0.f, 80.f));

            float dur = 0.42f / spd;
            ml->runAction(CCEaseBackOut::create(CCMoveTo::create(dur, fp)));
            ml->runAction(CCEaseExponentialOut::create(scaleTo(dur, 1.00f)));

        } else if (sty == "zoom-fade") {
            resolveOrigin(fp);
            setScale(0.55f);
            ml->setPosition(fp);

            float dur = 0.32f / spd;
            ml->runAction(CCEaseExponentialOut::create(scaleTo(dur, 1.00f)));

        } else if (sty == "elastic") {
            resolveOrigin(fp);
            setScale(0.0f);
            ml->setPosition(fp);

            float dur = 0.52f / spd;
            ml->runAction(CCEaseElasticOut::create(scaleTo(dur, 1.00f), 0.40f));

        } else if (sty == "bounce") {
            resolveOrigin(fp);
            setScale(0.0f);
            ml->setPosition(fp);

            float dur = 0.48f / spd;
            ml->runAction(CCEaseBounceOut::create(scaleTo(dur, 1.00f)));

        } else if (sty == "flip") {
            resolveOrigin(fp);
            ml->setScaleX(0.0f * m_fields->m_finalScaleX);
            ml->setScaleY(1.0f * m_fields->m_finalScaleY);
            ml->setPosition(fp);

            float dur = 0.45f / spd;
            ml->runAction(CCEaseBackOut::create(scaleTo(dur, 1.00f, 1.00f)));

        } else if (sty == "fold") {
            resolveOrigin(fp);
            ml->setScaleX(1.0f * m_fields->m_finalScaleX);
            ml->setScaleY(0.0f * m_fields->m_finalScaleY);
            ml->setPosition(fp);

            float dur = 0.45f / spd;
            ml->runAction(CCEaseBackOut::create(scaleTo(dur, 1.00f, 1.00f)));

        } else if (sty == "pop-rotate") {
            resolveOrigin(fp);
            setScale(0.0f);
            ml->setRotation(-12.f);
            ml->setPosition(fp);

            float dur = 0.46f / spd;
            ml->runAction(CCEaseBackOut::create(scaleTo(dur, 1.00f)));
            ml->runAction(CCEaseBackOut::create(CCRotateTo::create(dur, 0.f)));

        } else if (sty == "elastic-drop") {
            resolveOrigin(fp);
            ml->setPosition(fp + CCPoint(0.f, 320.f));
            ml->setScaleX(0.75f * m_fields->m_finalScaleX);
            ml->setScaleY(1.35f * m_fields->m_finalScaleY);

            float dur = 0.65f / spd;
            ml->runAction(CCEaseElasticOut::create(CCMoveTo::create(dur, fp), 0.45f));
            ml->runAction(CCEaseElasticOut::create(scaleTo(dur, 1.00f, 1.00f), 0.45f));

        } else if (sty == "glitch-shake") {
            resolveOrigin(fp);
            setScale(0.1f);
            ml->setPosition(fp);

            float dur = 0.45f / spd;
            ml->runAction(CCSequence::create(
                CCSpawn::create(scaleTo(dur * 0.15f, 1.15f, 0.85f), CCSkewTo::create(dur * 0.15f, 15.f, 5.f), nullptr),
                CCSpawn::create(scaleTo(dur * 0.15f, 0.85f, 1.20f), CCSkewTo::create(dur * 0.15f, -15.f, -5.f), nullptr),
                CCSpawn::create(scaleTo(dur * 0.15f, 1.05f, 0.95f), CCSkewTo::create(dur * 0.15f, 5.f, 2.f), nullptr),
                CCSpawn::create(scaleTo(dur * 0.15f, 0.98f, 1.02f), CCSkewTo::create(dur * 0.15f, -2.f, -1.f), nullptr),
                CCSpawn::create(scaleTo(dur * 0.40f, 1.00f, 1.00f), CCSkewTo::create(dur * 0.40f, 0.f, 0.f), nullptr),
                nullptr
            ));

        } else if (sty == "card-turn") {
            resolveOrigin(fp);
            ml->setScaleX(0.0f * m_fields->m_finalScaleX);
            ml->setScaleY(1.0f * m_fields->m_finalScaleY);
            ml->setPosition(fp);
            ml->setSkewY(15.f);

            float dur = 0.48f / spd;
            ml->runAction(CCEaseExponentialOut::create(scaleTo(dur, 1.00f, 1.00f)));
            ml->runAction(CCEaseExponentialOut::create(CCSkewTo::create(dur, 0.f, 0.f)));

        } else if (sty == "fly-spin") {
            resolveOrigin(fp);
            setScale(0.0f);
            ml->setRotation(-720.f);
            ml->setPosition(fp);

            float dur = 0.55f / spd;
            ml->runAction(CCEaseExponentialOut::create(scaleTo(dur, 1.00f)));
            ml->runAction(CCEaseExponentialOut::create(CCRotateTo::create(dur, 0.f)));

        } else {
            resolveOrigin(fp);
            setScale(0.60f);
            ml->setPosition(fp);
            float dur = 0.30f / spd;
            ml->runAction(CCEaseExponentialOut::create(scaleTo(dur, 1.00f)));
        }
    }

    void runExitAnimation() {
        auto* ml = m_mainLayer;
        if (!ml || !paimon::isDirectChildOf(this, ml)) { FLAlertLayer::keyBackClicked(); return; }

        auto scaleTo = [this](float duration, float x, float y = -1.f) {
            return CCScaleTo::create(duration, x * m_fields->m_finalScaleX,
                (y < 0.f ? x : y) * m_fields->m_finalScaleY);
        };
        ml->stopAllActions();
        this->stopAllActions();

        float       spd = getExitSpeed();
        std::string sty = getStyle();
        CCPoint     org = m_fields->m_origin;
        CCPoint     pos = ml->getPosition();
        if (org.x < 0.f) org = pos;

        float dur = 0.f;

        if (sty == "paimonUI") {
            dur = 0.16f / spd;
            ml->runAction(CCSpawn::create(
                CCEaseSineIn::create(scaleTo(dur, 0.96f)),
                CCEaseSineIn::create(CCMoveTo::create(dur, pos + CCPoint{0.f, -7.f})), nullptr));

        } else if (sty == "jelly") {
            dur = 0.25f / spd;
            auto exitSeq = CCSequence::create(
                CCEaseSineInOut::create(scaleTo(dur * 0.30f, 1.12f, 0.72f)),
                CCEaseExponentialIn::create(scaleTo(dur * 0.70f, 0.00f, 0.00f)),
                nullptr
            );
            ml->runAction(exitSeq);

        } else if (sty == "spiral") {
            dur = 0.32f / spd;
            ml->runAction(CCEaseBackIn::create(scaleTo(dur, 0.0f)));
            ml->runAction(CCEaseExponentialIn::create(CCRotateTo::create(dur, 180.f)));

        } else if (sty == "drop-bounce") {
            dur = 0.30f / spd;
            ml->runAction(CCSpawn::create(
                CCEaseExponentialIn::create(CCMoveTo::create(dur, pos + CCPoint(0.f, -280.f))),
                CCEaseExponentialIn::create(scaleTo(dur, 0.85f, 1.15f)),
                nullptr
            ));

        } else if (sty == "skew-pop") {
            dur = 0.25f / spd;
            ml->runAction(CCEaseBackIn::create(scaleTo(dur, 0.0f)));
            ml->runAction(CCEaseExponentialIn::create(CCSkewTo::create(dur, -22.f, -12.f)));

        } else if (sty == "slide-left") {
            dur = 0.24f / spd;
            ml->runAction(CCSpawn::create(
                CCEaseExponentialIn::create(CCMoveTo::create(dur, pos + CCPoint(160.f, 0.f))),
                CCEaseExponentialIn::create(scaleTo(dur, 0.92f)),
                nullptr
            ));

        } else if (sty == "slide-right") {
            dur = 0.24f / spd;
            ml->runAction(CCSpawn::create(
                CCEaseExponentialIn::create(CCMoveTo::create(dur, pos + CCPoint(-160.f, 0.f))),
                CCEaseExponentialIn::create(scaleTo(dur, 0.92f)),
                nullptr
            ));

        } else if (sty == "slide-up") {
            dur = 0.22f / spd;
            ml->runAction(CCSpawn::create(
                CCEaseExponentialIn::create(CCMoveTo::create(dur, pos + CCPoint(0.f, -80.f))),
                CCEaseExponentialIn::create(scaleTo(dur, 0.92f)),
                nullptr
            ));

        } else if (sty == "slide-down") {
            dur = 0.22f / spd;
            ml->runAction(CCSpawn::create(
                CCEaseExponentialIn::create(CCMoveTo::create(dur, pos + CCPoint(0.f, 80.f))),
                CCEaseExponentialIn::create(scaleTo(dur, 0.92f)),
                nullptr
            ));

        } else if (sty == "zoom-fade") {
            dur = 0.20f / spd;
            ml->runAction(CCEaseExponentialIn::create(scaleTo(dur, 0.55f)));

        } else if (sty == "elastic") {
            dur = 0.22f / spd;
            ml->runAction(CCEaseSineIn::create(scaleTo(dur, 0.0f)));

        } else if (sty == "bounce") {
            dur = 0.24f / spd;
            ml->runAction(CCEaseSineInOut::create(scaleTo(dur, 0.0f)));

        } else if (sty == "flip") {
            dur = 0.22f / spd;
            ml->runAction(CCEaseBackIn::create(scaleTo(dur, 0.0f, 1.0f)));

        } else if (sty == "fold") {
            dur = 0.22f / spd;
            ml->runAction(CCEaseBackIn::create(scaleTo(dur, 1.0f, 0.0f)));

        } else if (sty == "pop-rotate") {
            dur = 0.25f / spd;
            ml->runAction(CCEaseBackIn::create(scaleTo(dur, 0.0f)));
            ml->runAction(CCEaseBackIn::create(CCRotateTo::create(dur, 12.f)));

        } else if (sty == "elastic-drop") {
            dur = 0.35f / spd;
            ml->runAction(CCSpawn::create(
                CCEaseElasticIn::create(CCMoveTo::create(dur, pos + CCPoint(0.f, 320.f)), 0.45f),
                CCEaseElasticIn::create(scaleTo(dur, 0.75f, 1.35f), 0.45f),
                nullptr
            ));

        } else if (sty == "glitch-shake") {
            dur = 0.28f / spd;
            ml->runAction(CCSequence::create(
                CCSpawn::create(scaleTo(dur * 0.25f, 1.25f, 0.70f), CCSkewTo::create(dur * 0.25f, 20.f, 8.f), nullptr),
                CCSpawn::create(scaleTo(dur * 0.25f, 0.70f, 1.30f), CCSkewTo::create(dur * 0.25f, -20.f, -8.f), nullptr),
                CCSpawn::create(scaleTo(dur * 0.50f, 2.00f, 0.00f), CCSkewTo::create(dur * 0.50f, 0.f, 0.f), nullptr),
                nullptr
            ));

        } else if (sty == "card-turn") {
            dur = 0.28f / spd;
            ml->runAction(CCSpawn::create(
                CCEaseExponentialIn::create(scaleTo(dur, 0.00f, 1.00f)),
                CCEaseExponentialIn::create(CCSkewTo::create(dur, 15.f, 0.f)),
                nullptr
            ));

        } else if (sty == "fly-spin") {
            dur = 0.32f / spd;
            ml->runAction(CCEaseExponentialIn::create(scaleTo(dur, 0.0f)));
            ml->runAction(CCEaseExponentialIn::create(CCRotateTo::create(dur, 540.f)));

        } else {
            dur = 0.20f / spd;
            ml->runAction(CCEaseExponentialIn::create(scaleTo(dur, 0.60f)));
        }

        paimon::scheduleMainThreadDelay(dur + 0.01f,
            [self = Ref<FLAlertLayer>(this)]() {
                if (paimon::isRuntimeShuttingDown()) return;
                static_cast<PaimonDynamicPopupHook*>(self.data())->finishExit();
            });
    }

    void finishExit() {
        paimon::unmarkDynamicPopup(this);
        this->scheduleOnce(schedule_selector(PaimonDynamicPopupHook::deferredClose), 0.f);
    }

    void deferredClose(float) {
        auto self = Ref<FLAlertLayer>(this);
        // defer removal so a destructor cannot return into freed memory
        Loader::get()->queueInMainThread([self]() {
            if (paimon::isRuntimeShuttingDown() || !self || !self->getParent()) return;
            self->removeFromParentAndCleanup(true);
        });
    }

    $override
    void show() {
        paimon::transitions::dynamic::PanelShowGuard guard(this);
        paimon::transitions::dynamic::discardButton();
        m_fields->m_self = this;
        FLAlertLayer::show();

        if (m_mainLayer) {
            m_fields->m_finalPos = m_mainLayer->getPosition();
            m_fields->m_finalScaleX = m_mainLayer->getScaleX();
            m_fields->m_finalScaleY = m_mainLayer->getScaleY();
        }

        if (shouldApplyPopupBlur()) {
            paimon::popupblur::captureAndApply(this);
        }
        if (shouldAnimatePopup()) {
            runEntryAnimation();
        }
    }

    $override
    void keyBackClicked() {
        if (!shouldAnimateExit()) {
            float fadeDur = std::clamp(
                static_cast<float>(paimon::settings::popupblur::fadeDuration()),
                0.0f, 1.0f);
            paimon::popupblur::cleanupWithFade(this, fadeDur);
            FLAlertLayer::keyBackClicked();
            return;
        }
        this->removeFromParentAndCleanup(true);
    }

    bool deferAnimatedRemoval() {
        if (!shouldAnimateExit() || m_fields->m_exiting) {
            float fadeDur = std::clamp(
                static_cast<float>(paimon::settings::popupblur::fadeDuration()),
                0.0f, 1.0f);
            fadeOutAndRemoveBlur(fadeDur);
            return false;
        }
        m_fields->m_exiting = true;
        this->setKeypadEnabled(false);
        this->setTouchEnabled(false);
        disablePopupControls(m_mainLayer);

        // keep blur visible through the longer exit/fade duration
        float spd = getExitSpeed();
        float sty_dur_max = 0.25f / spd;
        float settingFade = std::clamp(
            static_cast<float>(paimon::settings::popupblur::fadeDuration()),
            0.0f, 1.0f);
        fadeOutAndRemoveBlur(std::max(sty_dur_max, settingFade));

        runExitAnimation();
        return true;
    }
};

// FLAlertLayer inherits removal from CCNode; it has no removal hook of its own.
class $modify(PaimonDynamicPopupRemoval, CCNode) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "cocos2d::CCNode::removeFromParentAndCleanup");
    }

    void removeFromParentAndCleanup(bool cleanup) {
        if (cleanup && getParent() && m_pUserObject && !paimon::isRuntimeShuttingDown()) {
            if (auto* popup = typeinfo_cast<FLAlertLayer*>(this);
                popup && paimon::isManagedDynamicPopup(popup)) {
                Ref<FLAlertLayer> keepAlive = popup;
                if (static_cast<PaimonDynamicPopupHook*>(popup)->deferAnimatedRemoval()) return;
                CCNode::removeFromParentAndCleanup(cleanup);
                return;
            }
        }
        CCNode::removeFromParentAndCleanup(cleanup);
    }
};


    // show() hooks cover classes bypassing flalertlayer::show

#include <Geode/binding/SetupShaderEffectPopup.hpp>

namespace {
bool isShaderRelatedPopup(cocos2d::CCNode* popup) {
    if (!popup) return false;
    // keep the live gameplay background for setupshadereffectpopup
    if (typeinfo_cast<SetupShaderEffectPopup*>(popup)) return true;
    return false;
}
}

class $modify(PaimonProfilePageBlur, ProfilePage) {
    $override
    void show() {
        paimon::transitions::dynamic::PanelShowGuard guard(this);
        ProfilePage::show();
        if (isEditorContextActive()) return;
        paimon::popupblur::captureAndApply(this);
    }

    $override
    void onClose(CCObject* sender) {
        float fadeDur = std::clamp(
            static_cast<float>(paimon::settings::popupblur::fadeDuration()),
            0.0f, 0.6f);
        paimon::popupblur::cleanupWithFade(this, fadeDur);
        ProfilePage::onClose(sender);
    }
};

class $modify(PaimonSetupTriggerPopupBlur, SetupTriggerPopup) {
    $override
    void show() {
        paimon::transitions::dynamic::PanelShowGuard guard(this);
        // setuptriggerpopup has many gd subclasses; avoid a base vmt hook
        SetupTriggerPopup::show();
        if (isEditorContextActive()) return;
        if (isShaderRelatedPopup(this)) return;
        paimon::popupblur::captureAndApply(this);
    }

    $override
    void keyBackClicked() {
        float fadeDur = std::clamp(
            static_cast<float>(paimon::settings::popupblur::fadeDuration()),
            0.0f, 0.6f);
        paimon::popupblur::cleanupWithFade(this, fadeDur);
        SetupTriggerPopup::keyBackClicked();
    }
};
