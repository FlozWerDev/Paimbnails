#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::twitch_chat {

enum class ChatEventKind {
    Message,
    Cheer,
    Join,
    Part,
    Sub,
    Raid,
    Announcement,
    System,
};

struct TwitchChatEvent {
    uint64_t seq = 0;
    ChatEventKind kind = ChatEventKind::Message;
    std::string id;           // IRC tag id (for CLEARMSG removal)
    std::string username;     // display-name or login
    std::string login;        // lowercase login
    std::string badgePrefix;  // e.g. "[HOST]", "[MOD]", "[VIP]", "[SUB]", "[STAFF]"
    std::string text;
    uint8_t colorR = 169;
    uint8_t colorG = 112;
    uint8_t colorB = 255;
    bool hasCustomColor = false;
    bool isAction = false;
    bool isFirstMsg = false;
    int bits = 0;
    std::string timeStr;
};

enum class ParsedIrcKind {
    Ignore,
    Ping,
    RoomJoined,
    Reconnect,
    FatalError,
    NamesList,
    ClearMessage,
    Event,
};

struct ParsedIrcLine {
    ParsedIrcKind kind = ParsedIrcKind::Ignore;
    std::string payload;             // PING arg, FatalError message, or CLEARMSG target-msg-id
    std::vector<std::string> names;  // 353 RPL_NAMREPLY usernames (excluding self/justinfan)
    TwitchChatEvent event;           // Populated when kind == Event
};

std::string normalizeTwitchChannel(std::string value);
std::string unescapeIrcTag(std::string_view value);
std::string ircTagValue(std::string_view tags, std::string_view key);
bool parseHexColor(std::string_view hex, uint8_t& r, uint8_t& g, uint8_t& b);
void fallbackUserColor(std::string_view login, uint8_t& r, uint8_t& g, uint8_t& b);
std::string sanitizeChatText(std::string_view raw, size_t maxBytes = 360);
bool isAnonymousTwitchNick(std::string_view nick);

ParsedIrcLine parseTwitchIrcLine(
    std::string_view line,
    std::string_view expectedChannel,
    std::string_view selfNick,
    bool spanish = true
);

} // namespace paimon::twitch_chat
