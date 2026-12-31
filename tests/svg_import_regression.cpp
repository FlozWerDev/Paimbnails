#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "../src/features/gif-import/services/GifSvgImporter.hpp"
#include "../src/features/gif-import/services/GifPrimitiveSerializer.hpp"
#include "../src/features/gif-import/services/ColorSpace.cpp"
#include "../src/features/gif-import/services/GifParallel.cpp"
#include "../src/features/gif-import/services/GifShapeRaster.cpp"
#include "../src/features/gif-import/services/GifVectorMath.cpp"
#include "../src/features/gif-import/services/GifMotionPlanner.cpp"
#include "../src/features/gif-import/services/GifStampCatalog.cpp"
#include "../src/features/gif-import/services/GifArtVectorizer.cpp"
#include "../src/features/gif-import/services/GifSvgImporter.cpp"

using namespace paimon::gifimport;

namespace {

bool check(bool cond, char const* label) {
    if (!cond) std::cerr << "FAIL: " << label << '\n';
    else std::cout << "PASS: " << label << '\n';
    return cond;
}

bool testDirectRectAndCircle() {
    std::string const svg = R"svg(
        <svg viewBox="0 0 200 200" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="200" height="200" fill="#ffffff"/>
            <rect x="20" y="30" width="80" height="50" fill="#e03040"/>
            <circle cx="140" cy="140" r="35" fill="#2060e0"/>
        </svg>
    )svg";
    SvgOptions opt;
    opt.dimension = 100;
    opt.maxColors = 8;
    auto res = buildSvgPlan(svg, opt);
    bool ok = static_cast<bool>(res) &&
        res.plan.totalObjects == 3 &&
        res.plan.blockObjects == 2 &&
        res.plan.circleObjects == 1 &&
        res.plan.triangleObjects == 0 &&
        res.plan.palette.size() == 3;
    return check(ok, "direct rect + circle -> 3 exact GD primitives");
}

bool testOccludedShapePruned() {
    std::string const svg = R"svg(
        <svg viewBox="0 0 200 200" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="200" height="200" fill="#ffffff"/>
            <rect x="50" y="50" width="60" height="60" fill="#ff0000"/>
            <rect x="20" y="20" width="160" height="160" fill="#00aa44"/>
        </svg>
    )svg";
    SvgOptions opt;
    opt.dimension = 100;
    auto res = buildSvgPlan(svg, opt);
    bool ok = static_cast<bool>(res) &&
        res.plan.totalObjects == 2 &&
        res.stats.occludedPruned >= 1;
    return check(ok, "100% occluded shape pruned cleanly");
}

bool testPlanarPartitionHoleEliminationAndSameColorMerge() {
    // Planar partition: white outer frame with hole filled by two adjacent near-identical red halves.
    std::string const svg = R"svg(
        <svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
            <path fill="#ffffff" d="M 0 0 L 100 0 L 100 100 L 0 100 Z M 20 20 L 20 80 L 50 80 L 80 80 L 80 20 L 50 20 Z"/>
            <path fill="#d02030" d="M 20 20 L 50 20 L 50 80 L 20 80 Z"/>
            <path fill="#d12131" d="M 50 20 L 80 20 L 80 80 L 50 80 Z"/>
        </svg>
    )svg";
    SvgOptions opt;
    opt.dimension = 100;
    opt.maxColors = 8;
    auto res = buildSvgPlan(svg, opt);
    bool ok = static_cast<bool>(res) &&
        res.stats.planarPartition &&
        res.plan.palette.size() == 2 &&
        res.plan.totalObjects == 2 &&
        res.plan.blockObjects == 2 &&
        res.plan.triangleObjects == 0;
    return check(ok, "planar partition fuses near-identical red halves + backdrop -> 2 blocks");
}

