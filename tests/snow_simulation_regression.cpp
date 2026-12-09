#include "../src/features/snow/SnowConfig.hpp"
#include "../src/features/snow/SnowSimulation.hpp"
#include "../src/features/snow/SnowmanSimulation.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace paimon::snow;

namespace {

AtlasLayout makeTestAtlas() {
    AtlasLayout atlas;
    atlas.bokeh = {0.02f, 0.02f, 0.48f, 0.48f};
    atlas.flakeDot = {0.52f, 0.02f, 0.98f, 0.48f};
    atlas.crystal = {0.02f, 0.52f, 0.48f, 0.98f};
    atlas.sparkle = {0.52f, 0.52f, 0.85f, 0.85f};
    atlas.capStrip = {0.93f, 0.52f, 0.60f, 0.89f, 0.98f};
    return atlas;
}

void fillRectAlpha(std::vector<uint8_t>& rgba, int w, int h, int x0, int y0, int x1, int y1, uint8_t a) {
    for (int y = std::max(0, y0); y < std::min(h, y1); ++y) {
        for (int x = std::max(0, x0); x < std::min(w, x1); ++x) {
            size_t const idx = static_cast<size_t>((y * w + x) * 4);
            rgba[idx + 0] = 255;
            rgba[idx + 1] = 255;
            rgba[idx + 2] = 255;
            rgba[idx + 3] = a;
        }
    }
}

} // namespace

