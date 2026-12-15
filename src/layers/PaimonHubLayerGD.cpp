#include "PaimonHubLayer.hpp"
#include "PaimonHubData.hpp"
#include "../features/obs/ui/ObsStudioPopup.hpp"
#include "../features/quick-hub/ui/RadialConfigPopup.hpp"
#include "../features/guide/services/PaimonGuideService.hpp"
#include "../features/guide/GuideEvents.hpp"
#include "../features/updates/services/UpdateChecker.hpp"
#include "../features/updates/ui/UpdateCenterPopup.hpp"
#include "../ui/FeatureInfoPopup.hpp"
#include "../ui/FeatureConfigPopup.hpp"
#include "../ui/PaimonUI.hpp"
#include "../utils/SpriteHelper.hpp"
#include "../utils/PaimonNotification.hpp"
#include "../utils/Localization.hpp"
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <algorithm>
#include <array>

using namespace geode::prelude;
using namespace paimon::hubdata;

namespace {

using paimon::loc::tr;

void setItemScale(CCMenuItemSpriteExtra* item, float scale) {
    if (!item) return;
    item->setScale(scale);
    item->m_baseScale = scale;
}


constexpr float kPanelL = 15.f;
constexpr float kPanelB = 15.f;
constexpr float kPanelH = 250.f;
constexpr float kTileW  = 118.f;
constexpr float kTileH  = 44.f;
constexpr float kColGap = 128.f;
constexpr float kHintBarY = 22.f;
constexpr float kHintBarH = 26.f;

constexpr std::array<char const*, 7> kCatButtonFiles = {
    "GJ_button_01.png", "GJ_button_02.png", "GJ_button_03.png",
    "GJ_button_06.png", "GJ_button_05.png", "GJ_button_04.png",
    "GJ_button_02.png",
};


CCScale9Sprite* makeGDTile(
    std::string const& bgFile,
    std::string const& title,
    std::string const& desc,
    float w = kTileW, float h = kTileH,
    std::string const& iconFrame = ""
) {
    auto bg = paimon::SpriteHelper::safeCreateScale9(bgFile.c_str());
    if (!bg) bg = CCScale9Sprite::create("GJ_button_04.png");
    if (!bg) return nullptr;
    bg->setContentSize({w, h});

    float textLeft = w / 2.f;
    if (!iconFrame.empty()) {
        if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(iconFrame.c_str())) {
            float longest = std::max(icon->getContentSize().width, icon->getContentSize().height);
            icon->setScale(longest > 0.f ? 18.f / longest : 1.f);
            icon->setPosition({14.f, h / 2.f});
            bg->addChild(icon, 2);
            textLeft = w / 2.f + 8.f;
        }
    }

    auto titleLbl = CCLabelBMFont::create(title.c_str(), "bigFont.fnt");
    titleLbl->setScale(0.32f);
    paimon::ui::shrinkLabelToFit(titleLbl, w - 14.f);
    titleLbl->setPosition({textLeft, desc.empty() ? h / 2.f : h - 15.f});
    bg->addChild(titleLbl, 1);

    if (!desc.empty()) {
        auto descLbl = CCLabelBMFont::create(desc.c_str(), "bigFont.fnt");
        descLbl->setScale(0.155f);
        descLbl->setColor({235, 240, 255});
        descLbl->setOpacity(210);
        paimon::ui::shrinkLabelToFit(descLbl, w - 14.f);
        descLbl->setPosition({textLeft, 11.f});
        bg->addChild(descLbl, 1);
    }
    return bg;
}

float gridColX(float cx, int col, int countInRow) {
    float offset = (3 - countInRow) * 0.5f;
    return cx + (static_cast<float>(col) - 1.f + offset) * kColGap;
}

void animateTileEntrance(CCNode* btn, size_t index, CCPoint target) {
    btn->setPosition({target.x, target.y - 14.f});
    btn->setScale(0.f);
    btn->runAction(CCSequence::create(
        CCDelayTime::create(0.03f * static_cast<float>(index)),
        CCSpawn::create(
            CCEaseBackOut::create(CCMoveTo::create(0.22f, target)),
            CCScaleTo::create(0.22f, 1.f),
            nullptr
        ),
        nullptr
    ));
}

} // namespace

