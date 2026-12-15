// texture studio button on menulayer's bottom-menu; runs after geode.node-ids so the id exists.

#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>

#include "../ui/TextureStudioLayer.hpp"
#include "../services/LiveSlotRuntime.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../framework/HookConventions.hpp"

using namespace geode::prelude;

namespace {

constexpr auto kButtonID = "texture-studio-btn"_spr;

bool textureStudioEnabled() {
    return Mod::get()->getSettingValue<bool>("texture-studio-enabled");
}

}  // anonymous namespace

class $modify(PaimonTextureStudioMenuHook, MenuLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "MenuLayer::init");
    }

    bool init() {
        if (!MenuLayer::init()) return false;
        // restoring a slot walks its folder and, when one is live, every UI
        // sheet. that used to freeze the loading screen inside this init.
        this->scheduleOnce(schedule_selector(PaimonTextureStudioMenuHook::deferredLiveSlot), 0.05f);

        if (!textureStudioEnabled()) return true;

        auto* menu = this->getChildByID("bottom-menu");
        if (!menu) {
            menu = this->getChildByType<CCMenu>(0);
        }
        if (!menu) return true;

        if (menu->getChildByID(kButtonID)) return true;

        char const* iconName = "GJ_paintBtn_001.png";
        if (!CCSpriteFrameCache::sharedSpriteFrameCache()->spriteFrameByName(iconName)) {
            iconName = "GJ_optionsBtn_001.png";
        }
        auto* base = CircleButtonSprite::createWithSpriteFrameName(
            iconName, 1.0f, CircleBaseColor::Pink, CircleBaseSize::Medium);
        if (!base) return true;

        auto* btn = CCMenuItemExt::createSpriteExtra(base,
            [](CCMenuItemSpriteExtra*) {
                paimon::texture_studio::TextureStudioLayer::open();
            });
        btn->setID(kButtonID);

        menu->addChild(btn);
        menu->updateLayout();
        return true;
    }

    void deferredLiveSlot(float) {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!textureStudioEnabled()) return;
        paimon::texture_studio::LiveSlotRuntime::get().start();
    }
};
