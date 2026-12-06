#include "../../../utils/FilesystemPath.hpp"
#include "YtDlpDownloader.hpp"
#include "YtDlpBootstrap.hpp"
#include "FfmpegBootstrap.hpp"
#include "MenuMusicLibrary.hpp"

#include <Geode/loader/Loader.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/utils/string.hpp>
#include <Geode/utils/file.hpp>
#include <matjson.hpp>
#include <fmt/format.h>
#include <array>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <regex>
#include <thread>
#include "../../../utils/ThreadTracker.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#ifdef GEODE_IS_WINDOWS
    #define WIN32_LEAN_AND_MEAN
    #include <windows.h>
#else
    #include <unistd.h>
    #include <fcntl.h>
    #include <signal.h>
    #include <sys/wait.h>
#endif

using namespace geode::prelude;

namespace paimon::menumusic {

YtDlpDownloader& YtDlpDownloader::get() {
    static YtDlpDownloader instance;
    return instance;
}

namespace {

#ifdef GEODE_IS_WINDOWS
    constexpr const char* kYtDlpExeName = "yt-dlp.exe";
#else
    constexpr const char* kYtDlpExeName = "yt-dlp";
#endif

static bool fileExists(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

// runs on a worker, streams merged stdout/stderr, and returns -1 on launch
// failure. use argv for user data; shell mode is reserved for fixed probes.
#ifdef GEODE_IS_WINDOWS
static std::string winQuoteArg(const std::string& arg) {
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos) {
        return arg;
    }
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

static std::string buildWindowsCmdLine(const std::vector<std::string>& argv) {
    std::string cmd;
    for (size_t i = 0; i < argv.size(); ++i) {
        if (i) cmd.push_back(' ');
        cmd += winQuoteArg(argv[i]);
    }
    return cmd;
}

static int runWindowsProcess(const std::wstring& wideCmdLine,
                             const std::function<void(const std::string&)>& onLine,
                             int timeoutMs) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr, writePipe = nullptr;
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

    // createprocessw may mutate the command line: needs a mutable buffer.
    std::wstring mutableCmd = wideCmdLine;
    BOOL ok = CreateProcessW(
        nullptr,
        mutableCmd.data(),
        nullptr, nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr, nullptr,
        &si, &pi
    );

    CloseHandle(writePipe);
    if (!ok) {
        CloseHandle(readPipe);
        return -1;
    }

    auto startTime = std::chrono::steady_clock::now();
    std::string buffer;
    char chunk[1024];
    DWORD readN = 0;
    bool timedOut = false;

    while (true) {
        DWORD avail = 0;
        if (!PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr)) {
            break;
        }

        if (avail > 0) {
            DWORD toRead = std::min<DWORD>(avail, sizeof(chunk));
            if (!ReadFile(readPipe, chunk, toRead, &readN, nullptr) || readN == 0) {
                break;
            }
            buffer.append(chunk, readN);
            std::size_t pos = 0;
            while (true) {
                auto n = buffer.find_first_of("\r\n", pos);
                if (n == std::string::npos) break;
                onLine(buffer.substr(pos, n - pos));
                pos = n + 1;
                if (pos < buffer.size() && buffer[pos - 1] == '\r' && buffer[pos] == '\n') {
                    pos++;
                }
            }
            buffer.erase(0, pos);
        } else {
            DWORD waitRes = WaitForSingleObject(pi.hProcess, 100);
            if (waitRes == WAIT_OBJECT_0) {
                DWORD finalAvail = 0;
                if (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &finalAvail, nullptr) && finalAvail > 0) {
                    continue;
                }
                break;
            }
        }

        if (timeoutMs > 0) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - startTime).count();
            if (elapsed > timeoutMs) {
                geode::log::warn("[YtDlpDownloader] subprocess timeout after {}ms - killing", timeoutMs);
                TerminateProcess(pi.hProcess, 1);
                timedOut = true;
                break;
            }
        }

        if (paimon::isRuntimeShuttingDown()) {
            TerminateProcess(pi.hProcess, 1);
            break;
        }
    }

    if (!buffer.empty()) onLine(buffer);

    CloseHandle(readPipe);
    WaitForSingleObject(pi.hProcess, 5000);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return timedOut ? -2 : static_cast<int>(exitCode);
}