void PaimonHubLayer::buildGDShell() {
    auto winSize = CCDirector::get()->getWinSize();
    float cx = winSize.width / 2.f;
    float top = winSize.height;

    if (auto bg = paimon::ui::decorateScene(this, {40, 70, 160}, true)) {
        m_bgNode = bg;
        m_bgColorHome = {40, 70, 160};
        m_bgColorSub  = {0, 102, 255};
    } else {
        auto flat = CCLayerColor::create(ccc4(30, 50, 120, 255));
        flat->setContentSize(winSize);
        this->addChild(flat, -2);
        m_bgNode = flat;
        m_bgColorHome = {30, 50, 120};
        m_bgColorSub  = {0, 102, 255};
    }

    m_mainMenu = paimon::ui::makeZeroMenu("paimon-hub-main-menu"_spr);
    this->addChild(m_mainMenu, 10);

    auto backSpr = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
    auto backBtn = CCMenuItemSpriteExtra::create(backSpr, this, menu_selector(PaimonHubLayer::onBack));
    backBtn->setPosition({20.f, top - 20.f});
    setItemScale(backBtn, 0.75f);
    m_mainMenu->addChild(backBtn);

    auto title = CCLabelBMFont::create(tr("pai.hub.title", "Paimbnails").c_str(), "goldFont.fnt");
    title->setAnchorPoint({0.f, 0.5f});
    title->setPosition({46.f, top - 20.f});
    title->setScale(0.48f);
    this->addChild(title);

    std::vector<std::string> tabNames = {
        tr("pai.hub.tab.home", "Inicio"),
        tr("pai.hub.tab.forum", "Forum"),
        tr("pai.hub.tab.ideas", "Ideas"),
        tr("pai.hub.tab.mods", "Mods")
    };
    auto tabBar = CCMenu::create();
    tabBar->setID("paimon-hub-tab-bar"_spr);
    tabBar->setPosition({cx + 6.f, top - 20.f});
    tabBar->setContentSize({250.f, 24.f});
    tabBar->setAnchorPoint({0.5f, 0.5f});
    tabBar->setLayout(
        RowLayout::create()
            ->setGap(5.f)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Center)
    );
    this->addChild(tabBar, 10);

    m_tabBtns.clear();
    static char const* kTabIds[] = {"home-tab-btn"_spr, "forum-tab-btn"_spr, "ideas-tab-btn"_spr, "mods-tab-btn"_spr};
    for (int i = 0; i < 4; i++) {
        auto spr = ButtonSprite::create(tabNames[i].c_str(), "bigFont.fnt", "GJ_button_04.png", .8f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(PaimonHubLayer::onTabSwitch));
        setItemScale(btn, 0.36f);
        btn->setTag(i);
        btn->setID(kTabIds[i]);
        tabBar->addChild(btn);
        m_tabBtns.push_back(btn);
    }
    tabBar->updateLayout();

    auto uiSpr = ButtonSprite::create(tr("pai.hub.style.classic", paimon::loc::tx("UI: Clasica", "UI: Classic")).c_str(), "bigFont.fnt", "GJ_button_06.png", .8f);
    auto uiBtn = CCMenuItemSpriteExtra::create(uiSpr, this, menu_selector(PaimonHubLayer::onToggleUIStyle));
    setItemScale(uiBtn, 0.32f);
    uiBtn->setID("ui-style-btn"_spr);
    uiBtn->setPosition({winSize.width - 42.f, top - 20.f});
    m_mainMenu->addChild(uiBtn);

    auto updSpr = ButtonSprite::create(tr("pai.hub.btn.updates", "Updates").c_str(), "bigFont.fnt", "GJ_button_02.png", .8f);
    auto updBtn = CCMenuItemSpriteExtra::create(updSpr, this, menu_selector(PaimonHubLayer::onCheckUpdate));
    setItemScale(updBtn, 0.32f);
    updBtn->setID("updates-btn"_spr);
    updBtn->setPosition({winSize.width - 100.f, top - 20.f});
    m_mainMenu->addChild(updBtn);

    auto addTab = [this](CCLayerRGBA*& tab, CCMenu*& menu, char const* tabId, char const* menuId, bool visible) {
        tab = CCLayerRGBA::create();
        tab->setID(tabId);
        tab->setCascadeOpacityEnabled(true);
        tab->setVisible(visible);
        this->addChild(tab, 5);
        menu = paimon::ui::makeZeroMenu(menuId);
        menu->setVisible(visible);
        this->addChild(menu, 11);
    };
    addTab(m_homeTab, m_homeMenu, "home-tab"_spr, "home-menu"_spr, true);
    addTab(m_forumTab, m_forumMenu, "forum-tab"_spr, "forum-menu"_spr, false);
    addTab(m_ideasTab, m_ideasMenu, "ideas-tab"_spr, "ideas-menu"_spr, false);
    addTab(m_modsTab, m_modsMenu, "mods-tab"_spr, "mods-menu"_spr, false);

    gdBuildHome();
    buildForumTab();
    buildIdeasTab();
    buildModsTab();
    switchTab(0);

    {
        auto& chk = paimon::updates::UpdateChecker::get();
        std::string verText = fmt::format(
            fmt::runtime(tr("pai.hub.version", "Version: {}")), fmt::format("v{}", chk.localVersion())
        );
        auto verLbl = CCLabelBMFont::create(verText.c_str(), "bigFont.fnt");
        verLbl->setColor({180, 195, 235});
        verLbl->setOpacity(160);

        auto* verBtn = CCMenuItemExt::createSpriteExtra(verLbl, [](CCMenuItemSpriteExtra*) {
            if (auto popup = paimon::updates::UpdateCenterPopup::create()) popup->show();
        });
        setItemScale(verBtn, 0.2f);
        verBtn->setID("hub-version-btn"_spr);
        verBtn->setAnchorPoint({0.f, 0.5f});
        verBtn->setPosition({17.f, 7.f});
        m_mainMenu->addChild(verBtn);
    }

    this->schedule(schedule_selector(PaimonHubLayer::refreshUpdateBadge), 1.f);
    refreshUpdateBadge(0.f);

    if (!Mod::get()->getSavedValue<bool>("hub-gd-tour-done", false)) {
        this->runAction(CCSequence::create(
            CCDelayTime::create(0.7f),
            CCCallFunc::create(this, callfunc_selector(PaimonHubLayer::gdStartTour)),
            nullptr
        ));
    }
}

