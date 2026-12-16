#include "CursorConfigPopup.hpp"
#include "ClickEffectTunePopup.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../services/CursorManager.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/LocalAssetStore.hpp"
#include "../../../utils/InfoButton.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../ui/PaimonUI.hpp"
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
namespace kit = paimon::configkit;
using paimon::loc::tx;

class ViewportClippedMenu : public CCMenu {
public:
    static ViewportClippedMenu* create(CCNode* viewportNode) {
        auto* ret = new ViewportClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewportNode;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (!touch || !m_viewport) return CCMenu::ccTouchBegan(touch, event);
        for (auto* n = m_viewport; n; n = n->getParent()) {
            if (!n->isVisible()) return false;
        }
        auto const sz = m_viewport->getContentSize();
        auto const bl = m_viewport->convertToWorldSpace({0.f, 0.f});
        auto const tr = m_viewport->convertToWorldSpace({sz.width, sz.height});
        float const minX = std::min(bl.x, tr.x);
        float const maxX = std::max(bl.x, tr.x);
        float const minY = std::min(bl.y, tr.y);
        float const maxY = std::max(bl.y, tr.y);
        auto const pt = touch->getLocation();
        if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
            return false;
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    CCNode* m_viewport = nullptr;
};

std::string buildStatesInfo() {
    return tx(
        "<cy>Estados del cursor</c> - asigna una imagen distinta a cada uno:\n\n"
        "<cg>Normal</c>: en reposo (la flecha por defecto).\n"
        "<cb>Mover</c>: mientras mueves el raton.\n"
        "<co>Boton</c>: encima de un boton clickeable.\n"
        "<cp>Click</c>: manteniendo el click izquierdo.\n"
        "<cl>Texto</c>: sobre un campo de texto.\n"
        "<cr>Bloqueado</c>: sobre un boton desactivado.\n\n"
        "Toca un estado y luego toca una imagen de abajo para asignarla.\n"
        "Todo estado sin imagen usa la de <cg>Normal</c>.",
        "<cy>Cursor states</c> - assign a different image to each:\n\n"
        "<cg>Normal</c>: idle (the default arrow).\n"
        "<cb>Move</c>: while moving the mouse.\n"
        "<co>Button</c>: over a clickable button.\n"
        "<cp>Click</c>: while holding left click.\n"
        "<cl>Text</c>: over a text input field.\n"
        "<cr>Disabled</c>: over a disabled button.\n\n"
        "Tap a state, then tap an image below to assign it.\n"
        "Any state without an image uses <cg>Normal</c>.");
}
}



CursorConfigPopup* CursorConfigPopup::create() {
    auto ret = new CursorConfigPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}


bool CursorConfigPopup::init() {
    if (!PaimonPopup::init(480.f, 310.f)) return false;

    this->setTitle(tx("Cursor Personalizado", "Custom Cursor"), "goldFont.fnt", 0.68f, 18.f);
    this->setMouseEnabled(true);
    this->addInfoButton(tx("Estados del Cursor", "Cursor States"), buildStatesInfo());

    auto content = m_mainLayer->getContentSize();

    int cleaned = CursorManager::get().cleanupInvalidImages();
    if (cleaned > 0) {
        log::info("[CursorConfig] Cleaned up {} invalid image files from gallery", cleaned);
    }

    m_galleryTab = CCNode::create();
    m_galleryTab->setID("cursor-gallery-tab"_spr);
    m_galleryTab->setContentSize(content);
    m_mainLayer->addChild(m_galleryTab, 5);

    m_settingsTab = CCNode::create();
    m_settingsTab->setID("cursor-settings-tab"_spr);
    m_settingsTab->setContentSize(content);
    m_settingsTab->setVisible(false);
    m_mainLayer->addChild(m_settingsTab, 5);

    m_trailTab = CCNode::create();
    m_trailTab->setID("cursor-trail-tab"_spr);
    m_trailTab->setContentSize(content);
    m_trailTab->setVisible(false);
    m_mainLayer->addChild(m_trailTab, 5);

    m_transitionTab = CCNode::create();
    m_transitionTab->setID("cursor-transition-tab"_spr);
    m_transitionTab->setContentSize(content);
    m_transitionTab->setVisible(false);
    m_mainLayer->addChild(m_transitionTab, 5);

    m_clickTab = CCNode::create();
    m_clickTab->setID("cursor-click-tab"_spr);
    m_clickTab->setContentSize(content);
    m_clickTab->setVisible(false);
    m_mainLayer->addChild(m_clickTab, 5);

    m_advancedTab = CCNode::create();
    m_advancedTab->setID("cursor-advanced-tab"_spr);
    m_advancedTab->setContentSize(content);
    m_advancedTab->setVisible(false);
    m_mainLayer->addChild(m_advancedTab, 5);

    createTabButtons();

    this->schedule(schedule_selector(CursorConfigPopup::updateSmoothScroll));
    this->schedule(schedule_selector(CursorConfigPopup::updateTrailPreview));
    this->schedule(schedule_selector(CursorConfigPopup::updateTransitionPreview));
    this->schedule(schedule_selector(CursorConfigPopup::updateClickPreview));

    paimon::markDynamicPopup(this);
    return true;
}

void CursorConfigPopup::onExit() {
    flushTrailSave();
    flushTransitionSave();
    flushClickSave();
    CursorManager::get().saveConfig();
    if (m_shopTab) m_shopTab->shutdown();
    this->unschedule(schedule_selector(CursorConfigPopup::checkScrollPosition));
    this->unschedule(schedule_selector(CursorConfigPopup::updateSmoothScroll));
    this->unschedule(schedule_selector(CursorConfigPopup::updateTrailPreview));
    this->unschedule(schedule_selector(CursorConfigPopup::updateTransitionPreview));
    this->unschedule(schedule_selector(CursorConfigPopup::updateClickPreview));
    if (m_scrollArrow) {
        m_scrollArrow->stopAllActions();
    }
    Popup::onExit();
}

bool CursorConfigPopup::scrollWheel(float x, float y) {
    if (m_currentTab == 6) {
        return kit::queueWheelScroll(m_advancedScroll, x, y, m_advancedScrollTargetY, m_advancedScrollTargetSet);
    }
    if (m_currentTab == 5) {
        return kit::queueWheelScroll(m_clickScroll, x, y, m_clickScrollTargetY, m_clickScrollTargetSet);
    }
    if (m_currentTab == 4) {
        return kit::queueWheelScroll(m_transitionScroll, x, y, m_transitionScrollTargetY, m_transitionScrollTargetSet);
    }
    if (m_currentTab == 3) {
        return kit::queueWheelScroll(m_trailScroll, x, y, m_trailScrollTargetY, m_trailScrollTargetSet);
    }
    if (m_currentTab == 2) {
        return kit::queueWheelScroll(m_scrollLayer, x, y, m_settingsScrollTargetY, m_settingsScrollTargetSet);
    }
    if (m_currentTab == 1) {
        if (m_shopTab) m_shopTab->handleScrollWheel(x, y);
        return true;
    }
    if (m_currentTab == 0) {
        return kit::queueWheelScroll(m_thumbScroll, x, y, m_thumbScrollTargetY, m_thumbScrollTargetSet);
    }
    return false;
}

void CursorConfigPopup::updateSmoothScroll(float dt) {
    kit::stepWheelScroll(m_thumbScroll, m_thumbScrollTargetY, m_thumbScrollTargetSet, dt);
    kit::stepWheelScroll(m_scrollLayer, m_settingsScrollTargetY, m_settingsScrollTargetSet, dt);
    kit::stepWheelScroll(m_advancedScroll, m_advancedScrollTargetY, m_advancedScrollTargetSet, dt);
    kit::stepWheelScroll(m_trailScroll, m_trailScrollTargetY, m_trailScrollTargetSet, dt);
    kit::stepWheelScroll(m_transitionScroll, m_transitionScrollTargetY, m_transitionScrollTargetSet, dt);
    kit::stepWheelScroll(m_clickScroll, m_clickScrollTargetY, m_clickScrollTargetSet, dt);
    if (m_shopTab) m_shopTab->stepScroll(dt);
}


void CursorConfigPopup::createTabButtons() {
    auto content = m_mainLayer->getContentSize();

    auto* menu = paimon::ui::makeZeroMenu("cursor-tab-buttons-menu"_spr);
    m_mainLayer->addChild(menu, 10);

    std::pair<char const*, std::string> const tabs[] = {
        {tx("Galeria", "Gallery"), "cursor-gallery-tab-btn"_spr},
        {tx("Tienda", "Shop"), "cursor-shop-tab-btn"_spr},
        {tx("Ajustes", "Settings"), "cursor-settings-tab-btn"_spr},
        {tx("Estela", "Trail"), "cursor-trail-tab-btn"_spr},
        {tx("Transicion", "Transition"), "cursor-transition-tab-btn"_spr},
        {"Click", "cursor-click-tab-btn"_spr},
        {tx("Avanzado", "Advanced"), "cursor-advanced-tab-btn"_spr},
    };
    std::vector<CCMenuItem*> tabItems;
    int tag = 0;
    for (auto const& [label, id] : tabs) {
        auto* tab = paimon::ui::makeButton(
            label, [this] {}, paimon::ui::Btn::Gray, 0.f, 0.54f, "goldFont.fnt");
        tab->setTarget(this, menu_selector(CursorConfigPopup::onTabSwitch));
        tab->setTag(tag++);
        tab->setID(id);
        menu->addChild(tab);
        m_tabs.push_back(tab);
        tabItems.push_back(tab);
    }

    paimon::ui::matchButtonLabels(m_tabs);
    paimon::ui::layoutButtonRow(
        tabItems, 14.f, content.width - 14.f, content.height - 41.f, 4.f, paimon::ui::RowAlign::Center);

    auto* divider = paimon::ui::makeDivider(content.width - 32.f, paimon::ui::palette::gold, 110);
    divider->setPosition({content.width / 2.f, content.height - 55.f});
    m_mainLayer->addChild(divider, 6);

    onTabSwitch(m_tabs.front());
}