static int runAndCaptureArgv(const std::vector<std::string>& argv,
                             const std::function<void(const std::string&)>& onLine,
                             int timeoutMs = 0) {
    if (argv.empty()) return -1;
    std::string cmdLine = buildWindowsCmdLine(argv);

    int wideLen = MultiByteToWideChar(CP_UTF8, 0, cmdLine.c_str(), -1, nullptr, 0);
    std::wstring wide(wideLen, 0);
    MultiByteToWideChar(CP_UTF8, 0, cmdLine.c_str(), -1, wide.data(), wideLen);

    return runWindowsProcess(wide, onLine, timeoutMs);
}

static int runAndCapture(const std::string& cmdLine,
                         const std::function<void(const std::string&)>& onLine) {
    int wideLen = MultiByteToWideChar(CP_UTF8, 0, cmdLine.c_str(), -1, nullptr, 0);
    std::wstring wide(wideLen, 0);
    MultiByteToWideChar(CP_UTF8, 0, cmdLine.c_str(), -1, wide.data(), wideLen);

    return runWindowsProcess(wide, onLine, 0);
}
#else
// posix: fork+execvp with argv (no shell), so no command injection.
static int runAndCaptureArgv(const std::vector<std::string>& argv,
                             const std::function<void(const std::string&)>& onLine,
                             int timeoutMs = 0) {
    if (argv.empty()) return -1;

    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (auto const& argument : argv) cargv.push_back(const_cast<char*>(argument.c_str()));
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
    char chunk[1024];
    bool timedOut = false;
    bool childReaped = false;
    int status = 0;

    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

    while (true) {
        ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
        if (n > 0) {
            buffer.append(chunk, n);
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
        } else if (n == 0) {
            break;
        } else {
            pid_t w = waitpid(pid, &status, WNOHANG);
            if (w == pid) {
                childReaped = true;
                while ((n = read(pipefd[0], chunk, sizeof(chunk))) > 0) {
                    buffer.append(chunk, n);
                }
                break;
            }
            if (w < 0) break;

            if (timeoutMs > 0) {
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - startTime).count();
                if (elapsed > timeoutMs) {
                    geode::log::warn("[YtDlpDownloader] subprocess timeout after {}ms - killing", timeoutMs);
                    kill(pid, SIGKILL);
                    timedOut = true;
                    break;
                }
            }

            if (paimon::isRuntimeShuttingDown()) {
                kill(pid, SIGKILL);
                break;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    if (!buffer.empty()) onLine(buffer);
    close(pipefd[0]);

    if (!childReaped) {
        pid_t waited;
        do {
            waited = waitpid(pid, &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited != pid) return -1;
    }
    if (timedOut) return -2;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

static int runAndCapture(const std::string& cmdLine,
                         const std::function<void(const std::string&)>& onLine) {
    // shell path for fixed probes only; downloads must use runandcaptureargv().
    std::string full = cmdLine + " 2>&1";
    FILE* fp = popen(full.c_str(), "r");
    if (!fp) return -1;

    std::string buffer;
    char chunk[1024];
    while (fgets(chunk, sizeof(chunk), fp)) {
        buffer += chunk;
        std::size_t pos = 0;
        while (true) {
            auto n = buffer.find('\n', pos);
            if (n == std::string::npos) break;
            std::string line = buffer.substr(pos, n - pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            onLine(line);
            pos = n + 1;
        }
        buffer.erase(0, pos);
    }
    if (!buffer.empty()) onLine(buffer);

    int status = pclose(fp);
    if (status == -1) return -1;
#ifdef WEXITSTATUS
    if (WIFEXITED(status)) return WEXITSTATUS(status);
#endif
    return status;
}
#endif

#ifdef GEODE_IS_WINDOWS
static std::filesystem::path resolveSystemWhereExe() {
    wchar_t sysDir[MAX_PATH]{};
    UINT const n = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return std::filesystem::path(std::wstring(sysDir, n)) / L"where.exe";
    }
    wchar_t sysRoot[MAX_PATH]{};
    DWORD const r = GetEnvironmentVariableW(L"SystemRoot", sysRoot, MAX_PATH);
    if (r > 0 && r < MAX_PATH) {
        return std::filesystem::path(std::wstring(sysRoot, r)) / L"System32" / L"where.exe";
    }
    return {};
}
#endif

static std::filesystem::path resolveScoopPath() {
#ifdef GEODE_IS_WINDOWS
    char* buf = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&buf, &len, "USERPROFILE") == 0 && buf != nullptr) {
        std::filesystem::path p = std::filesystem::path(buf) / "scoop" / "shims" / kYtDlpExeName;
        free(buf);
        return p;
    }
    if (buf) free(buf);
#endif
    return {};
}

static std::string detectYtDlp() {
    auto bundled = YtDlpBootstrap::get().bundledPath();
    if (fileExists(bundled)) {
        return paimon::paths::toUtf8(bundled);
    }

    std::vector<std::filesystem::path> candidates = {
        paimon::paths::toStdPath(Mod::get()->getConfigDir()) / "yt-dlp" / kYtDlpExeName,
        paimon::paths::toStdPath(Mod::get()->getConfigDir()) / kYtDlpExeName,
#ifdef GEODE_IS_WINDOWS
        std::filesystem::path("C:/ProgramData/chocolatey/bin") / kYtDlpExeName,
        std::filesystem::path("C:/Python311/Scripts") / kYtDlpExeName,
        std::filesystem::path("C:/Python312/Scripts") / kYtDlpExeName,
#else
        std::filesystem::path("/usr/local/bin") / kYtDlpExeName,
        std::filesystem::path("/usr/bin") / kYtDlpExeName,
        std::filesystem::path("/opt/homebrew/bin") / kYtDlpExeName,
#endif
    };

    for (const auto& c : candidates) {
        if (fileExists(c)) return paimon::paths::toUtf8(c);
    }

    auto scoopPath = resolveScoopPath();
    if (!scoopPath.empty() && fileExists(scoopPath)) {
        return paimon::paths::toUtf8(scoopPath);
    }

#ifdef GEODE_IS_WINDOWS
    if (auto whereExe = resolveSystemWhereExe(); !whereExe.empty() && fileExists(whereExe)) {
        std::string whereOut;
        runAndCaptureArgv({paimon::paths::toUtf8(whereExe), "yt-dlp.exe"}, [&](const std::string& line) {
            if (whereOut.empty()) whereOut = line;
        });
        if (!whereOut.empty() && fileExists(whereOut)) return whereOut;
    }
#else
    std::string whichOut;
    runAndCapture("which yt-dlp", [&](const std::string& line) {
        if (whichOut.empty()) whichOut = line;
    });
    if (!whichOut.empty() && fileExists(whichOut)) return whichOut;
#endif

    return "";
}

static float parseProgressLine(const std::string& line) {
    static const std::regex reProg(R"(\[download\]\s+(\d+(?:\.\d+)?)%)");
    std::smatch m;
    if (std::regex_search(line, m, reProg)) {
        auto result = geode::utils::numFromString<float>(m[1].str());
        if (result.isOk()) {
            return result.unwrap() / 100.f;
        }
    }
    return -1.f;
}

}

std::string YtDlpDownloader::locateBinary() {
    auto now = std::chrono::steady_clock::now();
    if (!m_cachedBinary.empty() &&
        std::chrono::duration_cast<std::chrono::seconds>(now - m_cachedBinaryAt).count() < 60) {
        return m_cachedBinary;
    }
    m_cachedBinary = detectYtDlp();
    m_cachedBinaryAt = now;
    return m_cachedBinary;
}

bool YtDlpDownloader::isAvailable() {
    return !locateBinary().empty();
}

std::filesystem::path YtDlpDownloader::prepareCoverForDisplay(
    std::filesystem::path const& coverPath,
    std::filesystem::path const& ffmpegPath
) {
    auto const extension = geode::utils::string::toLower(
        paimon::paths::toUtf8(coverPath.extension()));
    if (extension != ".webp") return coverPath;

    auto pngPath = coverPath;
    pngPath.replace_extension(".png");
    if (fileExists(pngPath)) return pngPath;
    if (!fileExists(coverPath) || !fileExists(ffmpegPath) || paimon::isRuntimeShuttingDown()) {
        return coverPath;
    }

    // publish only a complete conversion; concurrent requests use separate outputs.
    static std::atomic<std::uint64_t> sequence{0};
    auto temporary = pngPath;
    temporary += fmt::format(".{}-{}.tmp.png",
        std::chrono::steady_clock::now().time_since_epoch().count(), sequence.fetch_add(1));
    std::vector<std::string> argv = {
        paimon::paths::toUtf8(ffmpegPath), "-nostdin", "-hide_banner", "-loglevel", "error",
        "-y", "-i", paimon::paths::toUtf8(coverPath),
        "-frames:v", "1", "-update", "1", paimon::paths::toUtf8(temporary)
    };
    auto const exitCode = runAndCaptureArgv(argv, [](std::string const& line) {
        log::debug("[yt-dlp] cover conversion: {}", line);
    }, 30'000);

    std::error_code ec;
    if (exitCode != 0 || !fileExists(temporary)) {
        std::filesystem::remove(temporary, ec);
        log::warn("[yt-dlp] could not convert cover '{}' to PNG (exit {})",
            paimon::paths::toUtf8(coverPath), exitCode);
        return coverPath;
    }
    std::filesystem::rename(temporary, pngPath, ec);
    if (ec) {
        log::warn("[yt-dlp] could not publish PNG cover: {}", ec.message());
        std::filesystem::remove(temporary, ec);
        return fileExists(pngPath) ? pngPath : coverPath;
    }
    log::info("[yt-dlp] prepared PNG cover '{}'", paimon::paths::toUtf8(pngPath));
    return pngPath;
}

void YtDlpDownloader::download(
    const std::string& url,
    const std::string& trackId,
    YtDlpProgressCallback onProgress,
    YtDlpCompleteCallback onComplete
) {
    auto binary = locateBinary();
    if (binary.empty()) {
        Loader::get()->queueInMainThread([onComplete, trackId]() {
            YtDlpResult r;
            r.trackId = trackId;
            r.error = "__NEED_YTDLP__";
            if (onComplete) onComplete(std::move(r));
        });
        return;
    }

    // audio conversion requires the bundled ffmpeg path.
    auto& ffmpeg = FfmpegBootstrap::get();
    if (!ffmpeg.exists()) {
        Loader::get()->queueInMainThread([onComplete, trackId]() {
            YtDlpResult r;
            r.trackId = trackId;
            r.error = "__NEED_FFMPEG__";
            if (onComplete) onComplete(std::move(r));
        });
        return;
    }

    auto ffmpegBinary = ffmpeg.bundledPath();
    auto ffmpegPath = paimon::paths::toUtf8(ffmpegBinary);

    if (url.empty() || url.front() == '-') {
        Loader::get()->queueInMainThread([onComplete, trackId]() {
            YtDlpResult r;
            r.trackId = trackId;
            r.error = "invalid url";
            if (onComplete) onComplete(std::move(r));
        });
        return;
    }

    auto& lib = MenuMusicLibrary::get();
    auto tracksDir = lib.getTracksDir();
    auto coversDir = lib.getCoversDir();

    std::string formatChoice = Mod::get()->getSavedValue<std::string>(
        "menuMusicDownloadFormat", "mp3");
    // this mod exposes only the formats supported by its fmod path.
    if (formatChoice != "mp3" && formatChoice != "m4a") {
        formatChoice = "mp3";
    }

    std::string expectedExt;
    if (formatChoice == "mp3") {
        expectedExt = ".mp3";
    } else {
        expectedExt = ".m4a";
    }

    std::string formatSelector;
    std::string audioFormatArg;
    if (formatChoice == "mp3") {
        formatSelector = "bestaudio/best";
        audioFormatArg = "mp3";
    } else {
        formatSelector = "bestaudio[ext=m4a]/bestaudio/best";
        audioFormatArg = "m4a";
    }

    std::string templatePath =
        paimon::paths::toUtf8(tracksDir / (trackId + ".%(ext)s"));

    // keep user-controlled values in argv; neither platform path invokes a shell.
    std::vector<std::string> argv = {
        binary,
        "--ignore-config",
        "--no-playlist",
        "-f", formatSelector,
        "-x",
        "--audio-format", audioFormatArg,
        "--audio-quality", "0",
        "--ffmpeg-location", ffmpegPath,
        "--write-thumbnail",
        "--convert-thumbnails", "png",
        "--write-info-json",
        "--no-warnings",
        "--newline",
        "--progress",
        "-o", templatePath,
        "--",
        url,
    };

    log::info("[yt-dlp] starting download. trackId={}, url='{}', format={}",
        trackId, url, formatChoice);

    m_activeJobs.fetch_add(1, std::memory_order_relaxed);

    paimon::ThreadTracker::get().spawn([this, argv, trackId, url, tracksDir, coversDir, expectedExt, formatChoice, ffmpegBinary,
                 onProgress, onComplete]() mutable {
        geode::utils::thread::setName("Paimon YT-DLP Worker");
        if (paimon::isRuntimeShuttingDown()) {
            m_activeJobs.fetch_sub(1, std::memory_order_relaxed);
            return;
        }

        YtDlpResult result;
        result.trackId = trackId;

        std::string lastMeaningfulLine;
        std::string lastErrorLine;

        // prevent a hung yt-dlp process from blocking shutdown.
        constexpr int kDownloadTimeoutMs = 5 * 60 * 1000;
        int exitCode = runAndCaptureArgv(argv, [&](const std::string& line) {
            log::debug("[yt-dlp] {}", line);

            float pct = parseProgressLine(line);
            if (pct >= 0.f) {
                if (onProgress) {
                    if (paimon::isRuntimeShuttingDown()) return;
                    Loader::get()->queueInMainThread([onProgress, pct, line]() {
                        if (paimon::isRuntimeShuttingDown()) return;
                        if (onProgress) onProgress(YtDlpProgress{"downloading", pct, line});
                    });
                }
                return;
            }

            if (!line.empty()) {
                auto trimmed = line;
                while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == ' '))
                    trimmed.pop_back();
                if (trimmed.empty()) return;

                lastMeaningfulLine = trimmed;
                if (trimmed.find("ERROR") != std::string::npos ||
                    trimmed.find("error:") != std::string::npos ||
                    trimmed.starts_with("usage:")) {
                    lastErrorLine = trimmed;
                }
            }
        }, kDownloadTimeoutMs);

        result.exitCode = exitCode;

        std::filesystem::path foundAudio;
        std::filesystem::path foundIntermediate;
        std::filesystem::path foundCover;
        std::string foundCoverExt;
        std::filesystem::path foundInfoJson;
        {
            static const std::array<std::string_view, 7> kFinalAudio = {
                ".mp3", ".m4a", ".opus", ".ogg", ".oga", ".wav", ".flac"
            };
            static const std::array<std::string_view, 4> kImgExts = {
                ".jpg", ".jpeg", ".png", ".webp"
            };
            std::error_code ec;
            log::debug("[yt-dlp] scanning {} for stem '{}' (expected {})",
                paimon::paths::toUtf8(tracksDir), trackId, expectedExt);
            for (std::filesystem::directory_iterator paimonDirIt(tracksDir, ec), paimonDirEnd; paimonDirIt != paimonDirEnd; paimonDirIt.increment(ec)) {
                auto& e = *paimonDirIt;
                if (paimon::isRuntimeShuttingDown()) {
                    m_activeJobs.fetch_sub(1, std::memory_order_relaxed);
                    return;
                }
                if (!e.is_regular_file()) continue;
                const auto& entryPath = e.path();
                // pathtostring preserves non-ascii names on windows.
                auto stem = paimon::paths::toUtf8(entryPath.stem());
                bool stemMatches =
                    (stem == trackId) ||
                    (stem.size() > trackId.size() &&
                     stem.compare(0, trackId.size(), trackId) == 0 &&
                     (stem[trackId.size()] == '.' || stem[trackId.size()] == '_'));
                if (!stemMatches) continue;

                auto ext = geode::utils::string::toLower(
                    paimon::paths::toUtf8(entryPath.extension()));
                log::debug("[yt-dlp] found file: {} (ext={})",
                    paimon::paths::toUtf8(entryPath), ext);

                bool isFinalAudio = std::find(kFinalAudio.begin(), kFinalAudio.end(), ext)
                    != kFinalAudio.end();
                bool isImg = std::find(kImgExts.begin(), kImgExts.end(), ext)
                    != kImgExts.end();

                const bool stemEndsInfo = stem.size() > 5 &&
                    stem.compare(stem.size() - 5, 5, ".info") == 0;
                const bool isInfoJson = (ext == ".json") &&
                    (stem == (trackId + ".info") || stemEndsInfo);

                if (isInfoJson) {
                    foundInfoJson = entryPath;
                } else if (isFinalAudio) {
                    if (ext == expectedExt) {
                        foundAudio = entryPath;
                    } else if (foundAudio.empty()) {
                        foundAudio = entryPath;
                    }
                } else if (isImg) {
                    foundCover = entryPath;
                    foundCoverExt = ext;
                } else {
                    foundIntermediate = entryPath;
                }
            }
        }

        if (paimon::isRuntimeShuttingDown()) {
            m_activeJobs.fetch_sub(1, std::memory_order_relaxed);
            return;
        }

        std::string metaTitle;
        std::string metaArtist;
        if (!foundInfoJson.empty()) {
            auto raw = geode::utils::file::readString(paimon::paths::toSdkPath(foundInfoJson)).unwrapOr("");
            if (!raw.empty()) {
                auto parsed = matjson::parse(raw);
                if (parsed.isOk()) {
                    auto root = parsed.unwrap();
                    auto str = [&](const char* key) -> std::string {
                        if (!root.contains(key)) return "";
                        auto v = root[key];
                        if (!v.isString()) return "";
                        return v.asString().unwrapOr("");
                    };
                    metaTitle = str("track");
                    if (metaTitle.empty()) metaTitle = str("title");
                    metaArtist = str("artist");
                    if (metaArtist.empty()) metaArtist = str("creator");
                    if (metaArtist.empty()) metaArtist = str("channel");
                    if (metaArtist.empty()) metaArtist = str("uploader");
                }
            }
            std::error_code rm;
            std::filesystem::remove(foundInfoJson, rm);
        }

        if (paimon::isRuntimeShuttingDown()) {
            m_activeJobs.fetch_sub(1, std::memory_order_relaxed);
            return;
        }

        auto sanitizeFsName = [](std::string in) {
            static const std::string banned = "<>:\"/\\|?*";
            for (auto& c : in) {
                unsigned char uc = static_cast<unsigned char>(c);
                if (uc < 32) c = ' ';
                else if (banned.find(c) != std::string::npos) c = '_';
            }
            std::string out;
            out.reserve(in.size());
            bool prevSpace = false;
            for (char c : in) {
                if (c == ' ' || c == '\t') {
                     if (!prevSpace) out.push_back(' ');
                     prevSpace = true;
                } else {
                     out.push_back(c);
                     prevSpace = false;
                }
            }
            while (!out.empty() && (out.front() == ' ' || out.front() == '.')) {
                out.erase(out.begin());
            }
            while (!out.empty() && (out.back() == ' ' || out.back() == '.')) {
                out.pop_back();
            }
            if (out.size() > 120) out.resize(120);
            return out;
        };

        // route through utf-16 on windows so non-ascii names survive.
        auto utf8ToPath = [](const std::string& s) -> std::filesystem::path {
#ifdef GEODE_IS_WINDOWS
            return std::filesystem::path(geode::utils::string::utf8ToWide(s));
#else
            return std::filesystem::path(s);
#endif
        };

        if (!foundAudio.empty() && !metaTitle.empty()) {
            std::string niceStem = sanitizeFsName(metaTitle);
            if (!metaArtist.empty()) {
                std::string niceArtist = sanitizeFsName(metaArtist);
                if (!niceArtist.empty()) {
                    niceStem = fmt::format("{} - {}", niceStem, niceArtist);
                }
            }
            niceStem = sanitizeFsName(niceStem);

            if (!niceStem.empty()) {
                const auto niceStemFs = utf8ToPath(niceStem);
                const auto extFs = foundAudio.extension();
                auto newAudio = foundAudio.parent_path() / (niceStemFs.native() + extFs.native());

                std::error_code existsEc;
                if (std::filesystem::exists(newAudio, existsEc)) {
                    const std::string altStem = niceStem + "_" + trackId;
                    const auto altStemFs = utf8ToPath(altStem);
                    newAudio = foundAudio.parent_path() / (altStemFs.native() + extFs.native());
                }
                std::error_code mv;
                std::filesystem::rename(foundAudio, newAudio, mv);
                if (!mv) {
                    log::info("[yt-dlp] renamed audio to '{}'",
                        paimon::paths::toUtf8(newAudio.filename()));

                    if (!foundCover.empty()) {
                        const auto coverExtFs = foundCover.extension();
                        auto newCover = foundCover.parent_path() /
                            (niceStemFs.native() + coverExtFs.native());
                        std::error_code mv2;
                        std::filesystem::rename(foundCover, newCover, mv2);
                        if (!mv2) {
                            foundCover = newCover;
                        }
                    }

                    foundAudio = newAudio;
                } else {
                    log::warn("[yt-dlp] rename failed ({}), keeping original name",
                        mv.message());
                }
            }
        }

        if (paimon::isRuntimeShuttingDown()) {
            m_activeJobs.fetch_sub(1, std::memory_order_relaxed);
            return;
        }

        if (!foundCover.empty()) {
            std::error_code mv;
            std::filesystem::create_directories(coversDir, mv);
            std::string coverStem = paimon::paths::toUtf8(foundAudio.stem());
            if (coverStem.empty()) coverStem = trackId;
            const auto coverStemFs = utf8ToPath(coverStem);
            const auto coverExtFs = utf8ToPath(foundCoverExt);
            auto finalCover = coversDir / (coverStemFs.native() + coverExtFs.native());
            std::error_code existsEc;
            if (std::filesystem::exists(finalCover, existsEc)) {
                const std::string altStem = coverStem + "_" + trackId;
                const auto altStemFs = utf8ToPath(altStem);
                finalCover = coversDir / (altStemFs.native() + coverExtFs.native());
            }
            std::filesystem::rename(foundCover, finalCover, mv);
            if (!mv) {
                foundCover = finalCover;
            }
            foundCover = prepareCoverForDisplay(foundCover, ffmpegBinary);
        }

        if (!foundIntermediate.empty()) {
            std::error_code rm;
            std::filesystem::remove(foundIntermediate, rm);
            log::debug("[yt-dlp] cleaned up intermediate file: {}",
                paimon::paths::toUtf8(foundIntermediate));
        }

        // a valid output file counts as success despite nonzero warning exits.
        std::error_code finalEc;
        const bool audioExists = !foundAudio.empty() &&
            std::filesystem::exists(foundAudio, finalEc);
        if (audioExists) {
            result.success = true;
            result.audioPath = paimon::paths::toUtf8(foundAudio);
            result.coverPath = foundCover.empty()
                ? std::string{}
                : paimon::paths::toUtf8(foundCover);
            result.displayName = !metaTitle.empty()
                ? metaTitle
                : paimon::paths::toUtf8(foundAudio.stem());
            result.artist = metaArtist;
        } else {
            result.success = false;
            std::string msg = lastErrorLine.empty() ? lastMeaningfulLine : lastErrorLine;
            if (msg.empty()) {
                msg = fmt::format(
                    "yt-dlp finished (exit {}) but no {} file was produced. "
                    "The conversion to {} (via ffmpeg) may have failed. "
                    "Check the Geode debug log for full output.",
                    exitCode, expectedExt, formatChoice);
            } else if (exitCode != 0) {
                msg = fmt::format("[exit {}] {}", exitCode, msg);
            }
            result.error = msg;
            log::warn("[yt-dlp] download failed. exit={}, last='{}', err='{}'",
                exitCode, lastMeaningfulLine, lastErrorLine);
        }

        m_activeJobs.fetch_sub(1, std::memory_order_relaxed);

        if (paimon::isRuntimeShuttingDown()) return;

        Loader::get()->queueInMainThread([onComplete, result = std::move(result)]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            if (onComplete) onComplete(std::move(result));
        });
    });
}

}
