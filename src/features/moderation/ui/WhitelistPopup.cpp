#include "WhitelistPopup.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/PaimonLoadingOverlay.hpp"
#include "../../../ui/PaimonUI.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/utils/cocos.hpp>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
constexpr size_t kMaxWhitelistUsers = 2000;
}

WhitelistPopup* WhitelistPopup::create() {
    auto ret = new WhitelistPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool WhitelistPopup::init() {
    if (!PaimonPopup::init(360.f, 280.f)) return false;

    this->setTitle("Whitelist");
    this->addInfoButton("Whitelist",
        "Users here can use custom <cy>profile backgrounds</c>. Type a username and press "
        "<cg>+</c> to add, or <cr>X</c> to remove. A <co>Mod Code</c> is required.");

    auto content = m_mainLayer->getContentSize();
    float cx = content.width / 2.f;

    auto inputLabel = paimon::ui::makeLabel("Username", 120.f, 0.4f);
    inputLabel->setAnchorPoint({0.f, 0.5f});
    inputLabel->setPosition({cx - 120.f, content.height - 36.f});
    m_mainLayer->addChild(inputLabel);

    m_input = TextInput::create(180.f, "Username...");
    m_input->setPosition({cx - 30.f, content.height - 50.f});
    m_input->setCommonFilter(geode::CommonFilter::ID);
    m_input->setMaxCharCount(20);
    m_input->setID("wl-input"_spr);
    m_mainLayer->addChild(m_input);

    auto addSpr = paimon::ui::makeButtonSprite("+", paimon::ui::Btn::Green, 30.f, 0.7f);
    auto addBtn = CCMenuItemSpriteExtra::create(addSpr, this, menu_selector(WhitelistPopup::onAdd));
    addBtn->setID("wl-add-btn"_spr);

    auto addMenu = CCMenu::create();
    addMenu->setPosition({cx + 100.f, content.height - 50.f});
    addMenu->addChild(addBtn);
    m_mainLayer->addChild(addMenu);

    float panelW = content.width - 20.f;
    float panelH = content.height - 90.f;
    float panelY = (content.height - 60.f) / 2.f - 5.f;

    auto panel = paimon::ui::makeInset({panelW, panelH});
    panel->setPosition({cx - panelW / 2, panelY - panelH / 2});
    m_mainLayer->addChild(panel);

    m_scrollViewSize = CCSize{panelW, panelH};

    m_scroll = ScrollLayer::create(m_scrollViewSize);
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({cx - panelW / 2.f, panelY - panelH / 2.f});
    m_scroll->setID("wl-scroll"_spr);
    m_mainLayer->addChild(m_scroll, 5);

    m_listContainer = CCNode::create();
    m_listContainer->setAnchorPoint({0.f, 0.f});
    m_listContainer->setContentSize(m_scrollViewSize);
    m_scroll->m_contentLayer->addChild(m_listContainer);

    fetchWhitelist();
    paimon::markDynamicPopup(this);
    return true;
}

void WhitelistPopup::fetchWhitelist() {
    auto overlay = PaimonLoadingOverlay::create("Loading whitelist...");
    overlay->show(m_mainLayer, 200);
    Ref<PaimonLoadingOverlay> loadingRef = overlay;

    auto self = WeakRef<WhitelistPopup>(this);
    HttpClient::get().getWhitelist("profilebackground", [self, loadingRef](bool success, std::string const& resp) {
        if (loadingRef) loadingRef->dismiss();
        auto popup = self.lock();
        if (!popup) return;

        popup->m_users.clear();
        if (success) {
            auto parsed = matjson::parse(resp);
            if (parsed.isOk()) {
                auto root = parsed.unwrap();
                if (root.contains("users") && root["users"].isArray()) {
                    auto arrRes = root["users"].asArray();
                    if (arrRes.isOk()) {
                        for (auto const& v : arrRes.unwrap()) {
                            if (v.isString()) {
                                auto name = v.asString().unwrapOr("");
                                if (!name.empty()) popup->m_users.push_back(std::move(name));
                                if (popup->m_users.size() >= kMaxWhitelistUsers) break;
                            }
                        }
                    }
                }
            }
        }
        popup->rebuildList();
    });
}

void WhitelistPopup::rebuildList() {
    m_listContainer->removeAllChildren();

    float viewW = m_scrollViewSize.width;
    float viewH = m_scrollViewSize.height;

    if (m_users.empty()) {
        auto lbl = CCLabelBMFont::create("No users in whitelist", "goldFont.fnt");
        lbl->setScale(0.45f);
        lbl->setAnchorPoint({0.5f, 0.5f});
        lbl->setPosition({viewW / 2.f, viewH / 2.f});
        m_listContainer->addChild(lbl);
        m_listContainer->setContentSize(m_scrollViewSize);
        m_scroll->m_contentLayer->setContentSize(m_scrollViewSize);
        m_scroll->scrollToTop();
        return;
    }

    constexpr float cellH = 30.f;
    constexpr float cellGap = 4.f;
    constexpr float cellPad = 8.f;
    float cellW = viewW - cellPad * 2.f;

    float totalH = cellH * m_users.size() + cellGap * (m_users.size() - 1);
    if (totalH < viewH) totalH = viewH;

    m_listContainer->setContentSize({viewW, totalH});

    float yPos = totalH - cellH / 2.f;
    for (auto const& user : m_users) {
        auto cell = CCNode::create();
        cell->setContentSize({cellW, cellH});
        cell->setAnchorPoint({0.5f, 0.5f});
        cell->setPosition({viewW / 2.f, yPos});

        auto bg = paimon::ui::makeInset({cellW, cellH}, 70);
        bg->setPosition({0, 0});
        cell->addChild(bg);

        auto name = CCLabelBMFont::create(user.c_str(), "chatFont.fnt");
        name->setScale(0.5f);
        name->setAnchorPoint({0.f, 0.5f});
        name->setPosition({10.f, cellH / 2.f});
        cell->addChild(name);

        auto btnMenu = CCMenu::create();
        btnMenu->setPosition({cellW - 35.f, cellH / 2.f});
        btnMenu->setContentSize({70.f, cellH});
        cell->addChild(btnMenu);

        auto rmSpr = paimon::ui::makeButtonSprite("X", paimon::ui::Btn::Red, 30.f, 0.6f);
        auto rmBtn = CCMenuItemSpriteExtra::create(rmSpr, this, menu_selector(WhitelistPopup::onRemove));
        rmBtn->setID("wl-rm-btn"_spr);
        rmBtn->setUserObject(CCString::create(user));
        rmBtn->setPosition({0.f, 0.f});
        btnMenu->addChild(rmBtn);

        m_listContainer->addChild(cell);
        yPos -= (cellH + cellGap);
    }

    m_listContainer->setPosition({0.f, 0.f});
    m_scroll->m_contentLayer->setContentSize({viewW, totalH});
    m_scroll->scrollToTop();
}

void WhitelistPopup::onAdd(CCObject*) {
    std::string target = m_input->getString();
    if (target.empty()) {
        PaimonNotify::show("Enter a username", NotificationIcon::Error);
        return;
    }

    auto const& http = HttpClient::get();
    if (!paimon::modauth::isVerified() && !http.hasSessionToken() && http.getModCode().empty()) {
        PaimonNotify::show("Moderator authentication required", NotificationIcon::Error);
        return;
    }

    auto self = WeakRef<WhitelistPopup>(this);
    HttpClient::get().addToWhitelist(target, "profilebackground", [self, target](bool success, std::string const&) {
        auto popup = self.lock();
        if (!popup) return;

        if (success) {
            PaimonNotify::show(
                fmt::format("Added '{}' to whitelist", target).c_str(),
                NotificationIcon::Success);
            if (popup->m_input) popup->m_input->setString("");
            popup->fetchWhitelist();
        } else {
            PaimonNotify::show("Failed to add user", NotificationIcon::Error);
        }
    });
}

void WhitelistPopup::onRemove(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto strObj = typeinfo_cast<CCString*>(btn->getUserObject());
    if (!strObj) return;

    std::string target = strObj->getCString();

    auto const& http = HttpClient::get();
    if (!paimon::modauth::isVerified() && !http.hasSessionToken() && http.getModCode().empty()) {
        PaimonNotify::show("Moderator authentication required", NotificationIcon::Error);
        return;
    }

    auto self = WeakRef<WhitelistPopup>(this);
    HttpClient::get().removeFromWhitelist(target, "profilebackground", [self, target](bool success, std::string const&) {
        auto popup = self.lock();
        if (!popup) return;

        if (success) {
            PaimonNotify::show(
                fmt::format("Removed '{}' from whitelist", target).c_str(),
                NotificationIcon::Warning);
            popup->fetchWhitelist();
        } else {
            PaimonNotify::show("Failed to remove user", NotificationIcon::Error);
        }
    });
}
