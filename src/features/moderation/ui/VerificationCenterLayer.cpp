#include "VerificationCenterLayer.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../framework/state/SessionState.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../ui/PaimonUI.hpp"
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/PopupManager.hpp>
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/PaimonLoadingOverlay.hpp"
#include "../../../utils/PaimonButtonHighlighter.hpp"
#include "../../transitions/services/TransitionManager.hpp"
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/ProfilePage.hpp>
#include "../../thumbnails/services/LocalThumbs.hpp"
#include "../../../managers/ThumbnailAPI.hpp"
#include "../../thumbnails/services/ThumbnailLoader.hpp"
#include "../../thumbnails/services/ThumbnailTransportClient.hpp"
#include "../../../utils/AnimatedGIFSprite.hpp"
#include "../../../utils/HttpClient.hpp"
#include <algorithm>
#include "../../../utils/Localization.hpp"
#include "BanListPopup.hpp"
#include "WhitelistPopup.hpp"
#include "UserReportsPopup.hpp"

using namespace geode::prelude;
using namespace cocos2d;

static float previewFitScale(float contentW, float contentH, float maxW, float maxH) {
    return std::min(maxW / contentW, maxH / contentH);
}

VerificationCenterLayer* VerificationCenterLayer::create() {
    auto ret = new VerificationCenterLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CCScene* VerificationCenterLayer::scene() {
    if (!paimon::modules::isEnabled("paimbnails.moderation.system")) return nullptr;
    if (!paimon::modauth::isVerified()) {
        paimon::modauth::showPanel();
        return nullptr;
    }
    auto scene = CCScene::create();
    scene->addChild(VerificationCenterLayer::create());
    return scene;
}

bool VerificationCenterLayer::init() {
    if (!CCLayer::init()) return false;

    this->setKeypadEnabled(true);

    auto winSize = CCDirector::get()->getWinSize();

    paimon::ui::decorateScene(this);

    auto title = paimon::ui::addSceneTitle(this,
        Localization::get().getString("queue.title").c_str());
    title->setPosition({winSize.width / 2, winSize.height - 22.f});

    m_tabsMenu = CCMenu::create();
    m_tabsMenu->setID("tabs-menu"_spr);
    m_tabsMenu->setPosition({winSize.width / 2, winSize.height - 50.f});

    auto mkTab = [&](char const* label, int width, SEL_MenuHandler sel, PendingCategory cat) {
        auto spr = paimon::ui::makeButtonSprite(label, paimon::ui::Btn::Gray, (float)width, 0.7f, "bigFont.fnt");
        auto btn = CCMenuItemSpriteExtra::create(spr, this, sel);
        btn->setTag(static_cast<int>(cat));
        return btn;
    };

    m_tabsMenu->addChild(mkTab(
        Localization::get().getString("queue.verify_tab").c_str(), 154,
        menu_selector(VerificationCenterLayer::onTabVerify), PendingCategory::Verify));
    m_tabsMenu->addChild(mkTab(
        Localization::get().getString("queue.update_tab").c_str(), 112,
        menu_selector(VerificationCenterLayer::onTabUpdate), PendingCategory::Update));
    m_tabsMenu->addChild(mkTab(
        Localization::get().getString("queue.report_tab").c_str(), 76,
        menu_selector(VerificationCenterLayer::onTabReport), PendingCategory::Report));
    m_tabsMenu->addChild(mkTab("PBG", 42,
        menu_selector(VerificationCenterLayer::onTabProfileBackground), PendingCategory::ProfileBackground));
    m_tabsMenu->addChild(mkTab("PI", 34,
        menu_selector(VerificationCenterLayer::onTabProfileImg), PendingCategory::ProfileImg));

    {
        auto spr = paimon::ui::makeButtonSprite(
            Localization::get().getString("queue.banned_btn").c_str(),
            paimon::ui::Btn::Red, 70.f, 0.7f, "bigFont.fnt");
        auto btn = CCMenuItemSpriteExtra::create(spr, this,
            menu_selector(VerificationCenterLayer::onViewBans));
        btn->setID("banned-users-btn"_spr);
        btn->setTag(-1);
        m_tabsMenu->addChild(btn);
    }

    {
        auto spr = paimon::ui::makeButtonSprite(
            "WL", paimon::ui::Btn::Blue, 50.f, 0.7f, "bigFont.fnt");
        auto btn = CCMenuItemSpriteExtra::create(spr, this,
            menu_selector(VerificationCenterLayer::onViewWhitelist));
        btn->setID("whitelist-btn"_spr);
        btn->setTag(-1);
        m_tabsMenu->addChild(btn);
    }

    m_tabsMenu->setLayout(RowLayout::create()->setGap(4.f)->setAxisAlignment(AxisAlignment::Center)->setDefaultScaleLimits(0.5f, 1.f));
    this->addChild(m_tabsMenu, 2);

    float listW = winSize.width * 0.52f;
    float listH = winSize.height - 100.f;
    float listX = 18.f;
    float listY = 35.f;

    auto listBg = paimon::ui::makeInset({listW, listH});
    listBg->setPosition({listX, listY});
    this->addChild(listBg, 0);

    m_listContainer = CCNode::create();
    m_listContainer->setID("list-container"_spr);
    m_listContainer->setContentSize({listW, listH});
    m_listContainer->setAnchorPoint({0, 0});
    m_listContainer->setPosition({listX, listY});
    this->addChild(m_listContainer, 1);

    m_scrollLayer = ScrollLayer::create({listW - 14.f, listH});
    if (m_scrollLayer) m_scrollLayer->setAnchorPoint({0.f, 0.f});
    m_scrollLayer->setPosition({0, 0});
    m_listContainer->addChild(m_scrollLayer);

    m_scrollbar = Scrollbar::create(m_scrollLayer);
    m_scrollbar->setPosition({listW - 8.f, listH / 2});
    m_scrollbar->setContentSize({8.f, listH});
    m_listContainer->addChild(m_scrollbar, 10);

    float previewX = listX + listW + 10.f;
    float previewW = winSize.width - previewX - 18.f;
    float previewH = listH;
    float previewY = listY;

    auto previewBg = paimon::ui::makeInset({previewW, previewH}, 70);
    previewBg->setPosition({previewX, previewY});
    this->addChild(previewBg, 0);

    m_previewPanel = CCNode::create();
    m_previewPanel->setID("preview-panel"_spr);
    m_previewPanel->setContentSize({previewW, previewH});
    m_previewPanel->setAnchorPoint({0, 0});
    m_previewPanel->setPosition({previewX, previewY});
    this->addChild(m_previewPanel, 1);

    m_previewBorder = paimon::SpriteHelper::safeCreateScale9("GJ_square07.png");
    if (m_previewBorder) {
        static_cast<CCScale9Sprite*>(m_previewBorder)->setContentSize({previewW + 4.f, previewH + 4.f});
        m_previewBorder->setAnchorPoint({0, 0});
        m_previewBorder->setPosition({previewX - 2.f, previewY - 2.f});
        this->addChild(m_previewBorder, 2);
    }

    m_previewLabel = CCLabelBMFont::create(
        Localization::get().getString("queue.select_item").c_str(), "bigFont.fnt");
    if (std::string(m_previewLabel->getString()).empty()) {
        m_previewLabel->setString("Select an item");
    }
    m_previewLabel->setScale(0.4f);
    m_previewLabel->setOpacity(120);
    m_previewLabel->setPosition({previewW / 2, previewH / 2});
    m_previewPanel->addChild(m_previewLabel, 5);

    m_previewNavMenu = CCMenu::create();
    m_previewNavMenu->setPosition({0, 0});
    m_previewNavMenu->setContentSize({previewW, previewH});
    m_previewPanel->addChild(m_previewNavMenu, 20);

    {
        auto overlay = CCSprite::create();
        overlay->setContentSize({previewW - 60.f, previewH - 40.f});
        overlay->setOpacity(0);
        auto previewClickBtn = CCMenuItemSpriteExtra::create(overlay, this,
            menu_selector(VerificationCenterLayer::onPreviewClick));
        previewClickBtn->setPosition({previewW / 2, previewH / 2});
        previewClickBtn->setContentSize({previewW - 60.f, previewH - 40.f});
        m_previewNavMenu->addChild(previewClickBtn, -1);
    }

    {
        auto prevSpr = CCSprite::createWithSpriteFrameName("GJ_arrow_03_001.png");
        prevSpr->setScale(0.6f);
        m_prevArrowBtn = CCMenuItemSpriteExtra::create(prevSpr, this,
            menu_selector(VerificationCenterLayer::onPrevSuggestion));
        m_prevArrowBtn->setPosition({22.f, previewH / 2});
        m_prevArrowBtn->setVisible(false);
        m_previewNavMenu->addChild(m_prevArrowBtn);
    }

    {
        auto nextSpr = CCSprite::createWithSpriteFrameName("GJ_arrow_03_001.png");
        nextSpr->setFlipX(true);
        nextSpr->setScale(0.6f);
        m_nextArrowBtn = CCMenuItemSpriteExtra::create(nextSpr, this,
            menu_selector(VerificationCenterLayer::onNextSuggestion));
        m_nextArrowBtn->setPosition({previewW - 22.f, previewH / 2});
        m_nextArrowBtn->setVisible(false);
        m_previewNavMenu->addChild(m_nextArrowBtn);
    }

    m_suggestionCountLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_suggestionCountLabel->setScale(0.35f);
    m_suggestionCountLabel->setPosition({previewW / 2, 15.f});
    m_suggestionCountLabel->setVisible(false);
    m_previewPanel->addChild(m_suggestionCountLabel, 25);

    auto backMenu = CCMenu::create();
    backMenu->setID("back-menu"_spr);
    auto backSpr = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
    auto backBtn = CCMenuItemSpriteExtra::create(backSpr, this,
        menu_selector(VerificationCenterLayer::onBack));
    backBtn->setID("back-btn"_spr);
    backBtn->setPosition({-winSize.width / 2 + 25.f, winSize.height / 2 - 25.f});
    backMenu->addChild(backBtn);
    backMenu->setPosition({winSize.width / 2, winSize.height / 2});
    this->addChild(backMenu, 5);

    {
        auto filterMenu = CCMenu::create();
        filterMenu->setPosition({0, 0});
        auto filterSpr = paimon::ui::makeButtonSprite("All", paimon::ui::Btn::Blue, 72.f, 0.6f, "bigFont.fnt");
        auto filterBtn = CCMenuItemSpriteExtra::create(filterSpr, this,
            menu_selector(VerificationCenterLayer::onToggleFilter));
        filterBtn->setID("filter-btn"_spr);
        filterBtn->setPosition({listX + 38.f, listY - 12.f});
        filterMenu->addChild(filterBtn);

        auto refreshSpr = paimon::ui::makeButtonSprite("Refresh", paimon::ui::Btn::Green, 60.f, 0.6f, "bigFont.fnt");
        m_refreshBtn = CCMenuItemSpriteExtra::create(refreshSpr, this,
            menu_selector(VerificationCenterLayer::onRefresh));
        m_refreshBtn->setID("refresh-btn"_spr);
        m_refreshBtn->setPosition({listX + 110.f, listY - 12.f});
        filterMenu->addChild(m_refreshBtn);

        auto sessionSpr = paimon::ui::makeButtonSprite("Sesion", paimon::ui::Btn::Blue, 54.f, 0.6f, "bigFont.fnt");
        auto sessionBtn = CCMenuItemSpriteExtra::create(sessionSpr, this,
            menu_selector(VerificationCenterLayer::onSession));
        sessionBtn->setPosition({listX + 180.f, listY - 12.f});
        filterMenu->addChild(sessionBtn);
        this->addChild(filterMenu, 5);
    }

    switchTo(PendingCategory::Verify);
    return true;
}

void VerificationCenterLayer::onExit() {
    this->unschedule(schedule_selector(VerificationCenterLayer::checkLevelDownloaded));
    if (auto* glm = GameLevelManager::get()) {
        if (glm->m_levelManagerDelegate == this) {
            glm->m_levelManagerDelegate = nullptr;
        }
    }
    m_pendingBatchSearchKey.clear();
    m_pendingLevelID = 0;
    m_downloadCheckCount = 0;
    CCLayer::onExit();
}

void VerificationCenterLayer::onBack(CCObject*) {
    this->unschedule(schedule_selector(VerificationCenterLayer::checkLevelDownloaded));
    if (auto* glm = GameLevelManager::get()) {
        if (glm->m_levelManagerDelegate == this) {
            glm->m_levelManagerDelegate = nullptr;
        }
    }
    CCDirector::get()->popSceneWithTransition(0.5f, kPopTransitionFade);
}

void VerificationCenterLayer::keyBackClicked() {
    onBack(nullptr);
}

void VerificationCenterLayer::onTabVerify(CCObject*)    { switchTo(PendingCategory::Verify); }
void VerificationCenterLayer::onTabUpdate(CCObject*)    { switchTo(PendingCategory::Update); }
void VerificationCenterLayer::onTabReport(CCObject*)    { switchTo(PendingCategory::Report); }
void VerificationCenterLayer::onTabProfileBackground(CCObject*) { switchTo(PendingCategory::ProfileBackground); }
void VerificationCenterLayer::onTabProfileImg(CCObject*) { switchTo(PendingCategory::ProfileImg); }

void VerificationCenterLayer::switchTo(PendingCategory cat) {
    auto generation = ++m_queueGeneration;
    m_allItems.clear();
    m_items.clear();
    m_current = cat;
    m_selectedIndex = -1;
    clearPreview();

    if (m_tabsMenu) {
        for (auto* n : CCArrayExt<CCNode*>(m_tabsMenu->getChildren())) {
            auto* it = static_cast<CCMenuItemSpriteExtra*>(n);
            if (it->getTag() < 0) continue;
            bool active = it->getTag() == static_cast<int>(cat);
            paimon::ui::setButtonSkin(it, active ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
        }
    }

    auto content = m_scrollLayer->m_contentLayer;
    content->removeAllChildren();
    auto loadLbl = CCLabelBMFont::create("Loading...", "goldFont.fnt");
    loadLbl->setScale(0.5f);
    auto scrollSize = m_scrollLayer->getContentSize();
    content->setContentSize(scrollSize);
    loadLbl->setPosition(scrollSize / 2);
    content->addChild(loadLbl);

    WeakRef<VerificationCenterLayer> self = this;
    ThumbnailAPI::get().syncVerificationQueue(cat, [self, cat, generation](bool success, std::vector<PendingItem> const& items) {
        auto layer = self.lock();
        if (!layer || layer->m_queueGeneration != generation || layer->m_current != cat) return;

        if (!success) {
            layer->m_allItems.clear();
            PaimonNotify::show(paimon::loc::tx("No se pudo cargar la cola. Verifica la sesion y reintenta.", "Could not load queue. Check your session and retry."), NotificationIcon::Warning);
        } else {
            layer->m_allItems = items;
        }
        layer->applyFilter();
        if (layer->getParent()) {
            layer->rebuildList();
            layer->prefetchQueueLevelsBatch();
            layer->prefetchPreviewNeighbors(-1);
        }
    });
}

void VerificationCenterLayer::rebuildList() {
    if (!m_scrollLayer) return;
    auto content = m_scrollLayer->m_contentLayer;
    if (!content) return;
    content->removeAllChildren();

        auto scrollSize = m_scrollLayer->getContentSize();
        float rowH = 46.f;
        float listW = scrollSize.width;

        std::string currentUsername;
        if (auto gm = GameManager::get()) {
            currentUsername = gm->m_playerName;
        }

        if (m_items.empty()) {
            content->setContentSize(scrollSize);
            auto lbl = CCLabelBMFont::create(
                Localization::get().getString("queue.no_items").c_str(), "goldFont.fnt");
            lbl->setScale(0.45f);
            lbl->setPosition(scrollSize / 2);
            content->addChild(lbl);
            return;
        }

        float totalH = rowH * m_items.size() + 10.f;
        content->setContentSize({listW, std::max(scrollSize.height, totalH)});

        for (size_t i = 0; i < m_items.size(); ++i) {
            auto row = createRowForItem(m_items[i], listW, static_cast<int>(i), currentUsername);
            float y = content->getContentSize().height - 8.f - (float)i * rowH;
            row->setPosition({0, y - rowH});
            content->addChild(row);
        }

        m_scrollLayer->scrollToTop();
}

CCNode* VerificationCenterLayer::createRowForItem(const PendingItem& item, float width, int index, std::string const& currentUsername) {
    auto row = CCNode::create();
    row->setContentSize({width, 42.f});
    row->setAnchorPoint({0, 0});

    auto rowBg = paimon::SpriteHelper::createColorPanel(
        width - 4.f, 40.f,
        index % 2 == 0 ? ccColor3B{30, 30, 50} : ccColor3B{20, 20, 35}, 100);
    rowBg->setPosition({2.f, 21.f - 20.f});
    rowBg->setTag(1000 + index);
    row->addChild(rowBg, -1);

    bool isClaimed = !item.claimedBy.empty();
    bool claimedByMe = isClaimed && (item.claimedBy == currentUsername);

    bool isUserReport = (m_current == PendingCategory::Report && item.type == "user");
    std::string idText;
    if (isUserReport) {
        idText = fmt::format("{} ({} report{})", item.reportedUsername,
            item.reports.size(), item.reports.size() == 1 ? "" : "s");
    } else if (m_current == PendingCategory::ProfileBackground || m_current == PendingCategory::ProfileImg) {
        idText = fmt::format("Account: {}", item.levelID);
    } else if (auto* cachedLvl = findCachedLevel(item.levelID); cachedLvl && !cachedLvl->m_levelName.empty()) {
        idText = fmt::format("{} ({})", std::string(cachedLvl->m_levelName), item.levelID);
    } else {
        idText = fmt::format("ID: {}", item.levelID);
    }
    auto idLbl = CCLabelBMFont::create(idText.c_str(), "goldFont.fnt");
    idLbl->setScale(0.38f);
    idLbl->setAnchorPoint({0, 0.5f});
    idLbl->setPosition({8.f, 26.f});
    idLbl->setTag(2000 + index);
    idLbl->limitLabelWidth(std::max(110.f, width - 175.f), 0.38f, 0.22f);
    if (isUserReport) idLbl->setColor({255, 120, 120});
    row->addChild(idLbl);

    if (item.suggestions.size() > 1) {
        auto countLbl = CCLabelBMFont::create(
            fmt::format("[{}]", item.suggestions.size()).c_str(), "bigFont.fnt");
        countLbl->setScale(0.28f);
        countLbl->setColor({255, 200, 50});
        countLbl->setAnchorPoint({0, 0.5f});
        countLbl->setPosition({idLbl->getPositionX() + idLbl->getScaledContentSize().width + 4.f, 26.f});
        row->addChild(countLbl);
    }

    if (!item.submittedBy.empty()) {
        auto subLbl = CCLabelBMFont::create(
            fmt::format("by {}", item.submittedBy).c_str(), "chatFont.fnt");
        subLbl->setScale(0.35f);
        subLbl->setAnchorPoint({0, 0.5f});
        subLbl->setPosition({8.f, 12.f});
        subLbl->setColor({180, 180, 200});
        row->addChild(subLbl);
    }

    if (isClaimed) {
        std::string claimText = claimedByMe
            ? Localization::get().getString("queue.claimed_by_you")
            : fmt::format(fmt::runtime(Localization::get().getString("queue.claimed_by_user")), item.claimedBy);
        auto claimLbl = CCLabelBMFont::create(claimText.c_str(), "chatFont.fnt");
        claimLbl->setScale(0.3f);
        claimLbl->setColor(claimedByMe ? ccColor3B{100, 255, 100} : ccColor3B{255, 185, 90});
        claimLbl->setAnchorPoint({1, 0.5f});
        claimLbl->setPosition({width - 12.f, 12.f});
        row->addChild(claimLbl);
    }

    auto btnMenu = CCMenu::create();
    btnMenu->setPosition({0, 0});
    btnMenu->setContentSize(row->getContentSize());

    bool canInteract = claimedByMe;

    auto setupBtn = [&](CCMenuItemSpriteExtra* btn, ButtonSprite* spr) {
        if (!canInteract) {
            btn->setEnabled(false);
            spr->setColor({100, 100, 100});
            spr->setOpacity(150);
        }
        PaimonButtonHighlighter::registerButton(btn);
        btnMenu->addChild(btn);
    };

    float btnX = width - 16.f;
    float btnY = 21.f;
    float btnGap = 40.f;

    if (isUserReport) {
        auto spr = ButtonSprite::create("Ban", 42, true, "bigFont.fnt", "GJ_button_06.png", 18.f, 0.45f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this,
            menu_selector(VerificationCenterLayer::onBanUser));
        btn->setTag(item.levelID);
        btn->setPosition({btnX, btnY});
        setupBtn(btn, spr);
        btnX -= btnGap;
    } else if (m_current == PendingCategory::Report) {
        auto spr = ButtonSprite::create("Del", 42, true, "bigFont.fnt", "GJ_button_06.png", 18.f, 0.45f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this,
            menu_selector(VerificationCenterLayer::onReject));
        btn->setTag(item.levelID);
        btn->setUserObject(CCString::createWithFormat("%d", static_cast<int>(m_current)));
        btn->setPosition({btnX, btnY});
        setupBtn(btn, spr);
        btnX -= btnGap;
    } else {
        auto spr = ButtonSprite::create("X", 28, true, "bigFont.fnt", "GJ_button_06.png", 18.f, 0.45f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this,
            menu_selector(VerificationCenterLayer::onReject));
        btn->setTag(item.levelID);
        btn->setUserObject(CCString::createWithFormat("%d", static_cast<int>(m_current)));
        btn->setPosition({btnX, btnY});
        setupBtn(btn, spr);
        btnX -= btnGap;
    }

    if (m_current != PendingCategory::Report) {
        auto spr = ButtonSprite::create("OK", 34, true, "bigFont.fnt", "GJ_button_01.png", 18.f, 0.45f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this,
            menu_selector(VerificationCenterLayer::onAccept));
        btn->setTag(item.levelID);
        setupBtn(btn, spr);
        btn->setPosition({btnX, btnY});
        btnX -= btnGap;
    }

    // several submitters can share one level; "all" only shows for bulk galleries.
    if (m_current == PendingCategory::Verify && item.suggestions.size() > 1) {
        auto spr = ButtonSprite::create("ALL", 42, true, "bigFont.fnt", "GJ_button_02.png", 18.f, 0.45f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this,
            menu_selector(VerificationCenterLayer::onAcceptAll));
        btn->setTag(item.levelID);
        setupBtn(btn, spr);
        btn->setPosition({btnX, btnY});
        btnX -= btnGap + 4.f;
    }

    if (m_current == PendingCategory::Report) {
        auto spr = ButtonSprite::create("?", 28, true, "bigFont.fnt", "GJ_button_05.png", 18.f, 0.45f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this,
            menu_selector(VerificationCenterLayer::onViewReport));
        btn->setTag(item.levelID);
        btn->setUserObject(CCString::createWithFormat("%s", item.note.c_str()));
        setupBtn(btn, spr);
        btn->setPosition({btnX, btnY});
        btnX -= btnGap;
    }

    {
        char const* claimImg = claimedByMe
            ? "GJ_button_02.png"
            : (isClaimed ? "GJ_button_05.png" : "GJ_button_04.png");
        char const* claimLabel = (isClaimed && !claimedByMe) ? "C!" : "C";
        auto spr = ButtonSprite::create(claimLabel, 28, true, "bigFont.fnt", claimImg, 18.f, 0.45f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this,
            menu_selector(VerificationCenterLayer::onClaimLevel));
        btn->setTag(item.levelID);
        PaimonButtonHighlighter::registerButton(btn);
        btnMenu->addChild(btn);
        btn->setPosition({btnX, btnY});
        btnX -= btnGap;
    }

    row->addChild(btnMenu, 5);

    auto selectSpr = CCSprite::create();
    selectSpr->setContentSize({btnX - 4.f, 40.f});
    selectSpr->setOpacity(0);
    auto selectBtn = CCMenuItemSpriteExtra::create(selectSpr, this,
        menu_selector(VerificationCenterLayer::onSelectItem));
    selectBtn->setTag(index);
    selectBtn->setAnchorPoint({0, 0.5f});
    selectBtn->setPosition({2.f, btnY});
    selectBtn->setContentSize({btnX - 4.f, 40.f});
    btnMenu->addChild(selectBtn, -1);

    return row;
}

void VerificationCenterLayer::highlightRow(int index) {
    if (!m_scrollLayer) return;
    auto content = m_scrollLayer->m_contentLayer;
    if (!content) return;

    for (auto* child : CCArrayExt<CCNode*>(content->getChildren())) {
        for (auto* sub : CCArrayExt<CCNode*>(child->getChildren())) {
            if (auto bg = typeinfo_cast<CCScale9Sprite*>(sub)) {
                int bgIndex = bg->getTag() - 1000;
                if (bgIndex >= 0) {
                    if (bgIndex == index) {
                        bg->setColor({60, 80, 140});
                        bg->setOpacity(160);
                    } else {
                        bg->setColor(bgIndex % 2 == 0 ? ccColor3B{30, 30, 50} : ccColor3B{20, 20, 35});
                        bg->setOpacity(100);
                    }
                }
            }
        }
    }
}

void VerificationCenterLayer::onSelectItem(CCObject* sender) {
    int index = static_cast<CCNode*>(sender)->getTag();
    if (index < 0 || index >= static_cast<int>(m_items.size())) return;
    m_selectedIndex = index;
    m_currentSuggestionIndex = 0;
    highlightRow(index);
    showPreviewForItem(index);
    if (m_current != PendingCategory::ProfileBackground &&
        m_current != PendingCategory::ProfileImg &&
        m_items[index].type != "user") {
        prefetchLevelData(m_items[index].levelID);
    }
}

void VerificationCenterLayer::clearPreview() {
    if (!m_previewPanel) return;
    if (m_previewSprite) {
        m_previewSprite->removeFromParent();
        m_previewSprite = nullptr;
    }
    if (m_previewAnimNode) {
        m_previewAnimNode->removeFromParent();
        m_previewAnimNode = nullptr;
    }
    dismissPreviewSpinner();
    if (m_prevArrowBtn) m_prevArrowBtn->setVisible(false);
    if (m_nextArrowBtn) m_nextArrowBtn->setVisible(false);
    if (m_suggestionCountLabel) m_suggestionCountLabel->setVisible(false);
    if (m_previewLabel) {
        m_previewLabel->setVisible(true);
    }
}

void VerificationCenterLayer::setPreviewTexture(CCTexture2D* tex) {
    if (!tex || !m_previewPanel) return;

    clearPreview();
    if (m_previewLabel) m_previewLabel->setVisible(false);

    auto spr = CCSprite::createWithTexture(tex);
    if (!spr) return;

    auto panelSize = m_previewPanel->getContentSize();
    float maxW = panelSize.width - 16.f;
    float maxH = panelSize.height - 16.f;

    spr->setScale(previewFitScale(spr->getContentWidth(), spr->getContentHeight(), maxW, maxH));
    spr->setPosition(panelSize / 2);
    m_previewPanel->addChild(spr, 5);
    m_previewSprite = spr;
}

void VerificationCenterLayer::dismissPreviewSpinner() {
    auto spinner = m_previewSpinner.lock();
    m_previewSpinner.reset();
    if (spinner) spinner->dismiss();
}

void VerificationCenterLayer::showNoPreview() {
    if (m_previewLabel) {
        m_previewLabel->setString("No preview");
        m_previewLabel->setVisible(true);
    }
}

GJGameLevel* VerificationCenterLayer::findCachedLevel(int levelId) const {
    if (levelId <= 0) return nullptr;
    if (auto it = m_prefetchedLevels.find(levelId); it != m_prefetchedLevels.end() && it->second) {
        return it->second.data();
    }
    auto* glm = GameLevelManager::get();
    if (!glm) return nullptr;
    if (glm->m_onlineLevels) {
        if (auto* lvl = static_cast<GJGameLevel*>(glm->m_onlineLevels->objectForKey(std::to_string(levelId)))) {
            return lvl;
        }
    }
    return glm->getSavedLevel(levelId);
}

void VerificationCenterLayer::prefetchQueueLevelsBatch() {
    if (m_current == PendingCategory::ProfileBackground || m_current == PendingCategory::ProfileImg) return;
    auto* glm = GameLevelManager::get();
    if (!glm || m_items.empty()) return;

    std::string ids;
    int count = 0;
    for (auto const& it : m_items) {
        if (it.levelID <= 0 || it.type == "user") continue;
        if (auto* cached = findCachedLevel(it.levelID); cached && !cached->m_levelName.empty()) continue;
        if (!ids.empty()) ids += ',';
        ids += std::to_string(it.levelID);
        if (++count >= 40) break;
    }
    if (ids.empty()) return;

    auto* searchObj = GJSearchObject::create(SearchType::Type19, ids);
    if (!searchObj) return;
    auto* key = searchObj->getKey();
    m_pendingBatchSearchKey = key ? key : "";
    glm->m_levelManagerDelegate = this;
    glm->getOnlineLevels(searchObj);
}

void VerificationCenterLayer::prefetchLevelData(int levelId) {
    if (levelId <= 0) return;
    auto* glm = GameLevelManager::get();
    if (!glm) return;
    auto* cached = findCachedLevel(levelId);
    if (cached && !cached->m_levelName.empty() && !std::string(cached->m_levelString).empty()) {
        return;
    }
    if (!m_prefetchedDownloadStarted.insert(levelId).second) return;
    glm->downloadLevel(levelId, false, 0);
}

void VerificationCenterLayer::loadLevelsFinished(CCArray* levels, char const* key) {
    if (auto* glm = GameLevelManager::get()) {
        if (glm->m_levelManagerDelegate == this) {
            glm->m_levelManagerDelegate = nullptr;
        }
    }
    if (!levels) return;
    if (!m_pendingBatchSearchKey.empty() && key && m_pendingBatchSearchKey != key) return;
    m_pendingBatchSearchKey.clear();

    bool updated = false;
    for (auto* level : CCArrayExt<GJGameLevel*>(levels)) {
        if (level && level->m_levelID > 0 && !std::string(level->m_levelName).empty()) {
            m_prefetchedLevels[level->m_levelID] = level;
            updated = true;
        }
    }
    if (!updated || !m_scrollLayer || !m_scrollLayer->m_contentLayer) return;

    for (auto* row : CCArrayExt<CCNode*>(m_scrollLayer->m_contentLayer->getChildren())) {
        for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
            if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(row->getChildByTag(2000 + i))) {
                auto const& it = m_items[i];
                if (it.type == "user") break;
                if (auto* lv = findCachedLevel(it.levelID); lv && !lv->m_levelName.empty()) {
                    std::string text = fmt::format("{} ({})", std::string(lv->m_levelName), it.levelID);
                    lbl->setString(text.c_str());
                    lbl->limitLabelWidth(std::max(110.f, row->getContentSize().width - 175.f), 0.38f, 0.22f);
                }
                break;
            }
        }
    }
}

