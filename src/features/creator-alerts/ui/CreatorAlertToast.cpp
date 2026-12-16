#include "CreatorAlertToast.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/ActivePauseLayer.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SafeText.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "PlatformIconHelper.hpp"

#include <Geode/binding/EditorPauseLayer.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/OverlayManager.hpp>
#include <Geode/utils/web.hpp>
#include <fmt/format.h>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace paimon::creatoralerts {

namespace {

namespace ui = paimon::ui;

constexpr float kCardW = 252.f;
constexpr float kCardH = 68.f;
constexpr float kMargin = 10.f;
constexpr float kEnterDur = 0.48f;
constexpr float kExitDur = 0.30f;
constexpr float kFastExitDur = 0.14f;
constexpr int kZOrder = 998600;
constexpr int kCardTouchPriority = -1000;
constexpr int kCloseTouchPriority = -1001;

float easeOutCubic(float t) {
    float u = 1.f - t;
    return 1.f - u * u * u;
}

float easeInCubic(float t) {
    return t * t * t;
}

float easeOutBack(float t, float s = 1.35f) {
    float u = t - 1.f;
    return 1.f + u * u * ((s + 1.f) * u + s);
}

float easeInBack(float t, float s = 1.2f) {
    return t * t * ((s + 1.f) * t - s);
}

bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

CircleBaseColor circleColorForPlatform(Platform p) {
    switch (p) {
        case Platform::Twitch: return CircleBaseColor::DarkPurple;
        case Platform::Kick: return CircleBaseColor::Green;
        case Platform::TikTok: return CircleBaseColor::Pink;
        case Platform::YouTube: return CircleBaseColor::Red;
    }
    return CircleBaseColor::DarkPurple;
}

char const* soundEffectFile() {
    auto* mod = Mod::get();
    if (!mod) return "chestClick.ogg";
    auto const val = mod->getSettingValue<std::string>("creator-alerts-sound");
    if (val == "none") return nullptr;
    if (val == "coin") return "gold01.ogg";
    if (val == "crystal") return "crystal01.ogg";
    return "chestClick.ogg";
}

bool shouldAutoDismissForGameplay() {
    if (paimon::isCaptureInProgress()) return true;
    if (auto* play = paimon::getLivePlayLayer()) {
        auto* mod = Mod::get();
        bool const allowPause = !mod || mod->getSettingValue<bool>("creator-alerts-in-pause");
        if (!allowPause) return true;
        if (!play->m_isPaused || paimon::findOpenPauseLayerInScene() == nullptr) {
            return true;
        }
    }
    if (LevelEditorLayer::get()) {
        auto* mod = Mod::get();
        bool const allowEditor = mod && mod->getSettingValue<bool>("creator-alerts-in-editor");
        if (!allowEditor) {
            auto* scene = CCDirector::get() ? CCDirector::get()->getRunningScene() : nullptr;
            bool const hasEditorPause = paimon::safeGetChildByType<EditorPauseLayer>(scene, 0) != nullptr;
            if (!hasEditorPause) return true;
        }
    }
    return false;
}

} // namespace

CreatorAlertToast* CreatorAlertToast::s_active = nullptr;

CreatorAlertToast* CreatorAlertToast::present(
    CreatorAlertEvent const& event,
    bool bypassSceneGate,
    std::function<void()> onFinished
) {
    if (paimon::isRuntimeShuttingDown()) return nullptr;
    if (s_active) {
        s_active->dismissFast();
    }

    auto* toast = new CreatorAlertToast();
    if (!toast->init(event, bypassSceneGate, std::move(onFinished))) {
        CC_SAFE_DELETE(toast);
        return nullptr;
    }
    toast->autorelease();

    if (auto* overlay = OverlayManager::get()) {
        overlay->addChild(toast, kZOrder);
    } else if (auto* scene = CCDirector::get() ? CCDirector::get()->getRunningScene() : nullptr) {
        scene->addChild(toast, 99998);
    } else {
        return nullptr;
    }
    s_active = toast;

    if (char const* sfx = soundEffectFile()) {
        if (auto* engine = FMODAudioEngine::sharedEngine()) {
            engine->playEffect(sfx);
        }
    }
    return toast;
}

