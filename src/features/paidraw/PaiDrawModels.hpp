#pragma once

#include <Geode/Geode.hpp>
#include <matjson.hpp>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace paidraw {

constexpr float kCanvasWidth = 512.f;
constexpr float kCanvasHeight = 384.f;
constexpr int kCanvasPixelW = 512;
constexpr int kCanvasPixelH = 384;
constexpr int kMaxAnimFrames = 12;
constexpr int kMaxRoomPlayers = 25;
constexpr int kMaxChatMessages = 60;
constexpr char const* kDefaultServerUrl = "http://node.akiomae.xyz:4401";

enum class PlayerStatus {
    Free,
    InRoom,
    Playing,
};

enum class RoomState {
    Waiting,
    InGame,
};

enum class GameMode {
    Classic,
    Speed,
    FreeDraw,
    Chain,
    Animation,
    Blind,
};

enum class RoundPhase {
    Lobby,
    WordPick,
    Drawing,
    Intermission,
    ChainPrompt,
    ChainDraw,
    ChainGuess,
    ChainReveal,
    Results,
};

enum class DrawTool {
    Pencil,
    Brush,
    Marker,
    Spray,
    Eraser,
    Fill,
    Line,
    Rect,
    Circle,
    Eyedropper,
    Stamp,
};

enum class DrawOpKind {
    Stroke,
    Fill,
    Line,
    Rect,
    Circle,
    Stamp,
    Background,
};

enum class SymmetryMode {
    None,
    MirrorX,
    MirrorY,
    Quad,
};

enum class StampKind {
    Cube,
    Spike,
    Portal,
    Star,
    Heart,
    Arrow,
};

enum class WordLanguage {
    Spanish,
    English,
    Both,
};

enum class WordCategory {
    All,
    GD,
    Gaming,
    Animals,
    Food,
    Objects,
    Actions,
};

struct Vec2f {
    float x = 0.f;
    float y = 0.f;
};

struct DrawOp {
    uint64_t seq = 0;
    uint64_t opId = 0;
    int64_t authorId = 0;
    int frame = 0;
    int layer = 0;
    DrawOpKind kind = DrawOpKind::Stroke;
    DrawTool tool = DrawTool::Pencil;
    SymmetryMode symmetry = SymmetryMode::None;
    StampKind stampId = StampKind::Cube;
    cocos2d::ccColor3B color = {0, 0, 0};
    float size = 6.f;
    float opacity = 1.f;
    bool filled = false;
    uint32_t seed = 1;
    std::vector<Vec2f> points;
};

struct LiveStrokeCursor {
    int64_t authorId = 0;
    std::string authorName;
    DrawTool tool = DrawTool::Pencil;
    cocos2d::ccColor3B color = {0, 0, 0};
    float size = 6.f;
    float x = 0.f;
    float y = 0.f;
    std::vector<Vec2f> points;
};

struct ReactionBadge {
    uint64_t seq = 0;
    int64_t senderId = 0;
    std::string senderName;
    std::string kind; // "fire", "star", "laugh"
};

struct WordChoice {
    int index = 0;
    std::string word;
    std::string difficulty;
    std::string category;
};

struct ChainEntry {
    std::string kind; // "text" | "drawing"
    int64_t authorId = 0;
    std::string authorName;
    std::string text;
    std::vector<DrawOp> ops;
};

struct ChainBook {
    int64_t ownerId = 0;
    std::string ownerName;
    std::vector<ChainEntry> entries;
};

struct ChainTaskState {
    int step = 0;
    int totalSteps = 0;
    bool submitted = false;
    int submittedCount = 0;
    int totalPlayers = 0;
    std::string prevText;
    std::vector<DrawOp> prevOps;
    std::vector<ChainBook> revealBooks;
    int revealBookIndex = 0;
    int revealStepIndex = 0;
};

struct PlayerInfo {
    int64_t accountID = 0;
    std::string name;
    int iconID = 1;
    int iconType = 0;
    int color1 = 0;
    int color2 = 3;
    int glowColor = 0;
    bool glow = false;
    PlayerStatus status = PlayerStatus::Free;
    bool ready = false;
    bool host = false;
    bool guessed = false;
    int pingMs = 0;
    int score = 0;
    int streak = 0;
    int roundGain = 0;
};

struct RoomConfig {
    std::string name;
    int maxPlayers = 8;
    int rounds = 4;
    int roundTimeSeconds = 80;
    GameMode mode = GameMode::Classic;
    std::string password;
    bool isPrivate = false;
    WordLanguage language = WordLanguage::Spanish;
    WordCategory category = WordCategory::All;
    std::vector<std::string> customWords;
};

struct RoomInfo {
    uint32_t id = 0;
    std::string code;
    RoomConfig config;
    int64_t hostId = 0;
    std::string hostName;
    bool hasPassword = false;
    RoomState state = RoomState::Waiting;
    RoundPhase phase = RoundPhase::Lobby;
    int listedPlayerCount = 0;
    std::vector<PlayerInfo> players;

    int playerCount() const {
        return players.empty() ? listedPlayerCount : static_cast<int>(players.size());
    }
};

struct ChatMessage {
    int64_t senderId = 0;
    std::string senderName;
    std::string text;
    uint64_t timestamp = 0;
    bool system = false;
    bool correct = false;
    bool nearGuess = false;
};