bool testLayeredPathWithHoleTriangulation() {
    // Non-planar single path with an open transparent hole -> exercises hole-bridging earcut.
    std::string const svg = R"svg(
        <svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
            <path fill="#2244aa" d="M 10 10 L 90 10 L 90 90 L 10 90 Z M 35 35 L 35 65 L 65 65 L 65 35 Z"/>
        </svg>
    )svg";
    SvgOptions opt;
    opt.dimension = 100;
    auto res = buildSvgPlan(svg, opt);
    if (!res) return check(false, "layered hole path build failed");
    auto frame = renderPlanFrame(res.plan, 0, 1);
    auto alphaAt = [&](int x, int y) {
        return frame[(static_cast<std::size_t>(y) * res.plan.width + x) * 4 + 3];
    };
    bool ok = alphaAt(50, 50) == 0 && alphaAt(20, 50) == 255 && alphaAt(80, 50) == 255;
    return check(ok, "layered path with transparent hole renders center empty and border solid");
}

bool testCurvedPathNoExtremeSkewAndValidSerialization() {
    std::string const svg = R"svg(
        <svg viewBox="0 0 400 400" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="400" height="400" fill="#ffffff"/>
            <path fill="#302050" d="M 50 200 C 50 60 350 60 350 200 C 350 340 50 340 50 200 Z"/>
            <path fill="#f0c040" d="M 200 100 L 230 175 L 310 180 L 245 225 L 265 305 L 200 260 L 135 305 L 155 225 L 90 180 L 170 175 Z"/>
        </svg>
    )svg";
    SvgOptions opt;
    opt.dimension = 200;
    auto res = buildSvgPlan(svg, opt);
    if (!res) return check(false, "curved path + star build failed");
    float maxSkew = 0.f;
    for (auto const& o : res.plan.staticObjects) {
        maxSkew = std::max(maxSkew, std::abs(o.skew));
    }
    // Verify GD serialization produces non-empty parseable entries with no NaN/Inf.
    std::string payload;
    auto shapes = defaultShapes();
    PrimitivePlacement placement;
    placement.imageHeight = res.plan.height;
    for (auto const& o : res.plan.staticObjects) {
        PrimitiveStyle style{shapes[shapeIndex(o.kind)], o.color + 1, nullptr};
        appendSerializedPrimitive(payload, o, style, placement);
    }
    bool noNan = payload.find("nan") == std::string::npos &&
                 payload.find("inf") == std::string::npos;
    // The smooth oval should fit 1 Circle!
    bool ok = res.stats.ellipsesFitted >= 1 && maxSkew <= 74.5f && noNan &&
              res.plan.totalObjects <= 15 && res.plan.frames.size() == 1 &&
              isSvgBytes(reinterpret_cast<std::uint8_t const*>(svg.data()), svg.size()) &&
              isSvgFile("test.SVG");
    return check(ok, "curved oval fits 1 Circle, star stays compact, skew<=74.5, valid GD payload & frame");
}

bool testModeUsesSvgConversionPolicy() {
    bool ok =
        !modeUsesSvgConversion(ImportMode::Blocks) &&
        !modeUsesSvgConversion(ImportMode::Blur) &&
        !modeUsesSvgConversion(ImportMode::Circles) &&
        modeUsesSvgConversion(ImportMode::Art) &&
        modeUsesSvgConversion(ImportMode::Paint) &&
        modeUsesSvgConversion(ImportMode::Render) &&
        modeUsesSvgConversion(ImportMode::Free) &&
        modeUsesSvgConversion(ImportMode::Vert) &&
        !modeUsesSvgConversion(ImportMode::VertX) &&
        modeUsesSvgConversion(ImportMode::Svg);
    return check(ok, "modeUsesSvgConversion excludes only Blocks(pixel), Blur, Circles");
}

