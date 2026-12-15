#include "IdeasPanel.hpp"

#include "CreateIdeaPopup.hpp"
#include "IdeaDetailPopup.hpp"
#include "../../liquid-glass/services/GlassDecorator.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeText.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/cocos/touch_dispatcher/CCTouchDispatcher.h>
#include <Geode/ui/General.hpp>
#include <algorithm>
#include <chrono>

using namespace cocos2d;
using namespace geode::prelude;

namespace paimon::ideas {

namespace {

constexpr int kPageSize = 24;
constexpr int kSpinTag = 0x1DEA01;
constexpr int kPulseTag = 0x1DEA02;
constexpr int kPopTag = 0x1DEA03;
constexpr int kFadeTag = 0x1DEA04;
constexpr float kCardH = 62.f;
constexpr float kCardGap = 0.f;
constexpr float kVoteColW = 34.f;
constexpr float kSearchDebounce = 0.35f;
constexpr int64_t kFreshMs = 48ll * 60 * 60 * 1000;

constexpr ccColor4B kRowEven{161, 88, 44, 255};
constexpr ccColor4B kRowOdd{194, 114, 62, 255};
constexpr ccColor4B kListFill{150, 82, 40, 255};

namespace colors {
constexpr ccColor3B approved{92, 230, 120};
constexpr ccColor3B chip{20, 24, 36};
}

bool motion() { return paimon::ui::motionEnabled(); }
float dur(float s) { return paimon::ui::motionDuration(s); }

int listMenuPrio() {
    return CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2;
}

// buttons layered on top of a card (votes, replies, admin) must win over the
// card-wide "open detail" hit area, so they get their own higher-priority menu.
int cardActionPrio() {
    return listMenuPrio() - 1;
}

bool isInsideList(ScrollLayer* scroll, CCNode* node) {
    if (!scroll || !node || !node->getParent()) return false;
    auto const world = node->getParent()->convertToWorldSpace(node->getPosition());
    auto const local = scroll->convertToNodeSpace(world);
    return local.y >= 0.f && local.y <= scroll->getContentSize().height;
}

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

char const* sortLabel(IdeaSort sort) {
    switch (sort) {
        case IdeaSort::Top:    return tx("Mejor valoradas", "Top rated");
        case IdeaSort::Likes:  return tx("Más likes", "Most liked");
        case IdeaSort::Recent:
        default:               return tx("Recientes", "Recent");
    }
}

char const* sortIcon(IdeaSort sort) {
    switch (sort) {
        case IdeaSort::Top:    return "GJ_sTrendingIcon_001.png";
        case IdeaSort::Likes:  return "GJ_sLikeIcon_001.png";
        case IdeaSort::Recent:
        default:               return "GJ_sRecentIcon_001.png";
    }
}

std::string truncatePreview(std::string const& raw, std::size_t maxChars) {
    std::string single = raw;
    for (char& ch : single) {
        if (ch == '\n' || ch == '\r' || ch == '\t') ch = ' ';
    }
    if (single.size() <= maxChars) return single;
    return paimon::text::sanitizeDisplayText(single, maxChars) + "...";
}

void fitSprite(CCNode* spr, float size) {
    if (!spr) return;
    auto const cs = spr->getContentSize();
    float const longest = std::max(1.f, std::max(cs.width, cs.height));
    spr->setScale(size / longest);
}

CCLabelBMFont* makeBm(std::string const& text, char const* font, float scale, ccColor3B color) {
    auto* lbl = CCLabelBMFont::create(text.c_str(), font);
    lbl->setScale(scale);
    lbl->setColor(color);
    return lbl;
}

// rounded pill: [icon] text, anchored at its center.
CCNode* makePill(char const* frame, std::string const& text, ccColor3B textColor,
    ccColor3B bgTint, GLubyte bgOpacity, float h = 17.f, float textScale = 0.26f,
    char const* font = "bigFont.fnt") {
    auto* lbl = makeBm(text, font, textScale, textColor);
    float const iconW = frame ? h * 0.62f : 0.f;
    float const padL = 6.f;
    float const gap = frame ? 3.f : 0.f;
    float const totalW = padL + iconW + gap + lbl->getScaledContentSize().width + 6.f;

    auto* root = CCNodeRGBA::create();
    root->setCascadeOpacityEnabled(true);
    root->setContentSize({totalW, h});
    root->setAnchorPoint({0.5f, 0.5f});

    auto* bg = paimon::ui::makeInset({totalW, h}, bgOpacity, bgTint);
    root->addChild(bg, 0);

    if (frame) {
        if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(frame)) {
            fitSprite(icon, iconW);
            icon->setPosition({padL + iconW / 2.f, h / 2.f});
            root->addChild(icon, 2);
        }
    }
    lbl->setAnchorPoint({0.f, 0.5f});
    lbl->setPosition({padL + iconW + gap, h / 2.f});
    root->addChild(lbl, 2);
    return root;
}

void runBreathing(CCNode* node, float amount, float period, float base) {
    if (!node || !motion()) return;
    if (node->getActionByTag(kPulseTag)) return;
    node->setScale(base);
    auto* seq = CCSequence::create(
        CCEaseSineInOut::create(CCScaleTo::create(dur(period / 2.f), base * (1.f + amount))),
        CCEaseSineInOut::create(CCScaleTo::create(dur(period / 2.f), base)),
        nullptr);
    auto* loop = CCRepeatForever::create(seq);
    loop->setTag(kPulseTag);
    node->runAction(loop);
}

void runBreathing(CCNode* node, float amount, float period) {
    if (node) runBreathing(node, amount, period, node->getScale());
}

void stopBreathing(CCNode* node, float base) {
    if (!node) return;
    node->stopActionByTag(kPulseTag);
    node->setScale(base);
}

void runPop(CCNode* node, float peak = 1.3f) {
    if (!node || !motion()) return;
    node->stopActionByTag(kPopTag);
    float const base = node->getScale();
    node->setScale(base * peak);
    auto* act = CCEaseBackOut::create(CCScaleTo::create(dur(0.28f), base));
    act->setTag(kPopTag);
    node->runAction(act);
}

void runFadeIn(CCNode* node, float delay, CCPoint from) {
    auto* rgba = typeinfo_cast<CCNodeRGBA*>(node);
    if (!node) return;
    if (!motion()) return;
    auto const target = node->getPosition();
    node->setPosition(target + from);
    if (rgba) rgba->setOpacity(0);
    auto* move = CCEaseExponentialOut::create(CCMoveTo::create(dur(0.42f), target));
    CCFiniteTimeAction* body = move;
    if (rgba) body = CCSpawn::create(move, CCFadeIn::create(dur(0.26f)), nullptr);
    auto* seq = CCSequence::create(CCDelayTime::create(dur(delay)), body, nullptr);
    seq->setTag(kFadeTag);
    node->runAction(seq);
}

} // namespace

