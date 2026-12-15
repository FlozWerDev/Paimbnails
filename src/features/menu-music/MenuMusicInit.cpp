#include "services/MenuMusicLibrary.hpp"
#include "services/MenuMusicEffects.hpp"
#include "../../core/RuntimeLifecycle.hpp"
#include "../../utils/MainThreadDelay.hpp"

#include <Geode/Geode.hpp>

using namespace geode::prelude;
using namespace paimon::menumusic;

$on_mod(Loaded) {
    MenuMusicLibrary::get().load();
    MenuMusicLibrary::get().syncDownloadedSongsAsync();
    MenuMusicEffects::get().loadConfig();
    log::info("[MenuMusic] ready - {} tracks, {} playlists",
        MenuMusicLibrary::get().tracks().size(),
        MenuMusicLibrary::get().playlists().size());
}

$on_game(Loaded) {
    MenuMusicLibrary::get().syncDownloadedSongsAsync();
    paimon::scheduleMainThreadDelay(2.f, [] {
        if (paimon::isRuntimeShuttingDown()) return;
        MenuMusicLibrary::get().syncDownloadedSongsAsync();
    });
}
