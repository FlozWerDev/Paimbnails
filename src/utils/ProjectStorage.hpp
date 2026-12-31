#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>

namespace paimon::storage {

// persistent IDs are single portable path components, never display names.
inline bool isSafeProjectId(std::string_view id) {
    if (id.empty() || id.size() > 200 || id == "." || id == ".." || id.back() == '.') return false;
    for (unsigned char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return false;
    }
    std::string stem(id.substr(0, id.find('.')));
    std::transform(stem.begin(), stem.end(), stem.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    });
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") return false;
    return !(stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
             stem[3] >= '1' && stem[3] <= '9');
}

inline std::string projectIdKey(std::string_view id) {
    std::string key(id);
#ifdef _WIN32
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
    });
#endif
    return key;
}

inline std::optional<std::filesystem::path> resolveProjectDirectory(
    std::filesystem::path const& root, std::string_view id) {
    if (!isSafeProjectId(id)) return std::nullopt;
    std::error_code ec;
    auto absolute = std::filesystem::absolute(root, ec);
    if (ec || absolute.empty()) absolute = root.lexically_normal();
    if (absolute.empty()) return std::nullopt;
    auto base = std::filesystem::weakly_canonical(absolute, ec);
    if (ec || base.empty()) base = absolute.lexically_normal();
    auto candidate = base / std::string(id);
    std::error_code statusEc;
    auto status = std::filesystem::symlink_status(candidate, statusEc);
    if (statusEc == std::errc::no_such_file_or_directory) return candidate;
    if (statusEc) {
        if (status.type() == std::filesystem::file_type::not_found) return candidate;
        return std::nullopt;
    }
    if (std::filesystem::is_symlink(status)) return std::nullopt;
    if (status.type() == std::filesystem::file_type::not_found) return candidate;
    std::error_code resolvedEc;
    auto resolved = std::filesystem::weakly_canonical(candidate, resolvedEc);
    if (!resolvedEc && !resolved.empty() && resolved.parent_path() != base) return std::nullopt;
    return candidate;
}

// non-throwing: validation happens inside the stores, so an invalid or
// unconfined id resolves to a confined quarantine leaf instead of unwinding
// through the mod's DLL boundary. Callers treat it as a missing project.
inline std::filesystem::path projectDirectory(
    std::filesystem::path const& root, std::string_view id) {
    if (auto path = resolveProjectDirectory(root, id)) return *path;
    std::error_code ec;
    auto absolute = std::filesystem::absolute(root, ec);
    return (ec ? root : absolute) / "__invalid-id__";
}

inline std::string newProjectId() {
    static std::mutex mutex;
    static std::atomic<std::uint64_t> sequence{0};
    static std::mt19937_64 engine = [] {
        std::uint64_t seed = static_cast<std::uint64_t>(
            std::chrono::high_resolution_clock::now().time_since_epoch().count());
        try {
            std::random_device random;
            seed ^= (static_cast<std::uint64_t>(random()) << 32) ^
                    static_cast<std::uint64_t>(random());
        } catch (...) {
        }
        seed ^= static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&seed));
        return std::mt19937_64(seed);
    }();
    std::uint64_t value = 0;
    {
        std::lock_guard<std::mutex> lock(mutex);
        value = engine() ^ (sequence.fetch_add(1, std::memory_order_relaxed) * 0x9E3779B97F4A7C15ULL);
    }
    constexpr char hex[] = "0123456789abcdef";
    std::string id = "p-";
    for (int digit = 0; digit < 16; ++digit) {
        id += hex[value & 15u];
        value >>= 4;
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        value = engine();
    }
    for (int digit = 0; digit < 16; ++digit) {
        id += hex[value & 15u];
        value >>= 4;
    }
    return id;
}

// create_directory claims the ID without overwriting an existing slot or case alias.
inline std::filesystem::path reserveProjectDirectory(
    std::filesystem::path const& root, std::error_code& ec) {
    ec.clear();
    std::filesystem::create_directories(root, ec);
    if (ec) return {};
    std::error_code absEc;
    auto lexicalRoot = std::filesystem::absolute(root, absEc);
    if (absEc || lexicalRoot.empty()) lexicalRoot = root.lexically_normal();
    for (int attempt = 0; attempt < 64; ++attempt) {
        auto id = newProjectId();
        auto path = resolveProjectDirectory(root, id);
        if (!path) path = lexicalRoot / id;
        ec.clear();
        if (std::filesystem::create_directory(*path, ec)) return *path;
        if (ec && ec != std::errc::file_exists) return {};
        ec.clear();
    }
    ec = std::make_error_code(std::errc::file_exists);
    return {};
}

// portable path-component character: letter, digit, '-', '_'
// (and '.', when `allowDot`). Shared by the sanitize loops in this file,
// LocalAssetStore and GDRobTopCache.
inline bool isPortableChar(unsigned char c, bool allowDot = false) {
    return std::isalnum(c) || c == '-' || c == '_' || (allowDot && c == '.');
}

// display names mapped to a single portable path component; shared by the
// icon-maker and texture-studio slot layouts (identical rules by design).
inline std::string sanitizeFilename(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (char c : name) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (isPortableChar(uc, true)) {
            out += c;
        } else {
            out += '_';
        }
    }
    if (out.empty()) out = "_unnamed";
    // cap under the windows 255-char path-component limit.
    if (out.size() > 200) out.resize(200);
    return out;
}

} // namespace paimon::storage