IdeasPanel* IdeasPanel::create(CCSize size, bool gdMode) {
    auto* ret = new IdeasPanel();
    if (ret && ret->init(size, gdMode)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

IdeasPanel::~IdeasPanel() = default;

bool IdeasPanel::init(CCSize size, bool gdMode) {
    if (!CCNodeRGBA::init()) return false;
    m_gdMode = gdMode;
    this->setContentSize(size);
    this->setAnchorPoint({0.f, 0.f});
    this->setCascadeOpacityEnabled(false);
    this->scheduleUpdate();

    buildUI();
    refreshAuthStrip();
    refreshStats();
    return true;
}

void IdeasPanel::onExit() {
    paimon::ui::unfocusGeodeTextInputsRecursive(this);
    CCNodeRGBA::onExit();
}

void IdeasPanel::cleanup() {
    this->unscheduleUpdate();
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    CCNodeRGBA::cleanup();
}

void IdeasPanel::update(float dt) {
    paimon::configkit::stepWheelScroll(m_scroll, m_scrollTarget, m_scrollTargetSet, dt);

    if (m_searchDebounce >= 0.f) {
        m_searchDebounce -= dt;
        if (m_searchDebounce < 0.f) fetchIdeas(true);
    }
    updateScrollAffordances(dt);
}

void IdeasPanel::updateScrollAffordances(float) {
    if (!m_scroll || !m_scroll->m_contentLayer) return;
    updateVisibleCards();
    auto* content = m_scroll->m_contentLayer;
    float const scrollH = m_scroll->getContentSize().height;
    float const contentH = content->getContentSize().height;
    float const y = content->getPositionY();
    float const fromTop = y - (scrollH - contentH); // 0 at the top

    // scroll-to-top button
    bool const wantTop = contentH > scrollH + 1.f && fromTop > 60.f;
    if (m_scrollTopBtn && wantTop != m_scrollTopShown) {
        m_scrollTopShown = wantTop;
        m_scrollTopBtn->stopAllActions();
        m_scrollTopBtn->setEnabled(wantTop);
        if (motion()) {
            if (wantTop) {
                m_scrollTopBtn->setScale(0.01f);
                m_scrollTopBtn->setVisible(true);
            }
            auto* scale = CCEaseBackOut::create(CCScaleTo::create(dur(0.22f), wantTop ? 1.f : 0.01f));
            if (wantTop) {
                m_scrollTopBtn->runAction(scale);
            } else {
                m_scrollTopBtn->runAction(CCSequence::create(
                    CCEaseSineIn::create(CCScaleTo::create(dur(0.15f), 0.01f)), CCHide::create(), nullptr));
            }
        } else {
            m_scrollTopBtn->setScale(1.f);
            m_scrollTopBtn->setVisible(wantTop);
        }
    }

    // infinite scroll: fetch the next page when the bottom is close
    if (m_hasMore && !m_loading && !m_ideas.empty() && y > -50.f) {
        fetchIdeas(false);
    }
}

void IdeasPanel::onTabActivated() {
    refreshAuthStrip();
    m_hasActivated = true;
    fetchIdeas(true);
}

void IdeasPanel::setupGlassChrome() {
    if (m_gdMode || !m_listBg) return;
    paimon::glass::attachGlass(m_listBg, paimon::glass::GlassKind::Panel, paimon::glass::GlassScope::Popups);
}

bool IdeasPanel::handleScrollWheel(float x, float y) {
    return paimon::configkit::queueWheelScroll(m_scroll, x, y, m_scrollTarget, m_scrollTargetSet);
}

bool IdeasPanel::canDecideNow() const {
    return m_viewer.canDecide || localCanDecide();
}

void IdeasPanel::buildUI() {
    auto const size = this->getContentSize();
    bool const narrow = size.width < 460.f;
    WeakRef<IdeasPanel> self = this;

    if (m_gdMode) {
        if (auto* gdBg = CCScale9Sprite::create("GJ_square01.png")) {
            gdBg->setAnchorPoint({0.f, 0.f});
            gdBg->setContentSize(size);
            gdBg->setPosition({0.f, 0.f});
            this->addChild(gdBg, 0);
        }
        m_padX = 10.f;
    } else {
        m_padX = 4.f;
    }

    float const innerW = size.width - m_padX * 2.f;
    m_controlsTopY = size.height - (m_gdMode ? 18.f : 14.f);

    m_menu = paimon::ui::makeZeroMenu("paimon-ideas-panel-menu"_spr);
    this->addChild(m_menu, 12);

    // Row 1 right side: [Sort] [+ Idea] [Refresh] [Info]
    float rx = m_padX + innerW;
    if (auto* infoBtn = paimon::ui::makeInfoButton(
            tx("Buzón de Ideas", "Ideas Board"),
            tx("Propón nuevas funciones para <cy>Paimbnails</c>, responde a las ideas de otros jugadores y valóralas.\n\n"
               "- Usa las flechas de <cg>Like</c> / <cr>Dislike</c> de cada tarjeta para votar al instante; vuelve a pulsar para quitar tu voto.\n"
               "- <cy>flozwer</c> puede marcar ideas con <cg>Check</c> (se implementará) o <cr>X</c> (no se implementará), visible para todos.\n"
               "- Para prevenir spam y suplantación de identidad, publicar, responder y votar requiere tu <cg>cuenta de GD verificada</c>.",
               "Suggest new features for <cy>Paimbnails</c>, reply to other players' ideas and vote on them.\n\n"
               "- Use the <cg>Like</c> / <cr>Dislike</c> arrows on each card to vote instantly; tap again to remove your vote.\n"
               "- <cy>flozwer</c> can mark ideas with a <cg>Check</c> (will be implemented) or <cr>X</c> (won't be implemented) publicly.\n"
               "- To prevent spam and impersonation, posting, replying and voting require your <cg>verified GD account</c>."),
            0.55f)) {
        rx -= 10.f;
        infoBtn->setPosition({rx, m_controlsTopY});
        m_menu->addChild(infoBtn);
        rx -= 15.f;
    }

    m_refreshBtn = paimon::ui::makeFrameButton("GJ_updateBtn_001.png", 0.45f, [self] {
        if (auto p = self.lock()) p->onRefresh();
    });
    rx -= 8.f;
    m_refreshBtn->setPosition({rx, m_controlsTopY});
    m_menu->addChild(m_refreshBtn);
    rx -= 14.f;

    float const createW = narrow ? 72.f : 84.f;
    m_createBtn = paimon::ui::makeButton(
        tx("+ Idea", "+ Idea"),
        [self] { if (auto p = self.lock()) p->onOpenCreate(); },
        paimon::ui::Btn::Green, createW, 0.46f
    );
    rx -= createW / 2.f;
    m_createBtn->setPosition({rx, m_controlsTopY});
    if (auto* img = m_createBtn->getNormalImage()) m_createImageScale = img->getScale();
    m_menu->addChild(m_createBtn);
    rx -= createW / 2.f + 5.f;

    float const sortW = narrow ? 70.f : 86.f;
    m_sortBtn = paimon::ui::makeButton(
        sortLabel(m_sort),
        [self] { if (auto p = self.lock()) p->onCycleSort(); },
        paimon::ui::Btn::Cyan, sortW, 0.42f, "bigFont.fnt"
    );
    rx -= sortW / 2.f;
    m_sortBtn->setPosition({rx, m_controlsTopY});
    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(sortIcon(m_sort))) {
        icon->setID("sort-icon"_spr);
        fitSprite(icon, 11.f);
        icon->setPosition({4.f, m_sortBtn->getContentSize().height - 3.f});
        m_sortBtn->addChild(icon, 5);
    }
    m_menu->addChild(m_sortBtn);
    rx -= sortW / 2.f + 6.f;

    m_rightControlsW = (m_padX + innerW) - rx;
    buildFilterBar();

    // Row 2: [search] [x] [stats chips] ........ [auth chip]
    m_searchY = m_controlsTopY - 27.f;
    constexpr float kSearchScale = 0.86f;
    m_searchW = narrow ? innerW * 0.46f : innerW * 0.38f;

    auto* searchIcon = paimon::SpriteHelper::safeCreateWithFrameName("gj_findBtn_001.png");
    float searchX = m_padX;
    if (searchIcon) {
        fitSprite(searchIcon, 14.f);
        searchIcon->setOpacity(210);
        searchIcon->setPosition({m_padX + 8.f, m_searchY});
        this->addChild(searchIcon, 11);
        searchX += 18.f;
    }
    float const inputW = m_searchW - (searchX - m_padX);
    m_searchInput = TextInput::create(inputW / kSearchScale,
        tx("Buscar ideas o autor...", "Search ideas or author..."), "chatFont.fnt");
    paimon::ui::enableUnicodeTextInput(m_searchInput, CommonFilter::Text);
    m_searchInput->setMaxCharCount(64);
    m_searchInput->setScale(kSearchScale);
    m_searchInput->setPosition({searchX + inputW / 2.f, m_searchY});
    m_searchInput->setCallback([self](std::string const& text) {
        if (auto p = self.lock(); p && p->getParent()) {
            p->m_searchQuery = paimon::text::sanitizeDisplayText(text, 64);
            if (p->m_clearSearchBtn) p->m_clearSearchBtn->setVisible(!p->m_searchQuery.empty());
            // wait for the user to stop typing instead of firing a request per key
            p->m_searchDebounce = kSearchDebounce;
        }
    });
    this->addChild(m_searchInput, 10);

    m_clearSearchBtn = paimon::ui::makeFrameButton("GJ_deleteIcon_001.png", 0.42f, [self] {
        if (auto p = self.lock()) {
            p->m_searchQuery.clear();
            if (p->m_searchInput) p->m_searchInput->setString("");
            if (p->m_clearSearchBtn) p->m_clearSearchBtn->setVisible(false);
            p->m_searchDebounce = -1.f;
            p->fetchIdeas(true);
        }
    });
    m_clearSearchBtn->setPosition({m_padX + m_searchW + 11.f, m_searchY});
    m_clearSearchBtn->setVisible(false);
    m_menu->addChild(m_clearSearchBtn);

    m_statsBar = CCNode::create();
    m_statsBar->setPosition({m_padX + m_searchW + 24.f, m_searchY});
    m_statsBar->setVisible(!narrow);
    this->addChild(m_statsBar, 10);

    m_authBar = CCNode::create();
    m_authBar->setPosition({m_padX + innerW, m_searchY});
    this->addChild(m_authBar, 10);

    m_verifyBtn = paimon::ui::makeButton(
        tx("Verificar", "Verify"),
        [] { paimon::modauth::showPanel(); },
        paimon::ui::Btn::Blue, 62.f, 0.4f, "bigFont.fnt"
    );
    m_verifyBtn->setPosition({m_padX + innerW - 31.f, m_searchY});
    m_verifyBtn->setVisible(false);
    m_menu->addChild(m_verifyBtn);

    // List frame
    m_listX = m_gdMode ? (m_padX + 2.f) : m_padX;
    m_listY = m_gdMode ? 10.f : 4.f;
    m_listW = m_gdMode ? (innerW - 4.f) : innerW;
    m_listH = std::max(70.f, (m_searchY - (m_gdMode ? 17.f : 16.f)) - m_listY);

    if (m_gdMode) {
        auto* gdListBg = CCLayerColor::create(kListFill, m_listW, m_listH);
        gdListBg->setPosition({m_listX, m_listY});
        this->addChild(gdListBg, 2);

        if (auto* borders = ListBorders::create()) {
            borders->setContentSize({m_listW, m_listH});
            borders->setPosition({m_listX + m_listW * 0.5f, m_listY + m_listH * 0.5f});
            this->addChild(borders, 8);
        }
    } else {
        m_listBg = paimon::ui::makeInset({m_listW, m_listH}, 65);
        m_listBg->setPosition({m_listX, m_listY});
        this->addChild(m_listBg, 2);
    }

    m_spinner = LoadingSpinner::create(22.f);
    if (m_spinner) {
        m_spinner->setPosition({m_listX + m_listW - 16.f, m_listY + 16.f});
        m_spinner->setVisible(false);
        this->addChild(m_spinner, 13);
    }

    // floating "back to top" button over the list
    if (auto* arrow = paimon::SpriteHelper::safeCreateWithFrameName("GJ_arrow_01_001.png")) {
        arrow->setRotation(90.f);
        fitSprite(arrow, 16.f);
        auto* holder = CCNode::create();
        holder->setContentSize({24.f, 24.f});
        auto* circle = paimon::ui::makeInset({24.f, 24.f}, 210, {24, 32, 52});
        holder->addChild(circle, 0);
        arrow->setPosition({12.f, 12.f});
        holder->addChild(arrow, 1);
        m_scrollTopBtn = CCMenuItemExt::createSpriteExtra(holder, [self](CCMenuItemSpriteExtra*) {
            if (auto p = self.lock()) p->onScrollToTop();
        });
        m_scrollTopBtn->setPosition({m_listX + m_listW - 20.f, m_listY + m_listH - 20.f});
        m_scrollTopBtn->setVisible(false);
        m_scrollTopBtn->setEnabled(false);
        auto* topMenu = paimon::ui::makeZeroMenu();
        topMenu->setTouchPriority(cardActionPrio() - 1);
        topMenu->addChild(m_scrollTopBtn);
        this->addChild(topMenu, 14);
    }
}

void IdeasPanel::buildFilterBar() {
    if (m_filterBar) {
        m_filterBar->removeFromParent();
        m_filterBar = nullptr;
    }
    auto const size = this->getContentSize();
    float const innerW = size.width - m_padX * 2.f;
    float const filterW = std::max(140.f, innerW - m_rightControlsW);

    WeakRef<IdeasPanel> self = this;
    m_filterBar = paimon::configkit::makeTabBar(
        filterW,
        {
            tx("Todas", "All"),
            tx("Pendientes", "Pending"),
            tx("Aprobadas", "Approved"),
            tx("Rechazadas", "Rejected"),
        },
        static_cast<int>(m_filter),
        [self](int idx) {
            if (auto p = self.lock(); p && p->getParent()) {
                auto const next = static_cast<IdeaFilter>(std::clamp(idx, 0, 3));
                if (next == p->m_filter) return;
                p->m_filter = next;
                p->buildFilterBar();
                p->fetchIdeas(true);
            }
        }
    );
    m_filterBar->setPosition({m_padX, m_controlsTopY - paimon::configkit::kTabBarHeight / 2.f});
    this->addChild(m_filterBar, 10);
}

void IdeasPanel::refreshAuthStrip() {
    if (!m_authBar) return;
    m_authBar->removeAllChildren();

    bool const verified = m_viewer.authenticated || hasVerifiedSession();
    bool const isFlozwer = canDecideNow();
    if (m_verifyBtn) m_verifyBtn->setVisible(!verified);

    CCNode* chip = nullptr;
    if (isFlozwer) {
        chip = makePill("GJ_starsIcon_001.png", tx("Admin: modo Check / X", "Admin: Check / X mode"),
            paimon::ui::palette::gold, {70, 52, 12}, 210, 18.f, 0.26f);
    } else if (verified) {
        std::string user = !m_viewer.username.empty() ? m_viewer.username : paimon::modauth::verifiedUsername();
        std::string msg = user.empty() ? std::string(tx("Sesión verificada", "Verified session")) : user;
        chip = makePill("GJ_completesIcon_001.png", msg, paimon::ui::palette::success, {18, 64, 34}, 200, 18.f, 0.28f);
    } else {
        chip = makePill("GJ_lock_001.png", tx("Solo lectura", "Read-only"),
            paimon::ui::palette::warning, {76, 44, 14}, 200, 18.f, 0.26f);
    }
    if (!chip) return;
    float const reserved = verified ? 0.f : 68.f;
    auto const size = this->getContentSize();
    float const maxW = std::max(60.f, (size.width - m_padX * 2.f) * 0.30f);
    if (chip->getContentSize().width > maxW) chip->setScale(maxW / chip->getContentSize().width);
    chip->setAnchorPoint({1.f, 0.5f});
    chip->setPosition({-reserved, 0.f});
    m_authBar->addChild(chip);
}

void IdeasPanel::refreshStats(bool animate) {
    if (!m_statsBar) return;
    m_statsBar->removeAllChildren();
    if (m_ideas.empty()) return;

    int likes = 0;
    int replies = 0;
    int approved = 0;
    for (auto const& i : m_ideas) {
        likes += std::max(0, i.likes);
        replies += std::max(0, i.commentCount);
        if (i.status == IdeaStatus::Approved) ++approved;
    }
    struct Stat { char const* frame; std::string text; ccColor3B color; };
    std::vector<Stat> stats = {
        {"GJ_sRecentIcon_001.png", fmt::format("{}{}", m_ideas.size(), m_hasMore ? "+" : ""), paimon::ui::palette::text},
        {"GJ_likesIcon_001.png", fmt::format("{}", likes), paimon::ui::palette::success},
        {"GJ_chatBtn_001.png", fmt::format("{}", replies), paimon::ui::palette::info},
    };
    if (m_filter == IdeaFilter::All) {
        stats.push_back({"GJ_completesIcon_001.png", fmt::format("{}", approved), colors::approved});
    }

    float x = 0.f;
    float const limitX = (m_authBar ? m_authBar->getPositionX() : 9999.f) - m_statsBar->getPositionX() - 160.f;
    int index = 0;
    for (auto const& s : stats) {
        auto* pill = makePill(s.frame, s.text, s.color, colors::chip, 170, 16.f, 0.26f);
        float const w = pill->getContentSize().width;
        if (x + w > limitX) break;
        pill->setAnchorPoint({0.f, 0.5f});
        pill->setPosition({x, 0.f});
        m_statsBar->addChild(pill);
        if (animate) runFadeIn(pill, 0.05f * index, {0.f, -6.f});
        x += w + 4.f;
        ++index;
    }
}

void IdeasPanel::setRefreshSpinning(bool spinning) {
    if (!m_refreshBtn) return;
    auto* img = m_refreshBtn->getNormalImage();
    if (!img) return;
    img->stopActionByTag(kSpinTag);
    if (spinning && motion()) {
        auto* spin = CCRepeatForever::create(CCRotateBy::create(dur(0.8f), 360.f));
        spin->setTag(kSpinTag);
        img->runAction(spin);
    } else if (motion()) {
        float const r = std::fmod(img->getRotation(), 360.f);
        img->setRotation(r);
        auto* settle = CCEaseBackOut::create(CCRotateTo::create(dur(0.35f), r > 0.f ? 360.f : 0.f));
        settle->setTag(kSpinTag);
        img->runAction(settle);
    } else {
        img->setRotation(0.f);
    }
}

void IdeasPanel::onRefresh() {
    refreshAuthStrip();
    fetchIdeas(true);
}

void IdeasPanel::onCycleSort() {
    int next = (static_cast<int>(m_sort) + 1) % 3;
    m_sort = static_cast<IdeaSort>(next);
    if (m_sortBtn) {
        if (auto* spr = typeinfo_cast<ButtonSprite*>(m_sortBtn->getNormalImage())) {
            spr->setString(sortLabel(m_sort));
        }
        if (auto* old = m_sortBtn->getChildByID("sort-icon"_spr)) old->removeFromParent();
        if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(sortIcon(m_sort))) {
            icon->setID("sort-icon"_spr);
            fitSprite(icon, 11.f);
            icon->setPosition({4.f, m_sortBtn->getContentSize().height - 3.f});
            m_sortBtn->addChild(icon, 5);
            runPop(icon, 1.6f);
        }
    }
    fetchIdeas(true);
}

