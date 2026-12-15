#pragma once

#include <Geode/Geode.hpp>
#include <matjson.hpp>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

class PaimonDrawNode;

namespace paimon::status {

enum class PresenceState : uint8_t {
    Offline = 0,
    Online = 1,
    Away = 2,
    Dnd = 3,
    Invisible = 4,
};

struct MoodPreset {
    char const* value;
    char const* es;
    char const* en;
    char const* spriteFrame;
};

inline constexpr std::array<MoodPreset, 10> kMoodPresets = {{
    {"",         "Ninguno",     "None",      ""},
    {"gaming",   "Jugando",     "Gaming",    "GJ_playBtn2_001.png"},
    {"building", "Creando",     "Building",  "GJ_hammerIcon_001.png"},
    {"collab",   "En Collab",   "Collabing", "GJ_groupIcon_001.png"},
    {"music",    "Musica",      "Music",     "GJ_musicOnBtn_001.png"},
    {"grinding", "Farmeando",   "Grinding",  "GJ_starsIcon_001.png"},
    {"chilling", "De chill",    "Chilling",  "GJ_chatBtn_001.png"},
    {"fire",     "En racha",    "On Fire",   "GJ_demonIcon_001.png"},
    {"sleep",    "Descansando", "Resting",   "GJ_moonIcon_001.png"},
    {"star",     "Destacado",   "Featured",  "GJ_featuredCoin_001.png"},
}};

inline char const* stateToWire(PresenceState state) {
    switch (state) {
        case PresenceState::Online: return "online";
        case PresenceState::Away: return "away";
        case PresenceState::Dnd: return "dnd";
        case PresenceState::Invisible: return "invisible";
        case PresenceState::Offline:
        default: return "offline";
    }
}

inline PresenceState stateFromWire(std::string_view wire) {
    if (wire == "online") return PresenceState::Online;
    if (wire == "away") return PresenceState::Away;
    if (wire == "dnd") return PresenceState::Dnd;
    if (wire == "invisible") return PresenceState::Invisible;
    return PresenceState::Offline;
}

inline char const* stateLabel(PresenceState state, bool es) {
    switch (state) {
        case PresenceState::Online: return es ? "En linea" : "Online";
        case PresenceState::Away: return es ? "Ausente" : "Away";
        case PresenceState::Dnd: return es ? "No molestar" : "Do Not Disturb";
        case PresenceState::Invisible: return es ? "Invisible" : "Invisible";
        case PresenceState::Offline:
        default: return es ? "Desconectado" : "Offline";
    }
}

inline char const* stateShortLabel(PresenceState state, bool es) {
    switch (state) {
        case PresenceState::Online: return es ? "En linea" : "Online";
        case PresenceState::Away: return es ? "Ausente" : "Away";
        case PresenceState::Dnd: return es ? "No molestar" : "DND";
        case PresenceState::Invisible: return es ? "Invisible" : "Invisible";
        case PresenceState::Offline:
        default: return es ? "Offline" : "Offline";
    }
}

inline cocos2d::ccColor3B stateColor3B(PresenceState state) {
    switch (state) {
        case PresenceState::Online: return {74, 232, 128};
        case PresenceState::Away: return {250, 196, 68};
        case PresenceState::Dnd: return {245, 92, 92};
        case PresenceState::Invisible:
        case PresenceState::Offline:
        default: return {142, 150, 162};
    }
}

inline cocos2d::ccColor4F stateColor4F(PresenceState state) {
    auto c = stateColor3B(state);
    return {c.r / 255.f, c.g / 255.f, c.b / 255.f, 1.f};
}

inline MoodPreset const* findMoodPreset(std::string_view value) {
    for (auto const& m : kMoodPresets) {
        if (value == m.value) return &m;
    }
    return nullptr;
}

inline std::string moodLabel(std::string_view value, bool es) {
    if (auto const* m = findMoodPreset(value)) {
        return es ? m->es : m->en;
    }
    return es ? "Ninguno" : "None";
}

struct UserActivity {
    std::string kind;
    std::string label;
    std::string detail;
    int levelId = 0;
    std::string levelName;
    int percent = -1;
    std::string mode;
    std::string collabRoom;
    int collabPeers = 0;
    int64_t startedAt = 0;

