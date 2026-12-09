#include "SuggestNewsForumPopup.hpp"

#include "../services/PaimbnailsNewsService.hpp"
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

constexpr float kPopupW = 460.f;
constexpr float kPopupH = 300.f;
constexpr float kListW = 384.f;
constexpr float kListH = 136.f;
constexpr float kListY = 42.f;
constexpr float kLeftX = (kPopupW - kListW) * 0.5f; // 38.f
constexpr float kSummaryH = 38.f;
constexpr float kSummaryY = 223.f;
constexpr float kToolbarY = 199.f;
constexpr float kFooterY = 22.f;

constexpr ccColor3B kCPColor{95, 230, 255};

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

void updateToggleChipSkin(CCMenuItemSpriteExtra* item, bool active) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    paimon::ui::setButtonSkin(item, active ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray);
    item->updateSprite();
    item->setScale(baseScale);
    item->m_baseScale = baseScale;
}

} // namespace

SuggestNewsForumPopup* SuggestNewsForumPopup::create(SubmittedCallback onSubmitted) {
    auto* popup = new SuggestNewsForumPopup();
    if (popup->init(std::move(onSubmitted))) {
        popup->autorelease();
        return popup;
    }
    delete popup;
    return nullptr;
}

bool SuggestNewsForumPopup::init(SubmittedCallback onSubmitted) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    m_onSubmitted = std::move(onSubmitted);

    paimon::markDynamicPopup(this);
    this->setID("suggest-news-forum-popup"_spr);
    this->setTitle(tr("pai.news.suggest.title", "Sugerir foro de noticias").c_str(), "goldFont.fnt", 0.7f, 20.f);
    this->addInfoButton(
        tr("pai.news.suggest.info_title", "Cómo funciona"),
        tr("pai.news.suggest.info",
           "Cualquier usuario verificado puede sugerir un canal de Discord como foro de noticias.\n\n"
           "<cg>Público</c>: aparece en las listas públicas y en el Top de noticias.\n"
           "<cb>Privado</c>: queda oculto del Top/listas; al aprobarse se genera un código "
           "vinculado al servidor (consúltalo con <cy>/code</c> en Discord).\n\n"
           "El bot debe estar en el servidor con permiso de leer mensajes en ese canal.")
    );

    // Zone 1 — Top Summary Inset (384 x 38)
    auto* summary = paimon::ui::makeInset({kListW, kSummaryH}, 80);
    summary->setPosition({kLeftX, kSummaryY});
    m_mainLayer->addChild(summary, 2);

    float textLeft = 12.f;
    if (auto* newsIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_infoIcon_001.png")) {
        float const scale = 18.f / std::max(1.f, newsIcon->getContentSize().height);
        newsIcon->setScale(scale);
        newsIcon->setPosition({20.f, kSummaryH * 0.5f});
        summary->addChild(newsIcon, 1);
        textLeft = 36.f;
    }

    auto* sumTitle = CCLabelBMFont::create(
        tr("pai.news.suggest.banner_title", "Conecta tu canal de Discord").c_str(),
        "bigFont.fnt"
    );
    sumTitle->setAnchorPoint({0.f, 0.5f});
    sumTitle->setColor(kCPColor);
    sumTitle->setScale(0.42f);
    paimon::ui::shrinkLabelToFit(sumTitle, kListW - textLeft - 10.f);
    sumTitle->setPosition({textLeft, 25.f});
    summary->addChild(sumTitle, 1);

    auto* sumSub = CCLabelBMFont::create(
        tr("pai.news.suggest.banner_sub", "Requiere Paimbnails Bot en el servidor · Revisado por admins").c_str(),
        "goldFont.fnt"
    );
    sumSub->setAnchorPoint({0.f, 0.5f});
    sumSub->setScale(0.36f);
    paimon::ui::shrinkLabelToFit(sumSub, kListW - textLeft - 10.f);
    sumSub->setPosition({textLeft, 11.f});
    summary->addChild(sumSub, 1);

    // Zone 2 — Visibility Selector Toolbar (y = kToolbarY)
    auto* toolbarMenu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(toolbarMenu, 10);

    WeakRef<SuggestNewsForumPopup> weak = this;
    m_publicBtn = paimon::ui::makeButton(
        tr("pai.news.suggest.vis_public", "Publico").c_str(),
        [weak] {
            if (auto self = weak.lock()) self->setPrivateSelected(false);
        },
        paimon::ui::Btn::Cyan, 74.f, 0.60f, "goldFont.fnt"
    );
    m_privateBtn = paimon::ui::makeButton(
        tr("pai.news.suggest.vis_private", "Privado").c_str(),
        [weak] {
            if (auto self = weak.lock()) self->setPrivateSelected(true);
        },
        paimon::ui::Btn::Gray, 74.f, 0.60f, "goldFont.fnt"
    );

    std::vector<CCMenuItem*> visBtns;
    if (m_publicBtn) {
        toolbarMenu->addChild(m_publicBtn);
        visBtns.push_back(m_publicBtn);
    }
    if (m_privateBtn) {
        toolbarMenu->addChild(m_privateBtn);
        visBtns.push_back(m_privateBtn);
    }
    paimon::ui::layoutButtonRow(
        visBtns, kLeftX, kLeftX + 160.f, kToolbarY, 6.f, paimon::ui::RowAlign::Left
    );

    m_visHintLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_visHintLabel->setAnchorPoint({0.f, 0.5f});
    m_visHintLabel->setPosition({kLeftX + 162.f, kToolbarY});
    m_mainLayer->addChild(m_visHintLabel, 4);

    // Zone 3 — Form Well (384 x 136)
    auto* formWell = paimon::ui::makeInset({kListW, kListH}, 78);
    formWell->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(formWell, 2);

    float const labelX = kLeftX + 12.f;
    float const inputLeft = kLeftX + 132.f;
    float const inputW = (kLeftX + kListW - 12.f) - inputLeft;
    float const inputCenterX = inputLeft + inputW * 0.5f;
    float const inputScale = 0.65f;

    auto makeRowLabel = [&](std::string const& txt, float y) {
        auto* lbl = CCLabelBMFont::create(txt.c_str(), "goldFont.fnt");
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setScale(0.42f);
        paimon::ui::shrinkLabelToFit(lbl, 114.f);
        lbl->setPosition({labelX, y});
        m_mainLayer->addChild(lbl, 4);
    };

    float const row1Y = kListY + kListH - 25.f;
    float const row2Y = kListY + kListH - 68.f;
    float const row3Y = kListY + kListH - 111.f;

    makeRowLabel(tr("pai.news.suggest.channel_lbl", "ID del canal *"), row1Y);
    m_channelInput = TextInput::create(inputW / inputScale, "1476641913582129353", "bigFont.fnt");
    if (m_channelInput) {
        m_channelInput->setScale(inputScale);
        m_channelInput->setMaxCharCount(22);
        paimon::ui::enableUnicodeTextInput(m_channelInput, CommonFilter::Uint);
        m_channelInput->setPosition({inputCenterX, row1Y});
        m_channelInput->setCallback(paimon::ui::safeTextInputCallback<SuggestNewsForumPopup>(
            this, &SuggestNewsForumPopup::onChannelIdChanged
        ));
        m_mainLayer->addChild(m_channelInput, 5);
    }

    makeRowLabel(tr("pai.news.suggest.name_lbl", "Nombre (opcional)"), row2Y);
    m_nameInput = TextInput::create(inputW / inputScale, tr("pai.news.suggest.name_ph", "Nombre visible...").c_str(), "bigFont.fnt");
    if (m_nameInput) {
        m_nameInput->setScale(inputScale);
        m_nameInput->setMaxCharCount(48);
        paimon::ui::enableUnicodeTextInput(m_nameInput, CommonFilter::Text);
        m_nameInput->setPosition({inputCenterX, row2Y});
        m_nameInput->setCallback(paimon::ui::safeTextInputCallback<SuggestNewsForumPopup>(
            this, &SuggestNewsForumPopup::onNameChanged
        ));
        m_mainLayer->addChild(m_nameInput, 5);
    }

    makeRowLabel(tr("pai.news.suggest.desc_lbl", "Descripción"), row3Y);
    m_descInput = TextInput::create(inputW / inputScale, tr("pai.news.suggest.desc_ph", "De qué trata tu servidor...").c_str(), "bigFont.fnt");
    if (m_descInput) {
        m_descInput->setScale(inputScale);
        m_descInput->setMaxCharCount(200);
        paimon::ui::enableUnicodeTextInput(m_descInput, CommonFilter::Text);
        m_descInput->setPosition({inputCenterX, row3Y});
        m_descInput->setCallback(paimon::ui::safeTextInputCallback<SuggestNewsForumPopup>(
            this, &SuggestNewsForumPopup::onDescChanged
        ));
        m_mainLayer->addChild(m_descInput, 5);
    }

    m_spinner = LoadingSpinner::create(24.f);
    if (m_spinner) {
        m_spinner->setPosition({kPopupW * 0.5f, kListY + kListH * 0.5f});
        m_spinner->setVisible(false);
        m_mainLayer->addChild(m_spinner, 12);
    }

    // Zone 4 — Footer (y = kFooterY)
    m_statusLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_statusLabel->setAnchorPoint({0.f, 0.5f});
    m_statusLabel->setScale(0.42f);
    m_statusLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_statusLabel, 4);

    auto* footerMenu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(footerMenu, 10);

    m_cancelBtn = paimon::ui::makeButton(
        tr("pai.news.link.cancel", "Cancelar").c_str(),
        [weak] {
            if (auto self = weak.lock()) self->onClose(nullptr);
        },
        paimon::ui::Btn::Gray, 78.f, 0.62f, "goldFont.fnt"
    );
    m_submitBtn = paimon::ui::makeButton(
        tr("pai.news.suggest.submit", "Enviar").c_str(),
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
        footerBtns, kLeftX + 180.f, kLeftX + kListW, kFooterY, 6.f, paimon::ui::RowAlign::Right
    );

    setPrivateSelected(false);
    updateSubmitState();
    return true;
}