void IdeasPanel::onScrollToTop() {
    if (!m_scroll || !m_scroll->m_contentLayer) return;
    auto* content = m_scroll->m_contentLayer;
    float const top = m_scroll->getContentSize().height - content->getContentSize().height;
    m_scrollTargetSet = false;
    content->stopAllActions();
    if (motion()) {
        content->runAction(CCEaseExponentialOut::create(
            CCMoveTo::create(dur(0.45f), {content->getPositionX(), top})));
    } else {
        content->setPositionY(top);
    }
}

void IdeasPanel::fetchIdeas(bool reset) {
    if (reset) {
        m_offset = 0;
        m_hasMore = false;
    }
    m_searchDebounce = -1.f;
    m_loading = true;
    uint32_t const gen = ++m_fetchGeneration;
    setRefreshSpinning(true);
    if (m_spinner) m_spinner->setVisible(!reset || !m_ideas.empty());
    if (reset && m_ideas.empty()) showSkeleton(true);

    WeakRef<IdeasPanel> self = this;
    IdeasService::get().listIdeas(m_filter, m_sort, m_searchQuery, m_offset, kPageSize,
        [self, gen, reset](IdeaListResult const& res) {
            auto panel = self.lock();
            if (!panel || !panel->getParent() || panel->m_fetchGeneration != gen) return;
            panel->m_loading = false;
            panel->setRefreshSpinning(false);
            if (panel->m_spinner) panel->m_spinner->setVisible(false);
            panel->showSkeleton(false);

            if (!res.ok) {
                PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
                // stop infinite scroll from retrying in a loop after an error
                panel->m_hasMore = false;
                panel->rebuildList(reset);
                return;
            }

            panel->m_viewer = res.viewer;
            panel->m_hasMore = res.hasMore;
            std::size_t const before = reset ? 0 : panel->m_ideas.size();
            if (reset) {
                panel->m_ideas = res.ideas;
            } else {
                for (auto const& item : res.ideas) {
                    bool exists = std::any_of(panel->m_ideas.begin(), panel->m_ideas.end(),
                        [&](IdeaItem const& existing) { return existing.id == item.id; });
                    if (!exists) panel->m_ideas.push_back(item);
                }
                // nothing new arrived; don't keep requesting the same page
                if (panel->m_ideas.size() == before) panel->m_hasMore = false;
            }
            panel->m_offset = static_cast<int>(panel->m_ideas.size());
            panel->refreshAuthStrip();
            panel->refreshStats(true);
            panel->rebuildList(reset);
        });
}

