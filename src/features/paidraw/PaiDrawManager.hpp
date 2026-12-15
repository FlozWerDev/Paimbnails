#pragma once

#include "PaiDrawEvents.hpp"
#include "PaiDrawModels.hpp"
#include <Geode/utils/function.hpp>
#include <matjson.hpp>
#include <mutex>
#include <vector>

namespace paidraw {

class PaiDrawManager : public cocos2d::CCObject {
public:
    static PaiDrawManager& get();

    void init();
    void shutdown();

    SessionState snapshot() const;
    std::string authTokenSnapshot() const;
    std::string displayNameSnapshot() const;
    int64_t localAccountIdSnapshot() const;
    ActivitySnapshot activitySnapshot(bool includeRoomName = false) const;
    bool isReady() const;

    void ensureConnected();
    void disconnect();

    // Offline local studio mode
    void enterSoloStudio();
    void exitSoloStudio();

    // Lobby & rooms
    void refreshLobby();
    void createRoom(RoomConfig const& config);
    void joinRoom(uint32_t roomId, std::string const& password = "");
    void joinRoomByCode(std::string const& code, std::string const& password = "");
    void leaveRoom();
    void updateRoomConfig(RoomConfig const& config);

    // Room & gameplay actions
    void toggleReady();
    void startGame();
    void playAgain();
    void kickPlayer(int64_t targetId);
    void pickWord(int choiceIndex);

    void sendDrawOp(DrawOp const& op);
    void sendLiveStroke(DrawTool tool, cocos2d::ccColor3B color, float size, std::vector<Vec2f> const& points, Vec2f cursor);
    void undoLastOp(int frame);
    void clearCanvas();

    void sendRoomChat(std::string const& text);
    void sendGuess(std::string const& text);
    void sendReaction(std::string const& kind);
    void submitChainText(std::string const& text);
    void submitChainDrawing(std::vector<DrawOp> const& ops);
    void navigateChainReveal(std::string const& dir);
    void setAnimationFrame(int frame);
    void rollFreeDrawPrompt();

private:
    PaiDrawManager();
    ~PaiDrawManager() override;

    void loadSavedState();
    void saveSessionData();
    void resetLocalSession();

    std::string baseServerUrl() const;
    void authenticate();
    void startLongPoll(uint32_t generation);
    void schedulePollRetry(uint32_t generation);

    void applyPollPayload(matjson::Value const& payload, int rttMs);
    void applyLobbyJson(matjson::Value const& lobby);
    void applyRoomJson(matjson::Value const& room, bool publish);
    void applyOpBatchJson(matjson::Value const& opsArr, bool canvasCleared);

    void queueOpFlush();
    void flushPendingOps();
    void queueLiveFlush();
    void flushLiveStroke();

    PlayerInfo parsePlayer(matjson::Value const& value) const;
    RoomInfo parseRoom(matjson::Value const& value) const;
    RoundState parseRound(matjson::Value const& value) const;
    ChatMessage parseChat(matjson::Value const& value) const;
    DrawOp parseDrawOp(matjson::Value const& value) const;
    MatchResults parseResults(matjson::Value const& value) const;
    static matjson::Value serializeDrawOp(DrawOp const& op);

    void requestJson(
        std::string const& method,
        std::string const& path,
        matjson::Value const* body,
        bool requireAuth,
        int timeoutSecs,
        geode::CopyableFunction<void(bool, int, matjson::Value const&, std::string const&)> callback
    );

    void queueMain(geode::Function<void()> fn) const;
    void publishConnection(std::string const& message = "");
    void publishLobby();
    void publishRoom();
    void publishChat();
    void publishRound();
    void publishResults();
    void publishCanvasReset();
    void publishCanvasOpsAdded(std::vector<DrawOp> ops);
    void publishCanvasOpsRemoved(std::vector<uint64_t> opIds);
    void publishLiveStrokes(std::vector<LiveStrokeCursor> live);
    void publishReactions(std::vector<ReactionBadge> reactions);

    SessionState copyState() const;

    mutable std::mutex m_mutex;
    SessionState m_state;
    std::vector<DrawOp> m_pendingOps;
    bool m_hasPendingLive = false;
    LiveStrokeCursor m_pendingLive;

    uint64_t m_lobbySeq = 0;
    uint64_t m_roomSeq = 0;
    uint64_t m_opSeq = 0;
    int m_lastRttMs = 0;
    int m_pollBackoffMs = 1000;

    bool m_initialized = false;
    bool m_authInFlight = false;
    bool m_pollInFlight = false;
    bool m_opFlushScheduled = false;
    bool m_liveFlushScheduled = false;
    bool m_shuttingDown = false;
    uint32_t m_pollGen = 0;
};

} // namespace paidraw
