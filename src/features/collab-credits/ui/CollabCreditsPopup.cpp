#include "CollabCreditsPopup.hpp"

#include "../services/CollabCreditsService.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/GJDifficultySprite.hpp>
#include <Geode/binding/ProfilePage.hpp>
#include <Geode/ui/General.hpp>
#include <Geode/ui/ListView.hpp>

#include <algorithm>
#include <cctype>

using namespace geode::prelude;

namespace paimon::collabs {

namespace {

namespace ui = paimon::ui;
using community::tx;

// Layout mirrors CollabLevelsPopup: brown GJ_square01 window, dark summary inset,
// flush toolbar, and a ListView framed by Geode's scalable ListBorders.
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
constexpr float kRowH = 47.f;

constexpr float kInputScale = 0.75f;
constexpr float kToolbarBtnScale = 0.70f;

// Editor toolbar spans [kLeftX, kLeftX + kListW] flush left-to-right:
// userInput (186) + 6 + roleBtn (112) + 6 + addBtn (74) = 384
constexpr float kUserInputW = 186.f;
constexpr float kRoleBtnW = 112.f;
constexpr float kAddBtnW = 74.f;
constexpr float kRoleBtnX = kLeftX + kUserInputW + 6.f + kRoleBtnW * 0.5f;
constexpr float kAddBtnX = kLeftX + kListW - kAddBtnW * 0.5f;

// Viewer toolbar spans [kLeftX, kLeftX + kListW] flush left-to-right:
// filterInput (232) + 5 + searchBtn (21) + 8 + filterRoleBtn (118) = 384
constexpr float kFilterInputW = 232.f;
constexpr float kSearchBtnW = 21.f;
constexpr float kFilterRoleBtnW = 118.f;
constexpr float kSearchBtnX = kLeftX + kFilterInputW + 5.f + kSearchBtnW * 0.5f;
constexpr float kFilterRoleBtnX = kLeftX + kListW - kFilterRoleBtnW * 0.5f;

constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor3B kCPColor{95, 230, 255};
constexpr ccColor3B kHostColor{255, 175, 75};
constexpr ccColor3B kZeroColor{255, 230, 200};

struct RolePreset {
    char const* value;
    char const* es;
    char const* en;
};

constexpr RolePreset kRoles[] = {
    {"",         "Rol: Ninguno",  "Role: None"},
    {"Gameplay", "Rol: Gameplay", "Role: Gameplay"},
    {"Deco",     "Rol: Deco",     "Role: Deco"},
    {"Layout",   "Rol: Layout",   "Role: Layout"},
    {"Effects",  "Rol: Efectos",  "Role: Effects"},
    {"Verifier", "Rol: Verifier", "Role: Verifier"},
    {"Host",     "Rol: Host",     "Role: Host"},
    {"Sync",     "Rol: Sync",     "Role: Sync"},
};

constexpr RolePreset kFilterRoles[] = {
    {"all",      "Rol: Todos",    "Role: All"},
    {"host",     "Rol: Host",     "Role: Host"},
    {"gameplay", "Rol: Gameplay", "Role: Gameplay"},
    {"deco",     "Rol: Deco",     "Role: Deco"},
    {"layout",   "Rol: Layout",   "Role: Layout"},
    {"effects",  "Rol: Efectos",  "Role: Effects"},
    {"verifier", "Rol: Verifier", "Role: Verifier"},
    {"sync",     "Rol: Sync",     "Role: Sync"},
};

bool isSpanish() {
    return std::string_view(tx("es", "en")) == "es";
}

std::string trimString(std::string const& s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string lowercase(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

// GJDifficultySprite values: -1 auto, 0 NA, 1-5 easy..insane, 6 hard demon,
// 7 easy demon, 8 medium demon, 9 insane demon, 10 extreme demon.
int difficultyValue(CollabLevelInfo const& level) {
    auto const name = lowercase(level.difficulty) + " " + lowercase(level.partialDiff);
    auto has = [&](char const* word) { return name.find(word) != std::string::npos; };
    if (has("demon")) {
        if (has("extreme")) return 10;
        if (has("insane")) return 9;
        if (has("medium")) return 8;
        if (has("easy")) return 7;
        return 6;
    }
    if (has("auto")) return -1;
    if (has("insane")) return 5;
    if (has("harder")) return 4;
    if (has("hard")) return 3;
    if (has("normal")) return 2;
    if (has("easy")) return 1;
    return 0;
}

GJFeatureState featureStateOf(RateTier tier) {
    switch (tier) {
        case RateTier::Mythic:    return GJFeatureState::Mythic;
        case RateTier::Legendary: return GJFeatureState::Legendary;
        case RateTier::Epic:      return GJFeatureState::Epic;
        case RateTier::Featured:  return GJFeatureState::Featured;
        default:                  return GJFeatureState::None;
    }
}

// face-only difficulty icon (no name underneath) with the native feature ring.
CCNode* makeFaceBadge(int difficulty, GJFeatureState feature, float faceHeight) {
    auto* face = GJDifficultySprite::create(difficulty, GJDifficultyName::Short);
    if (!face) return nullptr;
    auto const frameName = difficulty < 0
        ? std::string("diffIcon_auto_btn_001.png")
        : fmt::format("diffIcon_{:02d}_btn_001.png", std::clamp(difficulty, 0, 10));
    auto* frame = CCSpriteFrameCache::sharedSpriteFrameCache()->spriteFrameByName(frameName.c_str());
    bool const faceOnly = frame && !frame->isUsingFallback();
    if (faceOnly) face->setDisplayFrame(frame);
    face->updateFeatureState(feature);
    if (faceOnly) {
        // Native feature rings sit +5.5 pt (+11 HD px) above the bare face center to clear the difficulty label.
        constexpr float kCoinLabelOffsetY = -5.5f;
        if (auto* children = face->getChildren()) {
            for (auto* effect : CCArrayExt<CCNode*>(children)) {
                effect->setPositionY(effect->getPositionY() + kCoinLabelOffsetY);
            }
        }
    }
    face->setScale(faceHeight / std::max(1.f, face->getContentHeight()));
    return face;
}

CCSprite* makeIcon(char const* frame, float height) {
    auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(frame);
    if (icon) icon->setScale(height / std::max(1.f, icon->getContentHeight()));
    return icon;
}

CCLabelBMFont* makeFontLabel(std::string const& text, char const* font, float scale,
    ccColor3B color = {255, 255, 255}) {
    auto* label = CCLabelBMFont::create(text.c_str(), font);
    label->setScale(scale);
    label->setColor(color);
    return label;
}

void setNativeButtonEnabled(CCMenuItemSpriteExtra* item, bool enabled, ui::Btn skin) {
    if (!item) return;
    item->setEnabled(enabled);
    ui::setButtonSkin(item, enabled ? skin : ui::Btn::Gray);
    if (auto* sprite = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (sprite->m_label) {
            sprite->m_label->setColor(enabled ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170});
        }
    }
}

std::string formatEditorRole(std::string const& role, bool es) {
    auto const lower = lowercase(role);
    if (lower == "admin") return "Admin";
    if (lower == "mod") return "Mod";
    if (lower == "creator") return es ? "Creador" : "Creator";
    if (role.empty()) return "";
    std::string out = role;
    out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}

void openPlayerProfile(int accountID) {
    if (accountID <= 0) return;
    int ownID = GJAccountManager::get() ? GJAccountManager::get()->m_accountID : 0;
    if (auto* page = ProfilePage::create(accountID, ownID == accountID)) {
        paimon::community::showOnTop(page);
    }
}

} // namespace

CollabCreditsPopup* CollabCreditsPopup::create(
    int levelID,
    std::string const& levelName,
    int creatorAccountID,
    std::string const& creatorName,
    ChangedCallback onChanged
) {
    return create(levelID, levelName, creatorAccountID, creatorName, std::nullopt, std::move(onChanged));
}

CollabCreditsPopup* CollabCreditsPopup::create(
    int levelID,
    std::string const& levelName,
    int creatorAccountID,
    std::string const& creatorName,
    std::optional<CollabLevelInfo> localLevelMeta,
    ChangedCallback onChanged
) {
    auto* ret = new CollabCreditsPopup();
    if (ret->init(levelID, levelName, creatorAccountID, creatorName, std::move(localLevelMeta), std::move(onChanged))) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

CollabCreditsPopup* CollabCreditsPopup::create(GJGameLevel* level, ChangedCallback onChanged) {
    if (!level) return nullptr;
    auto meta = CollabCreditsService::extractLevelMeta(level);
    return create(
        meta.levelID,
        meta.levelName,
        meta.creatorAccountID,
        meta.creatorName,
        meta,
        std::move(onChanged)
    );
}

bool CollabCreditsPopup::init(
    int levelID,
    std::string const& levelName,
    int creatorAccountID,
    std::string const& creatorName,
    std::optional<CollabLevelInfo> localLevelMeta,
    ChangedCallback onChanged
) {
    if (levelID <= 0) return false;
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    m_levelID = levelID;
    m_levelName = levelName.empty() ? fmt::format("Level {}", levelID) : levelName;
    m_creatorAccountID = creatorAccountID;
    m_creatorName = creatorName;
    if (localLevelMeta && localLevelMeta->levelID == levelID) {
        m_localLevelMeta = std::move(localLevelMeta);
        if (m_creatorAccountID <= 0 && m_localLevelMeta->creatorAccountID > 0) {
            m_creatorAccountID = m_localLevelMeta->creatorAccountID;
        }
        if (m_creatorName.empty() && !m_localLevelMeta->creatorName.empty()) {
            m_creatorName = m_localLevelMeta->creatorName;
        }
    }
    m_onChanged = std::move(onChanged);

    this->setID("collab-credits-popup"_spr);
    this->setTitle(tx("Participantes del Collab", "Collab Participants"));
    this->addInfoButton(
        tx("Sistema de Collabs", "Collab System"),
        tx(
            "Aqui aparecen los jugadores que participaron en este nivel.\n\n"
            "<cy>Puntos por rate:</c>\n"
            "Star Rate: <cg>+1</c> | Featured: <cg>+2</c> | Epic: <co>+3</c> | "
            "Legendary: <cp>+4</c> | Mythic: <cb>+5</c>\n\n"
            "El <cy>creador que subio el nivel</c> no suma Collab Points en su propio nivel.\n"
            "Solo <cg>admins, moderadores</c> o el <cy>creador verificado</c> pueden modificar esta lista.",
            "Players who participated in this collab level appear here.\n\n"
            "<cy>Points by rate:</c>\n"
            "Star Rate: <cg>+1</c> | Featured: <cg>+2</c> | Epic: <co>+3</c> | "
            "Legendary: <cp>+4</c> | Mythic: <cb>+5</c>\n\n"
            "The <cy>host who uploaded the level</c> does not earn Collab Points for their own level.\n"
            "Only <cg>admins, moderators</c>, or the <cy>verified level creator</c> can edit this list."
        )
    );

    // summary inset: difficulty face + level/creator on the left, CP + rate tier on the right
    m_summary = CCNode::create();
    m_summary->setAnchorPoint({0.f, 0.f});
    m_summary->setContentSize({kListW, kSummaryH});
    m_summary->setPosition({kLeftX, kSummaryY});
    m_summary->addChild(ui::makeInset({kListW, kSummaryH}, 80), -1);
    m_mainLayer->addChild(m_summary, 2);

    m_summaryContent = CCNode::create();
    m_summary->addChild(m_summaryContent);

    // toolbar (rebuilt only when Editor/Viewer mode switches)
    m_toolbarContainer = CCNode::create();
    m_toolbarContainer->setPosition({0.f, 0.f});
    m_mainLayer->addChild(m_toolbarContainer, 4);

    // list background + scalable native borders
    auto* listBg = CCLayerColor::create(kListColor, kListW, kListH);
    listBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(listBg, 2);

    rebuildList(CCArray::create());

    float const listMidY = kListY + kListH * 0.5f;
    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, listMidY});
        m_mainLayer->addChild(borders, 5);
    }