bool CreatorAlertToast::init(
    CreatorAlertEvent const& event,
    bool bypassSceneGate,
    std::function<void()> onFinished
) {
    if (!CCNodeRGBA::init()) return false;
    m_event = event;
    m_bypassSceneGate = bypassSceneGate;
    m_onFinished = std::move(onFinished);

    auto* mod = Mod::get();
    float dur = mod ? static_cast<float>(mod->getSettingValue<double>("creator-alerts-duration")) : 6.f;
    m_holdDuration = std::isfinite(dur) ? std::clamp(dur, 2.f, 15.f) : 6.f;

    auto const win = CCDirector::get()->getWinSize();
    m_restPos = CCPoint{win.width - kMargin - kCardW * 0.5f, win.height - kMargin - kCardH * 0.5f};
    m_slideOffset = paimon::ui::motionEnabled() ? CCPoint{kCardW + kMargin * 2.f, 0.f} : CCPointZero;

    this->setID("creator-alert-toast"_spr);
    this->setContentSize({kCardW, kCardH});
    this->setAnchorPoint({0.5f, 0.5f});
    this->ignoreAnchorPointForPosition(false);
    this->setPosition(m_restPos + m_slideOffset);

    buildVisuals();
    buildMenus();
    captureFade();
    applyAlpha(0.f, 0.f);

    float const enterDur = paimon::ui::motionEnabled() ? kEnterDur : 0.14f;
    toPhase(Phase::In, enterDur);
    return true;
}