void SuggestNewsForumPopup::onClose(CCObject* sender) {
    if (m_channelInput) m_channelIdText = m_channelInput->getString();
    if (m_nameInput) m_nameText = m_nameInput->getString();
    if (m_descInput) m_descText = m_descInput->getString();
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_channelInput = nullptr;
    m_nameInput = nullptr;
    m_descInput = nullptr;
    PaimonPopup::onClose(sender);
}

void SuggestNewsForumPopup::setPrivateSelected(bool isPrivate) {
    m_isPrivate = isPrivate;
    updateToggleChipSkin(m_publicBtn, !isPrivate);
    updateToggleChipSkin(m_privateBtn, isPrivate);

    if (m_visHintLabel) {
        auto const text = isPrivate
            ? tr("pai.news.suggest.hint_private", "Oculto del Top · código vía /code en Discord")
            : tr("pai.news.suggest.hint_public", "Visible en el Top y listas públicas");
        m_visHintLabel->setString(text.c_str());
        m_visHintLabel->setColor(isPrivate ? kCPColor : paimon::ui::palette::gold);
        m_visHintLabel->setScale(0.38f);
        paimon::ui::shrinkLabelToFit(m_visHintLabel, kLeftX + kListW - (kLeftX + 162.f));
    }
}

void SuggestNewsForumPopup::onChannelIdChanged(std::string const& text) {
    m_channelIdText = text;
    if (m_statusLabel) m_statusLabel->setString("");
    updateSubmitState();
}