bool testAnimatedSvgPlanSharedStaticPaletteAndTriggers() {
    std::string const f0 = R"svg(
        <svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="100" height="100" fill="#ffffff"/>
            <circle cx="25" cy="50" r="15" fill="#e03040"/>
        </svg>
    )svg";
    std::string const f1 = R"svg(
        <svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="100" height="100" fill="#ffffff"/>
            <circle cx="75" cy="50" r="15" fill="#2060e0"/>
        </svg>
    )svg";
    std::vector<SvgFrame> frames{
        {80, f0},
        {90, f1},
        {80, f0}, // repeated frame -> should reuse track 0!
    };
    SvgOptions opt;
    opt.dimension = 100;
    opt.maxColors = 4;
    opt.objectBudget = 500;

    auto resLoop = buildAnimatedSvgPlan(frames, opt, true, 6);
    auto resOnce = buildAnimatedSvgPlan(frames, opt, false, 6);
    if (!resLoop || !resOnce) return check(false, "animated SVG plan build failed");

    auto const& p = resLoop.plan;
    // Expected triggers for loop=true with 3 frames (0: track0, 1: track1, 2: track0):
    // init off: track1 (!vis[0]) -> 1
    // init spawn -> 1
    // frame 0 (prev=2): track0 vis(0)==vis(2)=1, track1 vis(0)==vis(2)=0 -> 0 alphas + 1 spawn
    // frame 1 (prev=0): track0 off, track1 on -> 2 alphas + 1 spawn
    // frame 2 (prev=1): track0 on, track1 off -> 2 alphas + 1 spawn
    // Total triggers = 1 + 1 + 1 + 3 + 3 = 9!
    // Expected triggers for loop=false:
    // init off: 1, init spawn: 1
    // frame 1 (prev=0): 2 alphas + 1 spawn
    // frame 2 (prev=1): 2 alphas + 0 spawn
    // Total triggers = 1 + 1 + 3 + 2 = 7!
    auto px0 = renderPlanFrame(p, 0, 1, false);
    auto px1 = renderPlanFrame(p, 1, 1, false);
    auto atR = [&](std::vector<std::uint8_t> const& buf, int x, int y) {
        return buf[(static_cast<std::size_t>(y) * p.width + x) * 4];
    };
    auto atB = [&](std::vector<std::uint8_t> const& buf, int x, int y) {
        return buf[(static_cast<std::size_t>(y) * p.width + x) * 4 + 2];
    };

    bool ok =
        p.frames.size() == 3 &&
        p.sourceFrames == 6 &&
        p.sampledFrames == 3 &&
        p.palette.size() <= 4 &&
        p.staticObjects.size() == 1 && // shared white backdrop extracted!
        p.tracks.size() == 2 &&        // frame 0 and frame 2 share 1 track!
        p.visualObjects == 3 &&        // 1 static backdrop + 2 circles
        p.triggerObjects == 9 &&
        p.totalObjects == 12 &&
        resOnce.plan.triggerObjects == 7 &&
        resOnce.plan.totalObjects == 10 &&
        atR(px0, 25, 50) > 180 && atB(px0, 25, 50) < 100 && // red circle on left in frame 0
        atB(px1, 75, 50) > 180 && atR(px1, 75, 50) < 100;   // blue circle on right in frame 1
    return check(ok, "animated SVG plan shares static backdrop, deduplicates frames, unifies palette, exact triggers");
}