    m_busyOverlay = CCLayerColor::create({0, 0, 0, 125}, kListW, kListH);
    m_busyOverlay->setPosition({kLeftX, kListY});
    m_busyOverlay->setVisible(false);
    m_mainLayer->addChild(m_busyOverlay, 7);

    m_statusLabel = makeFontLabel("", "bigFont.fnt", 0.4f);
    m_statusLabel->setPosition({kPopupW * 0.5f, listMidY});
    m_mainLayer->addChild(m_statusLabel, 8);

    m_spinner = LoadingSpinner::create(30.f);
    m_spinner->setPosition({kPopupW * 0.5f, listMidY + 10.f});
    m_spinner->setVisible(false);
    m_mainLayer->addChild(m_spinner, 8);

    m_busyLabel = makeFontLabel("", "bigFont.fnt", 0.34f);
    m_busyLabel->setPosition({kPopupW * 0.5f, listMidY - 16.f});
    m_busyLabel->setVisible(false);
    m_mainLayer->addChild(m_busyLabel, 8);

    // footer: participant count on the left, refresh/verify/hint on the right
    m_countLabel = makeFontLabel("", "goldFont.fnt", 0.45f);
    m_countLabel->setAnchorPoint({0.f, 0.5f});
    m_countLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_countLabel, 6);

    m_footerContainer = CCNode::create();
    m_footerContainer->setPosition({0.f, 0.f});
    m_mainLayer->addChild(m_footerContainer, 6);

    renderHeader();
    load(true);

    if (!m_localLevelMeta || m_localLevelMeta->creatorAccountID <= 0) {
        WeakRef<CollabCreditsPopup> selfRef = this;
        m_levelLookupToken = CollabCreditsService::get().lookupLevelInGD(
            m_levelID,
            [selfRef](bool ok, CollabLevelInfo const& freshMeta, std::string const&) {
                auto self = selfRef.lock();
                if (!self) return;
                self->m_levelLookupToken = 0;
                if (!ok || freshMeta.levelID != self->m_levelID) return;
                self->m_localLevelMeta = freshMeta;
                if (self->m_creatorAccountID <= 0 && freshMeta.creatorAccountID > 0) {
                    self->m_creatorAccountID = freshMeta.creatorAccountID;
                }
                if (self->m_creatorName.empty() && !freshMeta.creatorName.empty()) {
                    self->m_creatorName = freshMeta.creatorName;
                }
                self->renderHeader();
                if (self->m_loaded && !self->m_data.canEdit && !self->m_busy) {
                    self->load(true);
                }
            }
        );
    }

    return true;
}

