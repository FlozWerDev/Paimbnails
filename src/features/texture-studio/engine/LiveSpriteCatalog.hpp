#pragma once

#include <span>
#include <string_view>

namespace paimon::texture_studio {

// Pixel-audited asset catalog dedicated to the real-time Live Texture engine.
// Separates live UI painting from static PackExporter's UiSpriteCatalog so
// Geometry Dash buttons, controls, and panels paint cleanly without touching
// semantic rewards, gameplay art, or non-UI sheets.
class LiveSpriteCatalog final {
public:
    // True for gameplay sheets and non-UI sheets (editors, shops, pickers, explosions, anims).
    static bool isSkippedSheet(std::string_view sheetBaseName);

    // True when a frame inside a UI sheet (or a standalone sprite) should be
    // analyzed and painted by the live engine.
    static bool shouldTintFrame(std::string_view frameName,
                                std::string_view sheetBaseName);

    // Standard UI spritesheets scanned by LiveSlotRuntime.
    static std::span<char const* const> uiSheetBases();

    // Standalone UI PNG stems (chrome, buttons, panels, sliders) scanned by LiveSlotRuntime.
    static std::span<char const* const> standaloneBases();

    // Tinted 9-slice panel PNG stems painted in-shader without mask analysis.
    static std::span<char const* const> panelBases();

private:
    LiveSpriteCatalog() = delete;
};

}  // namespace paimon::texture_studio
