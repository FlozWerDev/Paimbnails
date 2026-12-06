#pragma once

#include "PaiAst.hpp"
#include <Geode/Geode.hpp>
#include <filesystem>
#include <string>
#include <vector>

namespace paimon::mods {

struct AssetCatalogEntry {
    std::string spec;        // Sprite frame name or "custom:<key>"
    std::string displayName;
    std::string source;      // "GD" | "Geode" | "Paimbnails" | "Custom"
};

// Enumerates ALL real loaded GD + Geode + Paimbnails sprite frames from
// CCSpriteFrameCache plus any custom PNG assets embedded in `doc`.
std::vector<AssetCatalogEntry> enumerateAssets(
    std::string const& query,
    std::string const& category, // "all" | "buttons" | "icons" | "geode" | "paimon" | "custom"
    PmodDocument const* doc = nullptr,
    size_t maxResults = 180
);

// Creates a live CCSprite for any GD frame, Geode sprite, or "custom:<key>" embedded PNG.
cocos2d::CCSprite* createSpriteForAssetSpec(
    std::string const& spriteSpec,
    PmodDocument const* doc = nullptr
);

// Imports a local PNG/JPG/WebP image into doc.assets (bounded 384KB per asset)
// and returns the "custom:<key>" spec.
bool importCustomAssetFile(
    std::filesystem::path const& path,
    PmodDocument& doc,
    std::string& outSpec,
    std::string& outError
);

void clearCustomAssetTextureCache();

} // namespace paimon::mods