void PaimonHubLayer::gdBuildHome() {
    auto winSize = CCDirector::get()->getWinSize();
    float panelW = winSize.width - 30.f;

    auto panel = CCScale9Sprite::create("GJ_square01.png");
    if (panel) {
        panel->setAnchorPoint({0.f, 0.f});
        panel->setContentSize({panelW, kPanelH});
        panel->setPosition({kPanelL, kPanelB});
        panel->setID("gd-home-panel"_spr);
        m_homeTab->addChild(panel, 0);
    }

    WeakRef<PaimonHubLayer> hubRef = this;
    m_searchInput = TextInput::create(120.f, tr("pai.hub.search", paimon::loc::tx("Buscar...", "Search...")).c_str(), "chatFont.fnt");
    if (m_searchInput) {
        m_searchInput->setCommonFilter(CommonFilter::Text);
        m_searchInput->setMaxCharCount(20);
        m_searchInput->setPosition({winSize.width - 88.f, 243.f});
        m_searchInput->setScale(0.62f);
        m_searchInput->setCallback([hubRef](std::string const& q) {
            auto selfRef = hubRef.lock();
            auto* hub = selfRef.data();
            if (!hub || !hub->getParent()) return;
            if (q.empty()) {
                if (hub->m_gdHomeState == 2) hub->gdShowCategories();
            } else {
                hub->gdShowSearchResults(q);
            }
        });
        m_homeTab->addChild(m_searchInput, 10);
    }

    float hintBarW = panelW - 24.f - 76.f;
    auto hintBg = CCScale9Sprite::create("GJ_square02.png");
    if (hintBg) {
        hintBg->setAnchorPoint({0.f, 0.f});
        hintBg->setContentSize({hintBarW, kHintBarH});
        hintBg->setPosition({kPanelL + 12.f, kHintBarY});
        hintBg->setID("gd-hint-bar"_spr);
        m_homeTab->addChild(hintBg, 2);
    }
    if (auto infoIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_infoIcon_001.png")) {
        infoIcon->setScale(0.45f);
        infoIcon->setPosition({kPanelL + 24.f, kHintBarY + kHintBarH / 2.f});
        m_homeTab->addChild(infoIcon, 3);
    }
    m_gdHintLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_gdHintLabel->setAnchorPoint({0.f, 0.5f});
    m_gdHintLabel->setPosition({kPanelL + 38.f, kHintBarY + kHintBarH / 2.f});
    m_gdHintLabel->setScale(0.185f);
    m_gdHintLabel->setColor({235, 235, 245});
    m_homeTab->addChild(m_gdHintLabel, 3);

    auto tourSpr = ButtonSprite::create(tr("pai.hub.gd.tour", paimon::loc::tx("Guia", "Guide")).c_str(), "goldFont.fnt", "GJ_button_06.png", .8f);
    auto tourBtn = CCMenuItemExt::createSpriteExtra(tourSpr, [hubRef](CCMenuItemSpriteExtra*) {
        auto selfRef = hubRef.lock();
        auto* hub = selfRef.data();
        if (hub && hub->getParent()) hub->gdStartTour();
    });
    setItemScale(tourBtn, 0.42f);
    tourBtn->setID("gd-tour-btn"_spr);
    tourBtn->setPosition({winSize.width - kPanelL - 47.f, kHintBarY + kHintBarH / 2.f});
    m_homeMenu->addChild(tourBtn, 5);

    m_gdContent = CCNode::create();
    m_gdContent->setID("gd-home-content"_spr);
    m_homeTab->addChild(m_gdContent, 2);

    m_gdContentMenu = paimon::ui::makeZeroMenu("gd-home-content-menu"_spr);
    m_homeMenu->addChild(m_gdContentMenu, 3);

    gdShowCategories(true);
}

void PaimonHubLayer::gdClearContent() {
    if (m_gdContent) m_gdContent->removeAllChildren();
    if (m_gdContentMenu) m_gdContentMenu->removeAllChildren();
    if (m_gdScroll) {
        m_gdScroll->removeFromParent();
        m_gdScroll = nullptr;
    }
}

void PaimonHubLayer::gdSetHint(std::string const& text) {
    if (!m_gdHintLabel) return;
    auto winSize = CCDirector::get()->getWinSize();
    float maxW = (winSize.width - 30.f - 24.f - 76.f) - 32.f;
    m_gdHintLabel->setString(text.c_str());
    m_gdHintLabel->setScale(0.185f);
    paimon::ui::shrinkLabelToFit(m_gdHintLabel, maxW);
    m_gdHintLabel->stopAllActions();
    m_gdHintLabel->setOpacity(0);
    m_gdHintLabel->runAction(CCFadeTo::create(0.25f, 255));
}

