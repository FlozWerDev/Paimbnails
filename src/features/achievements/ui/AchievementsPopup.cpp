#include "AchievementsPopup.hpp"
#include "AchievementArtwork.hpp"

#include "../services/AchievementCrypto.hpp"
#include "../services/AchievementService.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/binding/ProfilePage.hpp>
#include <Geode/ui/ListView.hpp>
#include <Geode/utils/web.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <ctime>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::achievements {

namespace {

namespace ui = paimon::ui;

constexpr float kPopupW = 460.f;
constexpr float kPopupH = 300.f;
constexpr float kListW = 384.f;
constexpr float kListH = 141.f;
constexpr float kListY = 41.f;
constexpr float kLeftX = (kPopupW - kListW) * 0.5f;
constexpr float kSummaryH = 38.f;
constexpr float kSummaryY = 223.f;
constexpr float kToolbarY = 203.f;
constexpr float kFooterY = 22.f;
constexpr float kRowH = 54.f;
constexpr float kToolbarBtnScale = 0.70f;

constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor4B kRowDark{161, 88, 44, 255};
constexpr ccColor4B kRowLight{194, 114, 62, 255};
constexpr ccColor4B kRowLine{0, 0, 0, 55};
constexpr ccColor3B kCPColor{95, 230, 255};
constexpr ccColor3B kGoldColor{255, 215, 95};
constexpr ccColor3B kZeroColor{255, 230, 200};

bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

char const* tx(char const* es, char const* en) {
    return isSpanish() ? es : en;
}

class ViewportClippedMenu : public CCMenu {
public:
    static ViewportClippedMenu* create(CCNode* viewport) {
        auto* ret = new ViewportClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewport;
            ret->setPosition({0.f, 0.f});
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (!touch) return false;
        if (auto vp = m_viewport.lock()) {
            for (CCNode* node = vp.data(); node != nullptr; node = node->getParent()) {
                if (!node->isVisible()) return false;
            }
            auto const pt = touch->getLocation();
            auto const sz = vp->getContentSize();
            auto const bl = vp->convertToWorldSpace({0.f, 0.f});
            auto const tr = vp->convertToWorldSpace({sz.width, sz.height});
            float const minX = std::min(bl.x, tr.x);
            float const maxX = std::max(bl.x, tr.x);
            float const minY = std::min(bl.y, tr.y);
            float const maxY = std::max(bl.y, tr.y);
            if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
                return false;
            }
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    WeakRef<CCNode> m_viewport;
};

void updateButtonInPlace(CCMenuItemSpriteExtra* item, char const* text, ui::Btn skin) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    if (auto* btn = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (text) btn->setString(text);
        ui::setButtonSkin(item, skin);
        if (btn->m_label) {
            float const inner = std::max(8.f, btn->getContentSize().width - 14.f);
            btn->m_label->limitLabelWidth(inner, btn->m_scale, 0.1f);
        }
        item->updateSprite();
        item->setScale(baseScale);
        item->m_baseScale = baseScale;
    }
}

void setNativeButtonEnabled(CCMenuItemSpriteExtra* item, bool enabled, ui::Btn skin) {
    if (!item) return;
    item->setEnabled(enabled);
    updateButtonInPlace(item, nullptr, enabled ? skin : ui::Btn::Gray);
    if (auto* sprite = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (sprite->m_label) {
            sprite->m_label->setColor(enabled ? ccColor3B{255, 255, 255} : ui::palette::dim);
        }
    }
}

std::string formatUtcDate(int64_t ms) {
    if (ms <= 0) return "";
    std::time_t const sec = static_cast<std::time_t>(ms / 1000);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &sec);
#else
    gmtime_r(&sec, &utc);
#endif
    return fmt::format("{:02d}/{:02d}/{:04d}", utc.tm_mday, utc.tm_mon + 1, utc.tm_year + 1900);
}

std::string formatWindowTag(AchievementWindowInfo const& w) {
    if (w.kind == "annual_utc") {
        if (w.startMonth == 12 && w.startDay == 10 && w.endMonth == 12 && w.endDay == 25) {
            return isSpanish() ? "10-25 DIC" : "DEC 10-25";
        }
        if (w.startMonth == 10 && w.startDay == 25 && w.endMonth == 11 && w.endDay == 2) {
            return "HALLOWEEN";
        }
        if (w.startMonth == 12 && w.startDay == 31 && w.endMonth == 1 && w.endDay == 2) {
            return isSpanish() ? "ANO NUEVO" : "NEW YEAR";
        }
        if (w.startMonth == 10 && w.startDay == 12 && w.endMonth == 10 && w.endDay == 18) {
            return isSpanish() ? "ANIVERSARIO" : "ANNIVERSARY";
        }
        if (w.startMonth == 4 && w.startDay == 1 && w.endMonth == 4 && w.endDay == 1) {
            return isSpanish() ? "1 ABR" : "APR 1";
        }
        return fmt::format("{:02d}/{:02d}-{:02d}/{:02d}", w.startDay, w.startMonth, w.endDay, w.endMonth);
    }
    if (w.kind == "fixed_utc") {
        return isSpanish() ? "EVENTO" : "LIMITED";
    }
    return isSpanish() ? "SIEMPRE" : "ANYTIME";
}

} // namespace

