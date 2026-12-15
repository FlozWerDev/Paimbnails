#include "IdeasLayer.hpp"

#include "CreateIdeaPopup.hpp"
#include "IdeaDetailPopup.hpp"
#include "IdeaVotePopup.hpp"
#include "../../backgrounds/services/LayerBackgroundManager.hpp"
#include "../../liquid-glass/services/GlassDecorator.hpp"
#include "../../transitions/services/TransitionManager.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeText.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/cocos/touch_dispatcher/CCTouchDispatcher.h>
#include <algorithm>

using namespace cocos2d;
using namespace geode::prelude;

namespace paimon::ideas {

namespace {

constexpr int kPageSize = 24;

int listMenuPrio() {
    return CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2;
}

bool isInsideList(ScrollLayer* scroll, CCNode* node) {
    if (!scroll || !node || !node->getParent()) return false;
    auto const world = node->getParent()->convertToWorldSpace(node->getPosition());
    auto const local = scroll->convertToNodeSpace(world);
    return local.y >= 0.f && local.y <= scroll->getContentSize().height;
}

char const* sortLabel(IdeaSort sort) {
    switch (sort) {
        case IdeaSort::Top:    return tx("Orden: Top", "Sort: Top");
        case IdeaSort::Likes:  return tx("Orden: Likes", "Sort: Likes");
        case IdeaSort::Recent:
        default:               return tx("Orden: Recientes", "Sort: Recent");
    }
}

std::string truncatePreview(std::string const& raw, std::size_t maxChars = 110) {
    std::string single = raw;
    for (char& ch : single) {
        if (ch == '\n' || ch == '\r') ch = ' ';
    }
    if (single.size() <= maxChars) return single;
    std::string cut = paimon::text::sanitizeDisplayText(single, maxChars);
    return cut + "...";
}

CCNode* makeCompactVotePill(int likes, int dislikes, int myVote) {
    constexpr float kH = 18.f;
    auto* root = CCNode::create();
    root->setAnchorPoint({0.5f, 0.5f});

    auto* lIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_likesIcon_001.png");
    auto* dIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_dislikesIcon_001.png");

    auto* lLbl = CCLabelBMFont::create(fmt::format("{}", likes).c_str(), "bigFont.fnt");
    lLbl->setScale(0.28f);
    lLbl->setColor(paimon::ui::palette::success);

    auto* dLbl = CCLabelBMFont::create(fmt::format("{}", dislikes).c_str(), "bigFont.fnt");
    dLbl->setScale(0.28f);
    dLbl->setColor(paimon::ui::palette::danger);

    float const iconW = 11.f;
    float const lW = lLbl->getScaledContentSize().width;
    float const dW = dLbl->getScaledContentSize().width;
    float const totalW = 6.f + iconW + 2.5f + lW + 7.f + iconW + 2.5f + dW + 6.f;

    ccColor3B bgTint = myVote == 1 ? ccColor3B{24, 96, 48}
        : myVote == -1 ? ccColor3B{116, 32, 38}
        : ccColor3B{34, 40, 56};
    auto* bg = paimon::ui::makeInset({totalW, kH}, myVote == 0 ? 150 : 195, bgTint);
    bg->setPosition({0.f, 0.f});
    root->setContentSize({totalW, kH});
    root->addChild(bg, 0);

    float x = 6.f;
    if (lIcon) {
        float const longest = std::max(1.f, std::max(lIcon->getContentSize().width, lIcon->getContentSize().height));
        lIcon->setScale(iconW / longest);
        lIcon->setPosition({x + iconW / 2.f, kH / 2.f});
        root->addChild(lIcon, 2);
    }
    x += iconW + 2.5f;
    lLbl->setAnchorPoint({0.f, 0.5f});
    lLbl->setPosition({x, kH / 2.f});
    root->addChild(lLbl, 2);
    x += lW + 7.f;

    if (dIcon) {
        float const longest = std::max(1.f, std::max(dIcon->getContentSize().width, dIcon->getContentSize().height));
        dIcon->setScale(iconW / longest);
        dIcon->setPosition({x + iconW / 2.f, kH / 2.f});
        root->addChild(dIcon, 2);
    }
    x += iconW + 2.5f;
    dLbl->setAnchorPoint({0.f, 0.5f});
    dLbl->setPosition({x, kH / 2.f});
    root->addChild(dLbl, 2);

    return root;
}

CCNode* makeRepliesBadge(int count) {
    constexpr float kH = 18.f;
    auto* lbl = CCLabelBMFont::create(fmt::format("{}", count).c_str(), "bigFont.fnt");
    lbl->setScale(0.28f);
    lbl->setColor(paimon::ui::palette::info);
    float const iconW = 11.f;
    float const totalW = 6.f + iconW + 3.f + lbl->getScaledContentSize().width + 6.f;

    auto* root = CCNode::create();
    root->setContentSize({totalW, kH});
    root->setAnchorPoint({0.5f, 0.5f});

    auto* bg = paimon::ui::makeInset({totalW, kH}, 140, {28, 42, 62});
    bg->setPosition({0.f, 0.f});
    root->addChild(bg, 0);

    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_chatBtn_001.png")) {
        float const longest = std::max(1.f, std::max(icon->getContentSize().width, icon->getContentSize().height));
        icon->setScale(iconW / longest);
        icon->setPosition({6.f + iconW / 2.f, kH / 2.f});
        root->addChild(icon, 2);
    }
    lbl->setAnchorPoint({0.f, 0.5f});
    lbl->setPosition({6.f + iconW + 3.f, kH / 2.f});
    root->addChild(lbl, 2);
    return root;
}

CCNode* makeStatusTag(IdeaStatus status) {
    constexpr float kH = 16.f;
    char const* frame = status == IdeaStatus::Approved ? "GJ_completesIcon_001.png"
        : status == IdeaStatus::Rejected ? "GJ_deleteIcon_001.png"
        : "GJ_starsIcon_001.png";
    char const* label = status == IdeaStatus::Approved ? tx("Se implementara", "Approved")
        : status == IdeaStatus::Rejected ? tx("No se implementara", "Rejected")
        : tx("Pendiente", "Pending");
    ccColor3B bgTint = status == IdeaStatus::Approved ? ccColor3B{22, 92, 46}
        : status == IdeaStatus::Rejected ? ccColor3B{118, 30, 36}
        : ccColor3B{106, 78, 22};
    ccColor3B textColor = status == IdeaStatus::Approved ? paimon::ui::palette::success
        : status == IdeaStatus::Rejected ? paimon::ui::palette::danger
        : paimon::ui::palette::gold;

    auto* lbl = CCLabelBMFont::create(label, "bigFont.fnt");
    lbl->setScale(0.25f);
    lbl->setColor(textColor);
    float const iconW = 10.f;
    float const totalW = 5.f + iconW + 3.f + lbl->getScaledContentSize().width + 6.f;

    auto* root = CCNode::create();
    root->setContentSize({totalW, kH});
    root->setAnchorPoint({0.f, 0.5f});

    auto* bg = paimon::ui::makeInset({totalW, kH}, 185, bgTint);
    bg->setPosition({0.f, 0.f});
    root->addChild(bg, 0);

    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(frame)) {
        float const longest = std::max(1.f, std::max(icon->getContentSize().width, icon->getContentSize().height));
        icon->setScale(iconW / longest);
        icon->setPosition({5.f + iconW / 2.f, kH / 2.f});
        root->addChild(icon, 2);
    }
    lbl->setAnchorPoint({0.f, 0.5f});
    lbl->setPosition({5.f + iconW + 3.f, kH / 2.f});
    root->addChild(lbl, 2);
    return root;
}

} // namespace