void PaimonHubLayer::gdShowCategories(bool animate) {
    if (!m_gdContent || !m_gdContentMenu) return;
    paimon::obs::markHubObsNoticeAcknowledged(false);
    gdClearContent();
    m_gdHomeState = 0;
    if (m_searchInput && !m_searchInput->getString().empty()) {
        m_searchInput->setString("");
    }

    auto winSize = CCDirector::get()->getWinSize();
    float cx = winSize.width / 2.f;
    auto categories = getHubCategories();

    auto header = CCLabelBMFont::create(
        tr("pai.hub.gd.step1", paimon::loc::tx("Paso 1: Elige que personalizar", "Step 1: Choose what to customize")).c_str(), "goldFont.fnt");
    header->setAnchorPoint({0.f, 0.5f});
    header->setPosition({30.f, 247.f});
    header->setScale(0.4f);
    m_gdContent->addChild(header);

    auto sub = CCLabelBMFont::create(
        tr("pai.hub.gd.step1.sub", paimon::loc::tx("Toca una categoria para ver sus opciones", "Tap a category to see its options")).c_str(), "bigFont.fnt");
    sub->setAnchorPoint({0.f, 0.5f});
    sub->setPosition({30.f, 230.f});
    sub->setScale(0.195f);
    sub->setColor({200, 205, 225});
    m_gdContent->addChild(sub);

    size_t n = categories.size();
    WeakRef<PaimonHubLayer> self = this;
    for (size_t i = 0; i < n; i++) {
        int row = static_cast<int>(i / 3);
        int col = static_cast<int>(i % 3);
        int countInRow = std::min<int>(3, static_cast<int>(n) - row * 3);

        float x = gridColX(cx, col, countInRow);
        float y = 190.f - row * 50.f;

        auto tile = makeGDTile(
            kCatButtonFiles[i % kCatButtonFiles.size()],
            categories[i].title, categories[i].shortDesc,
            kTileW, kTileH, categories[i].icon
        );
        if (!tile) continue;

        int catIdx = static_cast<int>(i);
        auto btn = CCMenuItemExt::createSpriteExtra(tile, [self, catIdx](CCMenuItemSpriteExtra*) {
            auto selfRef = self.lock();
            auto* hub = selfRef.data();
            if (hub && hub->getParent()) {
                hub->gdShowCategory(catIdx);
                if (catIdx == 6) {
                    paimon::obs::markHubObsNoticeAcknowledged(true);
                    paimon::obs::showExperimentalNoticeIfNeeded();
                } else {
                    paimon::obs::markHubObsNoticeAcknowledged(false);
                }
            }
        });
        m_gdContentMenu->addChild(btn);

        if (animate) animateTileEntrance(btn, i, {x, y});
        else btn->setPosition({x, y});
    }

    gdSetHint(tr("pai.hub.gd.hint.cats",
        paimon::loc::tx(
            "Toca una categoria. Con la lupa de arriba buscas cualquier ajuste por nombre.",
            "Tap a category. Use the search bar above to find any setting by name."
        )));
}

