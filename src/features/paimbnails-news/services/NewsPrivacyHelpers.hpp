#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::news::detail {

inline constexpr std::string_view kPrivateCodeAlphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

inline bool isValidDiscordChannelId(std::string_view channelId) {
    if (channelId.size() < 17 || channelId.size() > 22) return false;
    return std::all_of(channelId.begin(), channelId.end(), [](unsigned char ch) {
        return std::isdigit(ch) != 0;
    });
}

inline bool isValidPrivateCodeChar(char ch) {
    return kPrivateCodeAlphabet.find(ch) != std::string_view::npos;
}

// Normalizes user-entered invite code to canonical `PAIM-XXXX-XXXX-XXXX`, or empty if invalid.
inline std::string normalizePrivateForumCode(std::string_view raw) {
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (unsigned char ch : raw) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '-' || ch == '_') {
            continue;
        }
        cleaned.push_back(static_cast<char>(std::toupper(ch)));
    }
    if (cleaned.empty()) return {};

    std::string_view body = cleaned;
    if (body.size() == 16 && body.substr(0, 4) == "PAIM") {
        body.remove_prefix(4);
    } else if (body.size() != 12) {
        return {};
    }

    for (char ch : body) {
        if (!isValidPrivateCodeChar(ch)) return {};
    }

    std::string out;
    out.reserve(19);
    out += "PAIM-";
    out.append(body.substr(0, 4));
    out.push_back('-');
    out.append(body.substr(4, 4));
    out.push_back('-');
    out.append(body.substr(8, 4));
    return out;
}

template <typename ProviderT>
inline std::vector<ProviderT> filterPublicProvidersForDiskCache(std::vector<ProviderT> const& providers) {
    std::vector<ProviderT> out;
    out.reserve(providers.size());
    for (auto const& p : providers) {
        if (p.isPrivate || p.adminAudit) continue;
        out.push_back(p);
    }
    return out;
}

} // namespace paimon::news::detail
