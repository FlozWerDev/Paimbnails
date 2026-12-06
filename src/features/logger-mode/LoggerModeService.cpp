#include "LoggerModeService.hpp"

#include "LoggerOverlay.hpp"
#include "../../core/BanGate.hpp"
#include "../../core/RuntimeLifecycle.hpp"
#include "../../core/Settings.hpp"
#include "../../framework/HookConventions.hpp"
#include "../../utils/Debug.hpp"
#include "../../utils/ExtendedKeybind.hpp"
#include "../../utils/MainThread.hpp"

#include <Geode/utils/Keyboard.hpp>
#include <algorithm>
#include <chrono>
#include <ctime>

#ifdef GEODE_IS_WINDOWS
    #include <windows.h>
#endif

using namespace geode::prelude;

namespace paimon::logger {

namespace {

constexpr size_t kMaxBufferEntries = 1500;
constexpr size_t kMaxEntryMsgChars = 1200;

std::string formatLocalHms(asp::SystemTime const& time) {
    std::time_t raw = time.to_time_t();
    std::tm local{};
#ifdef GEODE_IS_WINDOWS
    if (localtime_s(&local, &raw) != 0) return "00:00:00";
#else
    if (!localtime_r(&raw, &local)) return "00:00:00";
#endif
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", local.tm_hour, local.tm_min, local.tm_sec);
    return std::string(buf);
}

char const* severityShort(Severity sev) {
    switch (sev.m_value) {
        case Severity::Trace:   return "TRC";
        case Severity::Debug:   return "DBG";
        case Severity::Info:    return "INF";
        case Severity::Warning: return "WRN";
        case Severity::Error:   return "ERR";
        default:                return "LOG";
    }
}

bool isPaimbnailsSource(geode::log::BorrowedLog const& log, Mod* selfMod) {
    if (selfMod && log.m_mod == selfMod) return true;
    if (selfMod) {
        auto const name = selfMod->getName();
        auto const id = selfMod->getID();
        if (log.m_source == name || log.m_source == id) return true;
    }
    return log.m_source.find("Paimbnails") != std::string_view::npos;
}

struct ChordState {
    bool pHeld = false;
    bool sHeld = false;
    bool fired = false;

    void reset() {
        pHeld = false;
        sHeld = false;
        fired = false;
    }
};

ChordState g_chord;

#ifdef GEODE_IS_WINDOWS
bool winKeyDown(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}
#endif

} // namespace

LoggerModeService& LoggerModeService::get() {
    static auto* instance = new LoggerModeService();
    return *instance;
}

void LoggerModeService::init() {
    if (m_initialized) return;
    m_initialized = true;

    geode::log::LogEvent().listen([](geode::log::BorrowedLog const& log) {
        LoggerModeService::get().recordLog(log);
        return false;
    }).leak();

    KeyboardInputEvent().listen([](KeyboardInputData& data) {
        if (LoggerModeService::get().m_shuttingDown.load(std::memory_order_acquire)) {
            return false;
        }
        if (paimon::ban::isBanned() || paimon::keybinds::isRecordingKeybind()) {
            g_chord.reset();
            return false;
        }

        bool const ctrlHeld = (data.modifiers.value & KeyboardModifier::Control) != 0;
        if (data.action == KeyboardInputData::Action::Release) {
            if (data.key == cocos2d::KEY_P) {
                g_chord.pHeld = false;
                g_chord.fired = false;
            } else if (data.key == cocos2d::KEY_S) {
                g_chord.sHeld = false;
                g_chord.fired = false;
            } else if (!ctrlHeld) {
                g_chord.reset();
            }
            return false;
        }

        if (!ctrlHeld) {
            g_chord.reset();
            return false;
        }

        if (data.action != KeyboardInputData::Action::Press) {
            return false;
        }

        if (data.key == cocos2d::KEY_P) {
            g_chord.pHeld = true;
#ifdef GEODE_IS_WINDOWS
            g_chord.sHeld = g_chord.sHeld && winKeyDown('S');
#endif
        } else if (data.key == cocos2d::KEY_S) {
            g_chord.sHeld = true;
#ifdef GEODE_IS_WINDOWS
            g_chord.pHeld = g_chord.pHeld && winKeyDown('P');
#endif
        } else {
            return false;
        }

        if (g_chord.pHeld && g_chord.sHeld && !g_chord.fired) {
            g_chord.fired = true;
            Loader::get()->queueInMainThread([] {
                LoggerModeService::get().toggle();
            });
            return true;
        }
        return false;
    }).leak();
}

void LoggerModeService::shutdown() {
    m_shuttingDown.store(true, std::memory_order_release);
    if (m_active.exchange(false, std::memory_order_acq_rel)) {
        if (auto* mod = Mod::get()) {
            mod->setLoggingEnabled(m_prevLoggingEnabled);
            mod->setLogLevel(m_prevLogLevel);
        }
        PaimonDebug::setEnabled(m_prevDebugEnabled);
    }
    LoggerOverlay::hide();
}

void LoggerModeService::recordLog(geode::log::BorrowedLog const& log) {
    if (m_shuttingDown.load(std::memory_order_acquire)) return;

    // Never call geode::log inside LogEvent to prevent infinite recursion.
    LogEntry entry;
    entry.timeStr = formatLocalHms(log.m_time);
    entry.severity = log.m_severity;
    entry.source = std::string(log.m_source);
    entry.thread = std::string(log.m_thread);
    entry.isPaimbnails = isPaimbnailsSource(log, Mod::get());

    auto raw = log.m_content;
    if (raw.size() > kMaxEntryMsgChars) {
        entry.message.assign(raw.data(), kMaxEntryMsgChars);
        entry.message.append("...");
    } else {
        entry.message.assign(raw.data(), raw.size());
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    uint64_t const seq = m_latestSeq.load(std::memory_order_relaxed) + 1;
    entry.seq = seq;
    m_entries.push_back(std::move(entry));
    while (m_entries.size() > kMaxBufferEntries) {
        m_entries.pop_front();
    }
    m_latestSeq.store(seq, std::memory_order_release);
}

void LoggerModeService::setActive(bool active) {
    if (m_shuttingDown.load(std::memory_order_acquire) || paimon::isRuntimeShuttingDown()) {
        return;
    }

    bool const prev = m_active.load(std::memory_order_acquire);
    if (active == prev) {
        if (active) LoggerOverlay::show();
        return;
    }

    auto* mod = Mod::get();
    if (active) {
        if (mod) {
            m_prevLoggingEnabled = mod->isLoggingEnabled();
            m_prevLogLevel = mod->getLogLevel();
            mod->setLoggingEnabled(true);
            mod->setLogLevel(Severity::Trace);
        }
        m_prevDebugEnabled = PaimonDebug::isEnabled();
        PaimonDebug::setEnabled(true);
        m_active.store(true, std::memory_order_release);

        geode::log::info("[LoggerMode] Activado (todos los logs de Paimbnails encendidos)");
        if (paimon::isMainThread() && !m_prevDebugEnabled) {
            paimon::hooks::logRegisteredHooks();
        }
        LoggerOverlay::show();
    } else {
        m_active.store(false, std::memory_order_release);
        bool const settingDebug = paimon::settings::general::enableDebugLogs();
        if (mod) {
            mod->setLoggingEnabled(m_prevLoggingEnabled || settingDebug);
            mod->setLogLevel(settingDebug ? Severity::Trace : m_prevLogLevel);
        }
        PaimonDebug::setEnabled(m_prevDebugEnabled || settingDebug);

        geode::log::info("[LoggerMode] Desactivado");
        LoggerOverlay::hide();
    }
}

void LoggerModeService::toggle() {
    setActive(!isActive());
}

void LoggerModeService::clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_entries.clear();
    m_latestSeq.fetch_add(1, std::memory_order_acq_rel);
}

void LoggerModeService::counts(size_t& total, size_t& warnings, size_t& errors) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    total = m_entries.size();
    warnings = 0;
    errors = 0;
    for (auto const& e : m_entries) {
        if (e.severity.m_value == Severity::Warning) ++warnings;
        else if (e.severity.m_value == Severity::Error) ++errors;
    }
}