bool testRoundedRectAndCapsuleExactPrimitives() {
    // Pure rounded rectangle (path with 4 circular arcs -> 2 Blocks + 4 Circles = 6 objs, 0 tris)
    // and pure capsule (path with 2 semicircular ends -> 1 Block + 2 Circles = 3 objs, 0 tris).
    std::string const svg = R"svg(
        <svg viewBox="0 0 200 200" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="200" height="200" fill="#ffffff"/>
            <rect x="20" y="20" width="160" height="80" rx="20" ry="20" fill="#3060d0"/>
            <rect x="30" y="130" width="140" height="40" rx="20" ry="20" fill="#e04050"/>
        </svg>
    )svg";
    SvgOptions opt;
    opt.dimension = 200;
    opt.maxColors = 4;
    auto res = buildSvgPlan(svg, opt);
    if (!res) return check(false, "rounded rect + capsule build failed");

    int tris = 0, blks = 0, cirs = 0;
    for (auto const& o : res.plan.staticObjects) {
        if (o.kind == PrimitiveKind::Triangle) ++tris;
        else if (o.kind == PrimitiveKind::Block) ++blks;
        else if (o.kind == PrimitiveKind::Circle) ++cirs;
    }
    auto px = renderPlanFrame(res.plan, 0, 1, false);
    auto rgbAt = [&](int x, int y) {
        std::size_t i = (static_cast<std::size_t>(y) * res.plan.width + x) * 4;
        return std::array<int, 3>{px[i], px[i + 1], px[i + 2]};
    };
    auto insideRounded = rgbAt(100, 60);
    auto cornerRounded = rgbAt(22, 22); // outside rounded corner -> white backdrop!
    auto insideCapsule = rgbAt(100, 150);
    auto capEnd = rgbAt(35, 150);

    bool ok =
        tris == 0 &&
        res.plan.staticObjects.size() <= 10 && // 1 backdrop + 6 rounded rect + 3 capsule
        blks >= 3 && cirs >= 6 &&
        insideRounded[2] > 170 && insideRounded[0] < 90 &&
        cornerRounded[0] > 230 && cornerRounded[1] > 230 && cornerRounded[2] > 230 &&
        insideCapsule[0] > 180 && insideCapsule[2] < 110 &&
        capEnd[0] > 180 && capEnd[2] < 110;
    return check(ok, "rounded rect (<=6 objs) and capsule (<=3 objs) emit Blocks+Circles with 0 triangles");
}

bool testPositiveRotationWrappingInSerializer() {
    // Allium v1.0.10 fix: GD loses 0.01 precision on negative rotations when saving.
    // Verify fields 6, 131, and 132 always serialize in [0, 360).
    Primitive p{};
    p.x = 50.f;
    p.y = 50.f;
    p.width = 40.f;
    p.height = 20.f;
    p.rotation = -37.25f;
    p.skew = -22.5f;
    p.kind = PrimitiveKind::Triangle;
    p.color = 0;
    p.layer = 1;

    std::string out;
    PrimitiveStyle style{defaultShapes()[shapeIndex(p.kind)], 1, nullptr};
    PrimitivePlacement placement;
    placement.imageHeight = 100;
    appendSerializedPrimitive(out, p, style, placement);

    bool hasKey6 = false, hasKey131 = false, hasKey132 = false;
    bool allPositive = true;
    std::size_t pos = 0;
    while (pos < out.size()) {
        std::size_t c1 = out.find(',', pos);
        if (c1 == std::string::npos) break;
        std::size_t c2 = out.find(',', c1 + 1);
        std::string key = out.substr(pos, c1 - pos);
        std::string val = (c2 == std::string::npos) ? out.substr(c1 + 1) : out.substr(c1 + 1, c2 - c1 - 1);
        if (key == "6" || key == "131" || key == "132") {
            float v = std::stof(val);
            if (key == "6") hasKey6 = true;
            if (key == "131") hasKey131 = true;
            if (key == "132") hasKey132 = true;
            if (v < 0.f || v >= 360.f) allPositive = false;
        }
        if (c2 == std::string::npos) break;
        pos = c2 + 1;
    }
    return check(hasKey6 && hasKey131 && hasKey132 && allPositive,
                 "serializer wraps negative rotation/skew fields (6,131,132) into [0, 360)");
}

