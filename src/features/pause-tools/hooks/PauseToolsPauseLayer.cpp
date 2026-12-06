// one sidebar button for every Paimbnails pause tool; it opens PauseToolsPopup.

#include <Geode/modify/PauseLayer.hpp>
#include "../../../framework/HookConventions.hpp"
#include "../../../utils/PauseMenuNodes.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../PauseTools.hpp"
#include "../ui/PauseToolsPopup.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>

using namespace geode::prelude;

namespace {
CCSprite* createToolsButtonSprite() {
    CCSprite* glyph = paimon::SpriteHelper::safeCreate("paim_pause_tools.png"_spr);
    if (!glyph) glyph = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn_001.png");
    if (!glyph) return nullptr;
    return CircleButtonSprite::create(glyph, CircleBaseColor::DarkPurple, CircleBaseSize::Medium);
}
} // namespace

class $modify(PaimonPauseToolsPauseLayer, PauseLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "PauseLayer::customSetup");
    }

    $override
    void customSetup() {
        PauseLayer::customSetup();

        if (this->getChildByIDRecursive("paimbnails-tools-button"_spr)) return;
        if (paimon::pause_tools::availableTools().empty()) return;

        auto* menu = paimon::findPauseButtonMenu(this, "left-button-menu");
        if (!menu) menu = paimon::findPauseButtonMenu(this, "right-button-menu");
        if (!menu) {
            log::warn("[PauseTools] No suitable menu found in PauseLayer");
            return;
        }

        auto* sprite = createToolsButtonSprite();
        if (!sprite) return;
        // same size the progress bar button used, so the sidebar keeps its rhythm.
        constexpr float kTargetSize = 36.f;
        float const extent = std::max(sprite->getContentSize().width, sprite->getContentSize().height);
        if (extent > 0.f) sprite->setScale(kTargetSize / extent);
        auto* button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(PaimonPauseToolsPauseLayer::onPaimbnailsTools));
        if (!button) return;
        button->setID("paimbnails-tools-button"_spr);
        menu->addChild(button);
        menu->updateLayout();
    }

    void onPaimbnailsTools(CCObject*) {
        if (auto* popup = PauseToolsPopup::create()) popup->show();
    }
};