AchievementsPopup* AchievementsPopup::create(int accountID, std::string const& username, bool isOwnProfile) {
    auto* ret = new AchievementsPopup();
    if (ret && ret->init(accountID, username, isOwnProfile)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void AchievementsPopup::openOwn() {
    if (auto id = paimon::community::currentIdentity()) {
        if (auto* popup = create(id->accountID, id->username, true)) {
            paimon::community::showOnTop(popup);
        }
        return;
    }
    if (auto* popup = create(0, "", true)) {
        paimon::community::showOnTop(popup);
    }
}

bool AchievementsPopup::init(int accountID, std::string const& username, bool isOwnProfile) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    m_accountID = accountID;
    m_username = username;
    m_isOwnProfile = isOwnProfile;
    m_catalogOnlyMode = (accountID <= 0);

    bool const es = isSpanish();
    this->setID("paimon-achievements-popup"_spr);
    paimon::markDynamicPopup(this);
    this->setTitle(es ? "Paimbnails Logros" : "Paimbnails Achievements", "goldFont.fnt", 0.7f, 20.f);
    this->addInfoButton(
        es ? "Paimbnails Logros" : "Paimbnails Achievements",
        es
            ? "<cy>Logros oficiales</c> de Paimbnails sincronizados con el servidor.\n\n"
              "Cada logro se valida en el servidor con <cg>cuenta verificada</c>, "
              "ventanas de fecha en <cb>hora UTC</c> y pruebas criptograficas anti-inyeccion.\n\n"
              "Cualquier jugador puede ver tus logros desde tu perfil."
            : "<cy>Official Paimbnails Achievements</c> synced to the server.\n\n"
              "Every achievement is verified server-side with <cg>verified accounts</c>, "
              "<cb>UTC date windows</c>, and anti-injection cryptographic proofs.\n\n"
              "Anyone can inspect your achievements from your profile."
    );

    // Zone 1: Top Summary Inset (384 x 38 at {38, 223})
    m_summary = CCNode::create();
    m_summary->setAnchorPoint({0.f, 0.f});
    m_summary->setContentSize({kListW, kSummaryH});
    m_summary->setPosition({kLeftX, kSummaryY});
    m_summary->addChild(ui::makeInset({kListW, kSummaryH}, 80), -1);
    m_mainLayer->addChild(m_summary, 2);

    if (CCSprite* trophyIcon = createAchievementTrophySprite()) {
        trophyIcon->setScale(22.f / std::max(1.f, trophyIcon->getContentHeight()));
        trophyIcon->setPosition({19.f, kSummaryH * 0.5f});
        m_summary->addChild(trophyIcon, 2);
    }

    std::string const titleText = m_catalogOnlyMode
        ? std::string(tx("Catalogo Global", "Global Catalog"))
        : (m_username.empty() ? std::string(tx("Jugador", "Player")) : m_username);
    m_summaryTitle = CCLabelBMFont::create(titleText.c_str(), "bigFont.fnt");
    m_summaryTitle->setScale(0.46f);
    m_summaryTitle->setColor(kGoldColor);
    m_summaryTitle->setAnchorPoint({0.f, 0.5f});
    m_summaryTitle->setPosition({35.f, 25.f});
    m_summary->addChild(m_summaryTitle, 2);

    m_summarySub = CCLabelBMFont::create(tx("Cargando...", "Loading..."), "goldFont.fnt");
    m_summarySub->setScale(0.38f);
    m_summarySub->setAnchorPoint({0.f, 0.5f});
    m_summarySub->setPosition({35.f, 11.f});
    m_summary->addChild(m_summarySub, 2);

    m_pointsLabel = CCLabelBMFont::create("0 pts", "bigFont.fnt");
    m_pointsLabel->setScale(0.42f);
    m_pointsLabel->setColor(kCPColor);
    m_pointsLabel->setAnchorPoint({1.f, 0.5f});
    m_pointsLabel->setPosition({kListW - 10.f, 25.f});
    m_summary->addChild(m_pointsLabel, 2);

    m_percentLabel = CCLabelBMFont::create("0%", "bigFont.fnt");
    m_percentLabel->setScale(0.34f);
    m_percentLabel->setColor(kZeroColor);
    m_percentLabel->setOpacity(155);
    m_percentLabel->setAnchorPoint({1.f, 0.5f});
    m_percentLabel->setPosition({kListW - 10.f, 11.f});
    m_summary->addChild(m_percentLabel, 2);

    // Zone 2: Flush Toolbar (y = 203, spanning 384pt)
    auto* toolbarMenu = ui::makeZeroMenu("achievements-toolbar-menu"_spr);
    m_mainLayer->addChild(toolbarMenu, 6);

    struct FilterSpec {
        Filter filter;
        char const* es;
        char const* en;
        float width;
    };
    constexpr FilterSpec kFilterSpecs[] = {
        {Filter::All,      "Todos",         "All",      72.f},
        {Filter::Unlocked, "Desbloqueados", "Unlocked", 108.f},
        {Filter::Locked,   "Bloqueados",    "Locked",   96.f},
    };
    float cursorX = kLeftX;
    for (size_t i = 0; i < 3; ++i) {
        auto const& spec = kFilterSpecs[i];
        WeakRef<AchievementsPopup> selfRef = this;
        auto* btn = ui::makeButton(
            es ? spec.es : spec.en,
            [selfRef, f = spec.filter]() {
                if (auto self = selfRef.lock()) self->onSelectFilter(f);
            },
            i == 0 ? ui::Btn::Cyan : ui::Btn::Gray,
            spec.width,
            kToolbarBtnScale,
            "goldFont.fnt"
        );
        if (btn) {
            btn->setPosition({cursorX + spec.width * 0.5f, kToolbarY});
            toolbarMenu->addChild(btn);
            m_filterBtns[i] = btn;
        }
        cursorX += spec.width + 6.f;
    }

    constexpr float kRefreshW = 90.f;
    WeakRef<AchievementsPopup> selfRef = this;
    m_refreshBtn = ui::makeButton(
        tx("Actualizar", "Refresh"),
        [selfRef]() {
            if (auto self = selfRef.lock()) self->onRefresh();
        },
        ui::Btn::Gray,
        kRefreshW,
        kToolbarBtnScale,
        "goldFont.fnt"
    );
    if (m_refreshBtn) {
        m_refreshBtn->setPosition({kLeftX + kListW - kRefreshW * 0.5f, kToolbarY});
        toolbarMenu->addChild(m_refreshBtn);
    }

    // Zone 3: Main Content Well ({38, 41}, 384 x 141)
    auto* wellBg = CCLayerColor::create(kListColor, kListW, kListH);
    wellBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(wellBg, 2);

    m_scroll = ScrollLayer::create({kListW, kListH});
    if (m_scroll) {
        m_scroll->setAnchorPoint({0.f, 0.f});
        m_scroll->setPosition({kLeftX, kListY});
        m_scroll->setStealingTouches(true);
        m_mainLayer->addChild(m_scroll, 3);
    }

    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
        m_mainLayer->addChild(borders, 5);
    }

    m_scrollbar = Scrollbar::create(m_scroll);
    if (m_scrollbar) {
        m_scrollbar->setPosition({kLeftX + kListW + 12.f, kListY + kListH * 0.5f});
        m_mainLayer->addChild(m_scrollbar, 6);
    }

    m_emptyLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_emptyLabel->setScale(0.38f);
    m_emptyLabel->setColor(kZeroColor);
    m_emptyLabel->setPosition({kPopupW * 0.5f, kListY + kListH * 0.5f});
    m_emptyLabel->setVisible(false);
    m_mainLayer->addChild(m_emptyLabel, 8);

    m_spinner = LoadingSpinner::create(30.f);
    if (m_spinner) {
        m_spinner->setPosition({kPopupW * 0.5f, kListY + kListH * 0.5f});
        m_spinner->setVisible(false);
        m_mainLayer->addChild(m_spinner, 8);
    }

    // Zone 4: Footer (y = 22)
    m_statusLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_statusLabel->setScale(0.42f);
    m_statusLabel->setAnchorPoint({0.f, 0.5f});
    m_statusLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_statusLabel, 6);

    auto* footerMenu = ui::makeZeroMenu("achievements-footer-menu"_spr);
    m_mainLayer->addChild(footerMenu, 6);

    constexpr float kFooterBtnScale = 0.65f;
    float rightCursor = kLeftX + kListW;
    auto* closeBtn = ui::makeButton(
        tx("Cerrar", "Close"),
        [selfRef]() {
            if (auto self = selfRef.lock()) self->onClose(nullptr);
        },
        ui::Btn::Cyan,
        0.f,
        kFooterBtnScale,
        "goldFont.fnt"
    );
    if (closeBtn) {
        float const w = closeBtn->getScaledContentSize().width;
        closeBtn->setPosition({rightCursor - w * 0.5f, kFooterY});
        footerMenu->addChild(closeBtn);
        rightCursor -= w + 6.f;
    }

    if (m_isOwnProfile && !paimon::community::hasAccountProof()) {
        m_verifyBtn = ui::makeButton(
            tx("Verificar", "Verify"),
            [selfRef]() {
                if (auto self = selfRef.lock()) self->onVerifyAccount();
            },
            ui::Btn::Green,
            0.f,
            kFooterBtnScale,
            "goldFont.fnt"
        );
        if (m_verifyBtn) {
            float const w = m_verifyBtn->getScaledContentSize().width;
            m_verifyBtn->setPosition({rightCursor - w * 0.5f, kFooterY});
            footerMenu->addChild(m_verifyBtn);
            rightCursor -= w + 6.f;
        }
    }

    updateFilterButtons();
    renderSummary();
    load(false);
    return true;
}

