#include "ObsRtmpStream.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(GEODE_IS_ANDROID)

#include <Geode/cocos/platform/android/jni/JniHelper.h>
#include <jni.h>

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace paimon::obs {

namespace {

using Clock = std::chrono::steady_clock;

struct ParsedUrl {
    bool tls = false;
    int port = 1935;
    std::string host;
    std::string app;
    std::string streamName;
    std::string tcUrl;
};

std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool parsePort(std::string const& text, int& port) {
    if (text.empty() || text.size() > 5) return false;
    int value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    if (value <= 0 || value > 65535) return false;
    port = value;
    return true;
}

bool parseRtmpUrl(std::string const& rawUrl, std::string const& streamKey, ParsedUrl& out, std::string& err) {
    std::string url = rawUrl;
    auto first = url.find_first_not_of(" \t\r\n");
    auto last = url.find_last_not_of(" \t\r\n");
    if (first == std::string::npos) {
        err = "URL RTMP vacia";
        return false;
    }
    url = url.substr(first, last - first + 1);
    auto sep = url.find("://");
    if (sep == std::string::npos) {
        err = "URL RTMP invalida";
        return false;
    }
    std::string scheme = lowerAscii(url.substr(0, sep));
    if (scheme == "rtmps") {
        out.tls = true;
        out.port = 443;
    } else if (scheme == "rtmp") {
        out.tls = false;
        out.port = 1935;
    } else {
        err = "Solo RTMP/RTMPS disponible en Android";
        return false;
    }
    std::string rest = url.substr(sep + 3);
    auto slash = rest.find('/');
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    std::string path = slash == std::string::npos ? std::string() : rest.substr(slash + 1);
    if (authority.empty()) {
        err = "URL RTMP sin host";
        return false;
    }
    if (authority.front() == '[') {
        auto close = authority.find(']');
        if (close == std::string::npos) {
            err = "Host IPv6 invalido";
            return false;
        }
        out.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':' || !parsePort(authority.substr(close + 2), out.port)) {
                err = "Puerto invalido";
                return false;
            }
        }
    } else {
        auto colon = authority.rfind(':');
        if (colon != std::string::npos && authority.find(':') == colon) {
            out.host = authority.substr(0, colon);
            if (!parsePort(authority.substr(colon + 1), out.port)) {
                err = "Puerto invalido";
                return false;
            }
        } else {
            out.host = authority;
        }
    }
    if (out.host.empty()) {
        err = "URL RTMP sin host";
        return false;
    }
    while (!path.empty() && path.front() == '/') path.erase(path.begin());
    while (!path.empty() && path.back() == '/') path.pop_back();
    std::string key = streamKey;
    while (!key.empty() && key.front() == '/') key.erase(key.begin());
    std::string appPart;
    std::string restPath;
    auto pathSlash = path.find('/');
    if (path.empty()) {
        appPart = "live";
    } else if (pathSlash == std::string::npos) {
        appPart = path;
    } else {
        appPart = path.substr(0, pathSlash);
        restPath = path.substr(pathSlash + 1);
    }
    if (key.empty()) key = restPath;
    if (appPart.empty()) appPart = "live";
    if (key.empty()) {
        err = "Falta el Stream Key";
        return false;
    }
    out.app = appPart;
    out.streamName = key;
    out.tcUrl = scheme + "://" + authority + "/" + appPart;
    return true;
}
}

inline void appendU16Be(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

inline void appendU32Be(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v >> 24));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

inline void amf0AppendNumber(std::vector<uint8_t>& out, double value) {
    out.push_back(0x00);
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 7; i >= 0; --i) {
        out.push_back(static_cast<uint8_t>((bits >> (i * 8)) & 0xFF));
    }
}

inline void amf0AppendBool(std::vector<uint8_t>& out, bool value) {
    out.push_back(0x01);
    out.push_back(value ? 1 : 0);
}

inline void amf0AppendString(std::vector<uint8_t>& out, std::string const& value) {
    if (value.size() > 65535) {
        out.push_back(0x0C);
        appendU32Be(out, static_cast<uint32_t>(value.size()));
    } else {
        out.push_back(0x02);
        appendU16Be(out, static_cast<uint16_t>(value.size()));
    }
    out.insert(out.end(), value.begin(), value.end());
}

inline void amf0AppendNull(std::vector<uint8_t>& out) {
    out.push_back(0x05);
}

inline void amf0AppendObjectKey(std::vector<uint8_t>& out, std::string const& key) {
    appendU16Be(out, static_cast<uint16_t>(key.size()));
    out.insert(out.end(), key.begin(), key.end());
}

inline void amf0AppendObjectStart(std::vector<uint8_t>& out) {
    out.push_back(0x03);
}

inline void amf0AppendObjectEnd(std::vector<uint8_t>& out) {
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x09);
}

struct AmfValue {
    enum class Type { Null, Number, Bool, String, Object, Array };
    Type type = Type::Null;
    double number = 0.0;
    bool boolean = false;
    std::string text;
    std::map<std::string, AmfValue> object;
    std::vector<AmfValue> array;
};

bool amf0DecodeValue(std::vector<uint8_t> const& b, size_t& pos, AmfValue& out, int depth);

inline bool amf0ReadBytes(std::vector<uint8_t> const& b, size_t& pos, size_t n, std::string& out) {
    if (n > b.size() || pos > b.size() - n) return false;
    out.assign(reinterpret_cast<char const*>(b.data() + pos), n);
    pos += n;
    return true;
}

inline bool amf0ReadU16(std::vector<uint8_t> const& b, size_t& pos, uint16_t& out) {
    if (pos + 2 > b.size()) return false;
    out = static_cast<uint16_t>((static_cast<uint16_t>(b[pos]) << 8) | b[pos + 1]);
    pos += 2;
    return true;
}

inline bool amf0ReadU32(std::vector<uint8_t> const& b, size_t& pos, uint32_t& out) {
    if (pos + 4 > b.size()) return false;
    out = (static_cast<uint32_t>(b[pos]) << 24) |
          (static_cast<uint32_t>(b[pos + 1]) << 16) |
          (static_cast<uint32_t>(b[pos + 2]) << 8) |
          static_cast<uint32_t>(b[pos + 3]);
    pos += 4;
    return true;
}

inline bool amf0ReadDouble(std::vector<uint8_t> const& b, size_t& pos, double& out) {
    if (pos + 8 > b.size()) return false;
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        bits = (bits << 8) | b[pos + static_cast<size_t>(i)];
    }
    pos += 8;
    std::memcpy(&out, &bits, sizeof(out));
    return true;
}

inline bool amf0DecodeObjectBody(
    std::vector<uint8_t> const& b, size_t& pos, std::map<std::string, AmfValue>& out, int depth
) {
    int guard = 0;
    while (guard++ < 4096) {
        uint16_t keyLen = 0;
        if (!amf0ReadU16(b, pos, keyLen)) return false;
        if (keyLen == 0) {
            if (pos >= b.size()) return false;
            uint8_t marker = b[pos];
            if (marker == 0x09) {
                ++pos;
                return true;
            }
            AmfValue value;
            if (!amf0DecodeValue(b, pos, value, depth + 1)) return false;
            out[std::string()] = std::move(value);
            continue;
        }
        std::string key;
        if (!amf0ReadBytes(b, pos, keyLen, key)) return false;
        AmfValue value;
        if (!amf0DecodeValue(b, pos, value, depth + 1)) return false;
        out[std::move(key)] = std::move(value);
    }
    return false;
}

