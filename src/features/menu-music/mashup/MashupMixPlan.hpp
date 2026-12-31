#pragma once

// pure ffmpeg filter-graph/argument builder for mashup exports (no Geode deps,
// so the mixing plan can be verified standalone).

#include "MashupModel.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::menumusic {

enum class MashupFormat : int {
    Mp3 = 0,
    Wav = 1,
    Ogg = 2,
    M4a = 4,
};

inline char const* mashupFormatExtension(MashupFormat format) {
    switch (format) {
        case MashupFormat::Wav: return ".wav";
        case MashupFormat::Ogg: return ".ogg";
        case MashupFormat::M4a: return ".m4a";
        case MashupFormat::Mp3:
        default: return ".mp3";
    }
}

inline char const* mashupFormatLabel(MashupFormat format) {
    switch (format) {
        case MashupFormat::Wav: return "WAV";
        case MashupFormat::Ogg: return "OGG";
        case MashupFormat::M4a: return "M4A";
        case MashupFormat::Mp3:
        default: return "MP3";
    }
}

inline char const* mashupFormatId(MashupFormat format) {
    switch (format) {
        case MashupFormat::Wav: return "wav";
        case MashupFormat::Ogg: return "ogg";
        case MashupFormat::M4a: return "m4a";
        case MashupFormat::Mp3:
        default: return "mp3";
    }
}

inline MashupFormat mashupFormatFromId(std::string_view id) {
    if (id == "wav") return MashupFormat::Wav;
    if (id == "ogg") return MashupFormat::Ogg;
    if (id == "m4a") return MashupFormat::M4a;
    return MashupFormat::Mp3;
}

inline bool mashupFormatUsesBitrate(MashupFormat format) {
    return format == MashupFormat::Mp3 || format == MashupFormat::M4a;
}

inline std::string mashupFormatNumber(double value, int decimals = 3) {
    char buffer[64]{};
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    for (char& ch : buffer) {
        if (ch == ',') ch = '.';
    }
    return buffer;
}

inline std::string mashupLowerCase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

inline std::string mashupStripAudioExtension(std::string name) {
    auto const dot = name.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return name;
    auto const ext = mashupLowerCase(name.substr(dot));
    if (ext == ".mp3" || ext == ".wav" || ext == ".ogg" || ext == ".m4a" ||
        ext == ".flac" || ext == ".opus" || ext == ".aac") {
        return name.substr(0, dot);
    }
    return name;
}

