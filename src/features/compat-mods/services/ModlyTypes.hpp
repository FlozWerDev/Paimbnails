#pragma once

#include <Geode/DefaultInclude.hpp>
#include <cstdint>
#include <string>
#include <vector>

// Paimbnails Compatible Geode Mods DTOs (/api/compat-mods/*)

namespace paimon::compat_mods {

struct ModlyComment {
    std::string text;
    std::string authorUid;
    std::string authorName;
    int64_t date = 0;   // unix seconds, 0 when the server timestamp was still pending
};

struct ModlyUser {
    std::string uid;
    std::string name;
    std::string description;
    std::string rank;               // "rojo" | "verde" | "" (see badgerango in app.js)
    std::vector<std::string> tags;  // "desarrollador", "disenador", ...
    bool verified = false;
    bool hasPhoto = false;
    bool hasBanner = false;
};

struct ModlyMod {
    std::string id;
    std::string geodeId;
    std::string name;
    std::string description;
    std::string aboutMd;
    std::string changelogMd;
    std::string version;
    std::string geodeVersion;
    std::string developer;
    std::string link;       // download target: /api/compat-mods/mod/<id>/download or external URL
    std::string gdps;       // non-empty when the mod targets a specific gdps
    std::string discord;
    std::string kofi;
    std::string repo;
    std::string type;       // "mod" | "pack"
    std::string state;      // "" | "alpha" | "beta"
    std::string status = "approved"; // "approved" | "pending" | "changes_requested" | "rejected"
    std::string fileSha256;
    int64_t fileSize = 0;
    int authorAccountID = 0;
    std::string authorUid;
    std::string authorName;
    bool isPrivateRepo = false;
    std::vector<std::string> platforms;        // "win", "android64", "android32", "mac-arm", "mac-intel", "mac", "ios"
    std::vector<std::string> tags;
    std::vector<std::string> binaryEntries;    // formatted summary for Dev review
    std::vector<std::string> platformWarnings; // mismatch warnings from .geode inspection
    std::string reviewNote;
    std::string reviewedBy;
    int downloads = 0;
    int64_t date = 0;
    int previewCount = 0;
    bool hasLogo = false;

    bool isPack() const { return type == "pack"; }

    static char const* currentPlatformKey() {
#if defined(GEODE_IS_WINDOWS)
        return "win";
#elif defined(GEODE_IS_ANDROID64)
        return "android64";
#elif defined(GEODE_IS_ANDROID32)
        return "android32";
#elif defined(GEODE_IS_IOS)
        return "ios";
#elif defined(GEODE_IS_MACOS)
        return "mac";
#else
        return "win";
#endif
    }

    bool supportsPlatform(std::string const& filter) const {
        if (filter.empty() || filter == "all") return true;
        for (auto const& p : platforms) {
            if (filter == "mac") {
                if (p == "mac" || p == "mac-arm" || p == "mac-intel") return true;
            } else if (p == filter) {
                return true;
            }
        }
        return false;
    }

    bool supportsCurrentPlatform() const {
        if (platforms.empty()) return true;
        return supportsPlatform(currentPlatformKey());
    }
};

} // namespace paimon::compat_mods
