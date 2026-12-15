#pragma once

#include "PaiDrawModels.hpp"

namespace paidraw {

struct ConnectionEvent {
    bool connected = false;
    bool authenticated = false;
    bool soloStudio = false;
    int pingMs = 0;
    std::string message;
};

struct LobbyUpdatedEvent {
    int onlineCount = 0;
    std::vector<PlayerInfo> players;
    std::vector<RoomInfo> rooms;
};

struct RoomUpdatedEvent {
    RoomInfo room;
};

struct ChatUpdatedEvent {
    std::vector<ChatMessage> messages;
};

struct CanvasResetEvent {
    std::vector<DrawOp> ops;
};

struct CanvasOpsAddedEvent {
    std::vector<DrawOp> ops;
};

struct CanvasOpsRemovedEvent {
    std::vector<uint64_t> opIds;
};

struct LiveStrokesEvent {
    std::vector<LiveStrokeCursor> liveStrokes;
};

struct ReactionsEvent {
    std::vector<ReactionBadge> reactions;
};

struct RoundUpdatedEvent {
    RoundState round;
};

struct ResultsUpdatedEvent {
    MatchResults results;
};

} // namespace paidraw