IdeasLayer* IdeasLayer::create() {
    auto* ret = new IdeasLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CCScene* IdeasLayer::scene() {
    auto* sc = CCScene::create();
    if (auto* layer = IdeasLayer::create()) {
        sc->addChild(layer);
    }
    return sc;
}

void IdeasLayer::open() {
    if (auto* sc = scene()) {
        TransitionManager::get().pushScene(sc);
    }
}

IdeasLayer::~IdeasLayer() = default;

bool IdeasLayer::init() {
    if (!CCLayer::init()) return false;
    this->setKeypadEnabled(true);
    this->setTouchEnabled(true);
    this->setMouseEnabled(true);
    this->scheduleUpdate();

    buildChrome();
    refreshAuthStrip();
    fetchIdeas(true);
    return true;
}

void IdeasLayer::onExit() {
    paimon::ui::unfocusGeodeTextInputsRecursive(this);
    CCLayer::onExit();
}

void IdeasLayer::cleanup() {
    m_isExiting = true;
    this->unscheduleUpdate();
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    CCLayer::cleanup();
}

void IdeasLayer::onEnterTransitionDidFinish() {
    CCLayer::onEnterTransitionDidFinish();
    refreshAuthStrip();
}

void IdeasLayer::keyBackClicked() {
    onBack(nullptr);
}

bool IdeasLayer::scrollWheel(float x, float y) {
    if (paimon::configkit::queueWheelScroll(m_scroll, x, y, m_scrollTarget, m_scrollTargetSet)) {
        return true;
    }
    return CCLayer::scrollWheel(x, y);
}

void IdeasLayer::update(float dt) {
    paimon::configkit::stepWheelScroll(m_scroll, m_scrollTarget, m_scrollTargetSet, dt);
}

bool IdeasLayer::canDecideNow() const {
    return m_viewer.canDecide || localCanDecide();
}

void IdeasLayer::onBack(CCObject*) {
    if (m_isExiting) return;
    m_isExiting = true;
    CCDirector::get()->popSceneWithTransition(0.35f, PopTransition::kPopTransitionFade);
}

void IdeasLayer::onRefresh(CCObject*) {
    refreshAuthStrip();
    fetchIdeas(true);
}

void IdeasLayer::buildChrome() {
    auto const win = CCDirector::get()->getWinSize();
    float const top = win.height;
    bool const narrow = win.width < 500.f;
    WeakRef<IdeasLayer> self = this;

    if (!LayerBackgroundManager::get().applyBackground(this, "paimon_ideas")) {
        paimon::ui::decorateScene(this, {22, 40, 88}, true);
    }

    auto* window = NineSlice::create("GJ_square01.png");
    window->setContentSize({win.width - 16.f, win.height - 44.f});
    window->setAnchorPoint({0.f, 0.f});
    window->setPosition({8.f, 8.f});
    window->setID("paimon-ideas-window"_spr);
    this->addChild(window, 1);
    paimon::ui::addCorners(window, window->getContentSize(), SideArtStyle::PopupGold, 1.f);

    m_mainMenu = paimon::ui::makeZeroMenu("paimon-ideas-main-menu"_spr);
    this->addChild(m_mainMenu, 15);

    // Top bar
    auto* backBtn = paimon::ui::makeBackButton([self] {
        if (auto l = self.lock()) l->onBack(nullptr);
    });
    backBtn->setPosition({20.f, top - 18.f});
    backBtn->setScale(0.62f);
    backBtn->m_baseScale = 0.62f;
    m_mainMenu->addChild(backBtn);

    auto* title = CCLabelBMFont::create(tx("Ideas de Paimbnails", "Paimbnails Ideas"), "goldFont.fnt");
    title->setAnchorPoint({0.f, 0.5f});
    title->setPosition({40.f, top - 18.f});
    title->limitLabelWidth(narrow ? 140.f : 210.f, 0.68f, 0.30f);
    this->addChild(title, 10);

    auto* infoBtn = paimon::ui::makeInfoButton(
        tx("Buzon de Ideas", "Ideas Board"),
        tx("Propone nuevas funciones para <cy>Paimbnails</c>, responde a las ideas de otros jugadores y valoralas.\n\n"
           "- Pulsa el boton de <cg>Like</c> en cualquier idea o comentario para abrir el popup de <cg>Like / Dislike</c> (conteo separado).\n"
           "- <cy>flozwer</c> puede marcar ideas con <cg>Check</c> (se implementara) o <cr>X</c> (no se implementara) visible para todos.\n"
           "- Para prevenir spam y suplantacion de identidad, publicar, responder y votar requiere tu <cg>cuenta de GD verificada</c>.",
           "Suggest new features for <cy>Paimbnails</c>, reply to other players' ideas and vote on them.\n\n"
           "- Tap the <cg>Like</c> button on any idea or comment to open the <cg>Like / Dislike</c> popup (counted separately).\n"
           "- <cy>flozwer</c> can mark ideas with a <cg>Check</c> (will be implemented) or <cr>X</c> (won't be implemented) publicly.\n"
           "- To prevent spam and impersonation, posting, replying and voting require your <cg>verified GD account</c>."),
        0.65f
    );
    if (infoBtn) {
        infoBtn->setPosition({win.width - 20.f, top - 18.f});
        m_mainMenu->addChild(infoBtn);
    }

    auto* refreshBtn = paimon::ui::makeFrameButton("GJ_updateBtn_001.png", 0.52f, [self] {
        if (auto l = self.lock()) l->onRefresh(nullptr);
    });
    refreshBtn->setPosition({win.width - 46.f, top - 18.f});
    m_mainMenu->addChild(refreshBtn);

    auto* createBtn = paimon::ui::makeButton(
        tx("+ Nueva Idea", "+ New Idea"),
        [self] { if (auto l = self.lock()) l->onOpenCreate(); },
        paimon::ui::Btn::Green, narrow ? 82.f : 96.f, 0.52f
    );
    createBtn->setPosition({win.width - (narrow ? 102.f : 112.f), top - 18.f});
    m_mainMenu->addChild(createBtn);

    // Controls inside window
    float const padX = 18.f;
    float const innerW = win.width - padX * 2.f;
    float const controlsTop = top - 52.f;

    // Row 1: Filter bar (Todas | Pendientes | Aprobadas | Rechazadas) + Sort button
    buildFilterBar();

    float const sortW = narrow ? 88.f : 104.f;
    m_sortBtn = paimon::ui::makeButton(
        sortLabel(m_sort),
        [self] { if (auto l = self.lock()) l->onCycleSort(); },
        paimon::ui::Btn::Cyan, sortW, 0.44f, "bigFont.fnt"
    );
    m_sortBtn->setPosition({padX + innerW - sortW / 2.f, controlsTop - 4.f});
    m_mainMenu->addChild(m_sortBtn);

    // Row 2: Search bar + Auth banner
    float const searchY = controlsTop - 30.f;
    constexpr float kSearchScale = 0.88f;
    float const searchW = narrow ? innerW * 0.52f : innerW * 0.48f;
    m_searchInput = TextInput::create(searchW / kSearchScale,
        tx("Buscar ideas o autor...", "Search ideas or author..."), "chatFont.fnt");
    paimon::ui::enableUnicodeTextInput(m_searchInput, CommonFilter::Text);
    m_searchInput->setMaxCharCount(64);
    m_searchInput->setScale(kSearchScale);
    m_searchInput->setPosition({padX + searchW / 2.f, searchY});
    m_searchInput->setCallback([self](std::string const& text) {
        if (auto l = self.lock(); l && l->getParent()) {
            l->m_searchQuery = paimon::text::sanitizeDisplayText(text, 64);
            if (l->m_clearSearchBtn) l->m_clearSearchBtn->setVisible(!l->m_searchQuery.empty());
            l->fetchIdeas(true);
        }
    });
    this->addChild(m_searchInput, 10);

    m_clearSearchBtn = paimon::ui::makeFrameButton("GJ_deleteIcon_001.png", 0.44f, [self] {
        if (auto l = self.lock()) {
            l->m_searchQuery.clear();
            if (l->m_searchInput) l->m_searchInput->setString("");
            if (l->m_clearSearchBtn) l->m_clearSearchBtn->setVisible(false);
            l->fetchIdeas(true);
        }
    });
    m_clearSearchBtn->setPosition({padX + searchW + 12.f, searchY});
    m_clearSearchBtn->setVisible(false);
    m_mainMenu->addChild(m_clearSearchBtn);

    // Right side of Row 2: Auth Status
    m_authBar = CCNode::create();
    m_authBar->setPosition({padX + innerW, searchY});
    this->addChild(m_authBar, 10);

    m_authLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_authLabel->setAnchorPoint({1.f, 0.5f});
    m_authLabel->setPosition({0.f, 0.f});
    m_authBar->addChild(m_authLabel);

    m_verifyBtn = paimon::ui::makeButton(
        tx("Verificar", "Verify"),
        [] { paimon::modauth::showPanel(); },
        paimon::ui::Btn::Blue, 68.f, 0.44f, "bigFont.fnt"
    );
    m_verifyBtn->setPosition({padX + innerW - 34.f, searchY});
    m_verifyBtn->setVisible(false);
    m_mainMenu->addChild(m_verifyBtn);

    // Main List Inset
    m_listX = padX;
    m_listY = 16.f;
    m_listW = innerW;
    m_listH = std::max(80.f, (searchY - 16.f) - m_listY);

    m_listBg = paimon::ui::makeInset({m_listW, m_listH}, 65);
    m_listBg->setPosition({m_listX, m_listY});
    this->addChild(m_listBg, 2);
    paimon::glass::attachGlass(m_listBg, paimon::glass::GlassKind::Panel, paimon::glass::GlassScope::Popups);

    m_spinner = LoadingSpinner::create(28.f);
    if (m_spinner) {
        m_spinner->setPosition({m_listX + m_listW / 2.f, m_listY + m_listH / 2.f});
        m_spinner->setVisible(false);
        this->addChild(m_spinner, 12);
    }

    m_emptyLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_emptyLabel->setColor(paimon::ui::palette::muted);
    m_emptyLabel->setPosition({m_listX + m_listW / 2.f, m_listY + m_listH / 2.f});
    m_emptyLabel->setVisible(false);
    this->addChild(m_emptyLabel, 8);
}

void IdeasLayer::buildFilterBar() {
    if (m_filterBar) {
        m_filterBar->removeFromParent();
        m_filterBar = nullptr;
    }
    auto const win = CCDirector::get()->getWinSize();
    bool const narrow = win.width < 500.f;
    float const padX = 18.f;
    float const sortW = narrow ? 88.f : 104.f;
    float const filterW = (win.width - padX * 2.f) - sortW - 8.f;
    float const controlsTop = win.height - 52.f;

    WeakRef<IdeasLayer> self = this;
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
            if (auto l = self.lock(); l && l->getParent()) {
                l->m_filter = static_cast<IdeaFilter>(std::clamp(idx, 0, 3));
                l->buildFilterBar();
                l->fetchIdeas(true);
            }
        }
    );
    m_filterBar->setPosition({padX, controlsTop - 4.f - paimon::configkit::kTabBarHeight / 2.f});
    this->addChild(m_filterBar, 10);
}