void AchievementsPopup::onClose(CCObject* sender) {
    PaimonPopup::onClose(sender);
}

void AchievementsPopup::setStatus(char const* text, bool loading, ccColor3B color) {
    m_loading = loading;
    if (m_spinner) m_spinner->setVisible(loading);
    if (m_refreshBtn) setNativeButtonEnabled(m_refreshBtn, !loading, ui::Btn::Gray);
    if (m_statusLabel) {
        m_statusLabel->setString(text ? text : "");
        m_statusLabel->setColor(color);
        ui::shrinkLabelToFit(m_statusLabel, 210.f);
    }
}

void AchievementsPopup::updateFilterButtons() {
    for (size_t i = 0; i < m_filterBtns.size(); ++i) {
        if (!m_filterBtns[i]) continue;
        bool const active = static_cast<int>(m_filter) == static_cast<int>(i);
        updateButtonInPlace(m_filterBtns[i], nullptr, active ? ui::Btn::Cyan : ui::Btn::Gray);
    }
}

void AchievementsPopup::load(bool forceRefresh) {
    setStatus(tx("Sincronizando con servidor...", "Syncing with server..."), true);
    m_errorText.clear();
    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    WeakRef<AchievementsPopup> selfRef = this;
    if (m_catalogOnlyMode) {
        AchievementService::get().fetchCatalog(
            [selfRef](bool ok, std::vector<AchievementEntry> const& items, int64_t serverTimeMs, std::string const& error) {
                if (paimon::isRuntimeShuttingDown()) return;
                auto self = selfRef.lock();
                if (!self) return;
                if (!ok) {
                    self->m_errorText = error;
                    self->setStatus(tx("Error de conexion", "Connection error"), false, {255, 130, 130});
                    self->renderList();
                    return;
                }
                self->m_data = UserAchievementsData{};
                self->m_data.serverTimeMs = serverTimeMs;
                self->m_data.totalCount = static_cast<int>(items.size());
                for (auto const& it : items) self->m_data.totalPoints += it.points;
                self->m_data.achievements = items;
                self->setStatus(
                    paimon::community::currentIdentity()
                        ? tx("Catalogo actualizado", "Catalog updated")
                        : tx("Inicia sesion en Mi Cuenta para guardar logros", "Sign in via My Account to save achievements"),
                    false,
                    {210, 235, 255}
                );
                self->renderSummary();
                self->renderList();
            },
            forceRefresh
        );
        return;
    }

    AchievementService::get().fetchUserAchievements(
        m_accountID,
        [selfRef, forceRefresh](bool ok, UserAchievementsData const& data, std::string const& error) {
            if (paimon::isRuntimeShuttingDown()) return;
            auto self = selfRef.lock();
            if (!self) return;
            if (!ok) {
                self->m_errorText = error;
                self->setStatus(tx("Error al sincronizar", "Sync failed"), false, {255, 130, 130});
                self->renderList();
                return;
            }
            self->m_data = data;
            if (self->m_username.empty() && !data.username.empty()) {
                self->m_username = data.username;
            }
            self->setStatus(tx("Sincronizado con el servidor", "Synced with server"), false, {140, 245, 160});
            self->renderSummary();
            self->renderList();

            if (self->m_isOwnProfile && !self->m_catalogOnlyMode) {
                AchievementService::get().checkSeasonalVisits();
                AchievementService::get().syncServerAchievements(
                    forceRefresh,
                    [selfRef](bool ok, int newlyUnlockedCount, std::string const&) {
                        if (!ok || newlyUnlockedCount <= 0 || paimon::isRuntimeShuttingDown()) return;
                        Loader::get()->queueInMainThread([selfRef]() {
                            if (auto s = selfRef.lock()) s->load(true);
                        });
                    }
                );
                if (AchievementService::get().isFollowingCreatorLocally()) {
                    for (auto const& item : data.achievements) {
                        if (item.id == "follow_flozwer" && !item.unlocked) {
                            AchievementService::get().checkExistingCreatorFollow(
                                [selfRef](bool unlocked, bool, std::string const&) {
                                    if (!unlocked || paimon::isRuntimeShuttingDown()) return;
                                    Loader::get()->queueInMainThread([selfRef]() {
                                        if (auto s = selfRef.lock()) s->load(true);
                                    });
                                }
                            );
                            break;
                        }
                    }
                }
            }
        },
        forceRefresh
    );
}