void VerificationCenterLayer::loadLevelsFinished(CCArray* levels, char const* key, int) {
    loadLevelsFinished(levels, key);
}

void VerificationCenterLayer::loadLevelsFailed(char const* key) {
    if (auto* glm = GameLevelManager::get()) {
        if (glm->m_levelManagerDelegate == this) {
            glm->m_levelManagerDelegate = nullptr;
        }
    }
    if (!m_pendingBatchSearchKey.empty() && key && m_pendingBatchSearchKey == key) {
        m_pendingBatchSearchKey.clear();
    }
}

void VerificationCenterLayer::loadLevelsFailed(char const* key, int) {
    loadLevelsFailed(key);
}

std::string VerificationCenterLayer::resolvePreviewUrl(PendingItem const& item, int sugIdx) const {
    if (m_current == PendingCategory::Verify) {
        if (!item.suggestions.empty()) {
            int safeIdx = std::clamp(sugIdx, 0, static_cast<int>(item.suggestions.size()) - 1);
            if (!item.suggestions[safeIdx].filename.empty()) {
                return HttpClient::get().buildAssetURL(item.suggestions[safeIdx].filename, "suggestions");
            }
        }
        return HttpClient::get().getServerURL() + "/suggestions/" + std::to_string(item.levelID) + ".webp";
    }
    if (m_current == PendingCategory::Update) {
        if (!item.suggestions.empty()) {
            int safeIdx = std::clamp(sugIdx, 0, static_cast<int>(item.suggestions.size()) - 1);
            if (!item.suggestions[safeIdx].filename.empty()) {
                return HttpClient::get().buildAssetURL(item.suggestions[safeIdx].filename, "updates");
            }
        }
        if (!item.filename.empty()) {
            return HttpClient::get().buildAssetURL(item.filename, "updates");
        }
        return HttpClient::get().getServerURL() + "/updates/" + std::to_string(item.levelID) + ".webp";
    }
    if (m_current == PendingCategory::ProfileBackground) {
        if (!item.suggestions.empty() && !item.suggestions[0].filename.empty()) {
            return HttpClient::get().buildAssetURL(item.suggestions[0].filename);
        }
        return HttpClient::get().getServerURL() + "/pending_profilebackground/" + std::to_string(item.levelID) + "?self=1";
    }
    if (m_current == PendingCategory::ProfileImg) {
        if (!item.suggestions.empty() && !item.suggestions[0].filename.empty()) {
            return HttpClient::get().buildAssetURL(item.suggestions[0].filename);
        }
        return HttpClient::get().getServerURL() + "/profileimgs/" + std::to_string(item.levelID) + "?pending=1";
    }
    return {};
}

