#include "PauseToolsPopup.hpp"
#include "../PauseTools.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <algorithm>

using namespace geode::prelude;

namespace {
constexpr float kCellW = 74.f;
constexpr float kIconSize = 38.f;
constexpr float kPopupH = 136.f;
constexpr float kMinPopupW = 220.f;
} // namespace

PauseToolsPopup* PauseToolsPopup::create() {
    auto* ret = new PauseToolsPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool PauseToolsPopup::init() {
    auto const tools = paimon::pause_tools::availableTools();
    float const width = std::max(kMinPopupW, 40.f + kCellW * static_cast<float>(tools.size()));
    if (!PaimonPopup::init(width, kPopupH)) return false;
    this->setTitle("Paimbnails");

    bool const spanish = Localization::get().getLanguage() == Localization::Language::SPANISH;
    auto const content = m_mainLayer->getContentSize();

    auto* menu = paimon::ui::makeZeroMenu("pause-tools-menu"_spr);
    m_mainLayer->addChild(menu);

    float const rowW = kCellW * static_cast<float>(tools.size());
    float x = (content.width - rowW) / 2.f + kCellW / 2.f;
    float const iconY = content.height / 2.f - 2.f;
    for (auto const* tool : tools) {
        auto* icon = tool->makeIcon();
        if (!icon) continue;
        float const extent = std::max(icon->getContentSize().width, icon->getContentSize().height);
        if (extent > 0.f) icon->setScale(kIconSize / extent);

        auto open = tool->open;
        WeakRef<PauseToolsPopup> self = this;
        auto* button = CCMenuItemExt::createSpriteExtra(icon, [self, open](CCMenuItemSpriteExtra*) {
            // close first so the tool's own popup is the only one left on the pause menu.
            if (auto popup = self.lock()) popup->onClose(nullptr);
            if (open) open();
        });
        button->setID(fmt::format("tool-{}", tool->id));
        button->setPosition({x, iconY});
        menu->addChild(button);

        auto* caption = paimon::ui::makeLabel(spanish ? tool->spanish : tool->english, kCellW - 6.f, 0.32f);
        caption->setPosition({x, iconY - kIconSize / 2.f - 10.f});
        m_mainLayer->addChild(caption);
        x += kCellW;
    }
    return true;
}