inline bool amf0DecodeValue(std::vector<uint8_t> const& b, size_t& pos, AmfValue& out, int depth) {
    if (depth > 32 || pos >= b.size()) return false;
    uint8_t marker = b[pos++];
    switch (marker) {
        case 0x00: {
            out.type = AmfValue::Type::Number;
            return amf0ReadDouble(b, pos, out.number);
        }
        case 0x01: {
            if (pos >= b.size()) return false;
            out.type = AmfValue::Type::Bool;
            out.boolean = b[pos++] != 0;
            return true;
        }
        case 0x02: {
            uint16_t len = 0;
            if (!amf0ReadU16(b, pos, len)) return false;
            out.type = AmfValue::Type::String;
            return amf0ReadBytes(b, pos, len, out.text);
        }
        case 0x03: {
            out.type = AmfValue::Type::Object;
            return amf0DecodeObjectBody(b, pos, out.object, depth);
        }
        case 0x05:
        case 0x06:
            out.type = AmfValue::Type::Null;
            return true;
        case 0x07: {
            uint16_t ref = 0;
            out.type = AmfValue::Type::Null;
            return amf0ReadU16(b, pos, ref);
        }
        case 0x08: {
            uint32_t count = 0;
            if (!amf0ReadU32(b, pos, count)) return false;
            out.type = AmfValue::Type::Object;
            return amf0DecodeObjectBody(b, pos, out.object, depth);
        }
        case 0x09:
            return false;
        case 0x0A: {
            uint32_t count = 0;
            if (!amf0ReadU32(b, pos, count)) return false;
            if (count > 100000) return false;
            out.type = AmfValue::Type::Array;
            out.array.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                AmfValue item;
                if (!amf0DecodeValue(b, pos, item, depth + 1)) return false;
                out.array.push_back(std::move(item));
            }
            return true;
        }
        case 0x0B: {
            if (pos + 10 > b.size()) return false;
            pos += 10;
            out.type = AmfValue::Type::Null;
            return true;
        }
        case 0x0C: {
            uint32_t len = 0;
            if (!amf0ReadU32(b, pos, len)) return false;
            if (len > 16 * 1024 * 1024) return false;
            out.type = AmfValue::Type::String;
            return amf0ReadBytes(b, pos, len, out.text);
        }
        case 0x0D: {
            uint16_t len = 0;
            if (!amf0ReadU16(b, pos, len)) return false;
            if (len > b.size() - pos) return false;
            pos += len;
            out.type = AmfValue::Type::Null;
            return true;
        }
        case 0x0F: {
            uint32_t len = 0;
            if (!amf0ReadU32(b, pos, len)) return false;
            if (len > b.size() - pos) return false;
            pos += len;
            out.type = AmfValue::Type::Null;
            return true;
        }
        default:
            return false;
    }
}

bool amf0DecodeAll(std::vector<uint8_t> const& b, std::vector<AmfValue>& values) {
    size_t pos = 0;
    while (pos < b.size()) {
        if (values.size() >= 64) return false;
        AmfValue value;
        if (!amf0DecodeValue(b, pos, value, 0)) return false;
        values.push_back(std::move(value));
    }
    return true;
}

std::string commandName(std::vector<AmfValue> const& values) {
    if (values.empty()) return {};
    if (values[0].type == AmfValue::Type::String) return values[0].text;
    return {};
}

double commandTransactionId(std::vector<AmfValue> const& values) {
    if (values.size() < 2 || values[1].type != AmfValue::Type::Number) return -1.0;
    return values[1].number;
}

std::string findStringField(AmfValue const& value, std::string const& key, int depth) {
    if (depth > 8) return {};
    if (value.type == AmfValue::Type::Object) {
        auto it = value.object.find(key);
        if (it != value.object.end() && it->second.type == AmfValue::Type::String) {
            return it->second.text;
        }
        for (auto const& entry : value.object) {
            std::string found = findStringField(entry.second, key, depth + 1);
            if (!found.empty()) return found;
        }
    } else if (value.type == AmfValue::Type::Array) {
        for (auto const& entry : value.array) {
            std::string found = findStringField(entry, key, depth + 1);
            if (!found.empty()) return found;
        }
    }
    return {};
}

std::string responseStringField(std::vector<AmfValue> const& values, std::string const& key) {
    for (auto const& value : values) {
        std::string found = findStringField(value, key, 0);
        if (!found.empty()) return found;
    }
    return {};
}

void rtmpAppendMessage(
    std::vector<uint8_t>& out,
    uint32_t chunkSize,
    uint32_t csid,
    uint8_t typeId,
    uint32_t streamId,
    uint32_t timestamp,
    uint8_t const* payload,
    size_t payloadLen
) {
    bool extended = timestamp >= 0xFFFFFFu;
    size_t offset = 0;
    bool first = true;
    do {
        size_t remaining = payloadLen - offset;
        size_t chunk = std::min<size_t>(std::max<uint32_t>(1, chunkSize), remaining);
        if (first) {
            out.push_back(static_cast<uint8_t>(csid & 0x3F));
            if (extended) {
                out.push_back(0xFF);
                out.push_back(0xFF);
                out.push_back(0xFF);
            } else {
                out.push_back(static_cast<uint8_t>((timestamp >> 16) & 0xFF));
                out.push_back(static_cast<uint8_t>((timestamp >> 8) & 0xFF));
                out.push_back(static_cast<uint8_t>(timestamp & 0xFF));
            }
            out.push_back(static_cast<uint8_t>((payloadLen >> 16) & 0xFF));
            out.push_back(static_cast<uint8_t>((payloadLen >> 8) & 0xFF));
            out.push_back(static_cast<uint8_t>(payloadLen & 0xFF));
            out.push_back(typeId);
            out.push_back(static_cast<uint8_t>(streamId & 0xFF));
            out.push_back(static_cast<uint8_t>((streamId >> 8) & 0xFF));
            out.push_back(static_cast<uint8_t>((streamId >> 16) & 0xFF));
            out.push_back(static_cast<uint8_t>((streamId >> 24) & 0xFF));
        } else {
            out.push_back(static_cast<uint8_t>(0xC0 | (csid & 0x3F)));
        }
        if (extended) {
            out.push_back(static_cast<uint8_t>((timestamp >> 24) & 0xFF));
            out.push_back(static_cast<uint8_t>((timestamp >> 16) & 0xFF));
            out.push_back(static_cast<uint8_t>((timestamp >> 8) & 0xFF));
            out.push_back(static_cast<uint8_t>(timestamp & 0xFF));
        }
        if (chunk > 0 && payload) {
            out.insert(out.end(), payload + offset, payload + offset + chunk);
        }
        offset += chunk;
        first = false;
    } while (offset < payloadLen);
}

class RtmpSocket {
public:
    RtmpSocket() = default;
    ~RtmpSocket();

    bool connect(std::string const& host, int port, bool tls, std::string& err);
    void close();
    void abort();
    int readSome(uint8_t* dst, size_t maxLen, int timeoutMs, size_t& got, std::string& err);
    bool writeAll(uint8_t const* src, size_t len, std::string& err);

private:
    bool connectPlain(std::string const& host, int port, std::string& err);
    bool connectTls(std::string const& host, int port, std::string& err);
    bool ensureEnv(std::string& err);
    void closeTls();
    void abortTls();
    int readSomeTls(uint8_t* dst, size_t maxLen, int timeoutMs, size_t& got, std::string& err);
    bool writeAllTls(uint8_t const* src, size_t len, std::string& err);

    int m_fd = -1;
    bool m_tls = false;

    JavaVM* m_vm = nullptr;
    JNIEnv* m_env = nullptr;
    bool m_attached = false;
    jobject m_socketRef = nullptr;
    jobject m_inRef = nullptr;
    jobject m_outRef = nullptr;
    jbyteArray m_scratch = nullptr;
    jclass m_timeoutClass = nullptr;
    jmethodID m_readMid = nullptr;
    jmethodID m_availMid = nullptr;
    jmethodID m_writeMid = nullptr;
    jmethodID m_closeMid = nullptr;
    jmethodID m_soTimeoutMid = nullptr;
    int m_soTimeout = -1;
    std::mutex m_refMutex;
};

RtmpSocket::~RtmpSocket() {
    close();
}

bool RtmpSocket::connect(std::string const& host, int port, bool tls, std::string& err) {
    err.clear();
    m_tls = tls;
    if (tls) return connectTls(host, port, err);
    return connectPlain(host, port, err);
}

bool RtmpSocket::connectPlain(std::string const& host, int port, std::string& err) {
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    std::string portText = std::to_string(port);
    int gai = getaddrinfo(host.c_str(), portText.c_str(), &hints, &res);
    if (gai != 0 || !res) {
        err = "No se pudo resolver el servidor RTMP";
        return false;
    }
    int lastError = 0;
    for (struct addrinfo* ai = res; ai; ai = ai->ai_next) {
        int fd = ::socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC,
                          ai->ai_protocol);
        if (fd < 0) {
            lastError = errno;
            continue;
        }
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = ::connect(fd, ai->ai_addr, ai->ai_addrlen);
        bool ok = (rc == 0);
        if (!ok && errno == EINPROGRESS) {
            struct pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLOUT;
            int pr = ::poll(&pfd, 1, 6000);
            if (pr > 0) {
                int soError = 0;
                socklen_t soLen = sizeof(soError);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soError, &soLen) == 0 && soError == 0) {
                    ok = true;
                } else {
                    lastError = soError != 0 ? soError : ECONNREFUSED;
                }
            } else {
                lastError = ETIMEDOUT;
            }
        } else if (!ok) {
            lastError = errno;
        }
        if (ok) {
            int fl = fcntl(fd, F_GETFL, 0);
            if (fl >= 0) fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
            int yes = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
            struct timeval tv{};
            tv.tv_sec = 5;
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            freeaddrinfo(res);
            m_fd = fd;
            return true;
        }
        ::close(fd);
    }
    freeaddrinfo(res);
    err = "No se pudo conectar al servidor RTMP";
    if (lastError != 0) {
        err += ": ";
        err += std::strerror(lastError);
    }
    return false;
}