void CreatorAlertToast::buildVisuals() {
    auto const accent = platformColor(m_event.platform);
    bool const es = isSpanish();

    // Native GD brown window frame (GJ_square01.png) + recessed square02b well
    if (auto* frame = geode::NineSlice::create("GJ_square01.png")) {
        frame->setScaleMultiplier(0.55f);
        frame->setContentSize({kCardW, kCardH});
        frame->setAnchorPoint({0.5f, 0.5f});
        frame->setPosition({kCardW * 0.5f, kCardH * 0.5f});
        this->addChild(frame, 1);
    }

    if (auto* inset = ui::makeInset({kCardW - 14.f, kCardH - 14.f}, 95)) {
        inset->setPosition({7.f, 7.f});
        this->addChild(inset, 2);
    }

    // Left platform icon (direct vanilla/mod social icon without colored circle frame; fallback uses CircleButtonSprite)
    m_iconRestPos = CCPoint{28.f, kCardH * 0.5f + 5.f};
    m_iconHolder = CCNode::create();
    m_iconHolder->setPosition(m_iconRestPos);
    this->addChild(m_iconHolder, 4);

    if (auto* spr = createPlatformIconSprite(m_event.platform, 32.f)) {
        m_iconHolder->addChild(spr);
    } else {
        auto* tag = CCLabelBMFont::create(platformShortTag(m_event.platform), "bigFont.fnt");
        tag->setColor({255, 255, 255});
        if (auto* circle = CircleButtonSprite::create(
                tag, circleColorForPlatform(m_event.platform), CircleBaseSize::Medium)) {
            circle->setTopRelativeScale(0.76f);
            float const maxD = std::max(circle->getContentWidth(), circle->getContentHeight());
            if (maxD > 1.f) circle->setScale(31.f / maxD);
            m_iconHolder->addChild(circle);
        } else {
            m_iconHolder->addChild(tag);
        }
    }

    // Native GD mini ButtonSprite badge under the icon ("LIVE" / "NEW")
    m_badgeBaseScale = 0.34f;
    m_kindBadge = ui::makeButtonSprite(
        m_event.isLive ? "LIVE" : (es ? "NUEVO" : "NEW"),
        m_event.isLive ? ui::Btn::Red : ui::Btn::Cyan,
        38.f, m_badgeBaseScale, "goldFont.fnt"
    );
    if (m_kindBadge) {
        m_kindBadge->setPosition({28.f, 15.f});
        this->addChild(m_kindBadge, 5);
    }

    // Right content container (staggered reveal)
    m_contentHolder = CCNode::create();
    m_contentHolder->setContentSize({kCardW, kCardH});
    m_contentHolder->setAnchorPoint({0.f, 0.f});
    m_contentHolder->setPosition({0.f, 0.f});
    this->addChild(m_contentHolder, 4);

    float const textX = 52.f;
    float const maxTextW = kCardW - textX - 24.f;

    std::string topText = fmt::format(
        "{} | {}",
        m_event.isLive ? (es ? "EN VIVO" : "LIVE") : (es ? "SUBIDA" : "UPLOAD"),
        platformDisplayName(m_event.platform)
    );
    if (m_event.isLive && m_event.viewers > 0) {
        topText += fmt::format(" ({})", m_event.viewers);
    }

    auto* topLbl = CCLabelBMFont::create(topText.c_str(), "goldFont.fnt");
    topLbl->setAnchorPoint({0.f, 0.5f});
    topLbl->setPosition({textX, kCardH - 16.f});
    topLbl->limitLabelWidth(maxTextW, 0.36f, 0.18f);
    m_contentHolder->addChild(topLbl);

    std::string who = paimon::text::sanitizeDisplayText(
        m_event.creatorName.empty() ? m_event.handle : m_event.creatorName, 32
    );
    auto* nameLbl = CCLabelBMFont::create(who.c_str(), "bigFont.fnt");
    nameLbl->setAnchorPoint({0.f, 0.5f});
    nameLbl->setPosition({textX, kCardH * 0.5f + 3.f});
    nameLbl->limitLabelWidth(maxTextW, 0.42f, 0.20f);
    m_contentHolder->addChild(nameLbl);

    float const divW = kCardW - textX - 24.f;
    if (auto* divider = ui::makeDivider(divW, ui::palette::gold, 115)) {
        divider->setPosition({textX + divW * 0.5f, kCardH * 0.5f - 6.5f});
        m_contentHolder->addChild(divider);
    }

    std::string titleStr = paimon::text::sanitizeDisplayText(m_event.title, 72);
    if (titleStr.empty()) {
        titleStr = es ? "Haz clic para abrir" : "Click to open";
    }
    auto* titleLbl = CCLabelBMFont::create(titleStr.c_str(), "chatFont.fnt");
    titleLbl->setAnchorPoint({0.f, 0.5f});
    titleLbl->setPosition({textX, 17.5f});
    titleLbl->setColor({235, 240, 250});
    titleLbl->limitLabelWidth(divW, 0.54f, 0.28f);
    m_contentHolder->addChild(titleLbl);

    // Subtle right open-link cue (native GJ_arrow_03_001.png)
    if (auto* arrow = paimon::SpriteHelper::safeCreateWithFrameName("GJ_arrow_03_001.png")) {
        arrow->setFlipX(true);
        arrow->setScale(0.32f);
        arrow->setOpacity(185);
        m_arrowRestX = kCardW - 15.f;
        arrow->setPosition({m_arrowRestX, kCardH * 0.5f - 1.f});
        m_contentHolder->addChild(arrow);
        m_arrowSprite = arrow;
    }

    // Native GD floorLine_001.png countdown bar at the bottom
    m_barMaxW = kCardW - 22.f;
    if (auto* track = paimon::SpriteHelper::safeCreateWithFrameName("floorLine_001.png")) {
        float const rawW = std::max(1.f, track->getContentSize().width);
        track->setAnchorPoint({0.f, 0.5f});
        track->setPosition({11.f, 8.5f});
        track->setScaleX(m_barMaxW / rawW);
        track->setScaleY(1.2f);
        track->setColor({20, 12, 8});
        track->setOpacity(150);
        this->addChild(track, 3);
    }

    if (auto* fill = paimon::SpriteHelper::safeCreateWithFrameName("floorLine_001.png")) {
        float const rawW = std::max(1.f, fill->getContentSize().width);
        m_barBaseScaleX = m_barMaxW / rawW;
        fill->setAnchorPoint({0.f, 0.5f});
        fill->setPosition({11.f, 8.5f});
        fill->setScaleX(m_barBaseScaleX);
        fill->setScaleY(1.2f);
        fill->setColor(accent);
        fill->setOpacity(240);
        this->addChild(fill, 4);
        m_barFill = fill;
    }
}

void CreatorAlertToast::buildMenus() {
    m_cardMenu = CCMenu::create();
    m_cardMenu->setPosition({0.f, 0.f});
    m_cardMenu->setContentSize({kCardW, kCardH});
    this->addChild(m_cardMenu, 6);

    auto* hitArea = CCNode::create();
    hitArea->setContentSize({kCardW, kCardH});
    auto* cardBtn = CCMenuItemSpriteExtra::create(
        hitArea, this, menu_selector(CreatorAlertToast::onOpenUrl)
    );
    cardBtn->setPosition({kCardW * 0.5f, kCardH * 0.5f});
    cardBtn->m_scaleMultiplier = 1.015f;
    m_cardMenu->addChild(cardBtn);

    m_closeMenu = CCMenu::create();
    m_closeMenu->setPosition({0.f, 0.f});
    m_closeMenu->setContentSize({kCardW, kCardH});
    this->addChild(m_closeMenu, 7);

    auto* closeSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_closeBtn_001.png");
    if (!closeSpr) closeSpr = CCSprite::create();
    auto* closeBtn = CCMenuItemSpriteExtra::create(
        closeSpr, this, menu_selector(CreatorAlertToast::onDismiss)
    );
    float const maxD = std::max(closeSpr->getContentWidth(), closeSpr->getContentHeight());
    float const closeScale = maxD > 1.f ? (17.f / maxD) : 0.42f;
    closeBtn->setScale(closeScale);
    closeBtn->m_baseScale = closeScale;
    closeBtn->setPosition({kCardW - 6.f, kCardH - 6.f});
    m_closeMenu->addChild(closeBtn);
}