void IdeasPanel::showSkeleton(bool visible) {
    if (m_skeleton) {
        m_skeleton->removeFromParent();
        m_skeleton = nullptr;
    }
    if (!visible) return;

    m_skeleton = CCNode::create();
    m_skeleton->setPosition({m_listX, m_listY});
    this->addChild(m_skeleton, 6);

    float const cardW = m_listW;
    float y = m_listH;
    for (int i = 0; i < 3 && y - kCardH >= 0.f; ++i) {
        y -= kCardH;
        auto* card = CCNodeRGBA::create();
        card->setCascadeOpacityEnabled(true);
        card->setPosition({0.f, y});
        card->setContentSize({cardW, kCardH});
        m_skeleton->addChild(card);

        card->addChild(CCLayerColor::create((i % 2 == 0) ? kRowEven : kRowOdd, cardW, kCardH), 0);
        auto addBar = [&](float x, float yy, float w, float h) {
            auto* bar = CCLayerColor::create({255, 235, 200, 45}, w, h);
            bar->setPosition({x, yy});
            card->addChild(bar, 1);
        };
        addBar(6.f + kVoteColW + 6.f, kCardH - 20.f, cardW * 0.34f, 11.f);
        addBar(6.f + kVoteColW + 6.f, 25.f, cardW * 0.56f, 9.f);
        addBar(6.f + kVoteColW + 6.f, 8.f, cardW * 0.28f, 8.f);

        if (motion()) {
            card->setOpacity(170);
            card->runAction(CCRepeatForever::create(CCSequence::create(
                CCDelayTime::create(dur(0.12f * i)),
                CCEaseSineInOut::create(CCFadeTo::create(dur(0.55f), 95)),
                CCEaseSineInOut::create(CCFadeTo::create(dur(0.55f), 205)),
                nullptr)));
        }
        y -= kCardGap;
    }
}

