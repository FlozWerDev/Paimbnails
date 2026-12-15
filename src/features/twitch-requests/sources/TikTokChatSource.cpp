#include "TikTokChatSource.hpp"

#include "../../../utils/HttpClient.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <cctype>
#include <matjson.hpp>
#include <string_view>
#include <utility>

using namespace geode::prelude;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

constexpr char const* kRelayFallback = "https://tiktok.eulerstream.com/webcast/fetch";
constexpr int kLiveStatus = 2;

// just enough protobuf to walk webcastresponse: varints and length delimited
// fields, everything else is skipped.
class Wire {
public:
    explicit Wire(std::string_view data) : m_data(data) {}

    bool next(uint32_t& field, uint32_t& type) {
        uint64_t key = 0;
        if (!varint(key)) return false;
        field = static_cast<uint32_t>(key >> 3);
        type = static_cast<uint32_t>(key & 7);
        return field != 0;
    }

    bool varint(uint64_t& out) {
        out = 0;
        for (int shift = 0; shift < 64 && m_pos < m_data.size(); shift += 7) {
            auto byte = static_cast<uint8_t>(m_data[m_pos++]);
            out |= static_cast<uint64_t>(byte & 0x7F) << shift;
            if (!(byte & 0x80)) return true;
        }
        return false;
    }

    bool bytes(std::string_view& out) {
        uint64_t length = 0;
        if (!varint(length) || length > m_data.size() - m_pos) return false;
        out = m_data.substr(m_pos, static_cast<size_t>(length));
        m_pos += static_cast<size_t>(length);
        return true;
    }

    bool skip(uint32_t type) {
        switch (type) {
            case 0: {
                uint64_t ignored = 0;
                return varint(ignored);
            }
            case 1: return advance(8);
            case 2: {
                std::string_view ignored;
                return bytes(ignored);
            }
            case 5: return advance(4);
            default: return false;
        }
    }

private:
    bool advance(size_t count) {
        if (m_data.size() - m_pos < count) return false;
        m_pos += count;
        return true;
    }

    std::string_view m_data;
    size_t m_pos = 0;
};

// first length delimited field with this tag.
std::string_view subMessage(std::string_view message, uint32_t tag) {
    Wire wire(message);
    uint32_t field = 0;
    uint32_t type = 0;
    while (wire.next(field, type)) {
        if (type == 2) {
            std::string_view payload;
            if (!wire.bytes(payload)) break;
            if (field == tag) return payload;
            continue;
        }
        if (!wire.skip(type)) break;
    }
    return {};
}

std::string integerField(std::string_view message, uint32_t tag) {
    Wire wire(message);
    uint32_t field = 0;
    uint32_t type = 0;
    while (wire.next(field, type)) {
        if (type == 0) {
            uint64_t value = 0;
            if (!wire.varint(value)) break;
            if (field == tag) return value == 0 ? "" : std::to_string(value);
        } else if (!wire.skip(type)) {
            break;
        }
    }
    return {};
}

std::string relayUrl() {
    auto configured = Mod::get()->hasSetting("twitch-requests-tiktok-relay")
        ? Mod::get()->getSettingValue<std::string>("twitch-requests-tiktok-relay")
        : std::string{};
    while (!configured.empty() && std::isspace(static_cast<unsigned char>(configured.front()))) {
        configured.erase(configured.begin());
    }
    while (!configured.empty() && std::isspace(static_cast<unsigned char>(configured.back()))) {
        configured.pop_back();
    }
    if (configured.empty()
        || (!configured.starts_with("https://") && !configured.starts_with("http://"))) {
        return kRelayFallback;
    }
    return configured;
}

} // namespace

TikTokChatSource::TikTokChatSource(std::string channel, ChatCallbacks callbacks)
    : ChatSourceBase(std::move(callbacks)), m_channel(std::move(channel)) {}

bool TikTokChatSource::isOpen() const {
    return !stopped() && m_primed && !m_room.empty();
}

void TikTokChatSource::start() {
    m_primed = false;
    m_failures = 0;
    m_cursor.clear();
    m_room.clear();

    if (looksLikeRoomId(m_channel)) {
        m_room = m_channel;
        status(tx("Conectando a la sala de TikTok...", "Connecting to TikTok room..."));
        poll();
        return;
    }
    resolveRoom();
}

