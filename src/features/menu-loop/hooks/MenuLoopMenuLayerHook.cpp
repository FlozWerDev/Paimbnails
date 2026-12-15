#include <Geode/modify/MenuLayer.hpp>
#include "../../../framework/HookConventions.hpp"
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/modify/GameManager.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <chrono>
#include "../services/MenuLoopManager.hpp"
#include "../../../utils/LocalAssetStore.hpp"
#include "../../menu-music/services/MenuMusicLibrary.hpp"

using namespace geode::prelude;
using namespace paimon::menuloop;

namespace {
    bool s_shownWarning = false;
}

// hook gamemanager: hook getmenumusicfile() to return the custom path rather than
// reimplementing playmenumusic(), so gd's channel-0 load/resume logic is reused.
class $modify(PaimonMenuLoopGameManager, GameManager) {
    $override
    std::string getMenuMusicFile() {
        auto& sm = MenuLoopManager::get();
        const std::string& song = sm.getCurrentSong();
        if (song.empty() || song == "menuLoop.mp3") {
            return GameManager::getMenuMusicFile();
        }
        // cache existence by path with a 5s ttl to avoid blocking the main thread on every call.
        static std::string s_cachedPath;
        static bool s_cachedValid = false;
        static std::chrono::steady_clock::time_point s_cachedAt{};

        auto now = std::chrono::steady_clock::now();
        bool stale = std::chrono::duration_cast<std::chrono::seconds>(
            now - s_cachedAt).count() >= 5;
        if (s_cachedPath == song && !stale) {
            if (!s_cachedValid) return GameManager::getMenuMusicFile();
            return song;
        }

        std::error_code ec;
        bool exists = std::filesystem::is_regular_file(paimon::assets::pathFromUtf8(song), ec);
        s_cachedPath = song;
        s_cachedValid = exists;
        s_cachedAt = now;

        if (!exists) {
            return GameManager::getMenuMusicFile();
        }
        return song;
    }

    $override
    void fadeInMenuMusic() {
        GameManager::fadeInMenuMusic();
        auto& sm = MenuLoopManager::get();
        if (sm.isOriginalMenuLoop() || sm.isOverride()) {
            sm.setPauseSongPositionTracking(false);
            return;
        }
        auto* fmod = FMODAudioEngine::get();
        if (!sm.getShouldRestoreMenuLoopPoint() ||
            (fmod && fmod->getActiveMusic(0) == sm.getCurrentSong())) {
            sm.setPauseSongPositionTracking(false);
            return;
        }
        sm.restoreLastMenuLoopPosition();
    }

    $override
    void encodeDataTo(DS_Dictionary* dict) {
        MenuLoopManager::get().saveLastMenuLoop();
        // a clean library must not be rewritten on every GD save, including
        // the one the game fires while the first menu is still coming up.
        paimon::menumusic::MenuMusicLibrary::get().flushPendingSave();
        GameManager::encodeDataTo(dict);
    }
};

class $modify(PaimonMenuLoopMenuLayer, MenuLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "MenuLayer::init");
    }

    $override
    bool init() {
        if (!MenuLayer::init()) return false;

        auto& sm = MenuLoopManager::get();
        auto* loader = Loader::get();

        if (auto* geodify = loader->getLoadedMod("omgrod.geodify")) {
            sm.setGeodify(geodify->getSettingValue<bool>("menu-loop"));
        }
        if (auto* colonStartTime = loader->getLoadedMod("colon.menu_loop_start_time")) {
            sm.setColonMenuLoopStartTime(colonStartTime);
        }

        // conflict warning — queue so it survives menulayer init / transitions
        if (!s_shownWarning && sm.getVibecodedVentilla() && loader->isModLoaded("joseii.ventilla")) {
            auto popup = PopupManager::get().alert(
                "Uh oh!",
                "<c_>Another mod overriding the menu loop is active!</c>\n"
                "<cy>Please check your loaded mods.</c>",
                "I Understand",
                nullptr,
                420.f
            );
            popup.setPriority(true);
            popup.showQueue();
            s_shownWarning = true;
        }

        return true;
    }
};