void AchievementsPopup::renderSummary() {
    if (!m_summary) return;
    bool const hasPoints = m_data.points > 0;
    std::string const ptsStr = fmt::format("{} pts", m_data.points);
    if (m_pointsLabel) {
        m_pointsLabel->setString(ptsStr.c_str());
        m_pointsLabel->setColor(hasPoints ? kCPColor : kZeroColor);
        m_pointsLabel->setOpacity(hasPoints ? 255 : 155);
    }

    int const pct = m_data.totalCount > 0
        ? (m_data.unlockedCount * 100) / m_data.totalCount
        : 0;
    std::string const pctStr = fmt::format("{}%", pct);
    if (m_percentLabel) {
        m_percentLabel->setString(pctStr.c_str());
        m_percentLabel->setColor(hasPoints ? kGoldColor : kZeroColor);
        m_percentLabel->setOpacity(hasPoints ? 255 : 155);
    }

    float rightEdge = kListW - 10.f;
    if (m_pointsLabel) rightEdge = std::min(rightEdge, kListW - 10.f - m_pointsLabel->getScaledContentSize().width);
    if (m_percentLabel) rightEdge = std::min(rightEdge, kListW - 10.f - m_percentLabel->getScaledContentSize().width);
    float const leftMaxW = std::max(40.f, rightEdge - 35.f - 10.f);

    if (m_summaryTitle) {
        std::string const titleStr = m_catalogOnlyMode
            ? std::string(tx("Catalogo Global", "Global Catalog"))
            : (m_username.empty() ? std::string(tx("Jugador", "Player")) : m_username);
        m_summaryTitle->setString(titleStr.c_str());
        m_summaryTitle->setScale(0.46f);
        ui::shrinkLabelToFit(m_summaryTitle, leftMaxW);
    }
    if (m_summarySub) {
        std::string const subStr = m_catalogOnlyMode
            ? fmt::format("{} {}", m_data.totalCount, tx("logros disponibles", "achievements available"))
            : fmt::format("{} / {} {}", m_data.unlockedCount, m_data.totalCount, tx("desbloqueados", "unlocked"));
        m_summarySub->setString(subStr.c_str());
        m_summarySub->setScale(0.38f);
        ui::shrinkLabelToFit(m_summarySub, leftMaxW);
    }
}

