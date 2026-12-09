#include "LevelInfoSideMenuScroller.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "../core/Settings.hpp"
#include "../features/main-menu-layout/services/MainMenuLayoutManager.hpp"
#include "../features/main-menu-layout/ui/MainMenuLayoutEditor.hpp"
#include "../features/smooth-scroll/services/SmoothScrollController.hpp"
#include "../utils/PaimonButtonHighlighter.hpp"
#include "../utils/SpriteHelper.hpp"

#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/binding/GJDropDownLayer.hpp>
#include <Geode/cocos/layers_scenes_transitions_nodes/CCTransition.h>
#include <Geode/cocos/robtop/mouse_dispatcher/CCMouseDispatcher.h>
#include <Geode/ui/Layout.hpp>
#include <Geode/ui/SimpleAxisLayout.hpp>
#include <Geode/utils/cocos.hpp>

#include <algorithm>
#include <cmath>
#include <new>
#include <utility>

using namespace geode::prelude;

namespace paimon::levelinfo_scroll {

namespace {

constexpr float kArrowHolderW = 38.f;
constexpr float kArrowHolderH = 24.f;
constexpr float kBobAmplitudeIdle = 1.3f;
constexpr float kBobAmplitudeHover = 2.1f;
constexpr float kBobSpeedIdle = 3.1f;
constexpr float kBobSpeedHover = 4.6f;
constexpr float kClickKickOffset = 4.5f;

std::string sanitizeLayoutSegment(std::string segment) {
    std::replace(segment.begin(), segment.end(), '/', '>');
    return segment;
}

void enableCascadeOpacityRecursive(CCNode* node) {
    if (!node) return;
    if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node)) {
        rgba->setCascadeOpacityEnabled(true);
    }
    if (auto* children = node->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            enableCascadeOpacityRecursive(child);
        }
    }
}

bool hasModalOverlayInChildren(CCNode* parent) {
    if (!parent) return false;
    auto* children = parent->getChildren();
    if (!children) return false;
    for (auto* child : CCArrayExt<CCNode*>(children)) {
        if (!child || !child->isVisible()) continue;
        if (typeinfo_cast<FLAlertLayer*>(child) || typeinfo_cast<GJDropDownLayer*>(child)) {
            return true;
        }
    }
    return false;
}

std::string scrollerIdFor(bool isLeftSide) {
    return isLeftSide
        ? std::string("paimon-levelinfo-menu-scroller-left"_spr)
        : std::string("paimon-levelinfo-menu-scroller-right"_spr);
}

std::string arrowMenuIdFor(bool isLeftSide) {
    return isLeftSide
        ? std::string("paimon-levelinfo-menu-scroller-left-arrows"_spr)
        : std::string("paimon-levelinfo-menu-scroller-right-arrows"_spr);
}

} // namespace

class SideMenuScrollLayout final : public geode::Layout {
public:
    static SideMenuScrollLayout* create(
        geode::Layout* original,
        LevelInfoSideMenuScroller* scroller
    ) {
        auto* ret = new (std::nothrow) SideMenuScrollLayout();
        if (ret) {
            ret->m_original = original;
            ret->m_scroller = scroller;
            ret->autorelease();
            return ret;
        }
        return nullptr;
    }

    geode::Layout* original() const { return m_original.data(); }
    void setOriginal(geode::Layout* layout) { m_original = layout; }
    void detach() { m_scroller = nullptr; }

    void apply(CCNode* on) override {
        if (m_scroller) {
            m_scroller->onMenuLayoutApplied(on);
            return;
        }
        if (m_original) {
            m_original->apply(on);
        }
    }

    CCSize getSizeHint(CCNode* on) const override {
        if (m_original) {
            return m_original->getSizeHint(on);
        }
        return on ? on->getContentSize() : CCSize{0.f, 0.f};
    }

private:
    Ref<geode::Layout> m_original;
    LevelInfoSideMenuScroller* m_scroller = nullptr;
};

LevelInfoSideMenuScroller::~LevelInfoSideMenuScroller() {
    detachFromMenu();
}

