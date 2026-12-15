#include "UserStatusPopup.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../collab-editor/CollabManager.hpp"
#include "../../collab-editor/CollabPopups.hpp"
#include "../../collab-editor/CollabPresence.hpp"
#include "../../forum/services/ForumHelpers.hpp"
#include "../../profiles/ui/ProfileViewsPopup.hpp"
#include "../services/UserStatusService.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/ui/General.hpp>
#include <Geode/utils/general.hpp>
#include <algorithm>
#include <array>

using namespace geode::prelude;

namespace paimon::status {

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

constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor4B kRowDark{161, 88, 44, 255};
constexpr ccColor4B kRowLight{194, 114, 62, 255};
constexpr ccColor4B kRowLine{0, 0, 0, 55};
constexpr ccColor3B kCPColor{95, 230, 255};
constexpr ccColor3B kHostColor{255, 175, 75};
constexpr ccColor3B kZeroColor{255, 230, 200};

struct ExpiryOption {
    int64_t seconds;
    char const* es;
    char const* en;
};

constexpr std::array<ExpiryOption, 5> kExpiryOptions = {{
    {0,     "Sesion",   "Session"},
    {1800,  "30 min",   "30 min"},
    {3600,  "1 hora",   "1 hour"},
    {14400, "4 horas",  "4 hours"},
    {86400, "24 horas", "24 hours"},
}};

bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

char const* tx(char const* es, char const* en) {
    return isSpanish() ? es : en;
}

// Clips touch hit-tests to a viewport node's world-space rect and ancestor visibility.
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

void setNativeButtonEnabled(CCMenuItemSpriteExtra* item, bool enabled, ui::Btn activeSkin) {
    if (!item) return;
    item->setEnabled(enabled);
    ui::setButtonSkin(item, enabled ? activeSkin : ui::Btn::Gray);
    if (auto* spr = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (spr->m_label) {
            spr->m_label->setColor(enabled ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170});
        }
    }
}

void updatePillButtonInPlace(CCMenuItemSpriteExtra* item, char const* text, ui::Btn skin) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    if (auto* spr = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        spr->setString(text ? text : "");
        spr->updateBGImage(ui::buttonTexture(skin));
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

std::string platformDisplay(std::string const& p) {
    if (p == "windows") return "Windows";
    if (p == "android") return "Android";
    if (p == "macos") return "macOS";
    if (p == "ios") return "iOS";
    return "";
}

} // namespace