int main() {
    SnowConfig cfg{};
    assert(cfg.mainMenuOnly == true);
    applyPreset(cfg, SnowPreset::Cozy);
    assert(targetFlakeCount(cfg, false) == 145);
    assert(targetFlakeCount(cfg, true) == 90);

    // 1. Test stepped cross ('+') mask (like GD Play button: high top bar + lower cyan shoulders)
    {
        int const w = 48, h = 32;
        std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4u, 0u);
        fillRectAlpha(rgba, w, h, 4, 4, 44, 22, 255);  // lower outer corners / horizontal arm
        fillRectAlpha(rgba, w, h, 16, 2, 32, 30, 255); // tall vertical arm

        ContourProfile cross = buildProfileFromAlphaMask(rgba.data(), w, h, 1.0f, false);
        assert(cross.valid);
        // Center top bins should be near ~0.92, outer shoulders near ~0.67
        assert(cross.surfaceY[16] > 0.85f);
        assert(cross.surfaceY[5] > 0.55f && cross.surfaceY[5] < 0.78f);
        assert(cross.catchWeight[16] > 0.5f);
    }

    // 2. Test two-word wide logo mask (like "GEOMETRY DASH" with empty gap in the middle)
    {
        int const w = 96, h = 32;
        std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4u, 0u);
        fillRectAlpha(rgba, w, h, 4, 6, 40, 26, 255);  // left word
        fillRectAlpha(rgba, w, h, 56, 6, 92, 26, 255); // right word

        ContourProfile logo = buildProfileFromAlphaMask(rgba.data(), w, h, 5.0f, true);
        assert(logo.valid);
        assert(logo.surfaceY[6] > 0.70f);
        assert(logo.surfaceY[15] < 0.f); // empty air in gap
        assert(logo.catchWeight[15] == 0.f);
        assert(logo.surfaceY[25] > 0.70f);
    }

    // 3. Test Daily-chest-like mask (narrow upper chest lid + wide lower "DAILY" text)
    {
        int const w = 48, h = 32;
        std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4u, 0u);
        fillRectAlpha(rgba, w, h, 14, 14, 34, 29, 255); // chest
        fillRectAlpha(rgba, w, h, 2, 1, 46, 8, 255);    // bottom "DAILY" label

        ContourProfile daily = buildProfileFromAlphaMask(rgba.data(), w, h, 1.0f, false);
        assert(daily.valid);
        assert(daily.surfaceY[16] > 0.80f);
        assert(daily.surfaceY[1] < 0.f); // bottom label ignored
    }

    // 4. Test analytical profiles
    ContourProfile circle = makeCircleProfile();
    assert(circle.valid);
    assert(circle.surfaceY[16] > 0.90f);
    assert(circle.surfaceY[0] < 0.f);

    ContourProfile rect = makeRoundedRectProfile();
    assert(rect.valid);
    assert(rect.surfaceY[16] > 0.90f);

    // 5. Full simulation + accumulation + brushing + multi-segment buildVertices
    SnowSimulation sim;
    ButtonLedge ledge{};
    ledge.id = 101;
    ledge.origin = {180.f, 120.f};
    ledge.axisX = {180.f, 0.f};
    ledge.axisY = {0.f, 44.f};
    ledge.contour = makeRoundedRectProfile();

    std::vector<ButtonLedge> ledges = {ledge};
    std::vector<BrushStroke> noStrokes;
    for (int f = 0; f < 240; ++f) {
        sim.step(1.f / 60.f, {569.f, 320.f}, cfg, false, ledges, noStrokes);
    }

    assert(sim.activeFlakeCount() == 145);
    assert(sim.caps().size() == 1);
    float const midHeight = sim.caps().front().bins[SnowSimulation::kCapBins / 2];
    assert(midHeight > 0.8f);
    assert(sim.snowyButtonCount() == 1);

    // Brush left half: 1 gentle swipe leaves snow (realistic resistance) and pushes forward,
    // while repeated brisk swipes progressively clear the snow down cleanly.
    float const leftBefore = sim.caps().front().bins[6];
    float const rightBefore = sim.caps().front().bins[SnowSimulation::kCapBins - 5];
    std::vector<BrushStroke> gentleStroke = {{
        {185.f, 162.f},
        {245.f, 164.f},
        {180.f, 10.f},
        36.f,
        0.72f
    }};
    sim.step(1.f / 60.f, {569.f, 320.f}, cfg, false, ledges, gentleStroke);
    float const leftAfterOne = sim.caps().front().bins[6];
    assert(leftAfterOne < leftBefore);
    assert(leftAfterOne > leftBefore * 0.25f); // Not wiped out in 1 gentle pass

    std::vector<BrushStroke> briskStroke = {{
        {185.f, 162.f},
        {255.f, 164.f},
        {420.f, 20.f},
        40.f,
        1.15f
    }};
    for (int pass = 0; pass < 5; ++pass) {
        sim.step(1.f / 60.f, {569.f, 320.f}, cfg, false, ledges, briskStroke);
    }

    float const leftAfter = sim.caps().front().bins[6];
    float const rightAfter = sim.caps().front().bins[SnowSimulation::kCapBins - 5];
    assert(leftAfter < 0.8f);
    assert(rightAfter > rightBefore * 0.55f);
    assert(!sim.puffs().empty());

    // FPS independence check: 12 micro-steps (240fps style) over 60pt shouldn't instant-wipe on pass 1
    SnowSimulation sim240;
    for (int f = 0; f < 240; ++f) {
        sim240.step(1.f / 60.f, {569.f, 320.f}, cfg, false, ledges, noStrokes);
    }
    float const before240 = sim240.caps().front().bins[6];
    for (int s = 0; s < 12; ++s) {
        float const x0 = 185.f + static_cast<float>(s) * 5.f;
        std::vector<BrushStroke> sub = {{
            {x0, 162.f},
            {x0 + 5.f, 162.f},
            {220.f, 0.f},
            36.f,
            0.72f
        }};
        sim240.step(1.f / 240.f, {569.f, 320.f}, cfg, false, ledges, sub);
    }
    float const after240 = sim240.caps().front().bins[6];
    assert(after240 < before240);
    assert(after240 > before240 * 0.20f);

    std::vector<Vertex> verts;
    AtlasLayout const atlas = makeTestAtlas();
    sim.buildVertices(verts, atlas, cfg);
    assert(!verts.empty());
    assert(verts.size() % 3 == 0);
    for (auto const& v : verts) {
        assert(std::isfinite(v.x) && std::isfinite(v.y));
        assert(v.u >= 0.f && v.u <= 1.f);
        assert(v.v >= 0.f && v.v <= 1.f);
    }

    // Clipped ledge check
    ButtonLedge clipped = ledge;
    clipped.id = 202;
    clipped.hasClip = true;
    clipped.clipRect = {210.f, 100.f, 100.f, 120.f};
    sim.clearCaps();
    for (int f = 0; f < 180; ++f) {
        sim.step(1.f / 60.f, {569.f, 320.f}, cfg, false, {clipped}, noStrokes);
    }
    sim.buildVertices(verts, atlas, cfg);
    assert(!verts.empty());
    assert(verts.size() % 3 == 0);

    sim.blowAllSnowAway();
    assert(sim.snowyButtonCount() == 0);
    assert(!sim.puffs().empty());

    // 6. Snowman 1-in-50 spawn probability & realistic disassembly physics
    {
        SnowmanSimulation sm;
        sm.seed(1234567u);
        int spawns = 0;
        for (int trial = 0; trial < 5000; ++trial) {
            if (sm.tryRollSpawn(569.f, 90.f)) {
                ++spawns;
                sm.reset();
            }
        }
        // Expected ~100 spawns out of 5000 (1/50); verify realistic binomial window
        assert(spawns >= 55 && spawns <= 155);

        sm.forceSpawn(300.f, 90.f);
        assert(sm.state() == SnowmanState::Intact);
        sm.step(1.f / 60.f, 90.f, true, {300.f, 175.f}, {280.f, 0.f}, false);
        assert(sm.state() == SnowmanState::Intact); // High overhead cube does not break it

        // Ground cube crashes through snowman -> disassembles into 8 flying pieces + burst puffs
        sm.step(1.f / 60.f, 90.f, true, {298.f, 106.f}, {320.f, 0.f}, false);
        assert(sm.state() == SnowmanState::Disassembling);
        assert(!sm.puffs().empty());

        std::vector<Vertex> smVerts;
        sm.buildVertices(smVerts, atlas, cfg);
        assert(!smVerts.empty());
        assert(smVerts.size() % 3 == 0);
        for (auto const& v : smVerts) {
            assert(std::isfinite(v.x) && std::isfinite(v.y));
            assert(v.u >= 0.f && v.u <= 1.f);
            assert(v.v >= 0.f && v.v <= 1.f);
        }

        // Step 1.5s -> pieces bounce cleanly and never sink below groundY + radius
        for (int f = 0; f < 90; ++f) {
            sm.step(1.f / 60.f, 90.f, false, {}, {}, false);
        }
        for (auto const& p : sm.pieces()) {
            assert(std::isfinite(p.x) && std::isfinite(p.y));
            assert(p.y >= 90.f + p.radius - 0.01f);
        }

        // Step another 4 seconds -> fades out cleanly back to None
        for (int f = 0; f < 240; ++f) {
            sm.step(1.f / 60.f, 90.f, false, {}, {}, false);
        }
        assert(sm.state() == SnowmanState::None);
    }

    std::cout << "PASS: snow_simulation_regression (" << verts.size() << " vertices)\n";
    return 0;
}