LevelInfoSideMenuScroller* LevelInfoSideMenuScroller::attach(
    LevelInfoLayer* owner,
    CCMenu* menu,
    bool isLeftSide
) {
    if (!owner || !menu) return nullptr;

    std::string const id = scrollerIdFor(isLeftSide);
    if (auto* existing = typeinfo_cast<LevelInfoSideMenuScroller*>(owner->getChildByID(id))) {
        if (existing->m_menu.data() == menu && !existing->m_detached) {
            return existing;
        }
        existing->detachFromMenu();
        existing->removeFromParent();
    }

    auto* ret = new (std::nothrow) LevelInfoSideMenuScroller();
    if (ret && ret->initScroller(owner, menu, isLeftSide)) {
        ret->autorelease();
        owner->addChild(ret, std::max(10, menu->getZOrder() + 2));
        ret->syncItems(true);
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool LevelInfoSideMenuScroller::initScroller(
    LevelInfoLayer* owner,
    CCMenu* menu,
    bool isLeftSide
) {
    if (!CCLayer::init()) return false;

    m_owner = owner;
    m_menu = menu;
    m_isLeftSide = isLeftSide;

    this->setID(scrollerIdFor(isLeftSide));
    this->setPosition({0.f, 0.f});
    this->setMouseEnabled(true);

    auto* currentLayout = menu->getLayout();
    if (auto* existingProxy = typeinfo_cast<SideMenuScrollLayout*>(currentLayout)) {
        m_originalLayout = existingProxy->original();
        existingProxy->detach();
    } else {
        m_originalLayout = currentLayout;
    }
    m_proxyLayout = SideMenuScrollLayout::create(m_originalLayout.data(), this);
    if (m_proxyLayout) {
        menu->setLayout(m_proxyLayout.data(), false);
    }

    installArrowMenu();
    this->scheduleUpdate();
    return true;
}

void LevelInfoSideMenuScroller::detachFromMenu() {
    if (m_detached) return;
    m_detached = true;

    this->unscheduleUpdate();

    if (auto* proxy = typeinfo_cast<SideMenuScrollLayout*>(m_proxyLayout.data())) {
        proxy->detach();
    }

    if (!paimon::isRuntimeShuttingDown()) {
        if (m_menu && m_menu->getLayout() == m_proxyLayout.data()) {
            m_menu->setLayout(m_originalLayout.data(), false);
        }
        this->setMouseEnabled(false);
        if (auto* dir = CCDirector::get()) {
            if (auto* md = dir->getMouseDispatcher()) {
                md->removeDelegate(this);
            }
        }
    }

    m_hoveringStrip = false;
    m_hoveringUp = false;
    m_hoveringDown = false;
    m_proxyLayout = nullptr;
    m_originalLayout = nullptr;
    m_menu = nullptr;
    m_arrowMenu = nullptr;
    m_upBtn = nullptr;
    m_downBtn = nullptr;
    m_upPivot = nullptr;
    m_downPivot = nullptr;
    m_upSprite = nullptr;
    m_downSprite = nullptr;
    m_tracked.clear();
    m_activeIndices.clear();
    m_owner = nullptr;
    m_lastExternalSettingsBtn = nullptr;
}

void LevelInfoSideMenuScroller::installArrowMenu() {
    if (m_arrowMenu && m_arrowMenu->getParent()) {
        m_arrowMenu->removeFromParent();
    }

    m_arrowMenu = CCMenu::create();
    m_arrowMenu->setID(arrowMenuIdFor(m_isLeftSide));
    m_arrowMenu->setPosition({0.f, 0.f});
    m_arrowMenu->setVisible(false);
    this->addChild(m_arrowMenu, 10);

    CCNodeRGBA* upPivot = nullptr;
    CCSprite* upSprite = nullptr;
    m_upBtn = createArrowButton(true, upPivot, upSprite);
    m_upPivot = upPivot;
    m_upSprite = upSprite;
    if (m_upBtn) {
        m_upBtn->setID("paimon-levelinfo-menu-scroller-up"_spr);
        m_arrowMenu->addChild(m_upBtn);
    }

    CCNodeRGBA* downPivot = nullptr;
    CCSprite* downSprite = nullptr;
    m_downBtn = createArrowButton(false, downPivot, downSprite);
    m_downPivot = downPivot;
    m_downSprite = downSprite;
    if (m_downBtn) {
        m_downBtn->setID("paimon-levelinfo-menu-scroller-down"_spr);
        m_arrowMenu->addChild(m_downBtn);
    }
}

CCMenuItemSpriteExtra* LevelInfoSideMenuScroller::createArrowButton(
    bool isUp,
    CCNodeRGBA*& outPivot,
    CCSprite*& outSprite
) {
    outPivot = nullptr;
    outSprite = nullptr;

    bool needsRotation = true;
    float spriteScale = 0.50f;
    CCSprite* sprite = paimon::SpriteHelper::safeCreateWithFrameName("GJ_arrow_03_001.png");
    if (!sprite) {
        sprite = paimon::SpriteHelper::safeCreateWithFrameName("GJ_arrow_01_001.png");
    }
    if (!sprite) {
        sprite = paimon::SpriteHelper::safeCreateWithFrameName(
            isUp ? "edit_upBtn_001.png" : "edit_downBtn_001.png"
        );
        needsRotation = false;
        spriteScale = 0.85f;
    }
    if (!sprite) return nullptr;

    if (needsRotation) {
        sprite->setRotation(isUp ? 90.f : -90.f);
    }
    sprite->setScale(spriteScale);
    sprite->setPosition({0.f, 0.f});
    sprite->setOpacity(0);

    auto* holder = CCNodeRGBA::create();
    if (!holder) return nullptr;
    holder->setContentSize({kArrowHolderW, kArrowHolderH});
    holder->setCascadeOpacityEnabled(true);

    auto* pivot = CCNodeRGBA::create();
    if (!pivot) return nullptr;
    pivot->setPosition({kArrowHolderW * 0.5f, kArrowHolderH * 0.5f});
    pivot->setCascadeOpacityEnabled(true);
    pivot->addChild(sprite);
    holder->addChild(pivot);

    auto* btn = CCMenuItemSpriteExtra::create(
        holder,
        this,
        isUp ? menu_selector(LevelInfoSideMenuScroller::onArrowUp)
             : menu_selector(LevelInfoSideMenuScroller::onArrowDown)
    );
    if (!btn) return nullptr;

    btn->setScale(1.f);
    btn->m_baseScale = 1.f;
    btn->setVisible(false);
    btn->setEnabled(false);
    PaimonButtonHighlighter::registerButton(btn);

    outPivot = pivot;
    outSprite = sprite;
    return btn;
}

void LevelInfoSideMenuScroller::refreshNow() {
    if (m_detached) return;
    syncItems(true);
}

void LevelInfoSideMenuScroller::onMenuLayoutApplied(CCNode* appliedTo) {
    if (m_detached || m_applyingLayout) return;
    if (appliedTo && appliedTo != m_menu.data()) return;
    syncItems(true);
}

void LevelInfoSideMenuScroller::onExit() {
    m_hoveringStrip = false;
    m_hoveringUp = false;
    m_hoveringDown = false;
    CCLayer::onExit();
}

void LevelInfoSideMenuScroller::cleanup() {
    detachFromMenu();
    CCLayer::cleanup();
}

bool LevelInfoSideMenuScroller::hasCustomLayoutInMenu() {
    auto& mgr = paimon::menu_layout::MainMenuLayoutManager::get();
    uint64_t const rev = mgr.customRevision();
    if (m_customCacheValid && rev == m_checkedCustomRevision) {
        return m_cachedHasCustom;
    }

    m_checkedCustomRevision = rev;
    m_cachedHasCustom = false;
    m_customCacheValid = true;
    for (auto const& entry : m_tracked) {
        if (!entry.item) continue;
        std::string id(entry.item->getID());
        if (id.empty()) continue;
        auto const key = fmt::format("LevelInfoLayer/btn/{}", sanitizeLayoutSegment(std::move(id)));
        if (mgr.getCustomLayout(key).has_value()) {
            m_cachedHasCustom = true;
            break;
        }
    }
    return m_cachedHasCustom;
}

void LevelInfoSideMenuScroller::captureCenterAndOrder() {
    if (!m_menu) return;

    auto const sz = m_menu->getContentSize();
    bool const compactMenuBox =
        sz.width > 0.f && sz.width <= 160.f &&
        sz.height > 0.f && sz.height <= 300.f;

    if (typeinfo_cast<geode::AxisLayout*>(m_originalLayout.data()) ||
        typeinfo_cast<geode::SimpleAxisLayout*>(m_originalLayout.data()) ||
        compactMenuBox) {
        m_menuCenterLocal = cocos2d::CCPoint{sz.width * 0.5f, sz.height * 0.5f};
        m_centerCaptured = true;
        return;
    }

    if (m_activeIndices.empty()) return;

    float minX = m_tracked[m_activeIndices[0]].originalPos.x;
    float maxX = minX;
    float minY = m_tracked[m_activeIndices[0]].originalPos.y;
    float maxY = minY;
    for (size_t idx : m_activeIndices) {
        auto const& p = m_tracked[idx].originalPos;
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
    }
    m_menuCenterLocal = cocos2d::CCPoint{(minX + maxX) * 0.5f, (minY + maxY) * 0.5f};
    m_centerCaptured = true;
}

void LevelInfoSideMenuScroller::updateItemMetrics() {
    auto* axis = typeinfo_cast<geode::AxisLayout*>(m_originalLayout.data());
    bool const autoScaledAxis = axis && axis->getAutoScale();

    float maxW = 0.f;
    float maxH = 0.f;
    for (size_t idx : m_activeIndices) {
        auto& entry = m_tracked[idx];
        if (!entry.item) continue;
        auto const cs = entry.item->getContentSize();
        float const renderedH = cs.height * entry.baseScale;
        float unshrink = 1.f;
        if (!entry.externalMenu && autoScaledAxis && renderedH > 1.f && renderedH < 36.f) {
            unshrink = std::min(1.35f, 38.f / renderedH);
        }
        entry.displayScale = entry.baseScale * unshrink;
        maxW = std::max(maxW, cs.width * entry.displayScale);
        maxH = std::max(maxH, cs.height * entry.displayScale);
    }

    m_maxItemWidth = (maxW > 1.f) ? maxW : 40.f;
    m_maxItemHeight = (maxH > 1.f) ? maxH : 40.f;
    m_slotStep = std::clamp(m_maxItemHeight + 4.f, 36.f, 46.f);
    m_arrowOffset = m_slotStep + m_maxItemHeight * 0.5f + 14.f;
}

CCMenuItem* LevelInfoSideMenuScroller::findLeftSettingsButton(CCMenu*& outMenu) {
    outMenu = nullptr;
    if (!m_isLeftSide || !m_owner) return nullptr;

    if (auto* settingsMenu = typeinfo_cast<CCMenu*>(m_owner->getChildByID("settings-menu"))) {
        if (settingsMenu != m_menu.data()) {
            if (auto* btn = typeinfo_cast<CCMenuItem*>(settingsMenu->getChildByID("settings-button"))) {
                outMenu = settingsMenu;
                return btn;
            }
            if (settingsMenu->getChildrenCount() == 1) {
                if (auto* children = settingsMenu->getChildren()) {
                    if (auto* single = typeinfo_cast<CCMenuItem*>(children->objectAtIndex(0))) {
                        outMenu = settingsMenu;
                        return single;
                    }
                }
            }
        }
    }

    if (auto* ownerChildren = m_owner->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(ownerChildren)) {
            auto* candidate = typeinfo_cast<CCMenu*>(child);
            if (!candidate || candidate == m_menu.data() || candidate == m_arrowMenu.data()) {
                continue;
            }
            auto* items = candidate->getChildren();
            if (!items) continue;
            for (auto* node : CCArrayExt<CCNode*>(items)) {
                auto* item = typeinfo_cast<CCMenuItem*>(node);
                if (!item) continue;
                if (item->getID() == "settings-button" ||
                    geode::cocos::isSpriteFrameName(item, "GJ_optionsBtn_001.png") ||
                    geode::cocos::isSpriteFrameName(item, "GJ_optionsBtn02_001.png")) {
                    outMenu = candidate;
                    return item;
                }
            }
        }
    }

    return nullptr;
}

void LevelInfoSideMenuScroller::restoreInactiveState(bool runOriginalLayout) {
    for (auto& entry : m_tracked) {
        if (!entry.item || entry.excludedExternally) continue;

        if (entry.scrollerHidVisible) {
            entry.item->setVisible(true);
            entry.scrollerHidVisible = false;
        }
        if (entry.hiddenByScroller) {
            entry.item->setEnabled(entry.originallyEnabled);
            entry.hiddenByScroller = false;
        }
        if (entry.lastOpacity != 255) {
            entry.item->setOpacity(255);
            entry.lastOpacity = 255;
        }
        if (!entry.item->isSelected() && entry.item->numberOfRunningActions() == 0) {
            entry.item->setScale(entry.baseScale);
            if (auto* extra = typeinfo_cast<CCMenuItemSpriteExtra*>(entry.item.data())) {
                extra->m_baseScale = entry.baseScale;
            }
        }
        if (entry.externalMenu) {
            if (runOriginalLayout && entry.hasApplied) {
                entry.item->setPosition(entry.originalPos);
                if (entry.externalMenu->getLayout()) {
                    m_applyingLayout = true;
                    entry.externalMenu->updateLayout();
                    m_applyingLayout = false;
                }
                entry.originalPos = entry.item->getPosition();
                float scale = entry.item->getScale();
                if (auto* extra = typeinfo_cast<CCMenuItemSpriteExtra*>(entry.item.data())) {
                    if (extra->m_baseScale > 0.01f) scale = extra->m_baseScale;
                }
                entry.baseScale = std::max(0.05f, scale);
                entry.displayScale = entry.baseScale;
            }
        } else if (!m_originalLayout && !runOriginalLayout) {
            // Leave custom-layout positions alone when suspended.
        } else if (!m_originalLayout && entry.hasApplied) {
            entry.item->setPosition(entry.originalPos);
        }
        entry.lastScaleFactor = 1.f;
        entry.hasApplied = false;
    }

    if (runOriginalLayout && m_originalLayout && m_menu) {
        m_applyingLayout = true;
        m_originalLayout->apply(m_menu.data());
        m_applyingLayout = false;

        for (auto& entry : m_tracked) {
            if (!entry.item || entry.excludedExternally || entry.externalMenu) continue;
            entry.originalPos = entry.item->getPosition();
            float scale = entry.item->getScale();
            if (auto* extra = typeinfo_cast<CCMenuItemSpriteExtra*>(entry.item.data())) {
                if (extra->m_baseScale > 0.01f) scale = extra->m_baseScale;
            }
            entry.baseScale = std::max(0.05f, scale);
            entry.displayScale = entry.baseScale;
        }
        m_centerCaptured = false;
        captureCenterAndOrder();
    }

    if (m_arrowMenu) m_arrowMenu->setVisible(false);
    if (m_upBtn) {
        m_upBtn->setVisible(false);
        m_upBtn->setEnabled(false);
    }
    if (m_downBtn) {
        m_downBtn->setVisible(false);
        m_downBtn->setEnabled(false);
    }
}

void LevelInfoSideMenuScroller::syncItems(bool forceRecompute) {
    if (m_detached || !m_menu || !m_owner) return;

    auto* curLayout = m_menu->getLayout();
    if (curLayout && curLayout != m_proxyLayout.data() &&
        !typeinfo_cast<SideMenuScrollLayout*>(curLayout)) {
        m_originalLayout = curLayout;
        if (!m_proxyLayout) {
            m_proxyLayout = SideMenuScrollLayout::create(m_originalLayout.data(), this);
        } else if (auto* proxy = typeinfo_cast<SideMenuScrollLayout*>(m_proxyLayout.data())) {
            proxy->setOriginal(m_originalLayout.data());
        }
        if (m_proxyLayout) {
            m_menu->setLayout(m_proxyLayout.data(), false);
        }
        forceRecompute = true;
    }

    auto* children = m_menu->getChildren();
    unsigned int const childCount = children ? children->count() : 0;
    bool changed = (childCount != m_lastMenuChildCount);
    m_lastMenuChildCount = childCount;

    CCMenu* extMenu = nullptr;
    CCMenuItem* extBtn = findLeftSettingsButton(extMenu);
    if (extBtn != m_lastExternalSettingsBtn) {
        m_lastExternalSettingsBtn = extBtn;
        changed = true;
    }

    // Remove items no longer parented to m_menu or the current external settings menu.
    for (size_t i = m_tracked.size(); i > 0; --i) {
        auto& entry = m_tracked[i - 1];
        bool const keepNative =
            entry.item && !entry.externalMenu && entry.item->getParent() == m_menu.data();
        bool const keepExternal =
            entry.item && entry.externalMenu &&
            entry.externalMenu->getParent() == m_owner &&
            entry.item->getParent() == entry.externalMenu.data() &&
            entry.item.data() == extBtn;
        if (!keepNative && !keepExternal) {
            m_tracked.erase(m_tracked.begin() + static_cast<ptrdiff_t>(i - 1));
            m_customCacheValid = false;
            changed = true;
        }
    }

    auto trackOrUpdateItem = [&](CCMenuItem* item, CCMenu* externalMenu) -> size_t {
        size_t foundIdx = m_tracked.size();
        for (size_t i = 0; i < m_tracked.size(); ++i) {
            if (m_tracked[i].item.data() == item) {
                foundIdx = i;
                break;
            }
        }

        if (foundIdx == m_tracked.size()) {
            TrackedItem entry;
            entry.item = item;
            entry.externalMenu = externalMenu;
            entry.originalPos = item->getPosition();
            float scale = item->getScale();
            if (auto* extra = typeinfo_cast<CCMenuItemSpriteExtra*>(item)) {
                if (extra->m_baseScale > 0.01f) scale = extra->m_baseScale;
            }
            entry.baseScale = std::max(0.05f, scale);
            entry.displayScale = entry.baseScale;
            entry.originallyEnabled = item->isEnabled();
            entry.excludedExternally = !item->isVisible();
            enableCascadeOpacityRecursive(item);
            m_tracked.push_back(std::move(entry));
            m_customCacheValid = false;
            changed = true;
        } else {
            auto& entry = m_tracked[foundIdx];
            if (entry.externalMenu.data() != externalMenu) {
                entry.externalMenu = externalMenu;
                changed = true;
            }
            if (entry.excludedExternally) {
                if (item->isVisible()) {
                    entry.excludedExternally = false;
                    entry.originalPos = item->getPosition();
                    changed = true;
                }
            } else if (!entry.scrollerHidVisible && !item->isVisible()) {
                entry.excludedExternally = true;
                if (entry.hiddenByScroller) {
                    item->setEnabled(entry.originallyEnabled);
                    entry.hiddenByScroller = false;
                }
                item->setOpacity(255);
                if (!item->isSelected() && item->numberOfRunningActions() == 0) {
                    item->setScale(entry.baseScale);
                    if (auto* extra = typeinfo_cast<CCMenuItemSpriteExtra*>(item)) {
                        extra->m_baseScale = entry.baseScale;
                    }
                }
                entry.lastOpacity = 255;
                entry.lastScaleFactor = 1.f;
                entry.hasApplied = false;
                changed = true;
            }
        }

        return foundIdx;
    };

    std::vector<size_t> orderedMenuItems;
    if (children) {
        orderedMenuItems.reserve(children->count());
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            auto* item = typeinfo_cast<CCMenuItem*>(child);
            if (!item) continue;
            orderedMenuItems.push_back(trackOrUpdateItem(item, nullptr));
        }
    }

    std::optional<size_t> extIdx;
    if (extBtn && extMenu && extBtn->getParent() != m_menu.data()) {
        extIdx = trackOrUpdateItem(extBtn, extMenu);
    }

    bool const editorActive = paimon::menu_layout::MainMenuLayoutEditor::isActive();
    bool const hasCustom = hasCustomLayoutInMenu();
    bool const shouldSuspend = editorActive || hasCustom;

    if (shouldSuspend) {
        if (!m_suspended || changed || forceRecompute) {
            m_suspended = true;
            m_state.setItemCount(0);
            restoreInactiveState(false);
        }
        return;
    }

    if (m_suspended) {
        m_suspended = false;
        if (!m_menu->getLayout() && m_proxyLayout) {
            m_menu->setLayout(m_proxyLayout.data(), false);
        }
        forceRecompute = true;
    }

    if (!changed && !forceRecompute) {
        return;
    }

    m_activeIndices.clear();
    m_activeIndices.reserve(orderedMenuItems.size() + (extIdx.has_value() ? 1 : 0));
    for (size_t idx : orderedMenuItems) {
        if (!m_tracked[idx].excludedExternally) {
            m_activeIndices.push_back(idx);
        }
    }

    if (auto* axis = typeinfo_cast<geode::AxisLayout*>(m_originalLayout.data())) {
        if (!axis->getAxisReverse()) {
            std::reverse(m_activeIndices.begin(), m_activeIndices.end());
        }
    } else if (auto* simple = typeinfo_cast<geode::SimpleAxisLayout*>(m_originalLayout.data())) {
        if (simple->getMainAxisDirection() == geode::AxisDirection::BottomToTop) {
            std::reverse(m_activeIndices.begin(), m_activeIndices.end());
        }
    } else if (!m_centerCaptured) {
        std::stable_sort(m_activeIndices.begin(), m_activeIndices.end(), [this](size_t a, size_t b) {
            return m_tracked[a].originalPos.y > m_tracked[b].originalPos.y;
        });
    }

    if (extIdx.has_value() && !m_tracked[*extIdx].excludedExternally) {
        m_activeIndices.push_back(*extIdx);
    }

    bool const wasActive = m_state.isActive();
    m_state.setItemCount(static_cast<int>(m_activeIndices.size()));

    if (!m_state.isActive()) {
        if (wasActive || changed || forceRecompute) {
            restoreInactiveState(true);
        }
        return;
    }

    if (!m_centerCaptured) {
        captureCenterAndOrder();
    }
    updateItemMetrics();
    applyVisuals(0.f, paimon::settings::smoothui::reducedMotion());
}

