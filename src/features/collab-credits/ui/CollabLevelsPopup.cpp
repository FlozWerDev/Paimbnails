#include "CollabLevelsPopup.hpp"

#include "../services/CollabCreditsService.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GJDifficultySprite.hpp>
#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/GameToolbox.hpp>
#include <Geode/binding/LevelBrowserLayer.hpp>
#include <Geode/ui/General.hpp>
#include <Geode/ui/ListView.hpp>

#include <algorithm>
#include <cctype>

using namespace geode::prelude;

namespace paimon::collabs {

namespace {

namespace ui = paimon::ui;
using community::tx;

// Layout follows GD's InfoLayer: brown GJ_square01 window, dark summary inset,
// and a ListView framed by Geode's scalable ListBorders (matching native cell colors).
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
constexpr int kPageSize = 25;

// Toolbar spans [kLeftX, kLeftX + kListW] flush left-to-right:
// searchInput (132) + 5 + searchBtn (21) + 8 + sortBtn (108) + 6 + tierBtn (104) = 384
constexpr float kSearchInputScale = 0.75f;
constexpr float kSearchInputW = 132.f;
constexpr float kSearchBtnW = 21.f;
constexpr float kSortBtnW = 108.f;
constexpr float kTierBtnW = 104.f;
constexpr float kToolbarBtnScale = 0.70f;
constexpr float kSortBtnX = kLeftX + kSearchInputW + 5.f + kSearchBtnW + 8.f + kSortBtnW * 0.5f;
constexpr float kTierBtnX = kLeftX + kListW - kTierBtnW * 0.5f;

constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor3B kCPColor{95, 230, 255}; // matches the profile CP stat
constexpr ccColor3B kHostColor{255, 175, 75};
constexpr ccColor3B kZeroColor{255, 230, 200};

struct SortOption {
    char const* key;
    char const* es;
    char const* en;
};

constexpr SortOption kSorts[] = {
    {"rate",      "Orden: Rate",       "Sort: Rate"},
    {"likes",     "Orden: Likes",      "Sort: Likes"},
    {"recent",    "Orden: Reciente",   "Sort: Recent"},
    {"downloads", "Orden: Descargas",  "Sort: Downloads"},
    {"stars",     "Orden: Estrellas",  "Sort: Stars"},
    {"points",    "Orden: Mis CP",     "Sort: Earned CP"},
    {"name",      "Orden: Nombre A-Z", "Sort: Name A-Z"},
    {"oldest",    "Orden: Antiguo",    "Sort: Oldest"},
};

struct TierFilter {
    char const* key;
    char const* es;
    char const* en;
};

constexpr TierFilter kTiers[] = {
    {"all",       "Rate: Todos",     "Rate: All"},
    {"rated",     "Rate: Rateados",  "Rate: Rated"},
    {"mythic",    "Rate: Mythic",    "Rate: Mythic"},
    {"legendary", "Rate: Legendary", "Rate: Legendary"},
    {"epic",      "Rate: Epic",      "Rate: Epic"},
    {"featured",  "Rate: Featured",  "Rate: Featured"},
    {"star",      "Rate: Star",      "Rate: Star"},
    {"unrated",   "Rate: Sin rate",  "Rate: Unrated"},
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

std::string shortCount(int value) {
    return std::string(GameToolbox::pointsToString(value));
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
// the returned node is centered and its face measures `faceHeight`.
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

// icon + number, left-aligned at x like LevelCell's stat row. returns the next free x.
float addStat(CCNode* parent, char const* frame, std::string const& text, float x, float y) {
    if (auto* icon = makeIcon(frame, 11.f)) {
        icon->setAnchorPoint({0.f, 0.5f});
        icon->setPosition({x, y});
        parent->addChild(icon);
        x += icon->getScaledContentSize().width + 3.f;
    }
    auto* label = makeFontLabel(text, "bigFont.fnt", 0.32f);
    label->setAnchorPoint({0.f, 0.5f});
    label->setPosition({x, y});
    parent->addChild(label);
    return x + label->getScaledContentSize().width + 10.f;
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

} // namespace

CollabLevelsPopup* CollabLevelsPopup::create(int accountID, std::string const& username) {
    auto* ret = new CollabLevelsPopup();
    if (ret->init(accountID, username)) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool CollabLevelsPopup::init(int accountID, std::string const& username) {
    if (accountID <= 0) return false;
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    m_accountID = accountID;
    m_username = username;

    this->setID("collab-levels-popup"_spr);
    std::string title = m_username.empty()
        ? std::string(tx("Niveles Collab", "Collab Levels"))
        : fmt::format("{} - Collabs", m_username);
    this->setTitle(title.c_str());
    this->addInfoButton(
        tx("Collab Points", "Collab Points"),
        tx(
            "Lista global de niveles donde participo este jugador.\n\n"
            "<cy>Puntos por nivel rateado:</c>\n"
            "Star Rate: <cg>1</c> | Featured: <cg>2</c> | Epic: <co>3</c> | "
            "Legendary: <cp>4</c> | Mythic: <cb>5</c>\n\n"
            "Los niveles subidos por el propio jugador aparecen marcados como <cy>Host</c> y no suman Collab Points.",
            "Global list of collab levels this player participated in.\n\n"
            "<cy>Points per rated level:</c>\n"
            "Star Rate: <cg>1</c> | Featured: <cg>2</c> | Epic: <co>3</c> | "
            "Legendary: <cp>4</c> | Mythic: <cb>5</c>\n\n"
            "Levels uploaded by the player themselves are tagged <cy>Host</c> and do not add Collab Points."
        )
    );

    // summary: total CP on the left, one native rate icon per tier on the right
    m_summary = CCNode::create();
    m_summary->setAnchorPoint({0.f, 0.f});
    m_summary->setContentSize({kListW, kSummaryH});
    m_summary->setPosition({kLeftX, kSummaryY});
    m_summary->addChild(ui::makeInset({kListW, kSummaryH}, 80), -1);
    m_mainLayer->addChild(m_summary, 2);

    if (auto* icon = makeIcon("GJ_hammerIcon_001.png", 18.f)) {
        icon->setColor(kCPColor);
        icon->setPosition({17.f, kSummaryH * 0.5f});
        m_summary->addChild(icon);
    }

    m_pointsLabel = makeFontLabel("-", "bigFont.fnt", 0.5f, kCPColor);
    m_pointsLabel->setAnchorPoint({0.f, 0.5f});
    m_pointsLabel->setPosition({31.f, 25.f});
    m_summary->addChild(m_pointsLabel);

    m_captionLabel = makeFontLabel("Collab Points", "goldFont.fnt", 0.38f);
    m_captionLabel->setAnchorPoint({0.f, 0.5f});
    m_captionLabel->setPosition({31.f, 11.f});
    m_summary->addChild(m_captionLabel);

    m_tierChips = CCNode::create();
    m_summary->addChild(m_tierChips);

    // toolbar: search, sort and rate filter
    m_toolbarMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(m_toolbarMenu, 6);

    m_searchInput = TextInput::create(kSearchInputW / kSearchInputScale, tx("Buscar nivel...", "Search level..."), "bigFont.fnt");
    if (m_searchInput) {
        m_searchInput->setScale(kSearchInputScale);
        m_searchInput->setCommonFilter(CommonFilter::Any);
        m_searchInput->setMaxCharCount(40);
        m_searchInput->setPosition({kLeftX + kSearchInputW * 0.5f, kToolbarY});
        m_searchInput->setEnterCallback([this](std::string const&) { onSearchSubmit(); });
        m_mainLayer->addChild(m_searchInput, 4);
    }

    CCMenuItemSpriteExtra* searchBtn = nullptr;
    if (auto* findSpr = paimon::SpriteHelper::safeCreateWithFrameName("gj_findBtn_001.png")) {
        searchBtn = CCMenuItemExt::createSpriteExtra(findSpr, [this](CCMenuItemSpriteExtra*) { onSearchSubmit(); });
        float const scale = 22.f / std::max(1.f, findSpr->getContentHeight());
        searchBtn->setScale(scale);
        searchBtn->m_baseScale = scale;
    } else {
        searchBtn = ui::makeButton(tx("Ir", "Go"), [this] { onSearchSubmit(); }, ui::Btn::Green, kSearchBtnW, kToolbarBtnScale, "goldFont.fnt");
    }
    searchBtn->setPosition({kLeftX + kSearchInputW + 5.f + kSearchBtnW * 0.5f, kToolbarY});
    m_toolbarMenu->addChild(searchBtn);

    rebuildSortButton();
    rebuildTierButton();

    // list background + scalable native borders (GJCommentListLayer only fits 346pt width)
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

    m_statusLabel = makeFontLabel("", "bigFont.fnt", 0.4f);
    m_statusLabel->setPosition({kPopupW * 0.5f, listMidY});
    m_mainLayer->addChild(m_statusLabel, 8);

    m_spinner = LoadingSpinner::create(30.f);
    m_spinner->setPosition({kPopupW * 0.5f, listMidY});
    m_mainLayer->addChild(m_spinner, 8);

    // page arrows beside the list, like GD's level browser
    auto* footerMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(footerMenu, 6);

    float const arrowX = (8.f + kLeftX - 4.f) * 0.5f;
    m_prevBtn = ui::makeFrameButton("GJ_arrow_03_001.png", 0.5f, [this] {
        if (m_offset <= 0 || m_busy) return;
        m_offset = std::max(0, m_offset - kPageSize);
        load();
    });
    m_prevBtn->setPosition({arrowX, listMidY});
    footerMenu->addChild(m_prevBtn);

    m_nextBtn = ui::makeFrameButton("GJ_arrow_03_001.png", 0.5f, [this] {
        if (!m_data.hasMore || m_busy) return;
        m_offset += kPageSize;
        load();
    });
    if (auto* spr = typeinfo_cast<CCSprite*>(m_nextBtn->getNormalImage())) spr->setFlipX(true);
    m_nextBtn->setPosition({kPopupW - arrowX, listMidY});
    footerMenu->addChild(m_nextBtn);

    m_pageLabel = makeFontLabel("", "goldFont.fnt", 0.45f);
    m_pageLabel->setAnchorPoint({0.f, 0.5f});
    m_pageLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_pageLabel, 6);

    m_openAllBtn = ui::makeButton(tx("Abrir en GD", "Open in GD"), [this] { onOpenAllInGD(); },
        ui::Btn::Green, 0.f, 0.65f, "goldFont.fnt");
    m_openAllBtn->setPosition({
        kLeftX + kListW - m_openAllBtn->getScaledContentSize().width * 0.5f, kFooterY
    });
    footerMenu->addChild(m_openAllBtn);

    m_prevBtn->setVisible(false);
    m_nextBtn->setVisible(false);
    setNativeButtonEnabled(m_openAllBtn, false, ui::Btn::Green);

    load();
    return true;
}

void CollabLevelsPopup::onClose(CCObject* sender) {
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    PaimonPopup::onClose(sender);
}

void CollabLevelsPopup::setStatus(char const* text, bool loading) {
    if (m_spinner) m_spinner->setVisible(loading);
    if (m_statusLabel) {
        bool const show = !loading && text && text[0] != '\0';
        m_statusLabel->setVisible(show);
        if (show) {
            m_statusLabel->setString(text);
            m_statusLabel->setScale(0.4f);
            ui::shrinkLabelToFit(m_statusLabel, kListW - 30.f);
        }
    }
}

void CollabLevelsPopup::rebuildSortButton() {
    if (m_sortBtn) m_sortBtn->removeFromParent();
    auto const& opt = kSorts[m_sortIndex];
    m_sortBtn = ui::makeButton(tx(opt.es, opt.en), [this] { onCycleSort(); },
        ui::Btn::Gray, kSortBtnW, kToolbarBtnScale, "goldFont.fnt");
    m_sortBtn->setPosition({kSortBtnX, kToolbarY});
    m_toolbarMenu->addChild(m_sortBtn);
}

void CollabLevelsPopup::rebuildTierButton() {
    if (m_tierBtn) m_tierBtn->removeFromParent();
    auto const& opt = kTiers[m_tierIndex];
    // cyan while a rate filter is active, gray for "all"
    ui::Btn const skin = m_tierIndex == 0 ? ui::Btn::Gray : ui::Btn::Cyan;
    m_tierBtn = ui::makeButton(tx(opt.es, opt.en), [this] { onCycleTier(); },
        skin, kTierBtnW, kToolbarBtnScale, "goldFont.fnt");
    m_tierBtn->setPosition({kTierBtnX, kToolbarY});
    m_toolbarMenu->addChild(m_tierBtn);
}

void CollabLevelsPopup::rebuildList(CCArray* rows) {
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

void CollabLevelsPopup::load() {
    m_busy = true;
    setStatus(nullptr, true);

    std::string const sortKey = kSorts[m_sortIndex].key;
    std::string const tierKey = kTiers[m_tierIndex].key;

    WeakRef<CollabLevelsPopup> selfRef = this;
    CollabCreditsService::get().fetchUserLevels(
        m_accountID,
        sortKey,
        tierKey,
        m_query,
        true,
        m_offset,
        kPageSize,
        [selfRef](bool ok, UserCollabListResponse const& data, std::string const& error) {
            auto self = selfRef.lock();
            if (!self) return;
            self->m_busy = false;
            if (!ok) {
                self->setStatus(error.empty() ? tx("Error al cargar.", "Failed to load.") : error.c_str(), false);
                if (self->m_statusLabel) self->m_statusLabel->setColor(ui::palette::danger);
                return;
            }
            self->m_data = data;
            self->renderHeader();
            self->renderList();
            self->renderPagination();
        }
    );
}

void CollabLevelsPopup::renderHeader() {
    auto const& s = m_data.summary;
    bool const es = isSpanish();

    // tier chips, laid out right to left from the inset's right edge
    float x = kListW - 10.f;
    float const midY = kSummaryH * 0.5f;
    if (m_tierChips) {
        m_tierChips->removeAllChildren();
        struct Chip { RateTier tier; int count; };
        auto const& t = s.tiers;
        Chip const chips[] = {
            {RateTier::Unrated, t.unrated}, {RateTier::Star, t.star}, {RateTier::Featured, t.featured},
            {RateTier::Epic, t.epic}, {RateTier::Legendary, t.legendary}, {RateTier::Mythic, t.mythic},
        };
        for (auto const& chip : chips) {
            auto* count = makeFontLabel(shortCount(chip.count), "bigFont.fnt", 0.36f);
            count->setAnchorPoint({1.f, 0.5f});
            count->setPosition({x, midY});
            if (chip.count == 0) count->setOpacity(150);
            m_tierChips->addChild(count);
            x -= count->getScaledContentSize().width + 3.f;

            CCNode* badge = nullptr;
            float pad = 0.f;
            if (chip.tier == RateTier::Star) {
                badge = makeIcon("GJ_starsIcon_001.png", 13.f);
            } else {
                badge = makeFaceBadge(0, featureStateOf(chip.tier), 14.f);
                // per-tier padding matches each native flame/ring overhang
                switch (chip.tier) {
                    case RateTier::Mythic:    pad = 5.5f; break;
                    case RateTier::Legendary: pad = 4.0f; break;
                    case RateTier::Epic:      pad = 3.5f; break;
                    case RateTier::Featured:  pad = 2.0f; break;
                    default:                  pad = 0.f;  break;
                }
            }
            if (badge) {
                float const w = badge->getScaledContentSize().width;
                badge->setPosition({x - pad - w * 0.5f, midY});
                m_tierChips->addChild(badge);
                x -= w + pad * 2.f;
            }
            x -= 8.f;
        }
    }

    float const leftMaxW = std::max(40.f, x - 31.f);
    if (m_pointsLabel) {
        m_pointsLabel->setString(shortCount(s.collabPoints).c_str());
        m_pointsLabel->setScale(0.5f);
        ui::shrinkLabelToFit(m_pointsLabel, leftMaxW);
    }
    if (m_captionLabel) {
        std::string caption = s.totalCollabs == 1
            ? fmt::format("Collab Points - 1 {}", es ? "nivel" : "level")
            : fmt::format("Collab Points - {} {}", s.totalCollabs, es ? "niveles" : "levels");
        m_captionLabel->setString(caption.c_str());
        m_captionLabel->setScale(0.38f);
        ui::shrinkLabelToFit(m_captionLabel, leftMaxW);
    }
}

void CollabLevelsPopup::renderList() {
    if (m_data.levels.empty()) {
        rebuildList(CCArray::create());
        setStatus(
            m_query.empty() && m_tierIndex == 0
                ? tx("Este jugador aun no participa en ningun collab registrado.", "This player has no registered collab levels yet.")
                : tx("No hay niveles con ese filtro.", "No levels match this filter."),
            false
        );
        if (m_statusLabel) m_statusLabel->setColor({255, 255, 255});
        return;
    }
    setStatus(nullptr, false);

    bool const es = isSpanish();
    float const rightBlock = 114.f;
    auto* rows = CCArray::create();

    for (auto const& lvl : m_data.levels) {
        auto* row = CCNode::create();
        row->setContentSize({kListW, kRowH});

        // difficulty face with its rate ring, stars underneath (compact LevelCell)
        float const faceX = 26.f;
        float const faceY = lvl.stars > 0 ? 29.f : kRowH * 0.5f;
        if (auto* face = makeFaceBadge(difficultyValue(lvl), featureStateOf(lvl.rateTier), 19.f)) {
            face->setPosition({faceX, faceY});
            row->addChild(face);
        }
        if (lvl.stars > 0) {
            auto* starNode = CCNode::create();
            auto* num = makeFontLabel(std::to_string(lvl.stars), "bigFont.fnt", 0.29f);
            num->setAnchorPoint({0.f, 0.5f});
            starNode->addChild(num);
            float w = num->getScaledContentSize().width + 2.f;
            if (auto* icon = makeIcon(lvl.platformer ? "GJ_moonsIcon_001.png" : "GJ_starsIcon_001.png", 8.5f)) {
                icon->setAnchorPoint({0.f, 0.5f});
                icon->setPositionX(w);
                starNode->addChild(icon);
                w += icon->getScaledContentSize().width;
            }
            starNode->setPosition({faceX - w * 0.5f, 8.f});
            row->addChild(starNode);
        }

        float const textX = 50.f;
        float const textMaxW = kListW - textX - rightBlock;

        auto* name = CCLabelBMFont::create(lvl.levelName.c_str(), "bigFont.fnt");
        name->limitLabelWidth(textMaxW, 0.48f, 0.1f);
        name->setAnchorPoint({0.f, 0.5f});
        name->setPosition({textX, 36.f});
        row->addChild(name);

        float creatorRight = textX;
        if (!lvl.creatorName.empty()) {
            auto by = fmt::format("{} {}", es ? "Por" : "By", lvl.creatorName);
            auto* creator = CCLabelBMFont::create(by.c_str(), "goldFont.fnt");
            creator->limitLabelWidth(textMaxW * 0.6f, 0.4f, 0.1f);
            creator->setAnchorPoint({0.f, 0.5f});
            creator->setPosition({textX, 22.5f});
            row->addChild(creator);
            creatorRight = textX + creator->getScaledContentSize().width + 6.f;
        }
        if (!lvl.role.empty()) {
            auto* role = CCLabelBMFont::create(lvl.role.c_str(), "bigFont.fnt");
            role->limitLabelWidth(std::max(20.f, textX + textMaxW - creatorRight), 0.28f, 0.1f);
            role->setOpacity(190);
            role->setAnchorPoint({0.f, 0.5f});
            role->setPosition({creatorRight, 22.5f});
            row->addChild(role);
        }

        float statX = textX;
        if (!lvl.length.empty()) statX = addStat(row, "GJ_timeIcon_001.png", lvl.length, statX, 9.5f);
        statX = addStat(row, "GJ_downloadsIcon_001.png", shortCount(lvl.downloads), statX, 9.5f);
        addStat(row, lvl.likes < 0 ? "GJ_dislikesIcon_001.png" : "GJ_likesIcon_001.png",
            shortCount(lvl.likes), statX, 9.5f);

        // collab points earned by this player on the level
        CCLabelBMFont* cp = nullptr;
        if (lvl.isHost) {
            cp = makeFontLabel("Host", "goldFont.fnt", 0.5f, kHostColor);
        } else if (lvl.earnedPoints > 0) {
            cp = makeFontLabel(fmt::format("+{} CP", lvl.earnedPoints), "bigFont.fnt", 0.38f, kCPColor);
        } else {
            cp = makeFontLabel("0 CP", "bigFont.fnt", 0.38f, kZeroColor);
            cp->setOpacity(160);
        }
        cp->setAnchorPoint({1.f, 0.5f});
        cp->setPosition({kListW - 60.f, kRowH * 0.5f});
        row->addChild(cp);

        auto* menu = ui::makeZeroMenu();
        menu->setContentSize(row->getContentSize());
        row->addChild(menu);
        int const levelID = lvl.levelID;
        auto* view = ui::makeButton(tx("Ver", "View"), [this, levelID] { onOpenLevelInGD(levelID); },
            ui::Btn::Green, 48.f, 0.65f, "bigFont.fnt");
        view->setPosition({kListW - 30.f, kRowH * 0.5f});
        menu->addChild(view);

        rows->addObject(row);
    }

    rebuildList(rows);
}

void CollabLevelsPopup::renderPagination() {
    int const shown = static_cast<int>(m_data.levels.size());
    if (m_pageLabel) {
        if (m_data.total > 0 && shown > 0) {
            int const from = m_offset + 1;
            int const to = m_offset + shown;
            m_pageLabel->setString((isSpanish()
                ? fmt::format("{} a {} de {}", from, to, m_data.total)
                : fmt::format("{} to {} of {}", from, to, m_data.total)).c_str());
        } else {
            m_pageLabel->setString("");
        }
    }
    if (m_prevBtn) m_prevBtn->setVisible(m_offset > 0);
    if (m_nextBtn) m_nextBtn->setVisible(m_data.hasMore);
    setNativeButtonEnabled(m_openAllBtn, shown > 0, ui::Btn::Green);
}

void CollabLevelsPopup::onCycleSort() {
    constexpr int kCount = static_cast<int>(sizeof(kSorts) / sizeof(kSorts[0]));
    m_sortIndex = (m_sortIndex + 1) % kCount;
    m_offset = 0;
    // the pressed item is replaced, so defer until its callback returns
    WeakRef<CollabLevelsPopup> selfRef = this;
    Loader::get()->queueInMainThread([selfRef] {
        if (auto self = selfRef.lock()) self->rebuildSortButton();
    });
    load();
}

void CollabLevelsPopup::onCycleTier() {
    constexpr int kCount = static_cast<int>(sizeof(kTiers) / sizeof(kTiers[0]));
    m_tierIndex = (m_tierIndex + 1) % kCount;
    m_offset = 0;
    WeakRef<CollabLevelsPopup> selfRef = this;
    Loader::get()->queueInMainThread([selfRef] {
        if (auto self = selfRef.lock()) self->rebuildTierButton();
    });
    load();
}

void CollabLevelsPopup::onSearchSubmit() {
    if (m_searchInput) {
        m_query = trimString(m_searchInput->getString());
    }
    m_offset = 0;
    load();
}

void CollabLevelsPopup::onOpenLevelInGD(int levelID) {
    if (levelID <= 0) return;
    if (auto* search = GJSearchObject::create(SearchType::Search, std::to_string(levelID))) {
        if (auto* scene = LevelBrowserLayer::scene(search)) {
            this->onClose(nullptr);
            CCDirector::sharedDirector()->pushScene(CCTransitionFade::create(0.4f, scene));
        }
    }
}

void CollabLevelsPopup::onOpenAllInGD() {
    if (m_data.levels.empty()) return;
    std::string idList;
    for (size_t i = 0; i < m_data.levels.size(); ++i) {
        if (i > 0) idList += ",";
        idList += std::to_string(m_data.levels[i].levelID);
    }
    if (auto* search = GJSearchObject::create(SearchType::MapPackOnClick, idList)) {
        if (auto* scene = LevelBrowserLayer::scene(search)) {
            this->onClose(nullptr);
            CCDirector::sharedDirector()->pushScene(CCTransitionFade::create(0.4f, scene));
        }
    }
}

} // namespace paimon::collabs
