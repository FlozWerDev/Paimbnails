#include "../src/features/obs/encode/ObsReplayRing.hpp"
#include "../src/features/obs/audio/ObsAudioDsp.hpp"
#include "../src/features/obs/core/ObsUtils.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace paimon::obs;

namespace {

std::vector<uint8_t> makeMp4Box(char const fourcc[5], std::vector<uint8_t> const& payload) {
    uint32_t total = static_cast<uint32_t>(8 + payload.size());
    std::vector<uint8_t> box(total, 0);
    box[0] = static_cast<uint8_t>((total >> 24) & 0xFF);
    box[1] = static_cast<uint8_t>((total >> 16) & 0xFF);
    box[2] = static_cast<uint8_t>((total >> 8) & 0xFF);
    box[3] = static_cast<uint8_t>(total & 0xFF);
    std::memcpy(box.data() + 4, fourcc, 4);
    if (!payload.empty()) {
        std::memcpy(box.data() + 8, payload.data(), payload.size());
    }
    return box;
}

std::vector<uint8_t> makeMp4Box64(char const fourcc[5], std::vector<uint8_t> const& payload) {
    uint64_t total = 16 + payload.size();
    std::vector<uint8_t> box(total, 0);
    box[3] = 1; // extended 64-bit size marker
    std::memcpy(box.data() + 4, fourcc, 4);
    for (int i = 0; i < 8; ++i) {
        box[8 + i] = static_cast<uint8_t>((total >> ((7 - i) * 8)) & 0xFF);
    }
    if (!payload.empty()) {
        std::memcpy(box.data() + 16, payload.data(), payload.size());
    }
    return box;
}

void testObsReplayRing() {
    ObsReplayRing ring;
    ring.configure(10.0, 64ull * 1024ull * 1024ull);

    auto ftyp = makeMp4Box("ftyp", {1, 2, 3, 4});
    auto moov = makeMp4Box("moov", {5, 6, 7, 8, 9, 10});

    // Feed 1 byte at a time to test fragmented box reassembly.
    for (uint8_t b : ftyp) ring.feedBytes(&b, 1, 0.0);
    for (uint8_t b : moov) ring.feedBytes(&b, 1, 0.0);
    assert(ring.hasInitSegment());
    assert(ring.fragmentCount() == 0);

    // Feed 15 fragments across 0..14s (window is 10s -> oldest 0..3s must prune).
    for (int i = 0; i < 15; ++i) {
        std::vector<uint8_t> payload(64, static_cast<uint8_t>(i + 1));
        auto moof = makeMp4Box("moof", payload);
        auto mdat = (i % 2 == 0) ? makeMp4Box64("mdat", payload) : makeMp4Box("mdat", payload);
        ring.feedBytes(moof.data(), moof.size(), static_cast<double>(i));
        ring.feedBytes(mdat.data(), mdat.size(), static_cast<double>(i));
    }

    assert(ring.bufferedDurationSec() <= 10.5);
    assert(ring.fragmentCount() >= 10 && ring.fragmentCount() <= 12);

    auto snap = ring.snapshot(4.0);
    assert(snap.size() > ftyp.size() + moov.size());
    assert(std::memcmp(snap.data(), ftyp.data(), ftyp.size()) == 0);
    assert(std::memcmp(snap.data() + ftyp.size(), moov.data(), moov.size()) == 0);

    // Corrupt oversized box must reset pending cleanly without crashing or OOM.
    uint8_t corrupt[12] = {0x7F, 0xFF, 0xFF, 0xFF, 'm', 'o', 'o', 'f', 1, 2, 3, 4};
    ring.feedBytes(corrupt, sizeof(corrupt), 15.0);
    assert(ring.hasInitSegment());
}

void testObsEncodedPacketRing() {
    ObsEncodedPacketRing ring;
    ring.configure(6.0, 64ull * 1024ull * 1024ull);

    std::vector<uint8_t> vCsd{0x00, 0x00, 0x00, 0x01, 0x67, 0x42};
    std::vector<uint8_t> aCsd{0x11, 0x90};
    ring.setVideoCsd(vCsd.data(), vCsd.size());
    ring.setAudioCsd(aCsd.data(), aCsd.size());
    assert(ring.hasHeader());

    // Push 10 GOPs of 1 second each (keyframe at t = 0..9s, plus P-frame + audio).
    for (int sec = 0; sec < 10; ++sec) {
        int64_t pts = static_cast<int64_t>(sec) * 1'000'000LL;
        std::vector<uint8_t> kData(32, static_cast<uint8_t>(sec));
        ring.pushPacket(true, true, pts, kData.data(), kData.size());
        ring.pushPacket(false, false, pts + 100'000, kData.data(), 16);
        ring.pushPacket(true, false, pts + 500'000, kData.data(), 24);
    }

    assert(ring.bufferedDurationSec() <= 7.0);
    auto snap = ring.snapshot(3.5);
    assert(snap.videoCsd == vCsd);
    assert(snap.audioCsd == aCsd);
    assert(!snap.packets.empty());
    // Snapshot MUST always begin with a video keyframe at PTS 0.
    assert(snap.packets.front().isVideo);
    assert(snap.packets.front().isKeyFrame);
    assert(snap.packets.front().ptsUs == 0);
}

void testAudioDsp() {
    // 1. SPSC Ring wrap-around & consumer trim
    AudioSpscRing spsc(64);
    std::vector<float> in(40 * 2);
    for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<float>(i);
    assert(spsc.push(in.data(), 40) == 40);
    std::vector<float> out(30 * 2);
    assert(spsc.pop(out.data(), 30) == 30);
    for (size_t i = 0; i < 60; ++i) assert(out[i] == static_cast<float>(i));
    assert(spsc.push(in.data(), 40) == 40);
    assert(spsc.availableFrames() == 50);
    assert(spsc.discardOldestKeep(12) == 38);
    assert(spsc.availableFrames() == 12);

    // 2. ContinuousStereoResampler 44.1kHz -> 48kHz seamless chunk boundary test
    ContinuousStereoResampler resampler;
    constexpr int inRate = 44100;
    constexpr int outRate = 48000;
    constexpr double freq = 440.0;
    constexpr double twoPi = 6.2831853071795864769;

    std::vector<float> resampledAll;
    std::vector<float> chunkIn(173 * 2);
    std::vector<float> chunkOut(512 * 2);
    size_t sampleIdx = 0;
    for (int chunk = 0; chunk < 12; ++chunk) {
        for (size_t i = 0; i < 173; ++i) {
            float v = static_cast<float>(std::sin(twoPi * freq * static_cast<double>(sampleIdx) / inRate));
            chunkIn[i * 2 + 0] = v;
            chunkIn[i * 2 + 1] = -v;
            ++sampleIdx;
        }
        size_t got = resampler.process(chunkIn.data(), 173, inRate, outRate, chunkOut.data(), 512);
        assert(got > 0);
        resampledAll.insert(resampledAll.end(), chunkOut.data(), chunkOut.data() + got * 2);
    }

    // Verify smooth sine continuity across every sample (no boundary clicks/jumps!)
    float maxDelta = 0.f;
    size_t totalOutFrames = resampledAll.size() / 2;
    for (size_t i = 1; i < totalOutFrames; ++i) {
        float d = std::abs(resampledAll[i * 2] - resampledAll[(i - 1) * 2]);
        if (d > maxDelta) maxDelta = d;
        assert(std::abs(resampledAll[i * 2] + resampledAll[i * 2 + 1]) < 1e-4f);
    }
    // Expected max delta per 48kHz sample at 440Hz is ~0.0576; any chunk discontinuity would spike > 0.25.
    assert(maxDelta < 0.08f);

    // 3. AudioDelayLine
    AudioDelayLine delay(100);
    std::vector<float> impulse(20 * 2, 0.f);
    impulse[0] = 1.f;
    impulse[1] = 1.f;
    delay.process(impulse.data(), 20, 5);
    assert(impulse[0] == 0.f);
    assert(impulse[5 * 2] == 1.f);

    // 4. VocalNoiseGate attack + hold + release
    VocalNoiseGate gate;
    float l = 0.5f, r = 0.5f;
    for (int i = 0; i < 200; ++i) {
        l = 0.5f; r = 0.5f;
        gate.processSample(l, r, 0.05f, 100, true);
    }
    assert(gate.envelope() > 0.9f);
    // Drop below threshold; hold must keep envelope open for 100 samples.
    for (int i = 0; i < 50; ++i) {
        l = 0.001f; r = 0.001f;
        gate.processSample(l, r, 0.05f, 100, false);
    }
    assert(gate.envelope() > 0.9f);
}

void testObsUtils() {
    assert(containsCaseInsensitive("Eclipse-Menu/HitBoxes", "hitbox"));
    assert(!containsCaseInsensitive("PlayLayer", "megahack"));
    assert(sanitizeTeeArg("C:\\Users\\test:dir\\[1]|a") == "C\\:/Users/test\\:dir/\\[1\\]\\|a");
    assert(sanitizeObsFilename("Bloodbath (Extreme)!!", 12) == "Bloodbath_Ex");
    assert(sanitizeObsFilename("   ***   ", 12) == "GD");
}

} // namespace

int main() {
    testObsReplayRing();
    testObsEncodedPacketRing();
    testAudioDsp();
    testObsUtils();
    return 0;
}
