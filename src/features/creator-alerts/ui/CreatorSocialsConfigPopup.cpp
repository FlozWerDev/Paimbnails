#include "CreatorSocialsConfigPopup.hpp"
#include "CreatorSubscriptionsPopup.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeText.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../services/CreatorAlertService.hpp"
#include "PlatformIconHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <fmt/format.h>
#include <algorithm>

using namespace geode::prelude;

namespace paimon::creatoralerts {

namespace {

namespace ui = paimon::ui;

constexpr float kPopupW = 460.f;
constexpr float kPopupH = 304.f;
constexpr float kListW = 384.f;
constexpr float kRowH = 42.f;
constexpr float kListH = kRowH * static_cast<float>(kPlatformCount); // 168.f
constexpr float kListY = 42.f;
constexpr float kLeftX = (kPopupW - kListW) * 0.5f; // 38.f
constexpr float kSummaryH = 42.f;
constexpr float kSummaryY = 222.f;
constexpr float kFooterY = 22.f;

constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor4B kRowDark{161, 88, 44, 255};
constexpr ccColor4B kRowLight{194, 114, 62, 255};
constexpr ccColor4B kRowLine{0, 0, 0, 55};

bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

char const* tx(char const* es, char const* en) {
    return isSpanish() ? es : en;
}

std::string formatSocialCount(int count, bool es) {
    if (es) return count == 1 ? "1 red" : fmt::format("{} redes", count);
    return count == 1 ? "1 social" : fmt::format("{} socials", count);
}

std::string formatSubscriberCount(int count, bool es) {
    if (es) return count == 1 ? "1 suscriptor" : fmt::format("{} suscriptores", count);
    return count == 1 ? "1 subscriber" : fmt::format("{} subscribers", count);
}

void updatePillInPlace(CCMenuItemSpriteExtra* item, char const* text, ui::Btn skin, bool enabled = true) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    item->setEnabled(enabled);
    if (auto* spr = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        spr->setString(text ? text : "");
        spr->updateBGImage(ui::buttonTexture(enabled ? skin : ui::Btn::Gray));
        if (spr->m_label) {
            float const inner = std::max(8.f, spr->getContentSize().width - 14.f);
            spr->m_label->limitLabelWidth(inner, spr->m_scale, 0.1f);
            spr->m_label->setColor(enabled ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170});
        }
        item->updateSprite();
    }
    item->setScale(baseScale);
    item->m_baseScale = baseScale;
}

CCNode* makeRowShell(float width, float height, bool even) {
    auto* row = CCNode::create();
    row->setContentSize({width, height});
    row->setAnchorPoint({0.f, 0.f});

    auto* bg = CCLayerColor::create(even ? kRowDark : kRowLight, width, height);
    bg->setPosition({0.f, 0.f});
    row->addChild(bg, 0);

    auto* line = CCLayerColor::create(kRowLine, width, 1.f);
    line->setPosition({0.f, 0.f});
    row->addChild(line, 1);

    return row;
}

} // namespace