void LevelInfoSideMenuScroller::applyVisuals(float dt, bool reducedMotion) {
    if (!m_menu || !m_state.isActive()) return;

    m_state.tick(dt, reducedMotion);
    if (!reducedMotion) {
        m_bobTime += std::max(0.f, dt);
    }

    for (size_t slotIdx = 0; slotIdx < m_activeIndices.size(); ++slotIdx) {
        auto& entry = m_tracked[m_activeIndices[slotIdx]];
        auto* item = entry.item.data();
        if (!item) continue;

        SlotVisualState const slot = m_state.computeSlot(static_cast<int>(slotIdx), m_slotStep);
        CCPoint const targetInMenu{m_menuCenterLocal.x, m_menuCenterLocal.y + slot.yOffset};

        if (entry.externalMenu) {
            if (entry.externalMenu->getParent() &&
                geode::cocos::nodeIsVisible(entry.externalMenu.data())) {
                CCPoint const worldPos = m_menu->convertToWorldSpace(targetInMenu);
                CCPoint const targetPos = entry.externalMenu->convertToNodeSpace(worldPos);
                CCPoint const currentPos = item->getPosition();
                if (std::fabs(currentPos.x - targetPos.x) > 0.01f ||
                    std::fabs(currentPos.y - targetPos.y) > 0.01f) {
                    item->setPosition(targetPos);
                }
                entry.lastPos = targetPos;
            }
        } else {
            if (!entry.hasApplied ||
                std::fabs(entry.lastPos.x - targetInMenu.x) > 0.01f ||
                std::fabs(entry.lastPos.y - targetInMenu.y) > 0.01f) {
                item->setPosition(targetInMenu);
                entry.lastPos = targetInMenu;
            }
        }

        if (slot.visible) {
            if (entry.scrollerHidVisible) {
                item->setVisible(true);
                entry.scrollerHidVisible = false;
            }
        } else if (!entry.scrollerHidVisible) {
            item->setVisible(false);
            entry.scrollerHidVisible = true;
        }

        if (!slot.interactive) {
            if (!entry.hiddenByScroller) {
                entry.originallyEnabled = item->isEnabled();
                entry.hiddenByScroller = true;
                item->setEnabled(false);
            }
        } else if (entry.hiddenByScroller) {
            item->setEnabled(entry.originallyEnabled);
            entry.hiddenByScroller = false;
        }

        if (!entry.hasApplied || entry.lastOpacity != slot.opacity) {
            item->setOpacity(slot.opacity);
            entry.lastOpacity = slot.opacity;
        }

        bool const isBusyButton = item->isSelected() || item->numberOfRunningActions() > 0;
        if (slot.scaleFactor != 1.f) {
            float const targetScale = entry.displayScale * slot.scaleFactor;
            item->setScale(targetScale);
            entry.lastScaleFactor = slot.scaleFactor;
        } else if (!entry.hasApplied || entry.lastScaleFactor != 1.f) {
            if (!isBusyButton) {
                item->setScale(entry.displayScale);
                if (auto* extra = typeinfo_cast<CCMenuItemSpriteExtra*>(item)) {
                    extra->m_baseScale = entry.displayScale;
                }
                entry.lastScaleFactor = 1.f;
            }
        }

        entry.hasApplied = true;
    }

    if (!m_arrowMenu) return;

    auto const winSize = CCDirector::get()->getWinSize();
    CCPoint const centerWorld = m_menu->convertToWorldSpace(m_menuCenterLocal);
    CCPoint const upPointWorld = m_menu->convertToWorldSpace(
        {m_menuCenterLocal.x, m_menuCenterLocal.y + m_arrowOffset}
    );
    CCPoint const downPointWorld = m_menu->convertToWorldSpace(
        {m_menuCenterLocal.x, m_menuCenterLocal.y - m_arrowOffset}
    );

    CCPoint const clampedUpWorld{
        centerWorld.x,
        std::clamp(upPointWorld.y, 16.f, winSize.height - 16.f)
    };
    CCPoint const clampedDownWorld{
        centerWorld.x,
        std::clamp(downPointWorld.y, 16.f, winSize.height - 16.f)
    };

    CCPoint const upLocal = m_arrowMenu->convertToNodeSpace(clampedUpWorld);
    CCPoint const downLocal = m_arrowMenu->convertToNodeSpace(clampedDownWorld);

    bool const menuVisible = geode::cocos::nodeIsVisible(m_menu.data());
    bool const menuInteractive = menuVisible && m_menu->isTouchEnabled();
    m_arrowMenu->setVisible(menuVisible);

#if !defined(GEODE_IS_MOBILE)
    CCPoint const mousePos = geode::cocos::getMousePos();
    m_hoveringStrip = isTopInteractiveLayer() && worldHoverRect().containsPoint(mousePos);
    auto containsItem = [&](CCMenuItemSpriteExtra* btn) {
        if (!btn || !btn->isVisible() || !btn->isEnabled()) return false;
        auto const sz = btn->getContentSize();
        auto const local = btn->convertToNodeSpace(mousePos);
        return CCRect{0.f, 0.f, sz.width, sz.height}.containsPoint(local);
    };
    m_hoveringUp = m_hoveringStrip && containsItem(m_upBtn.data());
    m_hoveringDown = m_hoveringStrip && containsItem(m_downBtn.data());
#else
    m_hoveringStrip = false;
    m_hoveringUp = false;
    m_hoveringDown = false;
#endif

    auto updateArrow = [&](
        bool isUp,
        CCMenuItemSpriteExtra* btn,
        CCNodeRGBA* pivot,
        CCSprite* sprite,
        CCPoint const& basePos,
        float kick,
        bool hovered
    ) {
        if (!btn || !pivot || !sprite) return;
        ArrowVisualState const av = m_state.computeArrow(isUp);
        btn->setVisible(av.visible);
        btn->setEnabled(av.enabled && menuInteractive);
        btn->setPosition(basePos);

        pivot->setPosition({kArrowHolderW * 0.5f, kArrowHolderH * 0.5f + av.slideY});
        pivot->setScale(av.scaleFactor);

        float bobY = 0.f;
        if (!reducedMotion && av.visible) {
            float const amp = (hovered || m_hoveringStrip) ? kBobAmplitudeHover : kBobAmplitudeIdle;
            float const spd = (hovered || m_hoveringStrip) ? kBobSpeedHover : kBobSpeedIdle;
            float const phase = isUp ? 0.f : 1.57f;
            bobY = std::sin(m_bobTime * spd + phase) * amp;
        }
        float const kickY = kick * kClickKickOffset * (isUp ? +1.f : -1.f);
        sprite->setPosition({0.f, bobY + kickY});
        sprite->setOpacity(av.opacity);
    };

    updateArrow(
        true,
        m_upBtn.data(),
        m_upPivot.data(),
        m_upSprite.data(),
        upLocal,
        m_state.upKick,
        m_hoveringUp
    );
    updateArrow(
        false,
        m_downBtn.data(),
        m_downPivot.data(),
        m_downSprite.data(),
        downLocal,
        m_state.downKick,
        m_hoveringDown
    );
}