void AchievementsPopup::renderList() {
    if (!m_scroll) return;
    auto* content = m_scroll->m_contentLayer;
    if (!content) return;
    content->removeAllChildrenWithCleanup(true);

    if (!m_errorText.empty()) {
        if (m_emptyLabel) {
            m_emptyLabel->setString(m_errorText.c_str());
            ui::shrinkLabelToFit(m_emptyLabel, kListW - 30.f);
            m_emptyLabel->setVisible(true);
        }
        content->setContentSize({kListW, kListH});
        m_scroll->moveToTop();
        return;
    }

    std::vector<AchievementEntry> visible;
    for (auto const& item : m_data.achievements) {
        if (m_filter == Filter::Unlocked && !item.unlocked) continue;
        if (m_filter == Filter::Locked && item.unlocked) continue;
        visible.push_back(item);
    }

    if (visible.empty()) {
        if (m_emptyLabel) {
            char const* msg = (m_filter == Filter::Unlocked)
                ? tx("Aun no hay logros desbloqueados.", "No unlocked achievements yet.")
                : tx("No hay logros en esta vista.", "No achievements in this view.");
            m_emptyLabel->setString(msg);
            ui::shrinkLabelToFit(m_emptyLabel, kListW - 30.f);
            m_emptyLabel->setVisible(true);
        }
        content->setContentSize({kListW, kListH});
        m_scroll->moveToTop();
        return;
    }

    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    float const totalH = std::max(kListH, static_cast<float>(visible.size()) * kRowH);
    content->setContentSize({kListW, totalH});

    bool const es = isSpanish();
    WeakRef<AchievementsPopup> selfRef = this;

    for (size_t i = 0; i < visible.size(); ++i) {
        auto const& entry = visible[i];
        float const rowBottom = totalH - static_cast<float>(i + 1) * kRowH;

        auto* row = CCNode::create();
        row->setContentSize({kListW, kRowH});
        row->setPosition({0.f, rowBottom});
        content->addChild(row);

        auto* stripe = CCLayerColor::create((i % 2 == 0) ? kRowDark : kRowLight, kListW, kRowH);
        row->addChild(stripe, 0);

        auto* div = CCLayerColor::create(kRowLine, kListW, 1.f);
        row->addChild(div, 1);

        if (auto* badge = makeAchievementBadgeNode(
                entry.icon.empty() ? entry.id : entry.icon,
                entry.rarity,
                entry.category,
                entry.unlocked,
                entry.secret && !entry.unlocked,
                36.f,
                true)) {
            badge->setPosition({26.f, kRowH * 0.5f});
            row->addChild(badge, 2);
        }

        // Right status column or direct action button
        bool const showRowAction = m_isOwnProfile && !entry.unlocked &&
            (entry.id == "join_discord" || entry.id == "follow_flozwer" ||
             entry.id == "visit_github" || entry.id == "visit_website");
        float rightTextLeftX = kListW - 12.f;
        if (showRowAction) {
            constexpr float kActionBtnW = 68.f;
            rightTextLeftX = kListW - 12.f - kActionBtnW;
        } else {
            std::string const rightTop = entry.unlocked
                ? fmt::format("+{} pts", entry.points)
                : formatWindowTag(entry.window);
            ccColor3B const rightTopCol = entry.unlocked
                ? kGoldColor
                : (entry.window.isOpen ? ccColor3B{130, 255, 145} : ccColor3B{255, 185, 95});
            auto* rightTopLbl = CCLabelBMFont::create(rightTop.c_str(), "bigFont.fnt");
            if (rightTopLbl) {
                rightTopLbl->setColor(rightTopCol);
                rightTopLbl->setScale(0.32f);
                rightTopLbl->setAnchorPoint({1.f, 0.5f});
                rightTopLbl->setPosition({kListW - 12.f, kRowH - 16.f});
                row->addChild(rightTopLbl, 2);
                rightTextLeftX = std::min(rightTextLeftX, kListW - 12.f - rightTopLbl->getScaledContentSize().width);
            }

            std::string const rightSub = entry.unlocked
                ? (entry.unlockedAt > 0 ? formatUtcDate(entry.unlockedAt) : tx("Desbloqueado", "Unlocked"))
                : (entry.window.isOpen ? tx("Activo ahora", "Active now") : tx("Fuera de fecha", "Closed"));
            auto* rightSubLbl = CCLabelBMFont::create(rightSub.c_str(), "bigFont.fnt");
            if (rightSubLbl) {
                rightSubLbl->setColor(entry.unlocked ? kCPColor : ccColor3B{225, 225, 235});
                rightSubLbl->setScale(0.24f);
                rightSubLbl->setAnchorPoint({1.f, 0.5f});
                rightSubLbl->setPosition({kListW - 12.f, 15.f});
                row->addChild(rightSubLbl, 2);
                rightTextLeftX = std::min(rightTextLeftX, kListW - 12.f - rightSubLbl->getScaledContentSize().width);
            }
        }

        float const centerX = 52.f;
        float const centerMaxW = std::max(80.f, rightTextLeftX - centerX - 10.f);
        bool const maskedSecret = entry.secret && !entry.unlocked;

        std::string const title = maskedSecret ? std::string("???") : (es ? entry.titleEs : entry.titleEn);
        auto* titleLbl = CCLabelBMFont::create(title.c_str(), "bigFont.fnt");
        if (titleLbl) {
            titleLbl->setColor(entry.unlocked ? ccColor3B{255, 255, 255} : ccColor3B{235, 235, 240});
            titleLbl->setAnchorPoint({0.f, 0.5f});
            titleLbl->limitLabelWidth(centerMaxW, 0.38f, 0.16f);
            titleLbl->setPosition({centerX, kRowH - 15.f});
            row->addChild(titleLbl, 2);
        }

        std::string const desc = maskedSecret
            ? std::string(tx("Logro secreto. Explora Paimbnails para descubrirlo.", "Secret achievement. Explore Paimbnails to discover it."))
            : (es ? entry.descEs : entry.descEn);
        auto* descLbl = CCLabelBMFont::create(desc.c_str(), "chatFont.fnt");
        if (descLbl) {
            descLbl->setColor({235, 235, 240});
            descLbl->setAnchorPoint({0.f, 0.5f});
            descLbl->limitLabelWidth(centerMaxW, 0.54f, 0.28f);
            descLbl->setPosition({centerX, 24.f});
            row->addChild(descLbl, 2);
        }

        std::string const globalText = fmt::format(
            "{}: {}  |  {} {}",
            tx("Jugadores", "Players"),
            entry.globalUnlockCount,
            entry.points,
            "pts"
        );
        auto* metaLbl = CCLabelBMFont::create(globalText.c_str(), "bigFont.fnt");
        if (metaLbl) {
            metaLbl->setColor(kCPColor);
            metaLbl->setAnchorPoint({0.f, 0.5f});
            metaLbl->limitLabelWidth(centerMaxW, 0.22f, 0.13f);
            metaLbl->setPosition({centerX, 11.f});
            row->addChild(metaLbl, 2);
        }

        if (auto* menu = ViewportClippedMenu::create(m_scroll)) {
            float const inspectW = showRowAction ? std::max(80.f, rightTextLeftX - 6.f) : kListW;
            auto* hitNode = CCNode::create();
            hitNode->setContentSize({inspectW, kRowH});
            auto* item = CCMenuItemExt::createSpriteExtra(hitNode, [selfRef, entry](CCMenuItemSpriteExtra*) {
                if (auto self = selfRef.lock()) self->onInspectAchievement(entry);
            });
            if (item) {
                item->m_scaleMultiplier = 1.0f;
                item->setPosition({inspectW * 0.5f, kRowH * 0.5f});
                menu->addChild(item);
            }
            if (showRowAction) {
                constexpr float kActionBtnW = 68.f;
                char const* btnText = tx("Abrir", "Open");
                ui::Btn btnSkin = ui::Btn::Cyan;
                if (entry.id == "join_discord") {
                    btnText = tx("Unirse", "Join");
                    btnSkin = ui::Btn::Cyan;
                } else if (entry.id == "follow_flozwer") {
                    btnText = tx("Seguir", "Follow");
                    btnSkin = ui::Btn::Green;
                } else if (entry.id == "visit_github") {
                    btnText = "GitHub";
                    btnSkin = ui::Btn::Cyan;
                } else if (entry.id == "visit_website") {
                    btnText = "Web";
                    btnSkin = ui::Btn::Cyan;
                }
                std::string const achId = entry.id;
                auto* actionBtn = ui::makeButton(
                    btnText,
                    [selfRef, achId]() {
                        auto self = selfRef.lock();
                        if (!self) return;
                        if (achId == "join_discord") {
                            self->onActionJoinDiscord();
                        } else if (achId == "follow_flozwer") {
                            self->onActionFollowCreator();
                        } else if (achId == "visit_github") {
                            self->onActionVisitUrl("visit_github", std::string(kGithubRepoUrl));
                        } else if (achId == "visit_website") {
                            self->onActionVisitUrl("visit_website", std::string(kWebsiteUrl));
                        }
                    },
                    btnSkin,
                    kActionBtnW,
                    0.56f,
                    "goldFont.fnt"
                );
                if (actionBtn) {
                    actionBtn->setPosition({kListW - 12.f - kActionBtnW * 0.5f, kRowH * 0.5f});
                    menu->addChild(actionBtn);
                }
            }
            row->addChild(menu, 4);
        }
    }

    m_scroll->moveToTop();
}

