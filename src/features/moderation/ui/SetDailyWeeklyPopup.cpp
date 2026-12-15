#include "SetDailyWeeklyPopup.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/PaimonLoadingOverlay.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../ui/PaimonUI.hpp"
#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <Geode/utils/web.hpp>

using namespace geode::prelude;

bool SetDailyWeeklyPopup::init(int levelID) {
    m_levelID = levelID;

    if (!PaimonPopup::init(320.f, 240.f)) return false;

    this->setTitle("Set Daily / Weekly");
    this->addInfoButton("Set Daily / Weekly",
        "Feature this level for the whole community. <cg>Daily</c> rotates every day, "
        "<cy>Weekly</c> every week. <cr>Unset</c> removes it from both.");
    auto size = m_mainLayer->getContentSize();

    auto subtitle = CCLabelBMFont::create(
        fmt::format("Level ID: {}", levelID).c_str(), "chatFont.fnt"
    );
    subtitle->setScale(0.5f);
    subtitle->setOpacity(160);
    subtitle->setPosition({ size.width / 2.f, size.height - 38.f });
    m_mainLayer->addChild(subtitle);

    constexpr float cardW = 260.f;
    constexpr float cardH = 46.f;

    auto makeCard = [&](
        const char* iconFrame, const char* fallbackFrame,
        const char* label, const char* hint,
        ccColor3B tint, SEL_MenuHandler sel, std::string const& id
    ) {
        auto content = CCNode::create();
        content->setContentSize({ cardW, cardH });
        content->setAnchorPoint({ 0.5f, 0.5f });

        auto bg = paimon::ui::makeInset({ cardW, cardH }, 90, tint);
        content->addChild(bg);

        auto badge = paimon::ui::makeInset({ 34.f, 34.f }, 120);
        badge->setPosition({ 8.f, cardH / 2.f - 17.f });
        content->addChild(badge);

        auto icon = paimon::SpriteHelper::safeCreateWithFrameName(iconFrame);
        if (!icon && fallbackFrame)
            icon = paimon::SpriteHelper::safeCreateWithFrameName(fallbackFrame);
        if (icon) {
            float maxSide = std::max(icon->getContentWidth(), icon->getContentHeight());
            if (maxSide > 0.f) icon->setScale(26.f / maxSide);
            icon->setPosition({ 8.f + 17.f, cardH / 2.f });
            content->addChild(icon);
        }

        auto titleLbl = CCLabelBMFont::create(label, "goldFont.fnt");
        titleLbl->setScale(0.6f);
        titleLbl->setAnchorPoint({ 0.f, 0.5f });
        titleLbl->setPosition({ 52.f, cardH / 2.f + 9.f });
        content->addChild(titleLbl);

        auto hintLbl = CCLabelBMFont::create(hint, "chatFont.fnt");
        hintLbl->setScale(0.45f);
        hintLbl->setOpacity(180);
        hintLbl->setAnchorPoint({ 0.f, 0.5f });
        hintLbl->setPosition({ 52.f, cardH / 2.f - 9.f });
        content->addChild(hintLbl);

        auto btn = CCMenuItemSpriteExtra::create(content, this, sel);
        btn->setID(id);
        return btn;
    };

    auto actionMenu = CCMenu::create();
    actionMenu->setPosition({ size.width / 2.f, size.height / 2.f - 20.f });
    actionMenu->setContentSize({ cardW, 3 * cardH + 2 * 10.f });
    actionMenu->ignoreAnchorPointForPosition(false);
    actionMenu->setLayout(
        ColumnLayout::create()
            ->setGap(10.f)
            ->setAxisReverse(true)
    );
    m_mainLayer->addChild(actionMenu);

    actionMenu->addChild(makeCard(
        "GJ_timeIcon_001.png", "GJ_starsIcon_001.png",
        "Set Daily", "Feature this level as the Daily",
        paimon::ui::palette::success,
        menu_selector(SetDailyWeeklyPopup::onSetDaily),
        "set-daily-btn"_spr
    ));

    actionMenu->addChild(makeCard(
        "gj_dailyCrown_001.png", "GJ_starsIcon_001.png",
        "Set Weekly", "Feature this level as the Weekly",
        paimon::ui::palette::info,
        menu_selector(SetDailyWeeklyPopup::onSetWeekly),
        "set-weekly-btn"_spr
    ));

    actionMenu->addChild(makeCard(
        "GJ_deleteIcon_001.png", nullptr,
        "Unset", "Remove this level from Daily/Weekly",
        paimon::ui::palette::danger,
        menu_selector(SetDailyWeeklyPopup::onUnset),
        "unset-btn"_spr
    ));

    actionMenu->updateLayout();

    paimon::markDynamicPopup(this);
    return true;
}

