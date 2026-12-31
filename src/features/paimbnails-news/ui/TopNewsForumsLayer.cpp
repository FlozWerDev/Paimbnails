#include "TopNewsForumsLayer.hpp"

#include "JoinPrivateForumPopup.hpp"
#include "SuggestNewsForumPopup.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/AccountVerifier.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/UnicodeLabel.hpp"
#include "../../backgrounds/services/LayerBackgroundManager.hpp"
#include "../../transitions/services/TransitionManager.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GJListLayer.hpp>
#include <Geode/binding/MenuLayer.hpp>
#include <Geode/cocos/touch_dispatcher/CCTouchDispatcher.h>
#include <Geode/ui/LazySprite.hpp>
#include <algorithm>
#include <cctype>

using namespace cocos2d;
using namespace geode::prelude;
using paimon::loc::tr;

namespace paimon::news {

namespace {

using paimon::loc::tx;

// Same metrics/colors GD uses for its brown list layers (Level Browser, Leaderboards).
constexpr float kListW = 356.f;
constexpr float kListH = 172.f;
constexpr float kRowHeight = 50.f;
constexpr float kIconSize = 32.f;
constexpr ccColor4B kListColor = {191, 114, 62, 255};
constexpr ccColor4B kRowDark = {161, 88, 44, 255};
constexpr ccColor4B kRowLight = {194, 114, 62, 255};
constexpr ccColor3B kPrivateBadgeColor{95, 230, 255};

std::string toLowerCopy(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

int rowMenuTouchPrio() {
    return CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2;
}

// Rows scrolled out of the clipped list must not react to touches.
bool isInsideList(ScrollLayer* scroll, CCNode* node) {
    if (!scroll || !node || !node->getParent()) return false;
    auto const world = node->getParent()->convertToWorldSpace(node->getPosition());
    auto const local = scroll->convertToNodeSpace(world);
    return local.y >= 0.f && local.y <= scroll->getContentSize().height;
}

} // namespace

TopNewsForumsLayer* TopNewsForumsLayer::create(SelectChannelCallback onSelectChannel) {
    auto* ret = new TopNewsForumsLayer();
    if (ret && ret->init(std::move(onSelectChannel))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CCScene* TopNewsForumsLayer::scene(SelectChannelCallback onSelectChannel) {
    auto* scene = CCScene::create();
    if (auto* layer = TopNewsForumsLayer::create(std::move(onSelectChannel))) {
        scene->addChild(layer);
    }
    return scene;
}

void TopNewsForumsLayer::open(SelectChannelCallback onSelectChannel) {
    if (auto* sc = scene(std::move(onSelectChannel))) {
        TransitionManager::get().pushScene(sc);
    }
}

bool TopNewsForumsLayer::init(SelectChannelCallback onSelectChannel) {
    if (!CCLayer::init()) return false;
    m_onSelectChannel = std::move(onSelectChannel);

    this->setKeypadEnabled(true);
    this->setTouchEnabled(true);
    this->setTouchMode(kCCTouchesOneByOne);
    this->setTouchPriority(0);

    buildChrome();
    refreshAuthBanner();

    m_providers = NewsService::get().topProviders();
    rebuildList();
    loadTop(true);
    return true;
}

TopNewsForumsLayer::~TopNewsForumsLayer() {
    if (m_alive) *m_alive = false;
}

void TopNewsForumsLayer::onExit() {
    paimon::ui::unfocusGeodeTextInputsRecursive(this);
    CCLayer::onExit();
}

void TopNewsForumsLayer::cleanup() {
    m_isExiting = true;
    if (m_alive) *m_alive = false;
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    CCLayer::cleanup();
}

void TopNewsForumsLayer::onEnterTransitionDidFinish() {
    CCLayer::onEnterTransitionDidFinish();
    refreshAuthBanner();
}

void TopNewsForumsLayer::keyBackClicked() {
    onBack(nullptr);
}

void TopNewsForumsLayer::onBack(CCObject*) {
    if (m_isExiting) return;
    m_isExiting = true;
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    CCDirector::get()->popSceneWithTransition(0.4f, PopTransition::kPopTransitionFade);
}

void TopNewsForumsLayer::onRefresh(CCObject*) {
    refreshAuthBanner();
    if (m_showingAdminHidden && paimon::modauth::isVerified(true)) {
        loadAdminHidden(true);
    } else {
        m_showingAdminHidden = false;
        loadTop(true);
    }
}

void TopNewsForumsLayer::onOpenAuth() {
    paimon::modauth::showPanel();
}

void TopNewsForumsLayer::onOpenSuggestPopup() {
    auto alive = m_alive;
    if (auto* popup = SuggestNewsForumPopup::create([alive, this] {
            if (!alive || !*alive || m_isExiting) return;
            loadTop(true);
        })) {
        paimon::configkit::showAbove(popup, this);
    }
}

void TopNewsForumsLayer::onOpenJoinCodePopup() {
    auto alive = m_alive;
    if (auto* popup = JoinPrivateForumPopup::create([alive, this](NewsProvider const& provider) {
            if (!alive || !*alive || m_isExiting) return;
            onOpenForum(provider);
        })) {
        paimon::configkit::showAbove(popup, this);
    }
}

void TopNewsForumsLayer::buildChrome() {
    auto const winSize = CCDirector::get()->getWinSize();

    if (!LayerBackgroundManager::get().applyBackground(this, "top_news_forums")) {
        paimon::ui::decorateScene(this, {0, 102, 255}, true);
    }

    auto alive = m_alive;
    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    menu->setID("top-news-menu"_spr);
    this->addChild(menu, 15);

    // Back arrow (top-left), like every GD browser layer
    if (auto* backSpr = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png")) {
        auto* backBtn = CCMenuItemSpriteExtra::create(
            backSpr, this, menu_selector(TopNewsForumsLayer::onBack));
        backBtn->setPosition({25.f, winSize.height - 25.f});
        menu->addChild(backBtn);
    }

    // Refresh (bottom-right), same spot as LevelBrowserLayer
    if (auto* refreshSpr = CCSprite::createWithSpriteFrameName("GJ_updateBtn_001.png")) {
        auto* refreshBtn = CCMenuItemSpriteExtra::create(
            refreshSpr, this, menu_selector(TopNewsForumsLayer::onRefresh));
        refreshBtn->setPosition({winSize.width - 26.f, 26.f});
        menu->addChild(refreshBtn);
    }

    // Info (bottom-left)
    if (auto* infoBtn = paimon::ui::makeInfoButton(
            tr("pai.news.top.info_title", "Top Foros de Noticias"),
            tr("pai.news.top.info",
               "Vota por tus canales de noticias favoritos con <cy>Fav</c> (+1).\n\n"
               "Usa <cg>Sugerir</c> para proponer un canal público o privado, o <cb>Código</c> "
               "para unirte a un foro privado usando el código de <cy>/code</c>.\n\n"
               "Para prevenir spam de bots e inyecciones, solo pueden votar o sugerir usuarios con "
               "<cg>cuenta de Geometry Dash</c> verificada en <cy>Paimbnails</c>."))) {
        infoBtn->setPosition({25.f, 25.f});
        menu->addChild(infoBtn);
    }

    // Page count, top-right corner in goldFont like "1 to 10 of 20"
    m_countLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_countLabel->setAnchorPoint({1.f, 1.f});
    m_countLabel->setScale(0.45f);
    m_countLabel->setPosition({winSize.width - 7.f, winSize.height - 3.f});
    this->addChild(m_countLabel, 10);

    // Native GD brown list with table frame + title
    float const listX = (winSize.width - kListW) / 2.f;
    float const listY = 48.f;
    m_listLayer = GJListLayer::create(
        nullptr, tr("pai.news.top.title", "Top Foros de Noticias").c_str(),
        kListColor, kListW, kListH, 0);
    m_listLayer->setPosition({listX, listY});
    this->addChild(m_listLayer, 5);

    m_spinner = LoadingSpinner::create(30.f);
    if (m_spinner) {
        m_spinner->setPosition({kListW / 2.f, kListH / 2.f});
        m_spinner->setVisible(false);
        m_listLayer->addChild(m_spinner, 20);
    }

    m_emptyLabel = CCLabelBMFont::create(
        tr("pai.news.top.empty", "No se encontraron foros").c_str(), "bigFont.fnt");
    m_emptyLabel->setScale(0.5f);
    m_emptyLabel->setPosition({kListW / 2.f, kListH / 2.f});
    m_emptyLabel->setVisible(false);
    m_listLayer->addChild(m_emptyLabel, 15);

    // Search field above the list, between the back and info buttons
    float const searchW = 220.f;
    m_searchInput = TextInput::create(searchW,
        tr("pai.news.top.search", "Buscar foro o servidor...").c_str(), "bigFont.fnt");
    if (m_searchInput) {
        m_searchInput->setScale(0.78f);
        m_searchInput->setMaxCharCount(40);
        paimon::ui::enableUnicodeTextInput(m_searchInput, CommonFilter::Text);
        m_searchInput->setPosition({winSize.width / 2.f, winSize.height - 20.f});
        m_searchInput->setCallback([alive, this](std::string const& text) {
            if (!alive || !*alive) return;
            m_searchQuery = toLowerCopy(text);
            if (m_clearSearchButton) {
                m_clearSearchButton->setVisible(!m_searchQuery.empty());
            }
            rebuildList();
        });
        this->addChild(m_searchInput, 10);
    }

    if (auto* clearSpr = CCSprite::createWithSpriteFrameName("GJ_deleteIcon_001.png")) {
        clearSpr->setScale(0.55f);
        auto* clearBtn = CCMenuItemExt::createSpriteExtra(clearSpr, [alive, this](CCMenuItemSpriteExtra*) {
            if (!alive || !*alive) return;
            m_searchQuery.clear();
            if (m_searchInput) m_searchInput->setString("");
            if (m_clearSearchButton) m_clearSearchButton->setVisible(false);
            rebuildList();
        });
        clearBtn->setPosition({winSize.width / 2.f + searchW * 0.39f + 16.f, winSize.height - 20.f});
        clearBtn->setVisible(false);
        menu->addChild(clearBtn);
        m_clearSearchButton = clearBtn;
    }

    // Action pills row between search input and list title bar
    m_suggestButton = paimon::ui::makeButton(
        tr("pai.news.top.suggest_btn", "Sugerir").c_str(),
        [alive, this] {
            if (alive && *alive) onOpenSuggestPopup();
        },
        paimon::ui::Btn::Green, 88.f, 0.50f, "goldFont.fnt"
    );
    if (m_suggestButton) {
        m_suggestButton->setID("top-news-suggest-btn"_spr);
        menu->addChild(m_suggestButton);
    }

    m_codeButton = paimon::ui::makeButton(
        tr("pai.news.top.code_btn", "Código").c_str(),
        [alive, this] {
            if (alive && *alive) onOpenJoinCodePopup();
        },
        paimon::ui::Btn::Cyan, 84.f, 0.50f, "goldFont.fnt"
    );
    if (m_codeButton) {
        m_codeButton->setID("top-news-code-btn"_spr);
        menu->addChild(m_codeButton);
    }

    m_hiddenToggleButton = paimon::ui::makeButton(
        tr("pai.news.top.hidden_btn", "Ocultos").c_str(),
        [alive, this] {
            if (alive && *alive) toggleAdminHiddenView();
        },
        paimon::ui::Btn::Gray, 88.f, 0.50f, "goldFont.fnt"
    );
    if (m_hiddenToggleButton) {
        m_hiddenToggleButton->setID("top-news-admin-hidden-btn"_spr);
        m_hiddenToggleButton->setVisible(false);
        menu->addChild(m_hiddenToggleButton);
    }
    layoutActionRow();

    // Account status, centered under the list
    m_authNode = CCNode::create();
    m_authNode->setPosition({winSize.width / 2.f, 15.f});
    this->addChild(m_authNode, 10);

    m_authLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_authNode->addChild(m_authLabel);

    auto* authMenu = CCMenu::create();
    authMenu->setPosition({0.f, 0.f});
    m_authNode->addChild(authMenu);

    auto* verifySpr = ButtonSprite::create(
        tr("pai.news.top.verify_btn", "Verificar").c_str(), "goldFont.fnt", "GJ_button_01.png", 0.8f);
    verifySpr->setScale(0.6f);
    m_verifyButton = CCMenuItemExt::createSpriteExtra(verifySpr, [alive, this](CCMenuItemSpriteExtra*) {
        if (alive && *alive) onOpenAuth();
    });
    authMenu->addChild(m_verifyButton);
}

void TopNewsForumsLayer::layoutActionRow() {
    auto const winSize = CCDirector::get()->getWinSize();
    std::vector<CCMenuItem*> rowItems;
    if (m_suggestButton && m_suggestButton->isVisible()) {
        m_suggestButton->setScale(0.50f);
        m_suggestButton->m_baseScale = 0.50f;
        rowItems.push_back(m_suggestButton);
    }
    if (m_codeButton && m_codeButton->isVisible()) {
        m_codeButton->setScale(0.50f);
        m_codeButton->m_baseScale = 0.50f;
        rowItems.push_back(m_codeButton);
    }
    if (m_hiddenToggleButton && m_hiddenToggleButton->isVisible()) {
        m_hiddenToggleButton->setScale(0.50f);
        m_hiddenToggleButton->m_baseScale = 0.50f;
        rowItems.push_back(m_hiddenToggleButton);
    }
    float const halfW = kListW * 0.5f;
    paimon::ui::layoutButtonRow(
        rowItems,
        winSize.width * 0.5f - halfW,
        winSize.width * 0.5f + halfW,
        winSize.height - 46.f,
        8.f,
        paimon::ui::RowAlign::Center
    );
}

void TopNewsForumsLayer::refreshAuthBanner() {
    if (!m_authLabel) return;

    auto const acc = AccountVerifier::get().verify();
    std::string reason;
    bool const eligible = paimon::modauth::hasVerifiedVoteEligibility(&reason);
    bool const isAdmin = paimon::modauth::isVerified(true);

    if (!isAdmin && m_showingAdminHidden) {
        m_showingAdminHidden = false;
        m_hiddenProviders.clear();
        NewsService::get().clearAdminHiddenProviders();
    }
    if (m_hiddenToggleButton) {
        m_hiddenToggleButton->setVisible(isAdmin);
        m_hiddenToggleButton->setEnabled(isAdmin);
        float const base = m_hiddenToggleButton->m_baseScale;
        paimon::ui::setButtonSkin(
            m_hiddenToggleButton,
            m_showingAdminHidden ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray
        );
        m_hiddenToggleButton->updateSprite();
        m_hiddenToggleButton->setScale(base);
        m_hiddenToggleButton->m_baseScale = base;
    }
    layoutActionRow();

    bool showVerify = false;
    if (eligible) {
        m_authLabel->setString(fmt::format(fmt::runtime(tx("Verificado: {}", "Verified: {}")), acc.username).c_str());
    } else if (!acc.loggedIn()) {
        m_authLabel->setString(tx("Inicia sesion en GD para votar", "Log in to GD to vote"));
    } else {
        m_authLabel->setString(tx("Cuenta sin verificar (solo lectura)", "Unverified account (read-only)"));
        showVerify = true;
    }

    m_authLabel->limitLabelWidth(showVerify ? 230.f : 300.f, 0.5f, 0.2f);
    float const labelW = m_authLabel->getScaledContentSize().width;

    if (m_verifyButton) {
        m_verifyButton->setVisible(showVerify);
        float const btnW = m_verifyButton->getScaledContentSize().width;
        if (showVerify) {
            float const total = labelW + 8.f + btnW;
            m_authLabel->setPosition({-total / 2.f + labelW / 2.f, 0.f});
            m_verifyButton->setPosition({total / 2.f - btnW / 2.f, 0.f});
        } else {
            m_authLabel->setPosition({0.f, 0.f});
        }
    } else {
        m_authLabel->setPosition({0.f, 0.f});
    }
    refreshSummaryStats();
}

void TopNewsForumsLayer::refreshSummaryStats() {
    if (!m_countLabel) return;
    if (m_showingAdminHidden) {
        m_countLabel->setString(
            fmt::format(fmt::runtime(tx("{} Ocultos (Admin)", "{} Hidden (Admin)")), m_hiddenProviders.size()).c_str()
        );
        return;
    }
    int totalVotes = 0;
    for (auto const& p : m_providers) totalVotes += std::max(0, p.favoritesCount);
    m_countLabel->setString(
        fmt::format(fmt::runtime(tx("{} Foros - {} Favs", "{} Forums - {} Favs")), m_providers.size(), totalVotes).c_str());
}

void TopNewsForumsLayer::loadTop(bool force) {
    if (m_loading) return;
    m_loading = true;
    if (m_spinner) m_spinner->setVisible(true);
    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    auto alive = m_alive;
    NewsService::get().fetchTopProviders(force, [alive, this](bool ok, std::vector<NewsProvider> const& list) {
        if (!alive || !*alive || m_isExiting) return;
        m_loading = false;
        if (m_spinner) m_spinner->setVisible(false);

        if (!list.empty()) {
            m_providers = list;
        }
        refreshAuthBanner();
        rebuildList();
        if (!ok) {
            PaimonNotify::show(
                tx("No se pudo actualizar el top (mostrando cache)", "Could not refresh top list (showing cache)"),
                NotificationIcon::Warning
            );
        }
    });
}

void TopNewsForumsLayer::loadAdminHidden(bool force) {
    if (!paimon::modauth::isVerified(true)) {
        m_showingAdminHidden = false;
        m_hiddenProviders.clear();
        refreshAuthBanner();
        rebuildList();
        return;
    }
    if (m_loading) return;
    m_loading = true;
    if (m_spinner) m_spinner->setVisible(true);
    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    auto alive = m_alive;
    NewsService::get().fetchAdminHiddenProviders(force, [alive, this](bool ok, std::vector<NewsProvider> const& list) {
        if (!alive || !*alive || m_isExiting) return;
        m_loading = false;
        if (m_spinner) m_spinner->setVisible(false);

        if (!paimon::modauth::isVerified(true)) {
            m_showingAdminHidden = false;
            m_hiddenProviders.clear();
            refreshAuthBanner();
            rebuildList();
            return;
        }

        if (ok) {
            m_hiddenProviders = list;
        } else {
            PaimonNotify::show(
                tr("pai.news.admin_hidden.err", "No se pudieron cargar los foros ocultos."),
                NotificationIcon::Warning
            );
        }
        refreshAuthBanner();
        rebuildList();
    });
}

void TopNewsForumsLayer::toggleAdminHiddenView() {
    if (!paimon::modauth::isVerified(true)) {
        m_showingAdminHidden = false;
        m_hiddenProviders.clear();
        refreshAuthBanner();
        rebuildList();
        PaimonNotify::show(
            tr("pai.news.admin_hidden.denied", "Solo administradores de Paimbnails pueden ver foros ocultos."),
            NotificationIcon::Warning
        );
        return;
    }

    m_showingAdminHidden = !m_showingAdminHidden;
    refreshAuthBanner();
    rebuildList();
    if (m_showingAdminHidden) {
        loadAdminHidden(true);
    } else {
        loadTop(false);
    }
}

CCNode* TopNewsForumsLayer::createServerIcon(NewsProvider const& provider) {
    auto* container = CCNode::create();
    container->setContentSize({kIconSize, kIconSize});
    container->setAnchorPoint({0.5f, 0.5f});

    if (!provider.iconUrl.empty()) {
        auto* sprite = LazySprite::create({kIconSize, kIconSize}, false);
        sprite->setPosition({kIconSize * 0.5f, kIconSize * 0.5f});
        sprite->setOpacity(0);
        // Capture SafeNodeHandle rather than raw pointer or Geode WeakRef.
        paimon::SafeNodeHandle<LazySprite> spriteHandle(sprite);
        sprite->setLoadCallback([spriteHandle](Result<> res) {
            if (paimon::isRuntimeShuttingDown() || !res.isOk()) return;
            auto target = spriteHandle.lock();
            if (!target || !target->getParent()) return;
            auto const sz = target->getContentSize();
            if (sz.width <= 0.f || sz.height <= 0.f) return;
            target->setScale(std::min(kIconSize / sz.width, kIconSize / sz.height));
            target->runAction(CCFadeIn::create(0.2f));
        });
        sprite->loadFromUrl(provider.iconUrl);
        container->addChild(sprite);
    } else {
        std::string initial = "?";
        if (!provider.name.empty()) {
            auto c0 = static_cast<unsigned char>(provider.name[0]);
            if (c0 < 0x80) initial = std::string(1, static_cast<char>(std::toupper(c0)));
        }
        auto* letter = CCLabelBMFont::create(initial.c_str(), "bigFont.fnt");
        letter->setPosition({kIconSize * 0.5f, kIconSize * 0.5f});
        letter->setScale(0.8f);
        container->addChild(letter);
    }
    return container;
}

CCNode* TopNewsForumsLayer::createForumRow(NewsProvider const& provider, float width, std::size_t index) {
    int const rank = provider.rank > 0 ? provider.rank : static_cast<int>(index + 1);
    bool const isHiddenRow = provider.adminAudit || provider.isPrivate;

    // Plain alternating GD list cell
    auto* row = CCLayerColor::create(index % 2 == 0 ? kRowDark : kRowLight, width, kRowHeight);
    row->setAnchorPoint({0.f, 0.f});

    auto* separator = CCLayerColor::create({0, 0, 0, 60}, width, 1.f);
    row->addChild(separator, 1);

    // Rank number, like the leaderboard cells
    auto* rankLbl = CCLabelBMFont::create(std::to_string(rank).c_str(), "goldFont.fnt");
    rankLbl->limitLabelWidth(26.f, 0.7f, 0.3f);
    rankLbl->setPosition({18.f, kRowHeight * 0.5f});
    row->addChild(rankLbl, 2);

    if (auto* icon = createServerIcon(provider)) {
        icon->setPosition({52.f, kRowHeight * 0.5f});
        row->addChild(icon, 2);
    }

    float const textLeft = 76.f;
    float const textMaxW = std::max(50.f, width - textLeft - 150.f);

    std::string displayTitle = isHiddenRow ? fmt::format("[PRIV] {}", provider.name) : provider.name;
    auto* titleLbl = CCLabelBMFont::create(displayTitle.c_str(), "bigFont.fnt");
    titleLbl->setAnchorPoint({0.f, 0.5f});
    if (isHiddenRow) titleLbl->setColor(kPrivateBadgeColor);
    titleLbl->limitLabelWidth(textMaxW, 0.55f, 0.2f);
    titleLbl->setPosition({textLeft, 32.f});
    row->addChild(titleLbl, 2);

    std::string sub;
    if (!provider.channelName.empty()) {
        sub = "#" + provider.channelName;
        if (!provider.guildName.empty() && provider.guildName != provider.name) {
            sub += " - " + provider.guildName;
        }
    } else {
        sub = fmt::format("ID {}", provider.channelId);
    }
    auto* subLbl = CCLabelBMFont::create(sub.c_str(), "goldFont.fnt");
    subLbl->setAnchorPoint({0.f, 0.5f});
    subLbl->limitLabelWidth(textMaxW, 0.45f, 0.2f);
    subLbl->setPosition({textLeft, 15.f});
    row->addChild(subLbl, 2);

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    menu->setTouchPriority(rowMenuTouchPrio());
    row->addChild(menu, 5);

    auto alive = m_alive;
    std::string cid = provider.channelId;

    // "Leer" -> standard green GD button (same as "View" in level cells)
    auto* openSpr = ButtonSprite::create(
        tr("pai.news.top.open", "Leer").c_str(), "bigFont.fnt", "GJ_button_01.png", 0.8f);
    openSpr->setScale(0.6f);
    auto* openBtn = CCMenuItemExt::createSpriteExtra(
        openSpr, [alive, this, provider](CCMenuItemSpriteExtra* btn) {
            if (alive && *alive && isInsideList(m_scroll, btn)) onOpenForum(provider);
        }
    );
    float const openW = openSpr->getScaledContentSize().width;
    openBtn->setPosition({width - 10.f - openW / 2.f, kRowHeight * 0.5f});
    menu->addChild(openBtn);

    if (isHiddenRow) {
        // Hidden private forums do not have public Fav votes; show member count instead.
        float const infoRight = width - 18.f - openW;
        auto* memLbl = CCLabelBMFont::create(
            fmt::format(fmt::runtime(tx("{} miem.", "{} mem.")), provider.memberCount).c_str(), "goldFont.fnt"
        );
        memLbl->setAnchorPoint({1.f, 0.5f});
        memLbl->limitLabelWidth(64.f, 0.40f, 0.18f);
        memLbl->setPosition({infoRight, kRowHeight * 0.5f});
        row->addChild(memLbl, 2);
        return row;
    }

    // Fav (+1) -> native like button; grey variant once voted
    bool const pending = m_pendingVotes.count(provider.channelId) > 0;
    auto* likeSpr = CCSprite::createWithSpriteFrameName(
        provider.favoritedByMe ? "GJ_likeBtn2_001.png" : "GJ_likeBtn_001.png");
    likeSpr->setScale(0.6f);
    auto* likeBtn = CCMenuItemExt::createSpriteExtra(likeSpr, [alive, this, cid](CCMenuItemSpriteExtra* btn) {
        if (alive && *alive && isInsideList(m_scroll, btn)) onToggleFavorite(cid);
    });
    likeBtn->setEnabled(!pending);
    if (pending) likeSpr->setOpacity(120);
    float const likeX = width - 18.f - openW - likeSpr->getScaledContentSize().width / 2.f;
    likeBtn->setPosition({likeX, kRowHeight * 0.5f});
    menu->addChild(likeBtn);

    // Favorites count with GD's like icon
    float const countRight = likeX - likeSpr->getScaledContentSize().width / 2.f - 8.f;
    auto* countLbl = CCLabelBMFont::create(std::to_string(provider.favoritesCount).c_str(), "bigFont.fnt");
    countLbl->setAnchorPoint({1.f, 0.5f});
    countLbl->limitLabelWidth(30.f, 0.45f, 0.2f);
    countLbl->setPosition({countRight, kRowHeight * 0.5f});
    row->addChild(countLbl, 2);

    if (auto* likesIcon = CCSprite::createWithSpriteFrameName("GJ_likesIcon_001.png")) {
        likesIcon->setScale(0.6f);
        likesIcon->setPosition({
            countRight - countLbl->getScaledContentSize().width - 4.f - likesIcon->getScaledContentSize().width / 2.f,
            kRowHeight * 0.5f});
        row->addChild(likesIcon, 2);
    }

    return row;
}

void TopNewsForumsLayer::rebuildList() {
    if (!m_listLayer) return;

    float prevY = 0.f;
    bool hadScroll = false;
    if (m_scroll) {
        if (m_scroll->m_contentLayer) {
            prevY = m_scroll->m_contentLayer->getPositionY();
            hadScroll = true;
        }
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }

    auto const& source = m_showingAdminHidden ? m_hiddenProviders : m_providers;
    std::vector<NewsProvider> filtered;
    for (auto const& p : source) {
        if (!m_searchQuery.empty()) {
            auto hay = toLowerCopy(p.name + " " + p.channelName + " " + p.guildName + " " + p.channelId + " " + p.guildId);
            if (hay.find(m_searchQuery) == std::string::npos) continue;
        }
        filtered.push_back(p);
    }

    m_scroll = ScrollLayer::create({kListW, kListH});
    if (!m_scroll) return;
    // ScrollLayer defaults to a centered anchor; without this the rows and the
    // clipping rect end up offset by half the list size.
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({0.f, 0.f});

    auto* content = m_scroll->m_contentLayer;
    float const totalH = static_cast<float>(filtered.size()) * kRowHeight;
    float const contentH = std::max(kListH, totalH);
    content->setContentSize({kListW, contentH});

    float y = contentH;
    for (std::size_t i = 0; i < filtered.size(); ++i) {
        y -= kRowHeight;
        auto* row = createForumRow(filtered[i], kListW, i);
        row->setPosition({0.f, y});
        content->addChild(row);
    }

    float const minY = kListH - contentH;
    content->setPositionY(hadScroll ? std::clamp(prevY, minY, 0.f) : minY);
    m_listLayer->addChild(m_scroll, 1);

    // Keep the GD table frame drawn above the scrolling rows
    std::vector<CCNode*> frameParts;
    for (auto* child : CCArrayExt<CCNode*>(m_listLayer->getChildren())) {
        if (typeinfo_cast<CCSprite*>(child) && child->getZOrder() < 10) frameParts.push_back(child);
    }
    for (auto* part : frameParts) m_listLayer->reorderChild(part, 10);

    if (m_emptyLabel) {
        m_emptyLabel->setString(
            m_showingAdminHidden
                ? tr("pai.news.admin_hidden.empty", "No hay foros ocultos").c_str()
                : tr("pai.news.top.empty", "No se encontraron foros").c_str()
        );
        m_emptyLabel->limitLabelWidth(kListW - 30.f, 0.5f, 0.2f);
        m_emptyLabel->setVisible(filtered.empty() && !m_loading);
    }
    refreshSummaryStats();
}

void TopNewsForumsLayer::onToggleFavorite(std::string const& channelId) {
    auto const acc = AccountVerifier::get().verify();
    if (!acc.loggedIn()) {
        PaimonNotify::show(
            tx("Inicia sesion en Geometry Dash para poder votar.", "Sign in to Geometry Dash to vote."),
            NotificationIcon::Warning
        );
        refreshAuthBanner();
        return;
    }

    std::string reason;
    if (!paimon::modauth::hasVerifiedVoteEligibility(&reason)) {
        auto const token = HttpClient::get().getSessionToken();
        if (token.empty() || !paimon::auth::UnifiedAuthFlow::validSessionToken(token, acc.accountID)) {
            PaimonNotify::show(
                tx("Verifica tu cuenta en Paimbnails para poder votar.", "Verify your Paimbnails account to vote."),
                NotificationIcon::Warning
            );
            paimon::modauth::showPanel();
            return;
        }
    }

    if (m_pendingVotes.count(channelId) > 0) return;
    m_pendingVotes.insert(channelId);
    rebuildList();

    auto alive = m_alive;
    NewsService::get().toggleFavoriteProvider(
        channelId,
        std::nullopt,
        [alive, this, channelId](bool ok, int count, bool fav, std::string const& err) {
            if (!alive || !*alive || m_isExiting) return;
            m_pendingVotes.erase(channelId);

            if (!ok) {
                PaimonNotify::show(
                    err.empty() ? tx("No se pudo registrar tu voto.", "Could not record your vote.") : err,
                    NotificationIcon::Warning
                );
                if (err.find("Verifica") != std::string::npos || err.find("sesion") != std::string::npos
                    || err.find("Verify") != std::string::npos || err.find("session") != std::string::npos) {
                    paimon::modauth::showPanel();
                }
                refreshAuthBanner();
                rebuildList();
                return;
            }

            m_providers = NewsService::get().topProviders();
            refreshAuthBanner();
            rebuildList();
            PaimonNotify::show(
                fav ? fmt::format(fmt::runtime(tx("Fav añadido (+1 · total {})", "Fav added (+1 · total {})")), count)
                    : fmt::format(fmt::runtime(tx("Fav quitado (total {})", "Fav removed (total {})")), count),
                NotificationIcon::Success
            );
        }
    );
}

void TopNewsForumsLayer::onOpenForum(NewsProvider const& provider) {
    std::string const channelId = provider.channelId;
    if (provider.adminAudit) {
        if (!paimon::modauth::isVerified(true)) {
            PaimonNotify::show(
                tx("Solo administradores pueden abrir foros ocultos.", "Only administrators can open hidden forums."),
                NotificationIcon::Warning
            );
            return;
        }
        // Admin audit view stays volatile in memory; never persist hidden IDs to disk.
        NewsService::get().setPendingAdminAuditChannel(channelId);
    } else {
        NewsService::get().setSourceEnabled(channelId, true);
        NewsService::get().setPendingOpenChannel(channelId);
    }

    if (m_isExiting) return;
    m_isExiting = true;
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;

    if (m_onSelectChannel) {
        auto cb = m_onSelectChannel;
        CCDirector::get()->popScene();
        geode::queueInMainThread([cb, channelId]() {
            if (cb) cb(channelId);
        });
        return;
    }

    CCDirector::get()->popScene();
    geode::queueInMainThread([]() {
        auto* scene = CCDirector::get()->getRunningScene();
        if (!scene) return;
        if (auto* menu = scene->getChildByType<MenuLayer>(0)) {
            menu->onNews(nullptr);
            return;
        }
        PaimonNotify::show(
            tx("Foro activado. Abre Noticias desde el menu principal.", "Forum enabled. Open News from the main menu."),
            NotificationIcon::Info
        );
    });
}

} // namespace paimon::news