void AchievementsPopup::onSelectFilter(Filter filter) {
    if (m_filter == filter) return;
    m_filter = filter;
    updateFilterButtons();
    renderList();
}

void AchievementsPopup::onRefresh() {
    if (m_loading) return;
    load(true);
}

void AchievementsPopup::onVerifyAccount() {
    paimon::modauth::showPanel();
}

void AchievementsPopup::onActionJoinDiscord() {
    geode::utils::web::openLinkInBrowser(std::string(kDiscordInviteUrl));
    WeakRef<AchievementsPopup> selfRef = this;
    AchievementService::get().claimJoinDiscord(
        "achievements_popup",
        [selfRef](bool unlocked, bool, std::string const& error) {
            if (paimon::isRuntimeShuttingDown()) return;
            Loader::get()->queueInMainThread([selfRef, unlocked, error]() {
                auto self = selfRef.lock();
                if (!self || !self->getParent()) return;
                if (unlocked) {
                    self->load(true);
                } else if (!error.empty()) {
                    self->setStatus(error.c_str(), false, {255, 195, 120});
                }
            });
        }
    );
}

void AchievementsPopup::onActionFollowCreator() {
    if (AchievementService::get().isFollowingCreatorLocally()) {
        WeakRef<AchievementsPopup> selfRef = this;
        AchievementService::get().onCreatorFollowed(
            "existing_follow",
            kCreatorUserID,
            [selfRef](bool unlocked, bool, std::string const& error) {
                if (paimon::isRuntimeShuttingDown()) return;
                Loader::get()->queueInMainThread([selfRef, unlocked, error]() {
                    auto self = selfRef.lock();
                    if (!self || !self->getParent()) return;
                    if (unlocked) {
                        self->load(true);
                    } else if (!error.empty()) {
                        self->setStatus(error.c_str(), false, {255, 195, 120});
                    }
                });
            }
        );
        return;
    }
    if (auto* profile = ProfilePage::create(kCreatorAccountID, false)) {
        profile->show();
    }
}