void CollabCreditsPopup::onClose(CCObject* sender) {
    CollabCreditsService::get().cancelGdLookup(m_userLookupToken);
    CollabCreditsService::get().cancelGdLookup(m_levelLookupToken);
    m_userLookupToken = 0;
    m_levelLookupToken = 0;
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_userInput = nullptr;
    m_filterInput = nullptr;
    PaimonPopup::onClose(sender);
}

CollabLevelInfo CollabCreditsPopup::effectiveLevelMeta() const {
    CollabLevelInfo meta;
    if (m_data.exists) {
        meta = m_data.level;
        if (m_localLevelMeta && m_localLevelMeta->levelID == m_levelID) {
            if (meta.levelName.empty()) meta.levelName = m_localLevelMeta->levelName;
            if (meta.creatorName.empty()) meta.creatorName = m_localLevelMeta->creatorName;
            if (meta.creatorAccountID <= 0) meta.creatorAccountID = m_localLevelMeta->creatorAccountID;
            if (meta.difficulty.empty()) meta.difficulty = m_localLevelMeta->difficulty;
            if (meta.partialDiff.empty()) meta.partialDiff = m_localLevelMeta->partialDiff;
            if (meta.stars <= 0 && m_localLevelMeta->stars > 0) {
                meta.stars = m_localLevelMeta->stars;
                meta.platformer = m_localLevelMeta->platformer;
            }
            if (meta.length.empty()) meta.length = m_localLevelMeta->length;
        }
    } else if (m_localLevelMeta && m_localLevelMeta->levelID == m_levelID) {
        meta = *m_localLevelMeta;
    }

    if (meta.levelID <= 0) meta.levelID = m_levelID;
    if (meta.levelName.empty()) meta.levelName = m_levelName;
    if (meta.creatorName.empty()) meta.creatorName = m_creatorName;
    if (meta.creatorAccountID <= 0) meta.creatorAccountID = m_creatorAccountID;
    return meta;
}

void CollabCreditsPopup::setStatus(char const* text, bool loading, ccColor3B color) {
    if (loading) {
        setLoading(true, text);
        return;
    }
    if (m_statusLabel) {
        bool const show = text && text[0] != '\0';
        m_statusLabel->setVisible(show);
        if (show) {
            m_statusLabel->setString(text);
            m_statusLabel->setColor(color);
            m_statusLabel->setScale(0.4f);
            ui::shrinkLabelToFit(m_statusLabel, kListW - 30.f);
        }
    }
}

void CollabCreditsPopup::setLoading(bool loading, char const* message, bool showOnAddBtn) {
    m_busy = loading;
    m_adding = loading && showOnAddBtn;

    if (m_busyOverlay) m_busyOverlay->setVisible(loading);
    if (m_spinner) m_spinner->setVisible(loading);
    if (m_busyLabel) {
        bool const showMsg = loading && message && message[0] != '\0';
        m_busyLabel->setVisible(showMsg);
        if (showMsg) {
            m_busyLabel->setString(message);
            m_busyLabel->setScale(0.34f);
            ui::shrinkLabelToFit(m_busyLabel, kListW - 30.f);
        }
    }
    if (m_statusLabel && loading) {
        m_statusLabel->setVisible(false);
    }
    if (m_addSpinner) {
        m_addSpinner->setVisible(m_adding);
    }
    updateActionButtons();
}

void CollabCreditsPopup::rebuildList(CCArray* rows) {
    if (m_listView) {
        m_listView->removeFromParent();
        m_listView = nullptr;
    }
    m_listView = ListView::create(rows ? rows : CCArray::create(), kRowH, kListW, kListH);
    if (m_listView) {
        m_listView->setPosition({kLeftX, kListY});
        m_mainLayer->addChild(m_listView, 3);
    }
}

