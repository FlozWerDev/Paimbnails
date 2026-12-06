#pragma once

// GD's bigFont/goldFont ship only ASCII, so Ñ, ñ, accented vowels, ¿ and ¡ vanish
// (CCLabelBMFont) or fall back to chatFont (geode::Label). This module builds an
// extended copy of those fonts at runtime from the atlas GD actually loads, so the
// new glyphs follow the active texture quality and texture packs.

#include <string>
#include <string_view>

namespace geode {
class Label;
}

namespace paimon::fonts {

// Fast check: does the UTF-8 text contain a glyph the extended fonts add?
bool needsExtendedGlyphs(char const* utf8);
bool needsExtendedGlyphs(std::string_view utf8);

// True for the GD fonts that get an extended copy (bigFont.fnt, goldFont.fnt).
bool isExtendableFont(std::string_view fntFile);

// Absolute path of the extended copy of `fntFile`, generated and cached on first use.
// Returns nullptr when the font is not supported or generation failed; callers should
// then keep the original font.
std::string const* extendedFontPath(std::string_view fntFile);

// Registers the extended companion of `primaryFont` as the first fallback font of a
// geode::Label so Ñ/accents render in the same style instead of chatFont.
void registerExtendedFallback(geode::Label* label, std::string_view primaryFont);

} // namespace paimon::fonts
