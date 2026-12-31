#include "../src/features/twitch-chat/TwitchChatParser.hpp"
#include "../src/utils/WebSocketFraming.hpp"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace paimon::net::ws;
using namespace paimon::twitch_chat;

void testWebSocketAcceptKey() {
    // Official RFC 6455 Section 1.3 test vector.
    std::string const accept = computeAcceptKey("dGhlIHNhbXBsZSBub25jZQ==");
    assert(accept == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
}

void testUpgradeRequestAndResponse() {
    std::string const req = makeUpgradeRequest(
        "irc-ws.chat.twitch.tv",
        "/",
        "dGhlIHNhbXBsZSBub25jZQ==",
        {{"User-Agent", "Paimbnails"}}
    );
    assert(req.starts_with("GET / HTTP/1.1\r\n"));
    assert(req.find("Host: irc-ws.chat.twitch.tv\r\n") != std::string::npos);
    assert(req.find("Upgrade: websocket\r\n") != std::string::npos);
    assert(req.find("Connection: Upgrade\r\n") != std::string::npos);
    assert(req.find("Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n") != std::string::npos);
    assert(req.find("Sec-WebSocket-Version: 13\r\n") != std::string::npos);
    assert(req.find("User-Agent: Paimbnails\r\n") != std::string::npos);
    assert(req.ends_with("\r\n\r\n"));

    std::string const okResp =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "sec-websocket-accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n";
    assert(validateUpgradeResponse(okResp, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));

    std::string const badStatus =
        "HTTP/1.1 200 OK\r\n"
        "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n";
    assert(!validateUpgradeResponse(badStatus, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));

    std::string const badAccept =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Sec-WebSocket-Accept: wrongkey==\r\n";
    assert(!validateUpgradeResponse(badAccept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
}

void roundtripFrame(Opcode opcode, std::string const& payload, std::array<uint8_t, 4> mask) {
    auto encoded = encodeClientFrame(opcode, payload, mask);
    FrameDecoder decoder;
    DecodedFrame out;

    // Feed byte-by-byte / chunked to verify incremental decoding.
    size_t pos = 0;
    size_t chunkSize = encoded.size() > 256 ? 333 : 3;
    while (pos < encoded.size()) {
        size_t take = std::min(chunkSize, encoded.size() - pos);
        assert(decoder.feed(encoded.data() + pos, take));
        pos += take;
        if (pos < encoded.size()) {
            auto step = decoder.nextFrame(out);
            assert(step == FrameDecoder::StepResult::NeedMore);
        }
    }
    assert(decoder.nextFrame(out) == FrameDecoder::StepResult::FrameReady);
    assert(out.fin);
    assert(out.opcode == opcode);
    assert(out.payload == payload);
    assert(decoder.bufferedBytes() == 0);
}

void testFrameCodec() {
    roundtripFrame(Opcode::Text, "PING :tmi.twitch.tv", {0x12, 0x34, 0x56, 0x78});
    roundtripFrame(Opcode::Pong, "hello", {0xAA, 0xBB, 0xCC, 0xDD});
    roundtripFrame(Opcode::Close, "", {0x01, 0x02, 0x03, 0x04});

    // Medium (16-bit length)
    std::string med(1500, 'A');
    roundtripFrame(Opcode::Text, med, {0xDE, 0xAD, 0xBE, 0xEF});

    // Large (64-bit length)
    std::string large(70000, 'Z');
    roundtripFrame(Opcode::Text, large, {0x11, 0x22, 0x33, 0x44});

    // Oversized frame rejected
    auto big = encodeClientFrame(Opcode::Text, std::string(100, 'x'), {1, 2, 3, 4});
    FrameDecoder dec;
    DecodedFrame out;
    assert(dec.feed(big.data(), big.size()));
    assert(dec.nextFrame(out, 50) == FrameDecoder::StepResult::ProtocolError);
}

void testChannelNormalization() {
    assert(normalizeTwitchChannel("  @FlozWer ") == "flozwer");
    assert(normalizeTwitchChannel("#FlozWer") == "flozwer");
    assert(normalizeTwitchChannel("https://www.twitch.tv/FlozWer/") == "flozwer");
    assert(normalizeTwitchChannel("https://twitch.tv/flozwer?tab=chat") == "flozwer");
    assert(normalizeTwitchChannel("flozwer_gd_123") == "flozwer_gd_123");
    assert(normalizeTwitchChannel("bad name!").empty());
    assert(normalizeTwitchChannel("").empty());
}

void testIrcParsing() {
    // PING
    {
        auto p = parseTwitchIrcLine("PING :tmi.twitch.tv\r", "flozwer", "justinfan12345", true);
        assert(p.kind == ParsedIrcKind::Ping);
        assert(p.payload == " :tmi.twitch.tv");
    }

    // ROOMSTATE
    {
        auto p = parseTwitchIrcLine("@room-id=1 :tmi.twitch.tv ROOMSTATE #flozwer", "flozwer", "justinfan12345", true);
        assert(p.kind == ParsedIrcKind::RoomJoined);
        auto wrong = parseTwitchIrcLine("@room-id=1 :tmi.twitch.tv ROOMSTATE #other", "flozwer", "justinfan12345", true);
        assert(wrong.kind == ParsedIrcKind::Ignore);
    }

    // 353 NamesList excludes anonymous self nick
    {
        auto p = parseTwitchIrcLine(
            ":justinfan12345.tmi.twitch.tv 353 justinfan12345 = #flozwer :Alice justinfan12345 justinfan99999 bob",
            "flozwer", "justinfan12345", true);
        assert(p.kind == ParsedIrcKind::NamesList);
        assert(p.names.size() == 2);
        assert(p.names[0] == "alice");
        assert(p.names[1] == "bob");
    }

    // JOIN & PART
    {
        auto join = parseTwitchIrcLine(":carlitos!carlitos@carlitos.tmi.twitch.tv JOIN #flozwer", "flozwer", "justinfan12345", true);
        assert(join.kind == ParsedIrcKind::Event);
        assert(join.event.kind == ChatEventKind::Join);
        assert(join.event.login == "carlitos");
        assert(join.event.text.find("se unio al chat") != std::string::npos);

        auto selfJoin = parseTwitchIrcLine(":justinfan12345!justinfan12345@justinfan12345.tmi.twitch.tv JOIN #flozwer", "flozwer", "justinfan12345", true);
        assert(selfJoin.kind == ParsedIrcKind::Ignore);

        auto part = parseTwitchIrcLine(":carlitos!carlitos@carlitos.tmi.twitch.tv PART #flozwer", "flozwer", "justinfan12345", false);
        assert(part.kind == ParsedIrcKind::Event);
        assert(part.event.kind == ChatEventKind::Part);
        assert(part.event.text.find("left the chat") != std::string::npos);
    }

    // PRIVMSG with tags, badges, color, first-msg, Spanish UTF-8, and 4-byte emoji stripped
    {
        std::string const line =
            "@badges=moderator/1,subscriber/6;color=#FF0000;display-name=ModJuan;first-msg=1;id=abc-123;room-id=100 "
            ":modjuan!modjuan@modjuan.tmi.twitch.tv PRIVMSG #flozwer :Hola ñandú \xF0\x9F\x98\x80 qué tal!";
        auto p = parseTwitchIrcLine(line, "flozwer", "justinfan12345", true);
        assert(p.kind == ParsedIrcKind::Event);
        assert(p.event.kind == ChatEventKind::Message);
        assert(p.event.id == "abc-123");
        assert(p.event.username == "ModJuan");
        assert(p.event.badgePrefix == "[MOD]");
        assert(p.event.isFirstMsg);
        assert(p.event.hasCustomColor);
        assert(p.event.text.find("ñandú") != std::string::npos);
        assert(p.event.text.find("qué") != std::string::npos);
        assert(p.event.text.find("\xF0\x9F\x98\x80") == std::string::npos);
    }

    // PRIVMSG /me ACTION and bits cheer
    {
        std::string const action =
            "@badges=broadcaster/1;color=#0000FF;display-name=Host "
            ":host!host@host.tmi.twitch.tv PRIVMSG #flozwer :\x01" "ACTION saltando\x01";
        auto p = parseTwitchIrcLine(action, "flozwer", "justinfan12345", true);
        assert(p.kind == ParsedIrcKind::Event);
        assert(p.event.badgePrefix == "[HOST]");
        assert(p.event.isAction);
        assert(p.event.text == "saltando");

        std::string const cheer =
            "@bits=500;display-name=Fan :fan!fan@fan.tmi.twitch.tv PRIVMSG #flozwer :Cheer500 GG!";
        auto c = parseTwitchIrcLine(cheer, "flozwer", "justinfan12345", true);
        assert(c.kind == ParsedIrcKind::Event);
        assert(c.event.kind == ChatEventKind::Cheer);
        assert(c.event.bits == 500);
        assert(c.event.text.starts_with("[500 bits] "));
    }

    // Cross-room source-room-id filtered
    {
        std::string const cross =
            "@room-id=100;source-room-id=999;display-name=Other "
            ":other!other@other.tmi.twitch.tv PRIVMSG #flozwer :shared chat msg";
        auto p = parseTwitchIrcLine(cross, "flozwer", "justinfan12345", true);
        assert(p.kind == ParsedIrcKind::Ignore);
    }

    // USERNOTICE sub, raid, announcement
    {
        std::string const sub =
            "@msg-id=resub;display-name=Pepe;system-msg=Pepe\\sresubscribed\\sfor\\s6\\smonths! "
            ":tmi.twitch.tv USERNOTICE #flozwer :Vamos crack!";
        auto s = parseTwitchIrcLine(sub, "flozwer", "justinfan12345", true);
        assert(s.kind == ParsedIrcKind::Event);
        assert(s.event.kind == ChatEventKind::Sub);
        assert(s.event.text.find("Pepe resubscribed for 6 months!") != std::string::npos);
        assert(s.event.text.find("Vamos crack!") != std::string::npos);

        std::string const raid =
            "@msg-id=raid;system-msg=50\\sraiders\\shave\\sjoined! "
            ":tmi.twitch.tv USERNOTICE #flozwer";
        auto r = parseTwitchIrcLine(raid, "flozwer", "justinfan12345", true);
        assert(r.kind == ParsedIrcKind::Event);
        assert(r.event.kind == ChatEventKind::Raid);

        std::string const ann =
            "@msg-id=announcement;display-name=Mod :tmi.twitch.tv USERNOTICE #flozwer :Nivel enviado!";
        auto a = parseTwitchIrcLine(ann, "flozwer", "justinfan12345", true);
        assert(a.kind == ParsedIrcKind::Event);
        assert(a.event.kind == ChatEventKind::Announcement);
    }

    // CLEARCHAT and CLEARMSG
    {
        auto ban = parseTwitchIrcLine(
            "@ban-duration=600 :tmi.twitch.tv CLEARCHAT #flozwer :spammer",
            "flozwer", "justinfan12345", true);
        assert(ban.kind == ParsedIrcKind::Event);
        assert(ban.event.kind == ChatEventKind::System);
        assert(ban.event.text.find("600s") != std::string::npos);

        auto del = parseTwitchIrcLine(
            "@target-msg-id=abc-123 :tmi.twitch.tv CLEARMSG #flozwer :bad msg",
            "flozwer", "justinfan12345", true);
        assert(del.kind == ParsedIrcKind::ClearMessage);
        assert(del.payload == "abc-123");
    }
}

} // namespace

int main() {
    testWebSocketAcceptKey();
    testUpgradeRequestAndResponse();
    testFrameCodec();
    testChannelNormalization();
    testIrcParsing();
    std::cout << "PASS: twitch_chat_regression\n";
    return 0;
}