void IdeasLayer::refreshAuthStrip() {
    auto const win = CCDirector::get()->getWinSize();
    float const padX = 18.f;
    float const innerW = win.width - padX * 2.f;
    float const maxAuthW = innerW * 0.42f;

    bool const verified = m_viewer.authenticated || hasVerifiedSession();
    bool const isFlozwer = canDecideNow();

    if (m_verifyBtn) m_verifyBtn->setVisible(!verified);
    if (!m_authLabel) return;

    if (isFlozwer) {
        m_authLabel->setString(tx("Admin flozwer: modo Check / X activo", "Admin flozwer: Check / X mode active"));
        m_authLabel->setColor(paimon::ui::palette::gold);
        m_authLabel->setPosition({0.f, 0.f});
        m_authLabel->limitLabelWidth(maxAuthW, 0.56f, 0.25f);
    } else if (verified) {
        std::string user = !m_viewer.username.empty() ? m_viewer.username : paimon::modauth::verifiedUsername();
        std::string msg = user.empty()
            ? tx("Sesion verificada", "Verified session")
            : fmt::format(fmt::runtime(tx("Verificado: {}", "Verified: {}")), user);
        m_authLabel->setString(msg.c_str());
        m_authLabel->setColor(paimon::ui::palette::success);
        m_authLabel->setPosition({0.f, 0.f});
        m_authLabel->limitLabelWidth(maxAuthW, 0.56f, 0.25f);
    } else {
        m_authLabel->setString(tx("Solo lectura:", "Read-only:"));
        m_authLabel->setColor(paimon::ui::palette::warning);
        m_authLabel->setPosition({-74.f, 0.f});
        m_authLabel->limitLabelWidth(std::max(50.f, maxAuthW - 76.f), 0.54f, 0.24f);
    }
}