bool testOverlappingSameColorPruningNoHole() {
    // Two overlapping same-color shapes at different Z-layers over a contrasting backdrop:
    // the top shape must NOT mutually annihilate with the bottom shape during pruning!
    std::string const svg = R"svg(
        <svg viewBox="0 0 120 120" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="120" height="120" fill="#101010"/>
            <rect x="20" y="20" width="80" height="80" fill="#f05070"/>
            <rect x="20" y="20" width="80" height="80" fill="#f05070"/>
            <circle cx="60" cy="60" r="24" fill="#f05070"/>
        </svg>
    )svg";
    SvgOptions opt;
    opt.dimension = 120;
    opt.maxColors = 4;
    auto res = buildSvgPlan(svg, opt);
    if (!res) return check(false, "overlapping same-color build failed");

    auto px = renderPlanFrame(res.plan, 0, 1, false);
    auto atR = [&](int x, int y) {
        return px[(static_cast<std::size_t>(y) * res.plan.width + x) * 4];
    };
    bool ok =
        res.plan.staticObjects.size() <= 3 &&
        atR(60, 60) > 200 && // center solidly pink (no mutual-annihilation hole!)
        atR(30, 30) > 200 &&
        atR(5, 5) < 40;
    return check(ok, "overlapping same-color primitives prune cleanly without leaving holes");
}

bool testCurvedArcChopperAndCompactDShape() {
    // A D-shape (flat left edge + large semicircular right arc): convex arc chopper should
    // replace the curved arc with a Circle and keep total objects very compact with skew <= 74.5!
    std::string const svg = R"svg(
        <svg viewBox="0 0 200 200" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="200" height="200" fill="#ffffff"/>
            <path d="M 20 30 L 100 30 A 70 70 0 0 1 100 170 L 20 170 Z" fill="#20a080"/>
        </svg>
    )svg";
    SvgOptions opt;
    opt.dimension = 200;
    opt.maxColors = 4;
    auto res = buildSvgPlan(svg, opt);
    if (!res) return check(false, "D-shape build failed");

    int cirs = 0;
    float maxSkew = 0.f;
    for (auto const& o : res.plan.staticObjects) {
        if (o.kind == PrimitiveKind::Circle) ++cirs;
        maxSkew = std::max(maxSkew, std::abs(o.skew));
    }
    auto px = renderPlanFrame(res.plan, 0, 1, false);
    auto rgbAt = [&](int x, int y) {
        std::size_t i = (static_cast<std::size_t>(y) * res.plan.width + x) * 4;
        return std::array<int, 3>{px[i], px[i + 1], px[i + 2]};
    };
    auto midLeft = rgbAt(60, 100);
    auto midArc = rgbAt(155, 100);
    auto outsideTopRight = rgbAt(175, 35);

    bool ok =
        cirs >= 1 &&
        res.plan.staticObjects.size() <= 6 && // 1 backdrop + 1 Block + 1 Circle (+ at most minor core)
        maxSkew <= 74.5f &&
        midLeft[1] > 120 && midLeft[0] < 80 &&
        midArc[1] > 120 && midArc[0] < 80 &&
        outsideTopRight[0] > 230 && outsideTopRight[1] > 230 && outsideTopRight[2] > 230;
    return check(ok, "D-shape convex arc chops into Circle + compact core with <=6 objs and skew<=74.5");
}

bool testLayeredCoveredHoleAndConsolidationLossless() {
    // Non-planar layered SVG with:
    //  1) A hole completely covered by a higher-Z green square (should eliminate hole cleanly).
    //  2) Two collinear touching red rectangles (should fuse into 1 Block losslessly).
    std::string const svg = R"svg(
        <svg viewBox="0 0 200 200" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="200" height="200" fill="#f8f8f8"/>
            <path fill="#2244aa" d="M 20 20 L 180 20 L 180 180 L 20 180 Z M 60 60 L 60 140 L 140 140 L 140 60 Z"/>
            <rect x="55" y="55" width="90" height="90" fill="#20aa50"/>
            <rect x="10" y="10" width="40" height="20" fill="#e03040"/>
            <rect x="50" y="10" width="40" height="20" fill="#e03040"/>
        </svg>
    )svg";
    SvgOptions opt;
    opt.dimension = 100;
    opt.maxColors = 8;
    auto res = buildSvgPlan(svg, opt);
    if (!res) return check(false, "layered covered-hole + consolidation build failed");

    auto px = renderPlanFrame(res.plan, 0, 1, false);
    auto rgbAt = [&](int x, int y) {
        std::size_t i = (static_cast<std::size_t>(y) * res.plan.width + x) * 4;
        return std::array<int, 3>{px[i], px[i + 1], px[i + 2]};
    };
    auto centerGreen = rgbAt(50, 50);
    auto blueRing = rgbAt(20, 50);
    auto redBarLeft = rgbAt(15, 10);
    auto redBarRight = rgbAt(35, 10);

    bool ok =
        res.stats.eliminatedHoles >= 1 &&
        res.plan.totalObjects <= 4 && // 1 backdrop + 1 blue + 1 green + 1 fused red!
        centerGreen[1] > 140 && centerGreen[0] < 70 &&
        blueRing[2] > 140 && blueRing[0] < 70 &&
        redBarLeft[0] > 190 && redBarRight[0] > 190;
    return check(ok, "layered covered hole eliminated & collinear same-color blocks fused losslessly");
}

