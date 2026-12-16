#include "ProfileSettingsPopup.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/Localization.hpp"
#include "../../global-icon/services/GlobalIconService.hpp"
#include "../../global-icon/ui/GlobalIconLinkPopup.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../user-status/ui/UserStatusPopup.hpp"
#include "../../../framework/compat/ModCompat.hpp"
#include <Geode/binding/GameManager.hpp>
#include <Geode/ui/PopupManager.hpp>

using namespace geode::prelude;
using namespace cocos2d;

ProfileSettingsPopup* ProfileSettingsPopup::create(int accountID) {
    auto ret = new ProfileSettingsPopup();
    if (ret && ret->init(accountID)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ProfileSettingsPopup::init(int accountID) {
    if (!PaimonPopup::init(370.f, 185.f)) return false;

    m_accountID = accountID;

    this->setTitle(Localization::get().getString("profilesettings.title").c_str());

    auto content = m_mainLayer->getContentSize();
    float cx = content.width / 2.f;
    float cy = content.height / 2.f;

    auto menu = CCMenu::create();
    menu->setPosition({0, 0});
    m_mainLayer->addChild(menu);

    auto optionsInset = paimon::ui::makeInset({content.width - 28.f, content.height - 56.f}, 85);
    optionsInset->setPosition({14.f, 12.f});
    m_mainLayer->addChild(optionsInset, -1);

    float colSpacing = 74.f;
    float rowSpacing = 48.f;
    float topRowY = cy + 10.f;
    float botRowY = cy - rowSpacing + 10.f;
    float labelOffsetY = -23.f;
    float topOffset = 37.f;

    {
        auto spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_musicOnBtn_001.png");
        if (!spr) spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_playMusicBtn_001.png");
        if (!spr) spr = CCSprite::create();
        float maxDim = std::max(spr->getContentWidth(), spr->getContentHeight());
        if (maxDim > 0) spr->setScale(32.f / maxDim);

        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(ProfileSettingsPopup::onConfigureMusic));
        btn->setPosition({cx - topOffset * 3.f, topRowY});
        btn->setID("music-button"_spr);
        menu->addChild(btn);

        auto label = CCLabelBMFont::create(Localization::get().getString("profilesettings.music_label").c_str(), "bigFont.fnt");
        label->setScale(0.28f);
        label->setPosition({cx - topOffset * 3.f, topRowY + labelOffsetY});
        m_mainLayer->addChild(label);
    }

    {
        auto spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starBtn_001.png");
        if (!spr) spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_collectible_goldKey_001.png");
        if (!spr) spr = CCSprite::create();
        float maxDim = std::max(spr->getContentWidth(), spr->getContentHeight());
        if (maxDim > 0) spr->setScale(32.f / maxDim);

        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(ProfileSettingsPopup::onConfigureBadge));
        btn->setPosition({cx - topOffset, topRowY});
        btn->setID("badge-button"_spr);
        menu->addChild(btn);

        auto label = CCLabelBMFont::create(Localization::get().getString("profilesettings.badge_label").c_str(), "bigFont.fnt");
        label->setScale(0.28f);
        label->setPosition({cx - topOffset, topRowY + labelOffsetY});
        m_mainLayer->addChild(label);
    }

    {
        auto spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_duplicateBtn_001.png");
        if (!spr) spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_editBtn_001.png");
        if (!spr) spr = CCSprite::create();
        float maxDim = std::max(spr->getContentWidth(), spr->getContentHeight());
        if (maxDim > 0) spr->setScale(32.f / maxDim);

        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(ProfileSettingsPopup::onAddProfileImg));
        btn->setPosition({cx + topOffset, topRowY});
        btn->setID("image-button"_spr);
        menu->addChild(btn);

        auto label = CCLabelBMFont::create(Localization::get().getString("profilesettings.image_label").c_str(), "bigFont.fnt");
        label->setScale(0.28f);
        label->setPosition({cx + topOffset, topRowY + labelOffsetY});
        m_mainLayer->addChild(label);
    }

    {
        auto spr = paimon::SpriteHelper::safeCreate("paim_dock_bell.png"_spr);
        if (!spr) spr = paimon::SpriteHelper::safeCreateWithFrameName("accountBtn_requests_001.png");
        if (!spr) spr = CCSprite::create();
        float maxDim = std::max(spr->getContentWidth(), spr->getContentHeight());
        if (maxDim > 0) spr->setScale(30.f / maxDim);

        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(ProfileSettingsPopup::onConfigureSocials));
        btn->setPosition({cx + topOffset * 3.f, topRowY});
        btn->setID("socials-alerts-button"_spr);
        menu->addChild(btn);

        bool es = Localization::get().getLanguage() == Localization::Language::SPANISH;
        auto label = CCLabelBMFont::create(es ? "Redes" : "Socials", "bigFont.fnt");
        label->setScale(0.28f);
        label->setPosition({cx + topOffset * 3.f, topRowY + labelOffsetY});
        m_mainLayer->addChild(label);
    }

    {
        auto spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_colorBtn_001.png");
        if (!spr) spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_paintBtn_001.png");
        if (!spr) spr = CCSprite::create();
        float maxDim = std::max(spr->getContentWidth(), spr->getContentHeight());
        if (maxDim > 0) spr->setScale(32.f / maxDim);

        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(ProfileSettingsPopup::onConfigureCommentBg));
        btn->setPosition({cx - colSpacing, botRowY});
        btn->setID("commentbg-button"_spr);
        menu->addChild(btn);

        auto label = CCLabelBMFont::create(Localization::get().getString("profilesettings.comment_label").c_str(), "bigFont.fnt");
        label->setScale(0.30f);
        label->setPosition({cx - colSpacing, botRowY + labelOffsetY});
        m_mainLayer->addChild(label);
    }

    {
        auto spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_profileButton_001.png");
        if (!spr) spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_menuBtn_001.png");
        if (!spr) spr = CCSprite::create();
        float maxDim = std::max(spr->getContentWidth(), spr->getContentHeight());
        if (maxDim > 0) spr->setScale(32.f / maxDim);

        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(ProfileSettingsPopup::onConfigureStatus));
        btn->setPosition({cx, botRowY});
        btn->setID("status-button"_spr);
        menu->addChild(btn);

        bool es = Localization::get().getLanguage() == Localization::Language::SPANISH;
        auto label = CCLabelBMFont::create(es ? "Estado" : "Status", "bigFont.fnt");
        label->setScale(0.30f);
        label->setPosition({cx, botRowY + labelOffsetY});
        m_mainLayer->addChild(label);
    }

    {
        m_globalIconEnabled = paimon::globalicon::GlobalIconService::isEnabledLocally();

        auto gm = GameManager::sharedState();
        if (gm) {
            m_globalIconColor1 = gm->colorForIdx(gm->getPlayerColor());
            m_globalIconColor2 = gm->colorForIdx(gm->getPlayerColor2());
        }

        auto iconSpr = SimplePlayer::create(0);
        if (iconSpr) {
            iconSpr->updatePlayerFrame(gm ? gm->getPlayerFrame() : 1, IconType::Cube);
            float maxDim = std::max(iconSpr->getContentWidth(), iconSpr->getContentHeight());
            if (maxDim > 0) iconSpr->setScale(28.f / maxDim);
        }
        m_globalIconSprite = iconSpr;

        auto hit = CCLayerColor::create(ccc4(0, 0, 0, 0), 34.f, 34.f);
        hit->ignoreAnchorPointForPosition(false);
        hit->setAnchorPoint({0.5f, 0.5f});

        auto btn = CCMenuItemSpriteExtra::create(hit, this, menu_selector(ProfileSettingsPopup::onToggleGlobalIcon));
        btn->setContentSize({34.f, 34.f});
        if (iconSpr) {
            iconSpr->setPosition({17.f, 17.f});
            btn->addChild(iconSpr);
        }
        btn->setPosition({cx + colSpacing, botRowY});
        btn->setID("globalicon-button"_spr);
        menu->addChild(btn);

        auto label = CCLabelBMFont::create(Localization::get().getString("profilesettings.globalicon_label").c_str(), "bigFont.fnt");
        label->setScale(0.30f);
        label->setPosition({cx + colSpacing, botRowY + labelOffsetY});
        m_mainLayer->addChild(label);

        applyGlobalIconColor();
    }

    {
        auto spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_infoIcon_001.png");
        if (!spr) spr = CCSprite::create();
        float maxDim = std::max(spr->getContentWidth(), spr->getContentHeight());
        if (maxDim > 0) spr->setScale(20.f / maxDim);

        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(ProfileSettingsPopup::onInfo));
        btn->setPosition({content.width - 16.f, content.height - 16.f});
        btn->setID("info-button"_spr);
        menu->addChild(btn);
    }

    this->setZOrder(10500);
    this->setID("profile-settings-popup"_spr);
    paimon::markDynamicPopup(this);
    return true;
}