void TikTokChatSource::resolveRoom() {
    status(std::string(tx("Buscando el directo de @", "Looking up @")) + m_channel + tx("...", "'s live stream..."));
    httpGet(
        "https://www.tiktok.com/api-live/user/room/?aid=1988&sourceType=54&uniqueId="
            + HttpClient::encodeQueryParam(m_channel),
        [this](bool ok, std::string body) {
            if (stopped()) return;
            if (!ok || body.empty()) {
                fail(tx("TikTok no respondio; reintentando...", "TikTok did not respond; retrying..."));
                return;
            }

            auto parsed = matjson::parse(body);
            if (!parsed) {
                fail(tx("TikTok devolvio algo que no entendemos", "TikTok returned an unexpected response"));
                return;
            }
            auto user = parsed.unwrap()["data"]["user"];
            m_room = user["roomId"].asString().unwrapOr("");
            if (m_room.empty()) {
                if (auto numId = user["roomId"].asInt(); numId && numId.unwrap() > 0) {
                    m_room = std::to_string(numId.unwrap());
                }
            }
            if (m_room.empty() || m_room == "0"
                || !std::ranges::all_of(m_room, [](unsigned char ch) { return std::isdigit(ch); })) {
                m_room.clear();
                fail(std::string(tx("No encontramos a @", "Could not find @")) + m_channel + tx(" en TikTok", " on TikTok"));
                return;
            }
            if (auto live = user["status"].asInt(); live && live.unwrap() != kLiveStatus) {
                fail("@" + m_channel + tx(" no esta en directo", " is not live"));
                return;
            }
            poll();
        });
}

void TikTokChatSource::poll() {
    if (stopped() || m_room.empty()) return;

    auto base = relayUrl();
    char const sep = base.find('?') == std::string::npos ? '?' : '&';
    auto url = base + sep + "room_id=" + HttpClient::encodeQueryParam(m_room) + "&client=ttlive-node&uuc=1";
    if (!m_cursor.empty()) url += "&cursor=" + HttpClient::encodeQueryParam(m_cursor);

    httpGetBinary(url, [this](bool ok, std::vector<uint8_t> body) {
        if (stopped()) return;
        if (!ok || body.empty()) {
            retryPollOrFail(m_failures, tx("Se corto el chat de TikTok", "TikTok chat disconnected"), 3.f,
                            [this] { poll(); });
            return;
        }
        handleResponse(body);
    });
}

void TikTokChatSource::handleResponse(std::vector<uint8_t> const& body) {
    std::string_view response(reinterpret_cast<char const*>(body.data()), body.size());

    Wire wire(response);
    uint32_t field = 0;
    uint32_t type = 0;
    std::string cursor;
    float wait = 1.5f;
    std::vector<ChatMessage> messages;

    while (wire.next(field, type)) {
        if (type == 2) {
            std::string_view payload;
            if (!wire.bytes(payload)) break;
            if (field == 2) {
                cursor.assign(payload);
            } else if (field == 1) {
                // message { 1: type name, 2: payload }
                if (subMessage(payload, 1) != "WebcastChatMessage") continue;
                auto chat = subMessage(payload, 2);
                auto text = subMessage(chat, 3);
                if (text.empty()) continue;
                auto user = subMessage(chat, 2);
                auto handle = subMessage(user, 38);
                if (handle.empty()) handle = subMessage(user, 3);
                ChatMessage incoming;
                incoming.requester = handle.empty() ? "TikTok" : std::string(handle);
                incoming.text = std::string(text);
                incoming.messageID = integerField(payload, 3);
                incoming.userID = integerField(user, 1);
                messages.push_back(std::move(incoming));
            }
            continue;
        }
        if (type == 0) {
            uint64_t value = 0;
            if (!wire.varint(value)) break;
            // fetchinterval, in milliseconds
            if (field == 3 && value > 0) {
                wait = std::clamp(static_cast<float>(value) / 1000.f, 1.f, 5.f);
            }
            continue;
        }
        if (!wire.skip(type)) break;
    }

    // no cursor means the relay did not hand us a webcastresponse; polling the
    // same window again would just replay it forever.
    if (cursor.empty()) {
        retryPollOrFail(m_failures, tx("El relay de TikTok dejo de responder", "TikTok relay stopped responding"), 3.f,
                        [this] { poll(); });
        return;
    }
    m_failures = 0;
    m_cursor = std::move(cursor);

    if (m_primed) {
        for (auto& message : messages) {
            deliver(std::move(message));
            if (stopped()) return;
        }
    } else {
        // the relay replays what happened before we joined; skip that batch.
        m_primed = true;
        ready(tx("Escuchando el chat de TikTok", "Listening to TikTok chat"));
        if (stopped()) return;
    }

    later(wait, [this] { poll(); });
}

} // namespace paimon::twitch