void CollabCreditsPopup::load(bool force) {
    setLoading(true, tx("Cargando participantes...", "Loading participants..."));

    WeakRef<CollabCreditsPopup> selfRef = this;
    CollabCreditsService::get().fetchLevelCollabs(
        m_levelID,
        [selfRef](bool ok, LevelCollabResponse const& data, std::string const& error) {
            auto self = selfRef.lock();
            if (!self) return;
            self->setLoading(false);
            if (!ok) {
                self->setStatus(
                    error.empty() ? tx("Error al cargar.", "Failed to load.") : error.c_str(),
                    false,
                    ui::palette::danger
                );
                self->renderToolbar();
                self->renderFooter();
                return;
            }
            self->m_loaded = true;
            self->m_data = data;
            self->render();
        },
        force,
        m_creatorAccountID
    );
}

void CollabCreditsPopup::render() {
    renderHeader();
    renderToolbar();
    renderList();
    renderFooter();

    if (m_onChanged) {
        m_onChanged(static_cast<int>(m_data.participants.size()));
    }
}

void CollabCreditsPopup::renderHeader() {
    if (!m_summaryContent) return;
    m_summaryContent->removeAllChildren();

    bool const es = isSpanish();
    auto const meta = effectiveLevelMeta();
    auto const tier = meta.rateTier;
    int const pts = meta.collabPoints;

    // Right block: CP value + hammer icon on top, rate tier name underneath
    float const rightX = kListW - 10.f;
    std::string const cpText = pts > 0 ? fmt::format("+{} CP", pts) : "0 CP";
    ccColor3B const cpColor = pts > 0 ? kCPColor : kZeroColor;
    GLubyte const cpOpacity = pts > 0 ? 255 : 160;

    auto* cpLbl = makeFontLabel(cpText, "bigFont.fnt", 0.44f, cpColor);
    cpLbl->setOpacity(cpOpacity);
    cpLbl->setAnchorPoint({1.f, 0.5f});
    cpLbl->setPosition({rightX, 25.f});
    m_summaryContent->addChild(cpLbl);

    float topRightLeftX = rightX - cpLbl->getScaledContentSize().width;
    if (auto* hammer = makeIcon("GJ_hammerIcon_001.png", 14.f)) {
        hammer->setColor(cpColor);
        hammer->setOpacity(cpOpacity);
        hammer->setAnchorPoint({1.f, 0.5f});
        hammer->setPosition({topRightLeftX - 4.f, 25.f});
        m_summaryContent->addChild(hammer);
        topRightLeftX -= hammer->getScaledContentSize().width + 4.f;
    }

    auto* tierLbl = makeFontLabel(rateTierName(tier, es), "bigFont.fnt", 0.30f, rateTierColor(tier));
    tierLbl->setAnchorPoint({1.f, 0.5f});
    tierLbl->setPosition({rightX, 11.f});
    m_summaryContent->addChild(tierLbl);

    float const bottomRightLeftX = rightX - tierLbl->getScaledContentSize().width;
    float const rightBlockLeftX = std::min(topRightLeftX, bottomRightLeftX);

    // Left block: native difficulty face + feature aura, level name, creator + stars
    if (auto* face = makeFaceBadge(difficultyValue(meta), featureStateOf(tier), 19.f)) {
        face->setPosition({22.f, kSummaryH * 0.5f});
        m_summaryContent->addChild(face);
    }

    float const textX = 44.f;
    float const leftMaxW = std::max(60.f, rightBlockLeftX - textX - 10.f);

    auto* lvlLbl = makeFontLabel(meta.levelName.c_str(), "bigFont.fnt", 0.46f);
    lvlLbl->setAnchorPoint({0.f, 0.5f});
    lvlLbl->setPosition({textX, 25.f});
    ui::shrinkLabelToFit(lvlLbl, leftMaxW);
    m_summaryContent->addChild(lvlLbl);

    CCNode* starNode = nullptr;
    float starsW = 0.f;
    if (meta.stars > 0) {
        starNode = CCNode::create();
        auto* num = makeFontLabel(std::to_string(meta.stars), "bigFont.fnt", 0.30f);
        num->setAnchorPoint({0.f, 0.5f});
        starNode->addChild(num);
        starsW = num->getScaledContentSize().width + 2.f;
        if (auto* icon = makeIcon(meta.platformer ? "GJ_moonsIcon_001.png" : "GJ_starsIcon_001.png", 9.5f)) {
            icon->setAnchorPoint({0.f, 0.5f});
            icon->setPositionX(starsW);
            starNode->addChild(icon);
            starsW += icon->getScaledContentSize().width;
        }
    }

    if (!meta.creatorName.empty()) {
        auto by = fmt::format("{} {}", es ? "Por" : "By", meta.creatorName);
        auto* creatorLbl = makeFontLabel(by, "goldFont.fnt", 0.38f);
        creatorLbl->setAnchorPoint({0.f, 0.5f});
        creatorLbl->setPosition({textX, 11.f});
        float const creatorMaxW = starNode ? std::max(40.f, leftMaxW - starsW - 8.f) : leftMaxW;
        ui::shrinkLabelToFit(creatorLbl, creatorMaxW);
        m_summaryContent->addChild(creatorLbl);

        if (starNode) {
            starNode->setPosition({textX + creatorLbl->getScaledContentSize().width + 8.f, 11.f});
            m_summaryContent->addChild(starNode);
        }
    } else if (starNode) {
        starNode->setPosition({textX, 11.f});
        m_summaryContent->addChild(starNode);
    } else {
        auto* idLbl = makeFontLabel(fmt::format("ID: {}", meta.levelID), "goldFont.fnt", 0.36f);
        idLbl->setAnchorPoint({0.f, 0.5f});
        idLbl->setPosition({textX, 11.f});
        ui::shrinkLabelToFit(idLbl, leftMaxW);
        m_summaryContent->addChild(idLbl);
    }
}

