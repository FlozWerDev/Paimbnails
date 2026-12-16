#include "CreatorSubscriptionsPopup.hpp"
#include "CreatorNotifyPopup.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeText.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../user-status/services/UserStatusService.hpp"
#include "../services/CreatorAlertService.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/ProfilePage.hpp>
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
constexpr float kListH = 141.f;
constexpr float kListY = 41.f;
constexpr float kLeftX = (kPopupW - kListW) * 0.5f; // 38.f
constexpr float kSummaryH = 38.f;
constexpr float kSummaryY = 223.f;
constexpr float kToolbarY = 203.f;
constexpr float kFooterY = 22.f;
constexpr float kRowH = 47.f;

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

void updatePillSkin(CCMenuItemSpriteExtra* item, ui::Btn skin) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    ui::setButtonSkin(item, skin);
    if (auto* spr = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (spr->m_label) {
            float const inner = std::max(8.f, spr->getContentSize().width - 14.f);
            spr->m_label->limitLabelWidth(inner, spr->m_scale, 0.1f);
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

CreatorSubscriptionsPopup* CreatorSubscriptionsPopup::create() {
    auto* ret = new CreatorSubscriptionsPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CreatorSubscriptionsPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    this->setID("creator-subscriptions-popup"_spr);
    paimon::markDynamicPopup(this);
    this->setTitle(tx("Mis Alertas de Creadores", "My Creator Alerts"), "goldFont.fnt", 0.68f, 20.f);
    this->addInfoButton(
        tx("Alertas de Creadores", "Creator Alerts"),
        tx(
            "<cy>Siguiendo:</cy> Gestiona los creadores de los que recibes avisos de <cg>directo</cg> o <cb>subidas</cb>.\n"
            "<cy>Recientes:</cy> Historial de alertas recientes para abrir el stream o video con un clic.",
            "<cy>Following:</cy> Manage creators you receive <cg>live</cg> or <cb>upload</cb> alerts from.\n"
            "<cy>Recent:</cy> Recent alerts history to jump straight to the stream or video."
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
        if (maxD > 1.f) bell->setScale(19.f / maxD);
        bell->setPosition({18.f, kSummaryH * 0.5f});
        summary->addChild(bell);
    }

    auto* heading = CCLabelBMFont::create(tx("Centro de Notificaciones", "Notification Center"), "bigFont.fnt");
    heading->setAnchorPoint({0.f, 0.5f});
    heading->setPosition({36.f, 25.f});
    heading->setScale(0.42f);
    ui::shrinkLabelToFit(heading, 230.f);
    summary->addChild(heading);

    m_summarySubLabel = CCLabelBMFont::create(tx("Cargando...", "Loading..."), "goldFont.fnt");
    m_summarySubLabel->setAnchorPoint({0.f, 0.5f});
    m_summarySubLabel->setPosition({36.f, 11.f});
    m_summarySubLabel->setScale(0.38f);
    ui::shrinkLabelToFit(m_summarySubLabel, 240.f);
    summary->addChild(m_summarySubLabel);

    m_summaryCountLabel = CCLabelBMFont::create("0", "bigFont.fnt");
    m_summaryCountLabel->setAnchorPoint({1.f, 0.5f});
    m_summaryCountLabel->setPosition({kListW - 10.f, kSummaryH * 0.5f});
    m_summaryCountLabel->setScale(0.42f);
    m_summaryCountLabel->setColor(ui::palette::info);
    summary->addChild(m_summaryCountLabel);

    buildToolbar();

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
    m_emptyLabel->setScale(0.36f);
    m_emptyLabel->setVisible(false);
    m_mainLayer->addChild(m_emptyLabel, 8);

    auto* spinner = LoadingSpinner::create(28.f);
    spinner->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
    spinner->setVisible(false);
    m_mainLayer->addChild(spinner, 8);
    m_spinner = spinner;

    // Footer
    m_footerStatusLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_footerStatusLabel->setAnchorPoint({0.f, 0.5f});
    m_footerStatusLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_footerStatusLabel->setScale(0.42f);
    m_mainLayer->addChild(m_footerStatusLabel, 4);

    auto* footerMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(footerMenu, 4);
    WeakRef<CreatorSubscriptionsPopup> self = this;
    auto* closeBtn = ui::makeButton(
        tx("Cerrar", "Close"),
        [self]() {
            if (auto p = self.lock()) p->onClose(nullptr);
        },
        ui::Btn::Green, 86.f, 0.65f, "goldFont.fnt"
    );
    closeBtn->setPosition({kLeftX + kListW - 43.f, kFooterY});
    footerMenu->addChild(closeBtn);

    loadData();
    return true;
}

void CreatorSubscriptionsPopup::buildToolbar() {
    auto* menu = ui::makeZeroMenu();
    m_mainLayer->addChild(menu, 4);
    WeakRef<CreatorSubscriptionsPopup> self = this;

    m_tabFollowingBtn = ui::makeButton(
        tx("Siguiendo", "Following"),
        [self]() {
            if (auto p = self.lock()) p->selectTab(Tab::Following);
        },
        ui::Btn::Cyan, 118.f, 0.66f, "goldFont.fnt"
    );
    m_tabFollowingBtn->setPosition({kLeftX + 59.f, kToolbarY});
    menu->addChild(m_tabFollowingBtn);

    m_tabRecentBtn = ui::makeButton(
        tx("Recientes", "Recent"),
        [self]() {
            if (auto p = self.lock()) p->selectTab(Tab::Recent);
        },
        ui::Btn::Gray, 118.f, 0.66f, "goldFont.fnt"
    );
    m_tabRecentBtn->setPosition({kLeftX + 118.f + 6.f + 59.f, kToolbarY});
    menu->addChild(m_tabRecentBtn);

    auto* refreshBtn = ui::makeButton(
        tx("Actualizar", "Refresh"),
        [self]() {
            if (auto p = self.lock()) p->loadData();
        },
        ui::Btn::Blue, 100.f, 0.66f, "goldFont.fnt"
    );
    refreshBtn->setPosition({kLeftX + kListW - 50.f, kToolbarY});
    menu->addChild(refreshBtn);
}

void CreatorSubscriptionsPopup::selectTab(Tab tab) {
    m_tab = tab;
    updatePillSkin(m_tabFollowingBtn, m_tab == Tab::Following ? ui::Btn::Cyan : ui::Btn::Gray);
    updatePillSkin(m_tabRecentBtn, m_tab == Tab::Recent ? ui::Btn::Cyan : ui::Btn::Gray);
    rebuildList();
}

void CreatorSubscriptionsPopup::setLoading(bool loading) {
    m_loading = loading;
    if (m_spinner) m_spinner->setVisible(loading);
    if (m_emptyLabel && loading) m_emptyLabel->setVisible(false);
}

void CreatorSubscriptionsPopup::loadData() {
    setLoading(true);
    m_error.clear();
    WeakRef<CreatorSubscriptionsPopup> self = this;

    auto& svc = CreatorAlertService::get();
    svc.fetchSubscriptions([self](bool ok, std::vector<SubscriptionItem> items, std::string const& err) {
        auto popup = self.lock();
        if (!popup) return;
        if (ok) {
            popup->m_subs = std::move(items);
        } else {
            popup->m_error = err;
        }
        CreatorAlertService::get().fetchFeed(false, [self](bool feedOk, std::vector<CreatorAlertEvent> alerts, std::vector<CreatorAlertEvent>, std::string const&) {
            auto p = self.lock();
            if (!p) return;
            if (feedOk) {
                p->m_alerts = std::move(alerts);
            }
            p->setLoading(false);
            p->updateStatusLabel();
            p->rebuildList();
        });
    });
}

void CreatorSubscriptionsPopup::updateStatusLabel() {
    int liveCount = 0;
    for (auto const& item : m_subs) {
        if (item.anyLive()) ++liveCount;
    }
    if (m_summarySubLabel) {
        m_summarySubLabel->setString(fmt::format(
            "{} | {}",
            isSpanish() ? fmt::format("{} en vivo", liveCount) : fmt::format("{} live", liveCount),
            isSpanish() ? fmt::format("{} alertas", m_alerts.size()) : fmt::format("{} alerts", m_alerts.size())
        ).c_str());
        ui::shrinkLabelToFit(m_summarySubLabel, 240.f);
    }
    if (m_summaryCountLabel) {
        m_summaryCountLabel->setString(fmt::format("{}", m_subs.size()).c_str());
    }
    if (m_footerStatusLabel) {
        if (!m_error.empty()) {
            m_footerStatusLabel->setString(paimon::text::sanitizeDisplayText(m_error, 42).c_str());
            m_footerStatusLabel->setColor(ui::palette::danger);
        } else if (m_tab == Tab::Following) {
            m_footerStatusLabel->setString(
                isSpanish()
                    ? fmt::format("{} creadores", m_subs.size()).c_str()
                    : fmt::format("{} creators", m_subs.size()).c_str()
            );
            m_footerStatusLabel->setColor(ui::palette::gold);
        } else {
            m_footerStatusLabel->setString(
                isSpanish()
                    ? fmt::format("{} recientes", m_alerts.size()).c_str()
                    : fmt::format("{} recent", m_alerts.size()).c_str()
            );
            m_footerStatusLabel->setColor(ui::palette::gold);
        }
        ui::shrinkLabelToFit(m_footerStatusLabel, 240.f);
    }
}

void CreatorSubscriptionsPopup::rebuildList() {
    if (!m_scroll) return;
    auto* content = m_scroll->m_contentLayer;
    content->removeAllChildren();

    bool const es = isSpanish();
    size_t const count = (m_tab == Tab::Following) ? m_subs.size() : m_alerts.size();
    if (count == 0) {
        content->setContentSize({kListW, kListH});
        if (m_scrollbar) m_scrollbar->setVisible(false);
        if (m_emptyLabel && !m_loading) {
            m_emptyLabel->setString(
                m_tab == Tab::Following
                    ? tx("No sigues a ningun creador aun", "You are not following any creators yet")
                    : tx("No hay alertas recientes", "No recent alerts")
            );
            ui::shrinkLabelToFit(m_emptyLabel, kListW - 24.f);
            m_emptyLabel->setVisible(true);
        }
        m_scroll->moveToTop();
        updateStatusLabel();
        return;
    }

    if (m_emptyLabel) m_emptyLabel->setVisible(false);
    if (m_scrollbar) m_scrollbar->setVisible(count > 3);

    float const totalH = std::max(kListH, static_cast<float>(count) * kRowH);
    content->setContentSize({kListW, totalH});

    WeakRef<CreatorSubscriptionsPopup> self = this;

    for (size_t i = 0; i < count; ++i) {
        auto* row = makeRowShell(kListW, kRowH, (i % 2) == 0);
        float const y = totalH - (static_cast<float>(i) + 1.f) * kRowH;
        row->setPosition({0.f, y});

        auto* rowMenu = ViewportClippedMenu::create(m_listViewport);
        rowMenu->setPosition({0.f, 0.f});
        rowMenu->setContentSize({kListW, kRowH});
        row->addChild(rowMenu, 5);

        if (m_tab == Tab::Following) {
            auto const& item = m_subs[i];
            int const creatorId = item.sub.creatorAccountID;
            std::string const creatorName = item.sub.creatorName;

            auto* nameLbl = CCLabelBMFont::create(
                paimon::text::sanitizeDisplayText(creatorName, 24).c_str(),
                "bigFont.fnt"
            );
            nameLbl->setAnchorPoint({0.f, 0.5f});
            nameLbl->setPosition({10.f, 32.f});
            nameLbl->setScale(0.38f);
            ui::shrinkLabelToFit(nameLbl, 145.f);
            row->addChild(nameLbl, 2);

            if (item.anyLive()) {
                auto* liveLbl = CCLabelBMFont::create(tx("EN VIVO", "LIVE"), "bigFont.fnt");
                liveLbl->setAnchorPoint({0.f, 0.5f});
                liveLbl->setPosition({162.f, 32.f});
                liveLbl->setScale(0.28f);
                liveLbl->setColor({255, 95, 95});
                row->addChild(liveLbl, 2);
            } else if (item.sub.muted) {
                auto* muteLbl = CCLabelBMFont::create(tx("SILENCIADO", "MUTED"), "bigFont.fnt");
                muteLbl->setAnchorPoint({0.f, 0.5f});
                muteLbl->setPosition({162.f, 32.f});
                muteLbl->setScale(0.26f);
                muteLbl->setColor(ui::palette::dim);
                row->addChild(muteLbl, 2);
            }

            std::string tags;
            for (Platform p : kAllPlatforms) {
                auto const& sub = item.sub.platforms[platformIndex(p)];
                if (!sub.any()) continue;
                if (!tags.empty()) tags += " | ";
                tags += platformShortTag(p);
                if (sub.live && sub.upload) tags += "(L+V)";
                else if (sub.live) tags += "(L)";
                else tags += "(V)";
            }
            auto* tagsLbl = CCLabelBMFont::create(tags.c_str(), "goldFont.fnt");
            tagsLbl->setAnchorPoint({0.f, 0.5f});
            tagsLbl->setPosition({10.f, 14.f});
            tagsLbl->setScale(0.34f);
            ui::shrinkLabelToFit(tagsLbl, 210.f);
            row->addChild(tagsLbl, 2);

            auto* cfgBtn = ui::makeButton(
                tx("Config", "Config"),
                [self, creatorId, creatorName]() {
                    if (auto p = self.lock()) {
                        if (auto* np = CreatorNotifyPopup::create(creatorId, creatorName, [self]() {
                                if (auto inner = self.lock()) inner->loadData();
                            })) {
                            np->show();
                        }
                    }
                },
                ui::Btn::Cyan, 58.f, 0.52f, "goldFont.fnt"
            );
            cfgBtn->setPosition({kListW - 116.f, kRowH * 0.5f});
            rowMenu->addChild(cfgBtn);

            auto* profBtn = ui::makeButton(
                tx("Perfil", "Profile"),
                [creatorId]() {
                    if (auto* page = ProfilePage::create(creatorId, false)) {
                        page->show();
                    }
                },
                ui::Btn::Blue, 52.f, 0.52f, "goldFont.fnt"
            );
            profBtn->setPosition({kListW - 58.f, kRowH * 0.5f});
            rowMenu->addChild(profBtn);

            auto* delSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_deleteIcon_001.png");
            if (!delSpr) delSpr = CCSprite::create();
            auto* delBtn = CCMenuItemExt::createSpriteExtra(delSpr, [self, creatorId, creatorName](CCMenuItemSpriteExtra*) {
                std::array<PlatformSub, kPlatformCount> empty{};
                CreatorAlertService::get().saveSubscription(
                    creatorId, creatorName, false, empty,
                    [self](bool ok, bool, int, std::string const& err) {
                        auto popup = self.lock();
                        if (!popup) return;
                        if (!ok) {
                            PaimonNotify::show(err.c_str(), NotificationIcon::Error);
                            return;
                        }
                        Loader::get()->queueInMainThread([self]() {
                            if (auto p = self.lock()) p->loadData();
                        });
                    }
                );
            });
            float const delMax = std::max(delSpr->getContentWidth(), delSpr->getContentHeight());
            float const delScale = delMax > 1.f ? (18.f / delMax) : 0.6f;
            delBtn->setScale(delScale);
            delBtn->m_baseScale = delScale;
            delBtn->setPosition({kListW - 17.f, kRowH * 0.5f});
            rowMenu->addChild(delBtn);
        } else {
            auto const& ev = m_alerts[i];
            auto* tagLbl = CCLabelBMFont::create(
                fmt::format("[{}] {}", platformShortTag(ev.platform), ev.isLive ? "LIVE" : (es ? "NUEVO" : "NEW")).c_str(),
                "bigFont.fnt"
            );
            tagLbl->setAnchorPoint({0.f, 0.5f});
            tagLbl->setPosition({10.f, 33.f});
            tagLbl->setScale(0.30f);
            tagLbl->setColor(platformColor(ev.platform));
            row->addChild(tagLbl, 2);

            auto* whoLbl = CCLabelBMFont::create(
                fmt::format(
                    "{} - {}",
                    paimon::text::sanitizeDisplayText(ev.creatorName, 20),
                    paimon::status::formatRelativeTime(ev.timestamp, es)
                ).c_str(),
                "goldFont.fnt"
            );
            whoLbl->setAnchorPoint({0.f, 0.5f});
            whoLbl->setPosition({86.f, 33.f});
            whoLbl->setScale(0.34f);
            ui::shrinkLabelToFit(whoLbl, kListW - 165.f);
            row->addChild(whoLbl, 2);

            auto* titleLbl = CCLabelBMFont::create(
                paimon::text::sanitizeDisplayText(ev.title, 60).c_str(),
                "chatFont.fnt"
            );
            titleLbl->setAnchorPoint({0.f, 0.5f});
            titleLbl->setPosition({10.f, 14.f});
            titleLbl->setScale(0.56f);
            ui::shrinkLabelToFit(titleLbl, kListW - 88.f);
            row->addChild(titleLbl, 2);

            std::string const openUrl = ev.url;
            auto* openBtn = ui::makeButton(
                tx("Abrir", "Open"),
                [openUrl]() {
                    if (!openUrl.empty()) geode::utils::web::openLinkInBrowser(openUrl);
                },
                ui::Btn::Green, 58.f, 0.55f, "goldFont.fnt"
            );
            openBtn->setPosition({kListW - 36.f, kRowH * 0.5f});
            rowMenu->addChild(openBtn);
        }

        content->addChild(row);
    }

    m_scroll->moveToTop();
    updateStatusLabel();
}

void CreatorSubscriptionsPopup::cleanup() {
    PaimonPopup::cleanup();
}

void CreatorSubscriptionsPopup::onClose(CCObject* sender) {
    PaimonPopup::onClose(sender);
}

} // namespace paimon::creatoralerts
