#include "TwitchChatParser.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>

namespace paimon::twitch_chat {

namespace {

std::string toLowerAscii(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (unsigned char ch : value) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string_view trimView(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::string loginFromPrefix(std::string_view prefix) {
    if (prefix.empty()) return {};
    size_t bang = prefix.find('!');
    size_t end = (bang != std::string_view::npos) ? bang : prefix.find('@');
    if (end != std::string_view::npos) {
        prefix = prefix.substr(0, end);
    }
    return toLowerAscii(prefix);
}

bool isSelfOrAnon(std::string_view login, std::string_view selfNick) {
    if (login.empty()) return true;
    std::string lowerLogin = toLowerAscii(login);
    if (!selfNick.empty() && lowerLogin == toLowerAscii(selfNick)) return true;
    return isAnonymousTwitchNick(lowerLogin);
}

int parseIntStrict(std::string_view sv) {
    int out = 0;
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) return 0;
    return out;
}

std::string badgePrefixFromTags(std::string_view tags) {
    std::string badges = ircTagValue(tags, "badges");
    if (badges.empty()) return {};

    bool isBroadcaster = false;
    bool isStaff = false;
    bool isMod = false;
    bool isVip = false;
    bool isSub = false;

    size_t start = 0;
    while (start < badges.size()) {
        size_t comma = badges.find(',', start);
        if (comma == std::string::npos) comma = badges.size();
        std::string_view entry = std::string_view(badges).substr(start, comma - start);
        size_t slash = entry.find('/');
        std::string_view badge = (slash == std::string_view::npos) ? entry : entry.substr(0, slash);

        if (badge == "broadcaster") isBroadcaster = true;
        else if (badge == "staff" || badge == "admin" || badge == "global_mod") isStaff = true;
        else if (badge == "moderator" || badge == "lead_moderator") isMod = true;
        else if (badge == "vip") isVip = true;
        else if (badge == "subscriber" || badge == "founder") isSub = true;

        start = comma + 1;
    }

    if (isBroadcaster) return "[HOST]";
    if (isStaff) return "[STAFF]";
    if (isMod) return "[MOD]";
    if (isVip) return "[VIP]";
    if (isSub) return "[SUB]";
    return {};
}

// Keep user colors legible against a dark translucent chat background.
void brightenForDarkBg(uint8_t& r, uint8_t& g, uint8_t& b) {
    float const lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    if (lum < 95.f) {
        float const boost = (95.f - lum) * 0.75f;
        r = static_cast<uint8_t>(std::min(255.f, r + boost));
        g = static_cast<uint8_t>(std::min(255.f, g + boost));
        b = static_cast<uint8_t>(std::min(255.f, b + boost));
    }
}

void applyUserColor(TwitchChatEvent& ev, std::string_view tags, std::string_view login) {
    std::string colorHex = ircTagValue(tags, "color");
    if (!colorHex.empty() && parseHexColor(colorHex, ev.colorR, ev.colorG, ev.colorB)) {
        ev.hasCustomColor = true;
        brightenForDarkBg(ev.colorR, ev.colorG, ev.colorB);
    } else {
        ev.hasCustomColor = false;
        fallbackUserColor(login, ev.colorR, ev.colorG, ev.colorB);
    }
}

std::string_view lastUrlSegment(std::string_view value) {
    if (size_t cut = value.find_first_of("?#"); cut != std::string_view::npos) {
        value = value.substr(0, cut);
    }
    while (!value.empty() && value.back() == '/') value.remove_suffix(1);
    if (size_t slash = value.rfind('/'); slash != std::string_view::npos) {
        value = value.substr(slash + 1);
    }
    return value;
}

std::string localize(bool spanish, char const* es, char const* en) {
    return spanish ? std::string(es) : std::string(en);
}

bool channelMatches(std::string_view target, std::string_view expectedChannel) {
    if (target.empty() || target.front() != '#') return false;
    return toLowerAscii(target.substr(1)) == toLowerAscii(expectedChannel);
}

} // namespace

std::string normalizeTwitchChannel(std::string value) {
    std::string_view sv = trimView(value);
    while (!sv.empty() && (sv.front() == '@' || sv.front() == '#')) {
        sv.remove_prefix(1);
    }
    if (sv.empty()) return {};

    std::string lower = toLowerAscii(sv);
    if (lower.find('/') != std::string::npos) {
        sv = lastUrlSegment(lower);
        while (!sv.empty() && (sv.front() == '@' || sv.front() == '#')) {
            sv.remove_prefix(1);
        }
        lower = std::string(sv);
    }

    if (lower.empty() || lower.size() > 32) return {};
    for (unsigned char ch : lower) {
        bool const ok = (ch >= 'a' && ch <= 'z')
                     || (ch >= '0' && ch <= '9')
                     || ch == '_';
        if (!ok) return {};
    }
    return lower;
}

std::string unescapeIrcTag(std::string_view value) {
    std::string result;
    result.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\' || i + 1 >= value.size()) {
            result.push_back(value[i]);
            continue;
        }
        switch (value[++i]) {
            case 's': result.push_back(' '); break;
            case ':': result.push_back(';'); break;
            case 'r': result.push_back('\r'); break;
            case 'n': result.push_back('\n'); break;
            case '\\': result.push_back('\\'); break;
            default: result.push_back(value[i]); break;
        }
    }
    return result;
}

