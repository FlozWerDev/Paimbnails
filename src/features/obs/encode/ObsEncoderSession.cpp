#include "ObsEncoderSession.hpp"
#include "../core/ObsCapabilities.hpp"
#include "../core/ObsUtils.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../features/menu-music/services/FfmpegBootstrap.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/ThreadTracker.hpp"

#include <Geode/loader/Log.hpp>
#include <Geode/loader/Mod.hpp>
#include <libyuv/convert_from_argb.h>

#ifdef GEODE_IS_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#elif defined(GEODE_IS_ANDROID)
#include "ObsEncoderAndroid.hpp"
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
#include "../platform/ObsAppleBridge.hpp"
#endif

#if defined(GEODE_IS_MACOS)
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

using namespace geode::prelude;

namespace paimon::obs {

struct ObsEncoderSession::NativeImpl {
#ifdef GEODE_IS_ANDROID
    std::unique_ptr<ObsEncoderAndroid> android;
    bool useHevc = false;
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    std::unique_ptr<AppleAssetWriterEncoder> apple;
#endif
};

namespace {

#ifdef GEODE_IS_WINDOWS
std::wstring utf8ToWide(std::string const& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (len <= 1) return {};
    std::wstring out(static_cast<size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
    return out;
}

std::wstring quoteArg(std::wstring_view arg) {
    std::wstring out;
    out.push_back(L'"');
    size_t bs = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++bs;
        } else if (ch == L'"') {
            out.append(bs * 2 + 1, L'\\');
            out.push_back(L'"');
            bs = 0;
        } else {
            if (bs > 0) {
                out.append(bs, L'\\');
                bs = 0;
            }
            out.push_back(ch);
        }
    }
    if (bs > 0) out.append(bs * 2, L'\\');
    out.push_back(L'"');
    return out;
}

std::filesystem::path findFfmpegExe() {
    std::error_code ec;
    auto bundled = paimon::menumusic::FfmpegBootstrap::get().bundledPath();
    if (!bundled.empty() && std::filesystem::is_regular_file(bundled, ec)) {
        return bundled;
    }
    wchar_t buf[MAX_PATH] = {};
    DWORD n = SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, buf, nullptr);
    if (n > 0 && n < MAX_PATH) {
        return std::filesystem::path(buf);
    }
    return {};
}

bool isRunningUnderWine() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version") != nullptr;
}

bool waitNamedPipeConnect(HANDLE pipe, HANDLE proc, std::atomic<bool> const& stop, DWORD timeoutMs) {
    if (!pipe || pipe == INVALID_HANDLE_VALUE) return false;
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return false;
    OVERLAPPED ov{};
    ov.hEvent = ev;
    BOOL ok = ConnectNamedPipe(pipe, &ov);
    if (!ok) {
        DWORD err = GetLastError();
        if (err == ERROR_PIPE_CONNECTED) {
            CloseHandle(ev);
            return true;
        }
        if (err != ERROR_IO_PENDING) {
            CloseHandle(ev);
            return false;
        }
        auto const deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        HANDLE waitHandles[2] = {ev, proc};
        DWORD const handleCount = proc ? 2 : 1;
        while (true) {
            if (stop.load(std::memory_order_acquire)) {
                CancelIoEx(pipe, &ov);
                WaitForSingleObject(ev, INFINITE);
                CloseHandle(ev);
                return false;
            }
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                CancelIoEx(pipe, &ov);
                WaitForSingleObject(ev, INFINITE);
                CloseHandle(ev);
                return false;
            }
            DWORD const remMs = static_cast<DWORD>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            DWORD const sliceMs = std::min<DWORD>(50, std::max<DWORD>(1, remMs));
            DWORD const wr = WaitForMultipleObjects(handleCount, waitHandles, FALSE, sliceMs);
            if (wr == WAIT_OBJECT_0) {
                break;
            }
            if (wr != WAIT_TIMEOUT) {
                CancelIoEx(pipe, &ov);
                WaitForSingleObject(ev, INFINITE);
                CloseHandle(ev);
                return false;
            }
        }
        DWORD dummy = 0;
        ok = GetOverlappedResult(pipe, &ov, &dummy, FALSE);
    }
    CloseHandle(ev);
    return ok != FALSE;
}

bool runHiddenCommand(std::wstring const& cmdLine, std::string* capturedOutput = nullptr, DWORD timeoutMs = 4000) {
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE rPipe = nullptr, wPipe = nullptr;
    if (!CreatePipe(&rPipe, &wPipe, &sa, 0)) return false;
    SetHandleInformation(rPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wPipe;
    si.hStdError = wPipe;

    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmdLine;
    BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wPipe);
    if (!ok) {
        CloseHandle(rPipe);
        return false;
    }

    std::string out;
    char tmp[2048];
    auto const deadline = GetTickCount64() + timeoutMs;
    bool timedOut = false;
    for (;;) {
        DWORD avail = 0;
        while (PeekNamedPipe(rPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD const want = std::min<DWORD>(avail, static_cast<DWORD>(sizeof(tmp)));
            DWORD bytesRead = 0;
            if (!ReadFile(rPipe, tmp, want, &bytesRead, nullptr) || bytesRead == 0) break;
            if (capturedOutput) out.append(tmp, bytesRead);
            avail -= bytesRead;
        }
        DWORD const wait = WaitForSingleObject(pi.hProcess, 10);
        if (wait == WAIT_OBJECT_0) break;
        if (GetTickCount64() >= deadline) {
            timedOut = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 200);
            break;
        }
    }
    CloseHandle(rPipe);

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (capturedOutput) *capturedOutput = std::move(out);
    return !timedOut && exitCode == 0;
}

bool writeOverlappedPipe(HANDLE pipe, void const* data, size_t size, std::atomic<bool> const& stop) {
    if (!pipe || pipe == INVALID_HANDLE_VALUE || !data || size == 0) return false;
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return false;
    auto const* bytes = static_cast<uint8_t const*>(data);
    size_t off = 0;
    bool success = true;
    while (off < size && !stop.load(std::memory_order_acquire)) {
        DWORD const chunk = static_cast<DWORD>(std::min<size_t>(size - off, 256 * 1024));
        ResetEvent(ev);
        OVERLAPPED ov{};
        ov.hEvent = ev;
        BOOL const started = WriteFile(pipe, bytes + off, chunk, nullptr, &ov);
        if (!started && GetLastError() != ERROR_IO_PENDING) {
            success = false;
            break;
        }
        while (WaitForSingleObject(ev, 50) == WAIT_TIMEOUT) {
            if (stop.load(std::memory_order_acquire)) {
                CancelIoEx(pipe, &ov);
                WaitForSingleObject(ev, INFINITE);
                success = false;
                break;
            }
        }
        if (!success) break;
        DWORD written = 0;
        if (!GetOverlappedResult(pipe, &ov, &written, FALSE) || written == 0) {
            success = false;
            break;
        }
        off += written;
    }
    CloseHandle(ev);
    return success && off == size;
}

bool testFfmpegEncoderInit(std::wstring const& ffExe, char const* codec) {
    std::wstring cmd = quoteArg(ffExe) +
        L" -v error -f lavfi -i nullsrc=s=256x256:d=0.04 -frames:v 1 -pix_fmt nv12 -c:v " +
        utf8ToWide(codec) + L" -f null -";
    return runHiddenCommand(cmd, nullptr, 3500);
}

struct MfFallbackState {
    bool comInit = false;
    bool mfInit = false;
    IMFSinkWriter* writer = nullptr;
    DWORD videoStreamIdx = 0;
    DWORD audioStreamIdx = 0;
    bool audioStreamActive = false;
    LONGLONG videoTime100ns = 0;
    LONGLONG audioTime100ns = 0;
    LONGLONG frameDur100ns = 166667;
    int width = 0;
    int height = 0;
};

void destroyMfState(MfFallbackState*& st) {
    if (!st) return;
    if (st->writer) {
        st->writer->Finalize();
        st->writer->Release();
        st->writer = nullptr;
    }
    if (st->mfInit) MFShutdown();
    if (st->comInit) CoUninitialize();
    delete st;
    st = nullptr;
}
#endif // GEODE_IS_WINDOWS

#if defined(GEODE_IS_MACOS)
std::filesystem::path findPosixFfmpeg() {
    std::error_code ec;
    auto bundled = paimon::menumusic::FfmpegBootstrap::get().bundledPath();
    if (!bundled.empty() && std::filesystem::is_regular_file(bundled, ec)) {
        return bundled;
    }
    char const* candidates[] = {
        "/opt/homebrew/bin/ffmpeg",
        "/usr/local/bin/ffmpeg",
        "/usr/bin/ffmpeg",
        "/bin/ffmpeg",
    };
    for (char const* c : candidates) {
        if (std::filesystem::is_regular_file(c, ec)) return std::filesystem::path(c);
    }
    if (char const* pathEnv = std::getenv("PATH")) {
        std::string_view sv(pathEnv);
        size_t pos = 0;
        while (pos < sv.size()) {
            size_t next = sv.find(':', pos);
            std::string_view dir = (next == std::string_view::npos) ? sv.substr(pos) : sv.substr(pos, next - pos);
            if (!dir.empty()) {
                auto p = std::filesystem::path(dir) / "ffmpeg";
                if (std::filesystem::is_regular_file(p, ec)) return p;
            }
            if (next == std::string_view::npos) break;
            pos = next + 1;
        }
    }
    return {};
}

bool runPosixCommand(std::vector<std::string> const& argv, std::string* capturedOutput = nullptr) {
    if (argv.empty()) return false;
    int pipeFds[2] = {-1, -1};
    if (::pipe(pipeFds) != 0) return false;

    // Build argv before fork: allocating in a multithreaded child can deadlock.
    std::vector<char*> cArgs;
    cArgs.reserve(argv.size() + 1);
    for (auto const& s : argv) cArgs.push_back(const_cast<char*>(s.c_str()));
    cArgs.push_back(nullptr);

    pid_t pid = ::fork();
    if (pid == 0) {
        ::dup2(pipeFds[1], STDOUT_FILENO);
        ::dup2(pipeFds[1], STDERR_FILENO);
        ::close(pipeFds[0]);
        ::close(pipeFds[1]);
        ::execv(argv[0].c_str(), cArgs.data());
        ::_exit(127);
    }
    ::close(pipeFds[1]);
    if (pid < 0) {
        ::close(pipeFds[0]);
        return false;
    }

    std::string out;
    char tmp[2048];
    auto const deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
    bool timedOut = false;
    for (;;) {
        auto const now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            timedOut = true;
            ::kill(pid, SIGKILL);
            break;
        }
        int const waitMs = static_cast<int>(std::min<int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count(), 50));
        struct pollfd pfd{};
        pfd.fd = pipeFds[0];
        pfd.events = POLLIN;
        int const pr = ::poll(&pfd, 1, std::max(1, waitMs));
        if (pr > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t const n = ::read(pipeFds[0], tmp, sizeof(tmp));
            if (n > 0) {
                if (capturedOutput) out.append(tmp, static_cast<size_t>(n));
                continue;
            }
            if (n == 0) break;
        }
        if (pr < 0 && errno != EINTR) break;
        int status = 0;
        pid_t const w = ::waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            while (::read(pipeFds[0], tmp, sizeof(tmp)) > 0) {}
            break;
        }
    }
    ::close(pipeFds[0]);

    int status = 0;
    ::waitpid(pid, &status, 0);
    if (capturedOutput) *capturedOutput = std::move(out);
    return !timedOut && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool writePosixFd(int fd, void const* data, size_t size, std::atomic<bool> const& stop) {
    if (fd < 0 || !data || size == 0) return false;
    auto const* bytes = static_cast<uint8_t const*>(data);
    size_t off = 0;
    while (off < size && !stop.load(std::memory_order_acquire)) {
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        int pr = ::poll(&pfd, 1, 50);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (pr == 0) continue;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return false;

        ssize_t w = ::write(fd, bytes + off, size - off);
        if (w < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            return false;
        }
        off += static_cast<size_t>(w);
    }
    return off == size;
}
#endif // MACOS || LINUX

