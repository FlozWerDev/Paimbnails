#pragma once

#include <Geode/Geode.hpp>
#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::creatoralerts {

enum class Platform : uint8_t {
    Twitch = 0,
    Kick = 1,
    TikTok = 2,
    YouTube = 3,
};

constexpr size_t kPlatformCount = 4;

inline constexpr std::array<Platform, kPlatformCount> kAllPlatforms = {
    Platform::Twitch,
    Platform::Kick,
    Platform::TikTok,
    Platform::YouTube,
};

inline constexpr size_t platformIndex(Platform p) {
    return static_cast<size_t>(p);
}

inline char const* platformWire(Platform p) {
    switch (p) {
        case Platform::Twitch: return "twitch";
        case Platform::Kick: return "kick";
        case Platform::TikTok: return "tiktok";
        case Platform::YouTube: return "youtube";
    }
    return "twitch";
}

inline Platform platformFromWire(std::string_view wire) {
    if (wire == "kick") return Platform::Kick;
    if (wire == "tiktok") return Platform::TikTok;
    if (wire == "youtube") return Platform::YouTube;
    return Platform::Twitch;
}

inline char const* platformDisplayName(Platform p) {
    switch (p) {
        case Platform::Twitch: return "Twitch";
        case Platform::Kick: return "Kick";
        case Platform::TikTok: return "TikTok";
        case Platform::YouTube: return "YouTube";
    }
    return "Twitch";
}

inline char const* platformShortTag(Platform p) {
    switch (p) {
        case Platform::Twitch: return "TW";
        case Platform::Kick: return "KK";
        case Platform::TikTok: return "TT";
        case Platform::YouTube: return "YT";
    }
    return "TW";
}

inline cocos2d::ccColor3B platformColor(Platform p) {
    switch (p) {
        case Platform::Twitch: return {145, 70, 255};
        case Platform::Kick: return {83, 252, 24};
        case Platform::TikTok: return {254, 44, 85};
        case Platform::YouTube: return {255, 48, 48};
    }
    return {145, 70, 255};
}

inline char const* platformNativeSprite(Platform p) {
    switch (p) {
        case Platform::Twitch: return "gj_twitchIcon_001.png";
        case Platform::TikTok: return "gj_tiktokIcon_001.png";
        case Platform::YouTube: return "gj_ytIcon_001.png";
        default: return nullptr;
    }
}

inline char const* platformModSprite(Platform p) {
    using namespace geode::prelude;
    switch (p) {
        case Platform::Kick: return "paim_kickIcon_001.png"_spr;
        default: return nullptr;
    }
}

inline std::string platformProfileUrl(Platform p, std::string const& handle) {
    if (handle.empty()) return "";
    switch (p) {
        case Platform::Twitch:
            return "https://twitch.tv/" + handle;
        case Platform::Kick:
            return "https://kick.com/" + handle;
        case Platform::TikTok:
            return "https://www.tiktok.com/@" + handle;
        case Platform::YouTube:
            if (handle.size() >= 22 && handle.rfind("UC", 0) == 0) {
                return "https://www.youtube.com/channel/" + handle;
            }
            return "https://www.youtube.com/@" + handle;
    }
    return "";
}