std::string ircTagValue(std::string_view tags, std::string_view key) {
    size_t start = 0;
    while (start < tags.size()) {
        size_t end = tags.find(';', start);
        if (end == std::string_view::npos) end = tags.size();
        std::string_view tag = tags.substr(start, end - start);
        size_t equal = tag.find('=');
        if (tag.substr(0, equal) == key) {
            return (equal == std::string_view::npos)
                ? std::string{}
                : unescapeIrcTag(tag.substr(equal + 1));
        }
        start = end + 1;
    }
    return {};
}

bool parseHexColor(std::string_view hex, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (hex.size() == 7 && hex[0] == '#') {
        hex.remove_prefix(1);
    }
    if (hex.size() != 6) return false;
    uint32_t rgb = 0;
    auto [ptr, ec] = std::from_chars(hex.data(), hex.data() + hex.size(), rgb, 16);
    if (ec != std::errc{} || ptr != hex.data() + hex.size()) return false;
    r = static_cast<uint8_t>((rgb >> 16) & 0xFFu);
    g = static_cast<uint8_t>((rgb >> 8) & 0xFFu);
    b = static_cast<uint8_t>(rgb & 0xFFu);
    return true;
}

void fallbackUserColor(std::string_view login, uint8_t& r, uint8_t& g, uint8_t& b) {
    static constexpr std::array<std::array<uint8_t, 3>, 12> kPalette = {{
        {255, 105, 105}, // coral red
        {102, 178, 255}, // sky blue
        {86, 232, 160},  // mint green
        {255, 160, 82},  // orange
        {192, 132, 255}, // twitch lavender
        {255, 128, 198}, // hot pink
        {105, 228, 240}, // cyan
        {255, 218, 92},  // gold
        {165, 235, 105}, // lime
        {255, 135, 145}, // rose
        {135, 170, 255}, // periwinkle
        {255, 190, 120}, // peach
    }};
    uint32_t hash = 2166136261u;
    for (unsigned char ch : login) {
        hash ^= static_cast<uint32_t>(std::tolower(ch));
        hash *= 16777619u;
    }
    auto const& c = kPalette[hash % kPalette.size()];
    r = c[0];
    g = c[1];
    b = c[2];
}