void RtmpSocket::close() {
    if (m_tls) closeTls();
    if (m_fd >= 0) {
        int fd = m_fd;
        m_fd = -1;
        ::close(fd);
    }
    m_soTimeout = -1;
}

void RtmpSocket::abort() {
    if (m_tls) {
        abortTls();
    } else if (m_fd >= 0) {
        ::shutdown(m_fd, SHUT_RDWR);
    }
}

int RtmpSocket::readSome(uint8_t* dst, size_t maxLen, int timeoutMs, size_t& got, std::string& err) {
    got = 0;
    if (m_tls) return readSomeTls(dst, maxLen, timeoutMs, got, err);
    int fd = m_fd;
    if (fd < 0) {
        err = "RTMP socket cerrado";
        return -1;
    }
    auto deadline = Clock::now() + std::chrono::milliseconds(std::max(0, timeoutMs));
    for (;;) {
        int waitMs = 0;
        if (timeoutMs > 0) {
            auto now = Clock::now();
            if (now >= deadline) return 0;
            waitMs = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            if (waitMs <= 0) return 0;
        }
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        int pr = ::poll(&pfd, 1, waitMs);
        if (pr == 0) {
            if (timeoutMs <= 0) return 0;
            continue;
        }
        if (pr < 0) {
            if (errno == EINTR) continue;
            err = "Error de red RTMP";
            return -1;
        }
        size_t chunk = std::min<size_t>(maxLen, 65536);
        ssize_t n = ::recv(fd, dst, chunk, MSG_DONTWAIT);
        if (n > 0) {
            got = static_cast<size_t>(n);
            return 1;
        }
        if (n == 0) {
            err = "RTMP conexion cerrada";
            return -1;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            if (timeoutMs <= 0) return 0;
            continue;
        }
        err = "Error de lectura RTMP";
        return -1;
    }
}

bool RtmpSocket::writeAll(uint8_t const* src, size_t len, std::string& err) {
    if (m_tls) return writeAllTls(src, len, err);
    int fd = m_fd;
    if (fd < 0) {
        err = "RTMP socket cerrado";
        return false;
    }
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd, src + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        err = "Error de envio RTMP";
        return false;
    }
    return true;
}

bool RtmpSocket::ensureEnv(std::string& err) {
    if (m_env) return true;
    m_vm = cocos2d::JniHelper::getJavaVM();
    if (!m_vm) {
        err = "JNI no disponible";
        return false;
    }
    JNIEnv* env = nullptr;
    jint status = m_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (status != JNI_OK || !env) {
        status = m_vm->AttachCurrentThread(&env, nullptr);
        if (status != JNI_OK || !env) {
            err = "No se pudo adjuntar el hilo JNI";
            return false;
        }
        m_attached = true;
    }
    m_env = env;
    return true;
}

bool RtmpSocket::connectTls(std::string const& host, int port, std::string& err) {
    if (!ensureEnv(err)) return false;
    JNIEnv* env = m_env;
    auto clearException = [env]() {
        if (env->ExceptionCheck()) env->ExceptionClear();
    };
    jobject sock = nullptr;
    jobject input = nullptr;
    jobject output = nullptr;
    auto fail = [&](std::string const& message) {
        clearException();
        if (input) env->DeleteLocalRef(input);
        if (output) env->DeleteLocalRef(output);
        if (sock) env->DeleteLocalRef(sock);
        err = message;
        return false;
    };
    jclass factoryCls = env->FindClass("javax/net/ssl/SSLSocketFactory");
    if (!factoryCls || env->ExceptionCheck()) {
        if (factoryCls) env->DeleteLocalRef(factoryCls);
        return fail("SSL no disponible");
    }
    jmethodID getDefault = env->GetStaticMethodID(
        factoryCls, "getDefault", "()Ljavax/net/ssl/SSLSocketFactory;");
    if (!getDefault || env->ExceptionCheck()) {
        env->DeleteLocalRef(factoryCls);
        return fail("SSL getDefault no disponible");
    }
    jobject factory = env->CallStaticObjectMethod(factoryCls, getDefault);
    env->DeleteLocalRef(factoryCls);
    if (!factory || env->ExceptionCheck()) {
        if (factory) env->DeleteLocalRef(factory);
        return fail("No se pudo crear SSL socket factory");
    }
    jclass factoryClass = env->GetObjectClass(factory);
    jmethodID createSocket = env->GetMethodID(
        factoryClass, "createSocket", "(Ljava/lang/String;I)Ljava/net/Socket;");
    if (!createSocket || env->ExceptionCheck()) {
        env->DeleteLocalRef(factoryClass);
        env->DeleteLocalRef(factory);
        return fail("SSL createSocket no disponible");
    }
    jstring hostString = env->NewStringUTF(host.c_str());
    if (!hostString || env->ExceptionCheck()) {
        if (hostString) env->DeleteLocalRef(hostString);
        env->DeleteLocalRef(factoryClass);
        env->DeleteLocalRef(factory);
        return fail("No se pudo crear host TLS");
    }
    sock = env->CallObjectMethod(factory, createSocket, hostString, static_cast<jint>(port));
    env->DeleteLocalRef(hostString);
    env->DeleteLocalRef(factoryClass);
    env->DeleteLocalRef(factory);
    if (!sock || env->ExceptionCheck()) {
        if (sock) env->DeleteLocalRef(sock);
        sock = nullptr;
        return fail("No se pudo conectar por TLS");
    }
    jclass socketClass = env->GetObjectClass(sock);
    if (!socketClass || env->ExceptionCheck()) {
        if (socketClass) env->DeleteLocalRef(socketClass);
        return fail("No se pudo inspeccionar el socket TLS");
    }
    m_closeMid = env->GetMethodID(socketClass, "close", "()V");
    if (!m_closeMid || env->ExceptionCheck()) {
        env->DeleteLocalRef(socketClass);
        return fail("No se pudo preparar close TLS");
    }
    jmethodID getInput = env->GetMethodID(socketClass, "getInputStream", "()Ljava/io/InputStream;");
    if (!getInput || env->ExceptionCheck()) {
        env->DeleteLocalRef(socketClass);
        return fail("No se pudo preparar getInputStream TLS");
    }
    jmethodID getOutput = env->GetMethodID(socketClass, "getOutputStream", "()Ljava/io/OutputStream;");
    if (!getOutput || env->ExceptionCheck()) {
        env->DeleteLocalRef(socketClass);
        return fail("No se pudo preparar getOutputStream TLS");
    }
    m_soTimeoutMid = env->GetMethodID(socketClass, "setSoTimeout", "(I)V");
    if (!m_soTimeoutMid || env->ExceptionCheck()) {
        env->DeleteLocalRef(socketClass);
        return fail("No se pudo preparar setSoTimeout TLS");
    }
    env->CallVoidMethod(sock, m_soTimeoutMid, static_cast<jint>(1000));
    clearException();
    m_soTimeout = 1000;
    input = env->CallObjectMethod(sock, getInput);
    if (!input || env->ExceptionCheck()) {
        env->DeleteLocalRef(socketClass);
        return fail("No se pudo abrir input stream TLS");
    }
    output = env->CallObjectMethod(sock, getOutput);
    env->DeleteLocalRef(socketClass);
    if (!output || env->ExceptionCheck()) {
        return fail("No se pudo abrir output stream TLS");
    }
    jclass inputClass = env->GetObjectClass(input);
    if (!inputClass || env->ExceptionCheck()) {
        if (inputClass) env->DeleteLocalRef(inputClass);
        return fail("No se pudo inspeccionar input stream TLS");
    }
    m_availMid = env->GetMethodID(inputClass, "available", "()I");
    if (!m_availMid || env->ExceptionCheck()) {
        env->DeleteLocalRef(inputClass);
        return fail("No se pudo preparar available TLS");
    }
    m_readMid = env->GetMethodID(inputClass, "read", "([BII)I");
    env->DeleteLocalRef(inputClass);
    if (!m_readMid || env->ExceptionCheck()) {
        return fail("No se pudo preparar read TLS");
    }
    jclass outputClass = env->GetObjectClass(output);
    if (!outputClass || env->ExceptionCheck()) {
        if (outputClass) env->DeleteLocalRef(outputClass);
        return fail("No se pudo inspeccionar output stream TLS");
    }
    m_writeMid = env->GetMethodID(outputClass, "write", "([BII)V");
    env->DeleteLocalRef(outputClass);
    if (!m_writeMid || env->ExceptionCheck()) {
        return fail("No se pudo preparar write TLS");
    }
    jclass timeoutClass = env->FindClass("java/net/SocketTimeoutException");
    if (!timeoutClass || env->ExceptionCheck()) {
        if (timeoutClass) env->DeleteLocalRef(timeoutClass);
        return fail("No se pudo resolver SocketTimeoutException");
    }
    jbyteArray scratch = env->NewByteArray(32768);
    if (!scratch || env->ExceptionCheck()) {
        env->DeleteLocalRef(timeoutClass);
        if (scratch) env->DeleteLocalRef(scratch);
        return fail("No se pudo inicializar buffer TLS");
    }
    m_inRef = input;
    m_outRef = output;
    m_timeoutClass = timeoutClass;
    m_scratch = scratch;
    {
        std::lock_guard<std::mutex> lock(m_refMutex);
        m_socketRef = env->NewGlobalRef(sock);
    }
    env->DeleteLocalRef(sock);
    return true;
}

