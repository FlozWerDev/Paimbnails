#include "../../../utils/FilesystemPath.hpp"
#include "CrashReporter.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/ThreadTracker.hpp"

#include <Geode/Geode.hpp>
#include <Geode/loader/Dirs.hpp>
#include <Geode/loader/Log.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/utils/string.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <matjson.hpp>
#include <vector>

using namespace geode::prelude;

namespace {

constexpr char const* kModuleId = "paimbnails.crashreports.system";
constexpr char const* kSentKey = "crash-reports-sent";
constexpr size_t kMaxCrashBytes = 128 * 1024;
constexpr size_t kMaxLogBytes = 256 * 1024;
constexpr size_t kMaxPerLaunch = 3;
constexpr size_t kSentHistory = 24;

struct LogFile {
    std::filesystem::path path;
    std::filesystem::file_time_type time;
};

std::vector<LogFile> collectLogs(std::filesystem::path const& dir) {
    std::vector<LogFile> files;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return files;

    for (std::filesystem::directory_iterator paimonDirIt(dir, ec), paimonDirEnd; paimonDirIt != paimonDirEnd; paimonDirIt.increment(ec)) {
        auto const& entry = *paimonDirIt;
        if (ec) break;
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".log") continue;
        auto time = entry.last_write_time(ec);
        if (ec) {
            ec.clear();
            continue;
        }
        files.push_back({entry.path(), time});
    }

    std::sort(files.begin(), files.end(), [](LogFile const& a, LogFile const& b) {
        return a.time > b.time;
    });
    return files;
}

// crash's session log is the closest last-write, skipping the live one.
std::filesystem::path sessionLogFor(std::filesystem::file_time_type crashTime) {
    std::error_code ec;
    auto current = std::filesystem::weakly_canonical(paimon::paths::toStdPath(log::getCurrentLogPath()), ec);
    if (ec) current.clear();

    std::filesystem::path best;
    std::filesystem::file_time_type::duration bestDistance{};

    for (auto const& file : collectLogs(paimon::paths::toStdPath(dirs::getGeodeLogDir()))) {
        ec.clear();
        auto canonical = std::filesystem::weakly_canonical(file.path, ec);
        if (!ec && !current.empty() && canonical == current) continue;

        auto distance = file.time > crashTime ? file.time - crashTime : crashTime - file.time;
        if (best.empty() || distance < bestDistance) {
            best = file.path;
            bestDistance = distance;
        }
    }
    return best;
}

std::string readCapped(std::filesystem::path const& path, size_t limit, bool keepTail) {
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    if (ec || size > static_cast<std::uintmax_t>(std::numeric_limits<std::streamoff>::max())) {
        return {};
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) return {};

    auto readSize = static_cast<size_t>(std::min<std::uintmax_t>(size, limit));
    if (keepTail && size > readSize) {
        input.seekg(static_cast<std::streamoff>(size - readSize));
        if (!input) return {};
    }

    std::string content(readSize, '\0');
    input.read(content.data(), static_cast<std::streamsize>(readSize));
    content.resize(static_cast<size_t>(input.gcount()));
    return content;
}

// only the account folder in absolute paths identifies the player; placeholder it.
void scrubUserPaths(std::string& text) {
    for (std::string_view needle : {"\\Users\\", "/Users/", "/home/"}) {
        size_t at = 0;
        while ((at = text.find(needle, at)) != std::string::npos) {
            size_t start = at + needle.size();
            size_t end = text.find_first_of("\\/\"' \t\r\n", start);
            if (end == std::string::npos) end = text.size();
            if (end == start) {
                at = start;
                continue;
            }
            text.replace(start, end - start, "<user>");
            at = start + 6;
        }
    }
}

// geode writes the crash timestamp as the first line of the crashlog.
std::string crashTimestamp(std::string const& crashlog) {
    auto end = crashlog.find('\n');
    auto line = crashlog.substr(0, end == std::string::npos ? crashlog.size() : end);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line.size() <= 40 ? line : std::string{};
}