void IdeasLayer::onCycleSort() {
    int next = (static_cast<int>(m_sort) + 1) % 3;
    m_sort = static_cast<IdeaSort>(next);
    if (m_sortBtn) {
        if (auto* spr = typeinfo_cast<ButtonSprite*>(m_sortBtn->getNormalImage())) {
            spr->setString(sortLabel(m_sort));
        }
    }
    fetchIdeas(true);
}

void IdeasLayer::fetchIdeas(bool reset) {
    if (reset) {
        m_offset = 0;
        m_hasMore = false;
    }
    m_loading = true;
    uint32_t const gen = ++m_fetchGeneration;
    if (m_spinner) m_spinner->setVisible(true);
    if (m_emptyLabel && reset) m_emptyLabel->setVisible(false);

    WeakRef<IdeasLayer> self = this;
    IdeasService::get().listIdeas(m_filter, m_sort, m_searchQuery, m_offset, kPageSize,
        [self, gen, reset](IdeaListResult const& res) {
            auto layer = self.lock();
            if (!layer || !layer->getParent() || layer->m_fetchGeneration != gen) return;
            layer->m_loading = false;
            if (layer->m_spinner) layer->m_spinner->setVisible(false);

            if (!res.ok) {
                PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
                layer->rebuildList(reset);
                return;
            }

            layer->m_viewer = res.viewer;
            layer->m_hasMore = res.hasMore;
            if (reset) {
                layer->m_ideas = res.ideas;
            } else {
                for (auto const& item : res.ideas) {
                    bool exists = std::any_of(layer->m_ideas.begin(), layer->m_ideas.end(),
                        [&](IdeaItem const& existing) { return existing.id == item.id; });
                    if (!exists) layer->m_ideas.push_back(item);
                }
            }
            layer->m_offset = static_cast<int>(layer->m_ideas.size());
            layer->refreshAuthStrip();
            layer->rebuildList(reset);
        });
}

