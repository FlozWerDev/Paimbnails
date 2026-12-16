#pragma once

#include "../engine/LiveMaskAnalyzer.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace paimon::texture_studio::live_mask_cache {

// One cache file per source texture. `content` covers the source files
// (path, size, mtime), the analysis options and the engine revision; a file
// holding another content hash is a miss and gets overwritten.
struct Key {
    std::string file;
    std::uint64_t content = 0;
    bool valid() const { return !file.empty(); }
};

Key makeKey(std::string const& png, std::string const& plist,
            LiveMaskOptions const& options, bool forceTint, int scope);

// Worker-thread safe: plain file I/O, no Cocos/Geode state. Never throws:
// any I/O or format error is a miss (and a corrupt file is deleted).
bool load(std::filesystem::path const& dir, Key const& key, LiveMaskOutput& out);
void store(std::filesystem::path const& dir, Key const& key, LiveMaskOutput const& out);

void clear(std::filesystem::path const& dir);
std::uintmax_t sizeOnDisk(std::filesystem::path const& dir);

}  // namespace paimon::texture_studio::live_mask_cache