void ProfileSettingsPopup::onConfigureMusic(CCObject*) {
    auto cb = m_onMusicCallback;
    this->onClose(nullptr);
    if (cb) cb();
}

void ProfileSettingsPopup::onConfigureBadge(CCObject*) {
    auto cb = m_onBadgeCallback;
    this->onClose(nullptr);
    if (cb) cb();
}

void ProfileSettingsPopup::onAddProfileImg(CCObject*) {
    auto cb = m_onImageCallback;
    this->onClose(nullptr);
    if (cb) cb();
}

void ProfileSettingsPopup::onConfigureCommentBg(CCObject*) {
    auto cb = m_onCommentBgCallback;
    this->onClose(nullptr);
    if (cb) cb();
}

void ProfileSettingsPopup::onConfigureStatus(CCObject*) {
    this->onClose(nullptr);
    if (auto* popup = paimon::status::UserStatusPopup::createSelf()) {
        popup->show();
    }
}

void ProfileSettingsPopup::onConfigureSocials(CCObject*) {
    auto cb = m_onSocialsCallback;
    this->onClose(nullptr);
    if (cb) cb();
}

void ProfileSettingsPopup::applyGlobalIconColor() {
    if (!m_globalIconSprite) return;
    if (m_globalIconEnabled) {
        m_globalIconSprite->setColor(m_globalIconColor1);
        m_globalIconSprite->setSecondColor(m_globalIconColor2);
    } else {
        m_globalIconSprite->setColor({120, 120, 120});
        m_globalIconSprite->setSecondColor({90, 90, 90});
    }
}

void ProfileSettingsPopup::onToggleGlobalIcon(CCObject*) {
    // vanilla icons and gradients do not need more icons; only custom textures do,
    // and the link popup greys that row out by itself.
    WeakRef<ProfileSettingsPopup> self = this;
    auto* popup = paimon::globalicon::GlobalIconLinkPopup::create(
        paimon::globalicon::GlobalIconService::savedOptions(), m_globalIconEnabled,
        [self](bool link, paimon::globalicon::LinkOptions options) {
            auto popup = self.lock();
            if (!popup) return;
            popup->m_globalIconEnabled = link;
            popup->applyGlobalIconColor();
            if (popup->m_onGlobalIconCallback) popup->m_onGlobalIconCallback(link, options);
        });
    paimon::community::showOnTop(popup);
}

void ProfileSettingsPopup::onInfo(CCObject*) {
    PopupManager::get().alert(
        Localization::get().getString("profilesettings.info_title"),
        Localization::get().getString("profilesettings.info_body"),
        Localization::get().getString("profilesettings.info_ok")
    ).showInstant();
}