void AchievementsPopup::onActionVisitUrl(std::string const& achievementId, std::string const& url) {
    geode::utils::web::openLinkInBrowser(url);
    WeakRef<AchievementsPopup> selfRef = this;
    AchievementService::get().claimEventAchievement(
        achievementId,
        "open_url",
        url,
        true,
        [selfRef](bool unlocked, bool, std::string const& error) {
            if (paimon::isRuntimeShuttingDown()) return;
            Loader::get()->queueInMainThread([selfRef, unlocked, error]() {
                auto self = selfRef.lock();
                if (!self || !self->getParent()) return;
                if (unlocked) {
                    self->load(true);
                } else if (!error.empty()) {
                    self->setStatus(error.c_str(), false, {255, 195, 120});
                }
            });
        }
    );
}

void AchievementsPopup::onActionSyncServer() {
    setStatus(tx("Comprobando logros...", "Checking achievements..."), true);
    WeakRef<AchievementsPopup> selfRef = this;
    AchievementService::get().syncServerAchievements(
        true,
        [selfRef](bool ok, int newlyUnlockedCount, std::string const& error) {
            if (paimon::isRuntimeShuttingDown()) return;
            Loader::get()->queueInMainThread([selfRef, ok, newlyUnlockedCount, error]() {
                auto self = selfRef.lock();
                if (!self || !self->getParent()) return;
                if (!ok) {
                    self->setStatus(
                        error.empty() ? tx("Error al comprobar", "Check failed") : error.c_str(),
                        false,
                        {255, 130, 130}
                    );
                    return;
                }
                if (newlyUnlockedCount > 0) {
                    self->load(true);
                } else {
                    self->setStatus(tx("Sin nuevos logros de servidor", "No new server achievements yet"), false, {210, 235, 255});
                }
            });
        }
    );
}