#if !defined(GEODE_IS_ANDROID) && !defined(GEODE_IS_IOS)
std::vector<std::string> buildFfmpegArgs(
    SessionStartRequest const& req,
    ObsConfig const& cfg,
    EncoderProbeResult const& probe,
    std::string const& vidInput,
    std::string const& audInput,
    bool multiTrack,
    int w,
    int h,
    std::string& outCodecName
) {
    EncoderBackend chosen = (cfg.video.encoder == EncoderBackend::Auto)
        ? probe.bestDetected
        : cfg.video.encoder;

    if (req.stream && (chosen == EncoderBackend::NvencHevc || chosen == EncoderBackend::NvencAv1 ||
                       chosen == EncoderBackend::AmfHevc || chosen == EncoderBackend::QsvHevc ||
                       chosen == EncoderBackend::VideoToolboxHevc)) {
        if (chosen == EncoderBackend::NvencHevc || chosen == EncoderBackend::NvencAv1) chosen = EncoderBackend::NvencH264;
        else if (chosen == EncoderBackend::AmfHevc) chosen = EncoderBackend::AmfH264;
        else if (chosen == EncoderBackend::QsvHevc) chosen = EncoderBackend::QsvH264;
        else chosen = EncoderBackend::VideoToolboxH264;
    }

    char const* codec = encoderFfmpegCodec(chosen);
    outCodecName = codec;

    int const fps = cfg.video.fps;
    int const gop = std::max(fps, fps * cfg.video.keyframeIntervalSec);
    int const bitrate = req.stream ? cfg.stream.streamBitrateKbps : cfg.video.bitrateKbps;

    std::vector<std::string> args;
    auto push = [&](std::string s) { args.push_back(std::move(s)); };

    push("-hide_banner");
    push("-y");
    push("-loglevel"); push("warning");

    push("-thread_queue_size"); push("128");
    push("-f"); push("rawvideo");
    push("-pix_fmt"); push("nv12");
    push("-s"); push(fmt::format("{}x{}", w, h));
    push("-r"); push(std::to_string(fps));
    push("-i"); push(vidInput);

    push("-thread_queue_size"); push("256");
    push("-f"); push("f32le");
    push("-ar"); push("48000");
    push("-ac"); push(multiTrack ? "8" : "2");
    push("-i"); push(audInput);

    if (multiTrack) {
        push("-filter_complex");
        push("[1:a]pan=stereo|c0=c0|c1=c1[a0];"
             "[1:a]pan=stereo|c0=c2|c1=c3[a1];"
             "[1:a]pan=stereo|c0=c4|c1=c5[a2];"
             "[1:a]pan=stereo|c0=c6|c1=c7[a3]");
        push("-map"); push("0:v:0");
        push("-map"); push("[a0]");
        push("-map"); push("[a1]");
        push("-map"); push("[a2]");
        push("-map"); push("[a3]");
    } else {
        push("-map"); push("0:v:0");
        push("-map"); push("1:a:0");
    }

    push("-c:v"); push(codec);
    push("-pix_fmt"); push("nv12");
    push("-g"); push(std::to_string(gop));
    push("-keyint_min"); push(std::to_string(gop));
    push("-colorspace"); push("bt709");
    push("-color_primaries"); push("bt709");
    push("-color_trc"); push("bt709");

    std::string_view codecSv(codec);
    if (codecSv.find("_nvenc") != std::string_view::npos) {
        char const* p = (cfg.video.qualityPreset == EncoderQualityPreset::Fastest) ? "p1"
                      : (cfg.video.qualityPreset == EncoderQualityPreset::Quality ? "p6" : "p4");
        push("-preset"); push(p);
        push("-tune"); push("ll");
        push("-bf"); push(std::to_string((req.stream && cfg.stream.lowLatency) ? 0 : cfg.video.bFrames));
        if (cfg.video.rateControl == RateControl::CQP && !req.stream) {
            push("-rc"); push("constqp");
            push("-qp"); push(std::to_string(cfg.video.cqp));
        } else if (cfg.video.rateControl == RateControl::CBR || req.stream) {
            push("-rc"); push("cbr");
            push("-b:v"); push(fmt::format("{}k", bitrate));
            push("-maxrate"); push(fmt::format("{}k", bitrate));
            push("-bufsize"); push(fmt::format("{}k", bitrate * 2));
        } else {
            push("-rc"); push("vbr");
            push("-b:v"); push(fmt::format("{}k", bitrate));
            push("-maxrate"); push(fmt::format("{}k", bitrate * 3 / 2));
            push("-bufsize"); push(fmt::format("{}k", bitrate * 2));
        }
    } else if (codecSv.find("_amf") != std::string_view::npos) {
        char const* q = (cfg.video.qualityPreset == EncoderQualityPreset::Fastest) ? "speed"
                      : (cfg.video.qualityPreset == EncoderQualityPreset::Quality ? "quality" : "balanced");
        push("-quality"); push(q);
        if (cfg.video.rateControl == RateControl::CQP && !req.stream) {
            push("-rc"); push("cqp");
            push("-qp_i"); push(std::to_string(cfg.video.cqp));
            push("-qp_p"); push(std::to_string(cfg.video.cqp));
        } else {
            push("-rc"); push((cfg.video.rateControl == RateControl::CBR || req.stream) ? "cbr" : "vbr_latency");
            push("-b:v"); push(fmt::format("{}k", bitrate));
            push("-maxrate"); push(fmt::format("{}k", bitrate));
        }
    } else if (codecSv.find("_qsv") != std::string_view::npos) {
        push("-preset"); push("faster");
        push("-b:v"); push(fmt::format("{}k", bitrate));
    } else if (codecSv.find("_videotoolbox") != std::string_view::npos) {
        push("-realtime"); push("1");
        push("-b:v"); push(fmt::format("{}k", bitrate));
        push("-maxrate"); push(fmt::format("{}k", bitrate * 3 / 2));
    } else if (codecSv == "libx264") {
        char const* preset = (cfg.video.qualityPreset == EncoderQualityPreset::Fastest) ? "ultrafast"
                           : (cfg.video.qualityPreset == EncoderQualityPreset::Quality ? "fast" : "veryfast");
        push("-preset"); push(preset);
        push("-tune"); push("zerolatency");
        if (cfg.video.rateControl == RateControl::CQP && !req.stream) {
            push("-crf"); push(std::to_string(cfg.video.cqp));
        } else {
            push("-b:v"); push(fmt::format("{}k", bitrate));
            push("-maxrate"); push(fmt::format("{}k", bitrate));
            push("-bufsize"); push(fmt::format("{}k", bitrate * 2));
        }
    } else {
        push("-b:v"); push(fmt::format("{}k", bitrate));
    }

    push("-c:a"); push("aac");
    push("-b:a"); push(fmt::format("{}k", cfg.audio.audioBitrateKbps));
    push("-ar"); push("48000");
    push("-ac"); push("2");
    push("-flags"); push("+global_header");

    int outCount = (req.record ? 1 : 0) + (req.stream ? 1 : 0) + (req.replay ? 1 : 0);
    std::string streamUrl = cfg.stream.serverUrl;
    if (!cfg.stream.streamKey.empty() && streamUrl.find(cfg.stream.streamKey) == std::string::npos) {
        if (!streamUrl.empty() && streamUrl.back() != '/' && cfg.stream.service != StreamService::SRT) {
            streamUrl.push_back('/');
        }
        streamUrl += cfg.stream.streamKey;
    }

    if (outCount == 1) {
        if (req.record) {
            if (cfg.video.container == OutputContainer::MKV) {
                push("-f"); push("matroska");
            } else if (cfg.video.container == OutputContainer::MOV) {
                push("-f"); push("mov");
                push("-movflags"); push("+faststart");
            } else {
                push("-f"); push("mp4");
                push("-movflags"); push("frag_keyframe+empty_moov+default_base_moof");
            }
            push(paimon::paths::toUtf8(req.recordOutputPath));
        } else if (req.stream) {
            push("-f"); push(cfg.stream.service == StreamService::SRT ? "mpegts" : "flv");
            push(streamUrl);
        } else {
            push("-f"); push("mp4");
            push("-movflags"); push("frag_keyframe+empty_moov+default_base_moof");
            push("pipe:1");
        }
    } else {
        std::vector<std::string> teeParts;
        if (req.record) {
            std::string f = (cfg.video.container == OutputContainer::MKV)
                ? "f=matroska"
                : (cfg.video.container == OutputContainer::MOV
                    ? "f=mov"
                    : "f=mp4:movflags=frag_keyframe+empty_moov+default_base_moof");
            teeParts.push_back("[" + f + "]" + sanitizeTeeArg(paimon::paths::toUtf8(req.recordOutputPath)));
        }
        if (req.stream) {
            std::string f = (cfg.stream.service == StreamService::SRT)
                ? "f=mpegts:onfail=ignore"
                : "f=flv:onfail=ignore";
            teeParts.push_back("[" + f + "]" + sanitizeTeeArg(streamUrl));
        }
        if (req.replay) {
            teeParts.push_back("[f=mp4:movflags=frag_keyframe+empty_moov+default_base_moof]pipe\\:1");
        }
        std::string teeUri;
        for (size_t i = 0; i < teeParts.size(); ++i) {
            if (i > 0) teeUri += "|";
            teeUri += teeParts[i];
        }
        push("-f"); push("tee");
        push(teeUri);
    }

    return args;
}
#endif

} // namespace