CreatorSocialsConfigPopup* CreatorSocialsConfigPopup::create(
    int accountID,
    std::string const& username,
    std::string const& gdTwitch,
    std::string const& gdYoutube,
    geode::CopyableFunction<void()> onSaved
) {
    auto* ret = new CreatorSocialsConfigPopup();
    if (ret && ret->init(accountID, username, gdTwitch, gdYoutube, std::move(onSaved))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CreatorSocialsConfigPopup::init(
    int accountID,
    std::string const& username,
    std::string const& gdTwitch,
    std::string const& gdYoutube,
    geode::CopyableFunction<void()> onSaved
) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    m_accountID = accountID;
    m_username = paimon::text::sanitizeDisplayText(username, 32);
    m_gdTwitch = normalizeHandleInput(Platform::Twitch, gdTwitch);
    m_gdYoutube = normalizeHandleInput(Platform::YouTube, gdYoutube);
    m_onSaved = std::move(onSaved);

    this->setID("creator-socials-config-popup"_spr);
    paimon::markDynamicPopup(this);
    this->setTitle(tx("Tus Redes y Alertas", "Your Socials & Alerts"), "goldFont.fnt", 0.66f, 20.f);
    this->addInfoButton(
        tx("Alertas Automaticas", "Automatic Alerts"),
        tx(
            "Vincula tu <cp>Twitch</cp>, <cg>Kick</cg>, <cr>TikTok</cr> o <co>YouTube</co> en <cy>akiomae</cy>.\n"
            "El servidor revisa tus canales automaticamente cada pocos segundos: apenas prendas stream o subas contenido, quienes tengan activado tu boton de <cg>Notify</cg> reciben la tarjeta arriba a la derecha.",
            "Link your <cp>Twitch</cp>, <cg>Kick</cg>, <cr>TikTok</cr>, or <co>YouTube</co> on <cy>akiomae</cy>.\n"
            "The server automatically monitors your channels: as soon as you go live or upload, users who enabled your <cg>Notify</cg> button receive the top-right toast."
        )
    );

    // Top summary inset
    auto* summary = ui::makeInset({kListW, kSummaryH}, 80);
    summary->setPosition({kLeftX, kSummaryY});
    m_mainLayer->addChild(summary, 2);

    auto* bell = paimon::SpriteHelper::safeCreate("paim_dock_bell.png"_spr);
    if (!bell) bell = paimon::SpriteHelper::safeCreateWithFrameName("accountBtn_requests_001.png");
    if (bell) {
        float const maxD = std::max(bell->getContentWidth(), bell->getContentHeight());
        if (maxD > 1.f) bell->setScale(20.f / maxD);
        bell->setPosition({18.f, kSummaryH * 0.5f});
        summary->addChild(bell);
    }

    auto* nameLbl = CCLabelBMFont::create(
        m_username.empty() ? tx("Tu Perfil", "Your Profile") : m_username.c_str(),
        "bigFont.fnt"
    );
    nameLbl->setAnchorPoint({0.f, 0.5f});
    nameLbl->setPosition({36.f, 28.f});
    nameLbl->setScale(0.40f);
    ui::shrinkLabelToFit(nameLbl, 160.f);
    summary->addChild(nameLbl);

    m_summarySubLabel = CCLabelBMFont::create(tx("Cargando desde akiomae...", "Loading from akiomae..."), "goldFont.fnt");
    m_summarySubLabel->setAnchorPoint({0.f, 0.5f});
    m_summarySubLabel->setPosition({36.f, 13.f});
    m_summarySubLabel->setScale(0.34f);
    ui::shrinkLabelToFit(m_summarySubLabel, 180.f);
    summary->addChild(m_summarySubLabel);

    auto* topMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(topMenu, 4);
    WeakRef<CreatorSocialsConfigPopup> self = this;

    bool const hasGdSocials = !m_gdTwitch.empty() || !m_gdYoutube.empty();
    m_importBtn = ui::makeButton(
        tx("Importar GD", "Import GD"),
        [self]() {
            if (auto p = self.lock()) p->onImportFromGD();
        },
        hasGdSocials ? ui::Btn::Blue : ui::Btn::Gray, 84.f, 0.54f, "goldFont.fnt"
    );
    m_importBtn->setEnabled(hasGdSocials);
    m_importBtn->setPosition({kLeftX + kListW - 118.f, kSummaryY + kSummaryH * 0.5f});
    topMenu->addChild(m_importBtn);

    auto* previewBtn = ui::makeButton(
        tx("Probar", "Preview"),
        [self]() {
            if (auto p = self.lock()) p->onPreviewToast();
        },
        ui::Btn::Cyan, 66.f, 0.54f, "goldFont.fnt"
    );
    previewBtn->setPosition({kLeftX + kListW - 39.f, kSummaryY + kSummaryH * 0.5f});
    topMenu->addChild(previewBtn);

    // Main brown well (exact fit for all 4 platforms)
    auto* listBg = CCLayerColor::create(kListColor, kListW, kListH);
    listBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(listBg, 2);

    for (size_t i = 0; i < kPlatformCount; ++i) {
        Platform const plat = kAllPlatforms[i];
        float const rowY = kListY + kListH - (static_cast<float>(i) + 1.f) * kRowH;

        auto* row = makeRowShell(kListW, kRowH, (i % 2) == 0);
        row->setPosition({kLeftX, rowY});
        m_mainLayer->addChild(row, 3);

        // Platform icon
        CCNode* glyph = createPlatformIconSprite(plat, 30.f);
        if (!glyph) {
            auto* tag = CCLabelBMFont::create(platformShortTag(plat), "bigFont.fnt");
            tag->setScale(0.42f);
            tag->setColor(platformColor(plat));
            glyph = tag;
        }
        glyph->setPosition({21.f, kRowH * 0.5f});
        row->addChild(glyph, 3);

        auto* platLbl = CCLabelBMFont::create(platformDisplayName(plat), "bigFont.fnt");
        platLbl->setAnchorPoint({0.f, 0.5f});
        platLbl->setPosition({42.f, 28.f});
        platLbl->setScale(0.34f);
        ui::shrinkLabelToFit(platLbl, 72.f);
        row->addChild(platLbl, 2);

        auto* stLbl = CCLabelBMFont::create(tx("Sin vincular", "Unlinked"), "goldFont.fnt");
        stLbl->setAnchorPoint({0.f, 0.5f});
        stLbl->setPosition({42.f, 12.f});
        stLbl->setScale(0.29f);
        stLbl->setColor(ui::palette::dim);
        ui::shrinkLabelToFit(stLbl, 74.f);
        row->addChild(stLbl, 2);
        m_statusLabels[i] = stLbl;

        auto* input = TextInput::create(192.f, tx("@usuario o URL", "@username or URL"), "chatFont.fnt");
        input->setPosition({kLeftX + 218.f, rowY + kRowH * 0.5f});
        input->setScale(0.88f);
        input->setMaxCharCount(96);
        input->setCallback([self, i](std::string const& text) {
            if (auto p = self.lock()) {
                p->m_draftHandles[i] = text;
            }
        });
        m_mainLayer->addChild(input, 4);
        m_inputs[i] = input;

        // Non-interactive native GD ButtonSprite status badge on the right
        if (auto* badgeBtn = ui::makeButtonSprite("OFF", ui::Btn::Gray, 56.f, 0.55f, "goldFont.fnt")) {
            badgeBtn->setPosition({kListW - 36.f, kRowH * 0.5f});
            row->addChild(badgeBtn, 3);
            m_statusBadges[i] = badgeBtn;
        }
    }

    // ListBorders uses a centered anchor ({0.5, 0.5})
    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
        m_mainLayer->addChild(borders, 5);
    }

    // Footer
    m_footerStatusLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_footerStatusLabel->setAnchorPoint({0.f, 0.5f});
    m_footerStatusLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_footerStatusLabel->setScale(0.38f);
    m_mainLayer->addChild(m_footerStatusLabel, 4);

    auto* footerMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(footerMenu, 4);

    auto* subsBtn = ui::makeButton(
        tx("Mis alertas", "My Alerts"),
        []() {
            if (auto* p = CreatorSubscriptionsPopup::create()) p->show();
        },
        ui::Btn::Cyan, 92.f, 0.60f, "goldFont.fnt"
    );
    subsBtn->setPosition({kLeftX + kListW - 142.f, kFooterY});
    footerMenu->addChild(subsBtn);

    m_saveBtn = ui::makeButton(
        tx("Guardar", "Save"),
        [self]() {
            if (auto p = self.lock()) p->onSave();
        },
        ui::Btn::Green, 88.f, 0.64f, "goldFont.fnt"
    );
    m_saveBtn->setPosition({kLeftX + kListW - 44.f, kFooterY});
    footerMenu->addChild(m_saveBtn);

    updateSummaryAndButtons();
    fetchCurrentProfile();
    return true;
}