void CollabCreditsPopup::renderToolbar() {
    if (!m_toolbarContainer) return;

    ToolbarMode const desired = m_data.canEdit ? ToolbarMode::Editor : ToolbarMode::Viewer;
    if (desired == m_toolbarMode) {
        updateActionButtons();
        return;
    }

    paimon::ui::detachGeodeTextInputsRecursive(m_toolbarContainer);
    m_toolbarContainer->removeAllChildren();
    m_toolbarMenu = nullptr;
    m_userInput = nullptr;
    m_filterInput = nullptr;
    m_roleBtn = nullptr;
    m_filterRoleBtn = nullptr;
    m_addBtn = nullptr;
    m_addSpinner = nullptr;
    m_toolbarMode = desired;

    m_toolbarMenu = ui::makeZeroMenu();
    m_toolbarContainer->addChild(m_toolbarMenu, 2);

    if (desired == ToolbarMode::Editor) {
        m_userInput = TextInput::create(
            kUserInputW / kInputScale,
            tx("Usuario GD...", "GD username..."),
            "bigFont.fnt"
        );
        if (m_userInput) {
            m_userInput->setScale(kInputScale);
            m_userInput->setCommonFilter(CommonFilter::Text);
            m_userInput->setMaxCharCount(24);
            m_userInput->setPosition({kLeftX + kUserInputW * 0.5f, kToolbarY});
            WeakRef<CollabCreditsPopup> selfRef = this;
            m_userInput->setEnterCallback([selfRef](std::string const&) {
                if (auto self = selfRef.lock()) self->onAddParticipant();
            });
            m_toolbarContainer->addChild(m_userInput, 1);
        }

        rebuildRoleButton();

        m_addBtn = ui::makeButton(
            tx("Agregar", "Add"),
            [this] { onAddParticipant(); },
            ui::Btn::Green, kAddBtnW, kToolbarBtnScale, "goldFont.fnt"
        );
        m_addBtn->setPosition({kAddBtnX, kToolbarY});
        m_toolbarMenu->addChild(m_addBtn);

        m_addSpinner = LoadingSpinner::create(16.f);
        if (m_addSpinner) {
            m_addSpinner->setPosition({kAddBtnX, kToolbarY});
            m_addSpinner->setVisible(m_adding);
            m_toolbarContainer->addChild(m_addSpinner, 5);
        }

        updateActionButtons();
        return;
    }

    // Viewer mode: search input + search icon + role filter
    m_filterInput = TextInput::create(
        kFilterInputW / kInputScale,
        tx("Buscar jugador...", "Search player..."),
        "bigFont.fnt"
    );
    if (m_filterInput) {
        m_filterInput->setScale(kInputScale);
        m_filterInput->setCommonFilter(CommonFilter::Any);
        m_filterInput->setMaxCharCount(32);
        m_filterInput->setPosition({kLeftX + kFilterInputW * 0.5f, kToolbarY});
        if (!m_filterQuery.empty()) {
            m_filterInput->setString(m_filterQuery);
        }
        m_filterInput->setCallback(paimon::ui::safeTextInputCallback<CollabCreditsPopup>(
            this, &CollabCreditsPopup::onFilterChanged
        ));
        WeakRef<CollabCreditsPopup> selfRef = this;
        m_filterInput->setEnterCallback([selfRef](std::string const&) {
            if (auto self = selfRef.lock()) self->onFilterSubmit();
        });
        m_toolbarContainer->addChild(m_filterInput, 1);
    }

    CCMenuItemSpriteExtra* searchBtn = nullptr;
    if (auto* findSpr = paimon::SpriteHelper::safeCreateWithFrameName("gj_findBtn_001.png")) {
        searchBtn = CCMenuItemExt::createSpriteExtra(findSpr, [this](CCMenuItemSpriteExtra*) {
            onFilterSubmit();
        });
        float const scale = 22.f / std::max(1.f, findSpr->getContentHeight());
        searchBtn->setScale(scale);
        searchBtn->m_baseScale = scale;
    } else {
        searchBtn = ui::makeButton(
            tx("Ir", "Go"),
            [this] { onFilterSubmit(); },
            ui::Btn::Green, kSearchBtnW, kToolbarBtnScale, "goldFont.fnt"
        );
    }
    searchBtn->setPosition({kSearchBtnX, kToolbarY});
    m_toolbarMenu->addChild(searchBtn);

    rebuildFilterRoleButton();
}

void CollabCreditsPopup::rebuildRoleButton() {
    if (!m_toolbarMenu) return;
    if (m_roleBtn) {
        m_roleBtn->removeFromParent();
        m_roleBtn = nullptr;
    }
    auto const& preset = kRoles[m_roleIndex];
    ui::Btn const skin = m_roleIndex == 0 ? ui::Btn::Gray : ui::Btn::Cyan;
    m_roleBtn = ui::makeButton(
        tx(preset.es, preset.en),
        [this] { onCycleRole(); },
        skin, kRoleBtnW, kToolbarBtnScale, "goldFont.fnt"
    );
    m_roleBtn->setPosition({kRoleBtnX, kToolbarY});
    m_toolbarMenu->addChild(m_roleBtn);
}

void CollabCreditsPopup::rebuildFilterRoleButton() {
    if (!m_toolbarMenu) return;
    if (m_filterRoleBtn) {
        m_filterRoleBtn->removeFromParent();
        m_filterRoleBtn = nullptr;
    }
    auto const& opt = kFilterRoles[m_filterRoleIndex];
    ui::Btn const skin = m_filterRoleIndex == 0 ? ui::Btn::Gray : ui::Btn::Cyan;
    m_filterRoleBtn = ui::makeButton(
        tx(opt.es, opt.en),
        [this] { onCycleFilterRole(); },
        skin, kFilterRoleBtnW, kToolbarBtnScale, "goldFont.fnt"
    );
    m_filterRoleBtn->setPosition({kFilterRoleBtnX, kToolbarY});
    m_toolbarMenu->addChild(m_filterRoleBtn);
}