EncoderProbeResult ObsEncoderSession::probeEncoders(bool forceRefresh) {
    static std::mutex s_probeMutex;
    static EncoderProbeResult s_cached;
    static bool s_probed = false;

    std::lock_guard<std::mutex> lock(s_probeMutex);
    if (s_probed && !forceRefresh) return s_cached;

    EncoderProbeResult res;
#if defined(GEODE_IS_WINDOWS)
    auto ffPath = findFfmpegExe();
    if (!ffPath.empty()) {
        res.ffmpegAvailable = true;
        res.ffmpegPath = paimon::paths::toUtf8(ffPath);
        std::wstring ffW = ffPath.wstring();

        std::string encList;
        runHiddenCommand(quoteArg(ffW) + L" -hide_banner -encoders", &encList, 3000);

        auto tryHw = [&](EncoderBackend b, char const* codec) {
            if (encList.find(codec) != std::string::npos && testFfmpegEncoderInit(ffW, codec)) {
                res.availableEncoders.push_back(b);
                return true;
            }
            return false;
        };

        tryHw(EncoderBackend::NvencH264, "h264_nvenc");
        tryHw(EncoderBackend::NvencHevc, "hevc_nvenc");
        tryHw(EncoderBackend::NvencAv1, "av1_nvenc");
        tryHw(EncoderBackend::AmfH264, "h264_amf");
        tryHw(EncoderBackend::AmfHevc, "hevc_amf");
        tryHw(EncoderBackend::QsvH264, "h264_qsv");
        tryHw(EncoderBackend::QsvHevc, "hevc_qsv");
        if (!isRunningUnderWine()) {
            tryHw(EncoderBackend::MediaFoundation, "h264_mf");
        }
        if (encList.find("libx264") != std::string::npos) {
            res.availableEncoders.push_back(EncoderBackend::X264);
        }

        res.bestDetected = !res.availableEncoders.empty() ? res.availableEncoders.front() : EncoderBackend::X264;
        log::info("[ObsEncoder] Probed FFmpeg ({}) -> best={}", res.ffmpegPath, encoderFfmpegCodec(res.bestDetected));
    } else {
        res.availableEncoders.push_back(EncoderBackend::MediaFoundation);
        res.bestDetected = EncoderBackend::MediaFoundation;
    }
#elif defined(GEODE_IS_MACOS)
    auto ffPath = findPosixFfmpeg();
    if (!ffPath.empty()) {
        res.ffmpegAvailable = true;
        res.ffmpegPath = paimon::paths::toUtf8(ffPath);
        std::string encList;
        runPosixCommand({res.ffmpegPath, "-hide_banner", "-encoders"}, &encList);
        if (encList.find("h264_videotoolbox") != std::string::npos) {
            res.availableEncoders.push_back(EncoderBackend::VideoToolboxH264);
        }
        if (encList.find("hevc_videotoolbox") != std::string::npos) {
            res.availableEncoders.push_back(EncoderBackend::VideoToolboxHevc);
        }
        if (encList.find("libx264") != std::string::npos) {
            res.availableEncoders.push_back(EncoderBackend::X264);
        }
        res.bestDetected = !res.availableEncoders.empty() ? res.availableEncoders.front() : EncoderBackend::VideoToolboxH264;
    } else {
        res.availableEncoders.push_back(EncoderBackend::VideoToolboxH264);
        res.availableEncoders.push_back(EncoderBackend::VideoToolboxHevc);
        res.bestDetected = EncoderBackend::VideoToolboxH264;
    }
#elif defined(GEODE_IS_IOS)
    res.availableEncoders.push_back(EncoderBackend::VideoToolboxH264);
    res.availableEncoders.push_back(EncoderBackend::VideoToolboxHevc);
    res.bestDetected = EncoderBackend::VideoToolboxH264;
#elif defined(GEODE_IS_ANDROID)
    res.availableEncoders.push_back(EncoderBackend::AndroidMediaCodecH264);
    res.availableEncoders.push_back(EncoderBackend::AndroidMediaCodecHevc);
    res.bestDetected = EncoderBackend::AndroidMediaCodecH264;
#else
    auto ffPath = findPosixFfmpeg();
    if (!ffPath.empty()) {
        res.ffmpegAvailable = true;
        res.ffmpegPath = paimon::paths::toUtf8(ffPath);
        std::string encList;
        runPosixCommand({res.ffmpegPath, "-hide_banner", "-encoders"}, &encList);
        if (encList.find("h264_nvenc") != std::string::npos) res.availableEncoders.push_back(EncoderBackend::NvencH264);
        if (encList.find("hevc_nvenc") != std::string::npos) res.availableEncoders.push_back(EncoderBackend::NvencHevc);
        if (encList.find("libx264") != std::string::npos) res.availableEncoders.push_back(EncoderBackend::X264);
        res.bestDetected = !res.availableEncoders.empty() ? res.availableEncoders.front() : EncoderBackend::X264;
    }
#endif

    s_cached = res;
    s_probed = true;
    return res;
}

bool ObsEncoderSession::isFfmpegInstalled() {
    return probeEncoders(false).ffmpegAvailable;
}

ObsEncoderSession::ObsEncoderSession() = default;

ObsEncoderSession::~ObsEncoderSession() {
    shutdown();
}

void ObsEncoderSession::setLastError(std::string err) {
    std::lock_guard<std::mutex> lock(m_errMutex);
    m_lastError = std::move(err);
}

std::string ObsEncoderSession::lastError() const {
    std::lock_guard<std::mutex> lock(m_errMutex);
    if (!m_lastError.empty()) return m_lastError;
#ifdef GEODE_IS_ANDROID
    if (m_native && m_native->android) return m_native->android->streamError();
#endif
    return m_lastError;
}

bool ObsEncoderSession::isStreaming() const {
    if (!m_streaming.load(std::memory_order_acquire) || !m_running.load(std::memory_order_acquire)) {
        return false;
    }
#ifdef GEODE_IS_ANDROID
    if (m_native && m_native->android) {
        return m_native->android->streamError().empty();
    }
#endif
    return true;
}

bool ObsEncoderSession::isReconnecting() const {
#ifdef GEODE_IS_ANDROID
    if (m_native && m_native->android && m_native->android->isRtmpReconnecting()) return true;
#endif
    return m_reconnecting.load(std::memory_order_acquire);
}

int ObsEncoderSession::reconnectAttempts() const {
#ifdef GEODE_IS_ANDROID
    if (m_native && m_native->android && m_native->android->isRtmpReconnecting()) {
        return m_native->android->rtmpReconnectAttempts();
    }
#endif
    return m_reconnectAttempts.load(std::memory_order_relaxed);
}

bool ObsEncoderSession::stopStreamingNative() {
#ifdef GEODE_IS_ANDROID
    if (m_backendMode == BackendMode::AndroidMediaCodec && m_native && m_native->android) {
        m_native->android->stopRtmp();
        m_streaming.store(false, std::memory_order_release);
        m_req.stream = false;
        return true;
    }
#endif
    return false;
}

void ObsEncoderSession::setActiveCodecName(std::string name) {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    m_activeCodecName = std::move(name);
}

std::string ObsEncoderSession::activeEncoderName() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_activeCodecName;
}

std::filesystem::path ObsEncoderSession::currentRecordPath() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_recordPath;
}

void ObsEncoderSession::setPaused(bool paused) {
    std::lock_guard<std::mutex> lock(m_pauseMutex);
    bool prev = m_paused.exchange(paused, std::memory_order_acq_rel);
    if (prev == paused) return;
    auto now = std::chrono::steady_clock::now();
    if (paused) {
        m_pauseBeginTp = now;
    } else {
        m_pausedAccumSec += std::chrono::duration<double>(now - m_pauseBeginTp).count();
    }
}

double ObsEncoderSession::recordElapsedSec() const {
    if (!m_recording.load(std::memory_order_relaxed)) return 0.0;
    std::lock_guard<std::mutex> lock(m_pauseMutex);
    auto now = std::chrono::steady_clock::now();
    double raw = std::chrono::duration<double>(now - m_startTp).count();
    double paused = m_pausedAccumSec;
    if (m_paused.load(std::memory_order_relaxed)) {
        paused += std::chrono::duration<double>(now - m_pauseBeginTp).count();
    }
    return std::max(0.0, raw - paused);
}

double ObsEncoderSession::streamElapsedSec() const {
    if (!m_streaming.load(std::memory_order_relaxed)) return 0.0;
    return std::max(0.0, std::chrono::duration<double>(
        std::chrono::steady_clock::now() - m_streamStartTp).count());
}

double ObsEncoderSession::replayBufferedSec() const {
    if (m_backendMode == BackendMode::AndroidMediaCodec) {
        return m_packetRing.bufferedDurationSec();
    }
    return m_replayRing.bufferedDurationSec();
}

uint64_t ObsEncoderSession::replayRamBytes() const {
    if (m_backendMode == BackendMode::AndroidMediaCodec) {
        return m_packetRing.bufferedBytes();
    }
    return m_replayRing.bufferedBytes();
}

void ObsEncoderSession::convertRgbaToNv12(uint8_t const* rgba, int w, int h, uint8_t* nv12Out) {
    uint8_t* dstY = nv12Out;
    uint8_t* dstUV = nv12Out + static_cast<size_t>(w) * static_cast<size_t>(h);
    libyuv::ABGRToNV12(rgba, w * 4, dstY, w, dstUV, w, w, h);
}

bool ObsEncoderSession::start(SessionStartRequest const& req, ObsConfig const& cfg, ObsAudioEngine& audio) {
    stop();
    setLastError("");

    if (!req.record && !req.stream && !req.replay) return false;

    m_cfg = cfg;
    m_cfg.ensureDefaults();
    m_req = req;
    m_encW = (req.width >= 320) ? (req.width & ~1) : m_cfg.video.width;
    m_encH = (req.height >= 240) ? (req.height & ~1) : m_cfg.video.height;
    m_multiTrackActive = m_cfg.audio.multiTrackAudio && req.record && !req.stream && !req.replay &&
                         platformCaps().supportsMultiTrackAudio;
    {
        std::lock_guard<std::mutex> lock(m_metaMutex);
        m_recordPath = req.recordOutputPath;
    }

    if (req.record && !req.recordOutputPath.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(req.recordOutputPath.parent_path(), ec);
    }

    m_replayRing.reset();
    m_replayRing.configure(
        static_cast<double>(m_cfg.clips.replaySeconds),
        static_cast<size_t>(m_cfg.clips.maxClipRamMB) * 1024ull * 1024ull
    );
    m_packetRing.reset();
    m_packetRing.configure(
        static_cast<double>(m_cfg.clips.replaySeconds),
        static_cast<size_t>(m_cfg.clips.maxClipRamMB) * 1024ull * 1024ull
    );

    m_encodedFrames.store(0, std::memory_order_relaxed);
    m_droppedFrames.store(0, std::memory_order_relaxed);
    m_outputBytes.store(0, std::memory_order_relaxed);
    m_encodedFps.store(0.f, std::memory_order_relaxed);
    m_encodeAvgMs.store(0.f, std::memory_order_relaxed);
    m_currentBitrateKbps.store(0.f, std::memory_order_relaxed);
    m_reconnectAttempts.store(0, std::memory_order_relaxed);
    m_autoLimitReached.store(false, std::memory_order_relaxed);
    m_ffmpegBroken.store(false, std::memory_order_relaxed);
    m_reconnecting.store(false, std::memory_order_relaxed);
    m_paused.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(m_pauseMutex);
        m_pausedAccumSec = 0.0;
        m_startTp = std::chrono::steady_clock::now();
        m_streamStartTp = m_startTp;
    }

    m_backendMode = BackendMode::None;
    m_usingMfFallback.store(false, std::memory_order_relaxed);
    auto probe = probeEncoders(false);
    bool started = false;

#if defined(GEODE_IS_ANDROID)
    started = startAndroidEncoder(req, m_cfg);
    if (started) m_backendMode = BackendMode::AndroidMediaCodec;