bool LoggerModeService::matchesFilter(LogEntry const& entry, LogFilter filter) {
    switch (filter) {
        case LogFilter::All:
            return true;
        case LogFilter::Paimbnails:
            return entry.isPaimbnails;
        case LogFilter::WarnPlus:
            return entry.severity.m_value >= Severity::Warning;
        case LogFilter::ErrorOnly:
            return entry.severity.m_value >= Severity::Error;
    }
    return true;
}

std::vector<LogEntry> LoggerModeService::snapshotFiltered(LogFilter filter, size_t maxRows) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<LogEntry> out;
    out.reserve(std::min(maxRows, m_entries.size()));
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it) {
        if (!matchesFilter(*it, filter)) continue;
        out.push_back(*it);
        if (out.size() >= maxRows) break;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::vector<LogEntry> LoggerModeService::snapshotAfter(
    LogFilter filter, uint64_t afterSeq, size_t maxRows
) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<LogEntry> out;
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it) {
        if (it->seq <= afterSeq) break;
        if (!matchesFilter(*it, filter)) continue;
        out.push_back(*it);
        if (out.size() >= maxRows) break;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::string LoggerModeService::formatForClipboard(LogFilter filter) const {
    auto rows = snapshotFiltered(filter, kMaxBufferEntries);
    std::string out;
    out.reserve(rows.size() * 96);
    for (auto const& e : rows) {
        out += '[';
        out += e.timeStr;
        out += "] ";
        out += severityShort(e.severity);
        out += " [";
        out += e.source;
        out += "] ";
        out += e.message;
        out += '\n';
    }
    return out;
}

void LoggerModeService::onDebugSettingChanged(bool settingValue) {
    m_prevLoggingEnabled = settingValue;
    m_prevDebugEnabled = settingValue;
    m_prevLogLevel = settingValue ? Severity::Trace : Severity::Info;

    if (m_active.load(std::memory_order_acquire)) {
        if (auto* mod = Mod::get()) {
            mod->setLoggingEnabled(true);
            mod->setLogLevel(Severity::Trace);
        }
        PaimonDebug::setEnabled(true);
    }
}

} // namespace paimon::logger

$execute {
    paimon::logger::LoggerModeService::get().init();
}