void RtmpSocket::closeTls() {
    if (!m_env) {
        m_tls = false;
        return;
    }
    JNIEnv* env = m_env;
    {
        std::lock_guard<std::mutex> lock(m_refMutex);
        if (m_socketRef) {
            if (m_closeMid) {
                env->CallVoidMethod(m_socketRef, m_closeMid);
                if (env->ExceptionCheck()) env->ExceptionClear();
            }
            env->DeleteGlobalRef(m_socketRef);
            m_socketRef = nullptr;
        }
        m_closeMid = nullptr;
    }
    if (m_inRef) env->DeleteLocalRef(m_inRef);
    if (m_outRef) env->DeleteLocalRef(m_outRef);
    if (m_scratch) env->DeleteLocalRef(m_scratch);
    if (m_timeoutClass) env->DeleteLocalRef(m_timeoutClass);
    m_inRef = nullptr;
    m_outRef = nullptr;
    m_scratch = nullptr;
    m_timeoutClass = nullptr;
    m_readMid = nullptr;
    m_availMid = nullptr;
    m_writeMid = nullptr;
    m_soTimeoutMid = nullptr;
    m_soTimeout = -1;
    m_env = nullptr;
    if (m_attached && m_vm) {
        m_vm->DetachCurrentThread();
        m_attached = false;
    }
    m_vm = nullptr;
    m_tls = false;
}

void RtmpSocket::abortTls() {
    std::lock_guard<std::mutex> lock(m_refMutex);
    JavaVM* vm = m_vm;
    if (!vm) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) {
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) return;
        attached = true;
    }
    if (m_socketRef && m_closeMid) {
        env->CallVoidMethod(m_socketRef, m_closeMid);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
    if (attached) vm->DetachCurrentThread();
}

int RtmpSocket::readSomeTls(uint8_t* dst, size_t maxLen, int timeoutMs, size_t& got, std::string& err) {
    got = 0;
    JNIEnv* env = m_env;
    if (!env || !m_inRef || !m_readMid || !m_scratch || !m_availMid) {
        err = "TLS socket cerrado";
        return -1;
    }
    auto handleException = [&](bool& timeout) -> bool {
        timeout = false;
        if (!env->ExceptionCheck()) return true;
        jthrowable throwable = env->ExceptionOccurred();
        env->ExceptionClear();
        if (throwable) {
            if (m_timeoutClass && env->IsInstanceOf(throwable, m_timeoutClass)) {
                timeout = true;
            }
            env->DeleteLocalRef(throwable);
        }
        return timeout;
    };
    if (timeoutMs <= 0) {
        if (m_soTimeout != 2) {
            env->CallVoidMethod(m_socketRef, m_soTimeoutMid, static_cast<jint>(2));
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
                err = "TLS error de lectura";
                return -1;
            }
            m_soTimeout = 2;
        }
        size_t want = std::min<size_t>(maxLen, 32768);
        jint n = env->CallIntMethod(m_inRef, m_readMid, m_scratch, 0, static_cast<jint>(want));
        bool timedOut = false;
        if (!handleException(timedOut)) {
            err = "TLS error de lectura";
            return -1;
        }
        if (timedOut) return 0;
        if (n < 0) {
            err = "TLS conexion cerrada";
            return -1;
        }
        if (n == 0) return 0;
        if (static_cast<size_t>(n) > want) n = static_cast<jint>(want);
        env->GetByteArrayRegion(m_scratch, 0, n, reinterpret_cast<jbyte*>(dst));
        got = static_cast<size_t>(n);
        return 1;
    }
    auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        auto now = Clock::now();
        if (now >= deadline) return 0;
        int remaining = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        int slice = std::clamp(remaining, 1, 1000);
        if (m_soTimeout != slice) {
            env->CallVoidMethod(m_socketRef, m_soTimeoutMid, static_cast<jint>(slice));
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
                err = "TLS error de lectura";
                return -1;
            }
            m_soTimeout = slice;
        }
        size_t want = std::min<size_t>(maxLen, 32768);
        jint n = env->CallIntMethod(m_inRef, m_readMid, m_scratch, 0, static_cast<jint>(want));
        bool timedOut = false;
        if (!handleException(timedOut)) {
            err = "TLS error de lectura";
            return -1;
        }
        if (timedOut) continue;
        if (n < 0) {
            err = "TLS conexion cerrada";
            return -1;
        }
        if (n == 0) continue;
        if (static_cast<size_t>(n) > want) n = static_cast<jint>(want);
        env->GetByteArrayRegion(m_scratch, 0, n, reinterpret_cast<jbyte*>(dst));
        got = static_cast<size_t>(n);
        return 1;
    }
}

bool RtmpSocket::writeAllTls(uint8_t const* src, size_t len, std::string& err) {
    JNIEnv* env = m_env;
    if (!env || !m_outRef || !m_writeMid || !m_scratch) {
        err = "TLS socket cerrado";
        return false;
    }
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = std::min<size_t>(len - sent, 32768);
        env->SetByteArrayRegion(m_scratch, 0, static_cast<jsize>(chunk),
                                reinterpret_cast<jbyte const*>(src + sent));
        env->CallVoidMethod(m_outRef, m_writeMid, m_scratch, 0, static_cast<jint>(chunk));
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            err = "TLS error de envio";
            return false;
        }
        sent += chunk;
    }
    return true;
}

struct ObsRtmpStream::Impl {
    struct QueuedPacket {
        bool video = true;
        bool key = false;
        int64_t ptsUs = 0;
        std::vector<uint8_t> data;
    };

    struct ChunkState {
        bool extended = false;
        uint32_t timestamp = 0;
        uint32_t timestampDelta = 0;
        uint32_t messageLength = 0;
        uint8_t messageType = 0;
        uint32_t messageStreamId = 0;
        std::vector<uint8_t> payload;
        size_t received = 0;
    };

    struct RtmpMessage {
        uint8_t typeId = 0;
        uint32_t streamId = 0;
        uint32_t timestamp = 0;
        std::vector<uint8_t> payload;
    };

    enum class IoStatus { Ok, Timeout, Error };

    static constexpr size_t kMaxQueuePackets = 360;
    static constexpr size_t kMaxQueueBytes = 24u * 1024u * 1024u;

    std::mutex mutex;
    std::condition_variable cv;
    std::deque<QueuedPacket> queue;
    size_t queuedBytes = 0;
    std::vector<uint8_t> videoConfig;
    std::vector<uint8_t> audioConfig;
    uint64_t videoConfigGen = 0;
    uint64_t audioConfigGen = 0;
    bool autoReconnect = true;
    int maxRetryCount = 5;
    ParsedUrl url;
    std::thread worker;

    mutable std::mutex errorMutex;
    std::string errorText;

    std::atomic<bool> connected{false};
    std::atomic<bool> reconnecting{false};
    std::atomic<bool> active{false};
    std::atomic<bool> stop{false};
    std::atomic<int> retries{0};
    std::atomic<bool> resyncNeeded{false};

    RtmpSocket sock;
    std::vector<uint8_t> outBuf;
    std::vector<uint8_t> inBuf;
    size_t inPos = 0;
    uint32_t outChunkSize = 128;
    uint32_t inChunkSize = 128;
    uint32_t windowAckSize = 0;
    uint64_t bytesRead = 0;
    uint64_t bytesAcked = 0;
    uint32_t streamId = 0;
    std::unordered_map<uint32_t, ChunkState> chunks;