void CreatorSocialsConfigPopup::fetchCurrentProfile() {
    m_loading = true;
    updateSummaryAndButtons();

    WeakRef<CreatorSocialsConfigPopup> self = this;
    CreatorAlertService::get().fetchProfile(
        m_accountID,
        true,
        [self](bool ok, CreatorProfileData data, std::string const& err) {
            auto popup = self.lock();
            if (!popup) return;
            popup->m_loading = false;
            if (!ok) {
                popup->m_error = err;
            } else {
                popup->m_error.clear();
                popup->m_profile = std::move(data);
                popup->m_draftHandles = popup->m_profile.socials;
                popup->applyDraftToInputs();
            }
            popup->updateSummaryAndButtons();
        }
    );
}

void CreatorSocialsConfigPopup::syncInputsToDraft() {
    if (m_inputsDetached) return;
    for (size_t i = 0; i < kPlatformCount; ++i) {
        if (m_inputs[i]) {
            m_draftHandles[i] = m_inputs[i]->getString();
        }
    }
}

void CreatorSocialsConfigPopup::applyDraftToInputs() {
    if (m_inputsDetached) return;
    for (size_t i = 0; i < kPlatformCount; ++i) {
        if (m_inputs[i]) {
            m_inputs[i]->setString(m_draftHandles[i], false);
        }
    }
}