UserStatusPopup* UserStatusPopup::createSelf() {
    auto* acc = GJAccountManager::sharedState();
    int accId = acc ? acc->m_accountID : 0;
    std::string name = acc ? std::string(acc->m_username) : "";
    auto* ret = new UserStatusPopup();
    if (ret && ret->init(true, accId, name, std::nullopt)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

UserStatusPopup* UserStatusPopup::createForUser(
    int accountID,
    std::string const& username,
    std::optional<UserStatusInfo> initial
) {
    auto* ret = new UserStatusPopup();
    if (ret && ret->init(false, accountID, username, std::move(initial))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

UserStatusPopup::~UserStatusPopup() {
    if (paimon::isRuntimeShuttingDown()) return;
    if (m_selfListenerId != 0) {
        auto const listenerId = m_selfListenerId;
        m_selfListenerId = 0;
        if (UserStatusService::isInitialized()) {
            UserStatusService::get().removeSelfStatusListener(listenerId);
        }
    }
}

bool UserStatusPopup::init(
    bool isSelf,
    int accountID,
    std::string const& username,
    std::optional<UserStatusInfo> initial
) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    m_isSelf = isSelf;
    m_accountID = accountID;
    m_targetUsername = username;

    if (m_isSelf) {
        m_status = UserStatusService::get().getLocalSelfStatus();
        m_loaded = true;
        m_draftCustomText = m_status.customText;
        for (size_t i = 0; i < kMoodPresets.size(); ++i) {
            if (m_status.customEmoji == kMoodPresets[i].value) {
                m_moodIndex = i;
                break;
            }
        }
    } else if (initial) {
        m_status = *initial;
        m_loaded = true;
    } else {
        m_status.accountID = accountID;
        m_status.username = username;
    }

    if (m_status.username.empty() && !m_targetUsername.empty()) {
        m_status.username = m_targetUsername;
    }

    paimon::markDynamicPopup(this);
    this->setID("user-status-popup"_spr);
    this->setTitle(
        m_isSelf
            ? tx("Mi Estado y Presencia", "My Status & Presence")
            : tx("Estado del Usuario", "User Status"),
        "goldFont.fnt",
        0.7f,
        20.f
    );
    this->addInfoButton(
        tx("Estado en Servidor Collab", "Collab Server User Status"),
        tx(
            "El estado en vivo se sincroniza directamente con el <cy>servidor del Collab Editor</c>.\n\n"
            "- <cg>En linea</c>: Visible y disponible para invitaciones.\n"
            "- <cy>Ausente</c>: Inactivo o con la ventana en segundo plano.\n"
            "- <cr>No molestar</c>: Bloquea banners e invitaciones de Collab.\n"
            "- <cb>Invisible</c>: Apareces desconectado para los demas.",
            "Live status syncs directly with the <cy>Collab Editor server</c>.\n\n"
            "- <cg>Online</c>: Visible and open to Collab invites.\n"
            "- <cy>Away</c>: Idle or game window unfocused.\n"
            "- <cr>Do Not Disturb</c>: Silences Collab invite banners.\n"
            "- <cb>Invisible</c>: Appears offline to other players."
        )
    );

    // Zone 1: Top Summary Inset
    m_summaryContainer = CCNode::create();
    m_summaryContainer->setAnchorPoint({0.f, 0.f});
    m_summaryContainer->setContentSize({kListW, kSummaryH});
    m_summaryContainer->setPosition({kLeftX, kSummaryY});
    m_summaryContainer->addChild(ui::makeInset({kListW, kSummaryH}, 80), -1);
    m_mainLayer->addChild(m_summaryContainer, 2);

    // Zone 2: Flush Toolbar
    m_toolbarContainer = CCNode::create();
    m_toolbarContainer->setPosition({0.f, 0.f});
    m_mainLayer->addChild(m_toolbarContainer, 4);

    // Zone 3: Main Content Well
    auto* listBg = CCLayerColor::create(kListColor, kListW, kListH);
    listBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(listBg, 2);

    m_scroll = ScrollLayer::create({kListW, kListH});
    if (m_scroll) {
        m_scroll->setAnchorPoint({0.f, 0.f});
        m_scroll->ignoreAnchorPointForPosition(false);
        m_scroll->setPosition({kLeftX, kListY});
        m_scroll->setStealingTouches(true);
        m_mainLayer->addChild(m_scroll, 3);
    }

    float const listMidY = kListY + kListH * 0.5f;
    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, listMidY});
        m_mainLayer->addChild(borders, 5);
    }

    m_scrollbar = Scrollbar::create(m_scroll);
    if (m_scrollbar) {
        m_scrollbar->setPosition({kLeftX + kListW + 12.f, listMidY});
        m_mainLayer->addChild(m_scrollbar, 6);
    }

    m_emptyLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_emptyLabel->setScale(0.40f);
    m_emptyLabel->setColor(kZeroColor);
    m_emptyLabel->setPosition({kPopupW * 0.5f, listMidY});
    m_emptyLabel->setVisible(false);
    m_mainLayer->addChild(m_emptyLabel, 8);

    m_spinner = LoadingSpinner::create(30.f);
    m_spinner->setPosition({kPopupW * 0.5f, listMidY});
    m_spinner->setVisible(false);
    m_mainLayer->addChild(m_spinner, 8);

    // Zone 4: Footer
    m_footerLeftLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_footerLeftLabel->setScale(0.45f);
    m_footerLeftLabel->setAnchorPoint({0.f, 0.5f});
    m_footerLeftLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_footerLeftLabel, 6);

    m_footerContainer = CCNode::create();
    m_footerContainer->setPosition({0.f, 0.f});
    m_mainLayer->addChild(m_footerContainer, 6);

    if (m_isSelf) {
        WeakRef<UserStatusPopup> selfRef = this;
        m_selfListenerId = UserStatusService::get().addSelfStatusListener(
            [selfRef](UserStatusInfo const& updated) {
                Loader::get()->queueInMainThread([selfRef, updated]() {
                    if (paimon::isRuntimeShuttingDown()) return;
                    auto self = selfRef.lock();
                    if (!self || !self->getParent()) return;
                    self->m_status = updated;
                    self->m_loaded = true;
                    self->renderSummary();
                    self->renderToolbar();
                    self->renderFooter();
                });
            });
    }

    renderSummary();
    renderToolbar();
    renderContent(true);
    renderFooter();

    fetchSummary(false);
    if (m_isSelf) {
        UserStatusService::get().ensureStarted();
    }
    if (m_accountID > 0) {
        fetchStatus(!m_isSelf && !m_loaded);
    }

    return true;
}

void UserStatusPopup::onClose(CCObject* sender) {
    if (m_customInput) {
        m_draftCustomText = m_customInput->getString();
    }
    if (m_selfListenerId != 0 && UserStatusService::isInitialized()) {
        UserStatusService::get().removeSelfStatusListener(m_selfListenerId);
        m_selfListenerId = 0;
    }
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_customInput = nullptr;
    PaimonPopup::onClose(sender);
}

void UserStatusPopup::setBusy(bool busy) {
    m_busy = busy;
    if (m_spinner) m_spinner->setVisible(busy);
}

void UserStatusPopup::fetchStatus(bool forceRefresh) {
    if (m_accountID <= 0) return;
    if (!m_loaded) setBusy(true);

    WeakRef<UserStatusPopup> selfRef = this;
    UserStatusService::get().getUserStatus(m_accountID,
        [selfRef](bool ok, UserStatusInfo const& info) {
            auto self = selfRef.lock();
            if (!self || !self->getParent()) return;
            self->setBusy(false);
            if (!ok && self->m_loaded) return;
            self->m_status = info;
            if (self->m_status.username.empty() && !self->m_targetUsername.empty()) {
                self->m_status.username = self->m_targetUsername;
            }
            self->m_loaded = true;
            if (self->m_isSelf) {
                // Keep local live prefs authoritative for self controls, merge server timestamps.
                auto local = UserStatusService::get().getLocalSelfStatus();
                local.onlineSince = info.onlineSince;
                local.online = info.online;
                self->m_status = local;
            }
            self->renderSummary();
            self->renderToolbar();
            if (!self->m_isSelf) self->renderContent(true);
            self->renderFooter();
        },
        forceRefresh);
}

