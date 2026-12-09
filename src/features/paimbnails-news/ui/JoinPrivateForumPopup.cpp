#include "JoinPrivateForumPopup.hpp"

#include "../../../core/ModAuthFlow.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/AccountVerifier.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <algorithm>

using namespace cocos2d;
using namespace geode::prelude;
using paimon::loc::tr;

namespace paimon::news {

namespace {

constexpr float kPopupW = 390.f;
constexpr float kPopupH = 225.f;
constexpr float kWellW = 330.f;
constexpr float kLeftX = (kPopupW - kWellW) * 0.5f;
constexpr float kSummaryH = 38.f;
constexpr float kSummaryY = 148.f;
constexpr float kBodyY = 50.f;
constexpr float kBodyH = 88.f;
constexpr float kFooterY = 24.f;
constexpr ccColor3B kCyanColor{95, 230, 255};

void setNativeButtonEnabled(CCMenuItemSpriteExtra* item, bool enabled, paimon::ui::Btn skin) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    item->setEnabled(enabled);
    paimon::ui::setButtonSkin(item, enabled ? skin : paimon::ui::Btn::Gray);
    if (auto* sprite = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (sprite->m_label) {
            sprite->m_label->setColor(enabled ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170});
        }
    }
    item->updateSprite();
    item->setScale(baseScale);
    item->m_baseScale = baseScale;
}

} // namespace

JoinPrivateForumPopup* JoinPrivateForumPopup::create(JoinedCallback onJoined) {
    auto* popup = new JoinPrivateForumPopup();
    if (popup->init(std::move(onJoined))) {
        popup->autorelease();
        return popup;
    }
    delete popup;
    return nullptr;
}

bool JoinPrivateForumPopup::init(JoinedCallback onJoined) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    m_onJoined = std::move(onJoined);

    paimon::markDynamicPopup(this);
    this->setID("join-private-forum-popup"_spr);
    this->setTitle(tr("pai.news.join.title", "Unirse con código").c_str(), "goldFont.fnt", 0.7f, 20.f);
    this->addInfoButton(
        tr("pai.news.join.info_title", "Foros privados"),
        tr("pai.news.join.info",
           "Los foros privados están ocultos de las listas públicas y el Top.\n\n"
           "Un miembro con acceso en Discord puede ver el código ejecutando "
           "<cy>/code</c> dentro del servidor vinculado.\n\n"
           "Necesitas tu cuenta de <cg>Geometry Dash</c> verificada en <cy>Paimbnails</c>.")
    );

    // Zone 1 — Top Summary Inset
    auto* summary = paimon::ui::makeInset({kWellW, kSummaryH}, 80);
    summary->setPosition({kLeftX, kSummaryY});
    m_mainLayer->addChild(summary, 2);

    float textLeft = 12.f;
    if (auto* lockIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_lock_001.png")) {
        float const scale = 18.f / std::max(1.f, lockIcon->getContentSize().height);
        lockIcon->setScale(scale);
        lockIcon->setPosition({20.f, kSummaryH * 0.5f});
        summary->addChild(lockIcon, 1);
        textLeft = 36.f;
    }

    auto* sumTitle = CCLabelBMFont::create(
        tr("pai.news.join.banner_title", "Acceso a foro privado").c_str(), "bigFont.fnt");
    sumTitle->setAnchorPoint({0.f, 0.5f});
    sumTitle->setColor(kCyanColor);
    sumTitle->setScale(0.42f);
    paimon::ui::shrinkLabelToFit(sumTitle, kWellW - textLeft - 10.f);
    sumTitle->setPosition({textLeft, 25.f});
    summary->addChild(sumTitle, 1);

    auto* sumSub = CCLabelBMFont::create(
        tr("pai.news.join.banner_sub", "Usa /code en el servidor de Discord para obtenerlo").c_str(),
        "goldFont.fnt"
    );
    sumSub->setAnchorPoint({0.f, 0.5f});
    sumSub->setScale(0.36f);
    paimon::ui::shrinkLabelToFit(sumSub, kWellW - textLeft - 10.f);
    sumSub->setPosition({textLeft, 11.f});
    summary->addChild(sumSub, 1);

    // Zone 3 — Code Input Well
    auto* bodyWell = paimon::ui::makeInset({kWellW, kBodyH}, 75);
    bodyWell->setPosition({kLeftX, kBodyY});
    m_mainLayer->addChild(bodyWell, 2);

    auto* promptLbl = CCLabelBMFont::create(
        tr("pai.news.join.prompt", "Código de invitación (PAIM-XXXX-XXXX-XXXX)").c_str(),
        "goldFont.fnt"
    );
    promptLbl->setAnchorPoint({0.5f, 0.5f});
    promptLbl->setScale(0.42f);
    paimon::ui::shrinkLabelToFit(promptLbl, kWellW - 20.f);
    promptLbl->setPosition({kPopupW * 0.5f, kBodyY + kBodyH - 16.f});
    m_mainLayer->addChild(promptLbl, 3);

    float const inputScale = 0.72f;
    float const targetW = kWellW - 36.f;
    m_codeInput = TextInput::create(targetW / inputScale, "PAIM-XXXX-XXXX-XXXX", "bigFont.fnt");
    if (m_codeInput) {
        m_codeInput->setScale(inputScale);
        m_codeInput->setMaxCharCount(24);
        paimon::ui::enableUnicodeTextInput(m_codeInput, CommonFilter::Any);
        m_codeInput->setPosition({kPopupW * 0.5f, kBodyY + 42.f});
        m_codeInput->setCallback(paimon::ui::safeTextInputCallback<JoinPrivateForumPopup>(
            this, &JoinPrivateForumPopup::onCodeChanged
        ));
        m_mainLayer->addChild(m_codeInput, 4);
    }

    m_spinner = LoadingSpinner::create(22.f);
    if (m_spinner) {
        m_spinner->setPosition({kPopupW * 0.5f, kBodyY + 14.f});
        m_spinner->setVisible(false);
        m_mainLayer->addChild(m_spinner, 5);
    }

    // Zone 4 — Footer
    m_statusLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_statusLabel->setAnchorPoint({0.f, 0.5f});
    m_statusLabel->setScale(0.42f);
    m_statusLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_statusLabel, 4);

    auto* footerMenu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(footerMenu, 10);

    WeakRef<JoinPrivateForumPopup> weak = this;
    m_cancelBtn = paimon::ui::makeButton(
        tr("pai.news.link.cancel", "Cancelar").c_str(),
        [weak] {
            if (auto self = weak.lock()) self->onClose(nullptr);
        },
        paimon::ui::Btn::Gray, 76.f, 0.62f, "goldFont.fnt"
    );
    m_submitBtn = paimon::ui::makeButton(
        tr("pai.news.join.submit", "Unirse").c_str(),
        [weak] {
            if (auto self = weak.lock()) self->onSubmit();
        },
        paimon::ui::Btn::Green, 86.f, 0.62f, "goldFont.fnt"
    );

    std::vector<CCMenuItem*> footerBtns;
    if (m_cancelBtn) {
        footerMenu->addChild(m_cancelBtn);
        footerBtns.push_back(m_cancelBtn);
    }
    if (m_submitBtn) {
        footerMenu->addChild(m_submitBtn);
        footerBtns.push_back(m_submitBtn);
    }
    paimon::ui::layoutButtonRow(
        footerBtns, kLeftX + 120.f, kLeftX + kWellW, kFooterY, 6.f, paimon::ui::RowAlign::Right
    );

    updateSubmitState();
    return true;
}

