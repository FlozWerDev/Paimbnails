#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "MashupRenderer.hpp"
#include "../services/FfmpegBootstrap.hpp"

#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/MusicDownloadManager.hpp>
#include <Geode/cocos/platform/CCFileUtils.h>
#include <Geode/loader/Loader.hpp>
#include <Geode/loader/Mod.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string_view>
#include <thread>
#include <vector>

#ifdef GEODE_IS_WINDOWS
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
#elif !defined(GEODE_IS_ANDROID) && !defined(GEODE_IS_IOS)
    #include <errno.h>
    #include <fcntl.h>
    #include <signal.h>
    #include <sys/wait.h>
    #include <unistd.h>
#endif

using namespace geode::prelude;

namespace paimon::menumusic {

namespace {

bool fileExists(std::filesystem::path const& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && !ec;
}

std::string trimCopy(std::string text) {
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ' || text.back() == '\t')) {
        text.pop_back();
    }
    std::size_t start = 0;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t')) ++start;
    if (start > 0) text.erase(0, start);
    return text;
}

// parses HH:MM:SS.fraction (ffmpeg duration / progress timestamps) to ms.
// returns -1 on empty, negative, or non-numeric input (e.g. "N/A").
int parseClockMs(std::string_view value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r')) value.remove_suffix(1);
    if (value.empty() || value.front() == '-') return -1;

    long long parts[3] = {0, 0, 0};
    long long fracMs = 0;
    int partCount = 0;
    std::size_t pos = 0;

    while (pos <= value.size() && partCount < 3) {
        auto const colon = value.find(':', pos);
        std::string_view token = colon == std::string_view::npos
            ? value.substr(pos)
            : value.substr(pos, colon - pos);
        if (token.empty()) return -1;

        if (partCount < 2) {
            long long v = 0;
            for (char ch : token) {
                if (ch < '0' || ch > '9') return -1;
                v = v * 10 + (ch - '0');
                if (v > 1000000) return -1;
            }
            parts[partCount] = v;
        } else {
            auto const dot = token.find('.');
            std::string_view secPart = dot == std::string_view::npos ? token : token.substr(0, dot);
            if (secPart.empty()) return -1;
            long long sec = 0;
            for (char ch : secPart) {
                if (ch < '0' || ch > '9') return -1;
                sec = sec * 10 + (ch - '0');
                if (sec > 1000000) return -1;
            }
            parts[2] = sec;

            if (dot != std::string_view::npos) {
                std::string_view fracPart = token.substr(dot + 1);
                long long num = 0;
                long long scale = 1;
                int digits = 0;
                for (char ch : fracPart) {
                    if (ch < '0' || ch > '9') return -1;
                    if (digits < 9) {
                        num = num * 10 + (ch - '0');
                        scale *= 10;
                    }
                    ++digits;
                }
                if (scale > 1) {
                    fracMs = (num * 1000 + scale / 2) / scale;
                }
            }
        }
        ++partCount;
        if (colon == std::string_view::npos) break;
        pos = colon + 1;
    }

    if (partCount < 3) return -1;
    long long const totalMs = parts[0] * 3600000LL + parts[1] * 60000LL + parts[2] * 1000LL + fracMs;
    if (totalMs < 0) return -1;
    return static_cast<int>(std::min<long long>(totalMs, 2147483647LL));
}

int parseDurationMsFromOutput(std::string const& line) {
    auto pos = line.find("Duration:");
    if (pos == std::string::npos) return 0;
    auto value = std::string_view(line).substr(pos + 9);
    auto comma = value.find(',');
    if (comma != std::string_view::npos) value = value.substr(0, comma);
    int parsed = parseClockMs(value);
    return parsed > 0 ? parsed : 0;
}

int parseOutTimeMs(std::string const& line) {
    if (line.rfind("out_time_us=", 0) == 0) {
        std::string_view v = std::string_view(line).substr(12);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r')) v.remove_suffix(1);
        if (v.empty() || v.front() == '-') return -1;
        long long us = 0;
        for (char ch : v) {
            if (ch < '0' || ch > '9') return -1;
            if (us > (2147483647LL * 1000LL)) break;
            us = us * 10 + (ch - '0');
        }
        return static_cast<int>(std::min<long long>(us / 1000LL, 2147483647LL));
    }
    if (line.rfind("out_time=", 0) == 0) {
        return parseClockMs(std::string_view(line).substr(9));
    }
    return -1;
}

bool isProgressLine(std::string const& line) {
    static constexpr std::string_view kPrefixes[] = {
        "frame=", "fps=", "stream_0_", "bitrate=", "total_size=",
        "out_time", "dup_frames=", "drop_frames=", "speed=", "progress="
    };
    for (auto prefix : kPrefixes) {
        if (line.rfind(prefix, 0) == 0) return true;
    }
    return false;
}

#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
int runProcess(std::vector<std::string> const&, std::function<void(std::string const&)> const&,
               int, std::atomic<bool> const*) {
    return -1;
}
#elif defined(GEODE_IS_WINDOWS)

std::string winQuoteArg(std::string const& arg) {
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos) return arg;
    std::string out;
    out.push_back('"');
    for (auto it = arg.begin(); ; ++it) {
        unsigned backslashes = 0;
        while (it != arg.end() && *it == '\\') {
            ++backslashes;
            ++it;
        }
        if (it == arg.end()) {
            out.append(backslashes * 2, '\\');
            break;
        } else if (*it == '"') {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back(*it);
        } else {
            out.append(backslashes, '\\');
            out.push_back(*it);
        }
    }
    out.push_back('"');
    return out;
}

