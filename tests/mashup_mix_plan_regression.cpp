#include "../src/features/menu-music/mashup/MashupMixPlan.hpp"

#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace paimon::menumusic;

static bool approx(double a, double b, double eps = 1e-3) {
    return std::abs(a - b) <= eps;
}

static bool contains(std::string const& haystack, std::string const& needle) {
    return haystack.find(needle) != std::string::npos;
}

static bool hasArgPair(std::vector<std::string> const& args, std::string const& key, std::string const& val) {
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == key && args[i + 1] == val) return true;
    }
    return false;
}

static MashupClip makeClip(std::string id, std::string path, int offsetMs, int durationMs) {
    MashupClip c;
    c.id = std::move(id);
    c.sourcePath = std::move(path);
    c.offsetMs = offsetMs;
    c.sourceDurationMs = durationMs;
    c.lengthMs = durationMs;
    return c;
}

int main() {
    // 1. Clamping model & project bounds
    {
        MashupProject p;
        p.masterVolume = 5.0f;
        p.masterFadeInMs = -100;
        p.masterFadeOutMs = 999999;

        MashupClip c = makeClip("c1", "/a.mp3", -50, 10000);
        c.trimStartMs = 9999;
        c.lengthMs = 5000;
        c.volume = -1.f;
        c.pan = 3.f;
        c.speed = 10.f;
        c.pitchSemitones = -24.f;
        c.bassDb = 50.f;
        c.trebleDb = -50.f;
        c.echoMs = 5000;
        c.lowPassHz = 10;
        c.highPassHz = 50000;
        p.clips.push_back(c);

        clampMashupProject(p);
        assert(approx(p.masterVolume, 2.0f));
        assert(p.masterFadeInMs == 0);
        assert(p.masterFadeOutMs == 30000);

        auto const& rc = p.clips[0];
        assert(rc.offsetMs == 0);
        assert(rc.trimStartMs == 10000 - kMashupMinClipMs);
        assert(rc.lengthMs == kMashupMinClipMs);
        assert(approx(rc.volume, 0.f));
        assert(approx(rc.pan, 1.f));
        assert(approx(rc.speed, kMashupMaxSpeed));
        assert(approx(rc.pitchSemitones, -12.f));
        assert(approx(rc.bassDb, 12.f));
        assert(approx(rc.trebleDb, -12.f));
        assert(rc.echoMs == 1000);
        assert(rc.lowPassHz == 200);
        assert(rc.highPassHz == 20000);
    }

    // 2. Audibility, duration, solo & mute
    {
        MashupProject p;
        p.clips.push_back(makeClip("c1", "/a.mp3", 0, 10000));
        p.clips.push_back(makeClip("c2", "/b.mp3", 2000, 10000));
        p.clips[1].speed = 2.0f; // effective 5000ms -> ends at 7000ms

        assert(mashupActiveClipCount(p) == 2);
        assert(approx(mashupProjectDurationMs(p), 10000.0));

        p.clips[0].muted = true;
        assert(mashupActiveClipCount(p) == 1);
        assert(approx(mashupProjectDurationMs(p), 7000.0));

        p.clips[0].muted = false;
        p.clips[1].solo = true;
        assert(mashupActiveClipCount(p) == 1);
        assert(approx(mashupProjectDurationMs(p), 7000.0));
    }

    // 3. Filter graph: speed+pitch chaining, asetpts, realistic reverb, fades, pan, adelay, normalize, limiter
    {
        MashupProject p;
        p.masterVolume = 0.8f;
        p.masterFadeInMs = 1000;
        p.masterFadeOutMs = 2000;
        p.normalize = true;

        MashupClip c1 = makeClip("c1", "/a.mp3", 500, 12000);
        c1.speed = 1.5f;
        c1.pitchSemitones = -12.f; // pitchRatio = 0.5, tempo = 3.0 -> atempo=2.0,atempo=1.5
        c1.reverb = true;
        c1.fadeInMs = 500;
        c1.fadeOutMs = 1000;
        c1.pan = -0.5f;
        c1.bassDb = 4.f;
        c1.trebleDb = -2.f;
        c1.echoMs = 200;
        c1.lowPassHz = 8000;
        c1.highPassHz = 100;
        p.clips.push_back(c1);

        MashupClip muted = makeClip("cm", "/m.mp3", 0, 5000);
        muted.muted = true;
        p.clips.push_back(muted);

        std::string const graph = mashupBuildFilterGraph(p);
        assert(!graph.empty());
        assert(contains(graph, "asetrate="));
        assert(contains(graph, "atempo=2.0"));
        assert(contains(graph, "atempo=1.5000"));
        assert(contains(graph, "asetpts=PTS-STARTPTS,bass=") ||
               contains(graph, "asetpts=PTS-STARTPTS,volume=") ||
               graph.find("asetpts=PTS-STARTPTS", graph.find("atempo=")) != std::string::npos);
        assert(contains(graph, "aecho=0.8:0.85:45|90|140|210:0.35|0.28|0.20|0.12"));
        assert(!contains(graph, "500|1000|1500"));
        assert(contains(graph, "adelay=500|500"));
        assert(contains(graph, "pan=stereo|"));
        assert(contains(graph, "afade=t=in:st=0:d=1.000"));
        assert(contains(graph, "afade=t=out:st="));
        assert(contains(graph, "loudnorm=I=-14:TP=-1.5:LRA=11"));
        assert(contains(graph, "alimiter=limit=0.95"));
        assert(!contains(graph, "[1:a]"));
    }

    // Check locale-safe decimal formatting explicitly
    {
        std::string const num = mashupFormatNumber(1.25, 3);
        assert(num == "1.250");
        assert(!contains(num, ","));
    }

    // 4. Multi-clip filter graph and ffmpeg args for all formats
    {
        MashupProject p;
        p.name = "My Mix";
        p.clips.push_back(makeClip("c1", "/one.mp3", 0, 5000));
        p.clips.push_back(makeClip("c2", "/two.mp3", 1000, 5000));
        auto const graph = mashupBuildFilterGraph(p);
        assert(contains(graph, "amix=inputs=2:duration=longest:normalize=0:dropout_transition=0[mix]"));

        auto mp3 = mashupBuildFfmpegArgs("ffmpeg", p, "/out.mp3", MashupFormat::Mp3, 320);
        assert(hasArgPair(mp3, "-c:a", "libmp3lame"));
        assert(hasArgPair(mp3, "-b:a", "320k"));
        assert(hasArgPair(mp3, "-metadata", "title=My Mix"));

        auto wav = mashupBuildFfmpegArgs("ffmpeg", p, "/out.wav", MashupFormat::Wav, 192);
        assert(hasArgPair(wav, "-c:a", "pcm_s16le"));

        auto ogg = mashupBuildFfmpegArgs("ffmpeg", p, "/out.ogg", MashupFormat::Ogg, 192);
        assert(hasArgPair(ogg, "-c:a", "libvorbis"));

        auto m4a = mashupBuildFfmpegArgs("ffmpeg", p, "/out.m4a", MashupFormat::M4a, 128);
        assert(hasArgPair(m4a, "-c:a", "aac"));
        assert(hasArgPair(m4a, "-b:a", "128k"));
        assert(hasArgPair(m4a, "-movflags", "+faststart"));
    }

    // 5. Safe filename sanitization & UTF-8 boundary truncation
    {
        assert(mashupSafeFileName("  song:test/name?.mp3  ") == "song_test_name_");
        assert(mashupSafeFileName("   ") == "mashup");
        assert(mashupSafeFileName("my.track.wav") == "my.track");
        std::string longUtf8(71, 'a');
        longUtf8 += "\xC3\xA9"; // 2-byte UTF-8 char straddling byte 72
        std::string const trunc = mashupSafeFileName(longUtf8);
        assert(trunc.size() == 71);
    }

    // 6. Split clip (1x & 2x speed, fade seam, boundary rejections)
    {
        MashupClip c = makeClip("c1", "/a.mp3", 1000, 10000);
        c.fadeInMs = 300;
        c.fadeOutMs = 400;
        MashupClip left, right;
        assert(!mashupSplitClipAt(c, 1000, "c2", left, right)); // at start
        assert(!mashupSplitClipAt(c, 1050, "c2", left, right)); // < min clip ms
        assert(!mashupSplitClipAt(c, 10950, "c2", left, right)); // remainder < min clip ms
        assert(mashupSplitClipAt(c, 4000, "c2", left, right));
        assert(left.offsetMs == 1000 && left.trimStartMs == 0 && left.lengthMs == 3000);
        assert(left.fadeInMs == 300 && left.fadeOutMs == 0);
        assert(right.id == "c2" && right.offsetMs == 4000 && right.trimStartMs == 3000 && right.lengthMs == 7000);
        assert(right.fadeInMs == 0 && right.fadeOutMs == 400);

        MashupClip fast = makeClip("f1", "/f.mp3", 500, 10000);
        fast.speed = 2.0f; // effective 5000ms (500..5500)
        assert(mashupSplitClipAt(fast, 2500, "f2", left, right));
        assert(left.lengthMs == 4000);
        assert(right.trimStartMs == 4000 && right.lengthMs == 6000 && right.offsetMs == 2500);
    }

    // 7. Auto-sequence with crossfade overlap
    {
        MashupProject p;
        p.clips.push_back(makeClip("c1", "/a.mp3", 3000, 10000));
        p.clips.push_back(makeClip("c2", "/b.mp3", 0, 10000));
        mashupAutoSequence(p, 1500);
        assert(p.clips[0].offsetMs == 0);
        assert(p.clips[1].offsetMs == 8500);
        assert(p.clips[0].fadeOutMs == 1500);
        assert(p.clips[1].fadeInMs == 1500);
    }

    // 8. Auto-balance overlap-aware gain
    {
        MashupProject p;
        p.clips.push_back(makeClip("c1", "/a.mp3", 0, 5000));
        p.clips.push_back(makeClip("c2", "/b.mp3", 5000, 5000)); // touching, not overlapping
        p.clips[0].volume = 0.4f;
        p.clips[1].volume = 0.4f;
        mashupAutoBalance(p);
        assert(approx(p.clips[0].volume, 1.0f));
        assert(approx(p.clips[1].volume, 1.0f));

        // 4 overlapping clips -> 1/sqrt(4) = 0.5
        MashupProject overlap;
        for (int i = 0; i < 4; ++i) {
            overlap.clips.push_back(makeClip("c" + std::to_string(i), "/x.mp3", i * 500, 5000));
        }
        mashupAutoBalance(overlap);
        for (auto const& c : overlap.clips) {
            assert(approx(c.volume, 0.5f));
        }
    }

    // 9. FX presets & resets
    {
        MashupClip c = makeClip("c1", "/a.mp3", 0, 10000);
        mashupApplyFxPreset(c, MashupFxPreset::Nightcore);
        assert(approx(c.speed, 1.25f) && approx(c.pitchSemitones, 3.0f) && approx(c.trebleDb, 2.0f));
        mashupApplyFxPreset(c, MashupFxPreset::SlowedReverb);
        assert(approx(c.speed, 0.85f) && c.reverb && approx(c.pitchSemitones, -2.0f));
        mashupApplyFxPreset(c, MashupFxPreset::Clean);
        assert(approx(c.speed, 1.0f) && !c.reverb && approx(c.bassDb, 0.f) && c.lowPassHz == 0);

        c.volume = 1.6f; c.pan = -0.8f; c.fadeInMs = 1000; c.fadeOutMs = 1000;
        mashupResetClipMix(c);
        assert(approx(c.volume, 1.0f) && approx(c.pan, 0.f) && c.fadeInMs == 0 && c.fadeOutMs == 0);
    }

    // 10. Magnetic snapping
    {
        MashupProject p;
        p.clips.push_back(makeClip("c1", "/a.mp3", 1000, 4000)); // 1000..5000
        p.clips.push_back(makeClip("c2", "/b.mp3", 8000, 2000)); // 8000..10000
        int guide = -1;
        // Start snaps to c1 end (5000)
        assert(mashupSnapOffsetMs(p, 1, 5040, 0, 500, 100, &guide) == 5000 && guide == 5000);
        // End snaps to c1 start (1000) -> Wait, 1000 - 2000 < 0, skip; test end snapping to c1 end (5000): offset 3000
        assert(mashupSnapOffsetMs(p, 1, 2940, 0, 500, 100, &guide) == 3000 && guide == 5000);
        // Snap to playhead
        assert(mashupSnapOffsetMs(p, 1, 6230, 6250, 500, 100, &guide) == 6250 && guide == 6250);
        // Snap to 0
        assert(mashupSnapOffsetMs(p, 1, 40, 0, 500, 100, &guide) == 0 && guide == 0);
        // Snap to 500ms grid when no anchor nearby
        assert(mashupSnapOffsetMs(p, 1, 7460, 0, 500, 100, &guide) == 7500 && guide == 7500);
    }

    // 11. Mix signature determinism & sensitivity
    {
        MashupProject p;
        p.clips.push_back(makeClip("c1", "/a.mp3", 0, 5000));
        std::string const sig1 = mashupProjectMixSignature(p);
        std::string const sig2 = mashupProjectMixSignature(p);
        assert(sig1 == sig2 && !sig1.empty());
        p.clips[0].volume = 0.5f;
        assert(mashupProjectMixSignature(p) != sig1);
    }

    std::cout << "PASS: mashup_mix_plan_regression\n";
    return 0;
}