    void setError(std::string const& text);
    std::string getError() const;
    void resetConnectionState();
    IoStatus fillInput(size_t needed, int timeoutMs);
    void consumeInput(size_t n);
    uint8_t byteAt(size_t offset) const;
    uint32_t u24At(size_t offset) const;
    uint32_t u32beAt(size_t offset) const;
    uint32_t u32leAt(size_t offset) const;
    void maybeAck();
    bool flushOutput(std::string& err);
    void queuePingResponse(uint8_t const* payload, size_t len);
    int pumpMessage(RtmpMessage& outMsg, int timeoutMs);
    int pollIncoming(std::string& err);
    bool sendConfigs(uint64_t& sentVideoGen, uint64_t& sentAudioGen);
    bool sendConnectCommand(std::string& err);
    bool sendCreateStreamCommand(std::string& err);
    bool sendPublishCommand(std::string& err);
    bool performHandshake(std::string& err);
    bool connectAndPublish(std::string& err);
    void workerLoop();
    bool start(std::string const& serverUrl, std::string const& streamKey, bool reconnect, int retryCount);
    void stopAll();
    template <typename Fn>
    bool waitForCommand(Fn&& fn, int timeoutMs, std::string& err);
};

void ObsRtmpStream::Impl::setError(std::string const& text) {
    std::lock_guard<std::mutex> lock(errorMutex);
    errorText = text;
}

std::string ObsRtmpStream::Impl::getError() const {
    std::lock_guard<std::mutex> lock(errorMutex);
    return errorText;
}

void ObsRtmpStream::Impl::resetConnectionState() {
    outBuf.clear();
    inBuf.clear();
    inPos = 0;
    outChunkSize = 128;
    inChunkSize = 128;
    windowAckSize = 0;
    bytesRead = 0;
    bytesAcked = 0;
    streamId = 0;
    chunks.clear();
}

ObsRtmpStream::Impl::IoStatus ObsRtmpStream::Impl::fillInput(size_t needed, int timeoutMs) {
    auto deadline = Clock::now() + std::chrono::milliseconds(std::max(0, timeoutMs));
    while (inBuf.size() - inPos < needed) {
        if (inPos > 0 && inPos >= 65536) {
            inBuf.erase(inBuf.begin(), inBuf.begin() + static_cast<ptrdiff_t>(inPos));
            inPos = 0;
        }
        int waitMs = 0;
        if (timeoutMs > 0) {
            auto now = Clock::now();
            if (now >= deadline) return IoStatus::Timeout;
            waitMs = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            waitMs = std::clamp(waitMs, 1, 1000);
        }
        uint8_t tmp[16384];
        size_t got = 0;
        std::string err;
        int result = sock.readSome(tmp, sizeof(tmp), waitMs, got, err);
        if (result < 0) {
            if (!err.empty()) setError(err);
            return IoStatus::Error;
        }
        if (result == 0) {
            if (timeoutMs <= 0) return IoStatus::Timeout;
            continue;
        }
        inBuf.insert(inBuf.end(), tmp, tmp + got);
        bytesRead += got;
    }
    return IoStatus::Ok;
}

void ObsRtmpStream::Impl::consumeInput(size_t n) {
    inPos += n;
    if (inPos > 0 && (inPos >= (1u << 20) || (inPos >= 65536 && inPos * 2 >= inBuf.size()))) {
        inBuf.erase(inBuf.begin(), inBuf.begin() + static_cast<ptrdiff_t>(inPos));
        inPos = 0;
    }
}

uint8_t ObsRtmpStream::Impl::byteAt(size_t offset) const {
    return inBuf[inPos + offset];
}

uint32_t ObsRtmpStream::Impl::u24At(size_t offset) const {
    return (static_cast<uint32_t>(byteAt(offset)) << 16) |
           (static_cast<uint32_t>(byteAt(offset + 1)) << 8) |
           static_cast<uint32_t>(byteAt(offset + 2));
}

uint32_t ObsRtmpStream::Impl::u32beAt(size_t offset) const {
    return (static_cast<uint32_t>(byteAt(offset)) << 24) |
           (static_cast<uint32_t>(byteAt(offset + 1)) << 16) |
           (static_cast<uint32_t>(byteAt(offset + 2)) << 8) |
           static_cast<uint32_t>(byteAt(offset + 3));
}

uint32_t ObsRtmpStream::Impl::u32leAt(size_t offset) const {
    return static_cast<uint32_t>(byteAt(offset)) |
           (static_cast<uint32_t>(byteAt(offset + 1)) << 8) |
           (static_cast<uint32_t>(byteAt(offset + 2)) << 16) |
           (static_cast<uint32_t>(byteAt(offset + 3)) << 24);
}

bool ObsRtmpStream::Impl::flushOutput(std::string& err) {
    if (outBuf.empty()) return true;
    bool ok = sock.writeAll(outBuf.data(), outBuf.size(), err);
    outBuf.clear();
    return ok;
}

void ObsRtmpStream::Impl::maybeAck() {
    if (windowAckSize == 0) return;
    uint64_t threshold = static_cast<uint64_t>(windowAckSize) / 2;
    if (threshold < 1) threshold = 1;
    if (bytesRead - bytesAcked < threshold) return;
    std::vector<uint8_t> payload;
    appendU32Be(payload, static_cast<uint32_t>(bytesRead & 0xFFFFFFFFu));
    rtmpAppendMessage(outBuf, outChunkSize, 2, 3, 0, 0, payload.data(), payload.size());
    bytesAcked = bytesRead;
}

void ObsRtmpStream::Impl::queuePingResponse(uint8_t const* payload, size_t len) {
    if (len < 6) return;
    uint8_t response[6];
    response[0] = 0;
    response[1] = 7;
    std::memcpy(response + 2, payload + 2, 4);
    rtmpAppendMessage(outBuf, outChunkSize, 2, 4, 0, 0, response, sizeof(response));
}