void CreatorSocialsConfigPopup::updateSummaryAndButtons() {
    bool const es = isSpanish();
    if (m_summarySubLabel) {
        if (!m_error.empty()) {
            m_summarySubLabel->setString(paimon::text::sanitizeDisplayText(m_error, 34).c_str());
            m_summarySubLabel->setColor(ui::palette::danger);
        } else if (m_loading) {
            m_summarySubLabel->setString(tx("Sincronizando...", "Syncing..."));
            m_summarySubLabel->setColor(ui::palette::gold);
        } else {
            m_summarySubLabel->setString(fmt::format(
                "{} | {}",
                formatSocialCount(m_profile.linkedCount(), es),
                formatSubscriberCount(m_profile.subscriberCount, es)
            ).c_str());
            m_summarySubLabel->setColor(ui::palette::gold);
        }
        ui::shrinkLabelToFit(m_summarySubLabel, 180.f);
    }

    for (size_t i = 0; i < kPlatformCount; ++i) {
        std::string const& savedHandle = m_profile.socials[i];
        bool const linked = !savedHandle.empty();
        bool const isLive = linked && m_profile.liveState[i].isLive;

        if (m_statusLabels[i]) {
            if (isLive) {
                m_statusLabels[i]->setString(tx("EN VIVO", "LIVE"));
                m_statusLabels[i]->setColor({125, 255, 145});
            } else if (linked) {
                m_statusLabels[i]->setString(tx("Vinculado", "Linked"));
                m_statusLabels[i]->setColor(ui::palette::info);
            } else {
                m_statusLabels[i]->setString(tx("Sin vincular", "Unlinked"));
                m_statusLabels[i]->setColor(ui::palette::dim);
            }
            ui::shrinkLabelToFit(m_statusLabels[i], 74.f);
        }

        if (auto* spr = m_statusBadges[i]) {
            ui::Btn const skin = isLive ? ui::Btn::Red : (linked ? ui::Btn::Cyan : ui::Btn::Gray);
            char const* caption = isLive ? "LIVE" : (linked ? "AUTO" : "OFF");
            spr->setString(caption);
            spr->updateBGImage(ui::buttonTexture(skin));
            if (spr->m_label) {
                float const inner = std::max(8.f, spr->getContentSize().width - 14.f);
                spr->m_label->limitLabelWidth(inner, spr->m_scale, 0.1f);
                spr->m_label->setColor(
                    (isLive || linked) ? ccColor3B{255, 255, 255} : ccColor3B{195, 195, 200}
                );
            }
            spr->setScale(0.55f);
        }
    }

    updatePillInPlace(
        m_saveBtn,
        m_saving ? tx("Guardando", "Saving") : tx("Guardar", "Save"),
        ui::Btn::Green,
        !m_saving
    );

    if (m_footerStatusLabel) {
        m_footerStatusLabel->setString(tx("Deteccion auto - akiomae", "Auto check - akiomae"));
        m_footerStatusLabel->setColor(ui::palette::gold);
        ui::shrinkLabelToFit(m_footerStatusLabel, 150.f);
    }
}

