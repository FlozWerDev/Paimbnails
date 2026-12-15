#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../framework/HookConventions.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../editor-suite/EditorAssets.hpp"
#include "../../editor-suite/EditorHelpers.hpp"
#include "../services/PhysicsWorkspace.hpp"
#include "../ui/PhysicsPopup.hpp"

#include <Geode/Geode.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <fmt/format.h>

using namespace geode::prelude;

namespace {

bool enabled() {
    return paimon::modules::isEnabled("paimbnails.physics.editor");
}

void openLab() {
    if (!enabled()) return;
    auto* editor = LevelEditorLayer::get();
    auto* ui = editor ? editor->m_editorUI : nullptr;
    if (!ui) return;
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene || scene->getChildByID("physics-lab-popup"_spr)) return;

    auto& workspace = paimon::editorphysics::PhysicsWorkspace::get();
    workspace.bind(ui);
    if (workspace.hasPendingCapture()) {
        auto result = workspace.consumePending(ui);
        if (result.isErr()) {
            PaimonNotify::show(result.unwrapErr(), NotificationIcon::Error, 4.f);
        } else {
            using paimon::loc::tx;
            auto const report = result.unwrap();
            PaimonNotify::show(
                fmt::format(
                    fmt::runtime(tx(
                        "Cuerpo capturado: {} objeto{}{}.",
                        "Body captured: {} object{}{}."
                    )),
                    report.objects,
                    report.objects == 1 ? "" : "s",
                    report.group > 0
                        ? fmt::format(fmt::runtime(tx(", grupo {}", ", group {}")), report.group)
                        : tx(", grupo automatico", ", automatic group")
                ),
                NotificationIcon::Success
            );
        }
    }

    if (auto* popup = paimon::editorphysics::PhysicsPopup::create()) popup->show();
}

} // namespace

class $modify(PaimonPhysicsEditorUI, EditorUI) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "EditorUI::init");
    }

    $override
    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;
        if (!enabled()) return true;

        auto* button = paimon::editor::assets::squareButton(
            "paim_physics.png",
            {"GJ_gravityBtn_001.png", "GJ_moveBtn_001.png", "GJ_optionsBtn_001.png"},
            0.9f,
            EditorBaseColor::Green,
            [] { openLab(); },
            paimon::editor::toolbarToggleSize(this)
        );
        if (!button) return true;
        button->setID("physics-lab-button"_spr);

        paimon::editor::addToolbarButton(
            this,
            button,
            "physics-lab-menu"_spr,
            {28.f, CCDirector::get()->getWinSize().height - 164.f}
        );
        return true;
    }
};

$execute {
    KeybindSettingPressedEventV3(Mod::get(), "editor-physics-keybind").listen(
        +[](Keybind const&, bool down, bool repeat, double) {
            if (!down || repeat || !enabled() || !LevelEditorLayer::get()) return;
            if (paimon::editor::focusedTextInput()) return;
            openLab();
        }
    ).leak();
}