void IdeasLayer::rebuildList(bool resetScroll) {
    float prevOffset = 0.f;
    if (!resetScroll && m_scroll && m_scroll->m_contentLayer) {
        prevOffset = m_scroll->m_contentLayer->getPositionY()
            + m_scroll->m_contentLayer->getContentSize().height
            - m_scroll->getContentSize().height;
    }
    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }
    m_scrollTargetSet = false;

    float const scrollW = m_listW - 8.f;
    float const scrollH = m_listH - 8.f;
    m_scroll = ScrollLayer::create({scrollW, scrollH});
    if (m_scroll) {
        m_scroll->setAnchorPoint({0.f, 0.f});
        m_scroll->setPosition({m_listX + 4.f, m_listY + 4.f});
        m_scroll->setStealingTouches(true);
        m_scroll->setID("paimon-ideas-scroll"_spr);
    }
    this->addChild(m_scroll, 5);

    auto* content = m_scroll->m_contentLayer;
    if (m_ideas.empty()) {
        content->setContentSize({scrollW, scrollH});
        if (m_emptyLabel) {
            m_emptyLabel->setString(m_loading
                ? tx("Cargando ideas...", "Loading ideas...")
                : tx("No hay ideas todavia. Publica la primera!", "No ideas yet. Post the first one!"));
            m_emptyLabel->limitLabelWidth(scrollW - 24.f, 0.44f, 0.22f);
            m_emptyLabel->setVisible(true);
        }
        return;
    }
    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    constexpr float kCardH = 58.f;
    constexpr float kGap = 5.f;
    float const cardW = scrollW - 4.f;
    float const loadMoreH = m_hasMore ? 30.f : 0.f;
    float const totalH = kGap + static_cast<float>(m_ideas.size()) * (kCardH + kGap) + loadMoreH;
    float const contentH = std::max(scrollH, totalH);
    content->setContentSize({scrollW, contentH});

    bool const showAdminControls = canDecideNow();
    WeakRef<IdeasLayer> self = this;
    float yTop = contentH - kGap;

    for (auto const& idea : m_ideas) {
        float const cardBot = yTop - kCardH;
        auto* card = CCNode::create();
        card->setContentSize({cardW, kCardH});
        card->setPosition({2.f, cardBot});
        content->addChild(card);

        ccColor3B bgTint = idea.status == IdeaStatus::Approved ? ccColor3B{16, 36, 24}
            : idea.status == IdeaStatus::Rejected ? ccColor3B{38, 18, 22}
            : ccColor3B{16, 20, 30};
        auto* cardBg = paimon::ui::makeInset({cardW, kCardH}, 115, bgTint);
        cardBg->setPosition({0.f, 0.f});
        card->addChild(cardBg, 0);

        auto* rowMenu = paimon::ui::makeZeroMenu();
        rowMenu->setTouchPriority(listMenuPrio());
        card->addChild(rowMenu, 5);

        // Full-card clickable overlay (behind action buttons) to open IdeaDetailPopup
        auto* hitNode = CCNode::create();
        hitNode->setContentSize({cardW, kCardH});
        auto* openBtn = CCMenuItemExt::createSpriteExtra(hitNode,
            [self, idea](CCMenuItemSpriteExtra* btn) {
                auto l = self.lock();
                if (!l || !isInsideList(l->m_scroll, btn)) return;
                l->onOpenIdeaDetail(idea);
            });
        openBtn->m_scaleMultiplier = 1.0f;
        openBtn->setPosition({cardW / 2.f, kCardH / 2.f});
        rowMenu->addChild(openBtn, 0);

        // Left: Status badge + Title + Description snippet + Author/Time
        auto* statusTag = makeStatusTag(idea.status);
        statusTag->setPosition({8.f, kCardH - 12.f});
        card->addChild(statusTag, 2);

        float const titleX = 8.f + statusTag->getContentSize().width + 6.f;
        float const rightReserved = showAdminControls ? 168.f : 122.f;
        float const titleMaxW = std::max(70.f, cardW - titleX - rightReserved);

        if (auto* titleLbl = paimon::ui::createUnicodeLabel(idea.title, "bigFont.fnt")) {
            titleLbl->setAnchorPoint({0.f, 0.5f});
            titleLbl->setColor(paimon::ui::palette::text);
            titleLbl->setLimitLabelWidth(titleMaxW, 0.36f, 0.18f);
            titleLbl->setPosition({titleX, kCardH - 12.f});
            card->addChild(titleLbl, 2);
        }

        std::string preview = truncatePreview(idea.description, 105);
        auto* descLbl = CCLabelBMFont::create(preview.c_str(), "chatFont.fnt");
        descLbl->setColor(paimon::ui::palette::muted);
        descLbl->limitLabelWidth(cardW - rightReserved - 16.f, 0.56f, 0.24f);
        descLbl->setAnchorPoint({0.f, 0.5f});
        descLbl->setPosition({8.f, kCardH / 2.f - 1.f});
        card->addChild(descLbl, 2);

        std::string meta = fmt::format("{}{}  -  {}",
            idea.username,
            idea.isAdminAuthor ? " [Admin]" : "",
            formatRelativeTimeMs(idea.createdAt));
        if (idea.status != IdeaStatus::Pending && !idea.decisionNote.empty()) {
            meta += fmt::format("  |  {}: {}", idea.decidedBy.empty() ? "flozwer" : idea.decidedBy,
                truncatePreview(idea.decisionNote, 36));
        }
        auto* metaLbl = CCLabelBMFont::create(meta.c_str(), "chatFont.fnt");
        metaLbl->setColor(idea.isAdminAuthor ? paimon::ui::palette::gold : paimon::ui::palette::dim);
        metaLbl->limitLabelWidth(cardW - rightReserved - 16.f, 0.48f, 0.22f);
        metaLbl->setAnchorPoint({0.f, 0.5f});
        metaLbl->setPosition({8.f, 11.f});
        card->addChild(metaLbl, 2);

        // Right-side action controls (top row: vote pill + reply count; bottom row: admin Check / X if flozwer)
        float rightX = cardW - 8.f;
        float const topControlY = showAdminControls ? (kCardH - 16.f) : (kCardH / 2.f);

        auto* repBadge = makeRepliesBadge(idea.commentCount);
        auto* repBtn = CCMenuItemExt::createSpriteExtra(repBadge,
            [self, idea](CCMenuItemSpriteExtra* btn) {
                auto l = self.lock();
                if (!l || !isInsideList(l->m_scroll, btn)) return;
                l->onOpenIdeaDetail(idea);
            });
        repBtn->m_scaleMultiplier = 1.06f;
        repBtn->setPosition({rightX - repBadge->getContentSize().width / 2.f, topControlY});
        rowMenu->addChild(repBtn, 3);
        rightX -= repBadge->getContentSize().width + 5.f;

        auto* voteFace = makeCompactVotePill(idea.likes, idea.dislikes, idea.myVote);
        auto* voteBtn = CCMenuItemExt::createSpriteExtra(voteFace,
            [self, ideaId = idea.id](CCMenuItemSpriteExtra* btn) {
                auto l = self.lock();
                if (!l || !isInsideList(l->m_scroll, btn)) return;
                l->onOpenIdeaVote(ideaId);
            });
        voteBtn->m_scaleMultiplier = 1.06f;
        voteBtn->setPosition({rightX - voteFace->getContentSize().width / 2.f, topControlY});
        rowMenu->addChild(voteBtn, 3);

        if (showAdminControls) {
            float const adminY = 16.f;
            float ax = cardW - 18.f;

            if (auto* xSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_deleteIcon_001.png")) {
                xSpr->setScale(0.55f);
                auto* xBtn = CCMenuItemExt::createSpriteExtra(xSpr,
                    [self, ideaId = idea.id](CCMenuItemSpriteExtra* btn) {
                        auto l = self.lock();
                        if (!l || !isInsideList(l->m_scroll, btn)) return;
                        l->onQuickDecision(ideaId, IdeaStatus::Rejected);
                    });
                xBtn->setPosition({ax, adminY});
                rowMenu->addChild(xBtn, 4);
                ax -= 24.f;
            }
            if (auto* checkSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_completesIcon_001.png")) {
                checkSpr->setScale(0.55f);
                auto* checkBtn = CCMenuItemExt::createSpriteExtra(checkSpr,
                    [self, ideaId = idea.id](CCMenuItemSpriteExtra* btn) {
                        auto l = self.lock();
                        if (!l || !isInsideList(l->m_scroll, btn)) return;
                        l->onQuickDecision(ideaId, IdeaStatus::Approved);
                    });
                checkBtn->setPosition({ax, adminY});
                rowMenu->addChild(checkBtn, 4);
            }
        }

        yTop = cardBot - kGap;
    }

    if (m_hasMore) {
        auto* moreMenu = paimon::ui::makeZeroMenu();
        moreMenu->setTouchPriority(listMenuPrio());
        content->addChild(moreMenu, 5);
        auto* moreBtn = paimon::ui::makeButton(
            tx("Cargar mas ideas", "Load more ideas"),
            [self] {
                if (auto l = self.lock(); l && !l->m_loading) l->fetchIdeas(false);
            },
            paimon::ui::Btn::Blue, 136.f, 0.48f
        );
        moreBtn->setPosition({scrollW / 2.f, 15.f});
        moreMenu->addChild(moreBtn);
    }

    if (resetScroll) {
        m_scroll->moveToTop();
    } else {
        content->setPositionY(std::clamp(scrollH - contentH + prevOffset, scrollH - contentH, 0.f));
    }
}