void VerificationCenterLayer::cachePreviewBytes(std::string const& url, std::vector<uint8_t> const& data) {
    if (url.empty() || data.empty()) return;
    static constexpr size_t kMaxCachedPreviews = 32;
    auto it = m_previewBytesCache.find(url);
    if (it != m_previewBytesCache.end()) {
        it->second = data;
        std::erase(m_previewBytesOrder, url);
        m_previewBytesOrder.push_back(url);
        return;
    }
    while (m_previewBytesOrder.size() >= kMaxCachedPreviews) {
        auto oldest = std::move(m_previewBytesOrder.front());
        m_previewBytesOrder.pop_front();
        m_previewBytesCache.erase(oldest);
    }
    m_previewBytesOrder.push_back(url);
    m_previewBytesCache.emplace(url, data);
}

void VerificationCenterLayer::applyRawPreviewBytes(std::vector<uint8_t> const& data) {
    if (!m_previewPanel || data.empty()) {
        showNoPreview();
        return;
    }
    auto panelSize = m_previewPanel->getContentSize();
    float maxW = panelSize.width - 16.f;
    float maxH = panelSize.height - 16.f;

    if (ThumbnailTransportClient::isGIFData(data)) {
        auto* gifSpr = AnimatedGIFSprite::create(data.data(), data.size());
        if (gifSpr) {
            clearPreview();
            gifSpr->setScale(previewFitScale(gifSpr->getContentWidth(), gifSpr->getContentHeight(), maxW, maxH));
            gifSpr->setPosition(panelSize / 2);
            m_previewPanel->addChild(gifSpr, 5);
            m_previewAnimNode = gifSpr;
            if (m_previewLabel) m_previewLabel->setVisible(false);
            return;
        }
    }

    auto* tex = ThumbnailTransportClient::bytesToTexture(data);
    if (tex) {
        setPreviewTexture(tex);
    } else {
        showNoPreview();
    }
}