void LevelInfoSideMenuScroller::update(float dt) {
    if (m_detached || !m_owner || !m_menu || !m_menu->getParent()) {
        if (m_arrowMenu) m_arrowMenu->setVisible(false);
        return;
    }

    syncItems(false);
    if (m_suspended || !m_state.isActive()) {
        return;
    }

    bool const reducedMotion = paimon::settings::smoothui::reducedMotion();
    m_lastReducedMotion = reducedMotion;
    applyVisuals(dt, reducedMotion);
}

CCRect LevelInfoSideMenuScroller::worldHoverRect() const {
    if (!m_menu) return {0.f, 0.f, 0.f, 0.f};

    float const halfW = std::max(28.f, m_maxItemWidth * 0.5f + 12.f);
    float const halfH = m_arrowOffset + 18.f;
    CCPoint const bl = m_menu->convertToWorldSpace(
        {m_menuCenterLocal.x - halfW, m_menuCenterLocal.y - halfH}
    );
    CCPoint const tr = m_menu->convertToWorldSpace(
        {m_menuCenterLocal.x + halfW, m_menuCenterLocal.y + halfH}
    );
    return {
        std::min(bl.x, tr.x),
        std::min(bl.y, tr.y),
        std::fabs(tr.x - bl.x),
        std::fabs(tr.y - bl.y)
    };
}