void IdeasPanel::buildEmptyState(float scrollW, float scrollH, CCNode* content) {
    auto* root = CCNodeRGBA::create();
    root->setCascadeOpacityEnabled(true);
    root->setContentSize({scrollW, scrollH});
    content->addChild(root);

    bool const searching = !m_searchQuery.empty();
    float const cy = scrollH / 2.f;

    if (auto* logo = paimon::SpriteHelper::safeCreateWithFrameName(searching ? "gj_findBtn_001.png" : "GJ_sMagicIcon_001.png")) {
        fitSprite(logo, 34.f);
        logo->setPosition({scrollW / 2.f, cy + 34.f});
        root->addChild(logo, 1);
        if (motion()) {
            logo->runAction(CCRepeatForever::create(CCSequence::create(
                CCEaseSineInOut::create(CCMoveBy::create(dur(1.1f), {0.f, 5.f})),
                CCEaseSineInOut::create(CCMoveBy::create(dur(1.1f), {0.f, -5.f})),
                nullptr)));
            runBreathing(logo, 0.06f, 2.2f);
        }
    }

    std::string title = searching
        ? fmt::format(fmt::runtime(tx("Sin resultados para \"{}\"", "No results for \"{}\"")),
            truncatePreview(m_searchQuery, 28))
        : std::string(m_filter == IdeaFilter::All
            ? tx("¡Todavía no hay ideas!", "No ideas yet!")
            : tx("No hay ideas en esta categoría", "No ideas in this category"));
    auto* titleLbl = makeBm(title, "goldFont.fnt", 0.6f, paimon::ui::palette::text);
    titleLbl->limitLabelWidth(scrollW - 40.f, 0.6f, 0.3f);
    titleLbl->setPosition({scrollW / 2.f, cy + 4.f});
    root->addChild(titleLbl, 1);

    auto* sub = makeBm(searching
            ? tx("Prueba con otras palabras o limpia la búsqueda.", "Try other words or clear the search.")
            : tx("Comparte qué te gustaría ver en Paimbnails.", "Share what you'd like to see in Paimbnails."),
        "chatFont.fnt", 0.6f, m_gdMode ? ccColor3B{255, 235, 205} : paimon::ui::palette::muted);
    sub->limitLabelWidth(scrollW - 40.f, 0.6f, 0.3f);
    sub->setPosition({scrollW / 2.f, cy - 14.f});
    root->addChild(sub, 1);

    auto* menu = paimon::ui::makeZeroMenu();
    menu->setTouchPriority(listMenuPrio());
    root->addChild(menu, 2);
    WeakRef<IdeasPanel> self = this;
    CCMenuItemSpriteExtra* cta = nullptr;
    if (searching) {
        cta = paimon::ui::makeButton(tx("Limpiar búsqueda", "Clear search"), [self] {
            if (auto p = self.lock()) {
                p->m_searchQuery.clear();
                if (p->m_searchInput) p->m_searchInput->setString("");
                if (p->m_clearSearchBtn) p->m_clearSearchBtn->setVisible(false);
                p->fetchIdeas(true);
            }
        }, paimon::ui::Btn::Blue, 120.f, 0.5f);
    } else {
        cta = paimon::ui::makeButton(tx("+ Proponer idea", "+ Suggest an idea"), [self] {
            if (auto p = self.lock()) p->onOpenCreate();
        }, paimon::ui::Btn::Green, 128.f, 0.5f);
    }
    cta->setPosition({scrollW / 2.f, cy - 40.f});
    menu->addChild(cta);
    if (!searching) runBreathing(cta, 0.05f, 1.6f);

    runFadeIn(root, 0.f, {0.f, -10.f});
}

