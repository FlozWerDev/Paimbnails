#include "utils/MainThread.hpp"
#include "utils/Debug.hpp"
#include "framework/HookConventions.hpp"
#include "video/VideoPlayer.hpp"

$on_mod(Loaded) {
    paimon::captureMainThread();
    paimon::video::VideoPlayer::bindMainThreadId();
    if (PaimonDebug::isEnabled()) paimon::hooks::logRegisteredHooks();
}