void VerificationCenterLayer::prefetchPreviewNeighbors(int index) {
    if (m_items.empty() || m_current == PendingCategory::Report) return;
    std::vector<std::string> urls;
    if (index >= 0 && index < static_cast<int>(m_items.size())) {
        auto const& cur = m_items[index];
        if (m_currentSuggestionIndex + 1 < static_cast<int>(cur.suggestions.size())) {
            urls.push_back(resolvePreviewUrl(cur, m_currentSuggestionIndex + 1));
        }
    }
    for (int offset = 1; offset <= 3; ++offset) {
        int nextIdx = (index < 0) ? (offset - 1) : (index + offset);
        if (nextIdx >= 0 && nextIdx < static_cast<int>(m_items.size())) {
            urls.push_back(resolvePreviewUrl(m_items[nextIdx], 0));
        }
    }

    WeakRef<VerificationCenterLayer> self = this;
    for (auto const& url : urls) {
        if (url.empty()) continue;
        if (m_previewBytesCache.contains(url)) continue;
        if (!m_previewPrefetchInFlight.insert(url).second) continue;

        HttpClient::get().downloadFromUrl(url, [self, url](bool success, std::vector<uint8_t> const& data, int, int) {
            auto layer = self.lock();
            if (!layer) return;
            layer->m_previewPrefetchInFlight.erase(url);
            if (success && !data.empty()) {
                layer->cachePreviewBytes(url, data);
            }
        });
    }
}