#elif defined(GEODE_IS_IOS)
    if (req.record && !req.stream && !req.replay) {
        started = startAppleEncoder(req, m_cfg);
        if (started) m_backendMode = BackendMode::AppleAssetWriter;
    }
#else
    if (probe.ffmpegAvailable && m_cfg.video.encoder != EncoderBackend::MediaFoundation) {
        started = startFfmpegPipeline(req, m_cfg, probe);
        if (!started && m_cfg.video.encoder == EncoderBackend::Auto && probe.bestDetected != EncoderBackend::X264) {
            log::warn("[ObsEncoder] Auto encoder failed, retrying FFmpeg with libx264");
            auto x264Probe = probe;
            x264Probe.bestDetected = EncoderBackend::X264;
            started = startFfmpegPipeline(req, m_cfg, x264Probe);
        }
        if (started) m_backendMode = BackendMode::FfmpegPipe;
    }
#if defined(GEODE_IS_WINDOWS)
    if (!started && req.record && !req.stream &&
        !(probe.ffmpegAvailable && m_cfg.video.encoder != EncoderBackend::MediaFoundation && isRunningUnderWine())) {
        std::string const prevErr = lastError();
        log::info("[ObsEncoder] Using native Windows Media Foundation H.264 fallback");
        m_usingMfFallback.store(true, std::memory_order_relaxed);
        started = startMediaFoundationFallback(req, m_cfg);
        if (started) {
            m_backendMode = BackendMode::WinMediaFoundation;
        } else if (!prevErr.empty()) {
            setLastError(prevErr);
        }
    }
#elif defined(GEODE_IS_MACOS)
    if (!started && req.record && !req.stream && !req.replay) {
        started = startAppleEncoder(req, m_cfg);
        if (started) m_backendMode = BackendMode::AppleAssetWriter;
    }
#endif
#endif

    if (!started) {
#if !defined(GEODE_IS_ANDROID) && !defined(GEODE_IS_IOS)
        if (req.stream && !probe.ffmpegAvailable) {
            setLastError("FFmpeg is required for live streaming. Install FFmpeg in Output tab.");
        } else
#endif
        if (lastError().empty()) {
            setLastError("Failed to initialize video encoder.");
        }
        return false;
    }

    m_recording.store(req.record, std::memory_order_release);
    m_streaming.store(req.stream, std::memory_order_release);
    m_replayActive.store(req.replay, std::memory_order_release);
    m_stopRequested.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);

    m_audioEngine = &audio;
    m_audioConsumer = audio.createConsumer();
    audio.start(m_cfg.audio);

    m_videoThread = std::thread([this, cfgCopy = m_cfg]() {
        try {
            videoWorkerLoop(cfgCopy);
        } catch (std::exception const& e) {
            setLastError(std::string("Video encoder thread exception: ") + e.what());
            m_running.store(false, std::memory_order_release);
        } catch (...) {
            setLastError("Video encoder thread unknown exception");
            m_running.store(false, std::memory_order_release);
        }
    });
    auto consumer = m_audioConsumer;
    m_audioThread = std::thread([this, consumer, cfgCopy = m_cfg]() {
        try {
            audioWorkerLoop(consumer.get(), cfgCopy);
        } catch (std::exception const& e) {
            setLastError(std::string("Audio encoder thread exception: ") + e.what());
        } catch (...) {
            setLastError("Audio encoder thread unknown exception");
        }
    });
    return true;
}

bool ObsEncoderSession::startAndroidEncoder(SessionStartRequest const& req, ObsConfig const& cfg) {
#ifdef GEODE_IS_ANDROID
    if (!m_native) m_native = std::make_unique<NativeImpl>();
    m_native->android = std::make_unique<ObsEncoderAndroid>();
    bool const useHevc = !req.stream && (cfg.video.encoder == EncoderBackend::AndroidMediaCodecHevc);
    m_native->useHevc = useHevc;

    std::filesystem::path recPath;
    if (req.record) {
        recPath = req.recordOutputPath;
        if (recPath.extension() != ".mp4") {
            recPath.replace_extension(".mp4");
            std::lock_guard<std::mutex> lock(m_metaMutex);
            m_recordPath = recPath;
        }
    }

    std::string rtmpUrl = req.stream ? cfg.stream.serverUrl : std::string();
    std::string rtmpKey = req.stream ? cfg.stream.streamKey : std::string();
    bool ok = m_native->android->start(
        recPath, m_encW, m_encH, cfg.video.fps,
        cfg.video.bitrateKbps, cfg.audio.audioBitrateKbps,
        cfg.video.keyframeIntervalSec, useHevc,
        req.replay ? &m_packetRing : nullptr,
        rtmpUrl, rtmpKey, cfg.stream.autoReconnect, cfg.stream.maxReconnectRetries
    );
    if (!ok) {
        setLastError(m_native->android->lastError());
        m_native->android.reset();
        return false;
    }
    setActiveCodecName(useHevc ? "MediaCodec HEVC" : "MediaCodec H.264");
    return true;
#else
    (void)req;
    (void)cfg;
    return false;
#endif
}

bool ObsEncoderSession::startAppleEncoder(SessionStartRequest const& req, ObsConfig const& cfg) {
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    if (!m_native) m_native = std::make_unique<NativeImpl>();
    m_native->apple = std::make_unique<AppleAssetWriterEncoder>();
    bool const useHevc = (cfg.video.encoder == EncoderBackend::VideoToolboxHevc);
    bool const isMov = (cfg.video.container == OutputContainer::MOV);

    std::filesystem::path outPath = req.recordOutputPath;
    if (!isMov && outPath.extension() != ".mp4") {
        outPath.replace_extension(".mp4");
        std::lock_guard<std::mutex> lock(m_metaMutex);
        m_recordPath = outPath;
    }

    bool ok = m_native->apple->start(
        outPath, m_encW, m_encH, cfg.video.fps,
        cfg.video.bitrateKbps, cfg.audio.audioBitrateKbps,
        useHevc, isMov
    );
    if (!ok) {
        setLastError(m_native->apple->lastError());
        m_native->apple.reset();
        return false;
    }
    setActiveCodecName(useHevc ? "VideoToolbox HEVC" : "VideoToolbox H.264");
    return true;
#else
    (void)req;
    (void)cfg;
    return false;
#endif
}

bool ObsEncoderSession::startFfmpegPipeline(
    SessionStartRequest const& req,
    ObsConfig const& cfg,
    EncoderProbeResult const& probe
) {
#if defined(GEODE_IS_WINDOWS)
    static std::atomic<uint64_t> s_pipeSeq{1};
    uint64_t const seq = s_pipeSeq.fetch_add(1, std::memory_order_relaxed);
    DWORD const pid = GetCurrentProcessId();

    std::wstring vidPipeName = L"\\\\.\\pipe\\paimon_obs_v_" + std::to_wstring(pid) + L"_" + std::to_wstring(seq);
    std::wstring audPipeName = L"\\\\.\\pipe\\paimon_obs_a_" + std::to_wstring(pid) + L"_" + std::to_wstring(seq);

    HANDLE vidPipe = CreateNamedPipeW(
        vidPipeName.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_WAIT, 1,
        16 * 1024 * 1024, 0, 0, nullptr);
    HANDLE audPipe = CreateNamedPipeW(
        audPipeName.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_WAIT, 1,
        1024 * 1024, 0, 0, nullptr);

    if (vidPipe == INVALID_HANDLE_VALUE || audPipe == INVALID_HANDLE_VALUE) {
        if (vidPipe != INVALID_HANDLE_VALUE) CloseHandle(vidPipe);
        if (audPipe != INVALID_HANDLE_VALUE) CloseHandle(audPipe);
        setLastError("Failed to create Win32 encoder pipes.");
        return false;
    }

    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE outR = nullptr, outW = nullptr, errR = nullptr, errW = nullptr;
    if (!CreatePipe(&outR, &outW, &sa, 4 * 1024 * 1024) ||
        !CreatePipe(&errR, &errW, &sa, 64 * 1024)) {
        if (outR) CloseHandle(outR);
        if (outW) CloseHandle(outW);
        if (errR) CloseHandle(errR);
        if (errW) CloseHandle(errW);
        CloseHandle(vidPipe);
        CloseHandle(audPipe);
        setLastError("Failed to create stdout/stderr pipes.");
        return false;
    }
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0);

    std::string codecName;
    auto argList = buildFfmpegArgs(
        req, cfg, probe,
        paimon::paths::toUtf8(std::filesystem::path(vidPipeName)),
        paimon::paths::toUtf8(std::filesystem::path(audPipeName)),
        m_multiTrackActive, m_encW, m_encH, codecName
    );
    setActiveCodecName(codecName);

    std::wstring cmdLine = quoteArg(paimon::paths::fromUtf8(probe.ffmpegPath).wstring());
    for (auto const& a : argList) {
        cmdLine += L" ";
        cmdLine += quoteArg(utf8ToWide(a));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = outW;
    si.hStdError = errW;

    PROCESS_INFORMATION pi{};
    BOOL created = CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(outW);
    CloseHandle(errW);

    if (!created) {
        CloseHandle(outR);
        CloseHandle(errR);
        CloseHandle(vidPipe);
        CloseHandle(audPipe);
        setLastError("CreateProcessW failed for ffmpeg.exe");
        return false;
    }
    CloseHandle(pi.hThread);

    if (!waitNamedPipeConnect(vidPipe, pi.hProcess, m_stopRequested, 4000)) {
        CloseHandle(vidPipe);
        CloseHandle(audPipe);
        DWORD exitCode = 0;
        if (GetExitCodeProcess(pi.hProcess, &exitCode) && exitCode == STILL_ACTIVE) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 500);
        }
        CloseHandle(pi.hProcess);
        CloseHandle(outR);

        std::string errText;
        DWORD avail = 0;
        while (errText.size() < 4096 && PeekNamedPipe(errR, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char buf[512];
            DWORD toRead = static_cast<DWORD>(std::min<size_t>(sizeof(buf), 4096 - errText.size()));
            DWORD got = 0;
            if (!ReadFile(errR, buf, toRead, &got, nullptr) || got == 0) break;
            errText.append(buf, got);
        }
        CloseHandle(errR);

        while (!errText.empty() && (errText.back() == '\n' || errText.back() == '\r' || errText.back() == ' ')) {
            errText.pop_back();
        }
        if (!errText.empty()) {
            log::warn("[ObsEncoder] FFmpeg startup failed (codec={}): {}", codecName, errText);
            std::string lastLine = errText;
            auto nl = errText.find_last_of("\r\n");
            if (nl != std::string::npos && nl + 1 < errText.size()) {
                lastLine = errText.substr(nl + 1);
            }
            if (lastLine.size() > 140) lastLine.resize(140);
            setLastError(fmt::format("FFmpeg failed ({}): {}", codecName, lastLine));
        } else {
            setLastError("FFmpeg exited before connecting to media pipes.");
        }
        return false;
    }

    m_audioPipeConnected.store(false, std::memory_order_release);
    m_processHandle = pi.hProcess;
    m_videoPipe = vidPipe;
    m_audioPipe = audPipe;
    m_stdoutRead = outR;
    m_stderrRead = errR;
    m_ffmpegBroken.store(false, std::memory_order_relaxed);

    if (req.replay) {
        m_stdoutThread = std::thread([this]() { stdoutReplayReaderLoop(); });
    } else {
        CloseHandle(outR);
        m_stdoutRead = nullptr;
    }
    m_stderrThread = std::thread([this]() { stderrMonitorLoop(); });
    return true;