int runProcess(std::vector<std::string> const& argv, std::function<void(std::string const&)> const& onLine,
               int timeoutMs, std::atomic<bool> const* cancelFlag) {
    if (argv.empty()) return -1;
    std::string cmdLine;
    for (std::size_t i = 0; i < argv.size(); ++i) {
        if (i) cmdLine.push_back(' ');
        cmdLine += winQuoteArg(argv[i]);
    }

    int wideLen = MultiByteToWideChar(CP_UTF8, 0, cmdLine.c_str(), -1, nullptr, 0);
    if (wideLen <= 0) return -1;
    std::wstring wide(static_cast<std::size_t>(wideLen), 0);
    MultiByteToWideChar(CP_UTF8, 0, cmdLine.c_str(), -1, wide.data(), wideLen);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return -1;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = wide;
    BOOL ok = CreateProcessW(
        nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(writePipe);
    if (!ok) {
        CloseHandle(readPipe);
        return -1;
    }

    auto startTime = std::chrono::steady_clock::now();
    std::string buffer;
    char chunk[2048];
    DWORD readN = 0;
    bool timedOut = false;
    bool cancelled = false;
    bool shuttingDown = false;

    auto emitLines = [&]() {
        std::size_t pos = 0;
        while (true) {
            auto nl = buffer.find_first_of("\r\n", pos);
            if (nl == std::string::npos) break;
            onLine(buffer.substr(pos, nl - pos));
            pos = nl + 1;
            if (pos < buffer.size() && buffer[pos - 1] == '\r' && buffer[pos] == '\n') ++pos;
        }
        buffer.erase(0, pos);
    };

    while (true) {
        DWORD avail = 0;
        if (!PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail > 0) {
            DWORD toRead = std::min<DWORD>(avail, sizeof(chunk));
            if (!ReadFile(readPipe, chunk, toRead, &readN, nullptr) || readN == 0) break;
            buffer.append(chunk, readN);
            emitLines();
        } else {
            DWORD waitRes = WaitForSingleObject(pi.hProcess, 50);
            if (waitRes == WAIT_OBJECT_0) {
                DWORD finalAvail = 0;
                if (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &finalAvail, nullptr) && finalAvail > 0) continue;
                break;
            }
        }

        if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
            TerminateProcess(pi.hProcess, 1);
            cancelled = true;
            break;
        }
        if (timeoutMs > 0) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - startTime).count();
            if (elapsed > timeoutMs) {
                TerminateProcess(pi.hProcess, 1);
                timedOut = true;
                break;
            }
        }
        if (paimon::isRuntimeShuttingDown()) {
            TerminateProcess(pi.hProcess, 1);
            shuttingDown = true;
            break;
        }
    }

    emitLines();
    if (!buffer.empty()) onLine(buffer);
    CloseHandle(readPipe);
    WaitForSingleObject(pi.hProcess, 5000);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (cancelled) return -3;
    if (timedOut) return -2;
    if (shuttingDown) return -4;
    return static_cast<int>(exitCode);
}