void UserStatusPopup::fetchSummary(bool forceRefresh) {
    WeakRef<UserStatusPopup> selfRef = this;
    UserStatusService::get().getSummary(
        [selfRef](bool ok, ServerStatusSummary const& summary) {
            auto self = selfRef.lock();
            if (!self || !self->getParent() || !ok) return;
            self->m_summary = summary;
            self->m_hasSummary = true;
            self->renderSummary();
            self->renderFooter();
        },
        forceRefresh);
}

void UserStatusPopup::renderSummary() {
    if (!m_summaryContainer) return;
    while (auto* ch = m_summaryContainer->getChildByID("summary-content"_spr)) {
        ch->removeFromParent();
    }

    auto* holder = CCNode::create();
    holder->setID("summary-content"_spr);
    holder->setContentSize({kListW, kSummaryH});
    holder->setAnchorPoint({0.f, 0.f});
    m_summaryContainer->addChild(holder, 1);

    PresenceState displayState = m_isSelf ? m_status.selfState : m_status.state;
    auto* badge = PaimonDrawNode::create();
    badge->setContentSize({16.f, 16.f});
    badge->setAnchorPoint({0.5f, 0.5f});
    badge->ignoreAnchorPointForPosition(false);
    badge->setPosition({20.f, kSummaryH * 0.5f});
    paintStatusBadge(badge, displayState, 6.f);
    holder->addChild(badge);

    float rightLeftX = kListW - 10.f;
    if (m_isSelf && m_hasSummary) {
        auto onlineStr = fmt::format("{} {}", m_summary.onlineCount, tx("en linea", "online"));
        auto* chipTop = CCLabelBMFont::create(onlineStr.c_str(), "bigFont.fnt");
        chipTop->setScale(0.36f);
        chipTop->setColor(stateColor3B(PresenceState::Online));
        chipTop->setAnchorPoint({1.f, 0.5f});
        chipTop->setPosition({kListW - 10.f, 25.f});
        holder->addChild(chipTop);

        auto actStr = fmt::format("{} {} | {} collab",
            m_summary.playingCount, tx("jugando", "playing"), m_summary.collabCount);
        auto* chipBot = CCLabelBMFont::create(actStr.c_str(), "goldFont.fnt");
        chipBot->setScale(0.36f);
        chipBot->setAnchorPoint({1.f, 0.5f});
        chipBot->setPosition({kListW - 10.f, 11.f});
        holder->addChild(chipBot);

        float chipW = std::max(
            chipTop->getScaledContentSize().width,
            chipBot->getScaledContentSize().width
        );
        rightLeftX = kListW - 10.f - chipW - 8.f;
    } else if (!m_isSelf) {
        std::string plat = platformDisplay(m_status.platform);
        std::string rightTopText = !plat.empty() ? plat : (m_status.online ? "Collab Net" : tx("Desconectado", "Offline"));
        auto* chipTop = CCLabelBMFont::create(rightTopText.c_str(), "bigFont.fnt");
        chipTop->setScale(0.34f);
        chipTop->setColor(m_status.online ? kCPColor : ccColor3B{185, 190, 200});
        chipTop->setAnchorPoint({1.f, 0.5f});
        chipTop->setPosition({kListW - 10.f, 25.f});
        holder->addChild(chipTop);

        std::string verText = !m_status.modVersion.empty()
            ? fmt::format("v{}", m_status.modVersion)
            : (m_status.acceptsInvites ? tx("Acepta invites", "Open to invites") : "");
        auto* chipBot = CCLabelBMFont::create(verText.c_str(), "goldFont.fnt");
        chipBot->setScale(0.34f);
        chipBot->setAnchorPoint({1.f, 0.5f});
        chipBot->setPosition({kListW - 10.f, 11.f});
        holder->addChild(chipBot);

        float chipW = std::max(
            chipTop->getScaledContentSize().width,
            chipBot->getScaledContentSize().width
        );
        rightLeftX = kListW - 10.f - chipW - 8.f;
    }

    float const textX = 36.f;
    float const leftMaxW = std::max(60.f, rightLeftX - textX - 6.f);

    std::string titleName = !m_status.username.empty()
        ? m_status.username
        : (m_accountID > 0 ? fmt::format("Account #{}", m_accountID) : tx("Sin sesion GD", "Not signed in"));

    auto* nameLbl = CCLabelBMFont::create(titleName.c_str(), "bigFont.fnt");
    nameLbl->setScale(0.46f);
    nameLbl->setColor(m_isSelf ? kCPColor : ccColor3B{255, 255, 255});
    nameLbl->setAnchorPoint({0.f, 0.5f});
    nameLbl->setPosition({textX, 25.f});
    ui::shrinkLabelToFit(nameLbl, leftMaxW);
    holder->addChild(nameLbl);

    std::string subText = stateLabel(displayState, isSpanish());
    if (m_isSelf && UserStatusService::get().isAutoAway()) {
        subText += tx(" (Auto)", " (Auto)");
    } else if (m_status.online && m_status.onlineSince > 0) {
        int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        subText += " | " + formatDuration(std::max<int64_t>(0, nowSec - m_status.onlineSince), isSpanish());
    } else if (!m_status.online && m_status.lastSeen > 0) {
        subText += " | " + formatRelativeTime(m_status.lastSeen, isSpanish());
    }

    if (!m_status.customText.empty()) {
        subText += " - " + m_status.customText;
    } else if (auto act = m_status.activity.formatLine(isSpanish()); !act.empty()) {
        subText += " - " + act;
    }

    auto* subLbl = CCLabelBMFont::create(subText.c_str(), "goldFont.fnt");
    subLbl->setScale(0.38f);
    subLbl->setAnchorPoint({0.f, 0.5f});
    subLbl->setPosition({textX, 11.f});
    ui::shrinkLabelToFit(subLbl, leftMaxW);
    holder->addChild(subLbl);
}

