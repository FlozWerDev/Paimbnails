#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#if __has_include(<asp/fs/std.hpp>)
#include <asp/fs/std.hpp>
#endif

namespace paimon::paths {

// keep filesystem storage and native file I/O in std::filesystem, converting
// explicitly at the SDK boundary. Both directions preserve Unicode filenames.
inline std::string toUtf8(std::filesystem::path const& path) {
    auto const bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}

inline std::filesystem::path toStdPath(std::filesystem::path const& path) {
    return path;
}

// constructs a native filesystem path from UTF-8 text; on Windows path(string)
// would interpret bytes as the ANSI codepage instead.
inline std::filesystem::path fromUtf8(std::string_view path) {
    std::u8string u8(reinterpret_cast<char8_t const*>(path.data()), path.size());
    return std::filesystem::path(u8);
}

#if __has_include(<asp/fs/std.hpp>)
inline std::filesystem::path toStdPath(asp::fs::PathView path) {
    return path.toStdPath().unwrapOrDefault();
}

inline asp::fs::Path toSdkPath(std::filesystem::path const& path) {
    return asp::fs::Path::fromStdPath(path);
}

inline asp::fs::Path toSdkPath(std::string const& path) {
    return asp::fs::Path(path);
}

inline asp::fs::Path toSdkPath(char const* path) {
    return asp::fs::Path(path);
}

inline asp::fs::Path toSdkPath(asp::fs::PathView path) {
    return path.toPath();
}

inline std::string toUtf8(asp::fs::PathView path) {
    return std::string(path.string());
}
#else
inline std::filesystem::path toSdkPath(std::filesystem::path const& path) {
    return path;
}
#endif

// Non-throwing directory traversals. Range-based for over std::filesystem::*directory_iterator
// calls the throwing operator++() even when an error_code was passed to the constructor.
template <class Fn>
inline void forEachDirectoryEntry(std::filesystem::path const& dir, Fn&& fn) {
    try {
        std::error_code ec;
        std::filesystem::directory_iterator it(
            dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
        while (!ec && it != end) {
            fn(*it);
            it.increment(ec);
        }
    } catch (std::filesystem::filesystem_error const&) {
    }
}

template <class Fn>
inline void forEachRecursiveDirectoryEntry(std::filesystem::path const& dir, Fn&& fn) {
    try {
        std::error_code ec;
        std::filesystem::recursive_directory_iterator it(
            dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
        while (!ec && it != end) {
            fn(*it);
            it.increment(ec);
        }
    } catch (std::filesystem::filesystem_error const&) {
    }
}

} // namespace paimon::paths