void CursorConfigPopup::onTabSwitch(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    if (btn->getTag() < 0 || btn->getTag() >= 7) return;
    int const prevTab = m_currentTab;
    m_currentTab = btn->getTag();
    if (prevTab == 1 && m_currentTab != 1 && m_shopTab) {
        m_shopTab->onHidden();
    }
    buildTabIfNeeded(m_currentTab);

    m_galleryTab->setVisible(m_currentTab == 0);
    if (m_shopTab)     m_shopTab->setVisible(m_currentTab == 1);
    m_settingsTab->setVisible(m_currentTab == 2);
    if (m_trailTab)    m_trailTab->setVisible(m_currentTab == 3);
    if (m_transitionTab) m_transitionTab->setVisible(m_currentTab == 4);
    if (m_clickTab)    m_clickTab->setVisible(m_currentTab == 5);
    if (m_advancedTab) m_advancedTab->setVisible(m_currentTab == 6);

    if (m_currentTab == 1 && m_shopTab) m_shopTab->onShown();
    if (m_currentTab == 3 && m_previewTrail) m_previewTrail->reset();
    if (m_currentTab == 4) replayTransitionPreview();
    if (m_currentTab == 5 && m_clickPreview) {
        m_clickPreview->reset();
        m_clickPreviewHeld = false;
        m_clickPreviewAnimTime = 999.f;
        m_clickPreviewAnimHeld = false;
    }

    for (auto* tab : m_tabs) {
        bool const active = tab->getTag() == m_currentTab;
        float const baseScale = tab->m_baseScale;
        paimon::ui::setButtonSkin(tab, active ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
        tab->updateSprite();
        tab->setScale(baseScale);
        tab->m_baseScale = baseScale;
    }
}

void CursorConfigPopup::buildTabIfNeeded(int tab) {
    if (tab < 0 || tab >= 7 || m_builtTabs[tab]) return;
    m_builtTabs[tab] = true;
    switch (tab) {
        case 0: buildGalleryTab(); break;
        case 1: buildShopTab(); break;
        case 2: buildSettingsTab(); break;
        case 3: buildTrailTab(); break;
        case 4: buildTransitionTab(); break;
        case 5: buildClickTab(); break;
        case 6: buildAdvancedTab(); break;
    }
}


char const* CursorConfigPopup::slotDisplayName(CursorState state) {
    return cursorStateName(state);
}

std::string CursorConfigPopup::currentPack() const {
    if (m_currentPackIdx < 0 || m_currentPackIdx >= (int)m_packList.size()) return "";
    return m_packList[m_currentPackIdx];
}

void CursorConfigPopup::buildGalleryTab() {
    auto content = m_mainLayer->getContentSize();
    float cx = content.width / 2.f;

    auto menu = paimon::ui::makeZeroMenu("cursor-gallery-fixed-menu"_spr);
    m_galleryTab->addChild(menu, 10);

    // State slot bar: x=14..466, y=196..250 (h=54)
    auto* slotBarBg = paimon::ui::makeInset({452.f, 54.f}, 85);
    slotBarBg->setPosition({14.f, 196.f});
    m_galleryTab->addChild(slotBarBg, 0);

    auto* slotBarBorder = NineSlice::create("GJ_square07.png");
    slotBarBorder->setScaleMultiplier(0.5f);
    slotBarBorder->setAnchorPoint({0.f, 0.f});
    slotBarBorder->setContentSize({452.f, 54.f});
    slotBarBorder->setPosition({14.f, 196.f});
    slotBarBorder->setOpacity(130);
    m_galleryTab->addChild(slotBarBorder, 2);

    auto stepLbl = CCLabelBMFont::create(
        tx("1. Toca un estado   2. Toca un cursor abajo para asignarlo",
           "1. Tap a state   2. Tap a cursor below to assign it"),
        "chatFont.fnt");
    stepLbl->setScale(0.42f);
    stepLbl->setColor(paimon::ui::palette::gold);
    stepLbl->setPosition({cx, 243.f});
    m_galleryTab->addChild(stepLbl, 3);

    constexpr float slotSize = 28.f;
    constexpr float colStep  = 68.f;
    constexpr float slotRowY = 220.f;

    for (int i = 0; i < kSlotCount; ++i) {
        CursorState state = kSlotStates[i];
        float slotX = cx + (static_cast<float>(i) - 2.5f) * colStep;
        float slotY = slotRowY;

        auto* slotPanel = NineSlice::create("GJ_square05.png");
        slotPanel->setScaleMultiplier(0.35f);
        slotPanel->setAnchorPoint({0.f, 0.f});
        slotPanel->setContentSize({slotSize, slotSize});
        slotPanel->setPosition({slotX - slotSize / 2.f, slotY - slotSize / 2.f});
        m_galleryTab->addChild(slotPanel, 1);

        auto* slotInner = paimon::ui::makeInset({22.f, 22.f}, 75, {180, 190, 205});
        slotInner->setPosition({slotX - 11.f, slotY - 11.f});
        m_galleryTab->addChild(slotInner, 2);

        auto* bg = NineSlice::create("GJ_square07.png");
        bg->setScaleMultiplier(0.35f);
        bg->setAnchorPoint({0.f, 0.f});
        bg->setContentSize({slotSize, slotSize});
        bg->setPosition({slotX - slotSize / 2.f, slotY - slotSize / 2.f});
        m_galleryTab->addChild(bg, 6);
        m_slots[i].bg = bg;

        auto label = CCLabelBMFont::create(slotDisplayName(state), "bigFont.fnt");
        label->setScale(0.18f);
        label->setPosition({slotX, 201.f});
        m_galleryTab->addChild(label, 3);
        m_slots[i].label = label;

        auto* area = CCNode::create();
        area->setContentSize({slotSize, slotSize});
        auto btn = CCMenuItemSpriteExtra::create(area, this, menu_selector(CursorConfigPopup::onActivateSlot));
        btn->setContentSize({slotSize, slotSize});
        btn->setPosition({slotX, slotY});
        btn->setTag(static_cast<int>(state));
        menu->addChild(btn);
    }

    // Pack selector ribbon: x=14..466, y=168..192 (h=24)
    constexpr float packY = 180.f;
    auto* packBg = paimon::ui::makeInset({452.f, 24.f}, 75);
    packBg->setPosition({14.f, 168.f});
    m_galleryTab->addChild(packBg, 0);

    if (auto* prevBtn = paimon::ui::makeFrameButton("GJ_arrow_02_001.png", 0.44f,
            [this] { onPackPrev(nullptr); })) {
        prevBtn->setPosition({cx - 125.f, packY});
        menu->addChild(prevBtn);
    }
    if (auto* nextBtn = paimon::ui::makeFrameButton("GJ_arrow_02_001.png", 0.44f,
            [this] { onPackNext(nullptr); })) {
        if (auto* img = typeinfo_cast<CCSprite*>(nextBtn->getNormalImage())) img->setFlipX(true);
        nextBtn->setPosition({cx + 125.f, packY});
        menu->addChild(nextBtn);
    }

    m_packLabel = CCLabelBMFont::create(tx("Imagenes sueltas", "Loose images"), "goldFont.fnt");
    m_packLabel->limitLabelWidth(210.f, 0.48f, 0.15f);
    m_packLabel->setPosition({cx, packY});
    m_galleryTab->addChild(m_packLabel, 3);

    if (auto* trashBtn = paimon::ui::makeFrameButton("GJ_trashBtn_001.png", 0.42f,
            [this] { onDeletePack(nullptr); })) {
        trashBtn->setPosition({446.f, packY});
        menu->addChild(trashBtn);
    }

    // Thumbnail gallery well: x=14..466, y=42..164 (h=122)
    auto* wellBg = paimon::ui::makeInset({452.f, 122.f}, 105);
    wellBg->setPosition({14.f, 42.f});
    m_galleryTab->addChild(wellBg, 0);

    auto* wellBorder = NineSlice::create("GJ_square07.png");
    wellBorder->setScaleMultiplier(0.5f);
    wellBorder->setAnchorPoint({0.f, 0.f});
    wellBorder->setContentSize({452.f, 122.f});
    wellBorder->setPosition({14.f, 42.f});
    wellBorder->setOpacity(140);
    m_galleryTab->addChild(wellBorder, 4);

    m_thumbScroll = ScrollLayer::create({432.f, 114.f});
    if (m_thumbScroll) m_thumbScroll->setAnchorPoint({0.f, 0.f});
    m_thumbScroll->setPosition({18.f, 46.f});
    m_galleryTab->addChild(m_thumbScroll, 2);

    if (auto* sb = geode::Scrollbar::create(m_thumbScroll)) {
        sb->setPosition({458.f, 103.f});
        m_galleryTab->addChild(sb, 5);
    }

    m_emptyGalleryLabel = CCLabelBMFont::create(
        tx("Aun no hay cursores aqui.\nUsa + Añadir para importar imagenes, cursores .cur/.ani o un pack .zip.",
           "No cursors here yet.\nUse + Add to import images, .cur/.ani cursors, or a .zip pack."),
        "chatFont.fnt"
    );
    if (m_emptyGalleryLabel) {
        m_emptyGalleryLabel->setScale(0.50f);
        m_emptyGalleryLabel->setColor(paimon::ui::palette::muted);
        m_emptyGalleryLabel->setAlignment(kCCTextAlignmentCenter);
        m_emptyGalleryLabel->setPosition({cx, 103.f});
        m_galleryTab->addChild(m_emptyGalleryLabel, 3);
    }

    auto* addBtn = paimon::ui::makeButton(
        tx("+ Añadir", "+ Add"), [this] { onAddImage(nullptr); },
        paimon::ui::Btn::Green, 110.f, 0.58f, "goldFont.fnt");
    auto* delAllBtn = paimon::ui::makeButton(
        tx("Borrar todo", "Delete all"), [this] { onDeleteAllImages(nullptr); },
        paimon::ui::Btn::Red, 110.f, 0.58f, "goldFont.fnt");
    paimon::ui::matchButtonLabels({addBtn, delAllBtn});
    paimon::ui::layoutButtonRow(
        {addBtn, delAllBtn}, 16.f, content.width - 16.f, 21.f, 12.f, paimon::ui::RowAlign::Center);
    menu->addChild(addBtn);
    menu->addChild(delAllBtn);

    refreshPackList();
    refreshGallery();
}

void CursorConfigPopup::queueRefreshGallery() {
    WeakRef<CursorConfigPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        auto popup = self.lock();
        if (!popup || !popup->getParent()) return;
        auto* p = static_cast<CursorConfigPopup*>(popup.data());
        p->refreshGallery();
        p->refreshTransitionPreviewSprites();
    });
}

void CursorConfigPopup::buildShopTab() {
    WeakRef<CursorConfigPopup> self = this;
    m_shopTab = CursorShopTab::create(m_mainLayer->getContentSize(), [self] {
        auto locked = self.lock();
        if (!locked) return;
        auto* popup = static_cast<CursorConfigPopup*>(locked.data());
        popup->refreshPackList();
        popup->refreshGallery();
        popup->refreshTransitionPreviewSprites();
        popup->syncEnableUI(CursorManager::get().config().enabled);
    });
    if (!m_shopTab) return;

    m_shopTab->setID("cursor-shop-tab"_spr);
    m_shopTab->setVisible(m_currentTab == 1);
    m_mainLayer->addChild(m_shopTab, 5);
}

void CursorConfigPopup::refreshPackList() {
    auto& cm = CursorManager::get();
    m_packList.clear();
    m_packList.push_back("");
    for (auto const& p : cm.getPacks()) {
        m_packList.push_back(p);
    }
    auto last = cm.lastImportedPack();
    if (!last.empty()) {
        for (int i = 0; i < (int)m_packList.size(); ++i) {
            if (m_packList[i] == last) { m_currentPackIdx = i; break; }
        }
    }
    if (m_currentPackIdx >= (int)m_packList.size()) m_currentPackIdx = 0;
}