void SuggestNewsForumPopup::onNameChanged(std::string const& text) {
    m_nameText = text;
}

void SuggestNewsForumPopup::onDescChanged(std::string const& text) {
    m_descText = text;
}

void SuggestNewsForumPopup::updateSubmitState() {
    bool const valid = !m_submitting && isValidDiscordChannelId(m_channelIdText);
    setNativeButtonEnabled(m_submitBtn, valid, paimon::ui::Btn::Green);
    if (m_cancelBtn) m_cancelBtn->setEnabled(!m_submitting);
}

void SuggestNewsForumPopup::setStatus(std::string const& text, ccColor3B color) {
    if (!m_statusLabel) return;
    m_statusLabel->setString(text.c_str());
    m_statusLabel->setColor(color);
    m_statusLabel->setScale(0.40f);
    paimon::ui::shrinkLabelToFit(m_statusLabel, 175.f);
}

void SuggestNewsForumPopup::onSubmit() {
    if (m_submitting) return;
    if (m_channelInput) m_channelIdText = m_channelInput->getString();
    if (m_nameInput) m_nameText = m_nameInput->getString();
    if (m_descInput) m_descText = m_descInput->getString();

    if (!isValidDiscordChannelId(m_channelIdText)) {
        setStatus(tr("pai.news.suggest.bad_id", "ID inválido (17-22 dígitos)"), paimon::ui::palette::danger);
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
    if (m_channelInput) m_channelInput->unfocus();
    if (m_nameInput) m_nameInput->unfocus();
    if (m_descInput) m_descInput->unfocus();
    if (m_spinner) m_spinner->setVisible(true);
    setStatus(tr("pai.news.suggest.sending", "Enviando..."), paimon::ui::palette::gold);
    updateSubmitState();

    WeakRef<SuggestNewsForumPopup> weak = this;
    NewsService::get().suggestForum(
        m_channelIdText,
        m_nameText,
        m_descText,
        m_isPrivate,
        [weak](bool ok, std::string const& message) {
            auto self = weak.lock();
            if (!self) return;
            self->m_submitting = false;
            if (self->m_spinner) self->m_spinner->setVisible(false);
            self->updateSubmitState();

            if (!ok) {
                self->setStatus(tr("pai.news.suggest.failed", "Error al enviar"), paimon::ui::palette::danger);
                PaimonNotify::show(message, NotificationIcon::Warning);
                return;
            }

            PaimonNotify::show(message, NotificationIcon::Success);
            auto cb = self->m_onSubmitted;
            self->onClose(nullptr);
            if (cb) cb();
        }
    );
}

} // namespace paimon::news
