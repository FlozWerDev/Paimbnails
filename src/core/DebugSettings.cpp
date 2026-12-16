#include <Geode/Geode.hpp>
#include <Geode/loader/SettingV3.hpp>
#include "../utils/Debug.hpp"
#include "../utils/MainThread.hpp"
#include "../features/logger-mode/LoggerModeService.hpp"
#include "../framework/HookConventions.hpp"
#include "Settings.hpp"

using namespace geode::prelude;

$execute {
    bool initial = paimon::settings::general::enableDebugLogs();
    Mod::get()->setLoggingEnabled(true);
    Mod::get()->setLogLevel(initial ? Severity::Debug : Severity::Warning);
    PaimonDebug::setEnabled(initial);

    geode::listenForSettingChanges<bool>("enable-debug-logs", +[](bool value) {
        Mod::get()->setLoggingEnabled(true);
        Mod::get()->setLogLevel(value ? Severity::Debug : Severity::Warning);
        PaimonDebug::setEnabled(value);
        paimon::logger::LoggerModeService::get().onDebugSettingChanged(value);
        if (value && paimon::isMainThread()) paimon::hooks::logRegisteredHooks();
    });
}