void UserStatusPopup::renderToolbar() {
    if (!m_toolbarContainer) return;
    m_toolbarContainer->removeAllChildren();

    auto* menu = ui::makeZeroMenu("toolbar-menu"_spr);
    m_toolbarContainer->addChild(menu);

    WeakRef<UserStatusPopup> selfRef = this;

    if (m_isSelf) {
        // 4 equal buttons across 384pt with 6pt gaps: 4 * 91.5 + 3 * 6 = 384
        constexpr float btnW = 91.5f;
        constexpr float gap = 6.f;
        struct ModeDef {
            PresenceState state;
            char const* es;
            char const* en;
            ui::Btn activeSkin;
        };
        constexpr std::array<ModeDef, 4> kModes = {{
            {PresenceState::Online,    "En linea",    "Online",    ui::Btn::Green},
            {PresenceState::Away,      "Ausente",     "Away",      ui::Btn::Cyan},
            {PresenceState::Dnd,       "No molestar", "DND",       ui::Btn::Red},
            {PresenceState::Invisible, "Invisible",   "Invisible", ui::Btn::Blue},
        }};

        PresenceState cur = UserStatusService::get().manualState();
        for (size_t i = 0; i < kModes.size(); ++i) {
            auto const& m = kModes[i];
            bool active = (cur == m.state);
            ui::Btn skin = active ? m.activeSkin : ui::Btn::Gray;
            auto* btn = ui::makeButton(
                isSpanish() ? m.es : m.en,
                [selfRef, st = m.state]() {
                    auto self = selfRef.lock();
                    if (self) self->onSelectState(st);
                },
                skin,
                btnW,
                0.70f,
                "goldFont.fnt"
            );
            float cx = kLeftX + btnW * 0.5f + static_cast<float>(i) * (btnW + gap);
            btn->setPosition({cx, kToolbarY});
            menu->addChild(btn);
        }
        return;
    }

    // Other user toolbar: Refresh (116) + 6 + View Level (130) + 6 + Collab Action (126) = 384
    constexpr float refreshW = 116.f;
    constexpr float levelW = 130.f;
    constexpr float collabW = 126.f;
    constexpr float gap = 6.f;

    auto* refreshBtn = ui::makeButton(
        tx("Actualizar", "Refresh"),
        [selfRef]() {
            auto self = selfRef.lock();
            if (!self) return;
            self->fetchStatus(true);
            self->fetchSummary(true);
        },
        ui::Btn::Blue,
        refreshW,
        0.70f,
        "goldFont.fnt"
    );
    refreshBtn->setPosition({kLeftX + refreshW * 0.5f, kToolbarY});
    menu->addChild(refreshBtn);

    bool hasLevel = m_status.activity.levelId > 0;
    auto* levelBtn = ui::makeButton(
        tx("Ver Nivel", "Open Level"),
        [selfRef]() {
            auto self = selfRef.lock();
            if (self) self->onOpenLevel();
        },
        hasLevel ? ui::Btn::Green : ui::Btn::Gray,
        levelW,
        0.70f,
        "goldFont.fnt"
    );
    setNativeButtonEnabled(levelBtn, hasLevel, ui::Btn::Green);
    levelBtn->setPosition({kLeftX + refreshW + gap + levelW * 0.5f, kToolbarY});
    menu->addChild(levelBtn);

    bool hasJoinRoom = !m_status.activity.collabRoom.empty();
    auto& collab = paimon::collab::CollabManager::get();
    bool canInvite = collab.connected() && collab.isHost() && m_status.acceptsInvites;

    if (hasJoinRoom) {
        auto* joinBtn = ui::makeButton(
            tx("Unirse Collab", "Join Collab"),
            [selfRef]() {
                auto self = selfRef.lock();
                if (self) self->onJoinCollab();
            },
            ui::Btn::Cyan,
            collabW,
            0.70f,
            "goldFont.fnt"
        );
        joinBtn->setPosition({kLeftX + kListW - collabW * 0.5f, kToolbarY});
        menu->addChild(joinBtn);
    } else {
        auto* invBtn = ui::makeButton(
            tx("Invitar Collab", "Invite Collab"),
            [selfRef]() {
                auto self = selfRef.lock();
                if (self) self->onInviteToCollab();
            },
            canInvite ? ui::Btn::Green : ui::Btn::Gray,
            collabW,
            0.70f,
            "goldFont.fnt"
        );
        setNativeButtonEnabled(invBtn, canInvite, ui::Btn::Green);
        invBtn->setPosition({kLeftX + kListW - collabW * 0.5f, kToolbarY});
        menu->addChild(invBtn);
    }
}