void CreatorAlertToast::captureFade() {
    m_fadeFrame.clear();
    m_fadeContent.clear();
    auto walk = [&](auto const& self, CCNode* node, bool inContent) -> void {
        if (!node) return;
        bool const isContent = inContent || (node == m_contentHolder);
        if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node)) {
            if (node != this) {
                if (isContent) m_fadeContent.emplace_back(node, rgba->getOpacity());
                else m_fadeFrame.emplace_back(node, rgba->getOpacity());
            }
        }
        if (auto* kids = node->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(kids)) {
                self(self, child, isContent);
            }
        }
    };
    walk(walk, this, false);
}

void CreatorAlertToast::applyAlpha(float alpha, float contentAlpha) {
    float const a = std::clamp(alpha, 0.f, 1.f);
    float const c = a * std::clamp(contentAlpha, 0.f, 1.f);
    for (auto& [node, base] : m_fadeFrame) {
        if (!node) continue;
        if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node.data())) {
            rgba->setOpacity(static_cast<GLubyte>(base * a));
        }
    }
    for (auto& [node, base] : m_fadeContent) {
        if (!node) continue;
        if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node.data())) {
            rgba->setOpacity(static_cast<GLubyte>(base * c));
        }
    }
}

void CreatorAlertToast::onEnter() {
    CCNodeRGBA::onEnter();
    if (!m_priorityQueued) {
        m_priorityQueued = true;
        Ref<CreatorAlertToast> self = this;
        Loader::get()->queueInMainThread([self] {
            if (self->m_finished) return;
            if (self->m_cardMenu && self->m_cardMenu->getParent()) {
                self->m_cardMenu->setTouchPriority(kCardTouchPriority);
            }
            if (self->m_closeMenu && self->m_closeMenu->getParent()) {
                self->m_closeMenu->setTouchPriority(kCloseTouchPriority);
            }
        });
    }
    this->schedule(schedule_selector(CreatorAlertToast::tick));
}

void CreatorAlertToast::toPhase(Phase phase, float duration) {
    m_phase = phase;
    m_phaseTime = 0.f;
    m_phaseDuration = std::max(0.05f, duration);
}

void CreatorAlertToast::dismissFast() {
    if (m_finished) return;
    if (m_phase != Phase::Out) {
        toPhase(Phase::Out, kFastExitDur);
    }
}