int ObsRtmpStream::Impl::pumpMessage(RtmpMessage& outMsg, int timeoutMs) {
    auto deadline = Clock::now() + std::chrono::milliseconds(std::max(0, timeoutMs));
    for (;;) {
        int remaining = 0;
        if (timeoutMs > 0) {
            auto now = Clock::now();
            if (now >= deadline) return 0;
            remaining = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            if (remaining <= 0) return 0;
        }
        IoStatus st = fillInput(1, remaining);
        if (st == IoStatus::Timeout) return 0;
        if (st == IoStatus::Error) return -1;
        uint8_t b0 = byteAt(0);
        int fmt = b0 >> 6;
        uint32_t csid = b0 & 0x3Fu;
        size_t basicLen = 1;
        if (csid == 0) {
            st = fillInput(2, remaining);
            if (st == IoStatus::Timeout) return 0;
            if (st == IoStatus::Error) return -1;
            csid = 64u + byteAt(1);
            basicLen = 2;
        } else if (csid == 1) {
            st = fillInput(3, remaining);
            if (st == IoStatus::Timeout) return 0;
            if (st == IoStatus::Error) return -1;
            csid = 64u + byteAt(1) + 256u * byteAt(2);
            basicLen = 3;
        }
        size_t baseLen = fmt == 0 ? 11 : (fmt == 1 ? 7 : (fmt == 2 ? 3 : 0));
        st = fillInput(basicLen + baseLen, remaining);
        if (st == IoStatus::Timeout) return 0;
        if (st == IoStatus::Error) return -1;
        auto it = chunks.find(csid);
        if (it == chunks.end()) it = chunks.emplace(csid, ChunkState{}).first;
        ChunkState& state = it->second;
        size_t off = basicLen;
        uint32_t tsField = 0;
        uint32_t msgLenField = state.messageLength;
        uint32_t msgTypeField = state.messageType;
        uint32_t msgStreamField = state.messageStreamId;
        if (fmt <= 2) {
            tsField = u24At(off);
            off += 3;
        }
        if (fmt <= 1) {
            msgLenField = u24At(off);
            off += 3;
        }
        if (fmt == 0) {
            msgTypeField = byteAt(off);
            off += 1;
            msgStreamField = u32leAt(off);
            off += 4;
        }
        bool extended = fmt <= 2 ? (tsField == 0xFFFFFFu) : state.extended;
        size_t extLen = extended ? 4 : 0;
        st = fillInput(basicLen + baseLen + extLen, remaining);
        if (st == IoStatus::Timeout) return 0;
        if (st == IoStatus::Error) return -1;
        uint32_t extVal = extended ? u32beAt(basicLen + baseLen) : 0;
        uint32_t targetLen = (fmt == 0 || fmt == 1) ? msgLenField : state.messageLength;
        if (fmt == 0) targetLen = msgLenField;
        if (fmt == 1) targetLen = msgLenField;
        if (fmt == 2 || fmt == 3) targetLen = state.messageLength;
        uint32_t alreadyReceived = fmt == 3 ? static_cast<uint32_t>(state.received) : 0;
        if (targetLen == 0 || targetLen > 32u * 1024u * 1024u) {
            setError("Mensaje RTMP invalido");
            return -1;
        }
        if (alreadyReceived > targetLen) alreadyReceived = 0;
        uint32_t remainingBytes = targetLen - alreadyReceived;
        uint32_t chunkPayload = remainingBytes > 0 ? std::min<uint32_t>(inChunkSize, remainingBytes) : 0;
        size_t headerTotal = basicLen + baseLen + extLen;
        st = fillInput(headerTotal + chunkPayload, remaining);
        if (st == IoStatus::Timeout) return 0;
        if (st == IoStatus::Error) return -1;
        if (fmt == 0) {
            state.timestamp = extended ? extVal : tsField;
            state.timestampDelta = 0;
            state.messageLength = msgLenField;
            state.messageType = static_cast<uint8_t>(msgTypeField);
            state.messageStreamId = msgStreamField;
            state.extended = extended;
            state.payload.clear();
            state.received = 0;
        } else if (fmt == 1) {
            uint32_t delta = extended ? extVal : tsField;
            state.timestampDelta = delta;
            state.timestamp += delta;
            state.messageLength = msgLenField;
            state.messageType = static_cast<uint8_t>(msgTypeField);
            state.extended = extended;
            state.payload.clear();
            state.received = 0;
        } else if (fmt == 2) {
            uint32_t delta = extended ? extVal : tsField;
            state.timestampDelta = delta;
            state.timestamp += delta;
            state.extended = extended;
            state.payload.clear();
            state.received = 0;
        } else if (state.received == 0) {
            state.timestamp = extended ? extVal : state.timestamp + state.timestampDelta;
            state.payload.clear();
        }
        if (chunkPayload > 0) {
            size_t dataStart = inPos + headerTotal;
            state.payload.insert(
                state.payload.end(),
                inBuf.begin() + static_cast<ptrdiff_t>(dataStart),
                inBuf.begin() + static_cast<ptrdiff_t>(dataStart + chunkPayload)
            );
            state.received += chunkPayload;
        }
        consumeInput(headerTotal + chunkPayload);
        maybeAck();
        if (state.received >= state.messageLength) {
            RtmpMessage msg;
            msg.typeId = state.messageType;
            msg.streamId = state.messageStreamId;
            msg.timestamp = state.timestamp;
            msg.payload = std::move(state.payload);
            state.payload.clear();
            state.received = 0;
            if (msg.typeId == 1) {
                if (msg.payload.size() >= 4) {
                    uint32_t value =
                        (static_cast<uint32_t>(msg.payload[0]) << 24) |
                        (static_cast<uint32_t>(msg.payload[1]) << 16) |
                        (static_cast<uint32_t>(msg.payload[2]) << 8) |
                        static_cast<uint32_t>(msg.payload[3]);
                    if (value >= 1 && value <= 16u * 1024u * 1024u) inChunkSize = value;
                }
                continue;
            }
            if (msg.typeId == 3) continue;
            if (msg.typeId == 4) {
                if (msg.payload.size() >= 6) {
                    uint16_t event = static_cast<uint16_t>(
                        (static_cast<uint16_t>(msg.payload[0]) << 8) | msg.payload[1]);
                    if (event == 6) queuePingResponse(msg.payload.data(), msg.payload.size());
                }
                continue;
            }
            if (msg.typeId == 5) {
                if (msg.payload.size() >= 4) {
                    uint32_t value =
                        (static_cast<uint32_t>(msg.payload[0]) << 24) |
                        (static_cast<uint32_t>(msg.payload[1]) << 16) |
                        (static_cast<uint32_t>(msg.payload[2]) << 8) |
                        static_cast<uint32_t>(msg.payload[3]);
                    if (value > 0) windowAckSize = value;
                }
                continue;
            }
            if (msg.typeId == 6) continue;
            if (msg.typeId == 8 || msg.typeId == 9 || msg.typeId == 22) continue;
            if (msg.typeId == 20) {
                outMsg = std::move(msg);
                return 1;
            }
            continue;
        }
    }
}

template <typename Fn>
bool ObsRtmpStream::Impl::waitForCommand(Fn&& fn, int timeoutMs, std::string& err) {
    auto deadline = Clock::now() + std::chrono::milliseconds(std::max(0, timeoutMs));
    while (!stop.load()) {
        auto now = Clock::now();
        if (now >= deadline) {
            err = "Tiempo de respuesta RTMP agotado";
            return false;
        }
        int left = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        int slice = std::clamp(left, 1, 100);
        RtmpMessage msg;
        int r = pumpMessage(msg, slice);
        if (r < 0) {
            err = getError();
            if (err.empty()) err = "Conexion RTMP perdida";
            return false;
        }
        if (r == 1) {
            std::vector<AmfValue> values;
            if (amf0DecodeAll(msg.payload, values)) {
                std::string customErr;
                int verdict = fn(values, msg, customErr);
                if (verdict > 0) return true;
                if (verdict < 0) {
                    err = customErr.empty() ? std::string("Comando RTMP rechazado") : customErr;
                    return false;
                }
            }
        }
        if (!outBuf.empty() && !flushOutput(err)) return false;
    }
    err = "RTMP cancelado";
    return false;
}

int ObsRtmpStream::Impl::pollIncoming(std::string& err) {
    for (int i = 0; i < 64; ++i) {
        RtmpMessage msg;
        int r = pumpMessage(msg, 0);
        if (r < 0) {
            err = getError();
            if (err.empty()) err = "Conexion RTMP perdida";
            return -1;
        }
        if (r == 0) break;
        std::vector<AmfValue> values;
        if (!amf0DecodeAll(msg.payload, values)) continue;
        std::string name = commandName(values);
        if (name == "_error") {
            err = responseStringField(values, "description");
            if (err.empty()) err = responseStringField(values, "code");
            if (err.empty()) err = "RTMP error";
            return -1;
        }
        if (name == "onStatus") {
            std::string code = responseStringField(values, "code");
            if (code.find("BadName") != std::string::npos ||
                code.find("Failed") != std::string::npos ||
                code.find("Rejected") != std::string::npos ||
                code.find("Unpublish") != std::string::npos ||
                code.find("Error") != std::string::npos) {
                err = responseStringField(values, "description");
                if (err.empty()) err = code;
                return -1;
            }
        }
    }
    return 0;
}

bool ObsRtmpStream::Impl::sendConnectCommand(std::string& err) {
    std::vector<uint8_t> payload;
    amf0AppendString(payload, "connect");
    amf0AppendNumber(payload, 1.0);
    amf0AppendObjectStart(payload);
    auto addString = [&](char const* key, std::string const& value) {
        amf0AppendObjectKey(payload, key);
        amf0AppendString(payload, value);
    };
    addString("app", url.app);
    addString("type", "nonprivate");
    addString("flashVer", "FMLE/3.0 (compatible; PaimonOBS/1.0)");
    addString("tcUrl", url.tcUrl);
    amf0AppendObjectKey(payload, "objectEncoding");
    amf0AppendNumber(payload, 0.0);
    amf0AppendObjectEnd(payload);
    rtmpAppendMessage(outBuf, outChunkSize, 3, 20, 0, 0, payload.data(), payload.size());
    if (!flushOutput(err)) return false;
    return waitForCommand(
        [](std::vector<AmfValue> const& values, RtmpMessage const&, std::string& cerr) -> int {
            std::string name = commandName(values);
            double tx = commandTransactionId(values);
            if (name == "_error") {
                cerr = responseStringField(values, "description");
                if (cerr.empty()) cerr = responseStringField(values, "code");
                if (cerr.empty()) cerr = "Conexion RTMP rechazada";
                return -1;
            }
            if (name == "_result" && tx > 0.99 && tx < 1.01) return 1;
            return 0;
        },
        10000,
        err
    );
}

