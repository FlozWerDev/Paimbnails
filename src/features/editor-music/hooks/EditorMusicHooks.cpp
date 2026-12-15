// Editor entry points for Editor Music: Ctrl+M keybind, EditorUI toolbar button,
// EditorPauseLayer button, playtest suspend/resume bridge, and auto-play on enter.

#include <Geode/Geode.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../framework/HookConventions.hpp"
#include "../../../utils/MainThread.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../editor-suite/EditorAssets.hpp"
#include "../../editor-suite/EditorHelpers.hpp"
#include "../../menu-music/services/MenuMusicLibrary.hpp"
#include "../services/EditorMusicPlayer.hpp"
#include "../ui/EditorMusicPanel.hpp"
#include "../ui/EditorMusicPickerPopup.hpp"

using namespace geode::prelude;

namespace {

bool editorMusicEnabled() {
    return paimon::modules::isEnabled("paimbnails.editormusic.editor");
}

void ensureAndTogglePanel() {
    if (!editorMusicEnabled()) return;
    auto* editor = LevelEditorLayer::get();
    if (!editor) return;

    auto* panel = paimon::editormusic::EditorMusicPanel::get();
    if (!panel) {
        panel = paimon::editormusic::EditorMusicPanel::create(editor);
        if (panel) editor->addChild(panel, 9000);
    }
    if (panel) panel->toggleOpen();
}

void openMusicMenu() {
    if (!editorMusicEnabled()) return;
    auto* scene = CCDirector::get()->getRunningScene();
    if (scene && scene->getChildByID("editor-music-picker"_spr)) return;
    if (auto* popup = paimon::editormusic::EditorMusicPickerPopup::create(0)) {
        popup->show();
    }
}

// songStateChanged walks every music delegate. an EditorUI kept alive by that
// list after the editor closes still has m_editorLayer set, and vanilla
// updatePlaybackBtn reads it with no null check (LevelEditorLayer+0x89c).
bool editorUiIsCurrent(EditorUI* ui) {
    if (!ui) return false;
    auto* live = LevelEditorLayer::get();
    return live && live->isRunning() && live->getParent() &&
        ui->m_editorLayer == live && live->m_editorUI == ui &&
        paimon::isDirectChildOf(live, ui);
}

} // namespace

class $modify(PaimonEditorMusicLayer, LevelEditorLayer) {
    $override
    bool init(GJGameLevel* level, bool noUI) {
        if (!LevelEditorLayer::init(level, noUI)) return false;
        if (noUI || !editorMusicEnabled()) return true;

        paimon::menumusic::MenuMusicLibrary::get().load();
        paimon::menumusic::MenuMusicLibrary::get().syncDownloadedSongsAsync();

        auto& player = paimon::editormusic::EditorMusicPlayer::get();
        player.refreshQueue();

        if (auto* panel = paimon::editormusic::EditorMusicPanel::create(this)) {
            this->addChild(panel, 9000);
        }

        if (player.autoPlayOnEnter()) {
            if (!player.trackId().empty()) player.play(player.trackId());
            else player.playNext();
        }
        return true;
    }

    // Asymmetric on purpose: suspend before the engine takes the channel, resume after it gives it back.
    $override
    void onPlaytest() {
        if (!paimon::isRuntimeShuttingDown()) {
            paimon::editormusic::EditorMusicPlayer::get().suspend();
        }
        LevelEditorLayer::onPlaytest();
    }

    $override
    void onStopPlaytest() {
        LevelEditorLayer::onStopPlaytest();
        if (!paimon::isRuntimeShuttingDown()) {
            paimon::editormusic::syncEditorMusicSuspend(this);
        }
    }
};

class $modify(PaimonEditorMusicUI, EditorUI) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "EditorUI::init");
    }

    $override
    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;
        if (!editorMusicEnabled()) return true;

        auto* button = paimon::editor::assets::squareButton(
            "paim_editor_music.png",
            {"GJ_musicOnBtn_001.png", "GJ_playMusicBtn_001.png", "GJ_optionsBtn_001.png"},
            0.85f,
            EditorBaseColor::Aqua,
            [] { ensureAndTogglePanel(); },
            paimon::editor::toolbarToggleSize(this)
        );
        if (!button) return true;
        button->setID("editor-music-button"_spr);

        paimon::editor::addToolbarButton(
            this,
            button,
            "editor-music-toolbar-menu"_spr,
            {28.f, CCDirector::get()->getWinSize().height - 200.f}
        );
        return true;
    }

    $override
    void onPlayback(CCObject* sender) {
        if (paimon::isRuntimeShuttingDown() || !editorUiIsCurrent(this)) return;
        // Suspend before vanilla playback starts the level track so they never overlap.
        if (!paimon::editormusic::isEditorVanillaAudioActive(m_editorLayer)) {
            paimon::editormusic::EditorMusicPlayer::get().suspend();
        }
        EditorUI::onPlayback(sender);
        if (editorUiIsCurrent(this)) {
            paimon::editormusic::syncEditorMusicSuspend(m_editorLayer);
        }
    }

    $override
    void updatePlaybackBtn() {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!paimon::isMainThread()) {
            // FMOD channel-end callbacks can reach MusicDownloadManager::songStateChanged
            // -> EditorUI::updatePlaybackBtn from the FMOD audio thread. Never touch
            // Cocos2d nodes or EditorMusicPlayer off the main thread.
            Loader::get()->queueInMainThread([] {
                if (paimon::isRuntimeShuttingDown()) return;
                auto* live = LevelEditorLayer::get();
                if (!live || !editorUiIsCurrent(live->m_editorUI) || !live->m_editorUI->m_playbackBtn) return;
                live->m_editorUI->updatePlaybackBtn();
            });
            return;
        }
        // FMOD channel stop during PlayLayer::resetLevelFromStart notifies this
        // while the stored editor is already gone. vanilla then reads
        // [m_editorLayer+0x89c] and access-violates.
        if (!editorUiIsCurrent(this) || !m_playbackBtn) return;
        EditorUI::updatePlaybackBtn();
        if (editorUiIsCurrent(this)) {
            paimon::editormusic::syncEditorMusicSuspend(m_editorLayer);
        }
    }

    $override
    void showUI(bool show) {
        EditorUI::showUI(show);
        if (auto* panel = paimon::editormusic::EditorMusicPanel::get()) {
            panel->applyVisibilityImmediate();
        }
    }
};

class $modify(PaimonEditorMusicPauseLayer, EditorPauseLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "EditorPauseLayer::init");
    }

    $override
    bool init(LevelEditorLayer* editor) {
        if (!EditorPauseLayer::init(editor)) return false;
        if (!editorMusicEnabled()) return true;

        paimon::editor::addPauseSideButton(
            this,
            "editor-music-pause-btn"_spr,
            "Music",
            "paim_editor_music.png",
            { "GJ_musicOnBtn_001.png", "GJ_playMusicBtn_001.png", "GJ_optionsBtn_001.png" },
            [] { openMusicMenu(); }
        );
        return true;
    }
};

$execute {
    KeybindSettingPressedEventV3(Mod::get(), "editor-music-keybind").listen(
        +[](Keybind const&, bool down, bool repeat, double) {
            if (!down || repeat) return;
            if (!editorMusicEnabled()) return;
            if (!LevelEditorLayer::get()) return;
            if (paimon::editor::focusedTextInput()) return;
            ensureAndTogglePanel();
        }
    ).leak();
}
