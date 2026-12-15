#include "CompatModSubmitPopup.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include <Geode/Geode.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/ui/MDTextArea.hpp>
#include <Geode/utils/web.hpp>

using namespace geode::prelude;

namespace paimon::compat_mods {

namespace {
    constexpr float kPopupW = 420.f;
    constexpr float kPopupH = 250.f;
    constexpr char const* kModsPortalUrl = "https://flozwer.org/Paimbnails/mods";
}

CompatModSubmitPopup* CompatModSubmitPopup::create() {
    auto ret = new CompatModSubmitPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CompatModSubmitPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    this->setID("compat-mod-submit-popup"_spr);

    auto& loc = Localization::get();
    this->setTitle(loc.getString("compat.submit.title").c_str(), "goldFont.fnt", 0.7f, 20.f);
    this->addInfoButton(
        loc.getString("compat.submit.title"),
        loc.getString("community.info_compat_body"));

    auto* inset = paimon::ui::makeInset({kPopupW - 40.f, kPopupH - 102.f}, 85);
    inset->setPosition({20.f, 54.f});
    m_mainLayer->addChild(inset, 1);

    auto* body = MDTextArea::create(
        loc.getString("compat.submit.body"),
        {kPopupW - 56.f, kPopupH - 114.f});
    if (body) {
        body->setPosition({kPopupW * 0.5f, 54.f + (kPopupH - 102.f) * 0.5f});
        m_mainLayer->addChild(body, 2);
    }

    auto* menu = paimon::ui::makeZeroMenu("submit-actions"_spr);
    m_mainLayer->addChild(menu, 4);

    auto* cancelBtn = paimon::ui::makeButton(
        loc.getString("general.cancel").c_str(),
        [this]() { this->onClose(nullptr); },
        paimon::ui::Btn::Gray, 92.f, 0.62f, "goldFont.fnt");

    auto* acctBtn = paimon::ui::makeButton(
        loc.getString("compat.submit.account").c_str(),
        []() { paimon::modauth::showPanel(); },
        paimon::ui::Btn::Cyan, 114.f, 0.62f, "goldFont.fnt");

    auto* openBtn = paimon::ui::makeButton(
        loc.getString("compat.submit.open").c_str(),
        [this]() { this->onOpenPage(nullptr); },
        paimon::ui::Btn::Green, 134.f, 0.62f, "goldFont.fnt");

    menu->addChild(cancelBtn);
    menu->addChild(acctBtn);
    menu->addChild(openBtn);
    paimon::ui::layoutButtonRow(
        {cancelBtn, acctBtn, openBtn}, 18.f, kPopupW - 18.f, 28.f, 10.f, paimon::ui::RowAlign::Center);

    return true;
}

void CompatModSubmitPopup::onOpenPage(CCObject*) {
    geode::utils::web::openLinkInBrowser(kModsPortalUrl);
    this->onClose(nullptr);
}

} // namespace paimon::compat_mods
