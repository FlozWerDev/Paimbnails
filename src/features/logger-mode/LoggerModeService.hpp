#pragma once

#include <Geode/Geode.hpp>
#include <Geode/loader/Log.hpp>

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace paimon::logger {

enum class LogFilter : int {
    All = 0,
    Paimbnails = 1,
    WarnPlus = 2,
    ErrorOnly = 3,
};

struct LogEntry {
    uint64_t seq = 0;
    std::string timeStr;
    geode::Severity severity = geode::Severity::Info;
    std::string source;
    std::string thread;
    std::string message;
    bool isPaimbnails = false;
};

class LoggerModeService final {
public:
    static LoggerModeService& get();

    void init();
    void shutdown();

    bool isActive() const { return m_active.load(std::memory_order_acquire); }
    void setActive(bool active);
    void toggle();

    void clear();

    uint64_t latestSeq() const { return m_latestSeq.load(std::memory_order_acquire); }
    void counts(size_t& total, size_t& warnings, size_t& errors) const;
    std::vector<LogEntry> snapshotFiltered(LogFilter filter, size_t maxRows) const;
    std::vector<LogEntry> snapshotAfter(LogFilter filter, uint64_t afterSeq, size_t maxRows) const;
    std::string formatForClipboard(LogFilter filter) const;

    void onDebugSettingChanged(bool settingValue);

private:
    LoggerModeService() = default;
    void recordLog(geode::log::BorrowedLog const& log);
    static bool matchesFilter(LogEntry const& entry, LogFilter filter);

    mutable std::mutex m_mutex;
    std::deque<LogEntry> m_entries;
    std::atomic<uint64_t> m_latestSeq{0};
    std::atomic<bool> m_active{false};
    std::atomic<bool> m_shuttingDown{false};
    bool m_initialized = false;

    bool m_prevLoggingEnabled = false;
    geode::Severity m_prevLogLevel = geode::Severity::Info;
    bool m_prevDebugEnabled = false;
};

} // namespace paimon::logger
