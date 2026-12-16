#pragma once
#include "../../../ui/PaimonPopup.hpp"
#include "../../global-icon/GlobalIconTypes.hpp"
#include <Geode/Geode.hpp>

class ProfileSettingsPopup : public PaimonPopup {
protected:
    int m_accountID = 0;
    geode::CopyableFunction<void()> m_onMusicCallback;
    geode::CopyableFunction<void()> m_onImageCallback;
    geode::CopyableFunction<void()> m_onBadgeCallback;
    geode::CopyableFunction<void()> m_onCommentBgCallback;
    geode::CopyableFunction<void()> m_onSocialsCallback;
    geode::CopyableFunction<void(bool link, paimon::globalicon::LinkOptions options)> m_onGlobalIconCallback;

    geode::Ref<SimplePlayer> m_globalIconSprite;
    cocos2d::ccColor3B m_globalIconColor1 = {255, 255, 255};
    cocos2d::ccColor3B m_globalIconColor2 = {255, 255, 255};
    bool m_globalIconEnabled = false;

    bool init(int accountID);

    void onConfigureMusic(cocos2d::CCObject*);
    void onAddProfileImg(cocos2d::CCObject*);
    void onConfigureBadge(cocos2d::CCObject*);
    void onConfigureCommentBg(cocos2d::CCObject*);
    void onConfigureStatus(cocos2d::CCObject*);
    void onConfigureSocials(cocos2d::CCObject*);
    void onToggleGlobalIcon(cocos2d::CCObject*);
    void applyGlobalIconColor();
    void onInfo(cocos2d::CCObject*);

public:
    static ProfileSettingsPopup* create(int accountID);

    void setOnMusicCallback(geode::CopyableFunction<void()> cb) { m_onMusicCallback = std::move(cb); }
    void setOnImageCallback(geode::CopyableFunction<void()> cb) { m_onImageCallback = std::move(cb); }
    void setOnBadgeCallback(geode::CopyableFunction<void()> cb) { m_onBadgeCallback = std::move(cb); }
    void setOnCommentBgCallback(geode::CopyableFunction<void()> cb) { m_onCommentBgCallback = std::move(cb); }
    void setOnSocialsCallback(geode::CopyableFunction<void()> cb) { m_onSocialsCallback = std::move(cb); }
    void setOnGlobalIconCallback(geode::CopyableFunction<void(bool link, paimon::globalicon::LinkOptions options)> cb) {
        m_onGlobalIconCallback = std::move(cb);
    }
};