bool ObsRtmpStream::Impl::sendCreateStreamCommand(std::string& err) {
    std::vector<uint8_t> payload;
    amf0AppendString(payload, "createStream");
    amf0AppendNumber(payload, 2.0);
    amf0AppendNull(payload);
    rtmpAppendMessage(outBuf, outChunkSize, 3, 20, 0, 0, payload.data(), payload.size());
    if (!flushOutput(err)) return false;
    uint32_t newStreamId = 0;
    bool ok = waitForCommand(
        [&](std::vector<AmfValue> const& values, RtmpMessage const&, std::string& cerr) -> int {
            std::string name = commandName(values);
            double tx = commandTransactionId(values);
            if (name == "_error") {
                cerr = responseStringField(values, "description");
                if (cerr.empty()) cerr = "createStream rechazado";
                return -1;
            }
            if (name == "_result" && tx > 1.99 && tx < 2.01) {
                for (size_t i = 2; i < values.size(); ++i)
                {
                    if (values[i].type == AmfValue::Type::Number) {
                        newStreamId = static_cast<uint32_t>(values[i].number);
                        break;
                    }
                }
                if (newStreamId == 0) newStreamId = 1;
                return 1;
            }
            return 0;
        },
        10000,
        err
    );
    if (ok) streamId = newStreamId;
    return ok;
}

bool ObsRtmpStream::Impl::sendPublishCommand(std::string& err) {
    std::vector<uint8_t> payload;
    amf0AppendString(payload, "publish");
    amf0AppendNumber(payload, 3.0);
    amf0AppendNull(payload);
    amf0AppendString(payload, url.streamName);
    amf0AppendString(payload, "live");
    rtmpAppendMessage(outBuf, outChunkSize, 8, 20, streamId, 0, payload.data(), payload.size());
    if (!flushOutput(err)) return false;
    return waitForCommand(
        [](std::vector<AmfValue> const& values, RtmpMessage const&, std::string& cerr) -> int {
            std::string name = commandName(values);
            if (name == "_error") {
                cerr = responseStringField(values, "description");
                if (cerr.empty()) cerr = "Publish rechazado";
                return -1;
            }
            if (name == "onStatus") {
                std::string code = responseStringField(values, "code");
                if (code.find("Publish.Start") != std::string::npos) return 1;
                if (code.find("BadName") != std::string::npos ||
                    code.find("Failed") != std::string::npos ||
                    code.find("Rejected") != std::string::npos ||
                    code.find("Publish.") != std::string::npos) {
                    cerr = responseStringField(values, "description");
                    if (cerr.empty()) cerr = code.empty() ? std::string("Publish rechazado") : code;
                    return -1;
                }
            }
            return 0;
        },
        10000,
        err
    );
}

bool ObsRtmpStream::Impl::performHandshake(std::string& err) {
    resetConnectionState();
    std::vector<uint8_t> c0c1(1537, 0);
    c0c1[0] = 3;
    uint64_t seed = static_cast<uint64_t>(Clock::now().time_since_epoch().count());
    seed ^= static_cast<uint64_t>(reinterpret_cast<uintptr_t>(this));
    for (size_t i = 9; i < c0c1.size(); ++i) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        c0c1[i] = static_cast<uint8_t>(seed & 0xFF);
    }
    if (!sock.writeAll(c0c1.data(), c0c1.size(), err)) return false;
    IoStatus st = fillInput(3073, 10000);
    if (st == IoStatus::Timeout) {
        err = "Tiempo de espera agotado en handshake RTMP";
        return false;
    }
    if (st == IoStatus::Error) {
        err = getError();
        if (err.empty()) err = "Error de red en handshake RTMP";
        return false;
    }
    if (byteAt(0) != 3) {
        err = "Handshake RTMP invalido";
        return false;
    }
    std::vector<uint8_t> c2(1536);
    for (size_t i = 0; i < c2.size(); ++i) c2[i] = byteAt(1 + i);
    consumeInput(3073);
    if (!sock.writeAll(c2.data(), c2.size(), err)) return false;
    inBuf.clear();
    inPos = 0;
    bytesRead = 0;
    bytesAcked = 0;
    outChunkSize = 128;
    std::vector<uint8_t> chunkPayload;
    appendU32Be(chunkPayload, 4096);
    rtmpAppendMessage(outBuf, outChunkSize, 2, 1, 0, 0, chunkPayload.data(), chunkPayload.size());
    outChunkSize = 4096;
    return flushOutput(err);
}

bool ObsRtmpStream::Impl::sendConfigs(uint64_t& sentVideoGen, uint64_t& sentAudioGen) {
    std::vector<uint8_t> vcfg;
    std::vector<uint8_t> acfg;
    uint64_t vgen = 0;
    uint64_t agen = 0;
    {
        std::lock_guard<std::mutex> lock(mutex);
        vcfg = videoConfig;
        acfg = audioConfig;
        vgen = videoConfigGen;
        agen = audioConfigGen;
    }
    if (vgen != sentVideoGen && !vcfg.empty()) {
        std::vector<uint8_t> flv;
        flv.reserve(vcfg.size() + 5);
        flv.push_back(0x17);
        flv.push_back(0x00);
        flv.push_back(0x00);
        flv.push_back(0x00);
        flv.push_back(0x00);
        flv.insert(flv.end(), vcfg.begin(), vcfg.end());
        rtmpAppendMessage(outBuf, outChunkSize, 6, 9, streamId, 0, flv.data(), flv.size());
        sentVideoGen = vgen;
    }
    if (agen != sentAudioGen && !acfg.empty()) {
        std::vector<uint8_t> flv;
        flv.reserve(acfg.size() + 2);
        flv.push_back(0xAF);
        flv.push_back(0x00);
        flv.insert(flv.end(), acfg.begin(), acfg.end());
        rtmpAppendMessage(outBuf, outChunkSize, 7, 8, streamId, 0, flv.data(), flv.size());
        sentAudioGen = agen;
    }
    return true;
}

bool ObsRtmpStream::Impl::connectAndPublish(std::string& err) {
    if (!sock.connect(url.host, url.port, url.tls, err)) return false;
    if (!performHandshake(err)) {
        sock.close();
        return false;
    }
    if (!sendConnectCommand(err)) {
        sock.close();
        return false;
    }
    if (!sendCreateStreamCommand(err)) {
        sock.close();
        return false;
    }
    if (!sendPublishCommand(err)) {
        sock.close();
        return false;
    }
    return true;
}

