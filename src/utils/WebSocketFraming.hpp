#pragma once

#include "Base64.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace paimon::net::ws {

inline constexpr std::string_view kWebSocketGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
inline constexpr size_t kMaxFrameBuffer = 768 * 1024;
inline constexpr size_t kDefaultMaxPayloadBytes = 512 * 1024;

inline uint32_t rotl32(uint32_t value, unsigned bits) {
    return (value << bits) | (value >> (32u - bits));
}

// Standard FIPS 180-4 SHA-1 used only for the RFC 6455 Sec-WebSocket-Accept handshake.
inline std::array<uint8_t, 20> sha1(std::string_view input) {
    uint32_t h0 = 0x67452301u;
    uint32_t h1 = 0xEFCDAB89u;
    uint32_t h2 = 0x98BADCFEu;
    uint32_t h3 = 0x10325476u;
    uint32_t h4 = 0xC3D2E1F0u;

    std::vector<uint8_t> msg(input.begin(), input.end());
    uint64_t const bitLen = static_cast<uint64_t>(msg.size()) * 8u;
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) {
        msg.push_back(0x00u);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFFu));
    }

    std::array<uint32_t, 80> w{};
    for (size_t offset = 0; offset < msg.size(); offset += 64u) {
        for (size_t i = 0; i < 16u; ++i) {
            size_t const j = offset + i * 4u;
            w[i] = (static_cast<uint32_t>(msg[j]) << 24)
                 | (static_cast<uint32_t>(msg[j + 1]) << 16)
                 | (static_cast<uint32_t>(msg[j + 2]) << 8)
                 | (static_cast<uint32_t>(msg[j + 3]));
        }
        for (size_t i = 16u; i < 80u; ++i) {
            w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }

        uint32_t a = h0;
        uint32_t b = h1;
        uint32_t c = h2;
        uint32_t d = h3;
        uint32_t e = h4;

        for (size_t i = 0; i < 80u; ++i) {
            uint32_t f = 0;
            uint32_t k = 0;
            if (i < 20u) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            } else if (i < 40u) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60u) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            uint32_t const temp = rotl32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl32(b, 30);
            b = a;
            a = temp;
        }

        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::array<uint8_t, 20> digest{};
    uint32_t const words[5] = {h0, h1, h2, h3, h4};
    for (size_t i = 0; i < 5u; ++i) {
        digest[i * 4u]     = static_cast<uint8_t>((words[i] >> 24) & 0xFFu);
        digest[i * 4u + 1] = static_cast<uint8_t>((words[i] >> 16) & 0xFFu);
        digest[i * 4u + 2] = static_cast<uint8_t>((words[i] >> 8) & 0xFFu);
        digest[i * 4u + 3] = static_cast<uint8_t>(words[i] & 0xFFu);
    }
    return digest;
}

inline std::string computeAcceptKey(std::string_view secWebSocketKey) {
    std::string combined;
    combined.reserve(secWebSocketKey.size() + kWebSocketGuid.size());
    combined.append(secWebSocketKey);
    combined.append(kWebSocketGuid);
    auto digest = sha1(combined);
    return paimon::base64Encode(std::vector<uint8_t>(digest.begin(), digest.end()));
}

inline std::string makeUpgradeRequest(
    std::string_view host,
    std::string_view path,
    std::string_view secKey,
    std::vector<std::pair<std::string, std::string>> const& extraHeaders = {}
) {
    std::string req;
    req.reserve(256 + host.size() + path.size() + secKey.size());
    req.append("GET ");
    req.append(path.empty() ? "/" : path);
    req.append(" HTTP/1.1\r\n");
    req.append("Host: ");
    req.append(host);
    req.append("\r\n");
    req.append("Upgrade: websocket\r\n");
    req.append("Connection: Upgrade\r\n");
    req.append("Sec-WebSocket-Key: ");
    req.append(secKey);
    req.append("\r\n");
    req.append("Sec-WebSocket-Version: 13\r\n");
    for (auto const& [name, value] : extraHeaders) {
        if (name.empty()) continue;
        req.append(name);
        req.append(": ");
        req.append(value);
        req.append("\r\n");
    }
    req.append("\r\n");
    return req;
}

inline std::string_view trimAscii(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

inline bool iequalsAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        auto ca = static_cast<unsigned char>(a[i]);
        auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return true;
}