bool testAnimatedSvgOcclusionAwareStaticLift() {
    // 4-frame animation where a red square moves across a blue square (completely covering it
    // on frames 1 & 2 if the blue square sits underneath). Actually let's put the red square
    // completely covering the blue square on frames 1 & 2 in SVG paint order (higher Z)!
    std::string const f0 = R"svg(
        <svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="100" height="100" fill="#ffffff"/>
            <rect x="40" y="40" width="20" height="20" fill="#2060e0"/>
            <rect x="5" y="5" width="20" height="20" fill="#e03040"/>
        </svg>
    )svg";
    std::string const f1 = R"svg(
        <svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="100" height="100" fill="#ffffff"/>
            <rect x="30" y="30" width="40" height="40" fill="#e03040"/>
        </svg>
    )svg";
    std::string const f2 = R"svg(
        <svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="100" height="100" fill="#ffffff"/>
            <rect x="40" y="40" width="20" height="20" fill="#2060e0"/>
            <rect x="75" y="5" width="20" height="20" fill="#e03040"/>
        </svg>
    )svg";
    std::vector<SvgFrame> frames{{80, f0}, {80, f1}, {80, f2}, {80, f1}};
    SvgOptions opt;
    opt.dimension = 100;
    opt.maxColors = 4;
    opt.objectBudget = 500;
    auto res = buildAnimatedSvgPlan(frames, opt, true, 4, {}, nullptr, false);
    if (!res) return check(false, "occlusion-aware static lift build failed");

    // Both white backdrop AND blue square (covered by red on frames 1 & 3) lift into staticObjects!
    auto px0 = renderPlanFrame(res.plan, 0, 1, false);
    auto px1 = renderPlanFrame(res.plan, 1, 1, false);
    auto at = [&](std::vector<std::uint8_t> const& buf, int x, int y) {
        std::size_t i = (static_cast<std::size_t>(y) * res.plan.width + x) * 4;
        return std::array<int, 3>{buf[i], buf[i + 1], buf[i + 2]};
    };
    auto f0Center = at(px0, 50, 50); // blue
    auto f1Center = at(px1, 50, 50); // red (covering blue!)
    bool ok =
        res.plan.staticObjects.size() == 2 &&
        f0Center[2] > 180 && f0Center[0] < 90 &&
        f1Center[0] > 180 && f1Center[2] < 90;
    return check(ok, "animated SVG lifts occluded under-layer shape into staticObjects losslessly");
}