void IdeasLayer::onOpenCreate() {
    if (!hasVerifiedSession()) {
        PaimonNotify::show(
            tx("Verifica tu cuenta de GD en Paimbnails para proponer una idea.",
               "Verify your GD account in Paimbnails to submit an idea."),
            NotificationIcon::Warning
        );
        paimon::modauth::showPanel();
        return;
    }
    WeakRef<IdeasLayer> self = this;
    if (auto* popup = CreateIdeaPopup::create([self](IdeaItem const&) {
            if (auto l = self.lock(); l && l->getParent()) l->fetchIdeas(true);
        })) {
        popup->show();
    }
}

void IdeasLayer::onOpenIdeaDetail(IdeaItem const& idea) {
    WeakRef<IdeasLayer> self = this;
    if (auto* popup = IdeaDetailPopup::create(idea, m_viewer, [self] {
            if (auto l = self.lock(); l && l->getParent()) l->fetchIdeas(true);
        })) {
        popup->show();
    }
}

void IdeasLayer::onOpenIdeaVote(std::string const& ideaId) {
    auto it = std::find_if(m_ideas.begin(), m_ideas.end(),
        [&](IdeaItem const& i) { return i.id == ideaId; });
    if (it == m_ideas.end()) return;

    WeakRef<IdeasLayer> self = this;
    if (auto* popup = IdeaVotePopup::create(
            IdeaVotePopup::TargetKind::Idea,
            it->id,
            it->likes,
            it->dislikes,
            it->myVote,
            [self, ideaId](int likes, int dislikes, int myVote) {
                if (auto l = self.lock(); l && l->getParent()) {
                    for (auto& item : l->m_ideas) {
                        if (item.id == ideaId) {
                            item.likes = likes;
                            item.dislikes = dislikes;
                            item.myVote = myVote;
                            break;
                        }
                    }
                    l->rebuildList(false);
                }
            })) {
        popup->show();
    }
}

void IdeasLayer::onQuickDecision(std::string const& ideaId, IdeaStatus status) {
    WeakRef<IdeasLayer> self = this;
    IdeasService::get().decideIdea(ideaId, status, "", [self, ideaId](IdeaSingleResult const& res) {
        auto l = self.lock();
        if (!l || !l->getParent()) return;
        if (!res.ok) {
            PaimonNotify::show(res.error.c_str(), NotificationIcon::Error);
            if (res.needsAuth) paimon::modauth::showPanel();
            return;
        }
        for (auto& item : l->m_ideas) {
            if (item.id == ideaId) {
                item = res.idea;
                break;
            }
        }
        l->rebuildList(false);
        PaimonNotify::show(
            res.idea.status == IdeaStatus::Approved
                ? tx("Marcada con Check (se implementara)", "Marked Check (will implement)")
                : tx("Marcada con X (no se implementara)", "Marked X (won't implement)"),
            NotificationIcon::Success
        );
    });
}

} // namespace paimon::ideas