inline std::string normalizeHandleInput(Platform p, std::string raw) {
    auto trim = [](std::string& s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    };
    trim(raw);
    if (raw.empty()) return "";

    auto startsWithCI = [](std::string_view hay, std::string_view needle) {
        if (hay.size() < needle.size()) return false;
        for (size_t i = 0; i < needle.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(hay[i])) !=
                std::tolower(static_cast<unsigned char>(needle[i]))) {
                return false;
            }
        }
        return true;
    };

    if (startsWithCI(raw, "https://")) raw.erase(0, 8);
    else if (startsWithCI(raw, "http://")) raw.erase(0, 7);
    if (startsWithCI(raw, "www.")) raw.erase(0, 4);
    if (startsWithCI(raw, "m.")) raw.erase(0, 2);

    switch (p) {
        case Platform::Twitch:
            if (startsWithCI(raw, "twitch.tv/")) raw.erase(0, 10);
            break;
        case Platform::Kick:
            if (startsWithCI(raw, "kick.com/")) raw.erase(0, 9);
            break;
        case Platform::TikTok:
            if (startsWithCI(raw, "tiktok.com/")) raw.erase(0, 11);
            break;
        case Platform::YouTube:
            if (startsWithCI(raw, "youtube.com/")) raw.erase(0, 12);
            else if (startsWithCI(raw, "youtu.be/")) raw.erase(0, 9);
            if (startsWithCI(raw, "channel/")) raw.erase(0, 8);
            else if (startsWithCI(raw, "c/")) raw.erase(0, 2);
            else if (startsWithCI(raw, "user/")) raw.erase(0, 5);
            break;
    }

    auto cutAt = raw.find_first_of("?#/");
    if (cutAt != std::string::npos) raw.resize(cutAt);
    while (!raw.empty() && raw.front() == '@') raw.erase(raw.begin());
    trim(raw);
    if (raw.size() > 64) raw.resize(64);

    if (p != Platform::YouTube) {
        for (char& ch : raw) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return raw;
}

struct PlatformSub {
    bool live = false;
    bool upload = false;

    bool any() const { return live || upload; }
};

struct LiveInfo {
    bool isLive = false;
    std::string streamId;
    std::string title;
    std::string category;
    int viewers = 0;
    int64_t startedAt = 0;
    std::string url;
};

struct UploadInfo {
    std::string itemId;
    std::string title;
    int64_t publishedAt = 0;
    std::string url;
};

struct CreatorSubscription {
    int creatorAccountID = 0;
    std::string creatorName;
    bool muted = false;
    int64_t updatedAt = 0;
    std::array<PlatformSub, kPlatformCount> platforms{};

    bool anyEnabled() const {
        for (auto const& sub : platforms) {
            if (sub.any()) return true;
        }
        return false;
    }
};

struct CreatorProfileData {
    int accountID = 0;
    std::string username;
    std::array<std::string, kPlatformCount> socials{};
    std::array<LiveInfo, kPlatformCount> liveState{};
    std::array<UploadInfo, kPlatformCount> latestUpload{};
    int subscriberCount = 0;
    int64_t updatedAt = 0;
    bool hasMySubscription = false;
    CreatorSubscription mySubscription;

    bool hasAnySocial() const {
        for (auto const& s : socials) {
            if (!s.empty()) return true;
        }
        return false;
    }

    int linkedCount() const {
        int c = 0;
        for (auto const& s : socials) {
            if (!s.empty()) ++c;
        }
        return c;
    }

    bool anyLive() const {
        for (size_t i = 0; i < kPlatformCount; ++i) {
            if (!socials[i].empty() && liveState[i].isLive) return true;
        }
        return false;
    }
};

struct SubscriptionItem {
    CreatorSubscription sub;
    std::array<std::string, kPlatformCount> socials{};
    std::array<LiveInfo, kPlatformCount> liveState{};
    int subscriberCount = 0;

    bool anyLive() const {
        for (size_t i = 0; i < kPlatformCount; ++i) {
            if (!socials[i].empty() && liveState[i].isLive) return true;
        }
        return false;
    }
};

struct CreatorAlertEvent {
    std::string eventId;
    int creatorAccountID = 0;
    std::string creatorName;
    Platform platform = Platform::Twitch;
    bool isLive = true; // true = "live", false = "upload"
    std::string handle;
    std::string title;
    std::string category;
    int viewers = 0;
    std::string url;
    int64_t timestamp = 0;
};

inline LiveInfo parseLiveInfo(matjson::Value const& obj, Platform p, std::string const& handle) {
    LiveInfo info;
    if (!obj.isObject()) return info;
    info.isLive = obj["isLive"].asBool().unwrapOr(false);
    info.streamId = obj["streamId"].asString().unwrapOr("");
    info.title = obj["title"].asString().unwrapOr("");
    info.category = obj["category"].asString().unwrapOr("");
    info.viewers = static_cast<int>(obj["viewers"].asInt().unwrapOr(0));
    info.startedAt = obj["startedAt"].asInt().unwrapOr(0);
    info.url = obj["url"].asString().unwrapOr("");
    if (info.url.empty() && !handle.empty()) {
        info.url = platformProfileUrl(p, handle);
    }
    return info;
}

