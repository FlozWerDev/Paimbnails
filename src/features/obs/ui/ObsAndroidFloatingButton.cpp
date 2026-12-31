#include "ObsAndroidFloatingButton.hpp"

#ifdef GEODE_IS_ANDROID

#include "ObsStudioPopup.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/OverlayManager.hpp>

#include <algorithm>
#include <functional>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::obs {

namespace {

constexpr char const* kButtonNodeId = "paimon-obs-floating-button";
constexpr char const* kButtonMenuId = "paimon-obs-floating-button-menu";
constexpr char const* kSavedPosXKey = "obs-android-button-x";
constexpr char const* kSavedPosYKey = "obs-android-button-y";
constexpr int kButtonTouchPriority = -1000;
constexpr int kButtonZOrder = 999500;
constexpr float kButtonMargin = 6.f;
constexpr float kDragThreshold = 5.f;

class FloatingDragMenu : public CCMenu {
public:
    static FloatingDragMenu* create(CCNode* dragRoot) {
        auto* ret = new FloatingDragMenu();
        if (ret && ret->init()) {
            ret->m_dragRoot = dragRoot;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    void setOnMoved(std::function<void()> callback) { m_onMoved = std::move(callback); }
    void setOnFinished(std::function<void()> callback) { m_onFinished = std::move(callback); }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (!touch || !m_dragRoot) return false;
        if (!CCMenu::ccTouchBegan(touch, event)) return false;
        m_dragging = false;
        m_touchStart = touch->getLocation();
        m_rootStart = m_dragRoot->getPosition();
        return true;
    }

    void ccTouchMoved(CCTouch* touch, CCEvent* event) override {
        if (!touch || !m_dragRoot) return;
        CCPoint const delta = touch->getLocation() - m_touchStart;
        if (!m_dragging) {
            if (delta.getLength() <= kDragThreshold) {
                CCMenu::ccTouchMoved(touch, event);
                return;
            }
            m_dragging = true;
            if (m_pSelectedItem) {
                m_pSelectedItem->unselected();
                m_pSelectedItem = nullptr;
            }
        }

        auto* director = CCDirector::get();
        CCSize const win = director ? director->getWinSize() : CCSizeZero;
        CCSize const sz = m_dragRoot->getContentSize();
        float const halfW = sz.width * 0.5f;
        float const halfH = sz.height * 0.5f;
        float const minX = std::min(halfW + kButtonMargin, win.width * 0.5f);
        float const maxX = std::max(minX, win.width - halfW - kButtonMargin);
        float const minY = std::min(halfH + kButtonMargin, win.height * 0.5f);
        float const maxY = std::max(minY, win.height - halfH - kButtonMargin);

        m_dragRoot->setPosition({
            std::clamp(m_rootStart.x + delta.x, minX, maxX),
            std::clamp(m_rootStart.y + delta.y, minY, maxY)
        });
        if (m_onMoved) m_onMoved();
    }

    void ccTouchEnded(CCTouch* touch, CCEvent* event) override {
        if (m_dragging) {
            m_dragging = false;
            m_pSelectedItem = nullptr;
            m_eState = kCCMenuStateWaiting;
            if (m_onFinished) m_onFinished();
            return;
        }
        CCMenu::ccTouchEnded(touch, event);
    }

    void ccTouchCancelled(CCTouch* touch, CCEvent* event) override {
        if (m_dragging) {
            m_dragging = false;
            m_pSelectedItem = nullptr;
            m_eState = kCCMenuStateWaiting;
            if (m_onFinished) m_onFinished();
            return;
        }
        CCMenu::ccTouchCancelled(touch, event);
    }

private:
    CCNode* m_dragRoot = nullptr;
    CCPoint m_touchStart;
    CCPoint m_rootStart;
    bool m_dragging = false;
    std::function<void()> m_onMoved;
    std::function<void()> m_onFinished;
};

struct FloatingButtonState {
    SafeNodeHandle<CCNode> root;
    SafeNodeHandle<CCMenu> menu;
    bool active = false;
    bool dragging = false;
    bool positionLoaded = false;
    double fracX = -1.0;
    double fracY = -1.0;
};

FloatingButtonState& buttonState() {
    static auto* s = new FloatingButtonState();
    return *s;
}

void loadSavedPosition(FloatingButtonState& st) {
    if (st.positionLoaded) return;
    st.positionLoaded = true;
    auto* mod = Mod::get();
    if (!mod) return;
    double const x = mod->getSavedValue<double>(kSavedPosXKey, -1.0);
    double const y = mod->getSavedValue<double>(kSavedPosYKey, -1.0);
    if (x >= 0.0 && x <= 1.0 && y >= 0.0 && y <= 1.0) {
        st.fracX = x;
        st.fracY = y;
    }
}

void storeNormalizedPosition(FloatingButtonState& st, CCNode* root, bool persist) {
    auto* director = CCDirector::get();
    if (!root || !director) return;
    CCSize const win = director->getWinSize();
    if (win.width <= 0.f || win.height <= 0.f) return;
    CCPoint const pos = root->getPosition();
    st.fracX = std::clamp<double>(pos.x / win.width, 0.0, 1.0);
    st.fracY = std::clamp<double>(pos.y / win.height, 0.0, 1.0);
    if (!persist) return;
    if (auto* mod = Mod::get()) {
        mod->setSavedValue<double>(kSavedPosXKey, st.fracX);
        mod->setSavedValue<double>(kSavedPosYKey, st.fracY);
        (void)mod->saveData();
    }
}

CCNode* ensureButtonNode() {
    auto* overlay = OverlayManager::get();
    if (!overlay) return nullptr;

    auto& st = buttonState();
    if (auto* existing = st.root.get(); existing && existing->getParent() == overlay) {
        return existing;
    }
    if (auto* found = overlay->getChildByID(kButtonNodeId)) {
        st.root = found;
        st.menu = typeinfo_cast<CCMenu*>(found->getChildByID(kButtonMenuId));
        return found;
    }

    CCSprite* icon = SpriteHelper::safeCreate("paim_hub_liveRequests.png"_spr);
    if (!icon) icon = SpriteHelper::safeCreateWithFrameName("GJ_playBtn2_001.png");
    auto* circle = CircleButtonSprite::create(icon, CircleBaseColor::DarkPurple, CircleBaseSize::Medium);
    if (!circle) return nullptr;

    float const cw = circle->getContentSize().width;
    float const ch = circle->getContentSize().height;
    float const rootW = std::max(48.f, cw + 4.f);
    float const rootH = ch + 19.f;

    auto* root = CCNode::create();
    root->setID(kButtonNodeId);
    root->setContentSize({rootW, rootH});
    root->setAnchorPoint({0.5f, 0.5f});

    auto* chip = paimon::ui::makeInset({34.f, 15.f}, 170, {10, 12, 18});
    chip->setPosition({rootW * 0.5f - 17.f, 0.f});
    root->addChild(chip, 0);

    auto* label = CCLabelBMFont::create("OBS", "goldFont.fnt");
    label->setScale(0.30f);
    label->setAnchorPoint({0.5f, 0.5f});
    label->setPosition({rootW * 0.5f, 7.5f});
    root->addChild(label, 1);

    circle->setPosition({rootW * 0.5f, rootH - ch * 0.5f});
    root->addChild(circle, 2);

    auto* menu = FloatingDragMenu::create(root);
    if (!menu) {
        root->removeFromParent();
        return nullptr;
    }
    menu->setID(kButtonMenuId);
    menu->setPosition({0.f, 0.f});
    menu->setTouchPriority(kButtonTouchPriority);
    root->addChild(menu, 3);

    auto* hitArea = CCNode::create();
    hitArea->setContentSize({rootW, rootH});
    auto* item = CCMenuItemExt::createSpriteExtra(hitArea, [](CCMenuItemSpriteExtra*) {
        if (paimon::isRuntimeShuttingDown()) return;
        Loader::get()->queueInMainThread([]() {
            if (paimon::isRuntimeShuttingDown()) return;
            ObsStudioPopup::toggle(ObsStudioPopup::Tab::Control);
        });
    });
    if (!item) {
        root->removeFromParent();
        return nullptr;
    }
    item->setPosition({rootW * 0.5f, rootH * 0.5f});
    menu->addChild(item);

    WeakRef<CCNode> weakRoot = root;
    menu->setOnMoved([weakRoot]() {
        if (auto rootRef = weakRoot.lock()) {
            auto& state = buttonState();
            state.dragging = true;
            storeNormalizedPosition(state, rootRef, false);
        }
    });
    menu->setOnFinished([weakRoot]() {
        if (auto rootRef = weakRoot.lock()) {
            auto& state = buttonState();
            state.dragging = false;
            storeNormalizedPosition(state, rootRef, true);
        }
    });

    overlay->addChild(root, kButtonZOrder);
    st.root = root;
    st.menu = menu;

    WeakRef<CCMenu> weakMenu = menu;
    Loader::get()->queueInMainThread([weakMenu]() {
        if (auto menuRef = weakMenu.lock(); menuRef && menuRef->getParent()) {
            menuRef->setHandlerPriority(kButtonTouchPriority);
        }
    });
    return root;
}

} // namespace

void ObsAndroidFloatingButton::update(bool active) {
    if (paimon::isRuntimeShuttingDown()) {
        shutdown();
        return;
    }

    auto& st = buttonState();
    if (!active) {
        if (st.active || st.root.get()) shutdown();
        return;
    }

    auto* root = ensureButtonNode();
    if (!root) return;
    auto* director = CCDirector::get();
    if (!director) return;

    loadSavedPosition(st);
    CCSize const win = director->getWinSize();
    CCSize const sz = root->getContentSize();
    float const halfW = sz.width * 0.5f;
    float const halfH = sz.height * 0.5f;
    if (!st.dragging && win.width > 0.f && win.height > 0.f) {
        float const minX = std::min(halfW + kButtonMargin, win.width * 0.5f);
        float const maxX = std::max(minX, win.width - halfW - kButtonMargin);
        float const minY = std::min(halfH + kButtonMargin, win.height * 0.5f);
        float const maxY = std::max(minY, win.height - halfH - kButtonMargin);
        float const defaultX = win.width - halfW - kButtonMargin;
        float const defaultY = win.height * 0.5f;
        float const x = std::clamp(
            st.fracX >= 0.0 ? static_cast<float>(st.fracX * win.width) : defaultX, minX, maxX);
        float const y = std::clamp(
            st.fracY >= 0.0 ? static_cast<float>(st.fracY * win.height) : defaultY, minY, maxY);
        root->setPosition({x, y});
        st.fracX = std::clamp<double>(x / win.width, 0.0, 1.0);
        st.fracY = std::clamp<double>(y / win.height, 0.0, 1.0);
    }

    root->setVisible(true);
    if (auto* menu = st.menu.get()) {
        menu->setVisible(true);
        menu->setEnabled(true);
    }
    st.active = true;
}

void ObsAndroidFloatingButton::shutdown() {
    auto& st = buttonState();
    if (auto* root = st.root.get()) {
        root->removeFromParent();
    }
    st.root = nullptr;
    st.menu = nullptr;
    st.active = false;
    st.dragging = false;
}

} // namespace paimon::obs

#endif