void UserStatusPopup::renderContent(bool resetScroll) {
    if (!m_scroll) return;

    if (m_customInput) {
        m_draftCustomText = m_customInput->getString();
        paimon::ui::detachGeodeTextInput(m_customInput);
        m_customInput = nullptr;
    }

    m_scroll->m_contentLayer->removeAllChildren();

    if (m_isSelf) {
        buildSelfRows();
    } else {
        buildViewerRows();
    }

    if (resetScroll) {
        m_scroll->moveToTop();
    }
}

void UserStatusPopup::buildSelfRows() {
    auto* content = m_scroll->m_contentLayer;
    auto& svc = UserStatusService::get();
    auto priv = svc.privacy();
    WeakRef<UserStatusPopup> selfRef = this;

    constexpr float kCustomRowH = 38.f;
    constexpr float kMoodRowH = 34.f;
    constexpr float kActivityRowH = 34.f;
    constexpr float kToggleRowH = 29.f;
    constexpr int kToggleCount = 5;

    float totalH = kCustomRowH + kMoodRowH + kActivityRowH + kToggleCount * kToggleRowH;
    totalH = std::max(totalH, kListH);
    content->setContentSize({kListW, totalH});

    float y = totalH;
    int rowIdx = 0;

    // Row 1: Custom note input + Save + Clear
    y -= kCustomRowH;
    {
        auto* row = makeRowShell(kListW, kCustomRowH, (rowIdx++ % 2) == 0);
        row->setPosition({0.f, y});
        content->addChild(row);

        constexpr float inputW = 248.f;
        auto* input = TextInput::create(inputW / 0.75f, tx("Escribe una nota de estado...", "Write a custom status..."), "bigFont.fnt");
        input->setScale(0.75f);
        input->setMaxCharCount(80);
        input->setString(m_draftCustomText);
        input->setPosition({8.f + inputW * 0.5f, kCustomRowH * 0.5f});
        input->setCallback([selfRef](std::string const& text) {
            auto self = selfRef.lock();
            if (self) self->m_draftCustomText = text;
        });
        input->setEnterCallback([selfRef](std::string const&) {
            auto self = selfRef.lock();
            if (self) self->onSaveCustomStatus();
        });
        row->addChild(input, 2);
        m_customInput = input;

        auto* menu = ViewportClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu, 3);

        auto* saveBtn = ui::makeButton(
            tx("Guardar", "Save"),
            [selfRef]() {
                auto self = selfRef.lock();
                if (self) self->onSaveCustomStatus();
            },
            ui::Btn::Green,
            62.f,
            0.62f,
            "goldFont.fnt"
        );
        saveBtn->setPosition({kListW - 8.f - 50.f - 6.f - 31.f, kCustomRowH * 0.5f});
        menu->addChild(saveBtn);

        auto* clearBtn = ui::makeButton(
            tx("Limpiar", "Clear"),
            [selfRef]() {
                auto self = selfRef.lock();
                if (self) self->onClearCustomStatus();
            },
            ui::Btn::Red,
            50.f,
            0.62f,
            "goldFont.fnt"
        );
        clearBtn->setPosition({kListW - 8.f - 25.f, kCustomRowH * 0.5f});
        menu->addChild(clearBtn);
    }

    // Row 2: Mood + Expiry selectors
    y -= kMoodRowH;
    {
        auto* row = makeRowShell(kListW, kMoodRowH, (rowIdx++ % 2) == 0);
        row->setPosition({0.f, y});
        content->addChild(row);

        auto* title = CCLabelBMFont::create(tx("Mood / Duracion:", "Mood / Duration:"), "goldFont.fnt");
        title->setScale(0.43f);
        title->setAnchorPoint({0.f, 0.5f});
        title->setPosition({10.f, kMoodRowH * 0.5f});
        ui::shrinkLabelToFit(title, 128.f);
        row->addChild(title, 2);

        auto* menu = ViewportClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu, 3);

        auto const& mood = kMoodPresets[m_moodIndex % kMoodPresets.size()];
        std::string moodText = fmt::format("{}: {}", tx("Mood", "Mood"), isSpanish() ? mood.es : mood.en);
        auto* moodBtn = ui::makeButton(
            moodText.c_str(),
            [selfRef]() {
                auto self = selfRef.lock();
                if (self) self->onCycleMood();
            },
            m_moodIndex == 0 ? ui::Btn::Gray : ui::Btn::Cyan,
            132.f,
            0.62f,
            "goldFont.fnt"
        );
        moodBtn->setID("mood-cycle-btn"_spr);
        moodBtn->setPosition({kListW - 8.f - 96.f - 6.f - 66.f, kMoodRowH * 0.5f});
        menu->addChild(moodBtn);

        auto const& exp = kExpiryOptions[m_expiryIndex % kExpiryOptions.size()];
        auto* expBtn = ui::makeButton(
            isSpanish() ? exp.es : exp.en,
            [selfRef]() {
                auto self = selfRef.lock();
                if (self) self->onCycleExpiry();
            },
            ui::Btn::Blue,
            96.f,
            0.62f,
            "goldFont.fnt"
        );
        expBtn->setID("expiry-cycle-btn"_spr);
        expBtn->setPosition({kListW - 8.f - 48.f, kMoodRowH * 0.5f});
        menu->addChild(expBtn);
    }

    // Row 3: Live detected activity preview
    y -= kActivityRowH;
    {
        auto* row = makeRowShell(kListW, kActivityRowH, (rowIdx++ % 2) == 0);
        row->setPosition({0.f, y});
        content->addChild(row);

        auto* title = CCLabelBMFont::create(tx("Actividad actual:", "Current activity:"), "goldFont.fnt");
        title->setScale(0.42f);
        title->setAnchorPoint({0.f, 0.5f});
        title->setPosition({10.f, kActivityRowH * 0.5f});
        row->addChild(title, 2);

        std::string actStr = svc.currentActivity().formatLine(isSpanish());
        if (actStr.empty()) actStr = tx("En Geometry Dash", "In Geometry Dash");
        if (!priv.showActivity) actStr += tx(" (oculta)", " (hidden)");

        auto* val = CCLabelBMFont::create(actStr.c_str(), "chatFont.fnt");
        val->setScale(0.60f);
        val->setColor(priv.showActivity ? kCPColor : ccColor3B{185, 190, 200});
        val->setAnchorPoint({1.f, 0.5f});
        val->setPosition({kListW - 10.f, kActivityRowH * 0.5f});
        ui::shrinkLabelToFit(val, 240.f);
        row->addChild(val, 2);
    }

    // Rows 4-8: Privacy & automation toggles
    auto addToggleRow = [&](char const* esText, char const* enText, bool value, std::function<void(bool)> onToggle) {
        y -= kToggleRowH;
        auto* row = makeRowShell(kListW, kToggleRowH, (rowIdx++ % 2) == 0);
        row->setPosition({0.f, y});
        content->addChild(row);

        auto* lbl = CCLabelBMFont::create(isSpanish() ? esText : enText, "chatFont.fnt");
        lbl->setScale(0.62f);
        lbl->setColor({255, 245, 232});
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, kToggleRowH * 0.5f});
        ui::shrinkLabelToFit(lbl, kListW - 56.f);
        row->addChild(lbl, 2);

        auto* menu = ViewportClippedMenu::create(m_scroll);
        menu->setPosition({0.f, 0.f});
        row->addChild(menu, 3);

        auto* toggle = ui::makeToggle(value, std::move(onToggle), 0.60f);
        toggle->setPosition({kListW - 22.f, kToggleRowH * 0.5f});
        menu->addChild(toggle);
    };

    addToggleRow(
        "Mostrar actividad en vivo (nivel / editor)",
        "Share live activity (level / editor)",
        priv.showActivity,
        [selfRef](bool next) {
            auto self = selfRef.lock();
            if (!self) return;
            auto p = UserStatusService::get().privacy();
            p.showActivity = next;
            UserStatusService::get().setPrivacy(p);
            Loader::get()->queueInMainThread([selfRef]() {
                if (auto s = selfRef.lock(); s && s->getParent()) s->renderContent(false);
            });
        }
    );

    addToggleRow(
        "Mostrar ultima conexion al estar desconectado",
        "Show 'Last seen' when offline",
        priv.showLastSeen,
        [](bool next) {
            auto p = UserStatusService::get().privacy();
            p.showLastSeen = next;
            UserStatusService::get().setPrivacy(p);
        }
    );

    addToggleRow(
        "Permitir invitaciones a salas Collab",
        "Allow Collab room invitations",
        priv.allowInvites,
        [](bool next) {
            auto p = UserStatusService::get().privacy();
            p.allowInvites = next;
            UserStatusService::get().setPrivacy(p);
        }
    );

    addToggleRow(
        "Compartir codigo de sala Collab para unirse",
        "Share joinable Collab room code",
        priv.shareCollabJoin,
        [](bool next) {
            auto p = UserStatusService::get().privacy();
            p.shareCollabJoin = next;
            UserStatusService::get().setPrivacy(p);
        }
    );

    bool autoAway = !Mod::get() || Mod::get()->getSettingValue<bool>("user-status-auto-away");
    addToggleRow(
        "Cambiar a Ausente automaticamente al estar inactivo",
        "Automatically switch to Away when idle/unfocused",
        autoAway,
        [](bool next) {
            if (auto* mod = Mod::get()) {
                mod->setSettingValue("user-status-auto-away", next);
            }
        }
    );
}