void CreatorSocialsConfigPopup::onImportFromGD() {
    syncInputsToDraft();
    bool changed = false;
    if (!m_gdTwitch.empty() && m_draftHandles[platformIndex(Platform::Twitch)].empty()) {
        m_draftHandles[platformIndex(Platform::Twitch)] = m_gdTwitch;
        changed = true;
    }
    if (!m_gdYoutube.empty() && m_draftHandles[platformIndex(Platform::YouTube)].empty()) {
        m_draftHandles[platformIndex(Platform::YouTube)] = m_gdYoutube;
        changed = true;
    }
    if (changed) {
        applyDraftToInputs();
        PaimonNotify::show(
            tx("Redes importadas de tu perfil GD. Pulsa Guardar!", "Imported from GD profile. Hit Save!"),
            NotificationIcon::Info
        );
    } else {
        PaimonNotify::show(
            tx("Tus redes de GD ya estan rellenadas.", "Your GD socials are already filled."),
            NotificationIcon::Info
        );
    }
}

void CreatorSocialsConfigPopup::onPreviewToast() {
    CreatorAlertService::get().showPreviewAlert();
}

void CreatorSocialsConfigPopup::onSave() {
    if (m_saving) return;
    syncInputsToDraft();

    std::array<std::string, kPlatformCount> normalized;
    for (size_t i = 0; i < kPlatformCount; ++i) {
        normalized[i] = normalizeHandleInput(kAllPlatforms[i], m_draftHandles[i]);
    }
    m_draftHandles = normalized;
    applyDraftToInputs();

    m_saving = true;
    updateSummaryAndButtons();

    WeakRef<CreatorSocialsConfigPopup> self = this;
    CreatorAlertService::get().saveOwnProfile(
        normalized,
        [self](bool ok, CreatorProfileData data, std::string const& err) {
            auto popup = self.lock();
            if (!popup) return;
            popup->m_saving = false;
            if (!ok) {
                popup->m_error = err;
                popup->updateSummaryAndButtons();
                PaimonNotify::show(err.c_str(), NotificationIcon::Error);
                return;
            }
            popup->m_error.clear();
            popup->m_profile = std::move(data);
            popup->m_draftHandles = popup->m_profile.socials;
            popup->applyDraftToInputs();
            popup->updateSummaryAndButtons();

            PaimonNotify::show(
                tx("Redes guardadas en akiomae!", "Socials saved on akiomae!"),
                NotificationIcon::Success
            );
            auto cb = std::move(popup->m_onSaved);
            popup->onClose(nullptr);
            if (cb) cb();
        }
    );
}

void CreatorSocialsConfigPopup::onExit() {
    paimon::ui::unfocusGeodeTextInputsRecursive(this);
    PaimonPopup::onExit();
}

void CreatorSocialsConfigPopup::cleanup() {
    if (!m_inputsDetached) {
        syncInputsToDraft();
        m_inputsDetached = true;
        paimon::ui::detachGeodeTextInputsRecursive(this);
        m_inputs.fill(nullptr);
    }
    PaimonPopup::cleanup();
}

void CreatorSocialsConfigPopup::onClose(CCObject* sender) {
    if (!m_inputsDetached) {
        syncInputsToDraft();
        m_inputsDetached = true;
        paimon::ui::detachGeodeTextInputsRecursive(this);
        m_inputs.fill(nullptr);
    }
    PaimonPopup::onClose(sender);
}

} // namespace paimon::creatoralerts