    bool empty() const {
        return kind.empty() && label.empty() && detail.empty() &&
               levelName.empty() && levelId <= 0 && collabRoom.empty();
    }

    bool sameMeaningAs(UserActivity const& other) const {
        return kind == other.kind &&
               label == other.label &&
               detail == other.detail &&
               levelId == other.levelId &&
               levelName == other.levelName &&
               percent == other.percent &&
               mode == other.mode &&
               collabRoom == other.collabRoom &&
               collabPeers == other.collabPeers;
    }

    bool sameBucketAs(UserActivity const& other) const {
        return kind == other.kind &&
               levelId == other.levelId &&
               levelName == other.levelName &&
               mode == other.mode &&
               collabRoom == other.collabRoom &&
               collabPeers == other.collabPeers;
    }

    matjson::Value toJson() const {
        if (empty()) return matjson::Value(nullptr);
        return matjson::makeObject({
            {"kind", kind.empty() ? "other" : kind},
            {"label", label},
            {"detail", detail},
            {"levelId", static_cast<int64_t>(std::max(0, levelId))},
            {"levelName", levelName},
            {"percent", static_cast<int64_t>(percent)},
            {"mode", mode},
            {"collabRoom", collabRoom},
            {"collabPeers", static_cast<int64_t>(std::max(0, collabPeers))},
            {"startedAt", startedAt},
        });
    }

    static UserActivity fromJson(matjson::Value const& v) {
        UserActivity out;
        if (!v.isObject()) return out;
        out.kind = v["kind"].asString().unwrapOr("");
        out.label = v["label"].asString().unwrapOr("");
        out.detail = v["detail"].asString().unwrapOr("");
        out.levelId = static_cast<int>(v["levelId"].asInt().unwrapOr(0));
        out.levelName = v["levelName"].asString().unwrapOr("");
        out.percent = static_cast<int>(v["percent"].asInt().unwrapOr(-1));
        out.mode = v["mode"].asString().unwrapOr("");
        out.collabRoom = v["collabRoom"].asString().unwrapOr("");
        out.collabPeers = static_cast<int>(v["collabPeers"].asInt().unwrapOr(0));
        out.startedAt = v["startedAt"].asInt().unwrapOr(0);
        if (out.startedAt > 10'000'000'000LL) out.startedAt /= 1000;
        return out;
    }

    std::string formatLine(bool es) const {
        if (empty()) return "";
        std::string head = label;
        if (head.empty()) {
            if (kind == "playing") head = es ? "Jugando" : "Playing";
            else if (kind == "editing") head = es ? "Editando" : "Editing";
            else if (kind == "collab") head = es ? "En Collab" : "In Collab";
            else if (kind == "paidraw") head = "PaiDraw";
            else if (kind == "hub") head = "Paimon Hub";
            else if (kind == "garage") head = es ? "En el Garage" : "In Garage";
            else if (kind == "browsing") head = es ? "Explorando niveles" : "Browsing levels";
            else if (kind == "profile") head = es ? "Viendo un perfil" : "Viewing a profile";
            else if (kind == "menu") head = es ? "En el menu" : "At the menu";
        }
        if (!levelName.empty() && head.find(levelName) == std::string::npos) {
            if (!head.empty()) head += ": ";
            head += levelName;
        }
        if (!detail.empty()) {
            if (!head.empty()) head += " - ";
            head += detail;
        } else if (percent >= 0 && kind == "playing") {
            if (!head.empty()) head += " - ";
            head += std::to_string(percent) + "%";
        }
        return head;
    }
};

struct StatusPrivacy {
    bool showActivity = true;
    bool showLastSeen = true;
    bool allowInvites = true;
    bool shareCollabJoin = false;

    matjson::Value toJson() const {
        return matjson::makeObject({
            {"showActivity", showActivity},
            {"showLastSeen", showLastSeen},
            {"allowInvites", allowInvites},
            {"shareCollabJoin", shareCollabJoin},
        });
    }