CCNode* IdeasPanel::buildVoteColumn(IdeaItem const& idea, float height) {
    WeakRef<IdeasPanel> self = this;
    auto* root = CCNode::create();
    root->setContentSize({kVoteColW, height});

    auto* menu = paimon::ui::makeZeroMenu();
    menu->setTouchPriority(cardActionPrio());
    root->addChild(menu, 3);

    bool const busy = m_votingIds.count(idea.id) > 0;
    auto makeVoteBtn = [&](int dir, float y) {
        bool const active = idea.myVote == dir;
        auto* face = CCNode::create();
        face->setContentSize({26.f, 18.f});
        if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(
                dir > 0 ? "GJ_likesIcon_001.png" : "GJ_dislikesIcon_001.png")) {
            fitSprite(icon, active ? 15.f : 13.f);
            icon->setPosition({13.f, 9.f});
            icon->setOpacity(busy ? 120 : (active ? 255 : (idea.myVote != 0 ? 110 : 215)));
            face->addChild(icon, 1);
        }
        auto* btn = CCMenuItemExt::createSpriteExtra(face,
            [self, id = idea.id, dir](CCMenuItemSpriteExtra* b) {
                auto p = self.lock();
                if (!p || !isInsideList(p->m_scroll, b)) return;
                p->onQuickVote(id, dir);
            });
        btn->m_scaleMultiplier = 1.18f;
        btn->setPosition({kVoteColW * 0.5f, y});
        btn->setTag(dir > 0 ? 1 : -1);
        menu->addChild(btn);
    };
    makeVoteBtn(1, height - 12.f);
    makeVoteBtn(-1, 12.f);

    int const score = idea.likes - idea.dislikes;
    auto* scoreLbl = makeBm(score > 0 ? fmt::format("+{}", score) : fmt::format("{}", score),
        "bigFont.fnt", 0.38f,
        score > 0 ? ccColor3B{110, 255, 120}
            : score < 0 ? ccColor3B{255, 105, 105}
            : ccColor3B{255, 255, 255});
    scoreLbl->limitLabelWidth(kVoteColW - 2.f, 0.38f, 0.2f);
    scoreLbl->setPosition({kVoteColW * 0.5f, height * 0.5f});
    scoreLbl->setID("score"_spr);
    root->addChild(scoreLbl, 2);
    return root;
}