bool testAnimatedSvgPartialSpanTrackSharing() {
    // 6-frame animation: green bar appears on frames 0,1,2 while red indicator moves each frame.
    auto makeFrame = [](int f) {
        std::string bar = (f < 3)
            ? R"(<rect x="10" y="70" width="80" height="15" fill="#20b050"/>)"
            : "";
        std::string dot = "<rect x=\"" + std::to_string(10 + f * 12) +
            "\" y=\"15\" width=\"10\" height=\"10\" fill=\"#e03040\"/>";
        return std::string(R"svg(<svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">)svg") +
            R"(<rect x="0" y="0" width="100" height="100" fill="#ffffff"/>)" +
            bar + dot + "</svg>";
    };
    std::vector<SvgFrame> frames;
    for (int f = 0; f < 6; ++f) frames.push_back({80, makeFrame(f)});
    SvgOptions opt;
    opt.dimension = 100;
    opt.maxColors = 4;
    opt.objectBudget = 500;
    auto res = buildAnimatedSvgPlan(frames, opt, true, 6, {}, nullptr, false);
    if (!res) return check(false, "partial span sharing build failed");

    // Green bar must be emitted ONCE across frames {0,1,2} (not 3 copies!).
    int greenCount = 0;
    for (auto const& t : res.plan.tracks) {
        if (visibleAt(t.mask, 0) && visibleAt(t.mask, 1) && visibleAt(t.mask, 2) &&
            !visibleAt(t.mask, 3) && !visibleAt(t.mask, 4) && !visibleAt(t.mask, 5)) {
            greenCount += static_cast<int>(t.objects.size());
        }
    }
    auto px1 = renderPlanFrame(res.plan, 1, 1, false);
    auto px4 = renderPlanFrame(res.plan, 4, 1, false);
    auto atG = [&](std::vector<std::uint8_t> const& buf, int x, int y) {
        return buf[(static_cast<std::size_t>(y) * res.plan.width + x) * 4 + 1];
    };
    bool ok =
        greenCount == 1 &&
        atG(px1, 50, 77) > 140 &&
        atG(px4, 50, 77) > 230; // white background when hidden
    return check(ok, "animated SVG shares partial-span {0,1,2} object in 1 VisibilityTrack");
}