void UserStatusPopup::buildViewerRows() {
    auto* content = m_scroll->m_contentLayer;
    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    if (!m_loaded && m_busy) {
        content->setContentSize({kListW, kListH});
        return;
    }

    constexpr float kRowH = 35.25f; // 4 rows fit exactly inside 141pt without clipping!
    float totalH = std::max(kListH, kRowH * 4.f);
    content->setContentSize({kListW, totalH});

    float y = totalH;
    int rowIdx = 0;

    auto addInfoRow = [&](char const* titleEs, char const* titleEn, std::string const& value, ccColor3B valColor) {
        y -= kRowH;
        auto* row = makeRowShell(kListW, kRowH, (rowIdx++ % 2) == 0);
        row->setPosition({0.f, y});
        content->addChild(row);

        auto* title = CCLabelBMFont::create(isSpanish() ? titleEs : titleEn, "goldFont.fnt");
        title->setScale(0.42f);
        title->setAnchorPoint({0.f, 0.5f});
        title->setPosition({10.f, kRowH * 0.5f});
        ui::shrinkLabelToFit(title, 118.f);
        row->addChild(title, 2);

        auto* val = CCLabelBMFont::create(value.c_str(), "chatFont.fnt");
        val->setScale(0.62f);
        val->setColor(valColor);
        val->setAnchorPoint({1.f, 0.5f});
        val->setPosition({kListW - 10.f, kRowH * 0.5f});
        ui::shrinkLabelToFit(val, kListW - 140.f);
        row->addChild(val, 2);
    };

    // Row 1: Connection / Last Seen
    std::string connVal = stateLabel(m_status.state, isSpanish());
    if (m_status.online && m_status.onlineSince > 0) {
        int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        connVal += fmt::format(" ({})", formatDuration(std::max<int64_t>(0, nowSec - m_status.onlineSince), isSpanish()));
    } else if (!m_status.online) {
        if (m_status.lastSeen > 0) {
            connVal = fmt::format("{} ({})",
                formatRelativeTime(m_status.lastSeen, isSpanish()),
                formatAbsoluteTime(m_status.lastSeen));
        } else {
            connVal = tx("Desconectado (sin registro)", "Offline (no data)");
        }
    }
    addInfoRow("Estado:", "Status:", connVal, stateColor3B(m_status.state));

    // Row 2: Live Activity
    std::string actVal = m_status.activity.formatLine(isSpanish());
    if (actVal.empty()) {
        actVal = m_status.online
            ? tx("Oculta o en menu", "Hidden or in menus")
            : tx("Sin actividad activa", "No active session");
    }
    addInfoRow("Actividad:", "Activity:", actVal,
        m_status.activity.empty() ? ccColor3B{195, 195, 205} : kCPColor);

    // Row 3: Mood & Custom Note
    std::string customVal;
    if (!m_status.customEmoji.empty()) {
        customVal = fmt::format("[{}]", moodLabel(m_status.customEmoji, isSpanish()));
    }
    if (!m_status.customText.empty()) {
        if (!customVal.empty()) customVal += " ";
        customVal += m_status.customText;
    }
    if (customVal.empty()) {
        customVal = tx("Sin nota personalizada", "No custom note");
    }
    addInfoRow("Nota / Mood:", "Note / Mood:", customVal,
        (m_status.customText.empty() && m_status.customEmoji.empty())
            ? ccColor3B{195, 195, 205}
            : ccColor3B{255, 236, 175});

    // Row 4: Collab & Client
    std::string collabVal;
    if (!m_status.activity.collabRoom.empty()) {
        collabVal = fmt::format("{} ({})", tx("Sala abierta", "Open room"), m_status.activity.collabRoom);
    } else if (m_status.acceptsInvites) {
        collabVal = tx("Disponible para invites", "Accepting Collab invites");
    } else if (m_status.state == PresenceState::Dnd) {
        collabVal = tx("Invitaciones silenciadas (DND)", "Invites muted (DND)");
    } else {
        collabVal = tx("No disponible para invites", "Unavailable for invites");
    }
    std::string plat = platformDisplay(m_status.platform);
    if (!plat.empty()) collabVal += " | " + plat;
    addInfoRow("Collab:", "Collab:", collabVal,
        (!m_status.activity.collabRoom.empty() || m_status.acceptsInvites)
            ? ccColor3B{150, 255, 170}
            : ccColor3B{215, 200, 190});
}