std::vector<std::string> readSentList() {
    auto stored = Mod::get()->getSavedValue<matjson::Value>(kSentKey, matjson::Value::array());
    std::vector<std::string> names;
    if (!stored.isArray()) return names;

    for (auto const& item : stored) {
        auto name = item.asString().unwrapOr("");
        if (!name.empty()) names.push_back(name);
    }
    return names;
}

void markSent(std::string const& name) {
    auto names = readSentList();
    names.insert(names.begin(), name);
    if (names.size() > kSentHistory) names.resize(kSentHistory);

    auto stored = matjson::Value::array();
    for (auto const& entry : names) stored.push(entry);
    Mod::get()->setSavedValue(kSentKey, stored);
}

bool isRelevantPaimbnailsCrashlog(std::string const& content) {
    size_t const modsPos = content.find("== Installed Mods ==");
    std::string_view const beforeMods(
        content.data(),
        modsPos == std::string::npos ? content.size() : modsPos
    );
    if (beforeMods.find("flozwer.paimbnails2") != std::string_view::npos) {
        return true;
    }
    if (modsPos == std::string::npos) {
        return false;
    }

    std::string_view tail(content.data() + modsPos, content.size() - modsPos);
    size_t pos = 0;
    while (pos < tail.size()) {
        size_t end = tail.find('\n', pos);
        if (end == std::string_view::npos) end = tail.size();
        std::string_view line = tail.substr(pos, end - pos);
        pos = end + 1;
        if (line.find("flozwer.paimbnails2") == std::string_view::npos) {
            continue;
        }
        size_t first = line.find_first_not_of(" \t");
        if (first == std::string_view::npos) continue;
        std::string_view trimmed = line.substr(first);
        if (trimmed.rfind("x |", 0) == 0 || trimmed.rfind("x|", 0) == 0) {
            return true;
        }
    }
    return false;
}

void uploadCrashlog(LogFile const& file, std::string const& geodeVersion, std::string const& gameVersion) {
    auto const& path = file.path;
    auto crashTime = file.time;

    HttpClient::CrashReport report;
    report.crashlogName = paimon::paths::toUtf8(path.filename());
    report.crashlog = readCapped(path, kMaxCrashBytes, false);
    if (report.crashlog.empty()) {
        log::warn("[CrashReports] Could not read {}", report.crashlogName);
        return;
    }

    if (!isRelevantPaimbnailsCrashlog(report.crashlog)) {
        auto name = report.crashlogName;
        log::debug("[CrashReports] Skipping non-Paimbnails crashlog {}", name);
        queueInMainThread([name = std::move(name)]() {
            if (paimon::isRuntimeShuttingDown()) return;
            markSent(name);
        });
        return;
    }

    report.crashedAt = crashTimestamp(report.crashlog);
    report.geodeVersion = geodeVersion;
    report.gameVersion = gameVersion;

    if (auto session = sessionLogFor(crashTime); !session.empty()) {
        report.geodeLog = readCapped(session, kMaxLogBytes, true);
    }

    scrubUserPaths(report.crashlog);
    scrubUserPaths(report.geodeLog);

    queueInMainThread([report = std::move(report)]() {
        if (paimon::isRuntimeShuttingDown()) return;
        auto name = report.crashlogName;
        HttpClient::get().uploadCrashLog(report, [name](bool success, std::string const& response) {
            if (!success) {
                log::warn("[CrashReports] Upload of {} failed: {}", name, response);
                return;
            }
            log::info("[CrashReports] Sent {}", name);
            markSent(name);
            PaimonNotify::show("Crash log sent to the Paimbnails devs", NotificationIcon::Info);
        });
    });
}

} // namespace

