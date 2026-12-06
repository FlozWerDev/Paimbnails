#include "CreateIdeaPopup.hpp"

#include "../../../core/ModAuthFlow.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeText.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/binding/ButtonSprite.hpp>

using namespace cocos2d;
using namespace geode::prelude;

namespace paimon::ideas {

namespace {
constexpr float kPopupW = 392.f;
constexpr float kPopupH = 248.f;
constexpr int kTitleMax = 80;
constexpr int kDescMax = 1000;
} // namespace

CreateIdeaPopup* CreateIdeaPopup::create(OnCreatedCallback onCreated) {
    auto* ret = new CreateIdeaPopup();
    if (ret && ret->init(std::move(onCreated))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CreateIdeaPopup::init(OnCreatedCallback onCreated) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    m_onCreated = std::move(onCreated);
    this->setTitle(tx("Nueva Idea para Paimbnails", "New Paimbnails Idea"), "goldFont.fnt", 0.68f, 20.f);
    this->addCorners();

    auto const size = m_mainLayer->getContentSize();
    float const cx = size.width / 2.f;
    float const padX = 18.f;
    float const innerW = size.width - padX * 2.f;
    WeakRef<CreateIdeaPopup> self = this;

    // Title label & input
    auto* titleHeader = paimon::ui::makeLabel(
        tx("Titulo de tu idea (3-80 caracteres)", "Idea title (3-80 chars)"),
        innerW - 60.f, 0.36f, paimon::ui::palette::gold);
    titleHeader->setAnchorPoint({0.f, 0.5f});
    titleHeader->setPosition({padX, size.height - 46.f});
    m_mainLayer->addChild(titleHeader, 2);

    m_titleCount = CCLabelBMFont::create("0/80", "chatFont.fnt");
    m_titleCount->setAnchorPoint({1.f, 0.5f});
    m_titleCount->setScale(0.55f);
    m_titleCount->setColor(paimon::ui::palette::dim);
    m_titleCount->setPosition({size.width - padX, size.height - 46.f});
    m_mainLayer->addChild(m_titleCount, 2);

    constexpr float kInputScale = 0.84f;
    m_titleInput = TextInput::create(innerW / kInputScale,
        tx("Ej: Modo foto para niveles...", "Ex: Photo mode for levels..."), "chatFont.fnt");
    paimon::ui::enableUnicodeTextInput(m_titleInput, CommonFilter::Text);
    m_titleInput->setMaxCharCount(kTitleMax);
    m_titleInput->setScale(kInputScale);
    m_titleInput->setPosition({cx, size.height - 70.f});
    m_titleInput->setCallback([self](std::string const&) {
        if (auto p = self.lock()) p->updateCounters();
    });
    m_mainLayer->addChild(m_titleInput, 4);

    // Description label & input
    auto* descHeader = paimon::ui::makeLabel(
        tx("Descripcion detallada (5-1000 caracteres)", "Detailed description (5-1000 chars)"),
        innerW - 70.f, 0.36f, paimon::ui::palette::gold);
    descHeader->setAnchorPoint({0.f, 0.5f});
    descHeader->setPosition({padX, size.height - 98.f});
    m_mainLayer->addChild(descHeader, 2);

    m_descCount = CCLabelBMFont::create("0/1000", "chatFont.fnt");
    m_descCount->setAnchorPoint({1.f, 0.5f});
    m_descCount->setScale(0.55f);
    m_descCount->setColor(paimon::ui::palette::dim);
    m_descCount->setPosition({size.width - padX, size.height - 98.f});
    m_mainLayer->addChild(m_descCount, 2);

    auto* descBg = paimon::ui::makeInset({innerW, 66.f}, 85);
    descBg->setPosition({padX, size.height - 172.f});
    m_mainLayer->addChild(descBg, 1);

    m_descInput = TextInput::create((innerW - 10.f) / kInputScale,
        tx("Explica como funcionaria y por que seria util...",
           "Explain how it would work and why it would be useful..."),
        "chatFont.fnt");
    paimon::ui::enableUnicodeTextInput(m_descInput, CommonFilter::TextEmojis);
    m_descInput->setMaxCharCount(kDescMax);
    m_descInput->setScale(kInputScale);
    m_descInput->setPosition({cx, size.height - 139.f});
    m_descInput->setCallback([self](std::string const&) {
        if (auto p = self.lock()) p->updateCounters();
    });
    m_mainLayer->addChild(m_descInput, 4);

    auto* note = paimon::ui::makeLabel(
        tx("Tu idea se publicara con tu cuenta verificada. flozwer podra marcarla con Check o X.",
           "Your idea will be posted with your verified account. flozwer can mark it Check or X."),
        innerW, 0.34f, paimon::ui::palette::muted);
    note->setPosition({cx, 54.f});
    m_mainLayer->addChild(note, 2);

    auto* cancelBtn = paimon::ui::makeButton(
        tx("Cancelar", "Cancel"),
        [self] {
            if (auto p = self.lock()) p->onClose(nullptr);
        },
        paimon::ui::Btn::Gray, 96.f, 0.62f
    );
    cancelBtn->setPosition({cx - 64.f, 24.f});
    m_buttonMenu->addChild(cancelBtn);

    m_submitBtn = paimon::ui::makeButton(
        tx("Publicar", "Publish"),
        [self] {
            if (auto p = self.lock()) p->onSubmit();
        },
        paimon::ui::Btn::Green, 112.f, 0.62f
    );
    m_submitBtn->setPosition({cx + 60.f, 24.f});
    m_buttonMenu->addChild(m_submitBtn);

    updateCounters();
    paimon::markDynamicPopup(this);
    return true;
}

void CreateIdeaPopup::onExit() {
    paimon::ui::detachGeodeTextInput(m_titleInput);
    paimon::ui::detachGeodeTextInput(m_descInput);
    m_titleInput = nullptr;
    m_descInput = nullptr;
    PaimonPopup::onExit();
}

void CreateIdeaPopup::updateCounters() {
    if (m_titleCount && m_titleInput) {
        auto len = m_titleInput->getString().size();
        m_titleCount->setString(fmt::format("{}/{}", len, kTitleMax).c_str());
    }
    if (m_descCount && m_descInput) {
        auto len = m_descInput->getString().size();
        m_descCount->setString(fmt::format("{}/{}", len, kDescMax).c_str());
    }
}

void CreateIdeaPopup::onSubmit() {
    if (m_submitting) return;
    if (!hasVerifiedSession()) {
        PaimonNotify::show(
            tx("Necesitas verificar tu cuenta de GD en Paimbnails para publicar.",
               "Verify your GD account in Paimbnails to publish."),
            NotificationIcon::Warning
        );
        paimon::modauth::showPanel();
        return;
    }

    std::string const title = paimon::text::sanitizeDisplayText(
        m_titleInput ? m_titleInput->getString() : "", kTitleMax);
    std::string const desc = paimon::text::sanitizeDisplayText(
        m_descInput ? m_descInput->getString() : "", kDescMax);

    if (title.size() < 3) {
        PaimonNotify::show(tx("El titulo debe tener al menos 3 caracteres.",
                              "Title must be at least 3 characters."), NotificationIcon::Warning);
        return;
    }
    if (desc.size() < 5) {
        PaimonNotify::show(tx("La descripcion debe tener al menos 5 caracteres.",
                              "Description must be at least 5 characters."), NotificationIcon::Warning);
        return;
    }

    m_submitting = true;
    if (m_submitBtn) m_submitBtn->setEnabled(false);

    WeakRef<CreateIdeaPopup> self = this;
    IdeasService::get().createIdea(title, desc, [self](IdeaSingleResult const& res) {
        auto popup = self.lock();
        if (!popup || !popup->getParent()) return;
        popup->m_submitting = false;
        if (popup->m_submitBtn) popup->m_submitBtn->setEnabled(true);

        if (!res.ok) {
            PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
            if (res.needsAuth) paimon::modauth::showPanel();
            return;
        }
        PaimonNotify::show(tx("Idea publicada!", "Idea published!"), NotificationIcon::Success);
        auto cb = popup->m_onCreated;
        auto created = res.idea;
        popup->onClose(nullptr);
        if (cb) cb(created);
    });
}

} // namespace paimon::ideas