void VerificationCenterLayer::showPreviewForItem(int index) {
    if (index < 0 || index >= static_cast<int>(m_items.size())) return;
    auto const requestId = ++m_previewRequest;

    auto const& item = m_items[index];
    std::string previewUrl = resolvePreviewUrl(item, m_currentSuggestionIndex);

    if (!previewUrl.empty()) {
        if (auto cached = m_previewBytesCache.find(previewUrl); cached != m_previewBytesCache.end()) {
            dismissPreviewSpinner();
            applyRawPreviewBytes(cached->second);
            updateNavigationArrows();
            prefetchPreviewNeighbors(index);
            return;
        }
    }

    clearPreview();
    if (m_previewLabel) m_previewLabel->setVisible(false);

    auto* spinner = PaimonLoadingOverlay::create("Loading...", 40.f);
    m_previewSpinner = spinner;
    if (spinner) spinner->showLocal(m_previewPanel, 10);

    int itemID = item.levelID;
    WeakRef<VerificationCenterLayer> self = this;
    int savedIndex = index;

    auto onRawLoaded = [self, savedIndex, previewUrl, requestId](bool success, std::vector<uint8_t> const& data, int, int) {
        auto layer = self.lock();
        if (!layer) return;
        if (success && !data.empty() && !previewUrl.empty()) {
            layer->cachePreviewBytes(previewUrl, data);
        }
        if (layer->m_previewRequest != requestId) return;
        if (layer->m_selectedIndex != savedIndex) return;

        layer->dismissPreviewSpinner();

        if (!success || data.empty()) {
            layer->showNoPreview();
            return;
        }
        layer->applyRawPreviewBytes(data);
        layer->updateNavigationArrows();
        layer->prefetchPreviewNeighbors(savedIndex);
    };

    auto onLoaded = [self, savedIndex, requestId](bool success, CCTexture2D* tex) {
        auto layer = self.lock();
        if (!layer) return;
        if (layer->m_previewRequest != requestId) return;
        if (layer->m_selectedIndex != savedIndex) return;

        layer->dismissPreviewSpinner();

        if (success && tex) {
            layer->setPreviewTexture(tex);
        } else {
            layer->showNoPreview();
        }
    };

    if (!previewUrl.empty()) {
        HttpClient::get().downloadFromUrl(previewUrl, onRawLoaded);
    } else if (m_current == PendingCategory::Report) {
        ThumbnailAPI::get().downloadReported(itemID, onLoaded);
    }

    updateNavigationArrows();
}