#elif defined(GEODE_IS_MACOS)
    ::signal(SIGPIPE, SIG_IGN);
    static std::atomic<uint64_t> s_posixSeq{1};
    uint64_t const seq = s_posixSeq.fetch_add(1, std::memory_order_relaxed);

    auto* mod = Mod::get();
    auto base = mod ? paimon::paths::toStdPath(mod->getSaveDir()) : std::filesystem::temp_directory_path();
    m_fifoDir = base / "obs" / "tmp" / fmt::format("{}_{}", static_cast<int>(::getpid()), seq);
    std::error_code ec;
    std::filesystem::create_directories(m_fifoDir, ec);
    m_videoFifoPath = m_fifoDir / "vid.yuv";
    m_audioFifoPath = m_fifoDir / "aud.pcm";

    if (::mkfifo(m_videoFifoPath.c_str(), 0600) != 0 || ::mkfifo(m_audioFifoPath.c_str(), 0600) != 0) {
        std::filesystem::remove_all(m_fifoDir, ec);
        setLastError("Failed to create POSIX FIFOs for FFmpeg.");
        return false;
    }

    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (::pipe(outPipe) != 0 || ::pipe(errPipe) != 0) {
        if (outPipe[0] >= 0) { ::close(outPipe[0]); ::close(outPipe[1]); }
        if (errPipe[0] >= 0) { ::close(errPipe[0]); ::close(errPipe[1]); }
        std::filesystem::remove_all(m_fifoDir, ec);
        setLastError("Failed to create stdout/stderr pipes.");
        return false;
    }

    std::string codecName;
    auto argList = buildFfmpegArgs(
        req, cfg, probe,
        m_videoFifoPath.string(),
        m_audioFifoPath.string(),
        m_multiTrackActive, m_encW, m_encH, codecName
    );
    setActiveCodecName(codecName);

    std::vector<std::string> fullArgv;
    fullArgv.push_back(probe.ffmpegPath);
    fullArgv.insert(fullArgv.end(), argList.begin(), argList.end());
    std::vector<char*> fullArgvPtrs;
    fullArgvPtrs.reserve(fullArgv.size() + 1);
    for (auto const& s : fullArgv) fullArgvPtrs.push_back(const_cast<char*>(s.c_str()));
    fullArgvPtrs.push_back(nullptr);

    pid_t pid = ::fork();
    if (pid == 0) {
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        ::close(outPipe[0]);
        ::close(outPipe[1]);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        ::execv(probe.ffmpegPath.c_str(), fullArgvPtrs.data());
        ::_exit(127);
    }

    ::close(outPipe[1]);
    ::close(errPipe[1]);
    if (pid < 0) {
        ::close(outPipe[0]);
        ::close(errPipe[0]);
        std::filesystem::remove_all(m_fifoDir, ec);
        setLastError("fork() failed for FFmpeg.");
        return false;
    }

    auto openFifoNonBlocking = [&](std::filesystem::path const& p) -> int {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (std::chrono::steady_clock::now() < deadline) {
            int fd = ::open(p.c_str(), O_WRONLY | O_NONBLOCK);
            if (fd >= 0) return fd;
            if (errno != ENXIO && errno != EINTR) return -1;
            int st = 0;
            if (::waitpid(pid, &st, WNOHANG) == pid) return -1;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return -1;
    };

    int vFd = openFifoNonBlocking(m_videoFifoPath);
    int aFd = (vFd >= 0) ? openFifoNonBlocking(m_audioFifoPath) : -1;
    if (vFd < 0 || aFd < 0) {
        if (vFd >= 0) ::close(vFd);
        if (aFd >= 0) ::close(aFd);
        ::kill(pid, SIGKILL);
        int st = 0;
        ::waitpid(pid, &st, 0);
        ::close(outPipe[0]);
        ::close(errPipe[0]);
        std::filesystem::remove_all(m_fifoDir, ec);
        setLastError("FFmpeg exited before opening media FIFOs.");
        return false;
    }

    m_childPid = static_cast<int>(pid);
    m_videoFd = vFd;
    m_audioFd = aFd;
    m_stdoutFd = outPipe[0];
    m_stderrFd = errPipe[0];
    m_ffmpegBroken.store(false, std::memory_order_relaxed);

    if (req.replay) {
        m_stdoutThread = std::thread([this]() { stdoutReplayReaderLoop(); });
    } else {
        ::close(m_stdoutFd);
        m_stdoutFd = -1;
    }
    m_stderrThread = std::thread([this]() { stderrMonitorLoop(); });
    return true;
#else
    (void)req;
    (void)cfg;
    (void)probe;
    return false;
#endif
}

void ObsEncoderSession::teardownFfmpegHandles() {
#ifdef GEODE_IS_WINDOWS
    {
        std::lock_guard<std::mutex> lock(m_pipeVideoMutex);
        if (m_videoPipe) {
            FlushFileBuffers(static_cast<HANDLE>(m_videoPipe));
            CloseHandle(static_cast<HANDLE>(m_videoPipe));
            m_videoPipe = nullptr;
        }
    }
    {
        bool const wasAudioConnected = m_audioPipeConnected.exchange(false, std::memory_order_acq_rel);
        std::lock_guard<std::mutex> lock(m_pipeAudioMutex);
        if (m_audioPipe) {
            if (wasAudioConnected) {
                FlushFileBuffers(static_cast<HANDLE>(m_audioPipe));
            }
            CloseHandle(static_cast<HANDLE>(m_audioPipe));
            m_audioPipe = nullptr;
        }
    }
    if (m_processHandle) {
        HANDLE proc = static_cast<HANDLE>(m_processHandle);
        m_processHandle = nullptr;
        auto reap = [proc]() {
            WaitForSingleObject(proc, 4000);
            DWORD exitCode = 0;
            if (GetExitCodeProcess(proc, &exitCode) && exitCode == STILL_ACTIVE) {
                TerminateProcess(proc, 0);
                WaitForSingleObject(proc, 500);
            }
            CloseHandle(proc);
        };
        if (!paimon::ThreadTracker::get().spawnWithPolicy(
                "ObsFfmpegReap", paimon::ThreadTracker::ShutdownPolicy::BestEffort, reap)) {
            reap();
        }
    }
    if (m_stdoutThread.joinable()) m_stdoutThread.join();
    if (m_stderrThread.joinable()) m_stderrThread.join();
    if (m_stdoutRead) { CloseHandle(static_cast<HANDLE>(m_stdoutRead)); m_stdoutRead = nullptr; }
    if (m_stderrRead) { CloseHandle(static_cast<HANDLE>(m_stderrRead)); m_stderrRead = nullptr; }
#elif defined(GEODE_IS_MACOS)
    {
        std::lock_guard<std::mutex> lock(m_pipeVideoMutex);
        if (m_videoFd >= 0) { ::close(m_videoFd); m_videoFd = -1; }
    }
    {
        std::lock_guard<std::mutex> lock(m_pipeAudioMutex);
        if (m_audioFd >= 0) { ::close(m_audioFd); m_audioFd = -1; }
    }
    if (m_stdoutThread.joinable()) m_stdoutThread.join();
    if (m_stderrThread.joinable()) m_stderrThread.join();
    if (m_stdoutFd >= 0) { ::close(m_stdoutFd); m_stdoutFd = -1; }
    if (m_stderrFd >= 0) { ::close(m_stderrFd); m_stderrFd = -1; }
    if (m_childPid > 0) {
        int const pid = m_childPid;
        m_childPid = -1;
        auto fifoDir = m_fifoDir;
        m_fifoDir.clear();
        auto reap = [pid, fifoDir]() {
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            int st = 0;
            bool exited = false;
            while (std::chrono::steady_clock::now() < deadline) {
                if (::waitpid(static_cast<pid_t>(pid), &st, WNOHANG) == pid) {
                    exited = true;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            if (!exited) {
                ::kill(static_cast<pid_t>(pid), SIGTERM);
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                if (::waitpid(static_cast<pid_t>(pid), &st, WNOHANG) != pid) {
                    ::kill(static_cast<pid_t>(pid), SIGKILL);
                    ::waitpid(static_cast<pid_t>(pid), &st, 0);
                }
            }
            if (!fifoDir.empty()) {
                std::error_code ec;
                std::filesystem::remove_all(fifoDir, ec);
            }
        };
        if (!paimon::ThreadTracker::get().spawnWithPolicy(
                "ObsFfmpegReap", paimon::ThreadTracker::ShutdownPolicy::BestEffort, reap)) {
            reap();
        }
    } else if (!m_fifoDir.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(m_fifoDir, ec);
        m_fifoDir.clear();
    }
#endif
}

bool ObsEncoderSession::tryReconnectStream() {
    if (!m_req.stream || m_req.record || !m_cfg.stream.autoReconnect) return false;
    int const maxRetries = m_cfg.stream.maxReconnectRetries;
    if (maxRetries <= 0) return false;

    m_reconnecting.store(true, std::memory_order_release);
    auto probe = probeEncoders(false);
    if (!probe.ffmpegAvailable) {
        m_reconnecting.store(false, std::memory_order_release);
        return false;
    }

    for (int attempt = 1; attempt <= maxRetries && !m_stopRequested.load(std::memory_order_acquire); ++attempt) {
        m_reconnectAttempts.store(attempt, std::memory_order_relaxed);
        teardownFfmpegHandles();

        int const waitSec = std::min(15, attempt * 2);
        for (int s = 0; s < waitSec * 10 && !m_stopRequested.load(std::memory_order_acquire); ++s) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (m_stopRequested.load(std::memory_order_acquire)) break;

        if (startFfmpegPipeline(m_req, m_cfg, probe)) {
            m_reconnecting.store(false, std::memory_order_release);
            m_ffmpegBroken.store(false, std::memory_order_relaxed);
            setLastError("");
            return true;
        }
    }

    m_reconnecting.store(false, std::memory_order_release);
    return false;
}

bool ObsEncoderSession::startMediaFoundationFallback(SessionStartRequest const& req, ObsConfig const& cfg) {
#ifdef GEODE_IS_WINDOWS
    auto* st = new MfFallbackState();
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    st->comInit = SUCCEEDED(hr);
    if (FAILED(MFStartup(MF_VERSION))) {
        destroyMfState(st);
        setLastError("MFStartup failed");
        return false;
    }
    st->mfInit = true;
    st->width = m_encW;
    st->height = m_encH;
    st->frameDur100ns = 10000000LL / std::max(1, cfg.video.fps);

    std::filesystem::path mp4Path = req.recordOutputPath;
    if (mp4Path.extension() != ".mp4") {
        mp4Path.replace_extension(".mp4");
        std::lock_guard<std::mutex> lock(m_metaMutex);
        m_recordPath = mp4Path;
    }

    auto tryOpenWriter = [&](BOOL hwTransforms) -> bool {
        HRESULT hrFail = S_OK;
        char const* failStep = nullptr;
        auto logFail = [&]() {
            log::warn(
                "[ObsEncoder] MediaFoundation {} failed (hw={}, hr=0x{:08X})",
                failStep ? failStep : "unknown",
                hwTransforms ? 1 : 0,
                static_cast<uint32_t>(hrFail)
            );
        };

        IMFAttributes* attrs = nullptr;
        MFCreateAttributes(&attrs, 1);
        if (attrs) {
            attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hwTransforms);
        }
        HRESULT hrW = MFCreateSinkWriterFromURL(mp4Path.wstring().c_str(), nullptr, attrs, &st->writer);
        if (attrs) attrs->Release();
        if (FAILED(hrW) || !st->writer) {
            failStep = "MFCreateSinkWriterFromURL";
            hrFail = hrW;
            logFail();
            return false;
        }

        IMFMediaType* outVid = nullptr;
        MFCreateMediaType(&outVid);
        outVid->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outVid->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        outVid->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(cfg.video.bitrateKbps * 1000));
        outVid->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(outVid, MF_MT_FRAME_SIZE, static_cast<UINT32>(st->width), static_cast<UINT32>(st->height));
        MFSetAttributeRatio(outVid, MF_MT_FRAME_RATE, static_cast<UINT32>(cfg.video.fps), 1);
        MFSetAttributeRatio(outVid, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        HRESULT hrAdd = st->writer->AddStream(outVid, &st->videoStreamIdx);
        outVid->Release();
        if (FAILED(hrAdd)) {
            failStep = "AddStream(H264)";
            hrFail = hrAdd;
            logFail();
            return false;
        }

        IMFMediaType* inVid = nullptr;
        MFCreateMediaType(&inVid);
        inVid->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inVid->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        inVid->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(inVid, MF_MT_FRAME_SIZE, static_cast<UINT32>(st->width), static_cast<UINT32>(st->height));
        MFSetAttributeRatio(inVid, MF_MT_FRAME_RATE, static_cast<UINT32>(cfg.video.fps), 1);
        MFSetAttributeRatio(inVid, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        HRESULT hrIn = st->writer->SetInputMediaType(st->videoStreamIdx, inVid, nullptr);
        inVid->Release();
        if (FAILED(hrIn)) {
            failStep = "SetInputMediaType(NV12)";
            hrFail = hrIn;
            logFail();
            return false;
        }

        IMFMediaType* outAud = nullptr;
        MFCreateMediaType(&outAud);
        outAud->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        outAud->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        outAud->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        outAud->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        outAud->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        outAud->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, static_cast<UINT32>(cfg.audio.audioBitrateKbps * 125));
        if (SUCCEEDED(st->writer->AddStream(outAud, &st->audioStreamIdx))) {
            IMFMediaType* inAud = nullptr;
            MFCreateMediaType(&inAud);
            inAud->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            inAud->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            inAud->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
            inAud->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
            inAud->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            inAud->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
            inAud->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 48000 * 4);
            if (SUCCEEDED(st->writer->SetInputMediaType(st->audioStreamIdx, inAud, nullptr))) {
                st->audioStreamActive = true;
            }
            inAud->Release();
        }
        outAud->Release();

        HRESULT hrBegin = st->writer->BeginWriting();
        if (FAILED(hrBegin)) {
            failStep = "BeginWriting";
            hrFail = hrBegin;
            logFail();
            return false;
        }
        return true;
    };

    bool ok = tryOpenWriter(TRUE);
    if (!ok) {
        if (st->writer) {
            st->writer->Release();
            st->writer = nullptr;
        }
        ok = tryOpenWriter(FALSE);
    }

    if (!ok) {
        destroyMfState(st);
        if (isRunningUnderWine()) {
            setLastError("Wine/Proton requires FFmpeg. Open Output tab -> Install.");
        } else {
            setLastError("MediaFoundation SinkWriter failed. Open Output tab -> Install FFmpeg.");
        }
        return false;
    }

    setActiveCodecName("MediaFoundation H.264");
    m_mfState = st;
    return true;
#else
    (void)req;
    (void)cfg;
    return false;
#endif
}