void PaimonHubLayer::gdShowCategory(int idx) {
    if (!m_gdContent || !m_gdContentMenu) return;
    auto categories = getHubCategories();
    if (idx < 0 || idx >= static_cast<int>(categories.size())) return;

    gdClearContent();
    m_gdHomeState = 1;
    m_gdCategoryIdx = idx;
    auto const& cat = categories[idx];

    auto winSize = CCDirector::get()->getWinSize();
    float cx = winSize.width / 2.f;
    WeakRef<PaimonHubLayer> self = this;

    auto backSpr = CCSprite::createWithSpriteFrameName("GJ_arrow_03_001.png");
    auto backBtn = CCMenuItemExt::createSpriteExtra(backSpr, [self](CCMenuItemSpriteExtra*) {
        auto selfRef = self.lock();
        auto* hub = selfRef.data();
        if (hub && hub->getParent()) hub->gdShowCategories();
    });
    setItemScale(backBtn, 0.62f);
    backBtn->setID("gd-cat-back-btn"_spr);
    backBtn->setPosition({34.f, 241.f});
    m_gdContentMenu->addChild(backBtn);

    auto crumbHome = CCLabelBMFont::create(tr("pai.hub.gd.home", paimon::loc::tx("Inicio >", "Home >")).c_str(), "bigFont.fnt");
    crumbHome->setAnchorPoint({0.f, 0.5f});
    crumbHome->setScale(0.26f);
    crumbHome->setColor({170, 180, 205});
    crumbHome->setPosition({52.f, 246.f});
    m_gdContent->addChild(crumbHome);

    auto crumbCat = CCLabelBMFont::create(cat.title.c_str(), "goldFont.fnt");
    crumbCat->setAnchorPoint({0.f, 0.5f});
    crumbCat->setScale(0.42f);
    crumbCat->setColor(cat.color);
    crumbCat->setPosition({52.f + crumbHome->getScaledContentSize().width + 6.f, 246.f});
    m_gdContent->addChild(crumbCat);

    auto infoBtn = CCMenuItemExt::createSpriteExtra(
        CCSprite::createWithSpriteFrameName("GJ_infoIcon_001.png"),
        [self, idx](CCMenuItemSpriteExtra*) {
            auto selfRef = self.lock();
            auto* hub = selfRef.data();
            if (!hub || !hub->getParent()) return;
            auto cats = getHubCategories();
            if (idx < 0 || idx >= static_cast<int>(cats.size())) return;
            auto sections = cats[idx].getInfo();
            if (auto popup = paimon::ui::FeatureInfoPopup::create(cats[idx].title, sections)) {
                popup->show();
            }
        }
    );
    setItemScale(infoBtn, 0.42f);
    infoBtn->setPosition({
        52.f + crumbHome->getScaledContentSize().width + 6.f
            + crumbCat->getScaledContentSize().width + 12.f,
        246.f
    });
    m_gdContentMenu->addChild(infoBtn);

    auto step = CCLabelBMFont::create(
        tr("pai.hub.gd.step2", paimon::loc::tx("Paso 2: Elige una accion", "Step 2: Choose an action")).c_str(), "bigFont.fnt");
    step->setAnchorPoint({0.f, 0.5f});
    step->setScale(0.2f);
    step->setColor({255, 222, 120});
    step->setPosition({52.f, 228.f});
    m_gdContent->addChild(step);

    auto desc = CCLabelBMFont::create(cat.shortDesc.c_str(), "bigFont.fnt");
    desc->setAnchorPoint({0.f, 0.5f});
    desc->setScale(0.185f);
    desc->setColor({195, 200, 220});
    desc->setPosition({52.f + step->getScaledContentSize().width + 12.f, 228.f});
    paimon::ui::shrinkLabelToFit(desc, winSize.width - 100.f - step->getScaledContentSize().width);
    m_gdContent->addChild(desc);

    auto actions = getHubActions(idx);
    for (auto& act : actions) act.categoryIndex = idx;

    if (idx == 5) {
        actions.push_back({
            "Quick Hub", "GJ_button_06.png",
            [](PaimonHubLayer*) {
                if (auto popup = paimon::quickhub::RadialConfigPopup::create()) popup->show();
            },
            5, paimon::loc::tx("Menu radial rapido", "Quick radial menu")
        });
    }
    if (idx == 0) {
        bool guideOn = paimon::guide::PaimonGuideService::get().isEnabled();
        actions.push_back({
            guideOn ? paimon::loc::tx("Guia: ON", "Guide: ON") : paimon::loc::tx("Guia: OFF", "Guide: OFF"),
            guideOn ? "GJ_button_01.png" : "GJ_button_03.png",
            [](PaimonHubLayer* hub) {
                using namespace paimon::guide;
                bool newState = !PaimonGuideService::get().isEnabled();
                PaimonGuideService::get().setEnabled(newState);
                GuideEnabledChangedEvent(kGuideEventFilter).send(newState);
                PaimonNotify::show(
                    newState
                        ? Localization::get().getString("pai.guide.toggle.on")
                        : Localization::get().getString("pai.guide.toggle.off"),
                    newState ? NotificationIcon::Success : NotificationIcon::None
                );
                hub->gdShowCategory(0); // refresh the on/off label
            },
            0, paimon::loc::tx("Asistente Paimon en el menu", "Paimon assistant in the menu")
        });
    }

    size_t n = actions.size();
    int rows = static_cast<int>((n + 2) / 3);
    float gridH = rows * kTileH + (rows - 1) * 6.f;
    float gridCenterY = 128.f;
    float topRowY = gridCenterY + gridH / 2.f - kTileH / 2.f;

    for (size_t i = 0; i < n; i++) {
        auto const& action = actions[i];
        int row = static_cast<int>(i / 3);
        int col = static_cast<int>(i % 3);
        int countInRow = std::min<int>(3, static_cast<int>(n) - row * 3);

        float x = gridColX(cx, col, countInRow);
        float y = topRowY - row * 50.f;

        auto tile = makeGDTile(action.sprite, action.title, action.desc);
        if (!tile) continue;

        auto btn = CCMenuItemExt::createSpriteExtra(tile, [self, action](CCMenuItemSpriteExtra*) {
            auto selfRef = self.lock();
            auto* hub = selfRef.data();
            if (hub && hub->getParent()) action.onPress(hub);
        });
        m_gdContentMenu->addChild(btn);
        animateTileEntrance(btn, i, {x, y});

        if (i == 0) {
            auto outline = paimon::SpriteHelper::createRoundedRectOutline(
                kTileW + 10.f, kTileH + 10.f, 7.f,
                {255 / 255.f, 222 / 255.f, 90 / 255.f, 0.9f}, 2.f
            );
            if (outline) {
                outline->setAnchorPoint({0.5f, 0.5f});
                outline->setPosition({x, y});
                m_gdContent->addChild(outline, 1);
                outline->runAction(CCRepeatForever::create(CCSequence::create(
                    CCScaleTo::create(0.55f, 1.045f),
                    CCScaleTo::create(0.55f, 1.f),
                    nullptr
                )));
            }
            auto tag = CCLabelBMFont::create(
                tr("pai.hub.gd.recommended", paimon::loc::tx("EMPIEZA AQUI", "START HERE")).c_str(), "goldFont.fnt");
            tag->setScale(0.24f);
            tag->setPosition({x, y + kTileH / 2.f + 12.f});
            m_gdContent->addChild(tag, 2);
            tag->runAction(CCRepeatForever::create(CCSequence::create(
                CCFadeTo::create(0.55f, 150),
                CCFadeTo::create(0.55f, 255),
                nullptr
            )));
        }
    }

    gdSetHint(fmt::format(
        fmt::runtime(tr("pai.hub.gd.hint.cat",
            paimon::loc::tx(
                "Estas en {}. El boton con borde dorado es el punto de partida recomendado.",
                "You are in {}. The gold-bordered button is the recommended starting point."
            ))),
        cat.title
    ));
}