void VerificationCenterLayer::onViewBans(CCObject*) {
    if (!paimon::modauth::isVerified()) {
        PaimonNotify::show(Localization::get().getString("ban.verify_required"), NotificationIcon::Warning);
        return;
    }
    if (auto popup = BanListPopup::create()) popup->show();
}

void VerificationCenterLayer::onViewWhitelist(CCObject*) {
    if (auto popup = WhitelistPopup::create()) popup->show();
}

void VerificationCenterLayer::onOpenLevel(CCObject* sender) {
    int lvl = static_cast<CCNode*>(sender)->getTag();

    auto& vctx = paimon::SessionState::get().verification;
    vctx.openFromThumbs = true;
    vctx.openFromReport = (m_current == PendingCategory::Report);
    vctx.openFromQueue  = true;
    vctx.queueCategory  = static_cast<int>(m_current);
    vctx.queueLevelID   = lvl;

    auto glm = GameLevelManager::get();
    GJGameLevel* level = findCachedLevel(lvl);

    if (level && !level->m_levelName.empty()) {
        TransitionManager::get().replaceScene(
            LevelInfoLayer::scene(level, false));
    } else if (glm) {
        PaimonNotify::show("Downloading level...", NotificationIcon::Loading);
        m_downloadCheckCount = 0;
        m_pendingLevelID = lvl;
        glm->downloadLevel(lvl, false, 0);
        this->schedule(schedule_selector(VerificationCenterLayer::checkLevelDownloaded), 0.03f);
    }
}

void VerificationCenterLayer::checkLevelDownloaded(float) {
    if (m_pendingLevelID <= 0) {
        this->unschedule(schedule_selector(VerificationCenterLayer::checkLevelDownloaded));
        return;
    }
    m_downloadCheckCount++;
    if (m_downloadCheckCount > 250) {
        PaimonNotify::show("Error: timed out downloading level", NotificationIcon::Error);
        this->unschedule(schedule_selector(VerificationCenterLayer::checkLevelDownloaded));
        m_pendingLevelID = 0;
        return;
    }

    auto level = findCachedLevel(m_pendingLevelID);
    if (!level) return;

    std::string name = level->m_levelName;
    if (name.empty()) return;

    this->unschedule(schedule_selector(VerificationCenterLayer::checkLevelDownloaded));
    m_downloadCheckCount = 0;
    m_pendingLevelID = 0;

    TransitionManager::get().replaceScene(
        LevelInfoLayer::scene(level, false));
}

std::string VerificationCenterLayer::selectedSuggestionFilename(int levelID) const {
    for (auto const& it : m_items) {
        if (it.levelID != levelID) continue;
        int sugIdx = 0;
        if (m_selectedIndex >= 0 && m_selectedIndex < (int)m_items.size()
            && m_items[m_selectedIndex].levelID == levelID) {
            sugIdx = m_currentSuggestionIndex;
        }
        if (sugIdx >= 0 && sugIdx < (int)it.suggestions.size()) {
            return it.suggestions[sugIdx].filename;
        }
        break;
    }
    return {};
}