#else

int runProcess(std::vector<std::string> const& argv, std::function<void(std::string const&)> const& onLine,
               int timeoutMs, std::atomic<bool> const* cancelFlag) {
    if (argv.empty()) return -1;

    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (auto const& arg : argv) cargv.push_back(const_cast<char*>(arg.c_str()));
    cargv.push_back(nullptr);

    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }

    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        execvp(cargv[0], cargv.data());
        _exit(127);
    }

    close(pipefd[1]);
    auto startTime = std::chrono::steady_clock::now();
    std::string buffer;
    char chunk[2048];
    bool timedOut = false;
    bool cancelled = false;
    bool shuttingDown = false;
    bool childReaped = false;
    int status = 0;

    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

    auto emitLines = [&]() {
        std::size_t pos = 0;
        while (true) {
            auto nl = buffer.find('\n', pos);
            if (nl == std::string::npos) break;
            std::string line = buffer.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            onLine(line);
            pos = nl + 1;
        }
        buffer.erase(0, pos);
    };

    while (true) {
        ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
        if (n > 0) {
            buffer.append(chunk, static_cast<std::size_t>(n));
            emitLines();
        } else if (n == 0) {
            break;
        } else {
            pid_t w = waitpid(pid, &status, WNOHANG);
            if (w == pid) {
                childReaped = true;
                while ((n = read(pipefd[0], chunk, sizeof(chunk))) > 0) {
                    buffer.append(chunk, static_cast<std::size_t>(n));
                }
                emitLines();
                break;
            }
            if (w < 0) break;

            if (cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
                kill(pid, SIGKILL);
                cancelled = true;
                break;
            }
            if (timeoutMs > 0) {
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - startTime).count();
                if (elapsed > timeoutMs) {
                    kill(pid, SIGKILL);
                    timedOut = true;
                    break;
                }
            }
            if (paimon::isRuntimeShuttingDown()) {
                kill(pid, SIGKILL);
                shuttingDown = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    emitLines();
    if (!buffer.empty()) onLine(buffer);
    close(pipefd[0]);

    if (!childReaped) {
        pid_t waited;
        do {
            waited = waitpid(pid, &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited != pid) return cancelled ? -3 : timedOut ? -2 : -1;
    }
    if (cancelled) return -3;
    if (timedOut) return -2;
    if (shuttingDown) return -4;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

#endif

std::filesystem::path resolveSystemFfmpeg() {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    return {};
#elif defined(GEODE_IS_WINDOWS)
    wchar_t buffer[MAX_PATH]{};
    DWORD const length = SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, buffer, nullptr);
    if (length > 0 && length < MAX_PATH) {
        return std::filesystem::path(std::wstring(buffer, length));
    }
    return {};
#else
    static constexpr std::array<char const*, 5> kCandidates = {
        "/opt/homebrew/bin/ffmpeg", "/usr/local/bin/ffmpeg",
        "/usr/bin/ffmpeg", "/bin/ffmpeg", "/snap/bin/ffmpeg"
    };
    for (auto const* candidate : kCandidates) {
        std::filesystem::path path(candidate);
        if (fileExists(path)) return path;
    }
    if (char const* envPath = std::getenv("PATH")) {
        std::string_view view(envPath);
        std::size_t pos = 0;
        while (pos <= view.size()) {
            auto colon = view.find(':', pos);
            auto dir = colon == std::string_view::npos ? view.substr(pos) : view.substr(pos, colon - pos);
            if (!dir.empty()) {
                std::filesystem::path candidate = std::filesystem::path(std::string(dir)) / "ffmpeg";
                if (fileExists(candidate)) return candidate;
            }
            if (colon == std::string_view::npos) break;
            pos = colon + 1;
        }
    }
    return {};
#endif
}

} // namespace

bool mashupPlatformSupportsFfmpeg() {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    return false;
#else
    return true;
#endif
}

std::filesystem::path mashupResolveFfmpeg() {
    if (!mashupPlatformSupportsFfmpeg()) return {};
    auto bundled = FfmpegBootstrap::get().bundledPath();
    if (fileExists(bundled)) return bundled;
    return resolveSystemFfmpeg();
}

std::filesystem::path mashupGdMusicDir() {
    if (auto* mdm = MusicDownloadManager::sharedState()) {
        std::string sample = mdm->pathForSong(1);
        if (!sample.empty()) {
            auto parent = paimon::paths::fromUtf8(sample).parent_path();
            if (!parent.empty() && parent.is_absolute()) {
                return parent;
            }
        }
    }

    auto* fileUtils = cocos2d::CCFileUtils::sharedFileUtils();
    if (!fileUtils) return {};

    bool useSecondPath = false;
    if (auto* gameManager = GameManager::get()) {
        useSecondPath = gameManager->getGameVariable("0033");
    }
    std::string path = useSecondPath ? fileUtils->getWritablePath2() : fileUtils->getWritablePath();
    if (path.empty()) {
        path = useSecondPath ? fileUtils->getWritablePath() : fileUtils->getWritablePath2();
    }
    if (path.empty()) return {};
    return paimon::paths::fromUtf8(path);
}

std::string mashupFindFreeGdSongId() {
    auto const dir = mashupGdMusicDir();
    if (dir.empty()) return "9000001";

    constexpr int kBase = 9000001;
    constexpr int kSpan = 899999; // 9000001..9899999
    auto const seed = static_cast<unsigned int>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> dist(0, kSpan - 1);
    int const start = dist(rng);

    for (int step = 0; step < 5000; ++step) {
        int const id = kBase + ((start + step) % kSpan);
        std::error_code ec;
        if (!std::filesystem::exists(dir / (std::to_string(id) + ".mp3"), ec) && !ec) {
            return std::to_string(id);
        }
    }
    return std::to_string(kBase + start);
}

std::filesystem::path mashupPreviewDir() {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "menu-music" / "mashup-preview";
}

std::string mashupValidateSongId(std::string const& text) {
    std::string trimmed = trimCopy(text);
    if (trimmed.empty() || trimmed.size() > 10) return {};
    long long value = 0;
    for (char ch : trimmed) {
        if (ch < '0' || ch > '9') return {};
        value = value * 10 + (ch - '0');
        if (value > 2147483647LL) return {};
    }
    if (value <= 0) return {};
    return std::to_string(value);
}

void mashupProbeDurationAsync(std::filesystem::path const& audioPath, MashupProbeCallback onComplete) {
    auto finishMain = [onComplete = std::move(onComplete)](MashupProbeResult result) {
        if (!onComplete) return;
        Loader::get()->queueInMainThread([onComplete = std::move(onComplete), result = std::move(result)]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            if (onComplete) onComplete(std::move(result));
        });
    };

    if (paimon::isRuntimeShuttingDown()) return;
    if (!mashupPlatformSupportsFfmpeg()) {
        MashupProbeResult result;
        result.error = "ffmpeg is not supported on this platform.";
        finishMain(std::move(result));
        return;
    }
    auto ffmpeg = mashupResolveFfmpeg();
    if (ffmpeg.empty()) {
        MashupProbeResult result;
        result.error = "__NEED_FFMPEG__";
        finishMain(std::move(result));
        return;
    }
    if (!fileExists(audioPath)) {
        MashupProbeResult result;
        result.error = "audio file not found";
        finishMain(std::move(result));
        return;
    }

    auto ffmpegStr = paimon::paths::toUtf8(ffmpeg);
    auto audioStr = paimon::paths::toUtf8(audioPath);
    bool spawned = paimon::ThreadTracker::get().spawn(
        [ffmpegStr, audioStr, finishMain]() mutable {
            geode::utils::thread::setName("Paimon Mashup Probe");
            MashupProbeResult result;
            int durationMs = 0;
            std::string lastLine;
            std::vector<std::string> argv = {
                ffmpegStr, "-nostdin", "-hide_banner", "-i", audioStr
            };
            runProcess(argv, [&](std::string const& line) {
                int parsed = parseDurationMsFromOutput(line);
                if (parsed > 0) durationMs = parsed;
                auto trimmed = trimCopy(line);
                if (!trimmed.empty()) lastLine = trimmed;
            }, 15000, nullptr);
            result.durationMs = durationMs;
            result.ok = durationMs > 0;
            if (!result.ok) {
                result.error = lastLine.empty() ? "could not read audio duration" : lastLine;
            }
            if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
        });
    if (!spawned) {
        MashupProbeResult result;
        result.error = "could not start duration probe";
        finishMain(std::move(result));
    }
}