void JoinPrivateForumPopup::onClose(CCObject* sender) {
    if (m_codeInput) m_codeText = m_codeInput->getString();
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_codeInput = nullptr;
    PaimonPopup::onClose(sender);
}

void JoinPrivateForumPopup::onCodeChanged(std::string const& text) {
    m_codeText = text;
    if (m_statusLabel) m_statusLabel->setString("");
    updateSubmitState();
}

void JoinPrivateForumPopup::updateSubmitState() {
    bool const valid = !m_submitting && !normalizePrivateForumCode(m_codeText).empty();
    setNativeButtonEnabled(m_submitBtn, valid, paimon::ui::Btn::Green);
    if (m_cancelBtn) m_cancelBtn->setEnabled(!m_submitting);
}

void JoinPrivateForumPopup::setStatus(std::string const& text, ccColor3B color) {
    if (!m_statusLabel) return;
    m_statusLabel->setString(text.c_str());
    m_statusLabel->setColor(color);
    m_statusLabel->setScale(0.42f);
    paimon::ui::shrinkLabelToFit(m_statusLabel, 145.f);
}

void JoinPrivateForumPopup::onSubmit() {
    if (m_submitting) return;
    if (m_codeInput) m_codeText = m_codeInput->getString();
    auto const canonical = normalizePrivateForumCode(m_codeText);
    if (canonical.empty()) {
        setStatus(tr("pai.news.join.invalid_fmt", "Código inválido"), paimon::ui::palette::danger);
        return;
    }

    auto const acc = AccountVerifier::get().verify();
    if (!acc.loggedIn()) {
        PaimonNotify::show(
            tr("pai.news.auth_required_gd", "Inicia sesión en Geometry Dash para continuar."),
            NotificationIcon::Warning
        );
        return;
    }

    std::string reason;
    if (!paimon::modauth::hasVerifiedVoteEligibility(&reason)) {
        auto const token = HttpClient::get().getSessionToken();
        if (token.empty() || !paimon::auth::UnifiedAuthFlow::validSessionToken(token, acc.accountID)) {
            PaimonNotify::show(
                tr("pai.news.auth_required_verify", "Verifica tu cuenta en Paimbnails para continuar."),
                NotificationIcon::Warning
            );
            paimon::modauth::showPanel();
            return;
        }
    }

    m_submitting = true;
    if (m_codeInput) m_codeInput->unfocus();
    if (m_spinner) m_spinner->setVisible(true);
    setStatus(tr("pai.news.join.checking", "Verificando..."), paimon::ui::palette::gold);
    updateSubmitState();

    WeakRef<JoinPrivateForumPopup> weak = this;
    NewsService::get().joinPrivateForum(
        canonical,
        [weak](bool ok, std::optional<NewsProvider> const& provider, std::string const& err) {
            auto self = weak.lock();
            if (!self) return;
            self->m_submitting = false;
            if (self->m_spinner) self->m_spinner->setVisible(false);
            self->updateSubmitState();

            if (!ok || !provider) {
                std::string const msg = err.empty()
                    ? tr("pai.news.join.failed", "Código inválido o expirado.")
                    : err;
                self->setStatus(tr("pai.news.join.rejected", "Código rechazado"), paimon::ui::palette::danger);
                PaimonNotify::show(msg, NotificationIcon::Warning);
                return;
            }

            PaimonNotify::show(
                fmt::format("Foro privado desbloqueado: {}", provider->name),
                NotificationIcon::Success
            );
            auto cb = self->m_onJoined;
            auto joinedProvider = *provider;
            self->onClose(nullptr);
            if (cb) cb(joinedProvider);
        }
    );
}

} // namespace paimon::news
