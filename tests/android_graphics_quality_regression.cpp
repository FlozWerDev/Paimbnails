#include "../src/features/android-graphics/AndroidGraphicsPolicy.hpp"

#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

int main() {
    using namespace paimon::android_graphics;

    // parseQualityMode handles keys, numeric values, case, whitespace, and invalid fallback.
    assert(parseQualityMode("auto") == QualityMode::Auto);
    assert(parseQualityMode("AUTO") == QualityMode::Auto);
    assert(parseQualityMode("  Auto \t\n") == QualityMode::Auto);
    assert(parseQualityMode("0") == QualityMode::Auto);
    assert(parseQualityMode("") == QualityMode::Auto);
    assert(parseQualityMode("   ") == QualityMode::Auto);
    assert(parseQualityMode("unknown") == QualityMode::Auto);
    assert(parseQualityMode("42") == QualityMode::Auto);

    assert(parseQualityMode("low") == QualityMode::Low);
    assert(parseQualityMode("LOW") == QualityMode::Low);
    assert(parseQualityMode("\tlow ") == QualityMode::Low);
    assert(parseQualityMode("1") == QualityMode::Low);

    assert(parseQualityMode("medium") == QualityMode::Medium);
    assert(parseQualityMode("Medium") == QualityMode::Medium);
    assert(parseQualityMode("med") == QualityMode::Medium);
    assert(parseQualityMode(" 2 ") == QualityMode::Medium);

    assert(parseQualityMode("high") == QualityMode::High);
    assert(parseQualityMode("High") == QualityMode::High);
    assert(parseQualityMode("3") == QualityMode::High);

    // Round-trip key <-> mode.
    for (auto mode : kAllModes) {
        assert(parseQualityMode(qualityModeKey(mode)) == mode);
    }

    // Localized display names.
    assert(std::string(qualityModeDisplayName(QualityMode::Auto, false)) == "Auto");
    assert(std::string(qualityModeDisplayName(QualityMode::Auto, true)) == "Auto");
    assert(std::string(qualityModeDisplayName(QualityMode::Low, false)) == "Low");
    assert(std::string(qualityModeDisplayName(QualityMode::Low, true)) == "Baja");
    assert(std::string(qualityModeDisplayName(QualityMode::Medium, false)) == "Medium");
    assert(std::string(qualityModeDisplayName(QualityMode::Medium, true)) == "Media");
    assert(std::string(qualityModeDisplayName(QualityMode::High, false)) == "High");
    assert(std::string(qualityModeDisplayName(QualityMode::High, true)) == "Alta");

    // Cyclic stepping forward and backward.
    assert(stepQualityMode(QualityMode::Auto, 1) == QualityMode::Low);
    assert(stepQualityMode(QualityMode::Low, 1) == QualityMode::Medium);
    assert(stepQualityMode(QualityMode::Medium, 1) == QualityMode::High);
    assert(stepQualityMode(QualityMode::High, 1) == QualityMode::Auto);

    assert(stepQualityMode(QualityMode::Auto, -1) == QualityMode::High);
    assert(stepQualityMode(QualityMode::High, -1) == QualityMode::Medium);
    assert(stepQualityMode(QualityMode::Medium, -1) == QualityMode::Low);
    assert(stepQualityMode(QualityMode::Low, -1) == QualityMode::Auto);

    assert(stepQualityMode(QualityMode::Auto, 4) == QualityMode::Auto);
    assert(stepQualityMode(QualityMode::Low, -5) == QualityMode::Auto);
    assert(stepQualityMode(QualityMode::Medium, 9) == QualityMode::High);

    // modeFromTexQualityInt.
    assert(modeFromTexQualityInt(0) == QualityMode::Auto);
    assert(modeFromTexQualityInt(1) == QualityMode::Low);
    assert(modeFromTexQualityInt(2) == QualityMode::Medium);
    assert(modeFromTexQualityInt(3) == QualityMode::High);
    assert(modeFromTexQualityInt(-1) == QualityMode::Auto);
    assert(modeFromTexQualityInt(99) == QualityMode::Auto);

    // resolveEffectiveQuality honors explicit overrides first.
    assert(resolveEffectiveQuality(QualityMode::Low, 3, 2400.f, 1080.f) == 1);
    assert(resolveEffectiveQuality(QualityMode::Medium, 1, 800.f, 480.f) == 2);
    assert(resolveEffectiveQuality(QualityMode::High, 2, 1920.f, 1080.f) == 3);

    // Auto uses auto-detected quality when valid.
    assert(resolveEffectiveQuality(QualityMode::Auto, 1, 2400.f, 1080.f) == 1);
    assert(resolveEffectiveQuality(QualityMode::Auto, 2, 800.f, 400.f) == 2);
    assert(resolveEffectiveQuality(QualityMode::Auto, 3, 800.f, 400.f) == 3);

    // Auto falls back to frame dimensions when auto-detected quality is unset/invalid.
    assert(resolveEffectiveQuality(QualityMode::Auto, 0, 800.f, 480.f) == 1);
    assert(resolveEffectiveQuality(QualityMode::Auto, 0, 400.f, 900.f) == 1);
    assert(resolveEffectiveQuality(QualityMode::Auto, 0, 1280.f, 720.f) == 2);
    assert(resolveEffectiveQuality(QualityMode::Auto, 0, 0.f, 0.f) == 2);
    assert(resolveEffectiveQuality(QualityMode::Auto, 99, 500.f, 500.f) == 2);

    // contentScaleForQuality.
    assert(std::abs(contentScaleForQuality(1) - 1.0f) < 0.001f);
    assert(std::abs(contentScaleForQuality(2) - 2.0f) < 0.001f);
    assert(std::abs(contentScaleForQuality(3) - 4.0f) < 0.001f);
    assert(std::abs(contentScaleForQuality(0) - 2.0f) < 0.001f);

    // needsTextureReload checks both loaded quality and content scale factor.
    assert(!needsTextureReload(1, 1.0f, 1));
    assert(!needsTextureReload(2, 2.0f, 2));
    assert(!needsTextureReload(3, 4.0f, 3));
    assert(needsTextureReload(2, 2.0f, 1));
    assert(needsTextureReload(2, 2.0f, 3));
    assert(needsTextureReload(2, 1.0f, 2));
    assert(needsTextureReload(3, 2.0f, 3));

    // shouldWarnMissingUhd only warns for High without UHD assets.
    assert(!shouldWarnMissingUhd(QualityMode::Auto, false));
    assert(!shouldWarnMissingUhd(QualityMode::Low, false));
    assert(!shouldWarnMissingUhd(QualityMode::Medium, false));
    assert(shouldWarnMissingUhd(QualityMode::High, false));
    assert(!shouldWarnMissingUhd(QualityMode::High, true));

    // canReloadTexturesNow forbids PlayLayer, LevelEditorLayer, and shutdown.
    assert(canReloadTexturesNow(false, false, false));
    assert(!canReloadTexturesNow(true, false, false));
    assert(!canReloadTexturesNow(false, true, false));
    assert(!canReloadTexturesNow(false, false, true));
    assert(!canReloadTexturesNow(true, true, true));

    std::cout << "PASS: android_graphics_quality_regression\n";
    return 0;
}
