#pragma once

// Builds extra Latin glyphs (Ñ ñ Á É Í Ó Ú Ü á é í ó ú ü ¿ ¡) for GD bitmap fonts
// (bigFont / goldFont) by composing pieces of glyphs the font already has:
// N + ~ for Ñ, vowels + mirrored ` for the acute accent, rotated ! ? for ¡ ¿, etc.
// Pure C++ so it can run against whatever atlas a texture pack provides and be
// tested outside the game.

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace paimon::fonts {

struct FntChar {
    int id = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int xoffset = 0;
    int yoffset = 0;
    int xadvance = 0;
    int page = 0;
    int chnl = 0;
};

struct FntFile {
    std::string infoLine;
    int lineHeight = 0;
    int base = 0;
    int scaleW = 0;
    int scaleH = 0;
    int pages = 1;
    std::string pageFile;
    std::map<int, FntChar> chars;
    std::vector<std::tuple<int, int, int>> kernings;
};

// Straight (non-premultiplied) RGBA8.
struct RgbaImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;
};

bool parseFnt(std::string_view text, FntFile& out);
std::string serializeFnt(FntFile const& fnt);

struct ComposeResult {
    FntFile fnt;
    RgbaImage atlas;
    std::vector<int> added; // codepoints that were generated
};

// Codepoints this composer knows how to build.
std::vector<int> const& extendedCodepoints();

// Returns false if the font is single-page or nothing could be generated.
// Existing glyphs are never touched; the original atlas keeps its pixel layout and
// new glyphs are packed in rows appended below it.
bool composeExtendedFont(FntFile const& src, RgbaImage const& atlas, std::string pageFile,
    ComposeResult& out);

} // namespace paimon::fonts
