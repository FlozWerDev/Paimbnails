// Portable regression tests for LiveSpriteCatalog, LiveTones, LiveMaskAnalyzer,
// and LiveMaskCache v3 (no Geode runtime required).
// Compile:
//   g++ -std=c++20 -O2 -pthread -I. -Itests/packgen_stubs -Itests/stubs \
//     tests/live_mask_v2_regression.cpp \
//     src/features/texture-studio/engine/UiSpriteCatalog.cpp \
//     src/features/texture-studio/engine/LiveSpriteCatalog.cpp \
//     src/features/texture-studio/engine/LiveMaskAnalyzer.cpp \
//     src/features/texture-studio/engine/LiveTones.cpp \
//     src/features/texture-studio/services/LiveMaskCache.cpp \
//     src/utils/AtomicFileWrite.cpp \
//     -o /tmp/live_mask_v2_regression && /tmp/live_mask_v2_regression

#include <cassert>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <vector>

#include "src/features/texture-studio/engine/LiveMaskAnalyzer.hpp"
#include "src/features/texture-studio/engine/LiveSpriteCatalog.hpp"
#include "src/features/texture-studio/engine/LiveTones.hpp"
#include "src/features/texture-studio/services/LiveMaskCache.hpp"

using namespace paimon::texture_studio;

