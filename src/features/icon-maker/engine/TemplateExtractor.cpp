#include "TemplateExtractor.hpp"

#include "../data/IconAnatomy.hpp"
#include "../../texture-studio/data/GdResourcesLocator.hpp"
#include "../../texture-studio/data/SpritesheetReader.hpp"
#include "../../../utils/Localization.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <system_error>

using namespace geode::prelude;
namespace ts = paimon::texture_studio;

namespace paimon::icon_maker {

namespace {

std::string_view vanillaPrefix(IconType type) {
    auto const* def = anatomyFor(type);
    return def ? def->vanillaPrefix : "player_";
}

struct SheetPick {
    std::filesystem::path plist;
    std::filesystem::path png;
    int upscale = 1;  // 1 = uhd, 2 = hd, 4 = sd
};

geode::Result<SheetPick> pickSheet(std::string const& base) {
    auto iconsDir = ts::GdResourcesLocator::resourcesDir() / "icons";

    struct Candidate { char const* suffix; int upscale; };
    constexpr Candidate kCandidates[] = {
        {"-uhd", 1},
        {"-hd", 2},
        {"", 4},
    };

    std::error_code ec;
    for (auto const& c : kCandidates) {
        SheetPick pick;
        pick.plist = iconsDir / (base + c.suffix + ".plist");
        pick.png   = iconsDir / (base + c.suffix + ".png");
        pick.upscale = c.upscale;
        if (std::filesystem::exists(pick.plist, ec) &&
            std::filesystem::exists(pick.png, ec)) {
            return Ok(std::move(pick));
        }
    }
    return Err("{}", fmt::format(fmt::runtime(paimon::loc::tx(
        "No se encontro la hoja de '{}' en los recursos de GD",
        "Could not find spritesheet '{}' in GD resources")), base));
}

// embed `logical` centered into a canvassize square, upscaling low-quality
// sources so every template lands at uhd pixel scale.
ts::ImageBuffer embedCentered(ts::ImageBuffer logical, int upscale, int canvasSize) {
    if (upscale > 1 && !logical.empty()) {
        logical = logical.resizedBilinear(
            logical.width() * upscale, logical.height() * upscale);
    }
    ts::ImageBuffer canvas(canvasSize, canvasSize);
    if (logical.empty()) return canvas;

    if (logical.width() > canvasSize || logical.height() > canvasSize) {
        // extremely large art (shouldn't happen with vanilla icons): scale to fit.
        float s = std::min(
            static_cast<float>(canvasSize) / logical.width(),
            static_cast<float>(canvasSize) / logical.height());
        logical = logical.resizedBilinear(
            std::max(1, static_cast<int>(logical.width() * s)),
            std::max(1, static_cast<int>(logical.height() * s)));
    }

    canvas.blitOverwrite(
        (canvasSize - logical.width()) / 2,
        (canvasSize - logical.height()) / 2,
        logical);
    return canvas;
}

}  // anonymous namespace

std::string TemplateExtractor::sheetBase(IconType type, int iconId) {
    return fmt::format("{}{:02}", vanillaPrefix(type), iconId);
}

geode::Result<std::vector<TemplateFrame>> TemplateExtractor::extract(
        IconType type, int iconId, int canvasSize) {
    auto base = sheetBase(type, iconId);
    GEODE_UNWRAP_INTO(auto pick, pickSheet(base));
    GEODE_UNWRAP_INTO(auto sheet, ts::SpritesheetReader::loadFromPaths(pick.plist, pick.png));

    std::vector<TemplateFrame> out;
    for (auto const& frame : sheet.frames) {
        // "player_01_glow_001.png" -> "_glow_001"
        auto const& name = frame.info.name;
        if (name.size() <= base.size() + 4 || name.rfind(base, 0) != 0) continue;
        std::string suffix = name.substr(base.size(), name.size() - base.size() - 4);

        auto logical = ts::SpritesheetReader::composeLogicalFrame(frame.pixels, frame.info);
        TemplateFrame tf;
        tf.suffix = std::move(suffix);
        tf.pixels = embedCentered(std::move(logical), pick.upscale, canvasSize);
        out.push_back(std::move(tf));
    }

    if (out.empty()) {
        return Err("{}", fmt::format(fmt::runtime(paimon::loc::tx(
            "La hoja de '{}' no tiene frames utilizables",
            "Spritesheet '{}' has no usable frames")), base));
    }
    return Ok(std::move(out));
}

geode::Result<ts::ImageBuffer> TemplateExtractor::extractFrame(
        IconType type, int iconId, std::string_view suffix, int canvasSize) {
    auto base = sheetBase(type, iconId);
    GEODE_UNWRAP_INTO(auto pick, pickSheet(base));
    GEODE_UNWRAP_INTO(auto sheet, ts::SpritesheetReader::loadFromPaths(pick.plist, pick.png));
    for (auto const& frame : sheet.frames) {
        auto const& name = frame.info.name;
        if (name.size() <= base.size() + 4 || name.rfind(base, 0) != 0) continue;
        std::string frameSuffix = name.substr(base.size(), name.size() - base.size() - 4);
        if (frameSuffix != suffix) continue;
        auto logical = ts::SpritesheetReader::composeLogicalFrame(frame.pixels, frame.info);
        return Ok(embedCentered(std::move(logical), pick.upscale, canvasSize));
    }
    return Err("{}", fmt::format(fmt::runtime(paimon::loc::tx(
        "Frame '{}' no encontrado en {}",
        "Frame '{}' not found in {}")), suffix, base));
}

}  // namespace paimon::icon_maker
