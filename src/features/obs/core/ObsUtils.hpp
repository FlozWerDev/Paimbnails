#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace paimon::obs {

inline char asciiToLowerChar(char c) noexcept {
    unsigned char uc = static_cast<unsigned char>(c);
    return (uc >= 'A' && uc <= 'Z') ? static_cast<char>(uc + ('a' - 'A')) : c;
}

inline bool containsCaseInsensitive(std::string_view hay, std::string_view needle) noexcept {
    if (needle.empty()) return true;
    if (hay.size() < needle.size()) return false;
    auto it = std::search(
        hay.begin(), hay.end(),
        needle.begin(), needle.end(),
        [](char a, char b) noexcept { return asciiToLowerChar(a) == asciiToLowerChar(b); }
    );
    return it != hay.end();
}

inline bool startsWithCaseInsensitive(std::string_view hay, std::string_view prefix) noexcept {
    if (hay.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (asciiToLowerChar(hay[i]) != asciiToLowerChar(prefix[i])) return false;
    }
    return true;
}

// Escape characters special to FFmpeg tee muxer: ':', '[', ']', '|' and normalize '\'.
inline std::string sanitizeTeeArg(std::string const& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') {
            out.push_back('/');
        } else if (c == ':' || c == '[' || c == ']' || c == '|') {
            out.push_back('\\');
            out.push_back(c);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

inline std::string sanitizeObsFilename(std::string const& s, size_t maxLen = 36) {
    std::string out;
    out.reserve(std::min(s.size(), maxLen));
    for (char c : s) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '-' || c == '_') {
            out.push_back(c);
        } else if (c == ' ') {
            if (!out.empty() && out.back() != '_') {
                out.push_back('_');
            }
        }
        if (out.size() >= maxLen) break;
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) out = "GD";
    return out;
}

} // namespace paimon::obs