void PaimonHubLayer::gdShowSearchResults(std::string const& query) {
    if (!m_gdContent || !m_gdContentMenu) return;
    gdClearContent();
    m_gdHomeState = 2;

    auto winSize = CCDirector::get()->getWinSize();
    auto categories = getHubCategories();

    auto toLower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    std::string lowerQuery = toLower(query);
    std::vector<HubActionMeta> results;
    for (size_t catIdx = 0; catIdx < categories.size(); ++catIdx) {
        for (auto const& act : getHubActions(static_cast<int>(catIdx))) {
            if (toLower(act.title).find(lowerQuery) == std::string::npos &&
                toLower(categories[catIdx].title).find(lowerQuery) == std::string::npos) continue;
            HubActionMeta entry = act;
            entry.categoryIndex = static_cast<int>(catIdx);
            entry.desc = categories[catIdx].title;
            results.push_back(std::move(entry));
        }
    }
    bool isSpanish = Mod::get()->getSettingValue<std::string>("language") == "spanish";
    for (auto const& gs : getGranularSettings()) {
        if (toLower(gs.englishName).find(lowerQuery) == std::string::npos &&
            toLower(gs.spanishName).find(lowerQuery) == std::string::npos) continue;
        HubActionMeta entry;
        entry.title = isSpanish ? gs.spanishName : gs.englishName;
        entry.sprite = "GJ_button_02.png";
        entry.categoryIndex = gs.categoryIndex;
        entry.desc = categories[gs.categoryIndex].title;
        entry.onPress = [gs](PaimonHubLayer*) {
            paimon::ui::openFeatureConfigFor(gs.englishName, gs.categoryIndex);
        };
        results.push_back(std::move(entry));
    }

    auto header = CCLabelBMFont::create(
        tr("pai.hub.search_results", paimon::loc::tx("Resultados", "Search results")).c_str(), "goldFont.fnt");
    header->setAnchorPoint({0.f, 0.5f});
    header->setPosition({30.f, 247.f});
    header->setScale(0.4f);
    m_gdContent->addChild(header);

    auto sub = CCLabelBMFont::create(
        fmt::format(fmt::runtime(tr("pai.hub.gd.search.count", paimon::loc::tx("{} coincidencias", "{} matches"))), results.size()).c_str(),
        "bigFont.fnt");
    sub->setAnchorPoint({0.f, 0.5f});
    sub->setPosition({30.f, 230.f});
    sub->setScale(0.195f);
    sub->setColor({200, 205, 225});
    m_gdContent->addChild(sub);

    if (results.empty()) {
        auto none = CCLabelBMFont::create(
            tr("pai.hub.gd.search.none", paimon::loc::tx("Sin resultados. Prueba con otra palabra.", "No results. Try another word.")).c_str(),
            "bigFont.fnt");
        none->setPosition({winSize.width / 2.f, 135.f});
        none->setScale(0.3f);
        none->setColor({190, 195, 215});
        m_gdContent->addChild(none);
        gdSetHint(tr("pai.hub.gd.hint.search",
            paimon::loc::tx("Toca un resultado para abrir su configuracion directamente.", "Tap a result to open its settings directly.")));
        return;
    }

    float scrollW = winSize.width - 60.f;
    float scrollH = 168.f;
    m_gdScroll = ScrollLayer::create(CCSize{scrollW, scrollH});
    if (m_gdScroll) m_gdScroll->setAnchorPoint({0.f, 0.f});
    m_gdScroll->setPosition({30.f, 42.f});
    m_gdScroll->setID("gd-search-scroll"_spr);
    m_homeTab->addChild(m_gdScroll, 3);

    float sCx = scrollW / 2.f;
    size_t n = results.size();
    int rows = static_cast<int>((n + 2) / 3);
    float rowH = 50.f;
    float contentH = std::max(scrollH, rows * rowH + 8.f);
    m_gdScroll->m_contentLayer->setContentSize({scrollW, contentH});

    auto scrollMenu = CCMenu::create();
    scrollMenu->setPosition({0, 0});
    scrollMenu->setContentSize(m_gdScroll->m_contentLayer->getContentSize());
    m_gdScroll->m_contentLayer->addChild(scrollMenu, 10);

    WeakRef<PaimonHubLayer> self = this;
    for (size_t i = 0; i < n; i++) {
        auto const& entry = results[i];
        int row = static_cast<int>(i / 3);
        int col = static_cast<int>(i % 3);
        int countInRow = std::min<int>(3, static_cast<int>(n) - row * 3);

        float x = gridColX(sCx, col, countInRow);
        float y = contentH - (row * rowH + rowH / 2.f + 4.f);

        auto tile = makeGDTile(entry.sprite, entry.title, entry.desc);
        if (!tile) continue;

        auto btn = CCMenuItemExt::createSpriteExtra(tile, [self, entry](CCMenuItemSpriteExtra*) {
            auto selfRef = self.lock();
            auto* hub = selfRef.data();
            if (hub && hub->getParent()) entry.onPress(hub);
        });
        btn->setPosition({x, y});
        scrollMenu->addChild(btn);
    }
    m_gdScroll->scrollToTop();

    gdSetHint(tr("pai.hub.gd.hint.search",
        paimon::loc::tx("Toca un resultado para abrir su configuracion directamente.", "Tap a result to open its settings directly.")));
}