void AchievementsPopup::onInspectAchievement(AchievementEntry const& entry) {
    bool const es = isSpanish();
    bool const maskedSecret = entry.secret && !entry.unlocked;
    std::string const title = maskedSecret ? std::string("???") : (es ? entry.titleEs : entry.titleEn);
    std::string const desc = maskedSecret
        ? std::string(tx("Logro secreto. Explora Paimbnails para descubrirlo.", "Secret achievement. Explore Paimbnails to discover it."))
        : (es ? entry.descEs : entry.descEn);
    std::string const hint = maskedSecret
        ? std::string(tx("Pista oculta.", "Hidden hint."))
        : (es ? entry.hintEs : entry.hintEn);

    std::string statusLine;
    if (entry.unlocked) {
        statusLine = fmt::format(
            "<cg>{}</c> ({} UTC)",
            es ? "Desbloqueado y verificado" : "Unlocked & verified",
            entry.unlockedAt > 0 ? formatUtcDate(entry.unlockedAt) : std::to_string(entry.earnedYear)
        );
    } else if (entry.window.isOpen) {
        statusLine = fmt::format("<cy>{}</c>", es ? "Disponible ahora" : "Available now");
    } else {
        statusLine = fmt::format("<cr>{}</c>", es ? "Fuera de fecha limite (UTC)" : "Outside seasonal window (UTC)");
    }

    char const* hintLabel = (entry.window.kind == "always")
        ? (es ? "Como conseguirlo" : "How to unlock")
        : (es ? "Fecha limite" : "Window");

    std::string const body = fmt::format(
        "{}\n\n"
        "<cy>{}:</c> {}\n"
        "<cb>{}:</c> {} pts\n"
        "<cp>{}:</c> {}\n"
        "{}",
        desc,
        hintLabel,
        hint,
        es ? "Valor" : "Reward",
        entry.points,
        es ? "Jugadores globales" : "Global unlocks",
        entry.globalUnlockCount,
        statusLine
    );

    WeakRef<AchievementsPopup> selfRef = this;
    if (m_isOwnProfile && !entry.unlocked) {
        if (entry.id == "join_discord") {
            geode::createQuickPopup(
                title.c_str(), body, tx("Cerrar", "Close"), tx("Unirse al Discord", "Join Discord"),
                [selfRef](auto*, bool btn2) {
                    if (btn2) if (auto self = selfRef.lock()) self->onActionJoinDiscord();
                }
            );
            return;
        }
        if (entry.id == "follow_flozwer") {
            geode::createQuickPopup(
                title.c_str(), body, tx("Cerrar", "Close"), tx("Abrir perfil", "Open Profile"),
                [selfRef](auto*, bool btn2) {
                    if (btn2) if (auto self = selfRef.lock()) self->onActionFollowCreator();
                }
            );
            return;
        }
        if (entry.id == "visit_github") {
            geode::createQuickPopup(
                title.c_str(), body, tx("Cerrar", "Close"), tx("Abrir GitHub", "Open GitHub"),
                [selfRef](auto*, bool btn2) {
                    if (btn2) if (auto self = selfRef.lock()) self->onActionVisitUrl("visit_github", std::string(kGithubRepoUrl));
                }
            );
            return;
        }
        if (entry.id == "visit_website") {
            geode::createQuickPopup(
                title.c_str(), body, tx("Cerrar", "Close"), tx("Abrir Web", "Open Site"),
                [selfRef](auto*, bool btn2) {
                    if (btn2) if (auto self = selfRef.lock()) self->onActionVisitUrl("visit_website", std::string(kWebsiteUrl));
                }
            );
            return;
        }
        if (entry.verificationMode == "server_verified") {
            geode::createQuickPopup(
                title.c_str(), body, tx("Cerrar", "Close"), tx("Comprobar", "Check"),
                [selfRef](auto*, bool btn2) {
                    if (btn2) if (auto self = selfRef.lock()) self->onActionSyncServer();
                }
            );
            return;
        }
    }

    FLAlertLayer::create(title.c_str(), body, "OK")->show();
}

} // namespace paimon::achievements