SetDailyWeeklyPopup* SetDailyWeeklyPopup::create(int levelID) {
    auto ret = new SetDailyWeeklyPopup();
    if (ret && ret->init(levelID)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void SetDailyWeeklyPopup::onSetDaily(CCObject*) {
    WeakRef<SetDailyWeeklyPopup> self = this;
    PopupManager::get().quickPopup(
        "Confirm",
        "Set this level as <cy>Daily</c>?",
        "Cancel", "Set",
        [self](FLAlertLayer*, bool btn2) {
            if (btn2) {
                auto popup = self.lock();
                if (!popup) return;
                auto gm = GameManager::get();
                auto* accountManager = GJAccountManager::get();
                if (!gm || !accountManager) {
                    PaimonNotify::show("Account manager unavailable", NotificationIcon::Error);
                    return;
                }
                std::string username = gm->m_playerName;
                int accountID = accountManager->m_accountID;

                matjson::Value json = matjson::makeObject({
                    {"levelID", popup->m_levelID},
                    {"username", username},
                    {"accountID", accountID}
                });
                
                auto overlay = PaimonLoadingOverlay::create("Setting daily...");
                overlay->show(popup->m_mainLayer, 200);
                Ref<PaimonLoadingOverlay> loadingRef = overlay;
                
                HttpClient::get().postWithAuth("/api/daily/set", json.dump(), [self, loadingRef](bool success, std::string const& msg) {
                    if (loadingRef) loadingRef->dismiss();
                    if (auto popup = self.lock()) {
                        if (success) {
                            PaimonNotify::show("Daily set successfully", NotificationIcon::Success);
                            popup->onClose(nullptr);
                        } else {
                            PaimonNotify::show("Failed to set daily: " + msg, NotificationIcon::Error);
                        }
                    }
                });
            }
        }
    ).showInstant();
}

void SetDailyWeeklyPopup::onSetWeekly(CCObject*) {
    WeakRef<SetDailyWeeklyPopup> self = this;
    PopupManager::get().quickPopup(
        "Confirm",
        "Set this level as <cy>Weekly</c>?",
        "Cancel", "Set",
        [self](FLAlertLayer*, bool btn2) {
            if (btn2) {
                auto popup = self.lock();
                if (!popup) return;
                auto gm = GameManager::get();
                auto* accountManager = GJAccountManager::get();
                if (!gm || !accountManager) {
                    PaimonNotify::show("Account manager unavailable", NotificationIcon::Error);
                    return;
                }
                std::string username = gm->m_playerName;
                int accountID = accountManager->m_accountID;

                matjson::Value json = matjson::makeObject({
                    {"levelID", popup->m_levelID},
                    {"username", username},
                    {"accountID", accountID}
                });
                
                auto overlay = PaimonLoadingOverlay::create("Setting weekly...");
                overlay->show(popup->m_mainLayer, 200);
                Ref<PaimonLoadingOverlay> loadingRef = overlay;

                HttpClient::get().postWithAuth("/api/weekly/set", json.dump(), [self, loadingRef](bool success, std::string const& msg) {
                    if (loadingRef) loadingRef->dismiss();
                    if (auto popup = self.lock()) {
                        if (success) {
                            PaimonNotify::show("Weekly set successfully", NotificationIcon::Success);
                            popup->onClose(nullptr);
                        } else {
                            PaimonNotify::show("Failed to set weekly: " + msg, NotificationIcon::Error);
                        }
                    }
                });
            }
        }
    ).showInstant();
}

void SetDailyWeeklyPopup::onUnset(CCObject*) {
    WeakRef<SetDailyWeeklyPopup> self = this;
    PopupManager::get().quickPopup(
        "Confirm",
        "Unset this level from Daily/Weekly?",
        "Cancel", "Unset",
        [self](FLAlertLayer*, bool btn2) {
             if (btn2) {
                auto popup = self.lock();
                if (!popup) return;
                 auto gm = GameManager::get();
                 auto* accountManager = GJAccountManager::get();
                 if (!gm || !accountManager) {
                     PaimonNotify::show("Account manager unavailable", NotificationIcon::Error);
                     return;
                 }
                 std::string username = gm->m_playerName;

                 matjson::Value json = matjson::makeObject({
                    {"levelID", popup->m_levelID},
                    {"type", "unset"},
                    {"username", username},
                    {"accountID", accountManager->m_accountID}
                });
                
                auto overlay = PaimonLoadingOverlay::create("Unsetting...");
                overlay->show(popup->m_mainLayer, 200);
                Ref<PaimonLoadingOverlay> loadingRef = overlay;

                HttpClient::get().postWithAuth("/api/admin/set-daily", json.dump(), [self, loadingRef](bool success, std::string const& msg) {
                    if (loadingRef) loadingRef->dismiss();
                    if (auto popup = self.lock()) {
                        if (success) {
                            PaimonNotify::show("Unset successfully", NotificationIcon::Success);
                            popup->onClose(nullptr);
                        } else {
                            PaimonNotify::show("Failed to unset: " + msg, NotificationIcon::Error);
                        }
                    }
                });
            }
        }
    ).showInstant();
}