namespace {

void testCatalog() {
    // Skipped sheets
    assert(LiveSpriteCatalog::isSkippedSheet("GJ_GameSheet"));
    assert(LiveSpriteCatalog::isSkippedSheet("GJ_GameSheet02"));
    assert(LiveSpriteCatalog::isSkippedSheet("GJ_GameSheetIcons"));
    assert(LiveSpriteCatalog::isSkippedSheet("CCControlColourPickerSpriteSheet"));
    assert(LiveSpriteCatalog::isSkippedSheet("GJ_ShopSheet"));
    assert(!LiveSpriteCatalog::isSkippedSheet("GJ_LaunchSheet"));
    assert(LiveSpriteCatalog::isSkippedSheet("GJ_LaunchSheet2"));
    assert(LiveSpriteCatalog::isSkippedSheet("PlayerExplosion_01"));
    assert(LiveSpriteCatalog::isSkippedSheet("GJBeast01_AnimDesc"));
    assert(!LiveSpriteCatalog::isSkippedSheet("GJ_GameSheet03"));
    assert(!LiveSpriteCatalog::isSkippedSheet("GJ_GameSheet04"));

    // Standalone & sheet UI buttons + panels MUST paint
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_button_01.png", ""));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_button_04.png", ""));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_button_06.png", ""));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_square01.png", ""));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_square04.png", ""));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_playBtn2_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_optionsBtn_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_deleteBtn_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_arrow_01_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_checkOn_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_tabOn_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_infoIcon_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_table_top_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_playBtn_001.png", "GJ_GameSheet04"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_dailyBtn_001.png", "GJ_GameSheet04"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_sideArt_001.png", "GJ_GameSheet03"));

    // Main Menu requested logos, Newgrounds, Daily chest button, RobTop, and social buttons MUST paint
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_logo_001.png", "GJ_LaunchSheet"));
    assert(LiveSpriteCatalog::shouldTintFrame("RobTopLogoBig_001.png", "GJ_LaunchSheet"));
    assert(!LiveSpriteCatalog::shouldTintFrame("cocos2DxLogo.png", "GJ_LaunchSheet"));
    assert(!LiveSpriteCatalog::shouldTintFrame("fmodLogo.png", "GJ_LaunchSheet"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_ngBtn_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("GJ_dailyRewardBtn_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("robtoplogo_small.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("gj_fbIcon_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("gj_twIcon_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("gj_ytIcon_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("gj_twitchIcon_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("gj_discordIcon_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("gj_tiktokIcon_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("gj_instaIcon_001.png", "GJ_GameSheet03"));
    assert(LiveSpriteCatalog::shouldTintFrame("gj_redditIcon_001.png", "GJ_GameSheet03"));

    // Geode & mod buttons/panels MUST paint (except GE_button_04 Trans flag)
    assert(LiveSpriteCatalog::shouldTintFrame("geode.loader/baseCircle_Medium_Green.png", "geode.loader/BlankSheet"));
    assert(LiveSpriteCatalog::shouldTintFrame("geode.loader/baseCircle_Medium_DarkPurple.png", "geode.loader/BlankSheet"));
    assert(LiveSpriteCatalog::shouldTintFrame("geode.loader/GE_button_01.png", ""));
    assert(LiveSpriteCatalog::shouldTintFrame("geode.loader/GE_button_02.png", ""));
    assert(LiveSpriteCatalog::shouldTintFrame("geode.loader/GE_button_05.png", ""));
    assert(!LiveSpriteCatalog::shouldTintFrame("geode.loader/GE_button_04.png", ""));
    assert(LiveSpriteCatalog::shouldTintFrame("geode.loader/GE_square01.png", ""));
    assert(LiveSpriteCatalog::shouldTintFrame("geode.loader/mods-list-top-gd.png", "geode.loader/APISheet"));
    assert(LiveSpriteCatalog::shouldTintFrame("flozwer.paimbnails2/paim_menuMusic_button.png", ""));

    // Panel bases registered for zero-mask shader painting
    bool foundSquare02b = false;
    for (auto const* p : LiveSpriteCatalog::panelBases()) {
        if (std::string_view(p) == "square02b_001") foundSquare02b = true;
    }
    assert(foundSquare02b);

    // Semantic / rewards / difficulty / brands / meters MUST stay vanilla
    assert(!LiveSpriteCatalog::shouldTintFrame("GJ_square07.png", ""));
    assert(!LiveSpriteCatalog::shouldTintFrame("sliderBar.png", ""));
    assert(!LiveSpriteCatalog::shouldTintFrame("GJ_progressBar_001.png", ""));
    assert(!LiveSpriteCatalog::shouldTintFrame("GJ_demonIcon_001.png", "GJ_GameSheet03"));
    assert(!LiveSpriteCatalog::shouldTintFrame("difficulty_01_btn_001.png", "GJ_GameSheet03"));
    assert(!LiveSpriteCatalog::shouldTintFrame("currencyOrbIcon_001.png", "GJ_GameSheet03"));
    assert(!LiveSpriteCatalog::shouldTintFrame("GJ_bigStar_001.png", "GJ_GameSheet03"));
    assert(!LiveSpriteCatalog::shouldTintFrame("GJ_colorBtn_001.png", "GJ_GameSheet03"));
    assert(!LiveSpriteCatalog::shouldTintFrame("gj_heartOn_001.png", "GJ_GameSheet04"));
    assert(!LiveSpriteCatalog::shouldTintFrame("youtubePlayButton_001.png", "GJ_GameSheet04"));
    assert(!LiveSpriteCatalog::shouldTintFrame("fireShardBig_001.png", "GJ_GameSheet03"));
    assert(!LiveSpriteCatalog::shouldTintFrame("player_01_001.png", "GJ_GameSheetIcons"));
}

void testTonesAndFamilies() {
    // GD brown CCLayerColor rows must still classify as Surface
    assert(liveToneFamily(24.f, 0.68f, 0.75f) == LiveTone::Surface);
    assert(liveToneFamily(23.f, 0.73f, 0.63f) == LiveTone::Surface);
    // Vivid bright gold/yellow classifies as Secondary, not muddy Surface
    assert(liveToneFamily(50.f, 0.90f, 0.95f) == LiveTone::Secondary);

    LiveToneInputs in;
    in.primary = {180, 45, 255};
    in.secondary = {255, 200, 30};
    in.spread = 0.6f;
    auto pal = buildLiveTones(in);
    auto p = pal[static_cast<std::size_t>(LiveTone::Primary)];
    auto r = pal[static_cast<std::size_t>(LiveTone::Red)];
    auto surf = pal[static_cast<std::size_t>(LiveTone::Surface)];
    auto blue = pal[static_cast<std::size_t>(LiveTone::Blue)];

    // Strong (Red) must be clearly separated from Primary
    int dr = static_cast<int>(p.r) - r.r;
    int dg = static_cast<int>(p.g) - r.g;
    int db = static_cast<int>(p.b) - r.b;
    assert(dr * dr + dg * dg + db * db > 45 * 45);

    // Surface must be dark muted panel color
    assert((surf.r + surf.g + surf.b) / 3 < 120);
    // Blue/Deep with yellow secondary should stay warm amber/bronze, not shift into green!
    assert(blue.r >= blue.g);
}

void testAnalyzerAndSubRect() {
    // Build a 128x128 sparse atlas with a 32x32 green button + gold center + white outer rim + black outline at (32, 32)
    int const W = 128, H = 128;
    std::vector<std::uint8_t> atlas(W * H * 4, 0);
    auto putPx = [&](int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
        auto* p = &atlas[(y * W + x) * 4];
        p[0] = r; p[1] = g; p[2] = b; p[3] = a;
    };
    for (int y = 32; y < 64; ++y) {
        for (int x = 32; x < 64; ++x) {
            int lx = x - 32, ly = y - 32;
            if (lx == 0 || ly == 0 || lx == 31 || ly == 31) putPx(x, y, 255, 255, 255); // outer white rim
            else if (lx <= 2 || ly <= 2 || lx >= 29 || ly >= 29) putPx(x, y, 10, 10, 10); // black outline
            else if (lx >= 11 && lx <= 20 && ly >= 11 && ly <= 20) putPx(x, y, 255, 210, 20); // gold glyph
            else if (lx >= 14 && lx <= 17 && ly >= 14 && ly <= 17) putPx(x, y, 255, 255, 255); // interior white dot
            else putPx(x, y, 90, 220, 30); // green body
        }
    }

    LiveMaskOutput out;
    LiveMaskOptions opts;
    bool ok = LiveMaskAnalyzer::buildMask(atlas.data(), W, H, {{32, 32, 32, 32}}, opts, 2, nullptr, out);
    assert(ok);
    // Sparse rect (<75% area) triggers sub-rect crop with 1-texel zero border -> 34x34
    assert(out.width == 34 && out.height == 34);
    assert(out.atlasWidth == 128 && out.atlasHeight == 128);
    assert(out.rgba.size() == 34u * 34u * 4u);

    auto texelAt = [&](int ax, int ay) {
        float u = (ax + 0.5f) / W;
        float v = (ay + 0.5f) / H;
        int mx = static_cast<int>(std::floor((u * out.scaleX + out.offsetX) * out.width));
        int my = static_cast<int>(std::floor((v * out.scaleY + out.offsetY) * out.height));
        assert(mx >= 0 && mx < out.width && my >= 0 && my < out.height);
        return &out.rgba[(my * out.width + mx) * 4];
    };

    // Border must be zero
    assert(texelAt(31, 32)[0] == 0 && texelAt(31, 32)[1] == 0 && texelAt(31, 32)[2] == 0);
    // Outer white rim -> Glow (B) > 200
    assert(texelAt(32, 48)[2] > 200 && texelAt(32, 48)[1] == 0);
    // Black outline -> all zero
    assert(texelAt(34, 48)[0] == 0 && texelAt(34, 48)[1] == 0 && texelAt(34, 48)[2] == 0);
    // Green body -> Body (R) > 200, Tone = Primary (0)
    assert(texelAt(40, 48)[0] > 200 && (texelAt(40, 48)[3] / 17) == static_cast<int>(LiveTone::Primary));
    // Gold glyph -> Body (R) > 200, Tone = Secondary (1)
    assert(texelAt(44, 48)[0] > 200 && (texelAt(44, 48)[3] / 17) == static_cast<int>(LiveTone::Secondary));

    // Cache v3 round-trip
    auto dir = std::filesystem::temp_directory_path() / "paim_live_cache_v3_test";
    live_mask_cache::clear(dir);
    live_mask_cache::Key key{"testkey", 0x123456789abcdef0ull};
    live_mask_cache::store(dir, key, out);
    LiveMaskOutput loaded;
    assert(live_mask_cache::load(dir, key, loaded));
    assert(loaded.width == out.width && loaded.height == out.height);
    assert(loaded.atlasWidth == out.atlasWidth && loaded.atlasHeight == out.atlasHeight);
    assert(std::fabs(loaded.scaleX - out.scaleX) < 1e-6f);
    assert(std::fabs(loaded.offsetX - out.offsetX) < 1e-6f);
    assert(loaded.rgba == out.rgba);
    live_mask_cache::clear(dir);
    std::filesystem::remove(dir);

    // Green + lime-yellow highlight gradient (like GJ_logo_001) must fold cleanly into Primary
    std::vector<std::uint8_t> logo(64 * 64 * 4, 0);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            auto* p = &logo[(y * 64 + x) * 4];
            if (x < 2 || y < 2 || x >= 62 || y >= 62) {
                p[0] = p[1] = p[2] = 10; p[3] = 255;
            } else if (y < 14) {
                // Lime-yellow top edge: h ~ 63 deg (r=230, g=255, b=20)
                p[0] = 230; p[1] = 255; p[2] = 20; p[3] = 255;
            } else {
                // Vivid GD logo green: h ~ 95 deg (r=110, g=255, b=20)
                p[0] = 110; p[1] = 255; p[2] = 20; p[3] = 255;
            }
        }
    }
    LiveMaskOutput logoOut;
    assert(LiveMaskAnalyzer::buildMask(logo.data(), 64, 64, {{0, 0, 64, 64}}, opts, 1, nullptr, logoOut));
    assert((logoOut.rgba[(8 * 64 + 32) * 4 + 3] / 17) == static_cast<int>(LiveTone::Primary));
    assert((logoOut.rgba[(32 * 64 + 32) * 4 + 3] / 17) == static_cast<int>(LiveTone::Primary));
}

}  // namespace

int main() {
    testCatalog();
    testTonesAndFamilies();
    testAnalyzerAndSubRect();
    std::cout << "PASS: live_mask_v2_regression (catalog, tones, 8-bit analyzer, sub-rect UV, cache v3)\n";
    return 0;
}