void UserStatusPopup::renderFooter() {
    if (m_footerLeftLabel) {
        std::string leftStr;
        if (m_isSelf) {
            bool reg = paimon::collab::CollabPresence::get().isRegistered();
            leftStr = reg
                ? tx("Conectado al servidor Collab", "Connected to Collab server")
                : tx("Sincronizando presencia...", "Syncing presence...");
        } else if (m_hasSummary) {
            leftStr = fmt::format("{} {} | {} {}",
                m_summary.onlineCount, tx("en linea", "online"),
                m_summary.activeRooms, tx("salas", "rooms"));
        } else {
            leftStr = tx("Servidor Collab Editor", "Collab Editor Server");
        }
        m_footerLeftLabel->setString(leftStr.c_str());
        float maxW = m_isSelf ? 200.f : 275.f;
        ui::shrinkLabelToFit(m_footerLeftLabel, maxW);
    }

    if (!m_footerContainer) return;
    m_footerContainer->removeAllChildren();
    auto* menu = ui::makeZeroMenu("footer-menu"_spr);
    m_footerContainer->addChild(menu);

    WeakRef<UserStatusPopup> selfRef = this;

    auto* closeBtn = ui::makeButton(
        tx("Cerrar", "Close"),
        [selfRef]() {
            auto self = selfRef.lock();
            if (self) self->onClose(nullptr);
        },
        ui::Btn::Green,
        74.f,
        0.65f,
        "goldFont.fnt"
    );
    closeBtn->setPosition({kLeftX + kListW - 37.f, kFooterY});
    menu->addChild(closeBtn);

    if (m_isSelf && m_accountID > 0) {
        auto* viewsBtn = ui::makeButton(
            tx("Visitas", "Views"),
            [selfRef]() {
                auto self = selfRef.lock();
                if (self) self->onOpenProfileViews();
            },
            ui::Btn::Blue,
            84.f,
            0.65f,
            "goldFont.fnt"
        );
        viewsBtn->setPosition({kLeftX + kListW - 74.f - 6.f - 42.f, kFooterY});
        menu->addChild(viewsBtn);
    }
}

void UserStatusPopup::onSelectState(PresenceState state) {
    UserStatusService::get().setManualState(state);
    m_status = UserStatusService::get().getLocalSelfStatus();
    WeakRef<UserStatusPopup> selfRef = this;
    Loader::get()->queueInMainThread([selfRef]() {
        if (paimon::isRuntimeShuttingDown()) return;
        auto self = selfRef.lock();
        if (!self || !self->getParent()) return;
        self->renderSummary();
        self->renderToolbar();
        self->renderFooter();
    });
}