void CollabCreditsPopup::renderList() {
    std::vector<CollabParticipant const*> visible;
    visible.reserve(m_data.participants.size());

    bool const applyFilter = !m_data.canEdit;
    std::string const qLower = applyFilter ? lowercase(trimString(m_filterQuery)) : "";
    std::string const roleKey = applyFilter ? kFilterRoles[m_filterRoleIndex].value : "all";

    for (auto const& p : m_data.participants) {
        if (applyFilter) {
            if (!qLower.empty()) {
                auto const uLower = lowercase(p.username);
                auto const rLower = lowercase(p.role);
                if (uLower.find(qLower) == std::string::npos && rLower.find(qLower) == std::string::npos) {
                    continue;
                }
            }
            if (roleKey != "all") {
                auto const rLower = lowercase(p.role);
                if (roleKey == "host") {
                    if (!p.isHost && rLower != "host") continue;
                } else if (rLower != roleKey) {
                    continue;
                }
            }
        }
        visible.push_back(&p);
    }

    m_shownCount = visible.size();

    if (visible.empty()) {
        rebuildList(CCArray::create());
        char const* msg = nullptr;
        if (!m_data.participants.empty()) {
            msg = tx("No hay participantes con ese filtro.", "No participants match this filter.");
        } else if (m_data.canEdit) {
            msg = tx("Sin participantes aun. Agrega uno arriba.", "No participants yet. Add one above.");
        } else {
            msg = tx("Este nivel no tiene participantes registrados.", "No collab participants registered for this level.");
        }
        setStatus(msg, false);
        return;
    }

    setStatus(nullptr, false);

    float const rightBlock = m_data.canEdit ? 138.f : 114.f;
    float const ptsX = m_data.canEdit ? (kListW - 84.f) : (kListW - 60.f);
    float const viewX = m_data.canEdit ? (kListW - 54.f) : (kListW - 30.f);
    float const textX = 44.f;
    float const textMaxW = kListW - textX - rightBlock;

    auto* rows = CCArray::create();

    for (auto const* ptr : visible) {
        auto const& p = *ptr;
        auto* row = CCNode::create();
        row->setContentSize({kListW, kRowH});

        if (auto* icon = makeIcon("GJ_hammerIcon_001.png", 18.f)) {
            if (p.isHost) {
                icon->setColor(kHostColor);
            } else if (p.earnedPoints > 0) {
                icon->setColor(kCPColor);
            } else {
                icon->setColor(kZeroColor);
                icon->setOpacity(170);
            }
            icon->setPosition({22.f, kRowH * 0.5f});
            row->addChild(icon);
        }

        auto* menu = ui::makeZeroMenu();
        menu->setContentSize(row->getContentSize());
        row->addChild(menu);

        // Line 1: clickable username
        int const accID = p.accountID;
        auto* nameLbl = CCLabelBMFont::create(p.username.c_str(), "bigFont.fnt");
        nameLbl->limitLabelWidth(textMaxW, 0.48f, 0.1f);
        nameLbl->setColor(p.isHost ? kHostColor : ccColor3B{255, 255, 255});
        auto* nameBtn = CCMenuItemExt::createSpriteExtra(nameLbl, [accID](CCMenuItemSpriteExtra*) {
            openPlayerProfile(accID);
        });
        nameBtn->setAnchorPoint({0.f, 0.5f});
        nameBtn->setPosition({textX, 30.f});
        menu->addChild(nameBtn);

        // Line 2: Host / role subtitle
        if (p.isHost && !p.role.empty()) {
            auto* hostLbl = CCLabelBMFont::create("Host", "goldFont.fnt");
            hostLbl->limitLabelWidth(textMaxW * 0.45f, 0.40f, 0.1f);
            hostLbl->setAnchorPoint({0.f, 0.5f});
            hostLbl->setPosition({textX, 14.5f});
            row->addChild(hostLbl);

            float const hostRight = textX + hostLbl->getScaledContentSize().width + 6.f;
            auto* roleLbl = CCLabelBMFont::create(p.role.c_str(), "bigFont.fnt");
            roleLbl->limitLabelWidth(std::max(20.f, textX + textMaxW - hostRight), 0.28f, 0.1f);
            roleLbl->setOpacity(195);
            roleLbl->setAnchorPoint({0.f, 0.5f});
            roleLbl->setPosition({hostRight, 14.5f});
            row->addChild(roleLbl);
        } else if (p.isHost) {
            auto* hostLbl = CCLabelBMFont::create(tx("Host del nivel", "Level Host"), "goldFont.fnt");
            hostLbl->limitLabelWidth(textMaxW, 0.40f, 0.1f);
            hostLbl->setAnchorPoint({0.f, 0.5f});
            hostLbl->setPosition({textX, 14.5f});
            row->addChild(hostLbl);
        } else if (!p.role.empty()) {
            auto* roleLbl = CCLabelBMFont::create(p.role.c_str(), "goldFont.fnt");
            roleLbl->limitLabelWidth(textMaxW, 0.40f, 0.1f);
            roleLbl->setAnchorPoint({0.f, 0.5f});
            roleLbl->setPosition({textX, 14.5f});
            row->addChild(roleLbl);
        } else {
            auto* partLbl = CCLabelBMFont::create(tx("Participante", "Participant"), "bigFont.fnt");
            partLbl->limitLabelWidth(textMaxW, 0.28f, 0.1f);
            partLbl->setOpacity(175);
            partLbl->setAnchorPoint({0.f, 0.5f});
            partLbl->setPosition({textX, 14.5f});
            row->addChild(partLbl);
        }

        // Right block: CP / Host badge, View button, optional trash button
        CCLabelBMFont* cpLbl = nullptr;
        if (p.isHost) {
            cpLbl = makeFontLabel("Host", "goldFont.fnt", 0.50f, kHostColor);
        } else if (p.earnedPoints > 0) {
            cpLbl = makeFontLabel(fmt::format("+{} CP", p.earnedPoints), "bigFont.fnt", 0.38f, kCPColor);
        } else {
            cpLbl = makeFontLabel("0 CP", "bigFont.fnt", 0.38f, kZeroColor);
            cpLbl->setOpacity(160);
        }
        cpLbl->setAnchorPoint({1.f, 0.5f});
        cpLbl->setPosition({ptsX, kRowH * 0.5f});
        row->addChild(cpLbl);

        auto* viewBtn = ui::makeButton(
            tx("Ver", "View"),
            [accID] { openPlayerProfile(accID); },
            ui::Btn::Green, 48.f, 0.65f, "bigFont.fnt"
        );
        viewBtn->setPosition({viewX, kRowH * 0.5f});
        menu->addChild(viewBtn);

        if (m_data.canEdit) {
            auto* delSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_trashBtn_001.png");
            if (!delSpr) delSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_deleteIcon_001.png");
            if (delSpr) {
                std::string uname = p.username;
                auto* delBtn = CCMenuItemExt::createSpriteExtra(
                    delSpr,
                    [this, accID, uname](CCMenuItemSpriteExtra*) {
                        onRemoveParticipant(accID, uname);
                    }
                );
                float const scale = 20.f / std::max(1.f, delSpr->getContentHeight());
                delBtn->setScale(scale);
                delBtn->m_baseScale = scale;
                delBtn->setPosition({kListW - 16.f, kRowH * 0.5f});
                menu->addChild(delBtn);
            }
        }

        rows->addObject(row);
    }

    rebuildList(rows);
}