bool testAnimatedSvgMotionTrackReuse() {
    // 8-frame animation: a 3-primitive character translates horizontally (+8 per frame).
    auto makeFrame = [](int f) {
        int const bx = 8 + f * 8;
        return std::string(R"svg(<svg viewBox="0 0 120 100" xmlns="http://www.w3.org/2000/svg">)svg") +
            R"(<rect x="0" y="0" width="120" height="100" fill="#ffffff"/>)" +
            "<rect x=\"" + std::to_string(bx) + "\" y=\"40\" width=\"24\" height=\"24\" fill=\"#e03040\"/>" +
            "<circle cx=\"" + std::to_string(bx + 6) + "\" cy=\"32\" r=\"6\" fill=\"#2060e0\"/>" +
            "<circle cx=\"" + std::to_string(bx + 18) + "\" cy=\"32\" r=\"6\" fill=\"#20a050\"/>" +
            "</svg>";
    };
    std::vector<SvgFrame> frames;
    for (int f = 0; f < 8; ++f) frames.push_back({80, makeFrame(f)});
    SvgOptions opt;
    opt.dimension = 120;
    opt.maxColors = 8;
    opt.objectBudget = 500;

    auto resMotion = buildAnimatedSvgPlan(frames, opt, true, 8, {}, nullptr, true);
    auto resNoMotion = buildAnimatedSvgPlan(frames, opt, true, 8, {}, nullptr, false);
    auto resMotionOnce = buildAnimatedSvgPlan(frames, opt, false, 8, {}, nullptr, true);
    if (!resMotion || !resNoMotion || !resMotionOnce) return check(false, "motion track build failed");

    // Verify exact trigger formula matches GifObjectEmitter::prepareImport for BOTH loop modes!
    auto exactTriggers = [](ImportPlan const& p, bool isLoop) {
        std::size_t t = 0;
        for (auto const& tr : p.tracks) if (!visibleAt(tr.mask, 0)) ++t;
        for (auto const& tr : p.motionTracks) if (!visibleAt(tr.mask, 0)) ++t;
        ++t;
        std::size_t const first = isLoop ? 0 : 1;
        for (std::size_t f = first; f < p.frames.size(); ++f) {
            std::size_t const prev = f == 0 ? p.frames.size() - 1 : f - 1;
            for (auto const& tr : p.tracks)
                if (visibleAt(tr.mask, static_cast<int>(f)) != visibleAt(tr.mask, static_cast<int>(prev))) ++t;
            for (auto const& tr : p.motionTracks)
                if (visibleAt(tr.mask, static_cast<int>(f)) != visibleAt(tr.mask, static_cast<int>(prev))) ++t;
            if (f + 1 < p.frames.size() || isLoop) ++t;
        }
        t += motionMoveCount(p.motionTracks, static_cast<int>(p.frames.size()), isLoop);
        return t;
    };

    // Verify every single frame renders accurately!
    int wrong = 0;
    for (int f = 0; f < 8; ++f) {
        auto px = renderPlanFrame(resMotion.plan, f, 1, false);
        int const cx = 8 + f * 8 + 12;
        std::size_t const idx = (52u * resMotion.plan.width + static_cast<std::size_t>(cx)) * 4;
        if (px[idx] < 180 || px[idx + 2] > 100) ++wrong;
    }

    bool ok =
        resMotion.plan.motionTracks.size() >= 1 &&
        resMotion.plan.moveTriggers > 0 &&
        resMotion.plan.visualObjects < resNoMotion.plan.visualObjects &&
        resMotion.plan.totalObjects < resNoMotion.plan.totalObjects &&
        resMotion.plan.triggerObjects == exactTriggers(resMotion.plan, true) &&
        resMotionOnce.plan.triggerObjects == exactTriggers(resMotionOnce.plan, false) &&
        wrong == 0;
    return check(ok, "animated SVG rigid-body MotionTrack saves objects, renders all 8 frames, exact triggers");
}

bool testAnimatedSvgConsecutiveHoldMerge() {
    std::string const f0 = R"svg(
        <svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="100" height="100" fill="#ffffff"/>
            <rect x="10" y="10" width="30" height="30" fill="#e03040"/>
        </svg>
    )svg";
    std::string const f1 = R"svg(
        <svg viewBox="0 0 100 100" xmlns="http://www.w3.org/2000/svg">
            <rect x="0" y="0" width="100" height="100" fill="#ffffff"/>
            <rect x="60" y="60" width="30" height="30" fill="#2060e0"/>
        </svg>
    )svg";
    std::vector<SvgFrame> frames{{50, f0}, {70, f0}, {90, f1}, {60, f1}};
    SvgOptions opt;
    opt.dimension = 100;
    opt.maxColors = 4;
    auto res = buildAnimatedSvgPlan(frames, opt, true, 4);
    bool ok =
        static_cast<bool>(res) &&
        res.plan.frames.size() == 2 &&
        res.plan.frames[0].delayMs == 120 &&
        res.plan.frames[1].delayMs == 150;
    return check(ok, "animated SVG coalesces consecutive duplicate hold frames and sums delays");
}

} // namespace

int main() {
    bool ok = true;
    ok &= testDirectRectAndCircle();
    ok &= testOccludedShapePruned();
    ok &= testPlanarPartitionHoleEliminationAndSameColorMerge();
    ok &= testLayeredPathWithHoleTriangulation();
    ok &= testCurvedPathNoExtremeSkewAndValidSerialization();
    ok &= testModeUsesSvgConversionPolicy();
    ok &= testAnimatedSvgPlanSharedStaticPaletteAndTriggers();
    ok &= testRoundedRectAndCapsuleExactPrimitives();
    ok &= testPositiveRotationWrappingInSerializer();
    ok &= testOverlappingSameColorPruningNoHole();
    ok &= testCurvedArcChopperAndCompactDShape();
    ok &= testLayeredCoveredHoleAndConsolidationLossless();
    ok &= testAnimatedSvgOcclusionAwareStaticLift();
    ok &= testAnimatedSvgPartialSpanTrackSharing();
    ok &= testAnimatedSvgMotionTrackReuse();
    ok &= testAnimatedSvgConsecutiveHoldMerge();
    return ok ? 0 : 1;
}