CCNode* IdeasPanel::buildCard(IdeaItem const& idea, float cardW, int index, bool isTop) {
    WeakRef<IdeasPanel> self = this;
    bool const showAdminControls = canDecideNow();

    auto* card = CCNode::create();
    card->setContentSize({cardW, kCardH});

    auto* cardBg = CCLayerColor::create((index % 2 == 0) ? kRowEven : kRowOdd, cardW, kCardH);
    cardBg->setPosition({0.f, 0.f});
    card->addChild(cardBg, 0);

    auto* rowMenu = paimon::ui::makeZeroMenu();
    rowMenu->setTouchPriority(listMenuPrio());
    card->addChild(rowMenu, 5);

    auto* actionMenu = paimon::ui::makeZeroMenu();
    actionMenu->setTouchPriority(cardActionPrio());
    card->addChild(actionMenu, 7);

    // the whole card opens the detail popup
    auto* hitNode = CCNode::create();
    hitNode->setContentSize({cardW, kCardH});
    auto* openBtn = CCMenuItemExt::createSpriteExtra(hitNode,
        [self, idea](CCMenuItemSpriteExtra* btn) {
            auto p = self.lock();
            if (!p || !isInsideList(p->m_scroll, btn)) return;
            p->onOpenIdeaDetail(idea);
        });
    openBtn->m_scaleMultiplier = 1.0f;
    openBtn->setPosition({cardW / 2.f, kCardH / 2.f});
    rowMenu->addChild(openBtn, 0);

    auto* voteCol = buildVoteColumn(idea, kCardH);
    voteCol->setPosition({6.f, 0.f});
    card->addChild(voteCol, 6);

    float const x0 = 6.f + kVoteColW + 6.f;
    float const topY = kCardH - 14.f;

    // replies icon + count, top right (native GD look, no pill bg)
    float rightX = cardW - 10.f;
    {
        auto* countLbl = makeBm(fmt::format("{}", idea.commentCount), "bigFont.fnt", 0.32f, {255, 255, 255});
        float const iconW = 13.f;
        float const gap = 3.f;
        float const w = iconW + gap + countLbl->getScaledContentSize().width + 4.f;
        auto* rep = CCNode::create();
        rep->setContentSize({w, 18.f});
        if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_chatBtn_001.png")) {
            fitSprite(icon, iconW);
            icon->setPosition({2.f + iconW * 0.5f, 9.f});
            rep->addChild(icon, 1);
        }
        countLbl->setAnchorPoint({0.f, 0.5f});
        countLbl->setPosition({2.f + iconW + gap, 9.f});
        rep->addChild(countLbl, 1);

        auto* repBtn = CCMenuItemExt::createSpriteExtra(rep,
            [self, idea](CCMenuItemSpriteExtra* btn) {
                auto p = self.lock();
                if (!p || !isInsideList(p->m_scroll, btn)) return;
                p->onOpenIdeaDetail(idea);
            });
        repBtn->m_scaleMultiplier = 1.12f;
        repBtn->setPosition({rightX - w * 0.5f, topY});
        actionMenu->addChild(repBtn, 3);
        rightX -= w + 8.f;
    }

    // native GD status icon + title + optional gold tag
    float x = x0;
    {
        char const* frame = idea.status == IdeaStatus::Approved ? "GJ_completesIcon_001.png"
            : idea.status == IdeaStatus::Rejected ? "GJ_deleteIcon_001.png"
            : "GJ_timeIcon_001.png";
        float const iconSize = idea.status == IdeaStatus::Approved ? 14.f : 13.f;
        if (auto* statusIcon = paimon::SpriteHelper::safeCreateWithFrameName(frame)) {
            fitSprite(statusIcon, iconSize);
            statusIcon->setPosition({x + 7.f, topY});
            card->addChild(statusIcon, 2);
        }
        x += 17.f;
    }

    std::string tagText;
    auto appendTag = [&](char const* t) {
        if (!tagText.empty()) tagText += " · ";
        tagText += t;
    };
    if (idea.createdAt > 0 && nowMs() - idea.createdAt < kFreshMs) appendTag(tx("NUEVA", "NEW"));
    if (isTop) appendTag("TOP");
    if (m_viewer.accountID > 0 && idea.accountID == m_viewer.accountID) appendTag(tx("TU", "YOU"));

    CCLabelBMFont* badgeLbl = nullptr;
    float badgeW = 0.f;
    if (!tagText.empty()) {
        badgeLbl = CCLabelBMFont::create(tagText.c_str(), "goldFont.fnt");
        badgeLbl->setScale(0.38f);
        badgeLbl->setAnchorPoint({0.f, 0.5f});
        badgeW = badgeLbl->getScaledContentSize().width + 6.f;
    }

    float const titleMaxW = std::max(60.f, rightX - x - badgeW - 4.f);
    float titleW = 0.f;
    if (auto* titleLbl = paimon::ui::createUnicodeLabel(idea.title, "bigFont.fnt")) {
        titleLbl->setAnchorPoint({0.f, 0.5f});
        titleLbl->setColor({255, 255, 255});
        titleLbl->setLimitLabelWidth(titleMaxW, 0.42f, 0.20f);
        titleLbl->setPosition({x, topY});
        card->addChild(titleLbl, 2);
        titleW = titleLbl->getScaledContentSize().width;
    }
    if (badgeLbl) {
        badgeLbl->setPosition({x + titleW + 6.f, topY});
        card->addChild(badgeLbl, 2);
    }

    // description
    float const textW = cardW - x0 - 10.f - (showAdminControls ? 56.f : 0.f);
    std::string preview = truncatePreview(idea.description, 140);
    if (preview.empty()) preview = tx("(sin descripción)", "(no description)");
    auto* descLbl = makeBm(preview, "chatFont.fnt", 0.58f, {255, 255, 255});
    descLbl->limitLabelWidth(textW, 0.58f, 0.26f);
    descLbl->setAnchorPoint({0.f, 0.5f});
    descLbl->setPosition({x0, 30.f});
    card->addChild(descLbl, 2);

    // meta: author - status - time | decision note
    char const* statusShort = idea.status == IdeaStatus::Approved ? tx("Aprobada", "Approved")
        : idea.status == IdeaStatus::Rejected ? tx("Rechazada", "Rejected")
        : tx("Pendiente", "Pending");
    std::string meta = fmt::format("{}{}  ·  {}  ·  {}",
        idea.username,
        idea.isAdminAuthor ? " [Admin]" : "",
        statusShort,
        formatRelativeTimeMs(idea.createdAt));
    if (idea.status != IdeaStatus::Pending && !idea.decisionNote.empty()) {
        meta += fmt::format("  |  {}: \"{}\"", idea.decidedBy.empty() ? "flozwer" : idea.decidedBy,
            truncatePreview(idea.decisionNote, 40));
    }
    auto* metaLbl = makeBm(meta, "chatFont.fnt", 0.50f,
        idea.isAdminAuthor ? ccColor3B{255, 230, 115} : ccColor3B{255, 230, 195});
    metaLbl->limitLabelWidth(textW, 0.50f, 0.24f);
    metaLbl->setAnchorPoint({0.f, 0.5f});
    metaLbl->setPosition({x0, 13.f});
    card->addChild(metaLbl, 2);

    if (showAdminControls) {
        float const adminY = 18.f;
        float ax = cardW - 18.f;
        auto addAdmin = [&](char const* frame, IdeaStatus status) {
            auto* spr = paimon::SpriteHelper::safeCreateWithFrameName(frame);
            if (!spr) return;
            spr->setScale(0.56f);
            if (idea.status == status) spr->setOpacity(110); // already decided this way
            auto* btn = CCMenuItemExt::createSpriteExtra(spr,
                [self, ideaId = idea.id, status](CCMenuItemSpriteExtra* b) {
                    auto p = self.lock();
                    if (!p || !isInsideList(p->m_scroll, b)) return;
                    p->onQuickDecision(ideaId, status);
                });
            btn->setPosition({ax, adminY});
            actionMenu->addChild(btn, 4);
            ax -= 24.f;
        };
        addAdmin("GJ_deleteIcon_001.png", IdeaStatus::Rejected);
        addAdmin("GJ_completesIcon_001.png", IdeaStatus::Approved);
    }

    m_cards[idea.id] = CardRefs{card, voteCol, 0.f};
    return card;
}

void IdeasPanel::updateVisibleCards() {
    if (!m_scroll || !m_scroll->m_contentLayer) return;
    float const contentY = m_scroll->m_contentLayer->getPositionY();
    if (std::abs(contentY - m_lastCullY) < 0.25f) return;
    m_lastCullY = contentY;
    float const scrollH = m_scroll->getContentSize().height;
    for (auto& [id, refs] : m_cards) {
        if (!refs.card) continue;
        float const bot = refs.yBot + contentY;
        refs.card->setVisible(bot + kCardH >= -4.f && bot <= scrollH + 4.f);
    }
}