void CollabCreditsPopup::renderFooter() {
    if (!m_footerContainer) return;
    m_footerContainer->removeAllChildren();
    m_refreshBtn = nullptr;

    bool const es = isSpanish();
    float rightReservedW = 0.f;

    if (m_data.canEdit) {
        auto* menu = ui::makeZeroMenu();
        m_footerContainer->addChild(menu, 2);

        m_refreshBtn = ui::makeButton(
            tx("Actualizar", "Refresh"),
            [this] { onRefreshMeta(); },
            ui::Btn::Green, 0.f, 0.65f, "goldFont.fnt"
        );
        float const btnW = m_refreshBtn->getScaledContentSize().width;
        m_refreshBtn->setPosition({kLeftX + kListW - btnW * 0.5f, kFooterY});
        menu->addChild(m_refreshBtn);
        rightReservedW = btnW + 10.f;
    } else {
        auto identity = community::currentIdentity();
        bool const isLocalCreator = identity && m_creatorAccountID > 0 && identity->accountID == m_creatorAccountID;
        bool const isLocalMod = paimon::modauth::isVerified(false);
        if ((isLocalCreator || isLocalMod) && !community::hasAccountProof()) {
            auto* menu = ui::makeZeroMenu();
            m_footerContainer->addChild(menu, 2);

            auto* verifyBtn = ui::makeButton(
                tx("Verificar cuenta", "Verify account"),
                [] { community::promptVerification(); },
                ui::Btn::Cyan, 0.f, 0.65f, "goldFont.fnt"
            );
            float const btnW = verifyBtn->getScaledContentSize().width;
            verifyBtn->setPosition({kLeftX + kListW - btnW * 0.5f, kFooterY});
            menu->addChild(verifyBtn);
            rightReservedW = btnW + 10.f;
        } else {
            auto* hint = ui::makeLabel(
                tx("Solo admins, mods o creador editan", "Only admins, mods, or creator can edit"),
                215.f, 0.28f, ui::palette::muted
            );
            hint->setOpacity(180);
            hint->setAnchorPoint({1.f, 0.5f});
            hint->setPosition({kLeftX + kListW - 2.f, kFooterY});
            m_footerContainer->addChild(hint);
            rightReservedW = hint->getScaledContentSize().width + 12.f;
        }
    }

    if (m_countLabel) {
        if (!m_loaded) {
            m_countLabel->setString("");
        } else {
            size_t const total = m_data.participants.size();
            std::string cnt;
            if (!m_data.canEdit && m_shownCount != total) {
                cnt = es
                    ? fmt::format("{} de {} participantes", m_shownCount, total)
                    : fmt::format("{} of {} participants", m_shownCount, total);
            } else {
                cnt = es
                    ? fmt::format("{} participante{}", total, total == 1 ? "" : "s")
                    : fmt::format("{} participant{}", total, total == 1 ? "" : "s");
            }
            if (m_data.canEdit && !m_data.editorRole.empty()) {
                cnt += fmt::format(" - {}", formatEditorRole(m_data.editorRole, es));
            }
            m_countLabel->setString(cnt.c_str());
            m_countLabel->setScale(0.45f);
            ui::shrinkLabelToFit(m_countLabel, std::max(60.f, kListW - rightReservedW - 4.f));
        }
    }

    updateActionButtons();
}

void CollabCreditsPopup::updateActionButtons() {
    setNativeButtonEnabled(m_addBtn, !m_busy, ui::Btn::Green);
    if (m_addBtn) {
        if (auto* sprite = typeinfo_cast<ButtonSprite*>(m_addBtn->getNormalImage())) {
            if (sprite->m_label) {
                sprite->m_label->setOpacity(m_adding ? 0 : 255);
            }
        }
    }
    if (m_roleBtn) {
        setNativeButtonEnabled(m_roleBtn, !m_busy, m_roleIndex == 0 ? ui::Btn::Gray : ui::Btn::Cyan);
    }
    if (m_userInput) {
        m_userInput->setEnabled(!m_busy);
    }
    setNativeButtonEnabled(m_refreshBtn, !m_busy && m_data.exists, ui::Btn::Green);
}

void CollabCreditsPopup::onCycleRole() {
    constexpr int kRoleCount = static_cast<int>(sizeof(kRoles) / sizeof(kRoles[0]));
    m_roleIndex = (m_roleIndex + 1) % kRoleCount;
    WeakRef<CollabCreditsPopup> selfRef = this;
    Loader::get()->queueInMainThread([selfRef] {
        if (auto self = selfRef.lock()) self->rebuildRoleButton();
    });
}

void CollabCreditsPopup::onCycleFilterRole() {
    constexpr int kCount = static_cast<int>(sizeof(kFilterRoles) / sizeof(kFilterRoles[0]));
    m_filterRoleIndex = (m_filterRoleIndex + 1) % kCount;
    WeakRef<CollabCreditsPopup> selfRef = this;
    Loader::get()->queueInMainThread([selfRef] {
        if (auto self = selfRef.lock()) self->rebuildFilterRoleButton();
    });
    renderList();
    renderFooter();
}

void CollabCreditsPopup::onFilterChanged(std::string const& text) {
    m_filterQuery = trimString(text);
    renderList();
    renderFooter();
}

void CollabCreditsPopup::onFilterSubmit() {
    if (m_filterInput) {
        m_filterQuery = trimString(m_filterInput->getString());
    }
    renderList();
    renderFooter();
}