void ObsEncoderSession::pushVideoFrame(CapturedFrame&& frame) {
    if (!m_running.load(std::memory_order_acquire)) return;
    if (m_paused.load(std::memory_order_relaxed)) return;

    size_t maxFrames = kMaxQueueFrames;
    if (frame.rgba && !frame.rgba->empty()) {
        constexpr size_t kQueueBudgetBytes = 48ull * 1024ull * 1024ull;
        maxFrames = std::clamp<size_t>(kQueueBudgetBytes / frame.rgba->size(), 1, kMaxQueueFrames);
    }

    std::lock_guard<std::mutex> lock(m_queueMutex);
    while (m_frameQueue.size() >= maxFrames) {
        m_frameQueue.pop_front();
        m_droppedFrames.fetch_add(1, std::memory_order_relaxed);
    }
    m_frameQueue.push_back(std::move(frame));
    m_queueCv.notify_one();
}

void ObsEncoderSession::videoWorkerLoop(ObsConfig cfg) {
    int const w = m_encW;
    int const h = m_encH;
    int const fps = std::max(15, cfg.video.fps);
    double const framePeriod = 1.0 / static_cast<double>(fps);
    size_t const nv12Bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 3 / 2;
    std::vector<uint8_t> nv12Buf(nv12Bytes);
#ifdef GEODE_IS_ANDROID
    std::vector<uint8_t> prevNv12Buf(nv12Bytes);
    bool havePrevAndroid = false;
    bool androidLastRealQueued = true;
    bool androidFirstFrame = true;
    bool androidPauseLatch = false;
    int64_t androidLastSlot = -1;
    double androidTimelineSec = 0.0;
    double androidLastSourceSec = 0.0;
#endif

    auto fpsWindowStart = std::chrono::steady_clock::now();
    auto lastSizePoll = fpsWindowStart;
    uint64_t fpsFrames = 0;
    uint64_t pacedVideoFrames = 0;
    bool havePrevNv12 = false;

    auto writeNv12Frame = [&](uint8_t const* nv12, CapturedFrame const& refFrame, uint64_t frameIdx) -> bool {
        double const ptsSec = static_cast<double>(frameIdx) / static_cast<double>(fps);

        if (m_backendMode == BackendMode::AppleAssetWriter) {
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
            if (m_native && m_native->apple) {
                return m_native->apple->pushNv12Frame(nv12, w, h, ptsSec);
            }
#else
            (void)ptsSec;
#endif
            return false;
        }
#ifdef GEODE_IS_WINDOWS
        if (m_backendMode == BackendMode::WinMediaFoundation) {
            std::lock_guard<std::mutex> mfLock(m_mfMutex);
            auto* st = static_cast<MfFallbackState*>(m_mfState);
            if (!st || !st->writer) return false;
            IMFMediaBuffer* mediaBuf = nullptr;
            bool ok = false;
            if (SUCCEEDED(MFCreateMemoryBuffer(static_cast<DWORD>(nv12Bytes), &mediaBuf)) && mediaBuf) {
                BYTE* dst = nullptr;
                if (SUCCEEDED(mediaBuf->Lock(&dst, nullptr, nullptr)) && dst) {
                    std::memcpy(dst, nv12, nv12Bytes);
                    mediaBuf->Unlock();
                    mediaBuf->SetCurrentLength(static_cast<DWORD>(nv12Bytes));
                    IMFSample* sample = nullptr;
                    if (SUCCEEDED(MFCreateSample(&sample)) && sample) {
                        sample->AddBuffer(mediaBuf);
                        sample->SetSampleTime(st->videoTime100ns);
                        sample->SetSampleDuration(st->frameDur100ns);
                        ok = SUCCEEDED(st->writer->WriteSample(st->videoStreamIdx, sample));
                        if (ok) st->videoTime100ns += st->frameDur100ns;
                        sample->Release();
                    }
                }
                mediaBuf->Release();
            }
            return ok;
        }
        if (m_backendMode == BackendMode::FfmpegPipe) {
            std::lock_guard<std::mutex> pipeLock(m_pipeVideoMutex);
            if (!m_videoPipe) return false;
            return writeOverlappedPipe(static_cast<HANDLE>(m_videoPipe), nv12, nv12Bytes, m_stopRequested);
        }
#elif defined(GEODE_IS_MACOS)
        if (m_backendMode == BackendMode::FfmpegPipe) {
            std::lock_guard<std::mutex> pipeLock(m_pipeVideoMutex);
            if (m_videoFd < 0) return false;
            return writePosixFd(m_videoFd, nv12, nv12Bytes, m_stopRequested);
        }
#endif
        (void)nv12;
        (void)refFrame;
        return false;
    };

    while (!m_stopRequested.load(std::memory_order_acquire)) {
#ifdef GEODE_IS_ANDROID
        if (m_paused.load(std::memory_order_relaxed)) androidPauseLatch = true;
#endif
        if (cfg.video.maxRecordingMinutes > 0 && m_recording.load(std::memory_order_relaxed)) {
            if (recordElapsedSec() >= static_cast<double>(cfg.video.maxRecordingMinutes) * 60.0) {
                m_autoLimitReached.store(true, std::memory_order_release);
            }
        }

        CapturedFrame frame;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_queueCv.wait_for(lock, std::chrono::milliseconds(40), [&]() {
                return m_stopRequested.load(std::memory_order_acquire) || !m_frameQueue.empty();
            });
            if (m_stopRequested.load(std::memory_order_acquire) && m_frameQueue.empty()) break;
            if (m_frameQueue.empty()) continue;
            frame = std::move(m_frameQueue.front());
            m_frameQueue.pop_front();
        }

        if (!frame.rgba || frame.width != w || frame.height != h) continue;

        auto const t0 = std::chrono::steady_clock::now();

        bool handledAndroid = false;
#ifdef GEODE_IS_ANDROID
        if (m_backendMode == BackendMode::AndroidMediaCodec && m_native && m_native->android) {
            handledAndroid = true;
            ObsEncoderAndroid& enc = *m_native->android;
            enc.convertRgbaToYuv(frame.rgba->data(), w, h, enc.isUsingI420(), nv12Buf.data());

            if (androidFirstFrame) {
                androidFirstFrame = false;
                androidTimelineSec = 0.0;
                androidPauseLatch = false;
            } else if (androidPauseLatch) {
                androidTimelineSec += framePeriod;
                androidPauseLatch = false;
            } else {
                double const delta = std::max(0.0, frame.timestampSec - androidLastSourceSec);
                androidTimelineSec += delta;
            }
            androidLastSourceSec = frame.timestampSec;

            int64_t targetSlot = static_cast<int64_t>(std::llround(androidTimelineSec * static_cast<double>(fps)));
            if (androidLastSlot < 0) targetSlot = 0;
            else if (targetSlot <= androidLastSlot) targetSlot = androidLastSlot + 1;

            int64_t const maxDupes = 8;
            if (havePrevAndroid && androidLastRealQueued && androidLastSlot >= 0) {
                int64_t dupes = targetSlot - androidLastSlot - 1;
                if (dupes > maxDupes) dupes = maxDupes;
                for (int64_t i = 0; i < dupes; ++i) {
                    int64_t const slot = androidLastSlot + 1;
                    int64_t const dupPtsUs = slot * 1'000'000LL / fps;
                    if (!enc.pushVideoNv12(prevNv12Buf.data(), w, h, dupPtsUs)) break;
                    androidLastSlot = slot;
                    ++fpsFrames;
                    m_encodedFrames.fetch_add(1, std::memory_order_relaxed);
                }
            }

            int64_t const realPtsUs = targetSlot * 1'000'000LL / fps;
            if (enc.pushVideoNv12(nv12Buf.data(), w, h, realPtsUs)) {
                androidLastSlot = targetSlot;
                ++fpsFrames;
                m_encodedFrames.fetch_add(1, std::memory_order_relaxed);
                std::swap(nv12Buf, prevNv12Buf);
                havePrevAndroid = true;
                androidLastRealQueued = true;
            } else {
                androidLastRealQueued = false;
                m_droppedFrames.fetch_add(1, std::memory_order_relaxed);
            }
            pacedVideoFrames = static_cast<uint64_t>(std::max<int64_t>(0, androidLastSlot + 1));
        }
#endif

        if (!handledAndroid) {
            double const expectedSec = static_cast<double>(pacedVideoFrames) * framePeriod;
            if (havePrevNv12 && frame.timestampSec > expectedSec + 1.5 * framePeriod) {
                int dupes = std::min(4, static_cast<int>((frame.timestampSec - expectedSec) / framePeriod));
                for (int d = 0; d < dupes && !m_stopRequested.load(std::memory_order_acquire); ++d) {
                    if (!writeNv12Frame(nv12Buf.data(), frame, pacedVideoFrames)) break;
                    ++pacedVideoFrames;
                    ++fpsFrames;
                    m_encodedFrames.fetch_add(1, std::memory_order_relaxed);
                }
            }

            convertRgbaToNv12(frame.rgba->data(), w, h, nv12Buf.data());
            havePrevNv12 = true;

            if (!writeNv12Frame(nv12Buf.data(), frame, pacedVideoFrames)) {
                if (!m_stopRequested.load(std::memory_order_acquire) && m_backendMode == BackendMode::FfmpegPipe) {
                    if (tryReconnectStream()) {
                        continue;
                    }
                    m_ffmpegBroken.store(true, std::memory_order_release);
                    break;
                }
            } else {
                ++pacedVideoFrames;
                ++fpsFrames;
                m_encodedFrames.fetch_add(1, std::memory_order_relaxed);
            }
        }

        float const encMs = std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        float prevMs = m_encodeAvgMs.load(std::memory_order_relaxed);
        m_encodeAvgMs.store(prevMs <= 0.f ? encMs : (prevMs * 0.85f + encMs * 0.15f), std::memory_order_relaxed);

        auto const now = std::chrono::steady_clock::now();
        double const winSec = std::chrono::duration<double>(now - fpsWindowStart).count();
        if (winSec >= 1.0) {
            m_encodedFps.store(static_cast<float>(fpsFrames / winSec), std::memory_order_relaxed);
            fpsFrames = 0;
            fpsWindowStart = now;
        }

        if (std::chrono::duration<double>(now - lastSizePoll).count() >= 0.5) {
            lastSizePoll = now;
            if (m_backendMode == BackendMode::AndroidMediaCodec) {
#ifdef GEODE_IS_ANDROID
                if (m_native && m_native->android) {
                    m_outputBytes.store(m_native->android->outputBytes(), std::memory_order_relaxed);
                }
#endif
            } else if (m_backendMode == BackendMode::AppleAssetWriter) {
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
                if (m_native && m_native->apple) {
                    m_outputBytes.store(m_native->apple->outputBytes(), std::memory_order_relaxed);
                }
#endif
            } else if (m_recording.load(std::memory_order_relaxed)) {
                auto recPath = currentRecordPath();
                if (!recPath.empty()) {
                    std::error_code ec;
                    auto sz = std::filesystem::file_size(recPath, ec);
                    if (!ec) m_outputBytes.store(static_cast<uint64_t>(sz), std::memory_order_relaxed);
                }
            } else if (m_replayActive.load(std::memory_order_relaxed)) {
                m_outputBytes.store(m_replayRing.bufferedBytes(), std::memory_order_relaxed);
            }
        }
    }

    if (m_ffmpegBroken.load(std::memory_order_acquire) && !m_stopRequested.load(std::memory_order_acquire)) {
        m_running.store(false, std::memory_order_release);
    }
}