namespace paimon::crash {

namespace {
constexpr char const* kCrashSettingKey = "crash-reports-enable";
constexpr char const* kDefaultOnMigratedKey = "crash-reports-default-on-v130";

void notifyBetaRequired() {
    bool const es = Localization::get().getLanguage() == Localization::Language::SPANISH;
    PaimonNotify::show(
        es ? "Los reportes de errores son obligatorios en versiones beta."
           : "Crash reports are required in beta builds.",
        NotificationIcon::Info
    );
}
} // namespace

bool isBetaBuild() {
    auto* mod = Mod::get();
    if (!mod) return false;
    auto const ver = mod->getVersion();
    if (auto const tag = ver.getTag(); tag && tag->value == VersionTag::Beta) {
        return true;
    }
    auto const lower = geode::utils::string::toLower(ver.toVString(true));
    return lower.find("beta") != std::string::npos;
}

bool isCrashReportingEnabled() {
    if (isBetaBuild()) return true;
    return modules::isEnabled(kModuleId);
}

void enforceCrashReportsPolicy() {
    auto* mod = Mod::get();
    if (!mod || !mod->hasSetting(kCrashSettingKey)) return;

    if (isBetaBuild()) {
        if (!mod->getSettingValue<bool>(kCrashSettingKey)) {
            mod->setSettingValue<bool>(kCrashSettingKey, true);
        }
        mod->setSavedValue<bool>(kDefaultOnMigratedKey, true);
        return;
    }

    // Normal releases: enable once by default for users upgrading from older builds
    // where default was false, while letting the user disable it freely afterwards.
    if (!mod->getSavedValue<bool>(kDefaultOnMigratedKey, false)) {
        mod->setSettingValue<bool>(kCrashSettingKey, true);
        mod->setSavedValue<bool>(kDefaultOnMigratedKey, true);
    }
}

void reportPendingCrashes() {
    enforceCrashReportsPolicy();
    if (!isCrashReportingEnabled()) return;

    // read on the main thread: loader fills the game version lazily, and the
    // saved sent-list is loader state too.
    auto sent = readSentList();
    auto geodeVersion = Loader::get()->getVersion().toVString();
    auto gameVersion = Loader::get()->getGameVersion();
    auto crashlogsDir = paimon::paths::toStdPath(dirs::getCrashlogsDir());

    // enumerating and stat-ing the crashlog dir stays off the main thread.
    ThreadTracker::get().spawn([sent = std::move(sent), geodeVersion, gameVersion,
        crashlogsDir = std::move(crashlogsDir)]() {
        geode::utils::thread::setName("PaimonCrashReports");
        if (isRuntimeShuttingDown()) return;

        auto crashlogs = collectLogs(crashlogsDir);
        if (crashlogs.empty()) return;
        if (crashlogs.size() > kMaxPerLaunch) crashlogs.resize(kMaxPerLaunch);

        std::vector<LogFile> pending;
        for (auto const& file : crashlogs) {
            auto name = paimon::paths::toUtf8(file.path.filename());
            if (std::find(sent.begin(), sent.end(), name) == sent.end()) pending.push_back(file);
        }
        if (pending.empty()) return;

        log::info("[CrashReports] {} crashlog(s) pending upload", pending.size());

        auto const nowFileTime = std::filesystem::file_time_type::clock::now();
        constexpr auto kMaxCrashAge = std::chrono::hours(24 * 7);

        for (auto const& file : pending) {
            if (isRuntimeShuttingDown()) return;
            if (nowFileTime > file.time && (nowFileTime - file.time) > kMaxCrashAge) {
                auto name = paimon::paths::toUtf8(file.path.filename());
                log::debug("[CrashReports] Skipping expired crashlog {}", name);
                queueInMainThread([name = std::move(name)]() {
                    if (isRuntimeShuttingDown()) return;
                    markSent(name);
                });
                continue;
            }
            uploadCrashlog(file, geodeVersion, gameVersion);
        }
    });
}

} // namespace paimon::crash

$on_mod(Loaded) {
    paimon::crash::enforceCrashReportsPolicy();
    if (paimon::crash::isBetaBuild()) {
        listenForSettingChanges<bool>("crash-reports-enable", [](bool enabled) {
            if (enabled || !paimon::crash::isBetaBuild()) return;
            geode::Loader::get()->queueInMainThread([] {
                if (paimon::isRuntimeShuttingDown()) return;
                if (auto* mod = Mod::get(); mod && mod->hasSetting("crash-reports-enable")) {
                    if (!mod->getSettingValue<bool>("crash-reports-enable")) {
                        mod->setSettingValue<bool>("crash-reports-enable", true);
                    }
                }
                paimon::crash::notifyBetaRequired();
            });
        });
    }
}