std::string sanitizeChatText(std::string_view raw, size_t maxBytes) {
    std::string out;
    out.reserve(std::min(raw.size(), maxBytes));

    bool lastSpace = false;
    size_t i = 0;
    while (i < raw.size() && out.size() < maxBytes) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == '\r' || c == '\n' || c == '\t' || c < 0x20 || c == 0x7F) {
            if (!lastSpace && !out.empty()) {
                out.push_back(' ');
                lastSpace = true;
            }
            ++i;
            continue;
        }
        if (c < 0x80) {
            if (c == ' ') {
                if (!lastSpace && !out.empty()) {
                    out.push_back(' ');
                    lastSpace = true;
                }
            } else {
                out.push_back(static_cast<char>(c));
                lastSpace = false;
            }
            ++i;
            continue;
        }

        // Determine UTF-8 sequence length.
        size_t seqLen = 0;
        if ((c & 0xE0) == 0xC0) seqLen = 2;
        else if ((c & 0xF0) == 0xE0) seqLen = 3;
        else if ((c & 0xF8) == 0xF0) seqLen = 4;
        else {
            ++i;
            continue;
        }

        if (i + seqLen > raw.size()) break;
        bool valid = true;
        for (size_t k = 1; k < seqLen; ++k) {
            if ((static_cast<unsigned char>(raw[i + k]) & 0xC0) != 0x80) {
                valid = false;
                break;
            }
        }
        if (!valid) {
            ++i;
            continue;
        }

        // Strip 4-byte non-BMP emoji sequences because GD bitmap fonts do not carry them.
        if (seqLen == 4) {
            i += seqLen;
            continue;
        }

        if (out.size() + seqLen > maxBytes) break;
        out.append(raw.data() + i, seqLen);
        lastSpace = false;
        i += seqLen;
    }

    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool isAnonymousTwitchNick(std::string_view nick) {
    std::string lower = toLowerAscii(nick);
    if (!lower.starts_with("justinfan") || lower.size() <= 9) return false;
    return std::all_of(lower.begin() + 9, lower.end(), [](unsigned char ch) {
        return std::isdigit(ch) != 0;
    });
}