void ObsEncoderSession::audioWorkerLoop(ObsAudioConsumer* consumer, ObsConfig cfg) {
    (void)cfg;
    constexpr size_t kChunkFrames = 1024;
    std::vector<float> mixBuf(kChunkFrames * 2, 0.f);
    std::vector<float> gameBuf(kChunkFrames * 2, 0.f);
    std::vector<float> micBuf(kChunkFrames * 2, 0.f);
    std::vector<float> deskBuf(kChunkFrames * 2, 0.f);
    std::vector<float> interleaved8(kChunkFrames * 8, 0.f);
    std::vector<int16_t> pcm16(kChunkFrames * 2, 0);
    uint64_t totalAudioFrames = 0;

    while (!m_stopRequested.load(std::memory_order_acquire)) {
        if (m_paused.load(std::memory_order_relaxed)) {
            if (consumer) consumer->popMixedStereo(mixBuf.data(), kChunkFrames);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        if (m_reconnecting.load(std::memory_order_acquire)) {
            if (consumer) consumer->popMixedStereo(mixBuf.data(), kChunkFrames);
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }

        size_t got = 0;
        if (consumer) {
            if (m_multiTrackActive) {
                got = consumer->popSeparateTracks(
                    mixBuf.data(), gameBuf.data(), micBuf.data(), deskBuf.data(), kChunkFrames);
            } else {
                got = consumer->popMixedStereo(mixBuf.data(), kChunkFrames);
            }
        }
        if (got == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            continue;
        }

        int64_t const ptsUs = static_cast<int64_t>(totalAudioFrames * 1'000'000LL / 48000LL);
        double const ptsSec = static_cast<double>(totalAudioFrames) / 48000.0;
        totalAudioFrames += got;

        if (m_backendMode == BackendMode::AndroidMediaCodec) {
#ifdef GEODE_IS_ANDROID
            if (m_native && m_native->android) {
                m_native->android->pushAudioFloat(mixBuf.data(), got, ptsUs);
            }
#else
            (void)ptsUs;
#endif
            continue;
        }
        if (m_backendMode == BackendMode::AppleAssetWriter) {
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
            if (m_native && m_native->apple) {
                m_native->apple->pushPcmFloat(mixBuf.data(), got, ptsSec);
            }
#else
            (void)ptsSec;
#endif
            continue;
        }

#ifdef GEODE_IS_WINDOWS
        if (m_backendMode == BackendMode::WinMediaFoundation) {
            for (size_t i = 0; i < got * 2; ++i) {
                float s = std::clamp(mixBuf[i], -1.f, 1.f);
                pcm16[i] = static_cast<int16_t>(s * 32767.f);
            }
            DWORD const bytes = static_cast<DWORD>(got * 4);
            std::lock_guard<std::mutex> mfLock(m_mfMutex);
            auto* st = static_cast<MfFallbackState*>(m_mfState);
            if (st && st->writer && st->audioStreamActive) {
                IMFMediaBuffer* mediaBuf = nullptr;
                if (SUCCEEDED(MFCreateMemoryBuffer(bytes, &mediaBuf)) && mediaBuf) {
                    BYTE* dst = nullptr;
                    if (SUCCEEDED(mediaBuf->Lock(&dst, nullptr, nullptr)) && dst) {
                        std::memcpy(dst, pcm16.data(), bytes);
                        mediaBuf->Unlock();
                        mediaBuf->SetCurrentLength(bytes);
                        IMFSample* sample = nullptr;
                        if (SUCCEEDED(MFCreateSample(&sample)) && sample) {
                            sample->AddBuffer(mediaBuf);
                            LONGLONG dur = static_cast<LONGLONG>(got) * 10000000LL / 48000LL;
                            sample->SetSampleTime(st->audioTime100ns);
                            sample->SetSampleDuration(dur);
                            st->writer->WriteSample(st->audioStreamIdx, sample);
                            st->audioTime100ns += dur;
                            sample->Release();
                        }
                    }
                    mediaBuf->Release();
                }
            }
        } else if (m_backendMode == BackendMode::FfmpegPipe) {
            void const* payload = mixBuf.data();
            size_t bytes = got * 2 * sizeof(float);
            if (m_multiTrackActive) {
                for (size_t i = 0; i < got; ++i) {
                    interleaved8[i * 8 + 0] = mixBuf[i * 2 + 0];
                    interleaved8[i * 8 + 1] = mixBuf[i * 2 + 1];
                    interleaved8[i * 8 + 2] = gameBuf[i * 2 + 0];
                    interleaved8[i * 8 + 3] = gameBuf[i * 2 + 1];
                    interleaved8[i * 8 + 4] = micBuf[i * 2 + 0];
                    interleaved8[i * 8 + 5] = micBuf[i * 2 + 1];
                    interleaved8[i * 8 + 6] = deskBuf[i * 2 + 0];
                    interleaved8[i * 8 + 7] = deskBuf[i * 2 + 1];
                }
                payload = interleaved8.data();
                bytes = got * 8 * sizeof(float);
            }
            if (!m_audioPipeConnected.load(std::memory_order_acquire)) {
                HANDLE audPipe = nullptr;
                HANDLE proc = nullptr;
                {
                    std::lock_guard<std::mutex> pipeLock(m_pipeAudioMutex);
                    audPipe = static_cast<HANDLE>(m_audioPipe);
                    proc = static_cast<HANDLE>(m_processHandle);
                }
                if (!audPipe) {
                    continue;
                }
                if (!waitNamedPipeConnect(audPipe, proc, m_stopRequested, 5000)) {
                    continue;
                }
                m_audioPipeConnected.store(true, std::memory_order_release);
            }
            std::lock_guard<std::mutex> pipeLock(m_pipeAudioMutex);
            if (m_audioPipe) {
                (void)writeOverlappedPipe(static_cast<HANDLE>(m_audioPipe), payload, bytes, m_stopRequested);
            }
        }
#elif defined(GEODE_IS_MACOS)
        if (m_backendMode == BackendMode::FfmpegPipe) {
            void const* payload = mixBuf.data();
            size_t bytes = got * 2 * sizeof(float);
            if (m_multiTrackActive) {
                for (size_t i = 0; i < got; ++i) {
                    interleaved8[i * 8 + 0] = mixBuf[i * 2 + 0];
                    interleaved8[i * 8 + 1] = mixBuf[i * 2 + 1];
                    interleaved8[i * 8 + 2] = gameBuf[i * 2 + 0];
                    interleaved8[i * 8 + 3] = gameBuf[i * 2 + 1];
                    interleaved8[i * 8 + 4] = micBuf[i * 2 + 0];
                    interleaved8[i * 8 + 5] = micBuf[i * 2 + 1];
                    interleaved8[i * 8 + 6] = deskBuf[i * 2 + 0];
                    interleaved8[i * 8 + 7] = deskBuf[i * 2 + 1];
                }
                payload = interleaved8.data();
                bytes = got * 8 * sizeof(float);
            }
            std::lock_guard<std::mutex> pipeLock(m_pipeAudioMutex);
            if (m_audioFd >= 0) {
                (void)writePosixFd(m_audioFd, payload, bytes, m_stopRequested);
            }
        }
#endif
    }
}

void ObsEncoderSession::stdoutReplayReaderLoop() {
#ifdef GEODE_IS_WINDOWS
    HANDLE h = static_cast<HANDLE>(m_stdoutRead);
    if (!h) return;
    std::vector<uint8_t> buf(64 * 1024);
    DWORD bytesRead = 0;
    while (!m_stopRequested.load(std::memory_order_acquire)) {
        DWORD avail = 0;
        if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }
        DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, buf.size()));
        if (!ReadFile(h, buf.data(), toRead, &bytesRead, nullptr) || bytesRead == 0) {
            break;
        }
        double const nowSec = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - m_startTp).count();
        m_replayRing.feedBytes(buf.data(), bytesRead, nowSec);
    }
