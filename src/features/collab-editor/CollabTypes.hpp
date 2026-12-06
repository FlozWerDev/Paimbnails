#pragma once

#include <matjson.hpp>
#include <cocos2d.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace paimon::collab {

// single source of truth (settings pastes mangle urls); plain http allows direct ports, prefer https.
constexpr char const* kServerBaseUrl = "http://node.akiomae.xyz:4401";

// bump on any wire-incompatible change.
constexpr uint32_t kProtocolVersion = 13;

constexpr size_t kSyncBuckets = 128;

constexpr size_t kMaxCursorAssetBytes = 128 * 1024;
constexpr size_t kMaxCursorDataLength = ((kMaxCursorAssetBytes + 2) / 3) * 4;

constexpr size_t kMaxOpsPerFlush = 2048;

// ordered acknowledged chunks avoid silent edit loss; v3 may tighten limits via join_ok.
constexpr size_t kDefaultOpsPerRequest = 500;
constexpr size_t kMaxSaveBytesPerRequest = 1'400'000;
constexpr float kDefaultOpsPerSecond = 500.f;

// fnv-1a over "gid|version|save" in two lanes, xor-aggregated per room to
// detect divergence. must match objectSyncHash() in server.js exactly.
inline uint32_t fnv1a32(std::string const& s, uint32_t seed) {
    uint32_t h = seed;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

// single-pass dual-lane FNV-1a with zero heap allocation.
inline uint64_t objectSyncHash(std::string const& gid, uint32_t version, std::string const& save) {
    uint32_t hA = 0x811c9dc5u;
    uint32_t hB = 0xcbf29ce4u;
    auto step = [&](unsigned char c) {
        hA ^= c;
        hA *= 16777619u;
        hB ^= c;
        hB *= 16777619u;
    };
    for (unsigned char c : gid) step(c);
    step('|');
    char verBuf[16];
    int len = 0;
    uint32_t v = version;
    do {
        verBuf[len++] = static_cast<char>('0' + (v % 10u));
        v /= 10u;
    } while (v > 0);
    for (int i = len - 1; i >= 0; --i) step(static_cast<unsigned char>(verBuf[i]));
    step('|');
    for (unsigned char c : save) step(c);
    return (static_cast<uint64_t>(hA) << 32) | hB;
}

inline size_t syncBucketIndex(std::string const& gid) {
    return static_cast<size_t>(fnv1a32(gid, 0x811c9dc5u)) & (kSyncBuckets - 1);
}

inline uint64_t stringHash64(std::string const& s) {
    return (static_cast<uint64_t>(fnv1a32(s, 0x811c9dc5u)) << 32) | fnv1a32(s, 0xcbf29ce4u);
}

inline uint64_t lwwOrderKey(uint32_t version, int origin) {
    return (static_cast<uint64_t>(version) << 32) | static_cast<uint32_t>(std::max(origin, 0));
}

enum class ConnState {
    Disconnected,
    Connecting,
    Connected,
};

enum class StatusKind {
    Idle,
    Info,
    Syncing,
    Warning,
    Error,
    LiveFollow,
};

enum class ConnectMode {
    Create,
    Join,
};

struct RoomStats {
    int rttMs = -1;
    int serverObjects = 0;
    size_t serverBytes = 0;
    int maxObjects = 0;
    size_t maxRoomBytes = 0;
    uint64_t opsSent = 0;
    uint64_t opsRecv = 0;
};

// cosmetic peer data only; permissions remain keyed by clientid.
struct PeerAppearance {
    int accountID = 0;
    int iconID = 0;
    int iconType = 0;
    int color1 = 0;
    int color2 = 0;
    int glowColor = 0;
    bool glowEnabled = false;
    bool hasIcon = false;
    std::string cursorData;
    float cursorScale = 0.3f;
    int cursorOpacity = 255;
    bool hasCustomCursor = false;
};

struct PeerInfo {
    int clientId = 0;
    std::string username;
    bool isHost = false;
    PeerAppearance appearance;
};

struct ChatMessage {
    int from = 0;
    std::string name;
    std::string text;
    bool hasJump = false;
    float jumpX = 0.f;
    float jumpY = 0.f;
};

inline cocos2d::ccColor3B peerColor(int clientId) {
    static constexpr cocos2d::ccColor3B kPalette[] = {
        {255, 120, 120}, {120, 220, 255}, {150, 255, 140}, {255, 210, 100},
        {220, 140, 255}, {255, 150, 220}, {140, 255, 220}, {255, 170, 120},
        {170, 190, 255}, {230, 255, 120},
    };
    if (clientId <= 0) return {255, 255, 255};
    return kPalette[static_cast<size_t>(clientId) % (sizeof(kPalette) / sizeof(kPalette[0]))];
}

struct HostPermissions {
    bool allowSong = false;
    bool allowOptions = false;
    bool allowLevelSettings = false;
    bool allowColors = false;
    bool viewOnly = false;
    bool strictLayers = false;
    bool locked = false;

    matjson::Value toJson() const {
        return matjson::makeObject({
            {"allowSong", allowSong},
            {"allowOptions", allowOptions},
            {"allowLevelSettings", allowLevelSettings},
            {"allowColors", allowColors},
            {"viewOnly", viewOnly},
            {"strictLayers", strictLayers},
            {"locked", locked},
        });
    }

    static HostPermissions fromJson(matjson::Value const& value) {
        HostPermissions out;
        if (value.isObject()) {
            out.allowSong = value.contains("allowSong") && value["allowSong"].asBool().unwrapOr(false);
            out.allowOptions = value.contains("allowOptions") && value["allowOptions"].asBool().unwrapOr(false);
            out.allowLevelSettings = value.contains("allowLevelSettings") && value["allowLevelSettings"].asBool().unwrapOr(false);
            if (value.contains("allowColors")) {
                out.allowColors = value["allowColors"].asBool().unwrapOr(false);
            } else {
                out.allowColors = out.allowLevelSettings;
            }
            out.viewOnly = value.contains("viewOnly") && value["viewOnly"].asBool().unwrapOr(false);
            out.strictLayers = value.contains("strictLayers") && value["strictLayers"].asBool().unwrapOr(false);
            out.locked = value.contains("locked") && value["locked"].asBool().unwrapOr(false);
        }
        return out;
    }
};

// raii guard for nested remote-apply scopes.
class TrackerGuard {
public:
    explicit TrackerGuard(bool& flag) : m_flag(flag), m_prev(flag) {
        m_flag = true;
    }
    ~TrackerGuard() { m_flag = m_prev; }
    TrackerGuard(TrackerGuard const&) = delete;
    TrackerGuard& operator=(TrackerGuard const&) = delete;

private:
    bool& m_flag;
    bool m_prev;
};

// ephemeral selection presence, separate from lww object state.
struct PeerSelection {
    int clientId = 0;
    std::string name;
    std::vector<cocos2d::CCRect> rects;
    float age = 0.f;
};

struct PeerCamera {
    int clientId = 0;
    std::string name;
    float x = 0.f;
    float y = 0.f;
    float zoom = 1.f;
    float cursorX = 0.f;
    float cursorY = 0.f;
    bool cursorVisible = true;
    int layer = -1;
    bool playtesting = false;
    float age = 0.f;
};

struct PeerWorkZone {
    int clientId = 0;
    std::string name;
    float x = 0.f;
    float y = 0.f;
    float w = 0.f;
    float h = 0.f;
    float age = 0.f;
};

struct PeerPing {
    int clientId = 0;
    std::string name;
    float x = 0.f;
    float y = 0.f;
    float age = 0.f;
    float life = 2.8f;
};

enum class LocalEditKind : uint8_t {
    Full = 0,
    Move = 1,
    Rotate = 2,
    Scale = 3,
    Flip = 4,
};

}