void ObsRtmpStream::Impl::workerLoop() {
    int failures = 0;
    auto sleepUntil = [this](int delayMs) {
        auto until = Clock::now() + std::chrono::milliseconds(delayMs);
        while (!stop.load() && Clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    };
    while (!stop.load()) {
        reconnecting.store(true);
        std::string err;
        if (!connectAndPublish(err)) {
            sock.close();
            resetConnectionState();
            connected.store(false);
            ++failures;
            retries.store(failures);
            if (stop.load()) break;
            bool canRetry = autoReconnect && (maxRetryCount <= 0 || failures < maxRetryCount);
            if (!canRetry) {
                if (!err.empty()) setError(err);
                reconnecting.store(false);
                active.store(false);
                break;
            }
            sleepUntil(std::min(15000, 1000 * failures));
            continue;
        }
        failures = 0;
        retries.store(0);
        connected.store(true);
        reconnecting.store(false);
        setError("");
        {
            std::lock_guard<std::mutex> lock(mutex);
            queue.clear();
            queuedBytes = 0;
        }
        inBuf.clear();
        inPos = 0;
        outBuf.clear();
        chunks.clear();
        bytesRead = 0;
        bytesAcked = 0;
        uint64_t sentVideoGen = 0;
        uint64_t sentAudioGen = 0;
        bool dropUntilKey = true;
        int64_t basePtsUs = -1;
        int64_t lastVideoMs = -1;
        int64_t lastAudioMs = -1;
        bool connectionLost = false;
        while (!stop.load()) {
            if (resyncNeeded.exchange(false)) dropUntilKey = true;
            if (!sendConfigs(sentVideoGen, sentAudioGen)) {
                connectionLost = true;
                break;
            }
            if (pollIncoming(err) < 0) {
                connectionLost = true;
                break;
            }
            if (!outBuf.empty() && !flushOutput(err)) {
                connectionLost = true;
                break;
            }
            QueuedPacket pkt;
            bool hasPacket = false;
            {
                std::unique_lock<std::mutex> lock(mutex);
                if (queue.empty()) {
                    cv.wait_for(lock, std::chrono::milliseconds(20), [this]() {
                        return stop.load() || !queue.empty();
                    });
                }
                if (stop.load()) break;
                if (!queue.empty()) {
                    pkt = std::move(queue.front());
                    queue.pop_front();
                    queuedBytes = queuedBytes > pkt.data.size() ? queuedBytes - pkt.data.size() : 0;
                    hasPacket = true;
                }
            }
            if (hasPacket) {
                if (pkt.video) {
                    if (!(dropUntilKey && !pkt.key)) {
                        if (basePtsUs < 0) basePtsUs = pkt.ptsUs;
                        if (dropUntilKey && pkt.key) dropUntilKey = false;
                        int64_t ms = (pkt.ptsUs - basePtsUs) / 1000;
                        if (ms < 0) ms = 0;
                        if (ms < lastVideoMs) ms = lastVideoMs;
                        lastVideoMs = ms;
                        std::vector<uint8_t> flv;
                        flv.reserve(pkt.data.size() + 5);
                        flv.push_back(pkt.key ? 0x17 : 0x27);
                        flv.push_back(0x01);
                        flv.push_back(0x00);
                        flv.push_back(0x00);
                        flv.push_back(0x00);
                        flv.insert(flv.end(), pkt.data.begin(), pkt.data.end());
                        rtmpAppendMessage(outBuf, outChunkSize, 6, 9, streamId,
                                           static_cast<uint32_t>(ms), flv.data(), flv.size());
                    }
                } else if (!dropUntilKey) {
                    if (basePtsUs < 0) basePtsUs = pkt.ptsUs;
                    int64_t ms = (pkt.ptsUs - basePtsUs) / 1000;
                    if (ms < 0) ms = 0;
                    if (ms < lastAudioMs) ms = lastAudioMs;
                    lastAudioMs = ms;
                    std::vector<uint8_t> flv;
                    flv.reserve(pkt.data.size() + 2);
                    flv.push_back(0xAF);
                    flv.push_back(0x01);
                    flv.insert(flv.end(), pkt.data.begin(), pkt.data.end());
                    rtmpAppendMessage(outBuf, outChunkSize, 7, 8, streamId,
                                       static_cast<uint32_t>(ms), flv.data(), flv.size());
                }
            }
            if (!outBuf.empty() && (hasPacket || outBuf.size() >= 32768)) {
                if (!flushOutput(err)) {
                    connectionLost = true;
                    break;
                }
            }
        }
        if (stop.load()) break;
        sock.close();
        resetConnectionState();
        connected.store(false);
        reconnecting.store(true);
        if (!connectionLost && err.empty()) err = "Conexion RTMP perdida";
        ++failures;
        retries.store(failures);
        bool canRetry = autoReconnect && (maxRetryCount <= 0 || failures < maxRetryCount);
        if (!canRetry) {
            if (!err.empty()) setError(err);
            reconnecting.store(false);
            active.store(false);
            break;
        }
        sleepUntil(std::min(15000, 1000 * failures));
    }
    sock.close();
    if (stop.load()) {
        connected.store(false);
        reconnecting.store(false);
    }
    active.store(false);
}

bool ObsRtmpStream::Impl::start(
    std::string const& serverUrl,
    std::string const& streamKey,
    bool reconnect,
    int retryCount
) {
    if (active.load()) return false;
    ParsedUrl parsed;
    std::string err;
    if (!parseRtmpUrl(serverUrl, streamKey, parsed, err)) {
        setError(err);
        return false;
    }
    {

        std::lock_guard<std::mutex> lock(mutex);
        queue.clear();
        queuedBytes = 0;
        videoConfig.clear();
        audioConfig.clear();
        videoConfigGen = 0;
        audioConfigGen = 0;
    }
    url = parsed;
    autoReconnect = reconnect;
    maxRetryCount = retryCount;
    if (worker.joinable()) worker.join();
    stop.store(false);
    connected.store(false);
    reconnecting.store(true);
    retries.store(0);
    resyncNeeded.store(false);
    setError("");
    active.store(true);
    worker = std::thread([this]() { workerLoop(); });
    return true;
}

void ObsRtmpStream::Impl::stopAll() {
    stop.store(true);
    cv.notify_all();
    sock.abort();
    if (worker.joinable()) worker.join();
    sock.close();
    connected.store(false);
    reconnecting.store(false);
    active.store(false);

}

ObsRtmpStream::ObsRtmpStream() = default;

ObsRtmpStream::~ObsRtmpStream() {
    if (m_impl) m_impl->stopAll();
}

bool ObsRtmpStream::start(
    std::string const& serverUrl,
    std::string const& streamKey,
    bool autoReconnect,
    int maxRetryCount
) {
    if (!m_impl) m_impl = std::make_unique<Impl>();
    return m_impl->start(serverUrl, streamKey, autoReconnect, maxRetryCount);
}

void ObsRtmpStream::stop() {
    if (m_impl) m_impl->stopAll();
}

void ObsRtmpStream::setVideoConfig(std::vector<uint8_t> avcConfigRecord) {
    if (!m_impl) return;
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->active.load() || m_impl->stop.load()) return;
    m_impl->videoConfig = std::move(avcConfigRecord);
    ++m_impl->videoConfigGen;
    m_impl->cv.notify_one();
}

void ObsRtmpStream::setAudioConfig(std::vector<uint8_t> audioSpecificConfig) {
    if (!m_impl) return;
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->active.load() || m_impl->stop.load()) return;
    m_impl->audioConfig = std::move(audioSpecificConfig);
    ++m_impl->audioConfigGen;
    m_impl->cv.notify_one();
}

void ObsRtmpStream::pushVideoPacket(bool keyFrame, int64_t ptsUs, std::vector<uint8_t> avccPayload) {
    if (!m_impl) return;
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->active.load() || m_impl->stop.load()) return;
    while (!m_impl->queue.empty() &&
           (m_impl->queue.size() >= Impl::kMaxQueuePackets ||
            m_impl->queuedBytes + avccPayload.size() > Impl::kMaxQueueBytes)) {
        if (m_impl->queue.front().video) m_impl->resyncNeeded.store(true);
        m_impl->queuedBytes -= m_impl->queue.front().data.size();
        m_impl->queue.pop_front();
    }
    Impl::QueuedPacket packet;
    packet.video = true;
    packet.key = keyFrame;
    packet.ptsUs = ptsUs;
    packet.data = std::move(avccPayload);
    m_impl->queuedBytes += packet.data.size();
    m_impl->queue.push_back(std::move(packet));
    m_impl->cv.notify_one();
}

void ObsRtmpStream::pushAudioPacket(int64_t ptsUs, std::vector<uint8_t> rawAacPayload) {
    if (!m_impl) return;
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->active.load() || m_impl->stop.load()) return;
    while (!m_impl->queue.empty() &&
           (m_impl->queue.size() >= Impl::kMaxQueuePackets ||
            m_impl->queuedBytes + rawAacPayload.size() > Impl::kMaxQueueBytes)) {
        if (m_impl->queue.front().video) m_impl->resyncNeeded.store(true);
        m_impl->queuedBytes -= m_impl->queue.front().data.size();
        m_impl->queue.pop_front();
    }
    Impl::QueuedPacket packet;
    packet.video = false;
    packet.key = false;
    packet.ptsUs = ptsUs;
    packet.data = std::move(rawAacPayload);
    m_impl->queuedBytes += packet.data.size();
    m_impl->queue.push_back(std::move(packet));
    m_impl->cv.notify_one();
}

bool ObsRtmpStream::isConnected() const {
    return m_impl && m_impl->connected.load();
}

bool ObsRtmpStream::isReconnecting() const {
    return m_impl && m_impl->reconnecting.load();
}

int ObsRtmpStream::reconnectAttempts() const {
    return m_impl ? m_impl->retries.load() : 0;
}

std::string ObsRtmpStream::lastError() const {
    return m_impl ? m_impl->getError() : std::string();
}

} // namespace paimon::obs

#else

namespace paimon::obs {

struct ObsRtmpStream::Impl {};

ObsRtmpStream::ObsRtmpStream() = default;
ObsRtmpStream::~ObsRtmpStream() = default;

bool ObsRtmpStream::start(std::string const&, std::string const&, bool, int) {
    return false;
}
void ObsRtmpStream::stop() {}
void ObsRtmpStream::setVideoConfig(std::vector<uint8_t>) {}
void ObsRtmpStream::setAudioConfig(std::vector<uint8_t>) {}
void ObsRtmpStream::pushVideoPacket(bool, int64_t, std::vector<uint8_t>) {}
void ObsRtmpStream::pushAudioPacket(int64_t, std::vector<uint8_t>) {}
bool ObsRtmpStream::isConnected() const { return false; }
bool ObsRtmpStream::isReconnecting() const { return false; }
int ObsRtmpStream::reconnectAttempts() const { return 0; }
std::string ObsRtmpStream::lastError() const { return {}; }

} // namespace paimon::obs

#endif