#elif defined(GEODE_IS_MACOS)
    if (m_stdoutFd < 0) return;
    std::vector<uint8_t> buf(64 * 1024);
    while (!m_stopRequested.load(std::memory_order_acquire)) {
        struct pollfd pfd{};
        pfd.fd = m_stdoutFd;
        pfd.events = POLLIN;
        int pr = ::poll(&pfd, 1, 30);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;
        if (pfd.revents & (POLLERR | POLLNVAL)) break;
        ssize_t n = ::read(m_stdoutFd, buf.data(), buf.size());
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        double const nowSec = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - m_startTp).count();
        m_replayRing.feedBytes(buf.data(), static_cast<size_t>(n), nowSec);
        if (pfd.revents & POLLHUP) break;
    }
#endif
}

void ObsEncoderSession::stderrMonitorLoop() {
    auto handleLine = [this](std::string const& line) {
        if (line.empty()) return;
        log::warn("[ObsFFmpeg] {}", line);
        if (containsCaseInsensitive(line, "error") || containsCaseInsensitive(line, "failed") ||
            containsCaseInsensitive(line, "invalid")) {
            setLastError(line);
        }
    };

#ifdef GEODE_IS_WINDOWS
    HANDLE h = static_cast<HANDLE>(m_stderrRead);
    if (!h) return;
    char buf[1024];
    DWORD bytesRead = 0;
    std::string lineAcc;
    while (!m_stopRequested.load(std::memory_order_acquire)) {
        DWORD avail = 0;
        if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }
        DWORD toRead = static_cast<DWORD>(std::min<DWORD>(avail, sizeof(buf) - 1));
        if (!ReadFile(h, buf, toRead, &bytesRead, nullptr) || bytesRead == 0) {
            break;
        }
        buf[bytesRead] = '\0';
        lineAcc += buf;
        size_t pos = 0;
        while ((pos = lineAcc.find('\n')) != std::string::npos) {
            handleLine(lineAcc.substr(0, pos));
            lineAcc.erase(0, pos + 1);
        }
    }
#elif defined(GEODE_IS_MACOS)
    if (m_stderrFd < 0) return;
    char buf[1024];
    std::string lineAcc;
    while (!m_stopRequested.load(std::memory_order_acquire)) {
        struct pollfd pfd{};
        pfd.fd = m_stderrFd;
        pfd.events = POLLIN;
        int pr = ::poll(&pfd, 1, 30);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;
        if (pfd.revents & (POLLERR | POLLNVAL)) break;
        ssize_t n = ::read(m_stderrFd, buf, sizeof(buf) - 1);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        buf[n] = '\0';
        lineAcc += buf;
        size_t pos = 0;
        while ((pos = lineAcc.find('\n')) != std::string::npos) {
            handleLine(lineAcc.substr(0, pos));
            lineAcc.erase(0, pos + 1);
        }
        if (pfd.revents & POLLHUP) break;
    }
#else
    (void)handleLine;
#endif
}

void ObsEncoderSession::stop() {
    bool const wasRunning = m_running.exchange(false, std::memory_order_acq_rel);
    if (!wasRunning && m_backendMode == BackendMode::None) return;

    m_stopRequested.store(true, std::memory_order_release);
    m_queueCv.notify_all();

    // 1. Join video & audio worker threads FIRST so no thread writes to pipes during close.
    if (m_videoThread.joinable()) m_videoThread.join();
    if (m_audioThread.joinable()) m_audioThread.join();
    if (m_audioEngine && m_audioConsumer) m_audioEngine->removeConsumer(m_audioConsumer);
    m_audioConsumer.reset();
    m_audioEngine = nullptr;

    // 2. Close pipes (clean EOF to FFmpeg) -> wait for FFmpeg -> join reader threads -> close read handles.
    teardownFfmpegHandles();

    // 3. Teardown native encoders cleanly.
#ifdef GEODE_IS_WINDOWS
    {
        std::lock_guard<std::mutex> mfLock(m_mfMutex);
        auto* st = static_cast<MfFallbackState*>(m_mfState);
        destroyMfState(st);
        m_mfState = nullptr;
    }
#endif
    if (m_native) {
#ifdef GEODE_IS_ANDROID
        if (m_native->android) {
            m_native->android->stop();
            m_native->android.reset();
        }
#elif defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
        if (m_native->apple) {
            m_native->apple->stop();
            m_native->apple.reset();
        }
#endif
    }

    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_frameQueue.clear();
    }

    bool const wasRec = m_recording.exchange(false, std::memory_order_relaxed);
    m_streaming.store(false, std::memory_order_relaxed);
    m_replayActive.store(false, std::memory_order_relaxed);
    m_reconnecting.store(false, std::memory_order_relaxed);

    auto const recPath = currentRecordPath();
    if (wasRec && m_backendMode == BackendMode::FfmpegPipe &&
        m_cfg.video.container == OutputContainer::MKV && m_cfg.video.autoRemuxMp4 &&
        !recPath.empty()) {
        remuxMkvToMp4Async(recPath, false);
    }
    m_backendMode = BackendMode::None;
}

void ObsEncoderSession::shutdown() {
    stop();
}

bool ObsEncoderSession::exportReplayClipAsync(
    std::filesystem::path const& destMp4,
    double lookbackSec,
    ClipSavedCallback onDone
) {
#ifdef GEODE_IS_ANDROID
    if (m_backendMode == BackendMode::AndroidMediaCodec) {
        int const w = m_encW;
        int const h = m_encH;
        bool const useHevc = (m_native && m_native->useHevc);
        if (!paimon::ThreadTracker::get().spawnWithPolicy(
            "obs-clip-export-android", paimon::ThreadTracker::ShutdownPolicy::Join,
            [this, destMp4, lookbackSec, w, h, useHevc, onDone]() mutable {
                auto snap = m_packetRing.snapshot(lookbackSec);
                if (snap.packets.empty() || snap.videoCsd.empty()) {
                    if (onDone) onDone(false, destMp4, 0.0);
                    return;
                }
                bool ok = ObsEncoderAndroid::exportReplayClip(snap, destMp4, w, h, useHevc);
                if (onDone) onDone(ok, destMp4, snap.durationSec);
            })) {
            if (onDone) onDone(false, destMp4, 0.0);
            return false;
        }
        return true;
    }
#endif

    if (!paimon::ThreadTracker::get().spawnWithPolicy(
        "obs-clip-export", paimon::ThreadTracker::ShutdownPolicy::Join,
        [this, destMp4, lookbackSec, onDone]() mutable {
        auto blob = m_replayRing.snapshot(lookbackSec);
        double const buffered = m_replayRing.bufferedDurationSec();
        double const dur = std::min(lookbackSec > 0.0 ? lookbackSec : buffered, buffered);
        if (blob.empty()) {
            if (onDone) onDone(false, destMp4, 0.0);
            return;
        }
        std::error_code ec;
        std::filesystem::create_directories(destMp4.parent_path(), ec);

        auto probe = probeEncoders(false);
        bool ok = false;
        auto tempFmp4 = destMp4;
        tempFmp4.replace_extension(".tmp_frag.mp4");
#ifdef GEODE_IS_WINDOWS
        if (probe.ffmpegAvailable) {
            if (paimon::file::writeAtomically(tempFmp4, std::span<uint8_t const>(blob))) {
                std::wstring cmd = quoteArg(paimon::paths::fromUtf8(probe.ffmpegPath).wstring()) +
                    L" -y -v error -i " + quoteArg(tempFmp4.wstring()) +
                    L" -c copy -movflags +faststart " + quoteArg(destMp4.wstring());
                ok = runHiddenCommand(cmd, nullptr, 10000);
                std::filesystem::remove(tempFmp4, ec);
            }
        }
#elif defined(GEODE_IS_MACOS)
        if (probe.ffmpegAvailable) {
            if (paimon::file::writeAtomically(tempFmp4, std::span<uint8_t const>(blob))) {
                ok = runPosixCommand({
                    probe.ffmpegPath, "-y", "-v", "error",
                    "-i", tempFmp4.string(), "-c", "copy", "-movflags", "+faststart", destMp4.string()
                });
                std::filesystem::remove(tempFmp4, ec);
            }
        }
#endif
        if (!ok) {
            ok = paimon::file::writeAtomically(destMp4, std::span<uint8_t const>(blob));
        }
        if (onDone) onDone(ok, destMp4, dur);
    })) {
        if (onDone) onDone(false, destMp4, 0.0);
        return false;
    }

    return true;
}

void ObsEncoderSession::remuxMkvToMp4Async(std::filesystem::path const& mkvPath, bool deleteMkvOnSuccess) {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_MACOS)
    std::filesystem::path mp4Path = mkvPath;
    mp4Path.replace_extension(".mp4");
    paimon::ThreadTracker::get().spawnWithPolicy(
        "obs-remux-mp4", paimon::ThreadTracker::ShutdownPolicy::BestEffort,
        [mkvPath, mp4Path, deleteMkvOnSuccess]() {
        if (paimon::isRuntimeShuttingDown()) return;
        auto probe = probeEncoders(false);
        if (!probe.ffmpegAvailable) return;
        auto const ff = probe.ffmpegPath;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(mkvPath, ec)) return;
#ifdef GEODE_IS_WINDOWS
        std::wstring cmd = quoteArg(paimon::paths::fromUtf8(ff).wstring()) +
            L" -y -v error -i " + quoteArg(mkvPath.wstring()) +
            L" -c copy -movflags +faststart " + quoteArg(mp4Path.wstring());
        if (runHiddenCommand(cmd, nullptr, 25000) && deleteMkvOnSuccess) {
            std::filesystem::remove(mkvPath, ec);
        }
#else
        if (runPosixCommand({ff, "-y", "-v", "error", "-i", mkvPath.string(), "-c", "copy", "-movflags", "+faststart", mp4Path.string()}) &&
            deleteMkvOnSuccess) {
            std::filesystem::remove(mkvPath, ec);
        }
#endif
    });
#else
    (void)mkvPath;
    (void)deleteMkvOnSuccess;
#endif
}

} // namespace paimon::obs