namespace {
struct GDTourStep {
    CCRect target;
    std::string title;
    std::string body;
};

std::vector<GDTourStep> makeTourSteps(CCSize winSize) {
    float cx = winSize.width / 2.f;
    float panelW = winSize.width - 30.f;
    return {
        {{kPanelL, kPanelB, panelW, kPanelH},
         tr("pai.hub.gd.tour1.title", paimon::loc::tx("Nuevo Paimon Hub", "New Paimon Hub")),
         tr("pai.hub.gd.tour1.body", paimon::loc::tx("Este es el hub con estilo GD.\nTe enseño lo basico en 5 pasos.", "This is the GD-style hub.\nI'll show you the basics in 5 steps."))},
        {{cx - 187.f, 62.f, 374.f, 152.f},
         tr("pai.hub.gd.tour2.title", paimon::loc::tx("Categorias", "Categories")),
         tr("pai.hub.gd.tour2.body", paimon::loc::tx("Todas las funciones del mod,\nagrupadas en tarjetas.\nToca una y elige la accion.", "All mod features,\ngrouped into cards.\nTap one and choose an action."))},
        {{winSize.width - 130.f, 230.f, 92.f, 26.f},
         tr("pai.hub.gd.tour3.title", paimon::loc::tx("Busqueda total", "Full search")),
         tr("pai.hub.gd.tour3.body", paimon::loc::tx("Escribe cualquier ajuste y\nabrelo directo, sin navegar\npor menus.", "Type any setting and\nopen it directly, without\nbrowsing menus."))},
        {{cx - 40.f, winSize.height - 32.f, 150.f, 24.f},
         tr("pai.hub.gd.tour4.title", paimon::loc::tx("Foro Comunitario", "Community Forum")),
         tr("pai.hub.gd.tour4.body", paimon::loc::tx("Explora el foro de la comunidad\ny publica ideas desde la pestaña superior.", "Browse the community forum\nand post ideas from the top tab."))},
        {{kPanelL + 9.f, kHintBarY - 3.f, winSize.width - 30.f - 21.f - 76.f + 6.f, kHintBarH + 6.f},
         tr("pai.hub.gd.tour5.title", paimon::loc::tx("Barra de ayuda", "Help bar")),
         tr("pai.hub.gd.tour5.body", paimon::loc::tx("Aqui salen consejos segun donde\nestes. Con 'UI: Clasica' arriba\nvuelves al estilo original.", "Tips appear here based on where\nyou are. Use 'UI: Classic' above\nto return to the original style."))},
    };
}
} // namespace

void PaimonHubLayer::gdStartTour() {
    if (m_gdTourOverlay) return;
    if (m_currentTab != 0) switchTab(0);
    if (m_gdHomeState != 0) gdShowCategories(false);
    gdShowTourStep(0);
}

