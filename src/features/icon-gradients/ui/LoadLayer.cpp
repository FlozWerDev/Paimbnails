#include "LoadLayer.hpp"
#include "GradientLayer.hpp"
#include "../GradientUtils.hpp"
#include <chrono>

using namespace geode::prelude;
using namespace paimon::icon_gradients;

LoadLayer* LoadLayer::create(GradientLayer* layer) {
    auto ret = new LoadLayer();

    ret->m_layer.reset(layer);

    if (!ret->init()) {
        delete ret;
        return nullptr;
    }

    ret->autorelease();
    return ret;
}

void LoadLayer::updateGradient(float) {
    if (m_updatedIndex >= m_toggles.size()) {
        unscheduleAllSelectors();
        return;
    }

    auto const started = std::chrono::steady_clock::now();
    for (int i = 0; i < 4; i++) {
        if (m_updatedIndex >= m_toggles.size()) {
            unscheduleAllSelectors();
            return;
        }

        ColorToggle* toggle = m_toggles[m_updatedIndex++];

        // single lookup instead of contains() + at().
        auto it = m_toggleGradients.find(toggle);
        if (it != m_toggleGradients.end())
            toggle->applyGradient(it->second, false, false);
        if (std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(2)) break;
    }
}

void LoadLayer::onSelect(CCObject* sender) {
    auto toggle = static_cast<ColorToggle*>(sender);

    if (toggle == m_selected) return;

    if (m_selected) m_selected->setSelected(false);

    m_selected = toggle;
    m_selected->setSelected(true);
}

void LoadLayer::onLoad(CCObject*) {
    auto it = m_toggleGradients.find(m_selected);

    if (it != m_toggleGradients.end() && m_selected) {
        if (auto layerRef = m_layer.lock(); layerRef && layerRef->getParent()) {
            static_cast<GradientLayer*>(layerRef.data())->load(it->second);
        }
    }

    onClose(nullptr);

    auto toast = Notification::create("Gradient Loaded", NotificationIcon::Success, 0.1f);
    toast->show();
}

void LoadLayer::onDelete(CCObject*) {
    auto it = m_toggleGradients.find(m_selected);

    if (it == m_toggleGradients.end()) return;

    GradientUtils::removeSavedGradient(it->second);

    ColorToggle* doomed = m_selected;
    auto const removed = std::find(m_toggles.begin(), m_toggles.end(), doomed);
    if (removed != m_toggles.end() && static_cast<std::size_t>(removed - m_toggles.begin()) < m_updatedIndex)
        --m_updatedIndex;
    m_toggleGradients.erase(doomed);
    doomed->getParent()->removeFromParent();
    m_scrollLayer->m_contentLayer->updateLayout();

    m_toggles.erase(std::remove(m_toggles.begin(), m_toggles.end(), doomed), m_toggles.end());
    m_selected = nullptr;

    if (!m_toggles.empty()) {
        onSelect(m_toggles.front());
        return;
    }

    onClose(nullptr);

    auto layerRef = m_layer.lock();
    if (!layerRef || !layerRef->getParent()) return;
    auto fresh = create(static_cast<GradientLayer*>(layerRef.data()));
    if (!fresh) return;
    fresh->m_noElasticity = true;

    fresh->show();
}

// bottom-bar action button, dimmed when there is nothing to load.
CCMenuItemSpriteExtra* LoadLayer::makeActionButton(const char* label, SEL_MenuHandler callback, const CCPoint& pos, bool usable, const char* texture) {
    auto sprite = ButtonSprite::create(label, "goldFont.fnt", texture, 0.8f);
    sprite->setScale(0.55f);
    sprite->setCascadeOpacityEnabled(true);
    sprite->setOpacity(usable ? 255 : 120);

    auto button = CCMenuItemSpriteExtra::create(sprite, this, callback);
    button->setPosition(pos);
    button->setCascadeOpacityEnabled(true);
    button->setEnabled(usable);

    m_buttonMenu->addChild(button);
    return button;
}

bool LoadLayer::init() {
    if (!PaimonPopup::init(246, 233)) return false;

    std::vector<GradientConfig> gradients = GradientUtils::getSavedGradients();
    bool usable = !gradients.empty();

    setTitle("Load Gradient");
    addInfoButton("Load Gradient",
        "Tap a saved gradient to select it, then press <cg>Load</c> to apply it to your "
        "icon. <cr>Delete</c> removes the selected gradient for good.");

    auto bg = NineSlice::create("square02b_001.png");
    bg->setColor({0, 0, 0});
    bg->setOpacity(49);
    bg->setContentSize({204, 159});

    auto border = Border::create(bg, {0, 0, 0, 0}, {204, 159}, {0, 0});
    border->setPosition(m_size / 2.f + ccp(0, 1.5f) - bg->getContentSize() / 2.f);

    m_mainLayer->addChild(border);

    makeActionButton("Load", menu_selector(LoadLayer::onLoad), {161, 21}, usable);
    makeActionButton("Delete", menu_selector(LoadLayer::onDelete), {85, 21}, usable, "GJ_button_06.png");

    auto lbl = CCLabelBMFont::create("No Gradients", "bigFont.fnt");
    lbl->setPosition(border->getPosition() + bg->getContentSize() / 2.f);
    lbl->setScale(0.6f);
    lbl->setOpacity(usable ? 0 : 140);

    m_mainLayer->addChild(lbl);

    m_scrollLayer = ScrollLayer::create({204, 159, 204, 159}, true, true);
    if (m_scrollLayer) m_scrollLayer->setAnchorPoint({0.f, 0.f});
    m_scrollLayer->setPosition(border->getPosition());

    auto rows = RowLayout::create();
    rows->setGrowCrossAxis(true);
    rows->setAxisAlignment(AxisAlignment::Start);
    rows->setGap(1.1f);
    m_scrollLayer->m_contentLayer->setLayout(rows);

    m_mainLayer->addChild(m_scrollLayer);

    CCSize size = {30, 30};
    float scale = 1.1f;

    // paint after showing the popup; no synchronous batch of shader previews.
    auto* gradientLayer = static_cast<GradientLayer*>(m_layer.get());
    for (auto const& gradient : gradients) {
        auto toggle = ColorToggle::create(this, menu_selector(LoadLayer::onSelect), ColorType::Main, gradientLayer, false, scale, false);
        toggle->setPosition(size * scale * 0.5f);

        auto container = CCMenu::create();
        container->addChild(toggle);
        container->setContentSize(size * scale);

        m_scrollLayer->m_contentLayer->addChild(container);

        if (m_selected == nullptr) {
            toggle->setSelected(true);
            m_selected = toggle;
        }

        m_toggles.emplace_back(toggle);
        m_toggleGradients[toggle] = gradient;
    }

    m_scrollLayer->m_contentLayer->updateLayout();
    m_scrollLayer->moveToTop();

    if (usable) {
        Scrollbar* scrollbar = Scrollbar::create(m_scrollLayer);
        scrollbar->setPosition({233, m_size.height / 2.f});
        scrollbar->setVisible(usable);

        m_mainLayer->addChild(scrollbar);
    }

    if (usable)
        schedule(schedule_selector(LoadLayer::updateGradient), 0, kCCRepeatForever, 0);

    return true;
}