    static StatusPrivacy fromJson(matjson::Value const& v) {
        StatusPrivacy out;
        if (!v.isObject()) return out;
        out.showActivity = v["showActivity"].asBool().unwrapOr(true);
        out.showLastSeen = v["showLastSeen"].asBool().unwrapOr(true);
        out.allowInvites = v["allowInvites"].asBool().unwrapOr(true);
        out.shareCollabJoin = v["shareCollabJoin"].asBool().unwrapOr(false);
        return out;
    }
};

struct UserStatusInfo {
    int accountID = 0;
    std::string username;
    bool online = false;
    PresenceState state = PresenceState::Offline;
    PresenceState selfState = PresenceState::Online;
    int64_t lastSeen = 0;
    int64_t onlineSince = 0;
    std::string customText;
    std::string customEmoji;
    int64_t customExpiresAt = 0;
    UserActivity activity;
    StatusPrivacy privacy;
    bool acceptsInvites = false;
    std::string platform;
    std::string modVersion;
    bool isSelf = false;

    static int64_t normalizeEpochSec(int64_t val) {
        return val > 10'000'000'000LL ? (val / 1000) : val;
    }

    static UserStatusInfo fromJson(matjson::Value const& v) {
        UserStatusInfo s;
        if (!v.isObject()) return s;
        s.accountID = static_cast<int>(v["accountID"].asInt().unwrapOr(0));
        s.username = v["username"].asString().unwrapOr("");
        s.online = v["online"].asBool().unwrapOr(false);
        s.state = stateFromWire(v["state"].asString().unwrapOr("offline"));
        if (s.online && s.state == PresenceState::Offline) s.state = PresenceState::Online;
        if (!s.online && s.state != PresenceState::Offline) s.state = PresenceState::Offline;
        s.lastSeen = normalizeEpochSec(v["lastSeen"].asInt().unwrapOr(0));
        s.onlineSince = normalizeEpochSec(v["onlineSince"].asInt().unwrapOr(0));
        s.customText = v["customText"].asString().unwrapOr("");
        s.customEmoji = v["customEmoji"].asString().unwrapOr("");
        s.customExpiresAt = normalizeEpochSec(v["customExpiresAt"].asInt().unwrapOr(0));
        s.activity = UserActivity::fromJson(v["activity"]);
        s.acceptsInvites = v["acceptsInvites"].asBool().unwrapOr(false);
        s.platform = v["platform"].asString().unwrapOr("");
        s.modVersion = v["modVersion"].asString().unwrapOr("");
        s.isSelf = v["isSelf"].asBool().unwrapOr(false);
        if (s.isSelf) {
            s.selfState = stateFromWire(v["selfState"].asString().unwrapOr(stateToWire(s.state)));
            s.privacy = StatusPrivacy::fromJson(v["privacy"]);
        } else {
            s.selfState = s.state;
        }
        return s;
    }
};

struct ServerStatusSummary {
    int onlineCount = 0;
    int playingCount = 0;
    int editingCount = 0;
    int collabCount = 0;
    int activeRooms = 0;

    static ServerStatusSummary fromJson(matjson::Value const& v) {
        ServerStatusSummary s;
        if (!v.isObject()) return s;
        s.onlineCount = static_cast<int>(v["onlineCount"].asInt().unwrapOr(0));
        s.playingCount = static_cast<int>(v["playingCount"].asInt().unwrapOr(0));
        s.editingCount = static_cast<int>(v["editingCount"].asInt().unwrapOr(0));
        s.collabCount = static_cast<int>(v["collabCount"].asInt().unwrapOr(0));
        s.activeRooms = static_cast<int>(v["activeRooms"].asInt().unwrapOr(0));
        return s;
    }
};

std::string formatRelativeTime(int64_t epochSec, bool es);
std::string formatAbsoluteTime(int64_t epochSec);
std::string formatDuration(int64_t seconds, bool es);
void paintStatusBadge(PaimonDrawNode* node, PresenceState state, float radius = 4.5f);

} // namespace paimon::status