void PaimonHubLayer::gdShowTourStep(int step) {
    auto winSize = CCDirector::get()->getWinSize();
    auto steps = makeTourSteps(winSize);
    if (step < 0 || step >= static_cast<int>(steps.size())) {
        gdEndTour();
        return;
    }

    if (m_gdTourOverlay) {
        m_gdTourOverlay->removeFromParent();
        m_gdTourOverlay = nullptr;
    }

    auto const& st = steps[step];
    auto overlay = CCNode::create();
    overlay->setID("gd-tour-overlay"_spr);
    this->addChild(overlay, 300);
    m_gdTourOverlay = overlay;

    auto addDim = [&](float x, float y, float w, float h) {
        if (w <= 0.f || h <= 0.f) return;
        auto dim = CCLayerColor::create(ccc4(0, 0, 0, 155));
        dim->setContentSize({w, h});
        dim->setPosition({x, y});
        overlay->addChild(dim, 0);
    };
    float tx = st.target.origin.x, ty = st.target.origin.y;
    float tw = st.target.size.width, th = st.target.size.height;
    addDim(0.f, 0.f, tx, winSize.height);
    addDim(tx + tw, 0.f, winSize.width - tx - tw, winSize.height);
    addDim(tx, 0.f, tw, ty);
    addDim(tx, ty + th, tw, winSize.height - ty - th);

    if (auto frame = paimon::SpriteHelper::createRoundedRectOutline(
            tw + 10.f, th + 10.f, 8.f, {255 / 255.f, 222 / 255.f, 90 / 255.f, 0.95f}, 2.5f)) {
        frame->setAnchorPoint({0.f, 0.f});
        frame->setPosition({tx - 5.f, ty - 5.f});
        overlay->addChild(frame, 1);
    }

    float targetCY = ty + th / 2.f;
    bool cardAbove = targetCY < winSize.height * 0.5f;
    float cardW = 240.f, cardH = 96.f;
    float cardX = std::clamp(tx + tw / 2.f, cardW / 2.f + 10.f, winSize.width - cardW / 2.f - 10.f);
    float cardY = cardAbove
        ? std::min(ty + th + 66.f, winSize.height - cardH / 2.f - 8.f)
        : std::max(ty - 66.f, cardH / 2.f + 8.f);

    auto card = CCScale9Sprite::create("GJ_square01.png");
    if (card) {
        card->setContentSize({cardW, cardH});
        card->setPosition({cardX, cardY});
        overlay->addChild(card, 2);
    }

    auto title = CCLabelBMFont::create(st.title.c_str(), "goldFont.fnt");
    title->setScale(0.42f);
    paimon::ui::shrinkLabelToFit(title, cardW - 40.f);
    title->setPosition({cardX, cardY + cardH / 2.f - 16.f});
    overlay->addChild(title, 3);

    auto body = CCLabelBMFont::create(
        st.body.c_str(), "bigFont.fnt", kCCLabelAutomaticWidth, kCCTextAlignmentCenter);
    body->setScale(0.19f);
    paimon::ui::shrinkLabelToFit(body, cardW - 24.f);
    body->setPosition({cardX, cardY + 2.f});
    body->setColor({225, 228, 240});
    overlay->addChild(body, 3);

    if (auto arrow = paimon::SpriteHelper::safeCreateWithFrameName("GJ_arrow_01_001.png")) {
        arrow->setScale(0.6f);
        arrow->setColor({255, 222, 90});
        arrow->setRotation(cardAbove ? -90.f : 90.f);
        float arrowY = cardAbove ? ty + th + 16.f : ty - 16.f;
        arrow->setPosition({std::clamp(tx + tw / 2.f, 20.f, winSize.width - 20.f), arrowY});
        overlay->addChild(arrow, 3);
        float dir = cardAbove ? -5.f : 5.f;
        arrow->runAction(CCRepeatForever::create(CCSequence::create(
            CCEaseSineOut::create(CCMoveBy::create(0.4f, {0.f, dir})),
            CCEaseSineIn::create(CCMoveBy::create(0.4f, {0.f, -dir})),
            nullptr
        )));
    }

    auto counter = CCLabelBMFont::create(
        fmt::format("{}/{}", step + 1, steps.size()).c_str(), "bigFont.fnt");
    counter->setScale(0.22f);
    counter->setColor({255, 222, 120});
    counter->setPosition({cardX - cardW / 2.f + 24.f, cardY - cardH / 2.f + 14.f});
    overlay->addChild(counter, 3);

    auto menu = CCMenu::create();
    menu->setPosition({0, 0});
    overlay->addChild(menu, 4);
    Ref<CCMenu> menuRef = menu;
    Loader::get()->queueInMainThread([menuRef] {
        if (menuRef && menuRef->isRunning()) {
            menuRef->setHandlerPriority(-200);
        }
    });

    WeakRef<PaimonHubLayer> self = this;
    bool isLast = (step + 1 >= static_cast<int>(steps.size()));

    if (auto closeSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_closeBtn_001.png")) {
        auto closeBtn = CCMenuItemExt::createSpriteExtra(closeSpr, [self](CCMenuItemSpriteExtra*) {
            auto selfRef = self.lock();
            auto* hub = selfRef.data();
            if (hub && hub->getParent()) hub->gdEndTour();
        });
        setItemScale(closeBtn, 0.5f);
        closeBtn->setPosition({cardX - cardW / 2.f + 6.f, cardY + cardH / 2.f - 6.f});
        menu->addChild(closeBtn);
    }

    auto nextSpr = ButtonSprite::create(
        isLast ? tr("pai.hub.gd.tour.done", paimon::loc::tx("Listo!", "Done!")).c_str()
               : tr("pai.hub.gd.tour.next", paimon::loc::tx("Siguiente", "Next")).c_str(),
        "goldFont.fnt", "GJ_button_01.png", .8f);
    auto nextBtn = CCMenuItemExt::createSpriteExtra(nextSpr, [self, step, isLast](CCMenuItemSpriteExtra*) {
        auto selfRef = self.lock();
        auto* hub = selfRef.data();
        if (!hub || !hub->getParent()) return;
        if (isLast) hub->gdEndTour();
        else hub->gdShowTourStep(step + 1);
    });
    setItemScale(nextBtn, 0.5f);
    nextBtn->setPosition({cardX + cardW / 2.f - 46.f, cardY - cardH / 2.f + 14.f});
    menu->addChild(nextBtn);

    auto catcherNode = CCNode::create();
    catcherNode->setContentSize(winSize);
    auto catcher = CCMenuItemExt::createSpriteExtra(catcherNode, [self, step, isLast](CCMenuItemSpriteExtra*) {
        auto selfRef = self.lock();
        auto* hub = selfRef.data();
        if (!hub || !hub->getParent()) return;
        if (isLast) hub->gdEndTour();
        else hub->gdShowTourStep(step + 1);
    });
    catcher->setPosition({winSize.width / 2.f, winSize.height / 2.f});
    menu->addChild(catcher);

    if (card) {
        card->setScale(0.85f);
        card->runAction(CCEaseBackOut::create(CCScaleTo::create(0.22f, 1.f)));
    }
}

void PaimonHubLayer::gdEndTour() {
    if (m_gdTourOverlay) {
        m_gdTourOverlay->removeFromParent();
        m_gdTourOverlay = nullptr;
    }
    Mod::get()->setSavedValue<bool>("hub-gd-tour-done", true);
    gdSetHint(tr("pai.hub.gd.hint.tourdone",
        paimon::loc::tx(
            "Tour completado! Puedes repetirlo con el boton Guia de abajo.",
            "Tour completed! You can replay it with the Guide button below."
        )));
}