inline UploadInfo parseUploadInfo(matjson::Value const& obj) {
    UploadInfo info;
    if (!obj.isObject()) return info;
    info.itemId = obj["itemId"].asString().unwrapOr("");
    info.title = obj["title"].asString().unwrapOr("");
    info.publishedAt = obj["publishedAt"].asInt().unwrapOr(0);
    info.url = obj["url"].asString().unwrapOr("");
    return info;
}

inline CreatorSubscription parseSubscription(matjson::Value const& obj) {
    CreatorSubscription sub;
    if (!obj.isObject()) return sub;
    sub.creatorAccountID = static_cast<int>(obj["creatorAccountID"].asInt().unwrapOr(0));
    sub.creatorName = obj["creatorName"].asString().unwrapOr("");
    sub.muted = obj["muted"].asBool().unwrapOr(false);
    sub.updatedAt = obj["updatedAt"].asInt().unwrapOr(0);
    if (obj.contains("platforms") && obj["platforms"].isObject()) {
        auto const& plats = obj["platforms"];
        for (Platform p : kAllPlatforms) {
            auto idx = platformIndex(p);
            char const* key = platformWire(p);
            if (plats.contains(key) && plats[key].isObject()) {
                sub.platforms[idx].live = plats[key]["live"].asBool().unwrapOr(false);
                sub.platforms[idx].upload = plats[key]["upload"].asBool().unwrapOr(false);
            }
        }
    }
    return sub;
}

inline CreatorProfileData parseProfileResponse(matjson::Value const& root) {
    CreatorProfileData data;
    if (!root.isObject()) return data;
    auto const& prof = root.contains("profile") && root["profile"].isObject() ? root["profile"] : root;

    data.accountID = static_cast<int>(prof["accountID"].asInt().unwrapOr(0));
    data.username = prof["username"].asString().unwrapOr("");
    data.subscriberCount = static_cast<int>(prof["subscriberCount"].asInt().unwrapOr(0));
    data.updatedAt = prof["updatedAt"].asInt().unwrapOr(0);

    for (Platform p : kAllPlatforms) {
        auto idx = platformIndex(p);
        char const* key = platformWire(p);
        if (prof.contains("socials") && prof["socials"].isObject()) {
            data.socials[idx] = prof["socials"][key].asString().unwrapOr("");
        }
        if (prof.contains("liveState") && prof["liveState"].isObject()) {
            data.liveState[idx] = parseLiveInfo(prof["liveState"][key], p, data.socials[idx]);
        }
        if (prof.contains("latestUpload") && prof["latestUpload"].isObject()) {
            data.latestUpload[idx] = parseUploadInfo(prof["latestUpload"][key]);
        }
    }

    if (root.contains("mySubscription") && root["mySubscription"].isObject()) {
        data.hasMySubscription = true;
        data.mySubscription = parseSubscription(root["mySubscription"]);
    }
    return data;
}

inline CreatorAlertEvent parseAlertEvent(matjson::Value const& obj) {
    CreatorAlertEvent ev;
    if (!obj.isObject()) return ev;
    ev.eventId = obj["eventId"].asString().unwrapOr("");
    ev.creatorAccountID = static_cast<int>(obj["creatorAccountID"].asInt().unwrapOr(0));
    ev.creatorName = obj["creatorName"].asString().unwrapOr("");
    ev.platform = platformFromWire(obj["platform"].asString().unwrapOr("twitch"));
    ev.isLive = obj["kind"].asString().unwrapOr("live") != "upload";
    ev.handle = obj["handle"].asString().unwrapOr("");
    ev.title = obj["title"].asString().unwrapOr("");
    ev.category = obj["category"].asString().unwrapOr("");
    ev.viewers = static_cast<int>(obj["viewers"].asInt().unwrapOr(0));
    ev.url = obj["url"].asString().unwrapOr("");
    if (ev.url.empty() && !ev.handle.empty()) {
        ev.url = platformProfileUrl(ev.platform, ev.handle);
    }
    ev.timestamp = obj["timestamp"].asInt().unwrapOr(0);
    return ev;
}

} // namespace paimon::creatoralerts