ParsedIrcLine parseTwitchIrcLine(
    std::string_view line,
    std::string_view expectedChannel,
    std::string_view selfNick,
    bool spanish
) {
    ParsedIrcLine out;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) return out;

    if (line.starts_with("PING")) {
        out.kind = ParsedIrcKind::Ping;
        out.payload = std::string(line.substr(4));
        return out;
    }

    // Parse IRC structural parts: [@tags] [:prefix] COMMAND params... [:trailing]
    std::string_view tags;
    std::string_view rest = line;
    if (!rest.empty() && rest.front() == '@') {
        size_t sp = rest.find(' ');
        if (sp == std::string_view::npos) return out;
        tags = rest.substr(1, sp - 1);
        rest.remove_prefix(sp + 1);
    }
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);

    std::string_view prefix;
    if (!rest.empty() && rest.front() == ':') {
        size_t sp = rest.find(' ');
        if (sp == std::string_view::npos) return out;
        prefix = rest.substr(1, sp - 1);
        rest.remove_prefix(sp + 1);
    }
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);

    size_t cmdEnd = rest.find(' ');
    std::string_view command = (cmdEnd == std::string_view::npos) ? rest : rest.substr(0, cmdEnd);
    std::string_view params = (cmdEnd == std::string_view::npos) ? std::string_view{} : rest.substr(cmdEnd + 1);
    while (!params.empty() && params.front() == ' ') params.remove_prefix(1);

    if (command == "RECONNECT") {
        out.kind = ParsedIrcKind::Reconnect;
        return out;
    }

    if (command == "ROOMSTATE") {
        size_t sp = params.find(' ');
        std::string_view target = (sp == std::string_view::npos) ? params : params.substr(0, sp);
        if (channelMatches(target, expectedChannel)) {
            out.kind = ParsedIrcKind::RoomJoined;
        }
        return out;
    }

    if (command == "353") {
        // :justinfan.tmi.twitch.tv 353 justinfan = #channel :user1 user2
        size_t msgSep = params.find(" :");
        if (msgSep == std::string_view::npos) return out;
        std::string_view header = params.substr(0, msgSep);
        if (header.find("#" + toLowerAscii(expectedChannel)) == std::string::npos
            && header.find("#" + std::string(expectedChannel)) == std::string::npos) {
            return out;
        }
        std::string_view namesPart = params.substr(msgSep + 2);
        size_t start = 0;
        while (start < namesPart.size()) {
            size_t sp = namesPart.find(' ', start);
            if (sp == std::string_view::npos) sp = namesPart.size();
            std::string_view name = trimView(namesPart.substr(start, sp - start));
            if (!name.empty() && !isSelfOrAnon(name, selfNick)) {
                out.names.push_back(toLowerAscii(name));
            }
            start = sp + 1;
        }
        if (!out.names.empty()) {
            out.kind = ParsedIrcKind::NamesList;
        }
        return out;
    }

    if (command == "JOIN") {
        size_t sp = params.find(' ');
        std::string_view target = (sp == std::string_view::npos) ? params : params.substr(0, sp);
        if (!target.empty() && target.front() == ':') target.remove_prefix(1);
        if (!channelMatches(target, expectedChannel)) return out;

        std::string login = loginFromPrefix(prefix);
        if (isSelfOrAnon(login, selfNick)) return out;

        out.kind = ParsedIrcKind::Event;
        out.event.kind = ChatEventKind::Join;
        out.event.login = login;
        out.event.username = login;
        fallbackUserColor(login, out.event.colorR, out.event.colorG, out.event.colorB);
        out.event.text = "+ " + login + localize(spanish, " se unio al chat", " joined the chat");
        return out;
    }

    if (command == "PART") {
        size_t sp = params.find(' ');
        std::string_view target = (sp == std::string_view::npos) ? params : params.substr(0, sp);
        if (!channelMatches(target, expectedChannel)) return out;

        std::string login = loginFromPrefix(prefix);
        if (isSelfOrAnon(login, selfNick)) return out;

        out.kind = ParsedIrcKind::Event;
        out.event.kind = ChatEventKind::Part;
        out.event.login = login;
        out.event.username = login;
        out.event.colorR = 140;
        out.event.colorG = 148;
        out.event.colorB = 170;
        out.event.text = "- " + login + localize(spanish, " salio del chat", " left the chat");
        return out;
    }

    if (command == "PRIVMSG") {
        size_t msgSep = params.find(" :");
        if (msgSep == std::string_view::npos) return out;
        std::string_view target = params.substr(0, msgSep);
        if (!channelMatches(target, expectedChannel)) return out;

        if (!tags.empty()) {
            std::string sourceRoom = ircTagValue(tags, "source-room-id");
            std::string roomId = ircTagValue(tags, "room-id");
            if (!sourceRoom.empty() && !roomId.empty() && sourceRoom != roomId) return out;
        }

        std::string login = loginFromPrefix(prefix);
        std::string displayName = !tags.empty() ? sanitizeChatText(ircTagValue(tags, "display-name"), 64) : std::string{};
        if (displayName.empty()) displayName = login.empty() ? std::string("Twitch") : login;
        if (login.empty()) login = toLowerAscii(displayName);

        std::string_view rawText = params.substr(msgSep + 2);
        bool isAction = false;
        if (rawText.starts_with("\x01" "ACTION ") && rawText.size() >= 9 && rawText.back() == '\x01') {
            rawText = rawText.substr(8, rawText.size() - 9);
            isAction = true;
        }

        int bits = 0;
        bool isFirstMsg = false;
        std::string msgId;
        std::string badgePrefix;
        if (!tags.empty()) {
            msgId = ircTagValue(tags, "id");
            badgePrefix = badgePrefixFromTags(tags);
            std::string bitsStr = ircTagValue(tags, "bits");
            if (!bitsStr.empty()) bits = parseIntStrict(bitsStr);
            isFirstMsg = (ircTagValue(tags, "first-msg") == "1");
        }

        std::string cleanText = sanitizeChatText(rawText, 360);
        if (cleanText.empty()) return out;

        out.kind = ParsedIrcKind::Event;
        out.event.kind = (bits > 0) ? ChatEventKind::Cheer : ChatEventKind::Message;
        out.event.id = std::move(msgId);
        out.event.login = std::move(login);
        out.event.username = std::move(displayName);
        out.event.badgePrefix = std::move(badgePrefix);
        out.event.isAction = isAction;
        out.event.isFirstMsg = isFirstMsg;
        out.event.bits = bits;
        out.event.text = (bits > 0)
            ? ("[" + std::to_string(bits) + " bits] " + cleanText)
            : std::move(cleanText);
        applyUserColor(out.event, tags, out.event.login);
        return out;
    }

    if (command == "USERNOTICE") {
        size_t msgSep = params.find(" :");
        std::string_view target = (msgSep == std::string_view::npos) ? params : params.substr(0, msgSep);
        if (!channelMatches(target, expectedChannel)) return out;

        std::string msgId = ircTagValue(tags, "msg-id");
        std::string systemMsg = sanitizeChatText(ircTagValue(tags, "system-msg"), 240);
        std::string userMsg = (msgSep != std::string_view::npos)
            ? sanitizeChatText(params.substr(msgSep + 2), 240)
            : std::string{};
        std::string displayName = sanitizeChatText(ircTagValue(tags, "display-name"), 64);
        std::string login = toLowerAscii(ircTagValue(tags, "login"));
        if (login.empty()) login = toLowerAscii(displayName);
        if (displayName.empty()) displayName = login.empty() ? std::string("Twitch") : login;

        ChatEventKind kind = ChatEventKind::System;
        std::string prefixTag;
        if (msgId == "sub" || msgId == "resub" || msgId == "subgift"
            || msgId == "submysterygift" || msgId == "giftpaidupgrade"
            || msgId == "anongiftpaidupgrade" || msgId == "primepaidupgrade") {
            kind = ChatEventKind::Sub;
            prefixTag = "* [SUB] ";
        } else if (msgId == "raid") {
            kind = ChatEventKind::Raid;
            prefixTag = ">> [RAID] ";
        } else if (msgId == "announcement") {
            kind = ChatEventKind::Announcement;
            prefixTag = "[!] ";
        } else {
            prefixTag = "[*] ";
        }

        std::string text;
        if (!systemMsg.empty() && !userMsg.empty()) {
            text = prefixTag + systemMsg + " - " + userMsg;
        } else if (!systemMsg.empty()) {
            text = prefixTag + systemMsg;
        } else if (!userMsg.empty()) {
            text = prefixTag + displayName + ": " + userMsg;
        } else {
            return out;
        }

        out.kind = ParsedIrcKind::Event;
        out.event.kind = kind;
        out.event.id = ircTagValue(tags, "id");
        out.event.login = std::move(login);
        out.event.username = std::move(displayName);
        out.event.badgePrefix = badgePrefixFromTags(tags);
        out.event.text = std::move(text);
        applyUserColor(out.event, tags, out.event.login);
        return out;
    }

    if (command == "CLEARCHAT") {
        size_t msgSep = params.find(" :");
        std::string_view target = (msgSep == std::string_view::npos) ? params : params.substr(0, msgSep);
        if (!channelMatches(target, expectedChannel)) return out;

        std::string modUser = (msgSep != std::string_view::npos)
            ? sanitizeChatText(params.substr(msgSep + 2), 64)
            : std::string{};
        out.kind = ParsedIrcKind::Event;
        out.event.kind = ChatEventKind::System;
        if (modUser.empty()) {
            out.event.text = localize(spanish, "[MOD] Un moderador limpio el chat", "[MOD] A moderator cleared the chat");
        } else {
            std::string banDur = ircTagValue(tags, "ban-duration");
            if (!banDur.empty()) {
                out.event.text = "[MOD] " + modUser
                    + localize(spanish, " fue silenciado (", " was timed out (")
                    + banDur + "s)";
            } else {
                out.event.text = "[MOD] " + modUser
                    + localize(spanish, " fue baneado", " was banned");
            }
        }
        return out;
    }

    if (command == "CLEARMSG") {
        size_t msgSep = params.find(" :");
        std::string_view target = (msgSep == std::string_view::npos) ? params : params.substr(0, msgSep);
        if (!channelMatches(target, expectedChannel)) return out;

        std::string targetId = ircTagValue(tags, "target-msg-id");
        if (!targetId.empty()) {
            out.kind = ParsedIrcKind::ClearMessage;
            out.payload = std::move(targetId);
        }
        return out;
    }

    if (command == "NOTICE") {
        std::string msgId = ircTagValue(tags, "msg-id");
        if (msgId == "msg_channel_suspended" || params.find("msg_channel_suspended") != std::string_view::npos) {
            out.kind = ParsedIrcKind::FatalError;
            out.payload = localize(spanish, "El canal esta suspendido", "Channel is suspended");
            return out;
        }
        if (params.find("authentication failed") != std::string_view::npos) {
            out.kind = ParsedIrcKind::FatalError;
            out.payload = localize(spanish, "Twitch rechazo la conexion anonima", "Twitch rejected anonymous connection");
            return out;
        }
        size_t msgSep = params.find(" :");
        if (msgSep != std::string_view::npos) {
            std::string noticeText = sanitizeChatText(params.substr(msgSep + 2), 200);
            if (!noticeText.empty()) {
                out.kind = ParsedIrcKind::Event;
                out.event.kind = ChatEventKind::System;
                out.event.text = "[Twitch] " + std::move(noticeText);
            }
        }
        return out;
    }

    return out;
}

} // namespace paimon::twitch_chat
