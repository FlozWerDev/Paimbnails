#include "../StatusDock.hpp"

#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../framework/HookConventions.hpp"

#include <Geode/modify/MenuLayer.hpp>

using namespace geode::prelude;

class $modify(PaimonStatusDockLayer, MenuLayer) {
    static void onModify(auto& self) {
        paimon::hooks::veryLatePost(self, "MenuLayer::init");
    }

    $override
    bool init() {
        if (!MenuLayer::init()) return false;
        if (!paimon::modules::isEnabled("paimbnails.statusdock.menu")) return true;
        if (this->getChildByID("paimon-status-dock"_spr)) return true;

        auto* dock = paimon::statusdock::createDock();
        if (!dock) return true;
        this->addChild(dock, 280);
        paimon::statusdock::relayoutDock(dock);

        this->addOnEnterCallback([this] {
            if (auto* node = this->getChildByID("paimon-status-dock"_spr)) {
                paimon::statusdock::relayoutDock(node);
            }
            return true;
        });
        return true;
    }
};