struct RoundState {
    RoundPhase phase = RoundPhase::Lobby;
    int currentRound = 1;
    int totalRounds = 4;
    int64_t drawingPlayerId = 0;
    std::string drawingPlayerName;
    std::string maskedWord;
    std::string drawerWord;
    std::string correctWord;
    std::string prompt;
    int activeFrame = 0;
    int maxFrames = 1;
    int timeLeftSeconds = 0;
    bool localPlayerIsDrawer = false;
    uint64_t endsAtLocalMs = 0;
    std::vector<WordChoice> wordChoices;
    ChainTaskState chain;
};

struct MatchResults {
    std::vector<PlayerInfo> leaderboard;
    std::string bestDrawer;
    std::string fastestGuesser;
    std::string hardestWord;
};

// Lightweight activity data for Discord RPC and User Status.
struct ActivitySnapshot {
    bool connecting = false;
    bool connected = false;
    bool offlinePreview = false;
    bool soloStudio = false;
    bool inRoom = false;
    bool localPlayerIsDrawer = false;
    std::string roomName;
    int playerCount = 0;
    int maxPlayers = 0;
};

struct SessionState {
    bool initialized = false;
    bool connecting = false;
    bool connected = false;
    bool authenticated = false;
    bool offlinePreview = false;
    bool soloStudio = false;
    int onlineCount = 0;
    int pingMs = 0;
    int64_t localAccountID = 0;
    uint32_t currentRoomId = 0;
    std::string displayName;
    std::string authToken;
    std::string serverURL;
    std::vector<PlayerInfo> onlinePlayers;
    std::vector<RoomInfo> rooms;
    RoomInfo currentRoom;
    RoundState currentRound;
    std::vector<ChatMessage> roomChat;
    std::vector<DrawOp> canvasOps;
    std::vector<LiveStrokeCursor> liveStrokes;
    MatchResults results;
    matjson::Value settings = matjson::Value::object();
    matjson::Value stats = matjson::Value::object();
};

inline uint64_t nowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

inline char const* statusLabel(PlayerStatus status) {
    switch (status) {
        case PlayerStatus::InRoom: return "IN ROOM";
        case PlayerStatus::Playing: return "PLAYING";
        default: return "FREE";
    }
}

inline char const* roomStateLabel(RoomState state) {
    switch (state) {
        case RoomState::InGame: return "IN GAME";
        default: return "WAITING";
    }
}

inline char const* modeSlug(GameMode mode) {
    switch (mode) {
        case GameMode::Speed: return "speed";
        case GameMode::FreeDraw: return "freedraw";
        case GameMode::Chain: return "chain";
        case GameMode::Animation: return "animation";
        case GameMode::Blind: return "blind";
        default: return "classic";
    }
}

inline char const* modeLabel(GameMode mode) {
    switch (mode) {
        case GameMode::Speed: return "Speed Blitz";
        case GameMode::FreeDraw: return "Free Draw";
        case GameMode::Chain: return "Chain";
        case GameMode::Animation: return "Animation";
        case GameMode::Blind: return "Blind Sketch";
        default: return "Classic";
    }
}

inline char const* languageLabel(WordLanguage language) {
    switch (language) {
        case WordLanguage::English: return "EN";
        case WordLanguage::Both: return "ES + EN";
        default: return "ES";
    }
}

inline char const* categorySlug(WordCategory cat) {
    switch (cat) {
        case WordCategory::GD: return "gd";
        case WordCategory::Gaming: return "gaming";
        case WordCategory::Animals: return "animals";
        case WordCategory::Food: return "food";
        case WordCategory::Objects: return "objects";
        case WordCategory::Actions: return "actions";
        default: return "all";
    }
}

inline char const* categoryLabel(WordCategory cat) {
    switch (cat) {
        case WordCategory::GD: return "GD";
        case WordCategory::Gaming: return "Gaming";
        case WordCategory::Animals: return "Animals";
        case WordCategory::Food: return "Food";
        case WordCategory::Objects: return "Objects";
        case WordCategory::Actions: return "Actions";
        default: return "All";
    }
}

inline char const* toolSlug(DrawTool tool) {
    switch (tool) {
        case DrawTool::Brush: return "brush";
        case DrawTool::Marker: return "marker";
        case DrawTool::Spray: return "spray";
        case DrawTool::Eraser: return "eraser";
        case DrawTool::Fill: return "fill";
        case DrawTool::Line: return "line";
        case DrawTool::Rect: return "rect";
        case DrawTool::Circle: return "circle";
        case DrawTool::Eyedropper: return "eyedropper";
        case DrawTool::Stamp: return "stamp";
        default: return "pencil";
    }
}

inline char const* opKindSlug(DrawOpKind kind) {
    switch (kind) {
        case DrawOpKind::Fill: return "fill";
        case DrawOpKind::Line: return "line";
        case DrawOpKind::Rect: return "rect";
        case DrawOpKind::Circle: return "circle";
        case DrawOpKind::Stamp: return "stamp";
        case DrawOpKind::Background: return "bg";
        default: return "stroke";
    }
}

inline char const* symmetrySlug(SymmetryMode sym) {
    switch (sym) {
        case SymmetryMode::MirrorX: return "mirror_x";
        case SymmetryMode::MirrorY: return "mirror_y";
        case SymmetryMode::Quad: return "quad";
        default: return "none";
    }
}

inline char const* stampSlug(StampKind st) {
    switch (st) {
        case StampKind::Spike: return "spike";
        case StampKind::Portal: return "portal";
        case StampKind::Star: return "star";
        case StampKind::Heart: return "heart";
        case StampKind::Arrow: return "arrow";
        default: return "cube";
    }
}

inline std::string sanitizeRoomName(std::string name) {
    geode::utils::string::trimIP(name);
    if (name.size() > 32) name.resize(32);
    return name;
}

} // namespace paidraw
