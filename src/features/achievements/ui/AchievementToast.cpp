#include "AchievementToast.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <fmt/format.h>
#include <algorithm>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::achievements {

namespace {

constexpr int kToastZOrder = 1000;
constexpr float kToastW = 286.f;
constexpr float kToastH = 62.f;
constexpr float kTopMargin = 12.f;

bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

CCNode* makeMiniSnowmanBadge(float size) {
    auto* root = CCNode::create();
    root->setContentSize({size, size});
    root->setAnchorPoint({0.5f, 0.5f});

    if (auto* bg = paimon::ui::makeInset({size, size}, 120, {24, 52, 86})) {
        root->addChild(bg, 0);
    }

    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_snowball_001.png")) {
        icon->setScale(std::min((size * 0.65f) / std::max(1.f, icon->getContentWidth()), 1.f));
        icon->setPosition({size * 0.5f, size * 0.5f});
        root->addChild(icon, 1);
    } else if (auto* star = paimon::SpriteHelper::safeCreateWithFrameName("GJ_achBtn_001.png")) {
        star->setScale(std::min((size * 0.72f) / std::max(1.f, star->getContentWidth()), 1.f));
        star->setPosition({size * 0.5f, size * 0.5f});
        root->addChild(star, 1);
    } else if (auto* fallback = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png")) {
        fallback->setColor({120, 235, 255});
        fallback->setScale(std::min((size * 0.68f) / std::max(1.f, fallback->getContentWidth()), 1.f));
        fallback->setPosition({size * 0.5f, size * 0.5f});
        root->addChild(fallback, 1);
    }
    return root;
}

} // namespace

void AchievementToast::present(std::string const& title, int points, bool seasonal) {
    if (paimon::isRuntimeShuttingDown()) return;
    auto* dir = CCDirector::sharedDirector();
    if (!dir) return;
    auto* scene = dir->getRunningScene();
    if (!scene) return;

    auto* toast = create(title, points, seasonal);
    if (!toast) return;

    auto const win = dir->getWinSize();
    float const targetY = win.height - kTopMargin - kToastH * 0.5f;
    toast->setPosition({win.width * 0.5f, win.height + kToastH * 0.5f + 14.f});
    toast->slideDown(0.10f, 3.2f, targetY);
    scene->addChild(toast, kToastZOrder);

    paimon::scheduleMainThreadDelay(0.15f, []() {
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto* audio = FMODAudioEngine::sharedEngine()) {
            audio->playEffect("achievement_01.ogg");
        }
    });
}

AchievementToast* AchievementToast::create(std::string const& title, int points, bool seasonal) {
    auto* ret = new AchievementToast();
    if (ret && ret->init(title, points, seasonal)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool AchievementToast::init(std::string const& title, int points, bool seasonal) {
    if (!CCNode::init()) return false;

    bool const es = isSpanish();
    this->setContentSize({kToastW, kToastH});
    this->setAnchorPoint({0.5f, 0.5f});
    this->setID("paimon-achievement-toast"_spr);

    if (auto* panel = geode::NineSlice::create("GJ_square02.png")) {
        panel->setScaleMultiplier(0.58f);
        panel->setContentSize({kToastW, kToastH});
        panel->setAnchorPoint({0.f, 0.f});
        panel->setPosition({0.f, 0.f});
        this->addChild(panel, -3);
    }

    if (auto* inset = paimon::ui::makeInset({kToastW - 14.f, kToastH - 14.f}, 115)) {
        inset->setPosition({7.f, 7.f});
        this->addChild(inset, -2);
    }

    ccColor3B const accent = seasonal ? ccColor3B{95, 230, 255} : paimon::ui::palette::gold;
    auto* strip = CCLayerColor::create({accent.r, accent.g, accent.b, 210}, kToastW - 22.f, 2.5f);
    strip->setPosition({11.f, 8.f});
    this->addChild(strip, -1);

    if (auto* badge = makeMiniSnowmanBadge(38.f)) {
        badge->setPosition({34.f, kToastH * 0.5f + 1.f});
        this->addChild(badge, 2);
    }

    float const textX = 62.f;
    float const textW = kToastW - textX - 14.f;

    auto* header = CCLabelBMFont::create(
        es ? "Logro Desbloqueado!" : "Achievement Unlocked!",
        "goldFont.fnt"
    );
    if (header) {
        header->setAnchorPoint({0.f, 0.5f});
        header->limitLabelWidth(textW, 0.44f, 0.16f);
        header->setPosition({textX, kToastH - 18.f});
        this->addChild(header, 2);
    }

    auto* nameLbl = CCLabelBMFont::create(title.c_str(), "bigFont.fnt");
    if (nameLbl) {
        nameLbl->setColor(accent);
        nameLbl->setAnchorPoint({0.f, 0.5f});
        nameLbl->limitLabelWidth(textW, 0.42f, 0.16f);
        nameLbl->setPosition({textX, kToastH * 0.5f - 2.f});
        this->addChild(nameLbl, 2);
    }

    std::string const sub = fmt::format(
        "+{} pts - {}",
        std::max(0, points),
        es ? "Sincronizado" : "Synced"
    );
    auto* subLbl = CCLabelBMFont::create(sub.c_str(), "bigFont.fnt");
    if (subLbl) {
        subLbl->setColor({210, 230, 245});
        subLbl->setAnchorPoint({0.f, 0.5f});
        subLbl->limitLabelWidth(textW, 0.25f, 0.14f);
        subLbl->setPosition({textX, 15.f});
        this->addChild(subLbl, 2);
    }

    return true;
}

void AchievementToast::slideDown(float delay, float hold, float targetY) {
    float const startY = this->getPositionY();
    float const cx = this->getPositionX();
    this->runAction(CCSequence::create(
        CCDelayTime::create(delay),
        CCEaseBackOut::create(CCMoveTo::create(0.45f, ccp(cx, targetY))),
        CCDelayTime::create(hold),
        CCEaseBackIn::create(CCMoveTo::create(0.35f, ccp(cx, startY))),
        CCRemoveSelf::create(),
        nullptr
    ));
}

} // namespace paimon::achievements