void CursorConfigPopup::refreshGallery() {
    if (!m_thumbScroll || !m_thumbScroll->m_contentLayer) return;

    auto* content = m_thumbScroll->m_contentLayer;
    content->removeAllChildren();

    auto& cm = CursorManager::get();
    std::string pack = currentPack();
    auto images = cm.getImagesInPack(pack);

    if (m_packLabel) {
        if (pack.empty()) {
            m_packLabel->setString(fmt::format(fmt::runtime(tx("Imagenes sueltas ({})", "Loose images ({})")), images.size()).c_str());
        } else {
            m_packLabel->setString(fmt::format("{} ({})", pack, images.size()).c_str());
        }
        m_packLabel->limitLabelWidth(210.f, 0.48f, 0.15f);
    }

    if (m_emptyGalleryLabel) m_emptyGalleryLabel->setVisible(images.empty());

    float scrollW = m_thumbScroll->getContentSize().width;
    float scrollViewH = m_thumbScroll->getContentSize().height;
    constexpr float cellSize = 52.f;
    constexpr float padding = 6.f;
    int cols = std::max(1, static_cast<int>((scrollW - padding) / (cellSize + padding)));
    int rows = (static_cast<int>(images.size()) + cols - 1) / cols;

    float gridH = std::max(scrollViewH, rows * (cellSize + padding) + padding);
    content->setContentSize({scrollW, gridH});

    auto grid = CCNode::create();
    grid->setContentSize({scrollW, gridH});
    grid->setLayout(
        RowLayout::create()
            ->setGap(padding)
            ->setGrowCrossAxis(true)
            ->setCrossAxisOverflow(false)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Center)
            ->setCrossAxisAlignment(AxisAlignment::End)
    );
    content->addChild(grid);

    for (int i = 0; i < (int)images.size(); i++) {
        auto cell = CCNode::create();
        cell->setContentSize({cellSize, cellSize});
        cell->setAnchorPoint({0.5f, 0.5f});
        grid->addChild(cell);

        int assignedCount = 0;
        ccColor3B singleColor = ccc3(0, 200, 0);
        for (auto state : kSlotStates) {
            if (cm.imageForState(state) == images[i]) {
                assignedCount++;
                switch (state) {
                    case CursorState::Idle:     singleColor = ccc3(0, 200, 0);   break;
                    case CursorState::Move:     singleColor = ccc3(0, 120, 255); break;
                    case CursorState::Hover:    singleColor = ccc3(255, 140, 0); break;
                    case CursorState::Click:    singleColor = ccc3(200, 60, 255);break;
                    case CursorState::Text:     singleColor = ccc3(0, 220, 220); break;
                    case CursorState::Disabled: singleColor = ccc3(255, 70, 70); break;
                }
            }
        }
        bool const isAssigned = assignedCount > 0;
        ccColor3B borderColor = ccc3(255, 255, 255);
        GLubyte borderOpacity = 90;
        if (assignedCount > 1)      { borderColor = ccc3(255, 210, 75); borderOpacity = 235; }
        else if (assignedCount == 1){ borderColor = singleColor; borderOpacity = 235; }

        auto* bg = NineSlice::create("GJ_square05.png");
        bg->setScaleMultiplier(0.35f);
        bg->setAnchorPoint({0.f, 0.f});
        bg->setContentSize({cellSize, cellSize});
        bg->setPosition({0.f, 0.f});
        cell->addChild(bg, 0);

        auto* border = NineSlice::create("GJ_square07.png");
        border->setScaleMultiplier(0.35f);
        border->setAnchorPoint({0.f, 0.f});
        border->setContentSize({cellSize, cellSize});
        border->setPosition({0.f, 0.f});
        border->setColor(borderColor);
        border->setOpacity(borderOpacity);
        cell->addChild(border, 4);

        auto* thumbWell = paimon::ui::makeInset({cellSize - 10.f, 32.f}, 75, {180, 190, 205});
        thumbWell->setPosition({5.f, 4.f});
        cell->addChild(thumbWell, 1);

        auto tex = cm.loadGalleryThumb(images[i]);
        if (tex) {
            if (auto thumbSpr = CCSprite::createWithTexture(tex)) {
                float maxDim = std::max(thumbSpr->getContentSize().width,
                                        thumbSpr->getContentSize().height);
                if (maxDim > 0) thumbSpr->setScale(28.f / maxDim);
                thumbSpr->setPosition({cellSize / 2.f, 20.f});
                cell->addChild(thumbSpr, 2);

                auto imgPath = cm.galleryDir() / paimon::assets::pathFromUtf8(images[i]);
                if (ImageLoadHelper::isAnimatedImage(imgPath)) {
                    if (auto* gifLabel = CCLabelBMFont::create("GIF", "bigFont.fnt")) {
                        gifLabel->setScale(0.18f);
                        gifLabel->setColor({255, 190, 95});
                        gifLabel->setPosition({12.f, cellSize - 7.f});
                        cell->addChild(gifLabel, 3);
                    }
                }
            }
            tex->release();
        }
        if (isAssigned) {
            if (auto* check = paimon::SpriteHelper::safeCreateWithFrameName("GJ_checkOn_001.png")) {
                check->setScale(0.24f);
                check->setPosition({9.f, 9.f});
                cell->addChild(check, 5);
            }
        }

        auto* cellMenu = ViewportClippedMenu::create(m_thumbScroll);
        cellMenu->setPosition({0.f, 0.f});
        cellMenu->setContentSize({cellSize, cellSize});
        cell->addChild(cellMenu, 6);

        // Top 14pt strip is reserved for the X delete button; select sits strictly below.
        if (auto* xBtn = paimon::ui::makeFrameButton("GJ_deleteIcon_001.png", 0.36f,
                [this, fname = images[i]] { deleteGalleryImage(fname); })) {
            xBtn->setPosition({cellSize - 8.f, cellSize - 7.f});
            cellMenu->addChild(xBtn, 10);
        }

        constexpr float kSelectH = cellSize - 14.f;
        auto* selectArea = CCNode::create();
        selectArea->setContentSize({cellSize, kSelectH});
        auto selectBtn = CCMenuItemSpriteExtra::create(selectArea, this, menu_selector(CursorConfigPopup::onSelectImage));
        selectBtn->setContentSize({cellSize, kSelectH});
        selectBtn->setPosition({cellSize / 2.f, kSelectH / 2.f});
        selectBtn->setUserObject(CCString::create(images[i]));
        cellMenu->addChild(selectBtn, 0);
    }

    grid->updateLayout();

    // use geode's scrolltotop(); gd's movetotop() leaves the content misplaced.
    m_thumbScroll->scrollToTop();
    m_thumbScrollTargetSet = false;
    updateSlotPreviews();
}

void CursorConfigPopup::updateSlotPreviews() {
    auto& cm = CursorManager::get();
    auto content = m_mainLayer->getContentSize();
    float cx = content.width / 2.f;
    constexpr float colStep  = 68.f;
    constexpr float slotRowY = 220.f;
    constexpr float maxThumb = 20.f;

    auto stateColor = [](CursorState state) -> ccColor3B {
        switch (state) {
            case CursorState::Idle:     return ccc3(0, 200, 0);
            case CursorState::Move:     return ccc3(0, 120, 255);
            case CursorState::Hover:    return ccc3(255, 140, 0);
            case CursorState::Click:    return ccc3(200, 60, 255);
            case CursorState::Text:     return ccc3(0, 220, 220);
            case CursorState::Disabled: return ccc3(255, 70, 70);
        }
        return ccc3(0, 200, 0);
    };

    for (int i = 0; i < kSlotCount; ++i) {
        CursorState state = kSlotStates[i];
        auto& slot = m_slots[i];
        float slotX = cx + (static_cast<float>(i) - 2.5f) * colStep;
        float slotY = slotRowY;

        if (slot.preview) {
            slot.preview->removeFromParent();
            slot.preview = nullptr;
        }
        std::string filename = cm.imageForState(state);
        if (!filename.empty()) {
            auto tex = cm.loadGalleryThumb(filename);
            if (tex) {
                slot.preview = CCSprite::createWithTexture(tex);
                if (slot.preview) {
                    float maxDim = std::max(slot.preview->getContentSize().width,
                                            slot.preview->getContentSize().height);
                    if (maxDim > 0) slot.preview->setScale(maxThumb / maxDim);
                    slot.preview->setPosition({slotX, slotY});
                    m_galleryTab->addChild(slot.preview, 5);
                }
                tex->release();
            }
            if (slot.label) slot.label->setString(slotDisplayName(state));
        } else {
            if (slot.label) slot.label->setString(slotDisplayName(state));
        }

        if (slot.bg) {
            if (state == m_activeSlot) {
                slot.bg->setColor(stateColor(state));
                slot.bg->setOpacity(240);
            } else {
                slot.bg->setColor(ccc3(255, 255, 255));
                slot.bg->setOpacity(90);
            }
        }
    }
}

void CursorConfigPopup::onActivateSlot(CCObject* sender) {
    auto* btn = typeinfo_cast<CCNode*>(sender);
    if (!btn) return;
    m_activeSlot = static_cast<CursorState>(btn->getTag());
    updateSlotPreviews();
}

void CursorConfigPopup::onPackPrev(CCObject*) {
    if (m_packList.size() <= 1) return;
    m_currentPackIdx--;
    if (m_currentPackIdx < 0) m_currentPackIdx = (int)m_packList.size() - 1;
    refreshGallery();
}

void CursorConfigPopup::onPackNext(CCObject*) {
    if (m_packList.size() <= 1) return;
    m_currentPackIdx++;
    if (m_currentPackIdx >= (int)m_packList.size()) m_currentPackIdx = 0;
    refreshGallery();
}

void CursorConfigPopup::onDeletePack(CCObject*) {
    std::string pack = currentPack();
    if (pack.empty()) {
        PaimonNotify::show(tx("Elige un pack para borrar (las imagenes sueltas no se borran como pack).",
                              "Choose a pack to delete (loose images aren't deleted as a pack)."),
            NotificationIcon::Info);
        return;
    }

    WeakRef<CursorConfigPopup> self = this;
    PopupManager::get().quickPopup(
        tx("Borrar Pack", "Delete Pack"),
        fmt::format(fmt::runtime(tx("Borrar el pack <cy>{}</c> completo y todos sus cursores?",
                                    "Delete the entire <cy>{}</c> pack and all its cursors?")), pack),
        tx("Cancelar", "Cancel"), tx("Borrar", "Delete"),
        [self, pack](auto*, bool confirmed) {
            if (!confirmed) return;
            auto popup = self.lock();
            if (!popup || !popup->getParent()) return;
            CursorManager::get().removePack(pack);
            PaimonNotify::show(tx("Pack borrado", "Pack deleted"), NotificationIcon::Success);
            auto* p = static_cast<CursorConfigPopup*>(popup.data());
            p->m_currentPackIdx = 0;
            p->refreshPackList();
            p->refreshGallery();
            p->refreshTransitionPreviewSprites();
        }
    ).showInstant();
}

void CursorConfigPopup::syncEnableUI(bool enabled) {
    if (m_enableToggle) m_enableToggle->toggle(enabled);
    kit::setHeroStateLabel(m_enableStateLabel, enabled);
}

void CursorConfigPopup::onSelectImage(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto nameObj = typeinfo_cast<CCString*>(btn->getUserObject());
    if (!nameObj) return;

    std::string filename = nameObj->getCString();

    bool wasEnabled = CursorManager::get().config().enabled;
    CursorManager::get().setImageForState(m_activeSlot, filename);

    // keep the toggle in sync when the first image enables the cursor.
    bool nowEnabled = CursorManager::get().config().enabled;
    syncEnableUI(nowEnabled);

    if (!wasEnabled && nowEnabled) {
        PaimonNotify::show(
            fmt::format(fmt::runtime(tx("Cursor {} asignado y activado!", "{} cursor assigned and enabled!")), slotDisplayName(m_activeSlot)),
            NotificationIcon::Success
        );
    } else {
        PaimonNotify::show(
            fmt::format(fmt::runtime(tx("Cursor {} asignado!", "{} cursor assigned!")), slotDisplayName(m_activeSlot)),
            NotificationIcon::Success
        );
    }
    queueRefreshGallery();
}

void CursorConfigPopup::deleteGalleryImage(std::string const& filename) {
    if (filename.empty()) return;

    WeakRef<CursorConfigPopup> self = this;
    PopupManager::get().quickPopup(
        tx("Borrar Imagen", "Delete Image"),
        tx("Seguro que quieres <cr>borrar</c> esta imagen?", "Are you sure you want to <cr>delete</c> this image?"),
        tx("Cancelar", "Cancel"), tx("Borrar", "Delete"),
        [self, filename](auto*, bool confirmed) {
            if (!confirmed) return;
            auto popup = self.lock();
            if (!popup || !popup->getParent()) return;
            CursorManager::get().removeFromGallery(filename);
            PaimonNotify::show(tx("Imagen eliminada", "Image deleted"), NotificationIcon::Info);
            auto* p = static_cast<CursorConfigPopup*>(popup.data());
            p->refreshGallery();
            p->refreshTransitionPreviewSprites();
        }
    ).showInstant();
}

void CursorConfigPopup::onDeleteImage(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto nameObj = typeinfo_cast<CCString*>(btn->getUserObject());
    if (!nameObj) return;

    deleteGalleryImage(nameObj->getCString());
}

void CursorConfigPopup::onDeleteAllImages(CCObject*) {
    auto images = CursorManager::get().getGalleryImages();
    if (images.empty()) {
        PaimonNotify::show(tx("La galeria ya esta vacia", "Gallery is already empty"), NotificationIcon::Info);
        return;
    }

    std::string msg = fmt::format(
        fmt::runtime(tx("Seguro que quieres <cr>borrar TODOS</c> los {} cursores y packs?\nEsto no se puede deshacer!",
                        "Are you sure you want to <cr>delete ALL</c> {} cursors and packs?\nThis cannot be undone!")),
        images.size()
    );

    WeakRef<CursorConfigPopup> self = this;
    PopupManager::get().quickPopup(
        tx("Borrar Todos", "Delete All"),
        msg,
        tx("Cancelar", "Cancel"), tx("Borrar todo", "Delete all"),
        [self](auto*, bool confirmed) {
            if (!confirmed) return;
            auto popup = self.lock();
            if (!popup || !popup->getParent()) return;

            int cleaned = CursorManager::get().cleanupInvalidImages();
            CursorManager::get().removeAllFromGallery();

            std::string note = tx("Todos los cursores borrados!", "All cursors deleted!");
            if (cleaned > 0) {
                note += fmt::format(fmt::runtime(tx(" ({} archivos corruptos eliminados)", " ({} corrupt files removed)")), cleaned);
            }
            PaimonNotify::show(note, NotificationIcon::Success);
            auto* p = static_cast<CursorConfigPopup*>(popup.data());
            p->m_currentPackIdx = 0;
            p->refreshPackList();
            p->refreshGallery();
            p->refreshTransitionPreviewSprites();
        }
    ).showInstant();
}