// accept one / all / reject share the same auth and reload.
void VerificationCenterLayer::runQueueAction(int levelID, bool acceptAll, bool reject) {
    if (m_actionPending) return;
    if (!paimon::modauth::isVerified()) { paimon::modauth::showPanel(); return; }
    m_actionPending = true;
    std::string username;
    int accountID = 0;
    if (auto gm = GameManager::get()) {
        username = gm->m_playerName;
        if (auto* am = GJAccountManager::get()) accountID = am->m_accountID;
    }
    if (accountID <= 0) {
        m_actionPending = false;
        PaimonNotify::show(paimon::loc::tx("Tienes que tener cuenta para subir", "You must have an account to upload"), NotificationIcon::Error);
        return;
    }

    // acceptall carries no filename on purpose: the server publishes the whole
    // gallery when it sees the flag (only the verify queue keeps one).
    std::string targetFilename;
    if (!acceptAll && m_current == PendingCategory::Verify) {
        targetFilename = selectedSuggestionFilename(levelID);
    }

    std::string itemType;
    for (auto const& it : m_items) {
        if (it.levelID == levelID && it.type == "user") { itemType = "user"; break; }
    }

    auto spinner = PaimonLoadingOverlay::create("Loading...", 30.f);
    spinner->showLocal(m_previewPanel, 100);
    Ref<PaimonLoadingOverlay> loading = spinner;

    WeakRef<VerificationCenterLayer> self = this;
    auto cat = m_current;
    char const* errorKey = reject ? "queue.reject_error" : "queue.accept_error";
    char const* okKey = reject ? "queue.rejected" : "queue.accepted";
    auto okIcon = reject ? NotificationIcon::Warning : NotificationIcon::Success;

    auto done = [self, loading, cat, errorKey, okKey, okIcon](bool success, std::string const& message) {
        auto layer = self.lock();
        if (loading) loading->dismiss();
        if (!layer) return;
        layer->m_actionPending = false;

        if (success) {
            PaimonNotify::show(Localization::get().getString(okKey).c_str(), okIcon);
            // reload from the server: a level whose gallery still holds
            // other submissions must stay in the list.
            if (layer->getParent()) layer->switchTo(cat);
        } else {
            if (!paimon::modauth::isVerified()) {
                paimon::modauth::showPanel();
            }
            PaimonNotify::show(
                message.empty() ? Localization::get().getString(errorKey).c_str() : message.c_str(),
                NotificationIcon::Error);
        }
    };

    if (reject) {
        ThumbnailAPI::get().rejectQueueItem(levelID, cat, username, paimon::loc::tx("Rechazado por moderador", "Rejected by moderator"),
                                            done, itemType, targetFilename);
    } else {
        ThumbnailAPI::get().acceptQueueItem(levelID, cat, username, done,
                                            targetFilename, itemType, acceptAll);
    }
}

void VerificationCenterLayer::onAccept(CCObject* sender) {
    runQueueAction(static_cast<CCNode*>(sender)->getTag(), /*acceptall=*/false, /*reject=*/false);
}

void VerificationCenterLayer::onAcceptAll(CCObject* sender) {
    runQueueAction(static_cast<CCNode*>(sender)->getTag(), /*acceptall=*/true, /*reject=*/false);
}

void VerificationCenterLayer::onReject(CCObject* sender) {
    runQueueAction(static_cast<CCNode*>(sender)->getTag(), /*acceptall=*/false, /*reject=*/true);
}

void VerificationCenterLayer::onClaimLevel(CCObject* sender) {
    if (!paimon::modauth::isVerified()) {
        paimon::modauth::showPanel();
        return;
    }

    int lvl = static_cast<CCNode*>(sender)->getTag();

    std::string username;
    int accountID = 0;
    if (auto gm = GameManager::get()) {
        username = gm->m_playerName;
        if (auto* am = GJAccountManager::get()) accountID = am->m_accountID;
    }

    if (username.empty() || accountID <= 0) {
        PaimonNotify::show(Localization::get().getString("level.account_required").c_str(), NotificationIcon::Error);
        return;
    }

    std::string itemType;
    std::string existingClaimedBy;
    for (auto const& it : m_items) {
        if (it.levelID == lvl) {
            if (it.type == "user") itemType = "user";
            existingClaimedBy = it.claimedBy;
            break;
        }
    }

    WeakRef<VerificationCenterLayer> self = this;
    auto cat = m_current;

    auto applyLocalClaim = [self, lvl](std::string const& newClaimedBy) {
        auto layer = self.lock();
        if (!layer) return;
        for (auto& item : layer->m_items) {
            if (item.levelID == lvl) {
                item.claimedBy = newClaimedBy;
                break;
            }
        }
        for (auto& item : layer->m_allItems) {
            if (item.levelID == lvl) {
                item.claimedBy = newClaimedBy;
                break;
            }
        }
        if (layer->getParent()) {
            layer->applyFilter();
            layer->rebuildList();
        }
    };

    if (!existingClaimedBy.empty() && existingClaimedBy == username) {
        ThumbnailAPI::get().unclaimQueueItem(lvl, cat, username, [self, applyLocalClaim](bool success, std::string const& message) {
            auto layer = self.lock();
            if (!layer) return;
            if (success) {
                PaimonNotify::show(Localization::get().getString("queue.unclaimed").c_str(), NotificationIcon::Info);
                applyLocalClaim("");
            } else {
                if (!paimon::modauth::isVerified()) paimon::modauth::showPanel();
                PaimonNotify::show(
                    fmt::format(fmt::runtime(Localization::get().getString("queue.claim_error")), message).c_str(),
                    NotificationIcon::Error);
            }
        }, itemType);
        return;
    }

    if (!existingClaimedBy.empty() && existingClaimedBy != username) {
        PopupManager::get().quickPopup(
            Localization::get().getString("queue.takeover_title").c_str(),
            fmt::format(fmt::runtime(Localization::get().getString("queue.takeover_confirm")), existingClaimedBy),
            Localization::get().getString("general.cancel").c_str(),
            Localization::get().getString("queue.takeover_btn").c_str(),
            [self, lvl, cat, username, itemType, applyLocalClaim](auto*, bool confirm) {
                if (!confirm) return;
                ThumbnailAPI::get().takeoverQueueItem(lvl, cat, username, [self, username, applyLocalClaim](bool success, std::string const& message) {
                    auto layer = self.lock();
                    if (!layer) return;
                    if (success) {
                        PaimonNotify::show(Localization::get().getString("queue.taken_over").c_str(), NotificationIcon::Success);
                        applyLocalClaim(username);
                    } else {
                        if (!paimon::modauth::isVerified()) paimon::modauth::showPanel();
                        PaimonNotify::show(
                            fmt::format(fmt::runtime(Localization::get().getString("queue.claim_error")), message).c_str(),
                            NotificationIcon::Error);
                    }
                }, itemType);
            }
        ).showInstant();
        return;
    }

    PaimonNotify::show(Localization::get().getString("queue.claiming").c_str(), NotificationIcon::Info);
    ThumbnailAPI::get().claimQueueItem(lvl, cat, username, [self, username, cat, applyLocalClaim](bool success, std::string const& message) {
        auto layer = self.lock();
        if (!layer) return;

        if (success) {
            PaimonNotify::show(Localization::get().getString("queue.claimed").c_str(), NotificationIcon::Success);
            applyLocalClaim(username);
        } else {
            if (!paimon::modauth::isVerified()) paimon::modauth::showPanel();
            PaimonNotify::show(
                fmt::format(fmt::runtime(Localization::get().getString("queue.claim_error")), message).c_str(),
                NotificationIcon::Error);
            if (message.find("ALREADY_CLAIMED") != std::string::npos || message.find("claimed") != std::string::npos) {
                if (layer->getParent()) layer->switchTo(cat);
            }
        }
    }, itemType);
}

