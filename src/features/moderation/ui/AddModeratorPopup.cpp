#include "AddModeratorPopup.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonLoadingOverlay.hpp"
#include "../services/GdUserResolver.hpp"
#include "../../badges/services/RoleService.hpp"
#include "../../../ui/PaimonUI.hpp"
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <matjson.hpp>
#include <array>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
constexpr std::array<char const*, 5> kRoles = {"mod", "dev", "vip", "helper", "idea"};
constexpr size_t kMaxRoleMembers = 2000;
}

AddModeratorPopup* AddModeratorPopup::create(geode::CopyableFunction<void(bool, std::string const&)> callback) {
    auto ret = new AddModeratorPopup();
    if (ret && ret->init(std::move(callback))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

std::string AddModeratorPopup::roleDisplayName(std::string const& role) const {
    return Localization::get().getString("rolemgr.role." + role);
}

bool AddModeratorPopup::init(geode::CopyableFunction<void(bool, std::string const&)> callback) {
    if (!PaimonPopup::init(400.f, 320.f)) return false;

    m_callback = callback;
    this->setTitle(Localization::get().getString("rolemgr.title").c_str());
    this->addInfoButton(Localization::get().getString("rolemgr.title"),
        "Pick a <cy>role</c> tab, then type a username and press <cg>Add</c> to grant it. "
        "Press <cr>Remove</c> next to a member to revoke their role.");

    auto content = m_mainLayer->getContentSize();
    float cx = content.width / 2.f;

    buildRoleTabs();

    float panelW = content.width - 30.f;
    float panelH = 120.f;
    float panelY = content.height / 2.f + 8.f;

    auto panel = paimon::ui::makeInset({panelW, panelH});
    panel->setPosition({cx - panelW / 2, panelY - panelH / 2});
    panel->setID("role-list-panel"_spr);
    m_mainLayer->addChild(panel);

    m_scrollViewSize = CCSizeMake(panelW, panelH);
    m_scroll = ScrollLayer::create(m_scrollViewSize);
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({cx - panelW / 2.f, panelY - panelH / 2.f});
    m_scroll->setID("role-scroll"_spr);
    m_mainLayer->addChild(m_scroll, 5);

    m_listContainer = CCNode::create();
    m_listContainer->setAnchorPoint({0.f, 0.f});
    m_listContainer->setContentSize(m_scrollViewSize);
    m_scroll->m_contentLayer->addChild(m_listContainer);

    m_addLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_addLabel->setScale(0.4f);
    m_addLabel->setAnchorPoint({0.f, 0.5f});
    m_addLabel->setPosition({cx - panelW / 2.f, content.height / 2.f - 62.f});
    m_addLabel->setID("add-label"_spr);
    m_mainLayer->addChild(m_addLabel);

    m_usernameInput = TextInput::create(content.width - 130.f, Localization::get().getString("rolemgr.enter_username"));
    m_usernameInput->setPosition({cx - 28.f, content.height / 2.f - 86.f});
    m_usernameInput->setFilter("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.");
    m_usernameInput->setMaxCharCount(20);
    m_usernameInput->setID("username-input"_spr);
    m_mainLayer->addChild(m_usernameInput, 11);

    auto addSpr = paimon::ui::makeButtonSprite(
        Localization::get().getString("addmod.add_btn").c_str(), paimon::ui::Btn::Green, 0.f, 0.7f);
    auto addBtn = CCMenuItemSpriteExtra::create(addSpr, this, menu_selector(AddModeratorPopup::onAdd));
    addBtn->setPosition({cx + panelW / 2.f - 30.f, content.height / 2.f - 86.f});
    addBtn->setID("add-btn"_spr);
    m_buttonMenu->addChild(addBtn);

    auto closeSpr = paimon::ui::makeButtonSprite(
        Localization::get().getString("general.cancel").c_str(), paimon::ui::Btn::Gray, 0.f, 0.7f);
    auto closeBtn = CCMenuItemSpriteExtra::create(closeSpr, this, menu_selector(AddModeratorPopup::onClose));
    closeBtn->setPosition({cx, 24.f});
    closeBtn->setID("close-btn"_spr);
    m_buttonMenu->addChild(closeBtn);

    selectRole(m_activeRole);

    paimon::markDynamicPopup(this);
    return true;
}

void AddModeratorPopup::buildRoleTabs() {
    auto content = m_mainLayer->getContentSize();
    float cx = content.width / 2.f;

    m_tabMenu = CCMenu::create();
    m_tabMenu->setPosition({cx, content.height - 38.f});
    m_tabMenu->setContentSize({content.width - 30.f, 30.f});
    m_tabMenu->setID("role-tabs"_spr);
    m_mainLayer->addChild(m_tabMenu);

    float gap = 6.f;
    int n = static_cast<int>(kRoles.size());
    float btnW = ((content.width - 30.f) - gap * (n - 1)) / n;

    float x = -(content.width - 30.f) / 2.f + btnW / 2.f;
    for (auto const& role : kRoles) {
        auto spr = paimon::ui::makeButtonSprite(
            roleDisplayName(role).c_str(), paimon::ui::Btn::Gray, btnW, 0.62f, "bigFont.fnt");
        if (spr && spr->m_label) {
            spr->m_label->limitLabelWidth(std::max(16.f, btnW - 12.f), 0.62f, 0.25f);
        }
        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(AddModeratorPopup::onRoleTab));
        btn->setUserObject(CCString::create(role));
        btn->setPosition({x, 0.f});
        btn->setID(fmt::format("{}tab-{}", ""_spr, role));
        m_tabMenu->addChild(btn);
        x += btnW + gap;
    }
}

void AddModeratorPopup::onRoleTab(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto str = typeinfo_cast<CCString*>(btn->getUserObject());
    if (!str) return;
    selectRole(str->getCString());
}

void AddModeratorPopup::selectRole(std::string const& role) {
    m_activeRole = role;

    for (auto* child : CCArrayExt<CCNode*>(m_tabMenu->getChildren())) {
        auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(child);
        if (!btn) continue;
        auto str = typeinfo_cast<CCString*>(btn->getUserObject());
        bool active = str && role == str->getCString();
        paimon::ui::setButtonSkin(btn, active ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
    }

    refreshAddLabel();
    fetchMembers();
}

void AddModeratorPopup::refreshAddLabel() {
    if (!m_addLabel) return;
    m_addLabel->setString(fmt::format(
        fmt::runtime(Localization::get().getString("rolemgr.add_label")),
        roleDisplayName(m_activeRole)
    ).c_str());
}

void AddModeratorPopup::fetchMembers() {
    if (!m_listContainer) return;
    m_listContainer->removeAllChildren();
    m_members.clear();

    auto overlay = PaimonLoadingOverlay::create(Localization::get().getString("rolemgr.loading_members"));
    overlay->show(m_mainLayer, 200);
    Ref<PaimonLoadingOverlay> loadingRef = overlay;

    WeakRef<AddModeratorPopup> self = this;
    std::string role = m_activeRole;

    auto finish = [self, loadingRef, role](std::vector<std::string> names) {
        if (loadingRef) loadingRef->dismiss();
        auto popup = self.lock();
        if (!popup || popup->m_activeRole != role) return;
        if (names.size() > kMaxRoleMembers) names.resize(kMaxRoleMembers);
        popup->m_members = std::move(names);
        if (popup->getParent()) popup->rebuildList();
    };

    if (role == "mod") {
        HttpClient::get().getModerators([finish](bool success, std::vector<std::string> const& mods) {
            finish(success ? mods : std::vector<std::string>{});
        });
    } else {
        HttpClient::get().getRoleMembers(role, [finish](bool success, std::string const& response) {
            std::vector<std::string> names;
            if (success) {
                auto res = matjson::parse(response);
                if (res.isOk()) {
                    auto json = res.unwrap();
                    if (json.contains("members") && json["members"].isArray()) {
                        auto arrRes = json["members"].asArray();
                        if (arrRes.isOk()) {
                            for (auto const& item : arrRes.unwrap()) {
                                std::string name;
                                if (item.isString()) name = item.asString().unwrapOr("");
                                else if (item.contains("username")) name = item["username"].asString().unwrapOr("");
                                if (!name.empty()) names.push_back(std::move(name));
                                if (names.size() >= kMaxRoleMembers) break;
                            }
                        }
                    }
                }
            }
            finish(std::move(names));
        });
    }
}

void AddModeratorPopup::rebuildList() {
    m_listContainer->removeAllChildren();

    float viewW = m_scrollViewSize.width;
    float viewH = m_scrollViewSize.height;

    if (m_members.empty()) {
        auto lbl = CCLabelBMFont::create(Localization::get().getString("rolemgr.no_members").c_str(), "goldFont.fnt");
        lbl->setScale(0.4f);
        lbl->setAnchorPoint({0.5f, 0.5f});
        lbl->setPosition({viewW / 2.f, viewH / 2.f});
        m_listContainer->addChild(lbl);
        m_listContainer->setContentSize(m_scrollViewSize);
        m_scroll->m_contentLayer->setContentSize(m_scrollViewSize);
        m_scroll->scrollToTop();
        return;
    }

    constexpr float cellH = 38.f;
    constexpr float cellGap = 4.f;
    constexpr float cellPad = 6.f;
    float cellW = viewW - cellPad * 2.f;

    float totalH = cellH * m_members.size() + cellGap * (m_members.size() - 1);
    if (totalH < viewH) totalH = viewH;
    m_listContainer->setContentSize({viewW, totalH});

    float yPos = totalH - cellH / 2.f;
    for (auto const& name : m_members) {
        auto cell = CCNode::create();
        cell->setContentSize({cellW, cellH});
        cell->setAnchorPoint({0.5f, 0.5f});
        cell->setPosition({viewW / 2.f, yPos});

        auto bg = paimon::ui::makeInset({cellW, cellH}, 70);
        bg->setPosition({0, 0});
        cell->addChild(bg);

        auto label = CCLabelBMFont::create(name.c_str(), "chatFont.fnt");
        label->setScale(0.6f);
        label->setAnchorPoint({0.f, 0.5f});
        label->setPosition({12.f, cellH / 2.f});
        cell->addChild(label);

        auto btnMenu = CCMenu::create();
        btnMenu->setPosition({cellW - 45.f, cellH / 2.f});
        btnMenu->setContentSize({80.f, cellH});
        cell->addChild(btnMenu);

        auto removeSpr = paimon::ui::makeButtonSprite(
            Localization::get().getString("addmod.remove_btn").c_str(),
            paimon::ui::Btn::Red, 50.f, 0.6f, "bigFont.fnt");
        auto removeBtn = CCMenuItemSpriteExtra::create(removeSpr, this, menu_selector(AddModeratorPopup::onRemove));
        removeBtn->setUserObject(CCString::create(name));
        removeBtn->setID("remove-btn"_spr);
        btnMenu->addChild(removeBtn);

        m_listContainer->addChild(cell);
        yPos -= (cellH + cellGap);
    }

    m_listContainer->setPosition({0.f, 0.f});
    m_scroll->m_contentLayer->setContentSize({viewW, totalH});
    m_scroll->scrollToTop();
}

void AddModeratorPopup::onAdd(CCObject*) {
    std::string username = m_usernameInput->getString();
    if (username.empty()) {
        PaimonNotify::show(Localization::get().getString("rolemgr.enter_username").c_str(), NotificationIcon::Warning);
        return;
    }

    auto* spinner = PaimonLoadingOverlay::create(Localization::get().getString("rolemgr.searching"), 30.f);
    m_loadingSpinner = spinner;
    if (spinner) spinner->show(m_mainLayer, 100);

    WeakRef<AddModeratorPopup> self = this;
    std::string role = m_activeRole;

    paimon::moderation::resolveUsername(username,
        [self, role, username](bool ok, int accountID, std::string const& exactName) {
            auto popup = self.lock();
            if (!popup) return;

            if (!ok) {
                if (auto spinner = popup->m_loadingSpinner.lock()) spinner->dismiss();
                popup->m_loadingSpinner.reset();
                PopupManager::get().alert(Localization::get().getString("rolemgr.error_title"), fmt::format(fmt::runtime(Localization::get().getString("rolemgr.user_not_found")), username)).showInstant();
                return;
            }

            std::string targetName = exactName.empty() ? username : exactName;
            HttpClient::get().addRoleMember(role, targetName, accountID,
                [self, role, targetName](bool success, std::string const& message) {
                    auto popup = self.lock();
                    if (!popup) return;
                    if (auto spinner = popup->m_loadingSpinner.lock()) spinner->dismiss();
                popup->m_loadingSpinner.reset();

                    if (success) {
                        PaimonNotify::show(
                            fmt::format(fmt::runtime(Localization::get().getString("rolemgr.add_success")),
                                        targetName, popup->roleDisplayName(role)).c_str(),
                            NotificationIcon::Success
                        );
                        if (popup->m_usernameInput) popup->m_usernameInput->setString("");
                        paimon::roles::RoleService::get().clear();
                        if (popup->m_callback) popup->m_callback(true, targetName);
                        popup->fetchMembers();
                    } else {
                        PopupManager::get().alert(Localization::get().getString("rolemgr.error_title"), message.empty() ? Localization::get().getString("addmod.error_msg").c_str() : message).showInstant();
                    }
                });
        });
}

void AddModeratorPopup::onRemove(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto strObj = typeinfo_cast<CCString*>(btn->getUserObject());
    if (!strObj) return;
    std::string username = strObj->getCString();
    std::string role = m_activeRole;

    WeakRef<AddModeratorPopup> self = this;
    PopupManager::get().quickPopup(
        Localization::get().getString("rolemgr.remove_confirm_title").c_str(),
        fmt::format(fmt::runtime(Localization::get().getString("rolemgr.remove_confirm_msg")),
                    username, roleDisplayName(role)),
        Localization::get().getString("general.cancel").c_str(),
        Localization::get().getString("addmod.remove_btn").c_str(),
        [self, role, username](auto, bool confirm) {
            if (!confirm) return;
            auto popup = self.lock();
            if (!popup) return;

            auto* spinner = PaimonLoadingOverlay::create("...", 30.f);
            popup->m_loadingSpinner = spinner;
            if (spinner) spinner->show(popup->m_mainLayer, 100);

            HttpClient::get().removeRoleMember(role, username, 0,
                [self, role, username](bool success, std::string const& message) {
                    auto popup = self.lock();
                    if (!popup) return;
                    if (auto spinner = popup->m_loadingSpinner.lock()) spinner->dismiss();
                popup->m_loadingSpinner.reset();

                    if (success) {
                        PaimonNotify::show(
                            fmt::format(fmt::runtime(Localization::get().getString("rolemgr.remove_success")),
                                        username, popup->roleDisplayName(role)).c_str(),
                            NotificationIcon::Success
                        );
                        paimon::roles::RoleService::get().clear();
                        popup->fetchMembers();
                    } else {
                        PopupManager::get().alert(
                            Localization::get().getString("rolemgr.error_title"),
                            message.empty() ? Localization::get().getString("addmod.remove_error") : message
                        ).showInstant();
                    }
                });
        }
    ).showInstant();
}