void UserStatusPopup::onSaveCustomStatus() {
    std::string text = m_customInput ? m_customInput->getString() : m_draftCustomText;
    m_draftCustomText = text;
    auto const& mood = kMoodPresets[m_moodIndex % kMoodPresets.size()];
    auto const& exp = kExpiryOptions[m_expiryIndex % kExpiryOptions.size()];
    UserStatusService::get().setCustomStatus(text, mood.value, exp.seconds);
    m_status = UserStatusService::get().getLocalSelfStatus();
    renderSummary();
    PaimonNotify::show(tx("Estado actualizado", "Status updated"), NotificationIcon::Success);
}

void UserStatusPopup::onClearCustomStatus() {
    m_draftCustomText.clear();
    m_moodIndex = 0;
    m_expiryIndex = 0;
    if (m_customInput) m_customInput->setString("");
    UserStatusService::get().clearCustomStatus();
    m_status = UserStatusService::get().getLocalSelfStatus();
    renderSummary();
    Loader::get()->queueInMainThread([selfRef = WeakRef<UserStatusPopup>(this)]() {
        if (auto self = selfRef.lock(); self && self->getParent()) {
            self->renderContent(false);
        }
    });
    PaimonNotify::show(tx("Nota eliminada", "Custom status cleared"), NotificationIcon::Info);
}

void UserStatusPopup::onCycleMood() {
    m_moodIndex = (m_moodIndex + 1) % kMoodPresets.size();
    auto const& mood = kMoodPresets[m_moodIndex];
    std::string text = m_customInput ? m_customInput->getString() : m_draftCustomText;
    m_draftCustomText = text;
    auto const& exp = kExpiryOptions[m_expiryIndex % kExpiryOptions.size()];
    UserStatusService::get().setCustomStatus(text, mood.value, exp.seconds);
    m_status = UserStatusService::get().getLocalSelfStatus();
    renderSummary();

    if (m_scroll && m_scroll->m_contentLayer) {
        if (auto* item = typeinfo_cast<CCMenuItemSpriteExtra*>(
                m_scroll->m_contentLayer->getChildByIDRecursive("mood-cycle-btn"_spr))) {
            std::string moodText = fmt::format("{}: {}", tx("Mood", "Mood"), isSpanish() ? mood.es : mood.en);
            updatePillButtonInPlace(item, moodText.c_str(), m_moodIndex == 0 ? ui::Btn::Gray : ui::Btn::Cyan);
        }
    }
}

void UserStatusPopup::onCycleExpiry() {
    m_expiryIndex = (m_expiryIndex + 1) % kExpiryOptions.size();
    auto const& exp = kExpiryOptions[m_expiryIndex];
    auto const& mood = kMoodPresets[m_moodIndex % kMoodPresets.size()];
    std::string text = m_customInput ? m_customInput->getString() : m_draftCustomText;
    m_draftCustomText = text;
    if (!text.empty() || m_moodIndex != 0) {
        UserStatusService::get().setCustomStatus(text, mood.value, exp.seconds);
    }

    if (m_scroll && m_scroll->m_contentLayer) {
        if (auto* item = typeinfo_cast<CCMenuItemSpriteExtra*>(
                m_scroll->m_contentLayer->getChildByIDRecursive("expiry-cycle-btn"_spr))) {
            updatePillButtonInPlace(item, isSpanish() ? exp.es : exp.en, ui::Btn::Blue);
        }
    }
}

void UserStatusPopup::onOpenLevel() {
    if (m_status.activity.levelId <= 0) return;
    int lvlId = m_status.activity.levelId;
    this->onClose(nullptr);
    paimon::forum::openLevelById(lvlId);
}

void UserStatusPopup::onJoinCollab() {
    std::string room = m_status.activity.collabRoom;
    if (room.empty()) return;
    geode::utils::clipboard::write(room);
    this->onClose(nullptr);
    paimon::collab::CollabManager::get().connect(
        room,
        paimon::collab::defaultDisplayName(),
        paimon::collab::ConnectMode::Join
    );
    PaimonNotify::show(
        fmt::format("{} {}", tx("Uniendote a sala", "Joining room"), room),
        NotificationIcon::Info
    );
}

void UserStatusPopup::onInviteToCollab() {
    if (m_accountID <= 0) return;
    auto& collab = paimon::collab::CollabManager::get();
    if (!collab.connected() || !collab.isHost()) return;
    std::string targetName = m_status.username;
    collab.inviteUser(m_accountID, [targetName](bool ok, bool online, std::string const& msg) {
        auto icon = (ok && online) ? NotificationIcon::Success : NotificationIcon::Warning;
        std::string text = (ok && online)
            ? fmt::format("{} {}", tx("Invitacion enviada a", "Invite sent to"),
                targetName.empty() ? tx("el usuario", "user") : targetName)
            : msg;
        PaimonNotify::show(text, icon);
    });
}

void UserStatusPopup::onOpenProfileViews() {
    int accId = m_accountID;
    this->onClose(nullptr);
    if (accId > 0) {
        if (auto* popup = ProfileViewsPopup::create(accId)) {
            popup->show();
        }
    }
}

} // namespace paimon::status