inline std::string mashupSafeFileName(std::string const& raw) {
    std::string base = raw;
    while (!base.empty() && (base.front() == ' ' || base.front() == '\t')) base.erase(base.begin());
    while (!base.empty() && (base.back() == ' ' || base.back() == '\t' || base.back() == '\r' || base.back() == '\n')) {
        base.pop_back();
    }
    base = mashupStripAudioExtension(base);
    std::string out;
    out.reserve(base.size());
    bool lastWasSpace = false;
    for (unsigned char ch : base) {
        if (ch < 32 || ch == 127) continue;
        switch (ch) {
            case '<': case '>': case ':': case '"': case '/': case '\\':
            case '|': case '?': case '*':
                out.push_back('_');
                lastWasSpace = false;
                break;
            case ' ':
                if (!out.empty() && !lastWasSpace) out.push_back(' ');
                lastWasSpace = true;
                break;
            default:
                out.push_back(static_cast<char>(ch));
                lastWasSpace = false;
                break;
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
    if (out.size() > 72) {
        out.resize(72);
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
        if (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0xC0) out.pop_back();
        while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    }
#if defined(_WIN32)
    auto const lower = mashupLowerCase(out);
    static constexpr char const* kReserved[] = {
        "con", "prn", "aux", "nul",
        "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
        "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
    };
    for (auto const* reserved : kReserved) {
        if (lower == reserved) {
            out.push_back('_');
            break;
        }
    }
#endif
    if (out.empty()) out = "mashup";
    return out;
}

inline std::string mashupBuildFilterGraph(MashupProject const& project) {
    std::vector<std::string> chains;
    int index = 0;

    for (auto const& clip : project.clips) {
        if (!mashupClipAudible(clip, project)) continue;

        std::ostringstream chain;
        chain << "[" << index << ":a]";
        bool first = true;
        auto add = [&](std::string const& filter) {
            if (!first) chain << ",";
            first = false;
            chain << filter;
        };

        add("aformat=sample_fmts=fltp:sample_rates=48000:channel_layouts=stereo");

        const double startSec = static_cast<double>(std::max(0, clip.trimStartMs)) / 1000.0;
        const int lengthMs = mashupClipLengthMs(clip);
        if (lengthMs > 0) {
            const double endSec = static_cast<double>(std::max(0, clip.trimStartMs) + lengthMs) / 1000.0;
            add("atrim=start=" + mashupFormatNumber(startSec) + ":end=" + mashupFormatNumber(endSec));
        } else {
            add("atrim=start=" + mashupFormatNumber(startSec));
        }
        add("asetpts=PTS-STARTPTS");

        const double speed = static_cast<double>(std::clamp(clip.speed, kMashupMinSpeed, kMashupMaxSpeed));
        const double pitchRatio = std::pow(2.0,
            std::clamp(static_cast<double>(clip.pitchSemitones), -12.0, 12.0) / 12.0);
        bool timingAltered = false;
        if (std::abs(pitchRatio - 1.0) > 0.0005) {
            add("asetrate=" + mashupFormatNumber(48000.0 * pitchRatio, 1));
            add("aresample=48000");
            timingAltered = true;
        }
        double tempo = speed / pitchRatio;
        while (tempo > 2.0001) {
            add("atempo=2.0");
            tempo /= 2.0;
            timingAltered = true;
        }
        while (tempo < 0.4999) {
            add("atempo=0.5");
            tempo /= 0.5;
            timingAltered = true;
        }
        if (std::abs(tempo - 1.0) > 0.0005) {
            add("atempo=" + mashupFormatNumber(tempo, 4));
            timingAltered = true;
        }
        if (timingAltered) {
            add("asetpts=PTS-STARTPTS");
        }

        if (std::abs(clip.volume - 1.0f) > 0.0005f) {
            add("volume=" + mashupFormatNumber(std::clamp(static_cast<double>(clip.volume), 0.0, 4.0), 3));
        }
        if (std::abs(clip.bassDb) > 0.05f) {
            add("bass=g=" + mashupFormatNumber(clip.bassDb, 1) + ":f=120");
        }
        if (std::abs(clip.trebleDb) > 0.05f) {
            add("treble=g=" + mashupFormatNumber(clip.trebleDb, 1) + ":f=6000");
        }
        if (clip.lowPassHz >= 200 && clip.lowPassHz <= 20000) {
            add("lowpass=f=" + std::to_string(clip.lowPassHz));
        }
        if (clip.highPassHz >= 20 && clip.highPassHz <= 20000) {
            add("highpass=f=" + std::to_string(clip.highPassHz));
        }
        if (clip.echoMs >= 20) {
            add("aecho=0.8:0.88:" + std::to_string(std::clamp(clip.echoMs, 20, 2000)) + ":0.4");
        }
        if (clip.reverb) {
            add("aecho=0.8:0.85:45|90|140|210:0.35|0.28|0.20|0.12");
        }

        const double effectiveMs = mashupClipEffectiveDurationMs(clip);
        const double fadeInMs = std::min(static_cast<double>(std::max(0, clip.fadeInMs)), effectiveMs);
        if (fadeInMs > 10.0) {
            add("afade=t=in:st=0:d=" + mashupFormatNumber(fadeInMs / 1000.0));
        }
        const double fadeOutMs = std::min(static_cast<double>(std::max(0, clip.fadeOutMs)), effectiveMs);
        if (fadeOutMs > 10.0) {
            const double fadeStart = std::max(0.0, effectiveMs - fadeOutMs) / 1000.0;
            add("afade=t=out:st=" + mashupFormatNumber(fadeStart) + ":d=" + mashupFormatNumber(fadeOutMs / 1000.0));
        }

        if (std::abs(clip.pan) > 0.005f) {
            const double pan = std::clamp(static_cast<double>(clip.pan), -1.0, 1.0);
            const double leftGain = pan > 0.0 ? (1.0 - pan) : 1.0;
            const double rightGain = pan < 0.0 ? (1.0 + pan) : 1.0;
            add("pan=stereo|c0=" + mashupFormatNumber(leftGain) + "*c0|c1=" +
                mashupFormatNumber(rightGain) + "*c1");
        }

        if (clip.offsetMs > 0) {
            add("adelay=" + std::to_string(clip.offsetMs) + "|" + std::to_string(clip.offsetMs));
        }

        chain << "[c" << index << "]";
        chains.push_back(chain.str());
        ++index;
    }

    if (index == 0) return {};

    if (index == 1) {
        chains.push_back("[c0]anull[mix]");
    } else {
        std::ostringstream mixed;
        for (int i = 0; i < index; ++i) mixed << "[c" << i << "]";
        mixed << "amix=inputs=" << index
              << ":duration=longest:normalize=0:dropout_transition=0[mix]";
        chains.push_back(mixed.str());
    }

    std::ostringstream master;
    master << "[mix]";
    bool firstMaster = true;
    auto addMaster = [&](std::string const& filter) {
        if (!firstMaster) master << ",";
        firstMaster = false;
        master << filter;
    };
    if (std::abs(project.masterVolume - 1.0f) > 0.0005f) {
        addMaster("volume=" + mashupFormatNumber(std::clamp(static_cast<double>(project.masterVolume), 0.0, 4.0), 3));
    }
    const double projectMs = mashupProjectDurationMs(project);
    const double mFadeIn = std::min(static_cast<double>(std::max(0, project.masterFadeInMs)), projectMs);
    if (mFadeIn > 10.0) {
        addMaster("afade=t=in:st=0:d=" + mashupFormatNumber(mFadeIn / 1000.0));
    }
    const double mFadeOut = std::min(static_cast<double>(std::max(0, project.masterFadeOutMs)), projectMs);
    if (mFadeOut > 10.0) {
        const double st = std::max(0.0, projectMs - mFadeOut) / 1000.0;
        addMaster("afade=t=out:st=" + mashupFormatNumber(st) + ":d=" + mashupFormatNumber(mFadeOut / 1000.0));
    }
    if (project.normalize) {
        addMaster("loudnorm=I=-14:TP=-1.5:LRA=11");
        addMaster("aresample=48000");
    }
    addMaster("alimiter=limit=0.95");
    master << "[out]";
    chains.push_back(master.str());

    std::ostringstream graph;
    for (std::size_t i = 0; i < chains.size(); ++i) {
        if (i) graph << ";";
        graph << chains[i];
    }
    return graph.str();
}

inline std::string mashupProjectMixSignature(MashupProject const& project) {
    std::string sig;
    for (auto const& clip : project.clips) {
        if (!mashupClipAudible(clip, project)) continue;
        sig += clip.sourcePath;
        sig.push_back('\n');
    }
    sig += mashupBuildFilterGraph(project);
    return sig;
}

inline std::vector<std::string> mashupBuildFfmpegArgs(
    std::string const& ffmpegBinary,
    MashupProject const& project,
    std::string const& outputPath,
    MashupFormat format,
    int bitrateKbps
) {
    std::vector<std::string> args;
    const auto graph = mashupBuildFilterGraph(project);
    if (graph.empty() || ffmpegBinary.empty() || outputPath.empty()) return args;

    args.push_back(ffmpegBinary);
    args.push_back("-nostdin");
    args.push_back("-hide_banner");
    args.push_back("-loglevel");
    args.push_back("error");
    args.push_back("-nostats");
    args.push_back("-progress");
    args.push_back("pipe:1");
    args.push_back("-y");

    for (auto const& clip : project.clips) {
        if (!mashupClipAudible(clip, project)) continue;
        args.push_back("-i");
        args.push_back(clip.sourcePath);
    }

    args.push_back("-filter_complex");
    args.push_back(graph);
    args.push_back("-map");
    args.push_back("[out]");
    args.push_back("-vn");

    const int bitrate = std::clamp(bitrateKbps, 64, 320);
    switch (format) {
        case MashupFormat::Wav:
            args.push_back("-c:a");
            args.push_back("pcm_s16le");
            args.push_back("-ar");
            args.push_back("48000");
            break;
        case MashupFormat::Ogg:
            args.push_back("-c:a");
            args.push_back("libvorbis");
            args.push_back("-q:a");
            args.push_back("6");
            args.push_back("-ar");
            args.push_back("48000");
            break;
        case MashupFormat::M4a:
            args.push_back("-c:a");
            args.push_back("aac");
            args.push_back("-b:a");
            args.push_back(std::to_string(bitrate) + "k");
            args.push_back("-ar");
            args.push_back("48000");
            args.push_back("-movflags");
            args.push_back("+faststart");
            break;
        case MashupFormat::Mp3:
        default:
            args.push_back("-c:a");
            args.push_back("libmp3lame");
            args.push_back("-b:a");
            args.push_back(std::to_string(bitrate) + "k");
            args.push_back("-ar");
            args.push_back("48000");
            break;
    }

    if (!project.name.empty()) {
        args.push_back("-metadata");
        args.push_back("title=" + project.name);
    }
    args.push_back(outputPath);
    return args;
}

} // namespace paimon::menumusic