bool LevelInfoSideMenuScroller::isTopInteractiveLayer() {
    if (m_detached || m_suspended || !m_state.isActive()) return false;
    if (!this->isRunning() || !this->isVisible()) return false;
    if (!m_owner || !m_owner->isRunning() || !m_owner->isVisible()) return false;
    if (!m_menu || !m_menu->isRunning() || !geode::cocos::nodeIsVisible(m_menu.data())) return false;
    if (!m_menu->isTouchEnabled()) return false;
    if (paimon::menu_layout::MainMenuLayoutEditor::isActive()) return false;

    auto* director = CCDirector::get();
    auto* scene = director ? director->getRunningScene() : nullptr;
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene)) return false;

    if (hasModalOverlayInChildren(scene) || hasModalOverlayInChildren(m_owner)) {
        return false;
    }
    return true;
}

bool LevelInfoSideMenuScroller::scrollWheel(float y, float x) {
    if (!isTopInteractiveLayer()) {
        return false;
    }

#if !defined(GEODE_IS_MOBILE)
    CCPoint const mousePos = geode::cocos::getMousePos();
    if (!worldHoverRect().containsPoint(mousePos)) {
        return false;
    }

    float const steps = paimon::smoothscroll::SmoothScrollController::get()
        .filteredWheelSteps(y, x);
    if (m_state.consumeWheelSteps(steps) != 0 || m_state.boundaryBounce != 0.f) {
        applyVisuals(0.f, paimon::settings::smoothui::reducedMotion());
    }
    return true;
#else
    (void)y;
    (void)x;
    return false;
#endif
}

void LevelInfoSideMenuScroller::onArrowUp(CCObject*) {
    if (!m_state.isActive() || m_suspended) return;
    if (m_state.stepBy(-1)) {
        applyVisuals(0.f, paimon::settings::smoothui::reducedMotion());
    }
}

void LevelInfoSideMenuScroller::onArrowDown(CCObject*) {
    if (!m_state.isActive() || m_suspended) return;
    if (m_state.stepBy(+1)) {
        applyVisuals(0.f, paimon::settings::smoothui::reducedMotion());
    }
}

} // namespace paimon::levelinfo_scroll