void CreatorAlertToast::tick(float dt) {
    if (m_finished) return;
    m_elapsed += dt;
    m_phaseTime += dt;

    if (!m_bypassSceneGate && m_phase != Phase::Out && shouldAutoDismissForGameplay()) {
        dismissFast();
    }

    bool const motion = paimon::ui::motionEnabled();
    float const t = std::clamp(m_phaseTime / m_phaseDuration, 0.f, 1.f);

    switch (m_phase) {
        case Phase::In: {
            if (motion) {
                float const slideP = easeOutBack(t, 1.35f);
                float const stretch = (1.f - easeOutCubic(t)) * 0.055f;
                this->setPosition(m_restPos + m_slideOffset * (1.f - slideP));
                this->setScaleX(1.f + stretch);
                this->setScaleY(1.f - stretch * 0.7f);

                float const iconT = std::clamp((t - 0.14f) / 0.86f, 0.f, 1.f);
                float const iconPop = easeOutBack(iconT, 1.6f);
                if (m_iconHolder) {
                    m_iconHolder->setScale(0.55f + 0.45f * iconPop);
                    m_iconHolder->setRotation(-12.f * (1.f - easeOutCubic(iconT)));
                    m_iconHolder->setPosition(m_iconRestPos);
                }
                if (m_kindBadge) {
                    m_kindBadge->setScale(m_badgeBaseScale * (0.65f + 0.35f * iconPop));
                }

                float const contentT = std::clamp((t - 0.10f) / 0.90f, 0.f, 1.f);
                float const contentP = easeOutCubic(contentT);
                if (m_contentHolder) {
                    m_contentHolder->setPositionX(14.f * (1.f - contentP));
                }
                this->applyAlpha(easeOutCubic(std::min(t * 1.45f, 1.f)), contentP);
            } else {
                this->setPosition(m_restPos);
                this->setScale(1.f);
                if (m_iconHolder) {
                    m_iconHolder->setScale(1.f);
                    m_iconHolder->setRotation(0.f);
                    m_iconHolder->setPosition(m_iconRestPos);
                }
                if (m_kindBadge) m_kindBadge->setScale(m_badgeBaseScale);
                if (m_contentHolder) m_contentHolder->setPositionX(0.f);
                this->applyAlpha(t, t);
            }
            if (t >= 1.f) toPhase(Phase::Hold, m_holdDuration);
            break;
        }
        case Phase::Hold: {
            this->setPosition(m_restPos);
            this->setScale(1.f);
            if (m_contentHolder) m_contentHolder->setPositionX(0.f);
            this->applyAlpha(1.f, 1.f);

            if (motion) {
                if (m_iconHolder) {
                    m_iconHolder->setScale(1.f);
                    m_iconHolder->setRotation(0.f);
                    m_iconHolder->setPosition({
                        m_iconRestPos.x,
                        m_iconRestPos.y + std::sin(m_elapsed * 3.0f) * 1.8f,
                    });
                }
                if (m_kindBadge && m_event.isLive) {
                    m_kindBadge->setScale(m_badgeBaseScale * (1.f + 0.045f * std::sin(m_elapsed * 5.2f)));
                }
                if (m_arrowSprite) {
                    m_arrowSprite->setPositionX(m_arrowRestX + std::sin(m_elapsed * 3.6f) * 1.2f);
                }
            }

            if (m_barFill) {
                m_barFill->setScaleX(m_barBaseScaleX * std::max(0.f, 1.f - t));
            }
            if (t >= 1.f) toPhase(Phase::Out, motion ? kExitDur : 0.14f);
            break;
        }
        case Phase::Out: {
            if (motion) {
                float const slideP = easeInBack(t, 1.1f);
                float const fade = 1.f - easeInCubic(std::min(t * 1.15f, 1.f));
                this->setPosition(m_restPos + m_slideOffset * slideP);
                this->setScale(1.f - 0.05f * easeInCubic(t));
                this->applyAlpha(fade, fade);
            } else {
                this->setPosition(m_restPos);
                this->applyAlpha(1.f - t, 1.f - t);
            }
            if (t >= 1.f) finish();
            break;
        }
    }
}

CreatorAlertToast::~CreatorAlertToast() {
    if (s_active == this) s_active = nullptr;
}

void CreatorAlertToast::onExit() {
    this->unschedule(schedule_selector(CreatorAlertToast::tick));
    if (s_active == this) s_active = nullptr;
    CCNodeRGBA::onExit();
}

void CreatorAlertToast::cleanup() {
    this->unschedule(schedule_selector(CreatorAlertToast::tick));
    if (s_active == this) s_active = nullptr;
    CCNodeRGBA::cleanup();
}

void CreatorAlertToast::finish() {
    if (m_finished) return;
    m_finished = true;
    this->unschedule(schedule_selector(CreatorAlertToast::tick));
    if (m_cardMenu) m_cardMenu->setEnabled(false);
    if (m_closeMenu) m_closeMenu->setEnabled(false);
    if (s_active == this) s_active = nullptr;

    auto cb = std::move(m_onFinished);
    m_onFinished = nullptr;

    Ref<CreatorAlertToast> self = this;
    Loader::get()->queueInMainThread([self, cb = std::move(cb)] {
        self->removeFromParent();
        if (cb) cb();
    });
}

void CreatorAlertToast::onOpenUrl(CCObject*) {
    if (m_finished) return;
    if (!m_event.url.empty()) {
        geode::utils::web::openLinkInBrowser(m_event.url);
    }
    if (m_cardMenu) m_cardMenu->setEnabled(false);
    if (m_closeMenu) m_closeMenu->setEnabled(false);
    dismissFast();
}

void CreatorAlertToast::onDismiss(CCObject*) {
    if (m_finished) return;
    if (m_cardMenu) m_cardMenu->setEnabled(false);
    if (m_closeMenu) m_closeMenu->setEnabled(false);
    dismissFast();
}

} // namespace paimon::creatoralerts