inline bool validateUpgradeResponse(std::string_view responseHeaders, std::string_view expectedAccept) {
    size_t lineEnd = responseHeaders.find("\r\n");
    if (lineEnd == std::string_view::npos) lineEnd = responseHeaders.find('\n');
    if (lineEnd == std::string_view::npos) return false;

    std::string_view statusLine = trimAscii(responseHeaders.substr(0, lineEnd));
    if (!statusLine.starts_with("HTTP/1.1 101") && !statusLine.starts_with("HTTP/1.0 101")) {
        return false;
    }
    // Require exact status code 101 (either end of line or followed by space).
    if (statusLine.size() > 12 && statusLine[12] != ' ') {
        return false;
    }

    size_t pos = lineEnd + (responseHeaders[lineEnd] == '\r' ? 2 : 1);
    while (pos < responseHeaders.size()) {
        size_t next = responseHeaders.find('\n', pos);
        if (next == std::string_view::npos) next = responseHeaders.size();
        std::string_view line = responseHeaders.substr(pos, next - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos = next + 1;
        if (line.empty()) break;

        size_t colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        std::string_view name = trimAscii(line.substr(0, colon));
        std::string_view val = trimAscii(line.substr(colon + 1));
        if (iequalsAscii(name, "sec-websocket-accept")) {
            return val == expectedAccept;
        }
    }
    return false;
}

enum class Opcode : uint8_t {
    Continuation = 0x0,
    Text = 0x1,
    Binary = 0x2,
    Close = 0x8,
    Ping = 0x9,
    Pong = 0xA,
};

inline std::vector<uint8_t> encodeClientFrame(
    Opcode opcode,
    std::string_view payload,
    std::array<uint8_t, 4> maskKey
) {
    size_t const len = payload.size();
    size_t headerLen = 2 + 4;
    if (len >= 126 && len <= 0xFFFFu) {
        headerLen += 2;
    } else if (len > 0xFFFFu) {
        headerLen += 8;
    }

    std::vector<uint8_t> out;
    out.reserve(headerLen + len);
    out.push_back(static_cast<uint8_t>(0x80u | static_cast<uint8_t>(opcode)));

    if (len < 126) {
        out.push_back(static_cast<uint8_t>(0x80u | len));
    } else if (len <= 0xFFFFu) {
        out.push_back(static_cast<uint8_t>(0x80u | 126u));
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>(len & 0xFFu));
    } else {
        out.push_back(static_cast<uint8_t>(0x80u | 127u));
        uint64_t const len64 = static_cast<uint64_t>(len);
        for (int i = 7; i >= 0; --i) {
            out.push_back(static_cast<uint8_t>((len64 >> (i * 8)) & 0xFFu));
        }
    }

    out.insert(out.end(), maskKey.begin(), maskKey.end());
    for (size_t i = 0; i < len; ++i) {
        out.push_back(static_cast<uint8_t>(static_cast<uint8_t>(payload[i]) ^ maskKey[i & 3u]));
    }
    return out;
}

struct DecodedFrame {
    bool fin = true;
    Opcode opcode = Opcode::Text;
    std::string payload;
};

class FrameDecoder {
public:
    enum class StepResult {
        NeedMore,
        FrameReady,
        ProtocolError,
    };

    bool feed(uint8_t const* data, size_t len) {
        if (!data || len == 0) return true;
        if (len > kMaxFrameBuffer || m_buffer.size() > kMaxFrameBuffer - len) {
            return false;
        }
        m_buffer.insert(m_buffer.end(), data, data + len);
        return true;
    }

    void clear() {
        m_buffer.clear();
    }

    size_t bufferedBytes() const {
        return m_buffer.size();
    }

    StepResult nextFrame(DecodedFrame& out, size_t maxPayloadBytes = kDefaultMaxPayloadBytes) {
        if (m_buffer.size() < 2) return StepResult::NeedMore;

        uint8_t const b0 = m_buffer[0];
        uint8_t const b1 = m_buffer[1];
        bool const fin = (b0 & 0x80u) != 0;
        uint8_t const opVal = static_cast<uint8_t>(b0 & 0x0Fu);
        bool const masked = (b1 & 0x80u) != 0;
        uint64_t payloadLen = static_cast<uint64_t>(b1 & 0x7Fu);

        size_t offset = 2;
        if (payloadLen == 126u) {
            if (m_buffer.size() < offset + 2) return StepResult::NeedMore;
            payloadLen = (static_cast<uint64_t>(m_buffer[offset]) << 8)
                       | (static_cast<uint64_t>(m_buffer[offset + 1]));
            offset += 2;
        } else if (payloadLen == 127u) {
            if (m_buffer.size() < offset + 8) return StepResult::NeedMore;
            if ((m_buffer[offset] & 0x80u) != 0) return StepResult::ProtocolError;
            payloadLen = 0;
            for (size_t i = 0; i < 8; ++i) {
                payloadLen = (payloadLen << 8) | static_cast<uint64_t>(m_buffer[offset + i]);
            }
            offset += 8;
        }

        if (payloadLen > static_cast<uint64_t>(maxPayloadBytes)) {
            return StepResult::ProtocolError;
        }

        std::array<uint8_t, 4> maskKey{};
        if (masked) {
            if (m_buffer.size() < offset + 4) return StepResult::NeedMore;
            for (size_t i = 0; i < 4; ++i) maskKey[i] = m_buffer[offset + i];
            offset += 4;
        }

        size_t const len = static_cast<size_t>(payloadLen);
        if (m_buffer.size() - offset < len) return StepResult::NeedMore;

        out.fin = fin;
        out.opcode = static_cast<Opcode>(opVal);
        out.payload.resize(len);
        for (size_t i = 0; i < len; ++i) {
            uint8_t byte = m_buffer[offset + i];
            if (masked) byte ^= maskKey[i & 3u];
            out.payload[i] = static_cast<char>(byte);
        }

        size_t const consumed = offset + len;
        if (consumed == m_buffer.size()) {
            m_buffer.clear();
        } else {
            m_buffer.erase(m_buffer.begin(), m_buffer.begin() + static_cast<std::ptrdiff_t>(consumed));
        }
        return StepResult::FrameReady;
    }

private:
    std::vector<uint8_t> m_buffer;
};

} // namespace paimon::net::ws
