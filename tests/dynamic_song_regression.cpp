#include "../src/features/dynamic-songs/services/DynamicSongCore.hpp"

#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace core = paimon::dynsong::core;
using paimon::dynsong::DynamicSongConfig;
using paimon::dynsong::RotationMode;
using paimon::dynsong::StartMode;
using paimon::dynsong::SubmergeConfig;
using paimon::dynsong::SubmergePreset;

namespace {

bool approx(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}

void testEnumRoundTripsAndPresets() {
    for (int i = 0; i < static_cast<int>(SubmergePreset::Count); ++i) {
        auto p = static_cast<SubmergePreset>(i);
        assert(core::submergePresetFromId(core::submergePresetId(p)) == p);
    }
    assert(core::submergePresetFromId("unknown-preset") == SubmergePreset::Underwater);

    for (int i = 0; i < static_cast<int>(StartMode::Count); ++i) {
        auto m = static_cast<StartMode>(i);
        assert(core::startModeFromId(core::startModeId(m)) == m);
    }
    assert(core::startModeFromId("bogus") == StartMode::Random);

    for (int i = 0; i < static_cast<int>(RotationMode::Count); ++i) {
        auto r = static_cast<RotationMode>(i);
        assert(core::rotationModeFromId(core::rotationModeId(r)) == r);
    }
    assert(core::rotationModeFromId("bogus") == RotationMode::Rotate);

    SubmergeConfig const uw = core::submergePresetConfig(SubmergePreset::Underwater);
    assert(uw.preset == SubmergePreset::Underwater);
    assert(approx(uw.cutoffHz, 520.f));
    assert(approx(uw.highpassHz, 20.f));
    assert(approx(uw.duckDb, -5.f));
    assert(approx(uw.reverbMix, 22.f));
    assert(approx(uw.pitch, 0.94f));

    SubmergeConfig const radio = core::submergePresetConfig(SubmergePreset::Radio);
    assert(radio.highpassHz > 100.f);
    assert(radio.cutoffHz > radio.highpassHz);
    assert(approx(radio.pitch, 1.f));

    SubmergeConfig const deep = core::submergePresetConfig(SubmergePreset::Deep);
    assert(deep.cutoffHz < uw.cutoffHz);
    assert(deep.pitch < uw.pitch);

    SubmergeConfig const muffled = core::submergePresetConfig(SubmergePreset::Muffled);
    assert(approx(muffled.pitch, 1.f));
}

void testConfigNormalization() {
    DynamicSongConfig cfg;
    cfg.randomMinPct = 90;
    cfg.randomMaxPct = 5;
    cfg.volumePct = 500;
    cfg.fadeSeconds = -2.f;
    cfg.submerge.cutoffHz = 10.f;
    cfg.submerge.highpassHz = 9999.f;
    cfg.submerge.duckDb = 12.f;
    cfg.submerge.reverbMix = 150.f;
    cfg.submerge.pitch = 0.1f;
    cfg.submerge.diveSeconds = 0.f;
    cfg.submerge.surfaceSeconds = 20.f;
    cfg.submerge.holdSeconds = 0.01f;

    core::normalizeConfig(cfg);
    assert(cfg.randomMinPct == 90);
    assert(cfg.randomMaxPct == 95);
    assert(cfg.randomMaxPct > cfg.randomMinPct);
    assert(cfg.volumePct == 120);
    assert(approx(cfg.fadeSeconds, 0.05f));
    assert(approx(cfg.submerge.cutoffHz, 120.f));
    assert(approx(cfg.submerge.highpassHz, 1600.f));
    assert(approx(cfg.submerge.duckDb, 0.f));
    assert(approx(cfg.submerge.reverbMix, 100.f));
    assert(approx(cfg.submerge.pitch, 0.5f));
    assert(approx(cfg.submerge.diveSeconds, 0.05f));
    assert(approx(cfg.submerge.surfaceSeconds, 6.0f));
    assert(approx(cfg.submerge.holdSeconds, 0.1f));

    // Upper-corner: (100, 100) clamps min to 90 while max stays 100;
    // (95, 80) clamps min to 90 and lifts max to 95.
    cfg.randomMinPct = 100;
    cfg.randomMaxPct = 100;
    core::normalizeConfig(cfg);
    assert(cfg.randomMinPct == 90 && cfg.randomMaxPct == 100);

    cfg.randomMinPct = 95;
    cfg.randomMaxPct = 80;
    core::normalizeConfig(cfg);
    assert(cfg.randomMinPct == 90 && cfg.randomMaxPct == 95);

    // Lower-corner collapse when min=-10, max=0 (min=0, max=5).
    cfg.randomMinPct = -10;
    cfg.randomMaxPct = 0;
    core::normalizeConfig(cfg);
    assert(cfg.randomMinPct == 0 && cfg.randomMaxPct == 5);
}

void testSubmergeMath() {
    assert(approx(core::glideHz(22000.f, 550.f, 0.f), 22000.f));
    assert(approx(core::glideHz(22000.f, 550.f, 1.f), 550.f));
    float const mid = core::glideHz(22000.f, 550.f, 0.5f);
    assert(approx(mid, std::sqrt(22000.f * 550.f), 0.1f));

    assert(approx(core::wetLevelDb(0.f), -80.f));
    assert(approx(core::wetLevelDb(100.f), 0.f));
    assert(core::wetLevelDb(25.f) < -10.f && core::wetLevelDb(25.f) > -15.f);

    assert(approx(core::easeInOutQuad(0.f), 0.f));
    assert(approx(core::easeInOutQuad(0.5f), 0.5f));
    assert(approx(core::easeInOutQuad(1.f), 1.f));
    assert(approx(core::easeInOutQuad(0.25f) + core::easeInOutQuad(0.75f), 1.f));
}

void testAudioPathMatchingAndLocalKeys() {
    assert(core::sameAudioFile("C:/Games/GD/songs/123456.mp3", "/data/123456.mp3", false));
    assert(core::sameAudioFile("C:\\Songs\\StereoMadness.mp3", "stereomadness.mp3", true));
    assert(!core::sameAudioFile("C:\\Songs\\123.mp3", "456.mp3", true));
    assert(!core::sameAudioFile("", "123.mp3", true));

    int k1 = core::resolveLocalLevelKey("My Cool Level", 123456, 0);
    int k2 = core::resolveLocalLevelKey("My Cool Level", 123456, 0);
    int k3 = core::resolveLocalLevelKey("Other Level", 123456, 0);
    int k4 = core::resolveLocalLevelKey("My Cool Level", 654321, 0);
    assert(k1 < 0 && k1 == k2);
    assert(k1 != k3);
    assert(k1 != k4);
}

void testRotationQueuePruningAndNonRepeat() {
    std::vector<std::string> queue;
    std::vector<std::string> const all = {"songs/a.mp3", "songs/b.mp3", "songs/c.mp3"};

    // First cycle skips active song "songs/a.mp3" on fresh refill.
    std::string s1 = core::popNextRotationSong(queue, all, "songs/a.mp3");
    assert(s1 == "songs/b.mp3");

    // Simulate "songs/c.mp3" being deleted while "songs/a.mp3" & "songs/c.mp3" remain in queue.
    std::vector<std::string> const reduced = {"songs/a.mp3", "songs/b.mp3"};
    std::string s2 = core::popNextRotationSong(queue, reduced, s1);
    assert(s2 == "songs/a.mp3");
    assert(queue.empty());

    // Refill with active="songs/a.mp3" avoids repeating "songs/a.mp3" back-to-back.
    std::string s3 = core::popNextRotationSong(queue, reduced, s2);
    assert(s3 == "songs/b.mp3");
}

} // namespace

int main() {
    testEnumRoundTripsAndPresets();
    testConfigNormalization();
    testSubmergeMath();
    testAudioPathMatchingAndLocalKeys();
    testRotationQueuePruningAndNonRepeat();
    std::cout << "Dynamic song core regression passed\n";
    return 0;
}
