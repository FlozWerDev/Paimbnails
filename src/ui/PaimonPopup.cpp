#include "PaimonPopup.hpp"
#include "PaimonUI.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "../utils/DynamicPopupRegistry.hpp"
#include "../utils/GeodeTextInputSafe.hpp"
#include "../utils/UnicodeLabel.hpp"
#include <algorithm>

using namespace cocos2d;
using namespace geode::prelude;

bool PaimonPopup::init(float width, float height, char const* bg, CCRect bgRect) {
    if (!bg || bg[0] == '\0') bg = "GJ_square01.png";
    if (!Popup::init(width, height, bg, bgRect)) return false;
    // popup adds the window at z 0; content insets use negative z and must stay above it.
    m_mainLayer->reorderChild(m_bgSprite, -10);
    paimon::markDynamicPopup(this);
    m_noElasticity = true;
    return true;
}

bool PaimonPopup::init(CCSize size, char const* bg, CCRect bgRect) {
    return init(size.width, size.height, bg, bgRect);
}

namespace {
std::string uppercaseSpanishForGoldFont(std::string_view input) {
    std::string out(input);
    static constexpr std::pair<std::string_view, std::string_view> kPairs[] = {
        {"\xC3\xB1", "\xC3\x91"}, // ñ -> Ñ
        {"\xC3\xA1", "\xC3\x81"}, // á -> Á
        {"\xC3\xA9", "\xC3\x89"}, // é -> É
        {"\xC3\xAD", "\xC3\x8D"}, // í -> Í
        {"\xC3\xB3", "\xC3\x93"}, // ó -> Ó
        {"\xC3\xBA", "\xC3\x9A"}, // ú -> Ú
        {"\xC3\xBC", "\xC3\x9C"}, // ü -> Ü
    };
    for (auto const& [lower, upper] : kPairs) {
        std::size_t pos = 0;
        while ((pos = out.find(lower, pos)) != std::string::npos) {
            out.replace(pos, lower.size(), upper);
            pos += upper.size();
        }
    }
    return out;
}
} // namespace

void PaimonPopup::setTitle(ZStringView title, char const*, float scale, float offset) {
    scale = std::min(scale, 0.75f);
    std::string formatted = uppercaseSpanishForGoldFont(title);
    Popup::setTitle(formatted, "goldFont.fnt", scale, offset);
    if (m_title) {
        paimon::ui::enableUnicodeGlyphs(m_title, "goldFont.fnt");
        m_title->setLimitLabelWidth(std::max(1.f, m_size.width - 70.f), scale, 0.2f);
    }
}

CCMenuItemSpriteExtra* PaimonPopup::addInfoButton(std::string const& title, std::string const& body,
    Anchor anchor, CCPoint offset) {
    auto* button = paimon::ui::makeInfoButton(title, body, 0.6f);
    if (!button) return nullptr;
    button->setID("info-button"_spr);
    m_buttonMenu->addChildAtPosition(button, anchor, offset);
    return button;
}

void PaimonPopup::addCorners(SideArtStyle style, float scale, bool top) {
    paimon::ui::addCorners(m_mainLayer, m_size, style, scale, top);
}

void PaimonPopup::show() {
    if (!getParent() && m_mainLayer) {
        auto const win = CCDirector::get()->getWinSize();
        auto const size = m_mainLayer->getScaledContentSize();
        float const fit = std::min({1.f, (win.width - 28.f) / std::max(1.f, size.width),
            (win.height - 28.f) / std::max(1.f, size.height)});
        m_mainLayer->setScaleX(m_mainLayer->getScaleX() * fit);
        m_mainLayer->setScaleY(m_mainLayer->getScaleY() * fit);
    }
    FLAlertLayer::show();
}

void PaimonPopup::cleanup() {
    if (auto* td = CCTouchDispatcher::get()) {
        td->unregisterForcePrio(this);
    }
    paimon::ui::detachGeodeTextInputsRecursive(this);
    Popup::cleanup();
    if (!m_cleanedUp && !paimon::isRuntimeShuttingDown()) {
        m_cleanedUp = true;
        // Break Geode WeakRefPool cycles (child button lambdas capturing WeakRef<Popup>)
        // on the next tick so the popup's destructor runs without tearing down an active callback.
        geode::Ref<PaimonPopup> self = this;
        geode::Loader::get()->queueInMainThread([self]() {
            if (paimon::isRuntimeShuttingDown()) return;
            if (self && !self->getParent()) {
                paimon::ui::detachGeodeTextInputsRecursive(self.data());
                self->removeAllChildrenWithCleanup(true);
            }
        });
    }
}