void CursorConfigPopup::onAddImage(CCObject*) {
    WeakRef<CursorConfigPopup> self = this;
    pt::pickCursorAsset([self](geode::Result<std::optional<std::filesystem::path>> result) {
        auto popup = self.lock();
        if (!popup) return;
        auto pathOpt = std::move(result).unwrapOr(std::nullopt);
        if (!pathOpt || pathOpt->empty()) return;

        auto imported = CursorManager::get().importFromFile(*pathOpt);
        if (imported.empty()) {
            auto reason = CursorManager::get().lastImportError();
            if (reason.empty()) {
                reason = tx("Formatos validos: imagenes, .cur/.ani/.ico y packs .zip.",
                            "Valid formats: images, .cur/.ani/.ico, and .zip packs.");
            }
            PaimonNotify::show(reason, NotificationIcon::Error);
            return;
        }

        auto* p = static_cast<CursorConfigPopup*>(popup.data());

        if (imported.size() == 1) {
            PaimonNotify::show(tx("Cursor añadido!", "Cursor added!"), NotificationIcon::Success);
        } else {
            PaimonNotify::show(
                fmt::format(fmt::runtime(tx("Se importaron {} cursores en un pack nuevo!",
                                            "Imported {} cursors into a new pack!")), imported.size()),
                NotificationIcon::Success
            );
        }

        CursorState slot = p->m_activeSlot;
        if (CursorManager::get().imageForState(slot).empty()) {
            CursorManager::get().setImageForState(slot, imported.front());
        }
        p->syncEnableUI(CursorManager::get().config().enabled);
        p->refreshPackList();
        p->refreshGallery();
        p->refreshTransitionPreviewSprites();
    });
}


