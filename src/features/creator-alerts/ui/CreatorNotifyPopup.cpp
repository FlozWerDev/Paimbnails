#include "CreatorNotifyPopup.hpp"
#include "CreatorSubscriptionsPopup.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeText.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../services/CreatorAlertService.hpp"
#include "PlatformIconHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/utils/web.hpp>
#include <fmt/format.h>
#include <algorithm>

using namespace geode::prelude;

namespace paimon::creatoralerts {

namespace {

namespace ui = paimon::ui;

constexpr float kPopupW = 460.f;
constexpr float kPopupH = 300.f;
constexpr float kListW = 384.f;
constexpr float kListH = 148.f;
constexpr float kListY = 42.f;
constexpr float kLeftX = (kPopupW - kListW) * 0.5f; // 38.f
constexpr float kSummaryH = 42.f;
constexpr float kSummaryY = 219.f;
constexpr float kFooterY = 22.f;
constexpr float kRowH = 48.f;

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

class ViewportClippedMenu : public cocos2d::CCMenu {
public:
    static ViewportClippedMenu* create(cocos2d::CCNode* viewport) {
        auto* ret = new ViewportClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewport;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
        for (CCNode* n = this; n != nullptr; n = n->getParent()) {
            if (!n->isVisible()) return false;
        }
        if (m_viewport) {
            auto pt = touch->getLocation();
            auto size = m_viewport->getContentSize();
            auto bl = m_viewport->convertToWorldSpace({0.f, 0.f});
            auto tr = m_viewport->convertToWorldSpace({size.width, size.height});
            float minX = std::min(bl.x, tr.x);
            float maxX = std::max(bl.x, tr.x);
            float minY = std::min(bl.y, tr.y);
            float maxY = std::max(bl.y, tr.y);
            if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
                return false;
            }
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    cocos2d::CCNode* m_viewport = nullptr;
};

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

CreatorNotifyPopup* CreatorNotifyPopup::create(
    int creatorAccountID,
    std::string const& creatorName,
    geode::CopyableFunction<void()> onSaved
) {
    auto* ret = new CreatorNotifyPopup();
    if (ret && ret->init(creatorAccountID, creatorName, std::move(onSaved))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CreatorNotifyPopup::init(
    int creatorAccountID,
    std::string const& creatorName,
    geode::CopyableFunction<void()> onSaved
) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    m_creatorAccountID = creatorAccountID;
    m_creatorName = paimon::text::sanitizeDisplayText(creatorName, 32);
    m_onSaved = std::move(onSaved);

    this->setID("creator-notify-popup"_spr);
    paimon::markDynamicPopup(this);
    this->setTitle(
        fmt::format("{} {}", tx("Notificar:", "Notify:"), m_creatorName).c_str(),
        "goldFont.fnt", 0.66f, 20.f
    );
    this->addInfoButton(
        tx("Notificaciones del Creador", "Creator Notifications"),
        tx(
            "Marca <cg>Directo</cg> y/o <cb>Subida</cb> en cada red vinculada.\n"
            "Las notificaciones aparecen arriba a la derecha solo cuando <cy>no estas en gameplay activo</cy> (o dentro de PauseLayer).",
            "Check <cg>Live</cg> and/or <cb>Upload</cb> per linked network.\n"
            "Alerts appear at the top-right only when <cy>not in active gameplay</cy> (or inside PauseLayer)."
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

    m_summaryNameLabel = CCLabelBMFont::create(m_creatorName.c_str(), "bigFont.fnt");
    m_summaryNameLabel->setAnchorPoint({0.f, 0.5f});
    m_summaryNameLabel->setPosition({36.f, 28.f});
    m_summaryNameLabel->setScale(0.42f);
    ui::shrinkLabelToFit(m_summaryNameLabel, 175.f);
    summary->addChild(m_summaryNameLabel);

    m_summarySubLabel = CCLabelBMFont::create(tx("Cargando redes...", "Loading socials..."), "goldFont.fnt");
    m_summarySubLabel->setAnchorPoint({0.f, 0.5f});
    m_summarySubLabel->setPosition({36.f, 13.f});
    m_summarySubLabel->setScale(0.36f);
    ui::shrinkLabelToFit(m_summarySubLabel, 185.f);
    summary->addChild(m_summarySubLabel);

    auto* quickMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(quickMenu, 4);
    WeakRef<CreatorNotifyPopup> self = this;

    m_allBtn = ui::makeButton(
        tx("Todo", "All"),
        [self]() {
            if (auto p = self.lock()) p->onToggleAll();
        },
        ui::Btn::Cyan, 68.f, 0.56f, "goldFont.fnt"
    );
    m_allBtn->setPosition({kLeftX + kListW - 114.f, kSummaryY + kSummaryH * 0.5f});
    quickMenu->addChild(m_allBtn);

    m_muteBtn = ui::makeButton(
        tx("Silenciar", "Mute"),
        [self]() {
            if (auto p = self.lock()) p->onToggleMute();
        },
        ui::Btn::Gray, 74.f, 0.56f, "goldFont.fnt"
    );
    m_muteBtn->setPosition({kLeftX + kListW - 41.f, kSummaryY + kSummaryH * 0.5f});
    quickMenu->addChild(m_muteBtn);

    // Main brown list well
    auto* listBg = CCLayerColor::create(kListColor, kListW, kListH);
    listBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(listBg, 2);

    m_listViewport = CCNode::create();
    m_listViewport->setContentSize({kListW, kListH});
    m_listViewport->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(m_listViewport, 3);

    m_scroll = ScrollLayer::create({kListW, kListH});
    m_scroll->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(m_scroll, 3);

    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
        m_mainLayer->addChild(borders, 5);
    }

    m_scrollbar = Scrollbar::create(m_scroll);
    m_scrollbar->setPosition({kLeftX + kListW + 12.f, kListY + kListH * 0.5f});
    m_scrollbar->setVisible(false);
    m_mainLayer->addChild(m_scrollbar, 6);

    m_emptyLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_emptyLabel->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
    m_emptyLabel->setScale(0.35f);
    m_emptyLabel->setVisible(false);
    m_mainLayer->addChild(m_emptyLabel, 8);

    auto* spinner = LoadingSpinner::create(28.f);
    spinner->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
    m_mainLayer->addChild(spinner, 8);
    m_spinner = spinner;

    // Footer
    m_footerStatusLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_footerStatusLabel->setAnchorPoint({0.f, 0.5f});
    m_footerStatusLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_footerStatusLabel->setScale(0.40f);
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

    updateSummaryAndQuickButtons();
    fetchRemoteProfile();
    return true;
}

void CreatorNotifyPopup::fetchRemoteProfile() {
    m_loading = true;
    if (m_spinner) m_spinner->setVisible(true);
    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    WeakRef<CreatorNotifyPopup> self = this;
    CreatorAlertService::get().fetchProfile(
        m_creatorAccountID,
        true,
        [self](bool ok, CreatorProfileData data, std::string const& err) {
            auto popup = self.lock();
            if (!popup) return;
            popup->m_loading = false;
            if (popup->m_spinner) popup->m_spinner->setVisible(false);

            if (!ok) {
                popup->m_error = err;
            } else {
                popup->m_error.clear();
                popup->m_profile = std::move(data);
                if (popup->m_profile.hasMySubscription) {
                    popup->m_draftSubs = popup->m_profile.mySubscription.platforms;
                    popup->m_muted = popup->m_profile.mySubscription.muted;
                } else {
                    popup->m_draftSubs = {};
                    popup->m_muted = false;
                }
            }
            popup->updateSummaryAndQuickButtons();
            popup->rebuildRows();
        }
    );
}

void CreatorNotifyPopup::updateSummaryAndQuickButtons() {
    int const linked = m_profile.linkedCount();
    bool const anyLive = m_profile.anyLive();

    if (m_summarySubLabel) {
        if (!m_error.empty()) {
            m_summarySubLabel->setString(paimon::text::sanitizeDisplayText(m_error, 34).c_str());
            m_summarySubLabel->setColor(ui::palette::danger);
        } else if (m_loading) {
            m_summarySubLabel->setString(tx("Consultando akiomae...", "Querying akiomae..."));
            m_summarySubLabel->setColor(ui::palette::gold);
        } else if (anyLive) {
            m_summarySubLabel->setString(fmt::format(
                "{} | {} {}",
                tx("EN VIVO AHORA", "LIVE NOW"),
                m_profile.subscriberCount,
                tx("seg.", "subs")
            ).c_str());
            m_summarySubLabel->setColor({125, 255, 145});
        } else {
            bool const es = isSpanish();
            std::string netTxt = es
                ? (linked == 1 ? "1 red" : fmt::format("{} redes", linked))
                : (linked == 1 ? "1 social" : fmt::format("{} socials", linked));
            m_summarySubLabel->setString(fmt::format(
                "{} | {} {}",
                netTxt,
                m_profile.subscriberCount,
                tx("seg.", "subs")
            ).c_str());
            m_summarySubLabel->setColor(ui::palette::gold);
        }
        ui::shrinkLabelToFit(m_summarySubLabel, 185.f);
    }

    bool allSelected = linked > 0;
    for (Platform p : kAllPlatforms) {
        auto idx = platformIndex(p);
        if (m_profile.socials[idx].empty()) continue;
        if (!m_draftSubs[idx].live || !m_draftSubs[idx].upload) {
            allSelected = false;
            break;
        }
    }

    updatePillInPlace(
        m_allBtn,
        allSelected ? tx("Ninguno", "None") : tx("Todo", "All"),
        allSelected ? ui::Btn::Gray : ui::Btn::Cyan,
        !m_loading && linked > 0
    );
    updatePillInPlace(
        m_muteBtn,
        m_muted ? tx("Silenciado", "Muted") : tx("Silenciar", "Mute"),
        m_muted ? ui::Btn::Red : ui::Btn::Gray,
        !m_loading && linked > 0
    );
    updatePillInPlace(
        m_saveBtn,
        m_saving ? tx("Guardando", "Saving") : tx("Guardar", "Save"),
        ui::Btn::Green,
        !m_loading && !m_saving && linked > 0
    );

    if (m_footerStatusLabel) {
        int activePlats = 0;
        for (Platform p : kAllPlatforms) {
            auto idx = platformIndex(p);
            if (!m_profile.socials[idx].empty() && m_draftSubs[idx].any()) ++activePlats;
        }
        m_footerStatusLabel->setString(
            m_muted
                ? tx("Alertas silenciadas", "Alerts muted")
                : (isSpanish()
                    ? (activePlats == 1 ? std::string("1 red activa") : fmt::format("{} redes activas", activePlats))
                    : (activePlats == 1 ? std::string("1 active network") : fmt::format("{} active networks", activePlats))).c_str()
        );
        m_footerStatusLabel->setColor(m_muted ? ui::palette::warning : ui::palette::gold);
        ui::shrinkLabelToFit(m_footerStatusLabel, 145.f);
    }
}

void CreatorNotifyPopup::rebuildRows() {
    if (!m_scroll) return;
    auto* content = m_scroll->m_contentLayer;
    content->removeAllChildren();

    std::vector<Platform> linkedPlatforms;
    for (Platform p : kAllPlatforms) {
        if (!m_profile.socials[platformIndex(p)].empty()) {
            linkedPlatforms.push_back(p);
        }
    }

    if (linkedPlatforms.empty()) {
        content->setContentSize({kListW, kListH});
        if (m_scrollbar) m_scrollbar->setVisible(false);
        if (m_emptyLabel && !m_loading) {
            m_emptyLabel->setString(
                !m_error.empty()
                    ? tx("No se pudieron cargar las redes", "Could not load creator socials")
                    : tx("Este creador no tiene redes vinculadas", "This creator has no linked socials yet")
            );
            ui::shrinkLabelToFit(m_emptyLabel, kListW - 24.f);
            m_emptyLabel->setVisible(true);
        }
        m_scroll->moveToTop();
        return;
    }

    if (m_emptyLabel) m_emptyLabel->setVisible(false);
    if (m_scrollbar) m_scrollbar->setVisible(linkedPlatforms.size() > 3);
    float const totalH = std::max(kListH, static_cast<float>(linkedPlatforms.size()) * kRowH);
    content->setContentSize({kListW, totalH});

    WeakRef<CreatorNotifyPopup> self = this;

    for (size_t i = 0; i < linkedPlatforms.size(); ++i) {
        Platform const p = linkedPlatforms[i];
        auto const idx = platformIndex(p);
        std::string const& handle = m_profile.socials[idx];
        auto const& live = m_profile.liveState[idx];
        auto const& upload = m_profile.latestUpload[idx];

        auto* row = makeRowShell(kListW, kRowH, (i % 2) == 0);
        float const y = totalH - (static_cast<float>(i) + 1.f) * kRowH;
        row->setPosition({0.f, y});

        auto* rowMenu = ViewportClippedMenu::create(m_listViewport);
        rowMenu->setPosition({0.f, 0.f});
        rowMenu->setContentSize({kListW, kRowH});
        row->addChild(rowMenu, 5);

        // Platform icon
        CCNode* glyph = createPlatformIconSprite(p, 32.f);
        if (!glyph) {
            auto* tag = CCLabelBMFont::create(platformShortTag(p), "bigFont.fnt");
            tag->setScale(0.44f);
            tag->setColor(platformColor(p));
            glyph = tag;
        }
        glyph->setPosition({22.f, kRowH * 0.5f});
        row->addChild(glyph, 3);

        // Handle & live/upload status
        auto* handleLbl = CCLabelBMFont::create(
            fmt::format("{} - @{}", platformDisplayName(p), handle).c_str(),
            "bigFont.fnt"
        );
        handleLbl->setAnchorPoint({0.f, 0.5f});
        handleLbl->setPosition({44.f, 32.f});
        handleLbl->setScale(0.34f);
        ui::shrinkLabelToFit(handleLbl, 152.f);
        row->addChild(handleLbl, 2);

        std::string subText;
        ccColor3B subColor = ui::palette::muted;
        if (live.isLive) {
            subText = live.viewers > 0
                ? fmt::format("{} - {} viewers", tx("EN VIVO", "LIVE"), live.viewers)
                : std::string(tx("EN VIVO AHORA", "LIVE NOW"));
            subColor = {125, 255, 145};
        } else if (!upload.title.empty()) {
            subText = paimon::text::sanitizeDisplayText(upload.title, 34);
        } else {
            subText = tx("Desconectado", "Offline");
        }
        auto* subLbl = CCLabelBMFont::create(subText.c_str(), "chatFont.fnt");
        subLbl->setAnchorPoint({0.f, 0.5f});
        subLbl->setPosition({44.f, 14.f});
        subLbl->setScale(0.52f);
        subLbl->setColor(subColor);
        ui::shrinkLabelToFit(subLbl, 152.f);
        row->addChild(subLbl, 2);

        // Live checkbox
        float const liveCheckX = 228.f;
        auto* liveLbl = CCLabelBMFont::create(tx("Directo", "Live"), "goldFont.fnt");
        liveLbl->setPosition({liveCheckX, 36.f});
        liveLbl->setScale(0.32f);
        row->addChild(liveLbl, 2);

        auto* liveToggle = ui::makeToggle(
            m_draftSubs[idx].live,
            [self, idx](bool checked) {
                if (auto popup = self.lock()) {
                    popup->m_draftSubs[idx].live = checked;
                    popup->updateSummaryAndQuickButtons();
                }
            },
            0.58f
        );
        liveToggle->setPosition({liveCheckX, 17.f});
        rowMenu->addChild(liveToggle);

        // Upload checkbox
        float const upCheckX = 282.f;
        auto* upLbl = CCLabelBMFont::create(tx("Subida", "Upload"), "goldFont.fnt");
        upLbl->setPosition({upCheckX, 36.f});
        upLbl->setScale(0.32f);
        row->addChild(upLbl, 2);

        auto* upToggle = ui::makeToggle(
            m_draftSubs[idx].upload,
            [self, idx](bool checked) {
                if (auto popup = self.lock()) {
                    popup->m_draftSubs[idx].upload = checked;
                    popup->updateSummaryAndQuickButtons();
                }
            },
            0.58f
        );
        upToggle->setPosition({upCheckX, 17.f});
        rowMenu->addChild(upToggle);

        // Open channel button
        std::string const openUrl = live.isLive && !live.url.empty()
            ? live.url
            : platformProfileUrl(p, handle);
        auto* openBtn = ui::makeButton(
            tx("Ver", "Open"),
            [openUrl]() {
                if (!openUrl.empty()) geode::utils::web::openLinkInBrowser(openUrl);
            },
            ui::Btn::Cyan, 50.f, 0.54f, "goldFont.fnt"
        );
        openBtn->setPosition({kListW - 34.f, kRowH * 0.5f});
        rowMenu->addChild(openBtn);

        content->addChild(row);
    }

    m_scroll->moveToTop();
}

void CreatorNotifyPopup::onToggleAll() {
    int const linked = m_profile.linkedCount();
    if (linked <= 0) return;

    bool allSelected = true;
    for (Platform p : kAllPlatforms) {
        auto idx = platformIndex(p);
        if (m_profile.socials[idx].empty()) continue;
        if (!m_draftSubs[idx].live || !m_draftSubs[idx].upload) {
            allSelected = false;
            break;
        }
    }
    bool const target = !allSelected;
    for (Platform p : kAllPlatforms) {
        auto idx = platformIndex(p);
        if (m_profile.socials[idx].empty()) {
            m_draftSubs[idx] = {};
        } else {
            m_draftSubs[idx].live = target;
            m_draftSubs[idx].upload = target;
        }
    }
    updateSummaryAndQuickButtons();
    WeakRef<CreatorNotifyPopup> self = this;
    Loader::get()->queueInMainThread([self]() {
        if (auto p = self.lock()) p->rebuildRows();
    });
}

void CreatorNotifyPopup::onToggleMute() {
    m_muted = !m_muted;
    updateSummaryAndQuickButtons();
}

void CreatorNotifyPopup::onSave() {
    if (m_saving || m_loading) return;
    m_saving = true;
    updateSummaryAndQuickButtons();

    WeakRef<CreatorNotifyPopup> self = this;
    CreatorAlertService::get().saveSubscription(
        m_creatorAccountID,
        m_creatorName,
        m_muted,
        m_draftSubs,
        [self](bool ok, bool subscribed, int, std::string const& err) {
            auto popup = self.lock();
            if (!popup) return;
            popup->m_saving = false;
            if (!ok) {
                popup->updateSummaryAndQuickButtons();
                PaimonNotify::show(err.c_str(), NotificationIcon::Error);
                return;
            }
            if (subscribed) {
                PaimonNotify::show(
                    tx("Notificaciones guardadas!", "Notifications saved!"),
                    NotificationIcon::Success
                );
            } else {
                PaimonNotify::show(
                    tx("Notificaciones desactivadas", "Notifications turned off"),
                    NotificationIcon::Info
                );
            }
            auto cb = std::move(popup->m_onSaved);
            popup->onClose(nullptr);
            if (cb) cb();
        }
    );
}

} // namespace paimon::creatoralerts