void VerificationCenterLayer::onViewReport(CCObject* sender) {
    int lvl = static_cast<CCNode*>(sender)->getTag();

    for (auto const& it : m_items) {
        if (it.levelID == lvl) {
            if (it.type == "user" && !it.reports.empty()) {
                auto popup = UserReportsPopup::create(it.reportedUsername, it.reports);
                if (popup) popup->show();
                return;
            }
            std::string note = it.note;
            if (note.empty()) note = "No details provided";
            PopupManager::get().alert(Localization::get().getString("queue.report_reason"), note, Localization::get().getString("general.close")).showInstant();
            return;
        }
    }
}

void VerificationCenterLayer::onBanUser(CCObject* sender) {
    int accountID = static_cast<CCNode*>(sender)->getTag();

    std::string reportedUsername;
    for (auto const& it : m_items) {
        if (it.levelID == accountID && it.type == "user") {
            reportedUsername = it.reportedUsername;
            break;
        }
    }
    if (reportedUsername.empty()) {
        PaimonNotify::show("User report not found", NotificationIcon::Error);
        return;
    }

    WeakRef<VerificationCenterLayer> self = this;
    int capturedAccountID = accountID;
    std::string capturedUsername = reportedUsername;

    PopupManager::get().quickPopup(
        "Ban User",
        fmt::format("Are you sure you want to <cr>ban</c> <cy>{}</c>?", reportedUsername),
        "Cancel", "Ban",
        [self, capturedAccountID, capturedUsername](auto*, bool confirm) {
            if (!confirm) return;
            auto layer = self.lock();
            if (!layer) return;

            std::string modUsername;
            if (auto gm = GameManager::get()) modUsername = gm->m_playerName;

            ThumbnailAPI::get().acceptQueueItem(
                capturedAccountID, PendingCategory::Report, modUsername,
                [self, capturedUsername](bool success, std::string const& message) {
                    auto layer = self.lock();
                    if (!layer) return;
                    if (success) {
                        PaimonNotify::show(
                            fmt::format("{} has been banned", capturedUsername).c_str(),
                            NotificationIcon::Success);
                        if (layer->getParent()) layer->switchTo(PendingCategory::Report);
                    } else {
                        PaimonNotify::show(
                            fmt::format("Failed to ban: {}", message).c_str(),
                            NotificationIcon::Error);
                    }
                },
                "", "user"
            );
        }
    ).showInstant();
}

void VerificationCenterLayer::onPreviewClick(CCObject*) {
    if (m_selectedIndex < 0 || m_selectedIndex >= (int)m_items.size()) return;
    auto& item = m_items[m_selectedIndex];

    if (m_current == PendingCategory::ProfileBackground || m_current == PendingCategory::ProfileImg) {
        ProfilePage::create(item.levelID, false)->show();
    } else {
        auto dummy = CCNode::create();
        dummy->setTag(item.levelID);
        onOpenLevel(dummy);
    }
}

void VerificationCenterLayer::onPrevSuggestion(CCObject*) {
    if (m_selectedIndex < 0 || m_selectedIndex >= (int)m_items.size()) return;
    if (m_currentSuggestionIndex > 0) {
        m_currentSuggestionIndex--;
        showPreviewForItem(m_selectedIndex);
    }
}

void VerificationCenterLayer::onNextSuggestion(CCObject*) {
    if (m_selectedIndex < 0 || m_selectedIndex >= (int)m_items.size()) return;
    auto& item = m_items[m_selectedIndex];
    if (m_currentSuggestionIndex < (int)item.suggestions.size() - 1) {
        m_currentSuggestionIndex++;
        showPreviewForItem(m_selectedIndex);
    }
}

void VerificationCenterLayer::updateNavigationArrows() {
    if (m_selectedIndex < 0 || m_selectedIndex >= (int)m_items.size()) {
        if (m_prevArrowBtn) m_prevArrowBtn->setVisible(false);
        if (m_nextArrowBtn) m_nextArrowBtn->setVisible(false);
        if (m_suggestionCountLabel) m_suggestionCountLabel->setVisible(false);
        return;
    }

    auto& item = m_items[m_selectedIndex];
    int count = (int)item.suggestions.size();

    if (count <= 1) {
        if (m_prevArrowBtn) m_prevArrowBtn->setVisible(false);
        if (m_nextArrowBtn) m_nextArrowBtn->setVisible(false);
        if (m_suggestionCountLabel) m_suggestionCountLabel->setVisible(false);
        return;
    }

    if (m_prevArrowBtn) m_prevArrowBtn->setVisible(m_currentSuggestionIndex > 0);
    if (m_nextArrowBtn) m_nextArrowBtn->setVisible(m_currentSuggestionIndex < count - 1);

    if (m_suggestionCountLabel) {
        auto& sug = item.suggestions[m_currentSuggestionIndex];
        std::string counterText = fmt::format("{}/{}", m_currentSuggestionIndex + 1, count);
        if (!sug.submittedBy.empty()) {
            counterText += " by " + sug.submittedBy;
        }
        m_suggestionCountLabel->setString(counterText.c_str());
        m_suggestionCountLabel->setVisible(true);
    }
}

void VerificationCenterLayer::onToggleFilter(CCObject* sender) {
    m_filterUnclaimed = !m_filterUnclaimed;

    auto btn = static_cast<CCMenuItemSpriteExtra*>(sender);
    if (btn) {
        auto spr = paimon::ui::makeButtonSprite(
            m_filterUnclaimed ? "Unclaimed" : "All",
            m_filterUnclaimed ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Blue,
            72.f, 0.6f, "bigFont.fnt");
        btn->setNormalImage(spr);
    }

    m_selectedIndex = -1;
    m_currentSuggestionIndex = 0;
    clearPreview();
    applyFilter();
    rebuildList();
}

void VerificationCenterLayer::applyFilter() {
    if (m_filterUnclaimed) {
        m_items.clear();
        for (auto const& item : m_allItems) {
            if (item.claimedBy.empty()) {
                m_items.push_back(item);
            }
        }
    } else {
        m_items = m_allItems;
    }
}

void VerificationCenterLayer::onSession(CCObject*) {
    paimon::modauth::showPanel();
}

void VerificationCenterLayer::onRefresh(CCObject*) {
    switchTo(m_current);
}