void CollabCreditsPopup::onAddParticipant() {
    if (m_busy || !m_userInput) return;
    std::string username = trimString(m_userInput->getString());
    if (username.empty()) {
        PaimonNotify::show(tx("Escribe un nombre de usuario de GD.", "Enter a GD username."), NotificationIcon::Warning);
        return;
    }

    m_userInput->unfocus();
    setLoading(true, tx("Buscando usuario en GD...", "Searching GD for user..."), true);
    std::string role = kRoles[m_roleIndex].value;

    auto submitAdd = [](Ref<CollabCreditsPopup> const& self, ResolvedGdUser const& gdUser, std::string const& selectedRole) {
        self->setLoading(true, tx("Guardando participante...", "Saving participant..."), true);
        WeakRef<CollabCreditsPopup> innerRef = self.data();
        CollabCreditsService::get().addParticipant(
            self->m_levelID,
            gdUser.accountID,
            gdUser.username,
            selectedRole,
            self->m_localLevelMeta,
            [innerRef](bool ok, LevelCollabResponse const& data, std::string const& error) {
                auto popup = innerRef.lock();
                if (!popup) return;
                popup->setLoading(false);
                if (!ok) {
                    if (popup->m_loaded && popup->m_shownCount == 0) popup->renderList();
                    PaimonNotify::show(error, NotificationIcon::Error);
                    return;
                }
                if (popup->m_userInput) popup->m_userInput->setString("");
                popup->m_data = data;
                popup->m_loaded = true;
                popup->render();
                PaimonNotify::show(tx("Participante guardado.", "Participant saved."), NotificationIcon::Success);
            }
        );
    };

    CollabCreditsService::get().cancelGdLookup(m_userLookupToken);
    CollabCreditsService::get().cancelGdLookup(m_levelLookupToken);
    m_userLookupToken = 0;
    m_levelLookupToken = 0;

    WeakRef<CollabCreditsPopup> selfRef = this;
    m_userLookupToken = CollabCreditsService::get().lookupUserInGD(
        username,
        [selfRef, role, submitAdd](bool ok, ResolvedGdUser const& gdUser, std::string const& error) {
            auto self = selfRef.lock();
            if (!self) return;
            self->m_userLookupToken = 0;
            if (!ok) {
                self->setLoading(false);
                if (self->m_loaded && self->m_shownCount == 0) self->renderList();
                PaimonNotify::show(error, NotificationIcon::Error);
                return;
            }

            bool const haveLevelMeta = self->m_data.exists
                || (self->m_localLevelMeta
                    && self->m_localLevelMeta->levelID == self->m_levelID
                    && (self->m_localLevelMeta->creatorAccountID > 0
                        || self->m_data.editorRole == "admin"
                        || self->m_data.editorRole == "mod"));
            if (haveLevelMeta) {
                submitAdd(self, gdUser, role);
                return;
            }

            self->setLoading(true, tx("Obteniendo nivel en GD...", "Fetching level from GD..."), true);
            CollabCreditsService::get().cancelGdLookup(self->m_levelLookupToken);
            self->m_levelLookupToken = CollabCreditsService::get().lookupLevelInGD(
                self->m_levelID,
                [selfRef, gdUser, role, submitAdd](bool levelOk, CollabLevelInfo const& freshMeta, std::string const&) {
                    auto popup = selfRef.lock();
                    if (!popup) return;
                    popup->m_levelLookupToken = 0;
                    if (levelOk && freshMeta.levelID == popup->m_levelID) {
                        popup->m_localLevelMeta = freshMeta;
                        if (popup->m_creatorAccountID <= 0 && freshMeta.creatorAccountID > 0) {
                            popup->m_creatorAccountID = freshMeta.creatorAccountID;
                        }
                        if (popup->m_creatorName.empty() && !freshMeta.creatorName.empty()) {
                            popup->m_creatorName = freshMeta.creatorName;
                        }
                    }
                    submitAdd(popup, gdUser, role);
                }
            );
        }
    );
}

void CollabCreditsPopup::onRemoveParticipant(int accountID, std::string const& username) {
    if (m_busy) return;
    setLoading(true, tx("Eliminando participante...", "Removing participant..."));

    WeakRef<CollabCreditsPopup> selfRef = this;
    CollabCreditsService::get().removeParticipant(
        m_levelID,
        accountID,
        username,
        m_localLevelMeta,
        [selfRef](bool ok, LevelCollabResponse const& data, std::string const& error) {
            auto self = selfRef.lock();
            if (!self) return;
            self->setLoading(false);
            if (!ok) {
                if (self->m_loaded && self->m_shownCount == 0) self->renderList();
                PaimonNotify::show(error, NotificationIcon::Error);
                return;
            }
            self->m_data = data;
            self->render();
            PaimonNotify::show(tx("Participante eliminado.", "Participant removed."), NotificationIcon::Info);
        }
    );
}

void CollabCreditsPopup::onRefreshMeta() {
    if (m_busy) return;
    setLoading(true, tx("Actualizando desde GD...", "Refreshing from GD..."));

    CollabCreditsService::get().cancelGdLookup(m_levelLookupToken);
    m_levelLookupToken = 0;

    WeakRef<CollabCreditsPopup> selfRef = this;
    m_levelLookupToken = CollabCreditsService::get().lookupLevelInGD(
        m_levelID,
        [selfRef](bool levelOk, CollabLevelInfo const& freshMeta, std::string const&) {
            auto self = selfRef.lock();
            if (!self) return;
            self->m_levelLookupToken = 0;
            if (levelOk && freshMeta.levelID == self->m_levelID) {
                self->m_localLevelMeta = freshMeta;
                if (self->m_creatorAccountID <= 0 && freshMeta.creatorAccountID > 0) {
                    self->m_creatorAccountID = freshMeta.creatorAccountID;
                }
                if (self->m_creatorName.empty() && !freshMeta.creatorName.empty()) {
                    self->m_creatorName = freshMeta.creatorName;
                }
            }
            self->setLoading(true, tx("Guardando estadisticas...", "Saving level stats..."));
            CollabCreditsService::get().refreshLevelMeta(
                self->m_levelID,
                self->m_localLevelMeta,
                [selfRef](bool ok, LevelCollabResponse const& data, std::string const& error) {
                    auto popup = selfRef.lock();
                    if (!popup) return;
                    popup->setLoading(false);
                    if (!ok) {
                        if (popup->m_loaded && popup->m_shownCount == 0) popup->renderList();
                        PaimonNotify::show(error, NotificationIcon::Error);
                        return;
                    }
                    popup->m_data = data;
                    popup->render();
                    PaimonNotify::show(tx("Rate y estadisticas actualizadas.", "Rate and stats refreshed."), NotificationIcon::Success);
                }
            );
        },
        true
    );
}

} // namespace paimon::collabs