std::shared_ptr<MashupRenderHandle> mashupRenderAsync(
    MashupProject project,
    std::filesystem::path const& outputPath,
    MashupFormat format,
    int bitrateKbps,
    MashupProgressCallback onProgress,
    MashupCompleteCallback onComplete
) {
    auto handle = std::make_shared<MashupRenderHandle>();

    auto finishMain = [onComplete = std::move(onComplete)](MashupRenderResult result) {
        if (!onComplete) return;
        Loader::get()->queueInMainThread([onComplete = std::move(onComplete), result = std::move(result)]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            if (onComplete) onComplete(std::move(result));
        });
    };

    MashupRenderResult early;
    early.outputPath = paimon::paths::toUtf8(outputPath);

    if (paimon::isRuntimeShuttingDown()) return handle;
    if (!mashupPlatformSupportsFfmpeg()) {
        early.error = "ffmpeg is not supported on this platform.";
        finishMain(std::move(early));
        return handle;
    }
    auto ffmpeg = mashupResolveFfmpeg();
    if (ffmpeg.empty()) {
        early.error = "__NEED_FFMPEG__";
        finishMain(std::move(early));
        return handle;
    }
    clampMashupProject(project);
    if (mashupActiveClipCount(project) <= 0) {
        early.error = "no active clips";
        finishMain(std::move(early));
        return handle;
    }
    for (auto const& clip : project.clips) {
        if (!mashupClipAudible(clip, project)) continue;
        if (clip.sourcePath.empty() ||
            !fileExists(paimon::paths::fromUtf8(clip.sourcePath))) {
            early.error = "missing audio file";
            finishMain(std::move(early));
            return handle;
        }
    }
    if (outputPath.empty()) {
        early.error = "invalid output path";
        finishMain(std::move(early));
        return handle;
    }

    auto const ffmpegStr = paimon::paths::toUtf8(ffmpeg);
    auto const outputStr = paimon::paths::toUtf8(outputPath);
    auto const cancelFlag = handle->flag();
    int const totalMs = static_cast<int>(mashupProjectDurationMs(project) + 0.5);

    bool spawned = paimon::ThreadTracker::get().spawn(
        [project = std::move(project), ffmpegStr, outputPath, outputStr, format, bitrateKbps,
         totalMs, cancelFlag, onProgress, finishMain]() mutable {
            geode::utils::thread::setName("Paimon Mashup Render");
            MashupRenderResult result;
            result.outputPath = outputStr;

            std::error_code ec;
            auto parent = outputPath.parent_path();
            if (!parent.empty()) {
                std::filesystem::create_directories(parent, ec);
                if (ec) {
                    result.error = fmt::format("could not create destination folder: {}", ec.message());
                    if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
                    return;
                }
            }

            auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            std::string tempName = paimon::paths::toUtf8(outputPath.stem()) +
                fmt::format(".tmp{}{}", stamp, paimon::paths::toUtf8(outputPath.extension()));
            std::filesystem::path tempPath = outputPath.parent_path() / paimon::paths::fromUtf8(tempName);
            std::filesystem::remove(tempPath, ec);

            auto args = mashupBuildFfmpegArgs(ffmpegStr, project, paimon::paths::toUtf8(tempPath), format, bitrateKbps);
            if (args.empty()) {
                result.error = "could not build ffmpeg command";
                if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
                return;
            }

            std::string lastErrorLine;
            std::string lastMeaningful;
            float lastPercent = -1.f;
            auto lastSent = std::chrono::steady_clock::now();

            auto emitProgress = [&](float pct, std::string const& message) {
                pct = std::clamp(pct, 0.f, 1.f);
                if (!onProgress) return;
                if (pct < lastPercent + 0.005f && pct < 0.999f) return;
                lastPercent = pct;
                if (paimon::isRuntimeShuttingDown()) return;
                Loader::get()->queueInMainThread([onProgress, pct, message]() {
                    if (paimon::isRuntimeShuttingDown()) return;
                    if (onProgress) onProgress(MashupRenderProgress{pct, message});
                });
            };

            int exitCode = runProcess(args, [&](std::string const& rawLine) {
                auto line = trimCopy(rawLine);
                if (line.empty()) return;
                if (line.rfind("out_time_us=", 0) == 0 || line.rfind("out_time=", 0) == 0) {
                    int ms = parseOutTimeMs(line);
                    if (ms >= 0 && totalMs > 0) {
                        float pct = static_cast<float>(ms) / static_cast<float>(totalMs) * 0.995f;
                        auto now = std::chrono::steady_clock::now();
                        if (pct >= lastPercent + 0.005f ||
                            std::chrono::duration_cast<std::chrono::milliseconds>(now - lastSent).count() >= 200) {
                            lastSent = now;
                            emitProgress(pct, "rendering");
                        }
                    }
                    return;
                }
                if (line.rfind("progress=end", 0) == 0) {
                    emitProgress(0.999f, "finalizing");
                    return;
                }
                if (isProgressLine(line)) return;
                lastMeaningful = line;
                auto lower = mashupLowerCase(line);
                if (lower.find("error") != std::string::npos ||
                    lower.find("invalid") != std::string::npos ||
                    lower.find("no such file") != std::string::npos ||
                    lower.find("failed") != std::string::npos) {
                    lastErrorLine = line;
                }
            }, 10 * 60 * 1000, cancelFlag.get());

            result.exitCode = exitCode;
            if (exitCode == -3 || cancelFlag->load(std::memory_order_acquire)) {
                result.cancelled = true;
                result.error = "cancelled";
                std::filesystem::remove(tempPath, ec);
                if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
                return;
            }
            if (exitCode == -2) {
                result.error = "ffmpeg timed out";
                std::filesystem::remove(tempPath, ec);
                if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
                return;
            }
            if (exitCode == -1 || exitCode == -4) {
                result.error = exitCode == -4 ? "shutdown" : "could not start ffmpeg";
                std::filesystem::remove(tempPath, ec);
                if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
                return;
            }
            if (exitCode != 0) {
                result.error = !lastErrorLine.empty()
                    ? lastErrorLine
                    : (!lastMeaningful.empty() ? lastMeaningful : fmt::format("ffmpeg exited with code {}", exitCode));
                std::filesystem::remove(tempPath, ec);
                if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
                return;
            }

            auto tempSize = std::filesystem::file_size(tempPath, ec);
            if (ec || tempSize == 0) {
                result.error = "ffmpeg produced no output";
                std::filesystem::remove(tempPath, ec);
                if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
                return;
            }

            std::filesystem::remove(outputPath, ec);
            ec.clear();
            std::filesystem::rename(tempPath, outputPath, ec);
            if (ec) {
                std::error_code copyEc;
                std::filesystem::copy_file(tempPath, outputPath, std::filesystem::copy_options::overwrite_existing, copyEc);
                if (copyEc) {
                    result.error = fmt::format("could not write output: {}", copyEc.message());
                    std::filesystem::remove(tempPath, ec);
                    if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
                    return;
                }
                std::filesystem::remove(tempPath, ec);
            }

            result.success = true;
            result.outputPath = outputStr;
            if (!paimon::isRuntimeShuttingDown()) finishMain(std::move(result));
        });

    if (!spawned) {
        early.error = "could not start render worker";
        finishMain(std::move(early));
    }
    return handle;
}

} // namespace paimon::menumusic