void CursorConfigPopup::buildSettingsTab() {
    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 68.f;
    float innerW = kit::cardInnerWidth(scrollW);

    auto& cfg = CursorManager::get().config();

    auto* hero = kit::makeHeroToggle(scrollW,
        tx("Cursor personalizado", "Custom cursor"),
        tx("Reemplaza el cursor del sistema con tus imagenes de la galeria.",
           "Replaces the system cursor with images from your gallery."),
        cfg.enabled,
        [this](bool v) {
            auto& c = CursorManager::get().config();
            c.enabled = v;
            applyLive();
            if (c.enabled && c.idleImage.empty() && c.moveImage.empty()) {
                PaimonNotify::show(
                    tx("Elige primero una imagen Normal o Mover en la Galeria. Hasta entonces se vera el cursor del sistema.",
                       "Pick a Normal or Move image in the Gallery first. Until then, the system cursor stays visible."),
                    NotificationIcon::Info
                );
            }
        },
        &m_enableToggle, &m_enableStateLabel);

    auto* lookCard = kit::makeCard(scrollW, tx("Apariencia", "Appearance"), {120, 210, 255}, {
        kit::makeSliderRow(innerW,
            tx("Tamaño", "Size"), tx("Que tan grande se ve el cursor.", "How large the cursor appears."),
            cfg.scale, CURSOR_SCALE_MIN, CURSOR_SCALE_MAX,
            [](double v) { return fmt::format("x{:.2f}", v); },
            [this](double v) {
                CursorManager::get().config().scale = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Opacidad", "Opacity"), tx("100% = solido, menos = transparente.", "100% = solid, lower = transparent."),
            static_cast<double>(cfg.opacity), 0.0, 255.0,
            [](double v) { return fmt::format("{}%", static_cast<int>(v / 255.0 * 100.0)); },
            [this](double v) {
                auto& c = CursorManager::get().config();
                c.opacity = std::max(0, std::min(255, static_cast<int>(v)));
                applyLive();
            }),
    });

    auto* trailCard = kit::makeCard(scrollW, tx("Estela del cursor", "Cursor trail"), {255, 200, 100}, {
        kit::makeToggleRow(innerW,
            tx("Mostrar estela", "Show trail"),
            tx("Deja un rastro al mover el cursor.", "Leaves a trail when moving the cursor."),
            cfg.trailEnabled,
            [this](bool v) {
                auto& c = CursorManager::get().config();
                c.trailEnabled = v;
                applyLive();
                if (v && !c.enabled) {
                    PaimonNotify::show(
                        tx("Activa el Cursor personalizado: la estela va con el.",
                           "Enable Custom cursor first: the trail goes with it."),
                        NotificationIcon::Info);
                }
            }),
        kit::makeButtonRow(innerW,
            tx("Efectos y colores", "Effects & colors"),
            tx("18 efectos, 6 modos de color y vista previa en vivo.",
               "18 effects, 6 color modes, and live preview."),
            tx("Abrir", "Open"),
            [this] {
                for (auto* tab : m_tabs) {
                    if (tab->getTag() == 3) { onTabSwitch(tab); break; }
                }
            }),
    });

    auto* footer = kit::makeHint(scrollW,
        tx("Consejo: en la pestaña Avanzado puedes cambiar el cursor segun lo que "
           "toques (botones, texto...) y darle movimiento con retraso.",
           "Tip: in the Advanced tab you can change the cursor based on what you "
           "hover (buttons, text...) and add smooth follow lag."));

    m_scrollLayer = kit::makeScrollStack({scrollW, scrollH},
        {hero, lookCard, trailCard, footer});
    m_scrollLayer->setPosition({12.f, 9.f});
    m_settingsTab->addChild(m_scrollLayer, 5);

    auto scrollArrow = CCSprite::createWithSpriteFrameName("GJ_arrow_03_001.png");
    if (scrollArrow) {
        scrollArrow->setRotation(-90.f);
        scrollArrow->setScale(0.3f);
        scrollArrow->setOpacity(150);
        scrollArrow->setPosition({content.width / 2.f, 16.f});
        scrollArrow->setID("cursor-scroll-arrow"_spr);
        m_settingsTab->addChild(scrollArrow, 20);

        auto bounce = CCRepeatForever::create(CCSequence::create(
            CCMoveBy::create(0.5f, {0, 3.f}),
            CCMoveBy::create(0.5f, {0, -3.f}), nullptr));
        scrollArrow->runAction(bounce);
        m_scrollArrow = scrollArrow;
        this->unschedule(schedule_selector(CursorConfigPopup::checkScrollPosition));
        this->schedule(schedule_selector(CursorConfigPopup::checkScrollPosition), 0.2f);
    }
}

void CursorConfigPopup::buildAdvancedTab() {
    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 68.f;
    float innerW = kit::cardInnerWidth(scrollW);

    auto& cfg = CursorManager::get().config();
    auto save = [] { CursorManager::get().saveConfig(); };

    auto* statesCard = kit::makeCard(scrollW, tx("Estados del cursor", "Cursor states"), {255, 140, 220}, {
        kit::makeHint(innerW,
            tx("Cada estado usa la imagen que le asignes en la pestaña Galeria. "
               "Si un estado no tiene imagen, se usa la de Normal.",
               "Each state uses the image you assign in the Gallery tab. "
               "If a state has no image, Normal is used.")),
        kit::makeToggleRow(innerW,
            tx("Cambiar sobre botones", "Change on buttons"),
            tx("Usa la imagen 'Boton' al pasar sobre algo clickeable.",
               "Uses the 'Button' image when hovering clickable items."),
            cfg.hoverEnabled,
            [save](bool v) {
                auto& c = CursorManager::get().config();
                c.hoverEnabled = v; save();
                if (v && c.hoverImage.empty()) {
                    PaimonNotify::show(tx("Asigna una imagen 'Boton' en la Galeria para ver este estado.",
                                          "Assign a 'Button' image in Gallery to see this state."),
                        NotificationIcon::Info);
                }
            }),
        kit::makeToggleRow(innerW,
            tx("Cambiar al hacer click", "Change on click"),
            tx("Usa la imagen 'Click' mientras mantienes el boton izquierdo.",
               "Uses the 'Click' image while holding left click."),
            cfg.clickEnabled,
            [save](bool v) {
                auto& c = CursorManager::get().config();
                c.clickEnabled = v; save();
                if (v && c.clickImage.empty()) {
                    PaimonNotify::show(tx("Asigna una imagen 'Click' en la Galeria para ver este estado.",
                                          "Assign a 'Click' image in Gallery to see this state."),
                        NotificationIcon::Info);
                }
            }),
        kit::makeToggleRow(innerW,
            tx("Cambiar sobre texto", "Change on text"),
            tx("Usa la imagen 'Texto' sobre campos de escritura.",
               "Uses the 'Text' image over text input fields."),
            cfg.textEnabled,
            [save](bool v) {
                auto& c = CursorManager::get().config();
                c.textEnabled = v; save();
                if (v && c.textImage.empty()) {
                    PaimonNotify::show(tx("Asigna una imagen 'Texto' en la Galeria para ver este estado.",
                                          "Assign a 'Text' image in Gallery to see this state."),
                        NotificationIcon::Info);
                }
            }),
        kit::makeToggleRow(innerW,
            tx("Cambiar sobre botones bloqueados", "Change on disabled buttons"),
            tx("Usa la imagen 'Bloqueado' sobre botones desactivados.",
               "Uses the 'Disabled' image over disabled buttons."),
            cfg.disabledEnabled,
            [save](bool v) {
                auto& c = CursorManager::get().config();
                c.disabledEnabled = v; save();
                if (v && c.disabledImage.empty()) {
                    PaimonNotify::show(tx("Asigna una imagen 'Bloqueado' en la Galeria para ver este estado.",
                                          "Assign a 'Disabled' image in Gallery to see this state."),
                        NotificationIcon::Info);
                }
            }),
        kit::makeButtonRow(innerW,
            tx("Transiciones de estado", "State transitions"),
            tx("Anima el cambio entre Normal, Boton, Click y los demas estados.",
               "Animates switching between Normal, Button, Click, and other states."),
            tx("Configurar", "Configure"),
            [this] {
                for (auto* tab : m_tabs) {
                    if (tab->getTag() == 3) { onTabSwitch(tab); break; }
                }
            }),
    });

    auto* moveCard = kit::makeCard(scrollW, tx("Movimiento", "Movement"), {130, 240, 170}, {
        kit::makeToggleRow(innerW,
            tx("Seguir con retraso", "Follow with lag"),
            tx("El cursor persigue al raton con un movimiento suave.",
               "The cursor chases the mouse with smooth motion."),
            cfg.followDelayEnabled,
            [save](bool v) {
                CursorManager::get().config().followDelayEnabled = v;
                save();
            }),
        kit::makeSliderRow(innerW,
            tx("Cantidad de retraso", "Lag amount"), tx("0 = instantaneo, 1 = muy lento.", "0 = instant, 1 = very slow."),
            cfg.followDelay, 0.0, 1.0,
            [](double v) { return fmt::format("{:.2f}", v); },
            [save](double v) {
                CursorManager::get().config().followDelay = static_cast<float>(v);
                save();
            }),
    });

    auto* footer = kit::makeHint(scrollW,
        tx("El cursor aparece en todas las pantallas y se oculta solo durante el gameplay.",
           "The cursor appears on all screens and hides automatically during gameplay."));

    m_advancedScroll = kit::makeScrollStack({scrollW, scrollH},
        {statesCard, moveCard, footer});
    m_advancedScroll->setPosition({12.f, 9.f});
    m_advancedTab->addChild(m_advancedScroll, 5);
}


void CursorConfigPopup::buildTrailTab() {
    namespace fx = paimon::cursorfx;
    auto content = m_mainLayer->getContentSize();

    constexpr float kPreviewH = 80.f;
    float areaW = content.width - 24.f;
    float top   = content.height - 58.f;

    m_previewSize = CCSizeMake(areaW, kPreviewH);
    auto* frame = CCScale9Sprite::create("square02_001.png");
    if (frame) {
        frame->setContentSize(m_previewSize);
        frame->setAnchorPoint({0.f, 0.f});
        frame->setPosition({12.f, top - kPreviewH});
        frame->setColor({8, 10, 18});
        frame->setOpacity(225);
        m_trailTab->addChild(frame, 0);
    }

    auto* stencil = PaimonDrawNode::create();
    if (stencil) {
        CCPoint quad[4] = {
            ccp(0.f, 0.f), ccp(areaW, 0.f), ccp(areaW, kPreviewH), ccp(0.f, kPreviewH)
        };
        ccColor4F white = {1.f, 1.f, 1.f, 1.f};
        stencil->drawPolygon(quad, 4, white, 0.f, white);
    }

    auto* clip = CCClippingNode::create();
    if (clip && stencil) {
        clip->setStencil(stencil);
        clip->setAlphaThreshold(0.05f);
        clip->setContentSize(m_previewSize);
        clip->setAnchorPoint({0.f, 0.f});
        clip->setPosition({12.f, top - kPreviewH});
        m_trailTab->addChild(clip, 1);
        m_previewArea = clip;

        m_previewTrail = fx::CursorTrailNode::create();
        if (m_previewTrail) {
            m_previewTrail->applySettings(CursorManager::get().config().trail);
            clip->addChild(m_previewTrail, 0);
        }

        m_previewCursor = CursorManager::get().createPreviewSprite();
        if (m_previewCursor) {
            clip->addChild(m_previewCursor, 1);
            if (m_previewTrail) m_previewTrail->setEchoSource(m_previewCursor);
        }
    }

    auto* hint = CCLabelBMFont::create(tx("Mueve el raton por aqui", "Move mouse here"), "chatFont.fnt");
    if (hint) {
        hint->setScale(0.38f);
        hint->setOpacity(110);
        hint->setAnchorPoint({1.f, 0.f});
        hint->setPosition({content.width - 18.f, top - kPreviewH + 5.f});
        m_trailTab->addChild(hint, 2);
    }

    m_trailControls = CCNode::create();
    m_trailControls->setContentSize(content);
    m_trailTab->addChild(m_trailControls, 3);
    rebuildTrailControls();
}

void CursorConfigPopup::rebuildTrailControls() {
    namespace fx = paimon::cursorfx;
    if (!m_trailControls) return;

    float keepY = m_trailScroll ? m_trailScroll->m_contentLayer->getPositionY() : 0.f;
    bool hadScroll = m_trailScroll != nullptr;

    m_trailControls->removeAllChildren();
    m_trailScroll = nullptr;
    m_trailScrollTargetSet = false;

    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 150.f;
    float innerW = kit::cardInnerWidth(scrollW);

    auto& cfg = CursorManager::get().config();
    auto& t = cfg.trail;

    auto touch = [this] {
        auto& c = CursorManager::get().config();
        c.trailPreset = fx::findPresetIndex(c.trail);
        updatePresetLabel();
        applyTrailLive();
    };

    std::vector<std::string> presetNames;
    presetNames.reserve(static_cast<size_t>(fx::presetCount()) + 1);
    presetNames.push_back(tx("Personalizado", "Custom"));
    for (int i = 0; i < fx::presetCount(); ++i) {
        presetNames.push_back(fx::presetAt(i).displayName());
    }
    int presetIdx = (cfg.trailPreset >= 0 && cfg.trailPreset < fx::presetCount())
        ? cfg.trailPreset + 1 : 0;

    CCLabelBMFont* presetLabel = nullptr;
    auto* presetCard = kit::makeCard(scrollW, tx("Estilos listos", "Ready presets"), {255, 200, 100}, {
        kit::makeSelectRow(innerW,
            "Preset",
            fmt::format(fmt::runtime(tx("{} combinaciones ya armadas.", "{} ready-made combinations.")), fx::presetCount()).c_str(),
            presetNames, presetIdx,
            [this](int idx) {
                auto& c = CursorManager::get().config();
                if (idx <= 0) {
                    c.trailPreset = -1;
                } else {
                    CursorManager::get().applyTrailPreset(idx - 1);
                }
                applyTrailLive();
                queueRebuildTrailControls();
            },
            &presetLabel),
    });
    m_presetLabel = presetLabel;

    std::vector<std::string> effectNames;
    effectNames.reserve(fx::kEffectCount);
    for (int i = 0; i < fx::kEffectCount; ++i) {
        effectNames.push_back(fx::effectName(static_cast<fx::TrailEffect>(i)));
    }
    std::vector<std::string> modeNames;
    modeNames.reserve(fx::kColorModeCount);
    for (int i = 0; i < fx::kColorModeCount; ++i) {
        modeNames.push_back(fx::colorModeName(static_cast<fx::TrailColorMode>(i)));
    }

    auto* effectCard = kit::makeCard(scrollW, tx("Efecto", "Effect"), {150, 200, 255}, {
        kit::makeSelectRow(innerW,
            tx("Tipo de estela", "Trail type"), fx::effectDesc(t.effect),
            effectNames, static_cast<int>(t.effect),
            [this, touch](int idx) {
                CursorManager::get().config().trail.effect =
                    static_cast<fx::TrailEffect>(idx);
                touch();
                queueRebuildTrailControls();
            }),
        kit::makeSelectRow(innerW,
            tx("Colores", "Colors"), fx::colorModeDesc(t.colorMode),
            modeNames, static_cast<int>(t.colorMode),
            [this, touch](int idx) {
                CursorManager::get().config().trail.colorMode =
                    static_cast<fx::TrailColorMode>(idx);
                touch();
                queueRebuildTrailControls();
            }),
    });

    std::vector<CCNode*> colorRows;
    if (fx::colorModeUsesColor1(t.colorMode)) {
        colorRows.push_back(kit::makeColorRow(innerW,
            t.colorMode == fx::TrailColorMode::Solid ? tx("Color", "Color") : tx("Color 1", "Color 1"),
            t.colorMode == fx::TrailColorMode::Speed ? tx("Con el cursor quieto.", "When cursor is still.") : nullptr,
            t.color1,
            [touch](ccColor3B c) {
                CursorManager::get().config().trail.color1 = c;
                touch();
            }));
    }
    if (fx::colorModeUsesColor2(t.colorMode)) {
        colorRows.push_back(kit::makeColorRow(innerW,
            tx("Color 2", "Color 2"),
            t.colorMode == fx::TrailColorMode::Speed ? tx("A toda velocidad.", "At full speed.") : tx("Final del degradado.", "End of gradient."),
            t.color2,
            [touch](ccColor3B c) {
                CursorManager::get().config().trail.color2 = c;
                touch();
            }));
    }
    if (colorRows.empty()) {
        colorRows.push_back(kit::makeHint(innerW,
            tx("Este modo genera los colores solo, no hace falta elegirlos.",
               "This mode generates colors automatically, no need to pick them.")));
        colorRows.push_back(kit::makeSliderRow(innerW,
            tx("Velocidad del arcoiris", "Rainbow speed"), tx("Que tan rapido cambia el tono.", "How fast the hue shifts."),
            t.hueSpeed, fx::kHueSpeedMin, fx::kHueSpeedMax,
            [](double v) { return fmt::format("x{:.1f}", v); },
            [touch](double v) {
                CursorManager::get().config().trail.hueSpeed = static_cast<float>(v);
                touch();
            }));
    }
    auto* colorCard = kit::makeCard(scrollW, tx("Color", "Color"), {255, 150, 200}, colorRows);

    auto* tuneCard = kit::makeCard(scrollW, tx("Ajuste fino", "Fine tuning"), {130, 240, 170}, {
        kit::makeSliderRow(innerW,
            tx("Duracion", "Duration"), tx("Cuanto tarda en desaparecer.", "How long it takes to fade."),
            t.life, fx::kLifeMin, fx::kLifeMax,
            [](double v) { return fmt::format("{:.2f}s", v); },
            [touch](double v) {
                CursorManager::get().config().trail.life = static_cast<float>(v);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Tamaño", "Size"), tx("Grosor de la cinta o de las particulas.", "Thickness of the ribbon or particles."),
            t.size, fx::kSizeMin, fx::kSizeMax,
            [](double v) { return fmt::format("{:.1f}", v); },
            [touch](double v) {
                CursorManager::get().config().trail.size = static_cast<float>(v);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Cantidad", "Amount"), tx("Mas particulas (o mas puntos y satelites).", "More particles (or more dots and satellites)."),
            t.density, fx::kDensityMin, fx::kDensityMax,
            [](double v) { return fmt::format("x{:.1f}", v); },
            [touch](double v) {
                CursorManager::get().config().trail.density = static_cast<float>(v);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Opacidad", "Opacity"), tx("100% = solido, menos = transparente.", "100% = solid, lower = transparent."),
            static_cast<double>(t.opacity), 0.0, 255.0,
            [](double v) { return fmt::format("{}%", static_cast<int>(v / 255.0 * 100.0)); },
            [touch](double v) {
                CursorManager::get().config().trail.opacity =
                    std::clamp(static_cast<int>(v), 0, 255);
                touch();
            }),
        kit::makeToggleRow(innerW,
            tx("Brillo", "Glow"), tx("Mezcla aditiva: los cruces brillan mas.", "Additive blending: overlaps glow brighter."),
            t.glow,
            [touch](bool v) {
                CursorManager::get().config().trail.glow = v;
                touch();
            }),
    });

    auto* footer = kit::makeHint(scrollW,
        tx("La estela se dibuja encima de todo y se apaga sola durante el gameplay.",
           "The trail draws above everything and turns off during gameplay."));

    m_trailScroll = kit::makeScrollStack({scrollW, scrollH},
        {presetCard, effectCard, colorCard, tuneCard, footer});
    m_trailScroll->setPosition({12.f, 8.f});
    m_trailControls->addChild(m_trailScroll, 5);

    if (hadScroll) {
        float totalH = m_trailScroll->m_contentLayer->getContentSize().height;
        float minY = std::min(0.f, -(totalH - scrollH));
        m_trailScroll->m_contentLayer->setPositionY(std::clamp(keepY, minY, 0.f));
    }
}

void CursorConfigPopup::queueRebuildTrailControls() {
    WeakRef<CursorConfigPopup> self = this;
    Loader::get()->queueInMainThread([self]() {
        auto popup = self.lock();
        if (!popup) return;
        static_cast<CursorConfigPopup*>(popup.data())->rebuildTrailControls();
    });
}

void CursorConfigPopup::applyTrailLive() {
    auto& cm = CursorManager::get();
    cm.applyTrailLive();
    m_trailDirty = true;
    m_trailSaveTimer = 0.35f;
}

void CursorConfigPopup::flushTrailSave() {
    if (!m_trailDirty) return;
    m_trailDirty = false;
    m_trailSaveTimer = 0.f;
    CursorManager::get().saveConfig();
}

void CursorConfigPopup::updateTrailPreview(float dt) {
    if (m_trailDirty) {
        m_trailSaveTimer -= dt;
        if (m_trailSaveTimer <= 0.f) flushTrailSave();
    }

    if (m_currentTab != 3 || !m_previewTrail || !m_previewArea) return;

    m_previewTrail->applySettings(CursorManager::get().config().trail);

    CCPoint local = m_previewArea->convertToNodeSpace(geode::cocos::getMousePos());
    CCRect box{0.f, 0.f, m_previewSize.width, m_previewSize.height};

    CCPoint target;
    if (box.containsPoint(local)) {
        target = local;
        m_previewDemoTime = 0.f;
    } else {
        m_previewDemoTime += dt;
        float u = m_previewDemoTime * 0.9f;
        target = ccp(
            m_previewSize.width * (0.5f + 0.36f * std::sin(u)),
            m_previewSize.height * (0.5f + 0.30f * std::sin(u * 2.f)));
    }

    if (m_previewCursor) m_previewCursor->setPosition(target);
    m_previewTrail->step(dt, target);
}

void CursorConfigPopup::buildTransitionTab() {
    auto content = m_mainLayer->getContentSize();
    constexpr float kPreviewH = 80.f;
    float areaW = content.width - 24.f;
    float top = content.height - 58.f;

    m_transitionPreviewSize = CCSizeMake(areaW, kPreviewH);
    auto* frame = CCScale9Sprite::create("square02_001.png");
    if (frame) {
        frame->setContentSize(m_transitionPreviewSize);
        frame->setAnchorPoint({0.f, 0.f});
        frame->setPosition({12.f, top - kPreviewH});
        frame->setColor({8, 10, 18});
        frame->setOpacity(225);
        m_transitionTab->addChild(frame, 0);
    }

    auto* stencil = PaimonDrawNode::create();
    if (stencil) {
        CCPoint quad[4] = {
            ccp(0.f, 0.f), ccp(areaW, 0.f), ccp(areaW, kPreviewH), ccp(0.f, kPreviewH)
        };
        ccColor4F white = {1.f, 1.f, 1.f, 1.f};
        stencil->drawPolygon(quad, 4, white, 0.f, white);
    }

    auto* clip = CCClippingNode::create();
    if (clip && stencil) {
        clip->setStencil(stencil);
        clip->setAlphaThreshold(0.05f);
        clip->setContentSize(m_transitionPreviewSize);
        clip->setAnchorPoint({0.f, 0.f});
        clip->setPosition({12.f, top - kPreviewH});
        m_transitionTab->addChild(clip, 1);
        m_transitionPreviewArea = clip;

        refreshTransitionPreviewSprites();
    }

    m_transitionStateLabel = CCLabelBMFont::create(
        fmt::format("{}  >  {}", slotDisplayName(kSlotStates[0]), slotDisplayName(kSlotStates[1])).c_str(),
        "chatFont.fnt");
    if (m_transitionStateLabel) {
        m_transitionStateLabel->setScale(0.48f);
        m_transitionStateLabel->setOpacity(190);
        m_transitionStateLabel->setAnchorPoint({0.f, 1.f});
        m_transitionStateLabel->setPosition({18.f, top - 6.f});
        m_transitionTab->addChild(m_transitionStateLabel, 2);
    }

    auto* hint = CCLabelBMFont::create(tx("Vista previa automatica", "Auto preview"), "chatFont.fnt");
    if (hint) {
        hint->setScale(0.38f);
        hint->setOpacity(110);
        hint->setAnchorPoint({1.f, 0.f});
        hint->setPosition({content.width - 18.f, top - kPreviewH + 5.f});
        m_transitionTab->addChild(hint, 2);
    }

    m_transitionControls = CCNode::create();
    m_transitionControls->setContentSize(content);
    m_transitionTab->addChild(m_transitionControls, 3);
    rebuildTransitionControls();
    replayTransitionPreview();
}

void CursorConfigPopup::rebuildTransitionControls() {
    namespace fx = paimon::cursorfx;
    if (!m_transitionControls) return;

    float keepY = m_transitionScroll ? m_transitionScroll->m_contentLayer->getPositionY() : 0.f;
    bool hadScroll = m_transitionScroll != nullptr;

    m_transitionControls->removeAllChildren();
    m_transitionScroll = nullptr;
    m_transitionScrollTargetSet = false;

    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 150.f;
    float innerW = kit::cardInnerWidth(scrollW);
    auto& cfg = CursorManager::get().config();
    auto& transition = cfg.transition;

    auto touch = [this] {
        auto& c = CursorManager::get().config();
        c.transitionPreset = paimon::cursorfx::findTransitionPreset(c.transition);
        updateTransitionPresetLabel();
        applyTransitionLive();
        replayTransitionPreview();
    };

    auto* enabled = kit::makeHeroToggle(scrollW,
        tx("Transiciones de estado", "State transitions"),
        tx("Anima el cambio entre las imagenes Normal, Boton, Click, Texto y las demas.",
           "Animates switching between Normal, Button, Click, Text, and other images."),
        cfg.transitionEnabled,
        [this](bool value) {
            paimon::modules::setEnabled("paimbnails.cursortransition.global", value);
            replayTransitionPreview();
        });

    std::vector<std::string> presetNames;
    presetNames.reserve(static_cast<size_t>(fx::transitionPresetCount()) + 1);
    presetNames.push_back(tx("Personalizado", "Custom"));
    for (int i = 0; i < fx::transitionPresetCount(); ++i) {
        presetNames.push_back(fx::transitionPresetAt(i).displayName());
    }
    int presetIndex = cfg.transitionPreset >= 0 &&
        cfg.transitionPreset < fx::transitionPresetCount()
        ? cfg.transitionPreset + 1 : 0;

    CCLabelBMFont* presetLabel = nullptr;
    auto* presetCard = kit::makeCard(scrollW, tx("Estilos listos", "Ready presets"), {255, 200, 100}, {
        kit::makeSelectRow(innerW,
            "Preset",
            fmt::format(fmt::runtime(tx("{} estilos preparados.", "{} ready-made styles.")), fx::transitionPresetCount()).c_str(),
            presetNames, presetIndex,
            [this](int index) {
                auto& c = CursorManager::get().config();
                if (index <= 0) c.transitionPreset = -1;
                else CursorManager::get().applyTransitionPreset(index - 1);
                applyTransitionLive();
                replayTransitionPreview();
                queueRebuildTransitionControls();
            },
            &presetLabel),
    });
    m_transitionPresetLabel = presetLabel;

    std::vector<std::string> effectNames;
    effectNames.reserve(fx::kTransitionEffectCount);
    for (int i = 0; i < fx::kTransitionEffectCount; ++i) {
        effectNames.push_back(fx::transitionEffectName(static_cast<fx::TransitionEffect>(i)));
    }

    std::vector<std::string> easingNames;
    easingNames.reserve(fx::kTransitionEasingCount);
    for (int i = 0; i < fx::kTransitionEasingCount; ++i) {
        easingNames.push_back(fx::transitionEasingName(static_cast<fx::TransitionEasing>(i)));
    }

    auto* effectCard = kit::makeCard(scrollW, tx("Movimiento", "Motion"), {150, 200, 255}, {
        kit::makeSelectRow(innerW,
            tx("Tipo de transicion", "Transition type"), fx::transitionEffectDesc(transition.effect),
            effectNames, static_cast<int>(transition.effect),
            [this, touch](int index) {
                CursorManager::get().config().transition.effect =
                    static_cast<paimon::cursorfx::TransitionEffect>(index);
                touch();
                queueRebuildTransitionControls();
            }),
        kit::makeSelectRow(innerW,
            tx("Curva", "Easing"), fx::transitionEasingDesc(transition.easing),
            easingNames, static_cast<int>(transition.easing),
            [this, touch](int index) {
                CursorManager::get().config().transition.easing =
                    static_cast<paimon::cursorfx::TransitionEasing>(index);
                touch();
                queueRebuildTransitionControls();
            }),
    });

    auto* tuneCard = kit::makeCard(scrollW, tx("Ajuste fino", "Fine tuning"), {130, 240, 170}, {
        kit::makeSliderRow(innerW,
            tx("Duracion", "Duration"), tx("Cuanto tarda en completarse cada cambio.", "How long each switch takes to complete."),
            transition.duration, fx::kTransitionDurationMin, fx::kTransitionDurationMax,
            [](double value) { return fmt::format("{:.2f}s", value); },
            [touch](double value) {
                CursorManager::get().config().transition.duration = static_cast<float>(value);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Intensidad", "Intensity"), tx("Distancia, giro y deformacion del efecto.", "Distance, spin, and stretch of the effect."),
            transition.intensity, fx::kTransitionIntensityMin, fx::kTransitionIntensityMax,
            [](double value) { return fmt::format("x{:.2f}", value); },
            [touch](double value) {
                CursorManager::get().config().transition.intensity = static_cast<float>(value);
                touch();
            }),
        kit::makeButtonRow(innerW,
            tx("Repetir vista previa", "Replay preview"), tx("Vuelve a reproducir el cambio actual.", "Replays the current transition."), tx("Probar", "Test"),
            [this] { replayTransitionPreview(); }),
    });

    auto* footer = kit::makeHint(scrollW,
        tx("La vista previa recorre todos los estados. Si alguno no tiene imagen, usa Normal igual que el cursor real.",
           "Preview cycles through all states. Any state without an image uses Normal, just like the real cursor."));

    m_transitionScroll = kit::makeScrollStack(
        {scrollW, scrollH}, {enabled, presetCard, effectCard, tuneCard, footer});
    m_transitionScroll->setPosition({12.f, 8.f});
    m_transitionControls->addChild(m_transitionScroll, 5);

    if (hadScroll) {
        float totalH = m_transitionScroll->m_contentLayer->getContentSize().height;
        float minY = std::min(0.f, -(totalH - scrollH));
        m_transitionScroll->m_contentLayer->setPositionY(std::clamp(keepY, minY, 0.f));
    }
}

void CursorConfigPopup::queueRebuildTransitionControls() {
    WeakRef<CursorConfigPopup> self = this;
    Loader::get()->queueInMainThread([self]() {
        auto popup = self.lock();
        if (!popup) return;
        static_cast<CursorConfigPopup*>(popup.data())->rebuildTransitionControls();
    });
}

void CursorConfigPopup::applyTransitionLive() {
    CursorManager::get().applyTransitionLive();
    m_transitionDirty = true;
    m_transitionSaveTimer = 0.35f;
}

void CursorConfigPopup::flushTransitionSave() {
    if (!m_transitionDirty) return;
    m_transitionDirty = false;
    m_transitionSaveTimer = 0.f;
    CursorManager::get().saveConfig();
}

void CursorConfigPopup::refreshTransitionPreviewSprites() {
    if (!m_transitionPreviewArea) return;

    for (int i = 0; i < kSlotCount; ++i) {
        if (m_transitionSprites[i]) {
            m_transitionSprites[i]->removeFromParent();
            m_transitionSprites[i] = nullptr;
        }

        auto* sprite = CursorManager::get().createPreviewSprite(kSlotStates[i]);
        if (!sprite) continue;
        sprite->setVisible(false);
        m_transitionPreviewArea->addChild(sprite, 1);
        m_transitionSprites[i] = sprite;
        m_transitionBaseScales[i] = ccp(sprite->getScaleX(), sprite->getScaleY());
    }
    replayTransitionPreview();
}

void CursorConfigPopup::replayTransitionPreview() {
    m_transitionPreviewTime = 0.f;
    if (m_transitionStateLabel) {
        m_transitionStateLabel->setString(fmt::format("{}  >  {}",
            slotDisplayName(kSlotStates[m_transitionFrom]),
            slotDisplayName(kSlotStates[m_transitionTo])).c_str());
    }
}

void CursorConfigPopup::updateTransitionPreview(float dt) {
    namespace fx = paimon::cursorfx;

    if (m_transitionDirty) {
        m_transitionSaveTimer -= dt;
        if (m_transitionSaveTimer <= 0.f) flushTransitionSave();
    }

    if (m_currentTab != 4 || !m_transitionPreviewArea) return;

    auto const& settings = CursorManager::get().config().transition;
    float duration = std::clamp(
        settings.duration, fx::kTransitionDurationMin, fx::kTransitionDurationMax);
    constexpr float kPause = 0.65f;

    m_transitionPreviewTime += std::max(dt, 0.f);
    if (m_transitionPreviewTime >= duration + kPause) {
        m_transitionFrom = m_transitionTo;
        m_transitionTo = (m_transitionTo + 1) % kSlotCount;
        replayTransitionPreview();
    }

    float progress = std::min(m_transitionPreviewTime / duration, 1.f);
    for (auto* sprite : m_transitionSprites) {
        if (sprite) sprite->setVisible(false);
    }

    CCPoint center = ccp(
        m_transitionPreviewSize.width * 0.47f,
        m_transitionPreviewSize.height * 0.66f);
    auto apply = [&](int index, bool incoming) {
        auto* sprite = m_transitionSprites[index];
        if (!sprite) return;
        sprite->setVisible(true);
        fx::applyTransitionFrame(
            sprite, center, m_transitionBaseScales[index], 255,
            fx::sampleTransition(settings, progress, incoming));
    };

    apply(m_transitionFrom, false);
    apply(m_transitionTo, true);
}

void CursorConfigPopup::updateTransitionPresetLabel() {
    if (!m_transitionPresetLabel) return;
    auto const& cfg = CursorManager::get().config();
    if (cfg.transitionPreset < 0 ||
        cfg.transitionPreset >= paimon::cursorfx::transitionPresetCount()) {
        m_transitionPresetLabel->setString(tx("Personalizado", "Custom"));
    } else {
        m_transitionPresetLabel->setString(
            paimon::cursorfx::transitionPresetAt(cfg.transitionPreset).displayName());
    }
}


void CursorConfigPopup::buildClickTab() {
    namespace fx = paimon::cursorfx;
    auto content = m_mainLayer->getContentSize();
    constexpr float kPreviewH = 80.f;
    float areaW = content.width - 24.f;
    float top = content.height - 58.f;

    m_clickPreviewSize = CCSizeMake(areaW, kPreviewH);
    auto* frame = CCScale9Sprite::create("square02_001.png");
    if (frame) {
        frame->setContentSize(m_clickPreviewSize);
        frame->setAnchorPoint({0.f, 0.f});
        frame->setPosition({12.f, top - kPreviewH});
        frame->setColor({8, 10, 18});
        frame->setOpacity(225);
        m_clickTab->addChild(frame, 0);
    }

    auto* stencil = PaimonDrawNode::create();
    if (stencil) {
        CCPoint quad[4] = {
            ccp(0.f, 0.f), ccp(areaW, 0.f), ccp(areaW, kPreviewH), ccp(0.f, kPreviewH)
        };
        ccColor4F white = {1.f, 1.f, 1.f, 1.f};
        stencil->drawPolygon(quad, 4, white, 0.f, white);
    }

    auto* clip = CCClippingNode::create();
    if (clip && stencil) {
        clip->setStencil(stencil);
        clip->setAlphaThreshold(0.05f);
        clip->setContentSize(m_clickPreviewSize);
        clip->setAnchorPoint({0.f, 0.f});
        clip->setPosition({12.f, top - kPreviewH});
        m_clickTab->addChild(clip, 1);
        m_clickPreviewArea = clip;

        m_clickPreview = fx::CursorClickNode::create();
        if (m_clickPreview) {
            m_clickPreview->applySettings(CursorManager::get().config().click);
            clip->addChild(m_clickPreview, 0);
        }

        m_clickPreviewCursor = CursorManager::get().createPreviewSprite();
        if (m_clickPreviewCursor) {
            clip->addChild(m_clickPreviewCursor, 1);
            m_clickCursorBaseScale = ccp(m_clickPreviewCursor->getScaleX(),
                                         m_clickPreviewCursor->getScaleY());
        }
    }

    m_clickHintLabel = CCLabelBMFont::create(tx("Haz click aqui dentro para probar", "Click inside here to test"), "chatFont.fnt");
    if (m_clickHintLabel) {
        m_clickHintLabel->setScale(0.38f);
        m_clickHintLabel->setOpacity(110);
        m_clickHintLabel->setAnchorPoint({1.f, 0.f});
        m_clickHintLabel->setPosition({content.width - 18.f, top - kPreviewH + 5.f});
        m_clickTab->addChild(m_clickHintLabel, 2);
    }

    m_clickControls = CCNode::create();
    m_clickControls->setContentSize(content);
    m_clickTab->addChild(m_clickControls, 3);
    rebuildClickControls();
}

void CursorConfigPopup::rebuildClickControls() {
    namespace fx = paimon::cursorfx;
    if (!m_clickControls) return;

    float keepY = m_clickScroll ? m_clickScroll->m_contentLayer->getPositionY() : 0.f;
    bool hadScroll = m_clickScroll != nullptr;

    m_clickControls->removeAllChildren();
    m_clickScroll = nullptr;
    m_clickScrollTargetSet = false;

    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 150.f;
    float innerW = kit::cardInnerWidth(scrollW);

    auto& cfg = CursorManager::get().config();
    auto& c = cfg.click;

    auto touch = [this] {
        auto& conf = CursorManager::get().config();
        conf.clickPreset = fx::findClickPreset(conf.click);
        updateClickPresetLabel();
        applyClickLive();
    };

    std::vector<std::string> burstNames;
    burstNames.reserve(fx::kClickBurstCount);
    for (int i = 0; i < fx::kClickBurstCount; ++i) {
        burstNames.push_back(fx::clickBurstName(static_cast<fx::ClickBurst>(i)));
    }
    std::vector<std::string> holdNames;
    holdNames.reserve(fx::kClickHoldCount);
    for (int i = 0; i < fx::kClickHoldCount; ++i) {
        holdNames.push_back(fx::clickHoldName(static_cast<fx::ClickHold>(i)));
    }
    std::vector<std::string> animNames;
    animNames.reserve(fx::kClickAnimCount);
    for (int i = 0; i < fx::kClickAnimCount; ++i) {
        animNames.push_back(fx::clickAnimName(static_cast<fx::ClickAnim>(i)));
    }
    std::vector<std::string> soundNames;
    soundNames.reserve(fx::kClickSoundCount);
    for (int i = 0; i < fx::kClickSoundCount; ++i) {
        soundNames.push_back(fx::clickSoundName(static_cast<fx::ClickSound>(i)));
    }
    std::vector<std::string> modeNames;
    modeNames.reserve(fx::kColorModeCount);
    for (int i = 0; i < fx::kColorModeCount; ++i) {
        modeNames.push_back(fx::colorModeName(static_cast<fx::TrailColorMode>(i)));
    }

    auto* enabled = kit::makeHeroToggle(scrollW,
        tx("Efectos de click", "Click effects"),
        tx("Estallidos, efectos al mantener apretado, reaccion del cursor y sonido.",
           "Bursts, hold effects, cursor reaction, and sound."),
        cfg.clickFxEnabled,
        [this](bool value) {
            paimon::modules::setEnabled("paimbnails.cursorclick.global", value);
            applyClickLive();
        });

    std::vector<std::string> presetNames;
    presetNames.reserve(static_cast<size_t>(fx::clickPresetCount()) + 1);
    presetNames.push_back(tx("Personalizado", "Custom"));
    for (int i = 0; i < fx::clickPresetCount(); ++i) {
        presetNames.push_back(fx::clickPresetAt(i).displayName());
    }
    int presetIndex = cfg.clickPreset >= 0 && cfg.clickPreset < fx::clickPresetCount()
        ? cfg.clickPreset + 1 : 0;

    CCLabelBMFont* presetLabel = nullptr;
    auto* presetCard = kit::makeCard(scrollW, tx("Estilos listos", "Ready presets"), {255, 200, 100}, {
        kit::makeSelectRow(innerW,
            "Preset",
            fmt::format(fmt::runtime(tx("{} combinaciones ya armadas.", "{} ready-made combinations.")), fx::clickPresetCount()).c_str(),
            presetNames, presetIndex,
            [this](int index) {
                auto& conf = CursorManager::get().config();
                if (index <= 0) conf.clickPreset = -1;
                else CursorManager::get().applyClickPreset(index - 1);
                applyClickLive();
                triggerPreviewClick();
                queueRebuildClickControls();
            },
            &presetLabel),
        kit::makeButtonRow(innerW,
            tx("Probar", "Test"), tx("Lanza el efecto en la vista previa de arriba.", "Triggers the effect in the preview above."), tx("Probar", "Test"),
            [this] { triggerPreviewClick(); }),
    });
    m_clickPresetLabel = presetLabel;

    auto* burstCard = kit::makeCard(scrollW, tx("Al hacer click", "On click"), {150, 200, 255}, {
        kit::makeSelectRow(innerW,
            tx("Estallido", "Burst"), fx::clickBurstDesc(c.press),
            burstNames, static_cast<int>(c.press),
            [this, touch](int index) {
                CursorManager::get().config().click.press =
                    static_cast<fx::ClickBurst>(index);
                touch();
                triggerPreviewClick();
                queueRebuildClickControls();
            },
            nullptr,
            [this] { openBurstTuning(false); }),
        kit::makeSelectRow(innerW,
            tx("Al soltar", "On release"), fx::clickBurstDesc(c.release),
            burstNames, static_cast<int>(c.release),
            [this, touch](int index) {
                CursorManager::get().config().click.release =
                    static_cast<fx::ClickBurst>(index);
                touch();
                triggerPreviewClick();
                queueRebuildClickControls();
            },
            nullptr,
            [this] { openBurstTuning(true); }),
    });

    auto* holdCard = kit::makeCard(scrollW, tx("Mientras mantienes", "While holding"), {180, 150, 255}, {
        kit::makeSelectRow(innerW,
            tx("Efecto", "Effect"), fx::clickHoldDesc(c.hold),
            holdNames, static_cast<int>(c.hold),
            [this, touch](int index) {
                CursorManager::get().config().click.hold =
                    static_cast<fx::ClickHold>(index);
                touch();
                triggerPreviewClick();
                queueRebuildClickControls();
            },
            nullptr,
            [this] { openHoldTuning(); }),
    });

    auto* animCard = kit::makeCard(scrollW, tx("Reaccion del cursor", "Cursor reaction"), {255, 170, 120}, {
        kit::makeSelectRow(innerW,
            tx("Movimiento", "Animation"), fx::clickAnimDesc(c.anim),
            animNames, static_cast<int>(c.anim),
            [this, touch](int index) {
                CursorManager::get().config().click.anim =
                    static_cast<fx::ClickAnim>(index);
                touch();
                triggerPreviewClick();
                queueRebuildClickControls();
            }),
        kit::makeSliderRow(innerW,
            tx("Intensidad", "Strength"), tx("Cuanto se deforma el cursor.", "How much the cursor deforms."),
            c.animStrength, fx::kClickAnimMin, fx::kClickAnimMax,
            [](double value) { return fmt::format("x{:.2f}", value); },
            [touch](double value) {
                CursorManager::get().config().click.animStrength = static_cast<float>(value);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Duracion", "Duration"), tx("Cuanto tarda en llegar a la pose y en volver.", "How long it takes to reach the pose and return."),
            c.animDuration, fx::kClickAnimDurMin, fx::kClickAnimDurMax,
            [](double value) { return fmt::format("{:.2f}s", value); },
            [touch](double value) {
                CursorManager::get().config().click.animDuration = static_cast<float>(value);
                touch();
            }),
    });

    auto* soundCard = kit::makeCard(scrollW, tx("Sonido", "Sound"), {130, 240, 200}, {
        kit::makeSelectRow(innerW,
            tx("Al apretar", "On press"), tx("Se reproduce en el momento del click.", "Plays when you press."),
            soundNames, static_cast<int>(c.pressSound),
            [touch](int index) {
                auto& conf = CursorManager::get().config();
                conf.click.pressSound = static_cast<fx::ClickSound>(index);
                touch();
                fx::playClickSound(conf.click.pressSound, conf.click.volume,
                                   conf.click.pitch, conf.click.randomPitch);
            }),
        kit::makeSelectRow(innerW,
            tx("Al soltar", "On release"), tx("Se reproduce al levantar el boton.", "Plays when you release."),
            soundNames, static_cast<int>(c.releaseSound),
            [touch](int index) {
                auto& conf = CursorManager::get().config();
                conf.click.releaseSound = static_cast<fx::ClickSound>(index);
                touch();
                fx::playClickSound(conf.click.releaseSound, conf.click.volume,
                                   conf.click.pitch, conf.click.randomPitch);
            }),
        kit::makeSliderRow(innerW,
            tx("Volumen", "Volume"), tx("0% deja el sonido en silencio.", "0% mutes the sound."),
            static_cast<double>(c.volume), 0.0, 1.0,
            [](double value) { return fmt::format("{}%", static_cast<int>(value * 100.0)); },
            [touch](double value) {
                CursorManager::get().config().click.volume = static_cast<float>(value);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Tono", "Pitch"), tx("Mas alto suena agudo, mas bajo suena grave.", "Higher sounds sharper, lower sounds deeper."),
            c.pitch, fx::kClickPitchMin, fx::kClickPitchMax,
            [](double value) { return fmt::format("x{:.2f}", value); },
            [touch](double value) {
                CursorManager::get().config().click.pitch = static_cast<float>(value);
                touch();
            }),
        kit::makeToggleRow(innerW,
            tx("Tono al azar", "Random pitch"), tx("Varia un poco en cada click para que no canse.", "Varies slightly per click so it stays fresh."),
            c.randomPitch,
            [touch](bool value) {
                CursorManager::get().config().click.randomPitch = value;
                touch();
            }),
    });

    std::vector<CCNode*> colorRows;
    colorRows.push_back(kit::makeSelectRow(innerW,
        tx("Modo", "Mode"), fx::colorModeDesc(c.colorMode),
        modeNames, static_cast<int>(c.colorMode),
        [this, touch](int index) {
            CursorManager::get().config().click.colorMode =
                static_cast<fx::TrailColorMode>(index);
            touch();
            queueRebuildClickControls();
        }));
    if (fx::colorModeUsesColor1(c.colorMode)) {
        colorRows.push_back(kit::makeColorRow(innerW,
            c.colorMode == fx::TrailColorMode::Solid ? tx("Color", "Color") : tx("Color 1", "Color 1"),
            c.colorMode == fx::TrailColorMode::Speed ? tx("Apenas apretas.", "Right as you press.") : nullptr,
            c.color1,
            [touch](ccColor3B value) {
                CursorManager::get().config().click.color1 = value;
                touch();
            }));
    }
    if (fx::colorModeUsesColor2(c.colorMode)) {
        colorRows.push_back(kit::makeColorRow(innerW,
            tx("Color 2", "Color 2"),
            c.colorMode == fx::TrailColorMode::Speed
                ? tx("Tras un rato manteniendo.", "After holding for a moment.") : tx("Final del degradado.", "End of gradient."),
            c.color2,
            [touch](ccColor3B value) {
                CursorManager::get().config().click.color2 = value;
                touch();
            }));
    }
    if (c.colorMode == fx::TrailColorMode::RainbowCycle ||
        c.colorMode == fx::TrailColorMode::RainbowTrail) {
        colorRows.push_back(kit::makeSliderRow(innerW,
            tx("Velocidad del arcoiris", "Rainbow speed"), tx("Que tan rapido cambia el tono.", "How fast the hue shifts."),
            c.hueSpeed, fx::kHueSpeedMin, fx::kHueSpeedMax,
            [](double value) { return fmt::format("x{:.1f}", value); },
            [touch](double value) {
                CursorManager::get().config().click.hueSpeed = static_cast<float>(value);
                touch();
            }));
    }
    auto* colorCard = kit::makeCard(scrollW, tx("Color", "Color"), {255, 150, 200}, colorRows);

    auto* tuneCard = kit::makeCard(scrollW, tx("Ajuste fino", "Fine tuning"), {130, 240, 170}, {
        kit::makeSliderRow(innerW,
            tx("Tamaño", "Size"), tx("Escala de las particulas, ondas y rayos.", "Scale of particles, rings, and bolts."),
            c.size, fx::kClickSizeMin, fx::kClickSizeMax,
            [](double value) { return fmt::format("x{:.2f}", value); },
            [touch](double value) {
                CursorManager::get().config().click.size = static_cast<float>(value);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Cantidad", "Amount"), tx("Cuantas cosas salen en cada click.", "How many elements spawn per click."),
            c.amount, fx::kClickAmountMin, fx::kClickAmountMax,
            [](double value) { return fmt::format("x{:.2f}", value); },
            [touch](double value) {
                CursorManager::get().config().click.amount = static_cast<float>(value);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Duracion", "Duration"), tx("Cuanto tarda el estallido en apagarse.", "How long the burst takes to fade."),
            c.life, fx::kClickLifeMin, fx::kClickLifeMax,
            [](double value) { return fmt::format("{:.2f}s", value); },
            [touch](double value) {
                CursorManager::get().config().click.life = static_cast<float>(value);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Fuerza", "Spread"), tx("Que tan lejos llega todo al salir.", "How far everything spreads out."),
            c.spread, fx::kClickSpreadMin, fx::kClickSpreadMax,
            [](double value) { return fmt::format("x{:.2f}", value); },
            [touch](double value) {
                CursorManager::get().config().click.spread = static_cast<float>(value);
                touch();
            }),
        kit::makeSliderRow(innerW,
            tx("Opacidad", "Opacity"), tx("100% = solido, menos = transparente.", "100% = solid, lower = transparent."),
            static_cast<double>(c.opacity), 0.0, 255.0,
            [](double value) { return fmt::format("{}%", static_cast<int>(value / 255.0 * 100.0)); },
            [touch](double value) {
                CursorManager::get().config().click.opacity =
                    std::clamp(static_cast<int>(value), 0, 255);
                touch();
            }),
        kit::makeToggleRow(innerW,
            tx("Brillo", "Glow"), tx("Mezcla aditiva: los cruces brillan mas.", "Additive blending: overlaps glow brighter."),
            c.glow,
            [touch](bool value) {
                CursorManager::get().config().click.glow = value;
                touch();
            }),
    });

    auto* extrasCard = kit::makeCard(scrollW, "Extras", {200, 200, 210}, {
        kit::makeToggleRow(innerW,
            tx("Boton derecho", "Right click"), tx("El click derecho tambien dispara los efectos.", "Right click also triggers effects."),
            c.rightClick,
            [touch](bool value) {
                CursorManager::get().config().click.rightClick = value;
                touch();
            }),
    });

    auto* footer = kit::makeHint(scrollW,
        tx("Funcionan aunque el cursor personalizado este apagado, y en telefono salen donde tocas. "
           "Se dibujan encima de todo y se apagan solos durante el gameplay. "
           "El engranaje de cada efecto guarda su propio tamaño y velocidad.",
           "Works even with the custom cursor off, and on mobile spawns where you tap. "
           "Draws above everything and turns off during gameplay. "
           "Each effect's gear saves its own size and speed."));

    m_clickScroll = kit::makeScrollStack({scrollW, scrollH},
        {enabled, presetCard, burstCard, holdCard, animCard, soundCard, colorCard,
         tuneCard, extrasCard, footer});
    m_clickScroll->setPosition({12.f, 8.f});
    m_clickControls->addChild(m_clickScroll, 5);

    if (hadScroll) {
        float totalH = m_clickScroll->m_contentLayer->getContentSize().height;
        float minY = std::min(0.f, -(totalH - scrollH));
        m_clickScroll->m_contentLayer->setPositionY(std::clamp(keepY, minY, 0.f));
    }
}

void CursorConfigPopup::queueRebuildClickControls() {
    WeakRef<CursorConfigPopup> self = this;
    Loader::get()->queueInMainThread([self]() {
        auto popup = self.lock();
        if (!popup) return;
        static_cast<CursorConfigPopup*>(popup.data())->rebuildClickControls();
    });
}

void CursorConfigPopup::applyClickLive() {
    CursorManager::get().applyClickLive();
    m_clickDirty = true;
    m_clickSaveTimer = 0.35f;
}

void CursorConfigPopup::flushClickSave() {
    if (!m_clickDirty) return;
    m_clickDirty = false;
    m_clickSaveTimer = 0.f;
    CursorManager::get().saveConfig();
}

void CursorConfigPopup::updateClickPresetLabel() {
    if (!m_clickPresetLabel) return;
    auto const& cfg = CursorManager::get().config();
    if (cfg.clickPreset < 0 ||
        cfg.clickPreset >= paimon::cursorfx::clickPresetCount()) {
        m_clickPresetLabel->setString(tx("Personalizado", "Custom"));
    } else {
        m_clickPresetLabel->setString(
            paimon::cursorfx::clickPresetAt(cfg.clickPreset).displayName());
    }
}

void CursorConfigPopup::openBurstTuning(bool release) {
    namespace fx = paimon::cursorfx;
    auto& click = CursorManager::get().config().click;
    auto effect = release ? click.release : click.press;
    if (effect == fx::ClickBurst::None) {
        PaimonNotify::show(tx("Elige un efecto antes de ajustarlo.", "Choose an effect before tuning it."), NotificationIcon::Info);
        return;
    }

    auto index = static_cast<size_t>(effect);
    auto const& tune = click.burstTuning[index];
    auto* popup = ClickEffectTunePopup::create(
        fx::clickBurstName(effect), fx::clickBurstDesc(effect),
        tune.size, tune.speed,
        [this, index](float size, float speed) {
            auto& target = CursorManager::get().config().click.burstTuning[index];
            target.size = size;
            target.speed = speed;
            applyClickLive();
        },
        [this] { triggerPreviewClick(); });
    if (popup) popup->show();
}

void CursorConfigPopup::openHoldTuning() {
    namespace fx = paimon::cursorfx;
    auto& click = CursorManager::get().config().click;
    if (click.hold == fx::ClickHold::None) {
        PaimonNotify::show(tx("Elige un efecto antes de ajustarlo.", "Choose an effect before tuning it."), NotificationIcon::Info);
        return;
    }

    auto index = static_cast<size_t>(click.hold);
    auto const& tune = click.holdTuning[index];
    auto* popup = ClickEffectTunePopup::create(
        fx::clickHoldName(click.hold), fx::clickHoldDesc(click.hold),
        tune.size, tune.speed,
        [this, index](float size, float speed) {
            auto& target = CursorManager::get().config().click.holdTuning[index];
            target.size = size;
            target.speed = speed;
            applyClickLive();
        },
        [this] { triggerPreviewClick(); });
    if (popup) popup->show();
}

void CursorConfigPopup::triggerPreviewClick() {
    namespace fx = paimon::cursorfx;
    if (!m_clickPreview) return;

    auto const& click = CursorManager::get().config().click;
    m_clickPreview->applySettings(click);
    m_clickPreview->press(ccp(m_clickPreviewSize.width * 0.5f,
                              m_clickPreviewSize.height * 0.55f));
    fx::playClickSound(click.pressSound, click.volume, click.pitch, click.randomPitch);
    m_clickPreviewAnimTime = 0.f;
    m_clickPreviewAnimHeld = true;
    m_clickTestTimer = 0.45f;
}

void CursorConfigPopup::updateClickPreview(float dt) {
    namespace fx = paimon::cursorfx;

    if (m_clickDirty) {
        m_clickSaveTimer -= dt;
        if (m_clickSaveTimer <= 0.f) flushClickSave();
    }

    if (m_currentTab != 5 || !m_clickPreview || !m_clickPreviewArea) return;

    auto const& click = CursorManager::get().config().click;
    m_clickPreview->applySettings(click);

    CCPoint local = m_clickPreviewArea->convertToNodeSpace(CursorManager::get().pointerPos());
    CCRect box{0.f, 0.f, m_clickPreviewSize.width, m_clickPreviewSize.height};
    bool inside = box.containsPoint(local);
    CCPoint target = inside
        ? local
        : ccp(m_clickPreviewSize.width * 0.5f, m_clickPreviewSize.height * 0.55f);

    auto pressPreview = [&] {
        m_clickPreview->press(target);
        fx::playClickSound(click.pressSound, click.volume, click.pitch, click.randomPitch);
        m_clickPreviewAnimTime = 0.f;
        m_clickPreviewAnimHeld = true;
    };
    auto releasePreview = [&] {
        m_clickPreview->release(target);
        fx::playClickSound(click.releaseSound, click.volume, click.pitch, click.randomPitch);
        m_clickPreviewAnimTime = 0.f;
        m_clickPreviewAnimHeld = false;
    };

    bool held = CursorManager::get().isClickFxHeld();
    bool edge = held != m_clickPreviewHeld;
    if (edge) m_clickPreviewHeld = held;

    if (m_clickTestTimer > 0.f) {
        m_clickTestTimer = edge ? 0.f : m_clickTestTimer - dt;
        if (m_clickTestTimer <= 0.f) {
            m_clickTestTimer = 0.f;
            releasePreview();
        }
    }

    if (edge) {
        if (held && inside) pressPreview();
        else if (!held && m_clickPreviewAnimHeld) releasePreview();
    }

    m_clickPreviewAnimTime += dt;
    m_clickPreview->step(dt, target, m_clickPreviewAnimHeld);

    if (m_clickPreviewCursor) {
        auto animFrame = fx::sampleClickAnim(click.anim, m_clickPreviewAnimTime,
                                             click.animDuration, click.animStrength,
                                             m_clickPreviewAnimHeld);
        fx::applyTransitionFrame(m_clickPreviewCursor, target,
                                 m_clickCursorBaseScale, 255, animFrame);
    }

    if (m_clickHintLabel) {
        m_clickHintLabel->setString(CursorManager::get().config().clickFxEnabled
            ? tx("Haz click aqui dentro para probar", "Click inside here to test")
            : tx("Enciende los efectos para verlos en el juego", "Turn on click effects to see them in-game"));
    }
}

void CursorConfigPopup::checkScrollPosition(float) {
    if (!m_scrollArrow || !m_scrollLayer) return;
    float totalH = m_scrollLayer->m_contentLayer->getContentSize().height;
    float viewH = m_scrollLayer->getContentSize().height;
    float curY = m_scrollLayer->m_contentLayer->getPositionY();
    bool nearBottom = (curY <= -(totalH - viewH) + 20.f);

    if (nearBottom && m_scrollArrow->getOpacity() > 0) {
        m_scrollArrow->stopAllActions();
        m_scrollArrow->runAction(CCFadeTo::create(0.3f, 0));
    } else if (!nearBottom && m_scrollArrow->getOpacity() < 150) {
        m_scrollArrow->stopAllActions();
        m_scrollArrow->runAction(CCFadeTo::create(0.3f, 150));
        m_scrollArrow->runAction(CCRepeatForever::create(CCSequence::create(
            CCMoveBy::create(0.5f, {0, 3.f}),
            CCMoveBy::create(0.5f, {0, -3.f}), nullptr)));
    }
}


void CursorConfigPopup::applyLive() {
    auto& cm = CursorManager::get();
    cm.applyConfigLive();

    if (cm.config().enabled) {
        if (!cm.isAttached()) {
            cm.attachToOverlay();
        }
    } else {
        cm.detachFromScene();
    }
}

void CursorConfigPopup::updatePresetLabel() {
    if (!m_presetLabel) return;
    auto& cfg = CursorManager::get().config();
    if (cfg.trailPreset < 0 || cfg.trailPreset >= paimon::cursorfx::presetCount()) {
        m_presetLabel->setString(tx("Personalizado", "Custom"));
    } else {
        m_presetLabel->setString(paimon::cursorfx::presetAt(cfg.trailPreset).displayName());
    }
}