void IdeasPanel::rebuildList(bool resetScroll) {
    float prevOffset = 0.f;
    if (!resetScroll && m_scroll && m_scroll->m_contentLayer) {
        prevOffset = m_scroll->m_contentLayer->getPositionY()
            + m_scroll->m_contentLayer->getContentSize().height
            - m_scroll->getContentSize().height;
    }
    m_cards.clear();
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }
    m_scrollTargetSet = false;

    float const scrollInset = m_gdMode ? 0.f : 2.f;
    float const scrollW = m_listW - scrollInset * 2.f;
    float const scrollH = m_listH - scrollInset * 2.f;
    m_scroll = ScrollLayer::create({scrollW, scrollH});
    if (!m_scroll) return;
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({m_listX + scrollInset, m_listY + scrollInset});
    m_scroll->setStealingTouches(true);
    m_scroll->setID("paimon-ideas-scroll"_spr);
    this->addChild(m_scroll, 5);

    auto* content = m_scroll->m_contentLayer;
    if (m_ideas.empty()) {
        content->setContentSize({scrollW, scrollH});
        if (!m_loading) buildEmptyState(scrollW, scrollH, content);
        if (m_createBtn) {
            if (auto* img = m_createBtn->getNormalImage()) runBreathing(img, 0.06f, 1.6f, m_createImageScale);
        }
        return;
    }
    if (m_createBtn) stopBreathing(m_createBtn->getNormalImage(), m_createImageScale);

    float const cardW = scrollW;
    float const footerH = m_hasMore ? 26.f : 18.f;
    float const totalH = kCardGap + static_cast<float>(m_ideas.size()) * (kCardH + kCardGap) + footerH;
    float const contentH = std::max(scrollH, totalH);
    content->setContentSize({scrollW, contentH});

    // highest positive score in the loaded list gets a TOP badge
    std::string topId;
    int bestScore = 0;
    for (auto const& i : m_ideas) {
        int const s = i.likes - i.dislikes;
        if (s > bestScore) {
            bestScore = s;
            topId = i.id;
        }
    }
    if (m_ideas.size() < 2) topId.clear();

    float yTop = contentH - kCardGap;
    int index = 0;
    for (auto const& idea : m_ideas) {
        float const cardBot = yTop - kCardH;
        auto* card = buildCard(idea, cardW, index, idea.id == topId);
        card->setPosition({0.f, cardBot});
        content->addChild(card);
        if (auto it = m_cards.find(idea.id); it != m_cards.end()) {
            it->second.yBot = cardBot;
        }
        yTop = cardBot - kCardGap;
        ++index;
    }

    // footer: loading hint for infinite scroll or end-of-list marker
    auto* footer = makeBm(m_hasMore ? tx("Desliza para cargar más...", "Scroll to load more...")
                                    : tx("· Has llegado al final ·", "· You reached the end ·"),
        "chatFont.fnt", 0.5f, m_gdMode ? ccColor3B{255, 230, 195} : paimon::ui::palette::dim);
    if (m_gdMode) footer->setOpacity(190);
    footer->setPosition({scrollW / 2.f, footerH / 2.f + 2.f});
    content->addChild(footer);

    m_scrollTopShown = false;
    if (m_scrollTopBtn) {
        m_scrollTopBtn->setVisible(false);
        m_scrollTopBtn->setEnabled(false);
    }

    if (resetScroll) {
        m_scroll->moveToTop();
    } else {
        content->setPositionY(std::clamp(scrollH - contentH + prevOffset, scrollH - contentH, 0.f));
    }
    m_lastCullY = 1e9f;
    updateVisibleCards();
}

void IdeasPanel::refreshCardVotes(std::string const& ideaId, bool pop) {
    auto it = m_cards.find(ideaId);
    if (it == m_cards.end()) return;
    auto idea = std::find_if(m_ideas.begin(), m_ideas.end(), [&](IdeaItem const& i) { return i.id == ideaId; });
    if (idea == m_ideas.end()) return;
    auto& refs = it->second;
    if (!refs.card) return;

    CCPoint colPos{6.f, 0.f};
    if (refs.voteColumn) {
        colPos = refs.voteColumn->getPosition();
        refs.voteColumn->removeFromParent();
    }
    auto* col = buildVoteColumn(*idea, kCardH);
    col->setPosition(colPos);
    refs.card->addChild(col, 6);
    refs.voteColumn = col;

    if (pop) {
        if (auto* score = col->getChildByID("score"_spr)) runPop(score, 1.45f);
    }
    refreshStats();
}

void IdeasPanel::onQuickVote(std::string const& ideaId, int direction) {
    if (!hasVerifiedSession()) {
        PaimonNotify::show(
            tx("Verifica tu cuenta de GD en Paimbnails para votar.",
               "Verify your GD account in Paimbnails to vote."),
            NotificationIcon::Warning
        );
        paimon::modauth::showPanel();
        return;
    }
    if (m_votingIds.count(ideaId)) return;
    auto it = std::find_if(m_ideas.begin(), m_ideas.end(), [&](IdeaItem const& i) { return i.id == ideaId; });
    if (it == m_ideas.end()) return;

    int const prevVote = it->myVote;
    int const prevLikes = it->likes;
    int const prevDislikes = it->dislikes;
    int const value = prevVote == direction ? 0 : direction;

    // optimistic update; reverted if the server rejects it
    if (prevVote == 1) it->likes = std::max(0, it->likes - 1);
    if (prevVote == -1) it->dislikes = std::max(0, it->dislikes - 1);
    if (value == 1) ++it->likes;
    if (value == -1) ++it->dislikes;
    it->myVote = value;
    m_votingIds.insert(ideaId);
    refreshCardVotes(ideaId, true);

    WeakRef<IdeasPanel> self = this;
    IdeasService::get().voteIdea(ideaId, value,
        [self, ideaId, prevVote, prevLikes, prevDislikes](IdeaVoteResult const& res) {
            auto p = self.lock();
            if (!p || !p->getParent()) return;
            p->m_votingIds.erase(ideaId);
            auto item = std::find_if(p->m_ideas.begin(), p->m_ideas.end(),
                [&](IdeaItem const& i) { return i.id == ideaId; });
            if (item == p->m_ideas.end()) return;
            if (!res.ok) {
                item->myVote = prevVote;
                item->likes = prevLikes;
                item->dislikes = prevDislikes;
                p->refreshCardVotes(ideaId, false);
                PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
                if (res.needsAuth) paimon::modauth::showPanel();
                return;
            }
            item->likes = res.likes;
            item->dislikes = res.dislikes;
            item->myVote = res.myVote;
            p->refreshCardVotes(ideaId, false);
        });
}

void IdeasPanel::onOpenCreate() {
    if (!hasVerifiedSession()) {
        PaimonNotify::show(
            tx("Verifica tu cuenta de GD en Paimbnails para proponer una idea.",
               "Verify your GD account in Paimbnails to submit an idea."),
            NotificationIcon::Warning
        );
        paimon::modauth::showPanel();
        return;
    }
    WeakRef<IdeasPanel> self = this;
    if (auto* popup = CreateIdeaPopup::create([self](IdeaItem const&) {
            if (auto p = self.lock(); p && p->getParent()) {
                p->fetchIdeas(true);
            }
        })) {
        popup->show();
    }
}

void IdeasPanel::onOpenIdeaDetail(IdeaItem const& idea) {
    WeakRef<IdeasPanel> self = this;
    if (auto* popup = IdeaDetailPopup::create(idea, m_viewer, [self] {
            if (auto p = self.lock(); p && p->getParent()) p->fetchIdeas(true);
        })) {
        popup->show();
    }
}

void IdeasPanel::onQuickDecision(std::string const& ideaId, IdeaStatus status) {
    WeakRef<IdeasPanel> self = this;
    IdeasService::get().decideIdea(ideaId, status, "", [self, ideaId](IdeaSingleResult const& res) {
        auto p = self.lock();
        if (!p || !p->getParent()) return;
        if (!res.ok) {
            PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
            if (res.needsAuth) paimon::modauth::showPanel();
            return;
        }
        for (auto& item : p->m_ideas) {
            if (item.id == ideaId) {
                item = res.idea;
                break;
            }
        }
        p->rebuildList(false);
        p->refreshStats();
        PaimonNotify::show(
            res.idea.status == IdeaStatus::Approved
                ? tx("Marcada con Check (se implementará)", "Marked Check (will implement)")
                : tx("Marcada con X (no se implementará)", "Marked X (won't implement)"),
            NotificationIcon::Success
        );
    });
}

} // namespace paimon::ideas
