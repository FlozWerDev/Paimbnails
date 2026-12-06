#pragma once

#include "CollabNetClient.hpp"
#include "CollabTypes.hpp"

#include <Geode/Geode.hpp>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

class GameObject;
class GJGameLevel;
class LevelEditorLayer;

namespace paimon::collab {

class CollabEditorOverlay;

class CollabManager {
public:
    static CollabManager& get();

    void connect(std::string const& roomCode, std::string const& username, ConnectMode mode, GJGameLevel* hostLevel = nullptr);
    void disconnect();
    void closeRoom();

    ConnState state() const;
    StatusKind statusKind() const { return m_statusKind; }
    bool connected() const;
    bool isHost() const;
    bool isApplyingRemote() const;
    bool isViewOnly() const;
    bool canEditObjects() const;
    HostPermissions permissions() const;
    std::string status() const;
    std::string roomCode() const;
    int peerCount() const;
    int clientId() const { return m_clientId; }
    std::vector<PeerInfo> peers() const;
    std::string peerName(int clientId) const;
    static PeerAppearance localAppearance();
    RoomStats stats() const { return m_stats; }
    size_t localObjectCount() const { return m_objects.size(); }
    static std::vector<std::string> recentRooms();
    static void recordRecentRoom(std::string const& code);

    void setHostPermissions(HostPermissions permissions);
    void kickPeer(int targetClientId);
    void setEditor(LevelEditorLayer* editor);
    void clearEditor(LevelEditorLayer* editor);
    LevelEditorLayer* editor() const { return m_editor; }
    GJGameLevel* hostLevel() const { return m_hostLevel.data(); }

    // non-owning overlay for the current editor scene.
    void setOverlay(CollabEditorOverlay* overlay);
    void clearOverlay(CollabEditorOverlay* overlay);

    void sendCreatedObject(GameObject* object);
    void sendCreatedObjects(cocos2d::CCArray* objects);
    void sendUpdatedObject(GameObject* object);
    void sendUpdatedObjects(cocos2d::CCArray* objects);
    // full saves feed digests; remote transforms apply in place to avoid flicker.
    void sendMovedObject(GameObject* object);
    void sendMovedObjects(cocos2d::CCArray* objects);
    void sendRotatedObject(GameObject* object);
    void sendRotatedObjects(cocos2d::CCArray* objects);
    void sendScaledObject(GameObject* object);
    void sendScaledObjects(cocos2d::CCArray* objects);
    void sendFlippedObject(GameObject* object);
    void sendFlippedObjects(cocos2d::CCArray* objects);
    void sendDeletedObject(GameObject* object);
    void reconcileObjects(cocos2d::CCArray* objects);
    void requestFastSweep();

    void sendSelection(cocos2d::CCArray* selected);
    std::unordered_map<int, PeerSelection> const& peerSelections() const { return m_peerSelections; }

    void sendCameraPresence();
    std::unordered_map<int, PeerCamera> const& peerCameras() const { return m_peerCameras; }
    std::unordered_map<int, PeerWorkZone> const& peerWorkZones() const { return m_peerWorkZones; }
    std::vector<PeerPing> const& peerPings() const { return m_peerPings; }

    void sendWorkZone();
    void sendPing(float x, float y);
    void jumpToPosition(float x, float y);
    void jumpToPeer(int clientId);
    void followPeer(int clientId);
    std::string cycleFollowPeer();
    void clearFollow();
    int followClientId() const { return m_followClientId; }
    // called by the overlay every rendered frame; does not send network data.
    void updateFollow(float dt);
    struct HeatSample { float x = 0.f; float y = 0.f; float intensity = 0.f; };
    std::vector<HeatSample> heatmapSamples(size_t maxCount = 120) const;
    void recordHeat(float x, float y, float amount = 1.f);

    void sendLevelSettings(bool force = false);
    void reconcileLevelMeta();
    void manualResync();

    bool canEditObjectLayer(GameObject* object) const;
    int currentLayer() const;
    int layerOwner(int layer) const;
    void releaseLayers(int layer = -1);
    std::unordered_map<int, int> const& layerOwners() const { return m_layerOwners; }
    bool isRecovering() const { return m_recovering; }

    bool presenceVisible() const { return m_presenceVisible; }
    void setPresenceVisible(bool visible);

    using InviteCb = std::function<void(bool ok, bool online, std::string const& message)>;
    void inviteUser(int accountId, InviteCb cb = {});

    void sendChat(std::string const& text);
    std::vector<ChatMessage> recentChat(size_t maxCount = 40) const;
    uint64_t chatRevision() const { return m_chatRevision; }
    int unreadChatCount() const { return m_unreadChat; }
    void markChatRead();
    void setChatOpen(bool open);
    void sendTyping(bool typing);
    std::vector<std::string> typingPeers() const;

    void sendVoiceFrame(uint32_t seq, std::string const& b64);

    void tick(float dt = 0.05f);

    bool clientCanOpenSong() const;
    bool clientCanOpenOptions() const;
    bool clientCanOpenLevelSettings() const;
    bool clientCanEditColors() const;

private:
    // transform payload shared by outgoing ops and incoming applies.
    struct TransformFields {
        float x = 0.f;
        float y = 0.f;
        bool hasPos = false;
        float rot = 0.f;
        bool hasRot = false;
        float scaleX = 1.f;
        float scaleY = 1.f;
        bool hasScale = false;
        bool flipX = false;
        bool flipY = false;
        bool hasFlip = false;
    };

    struct OutOp : TransformFields {
        std::string kind;
        std::string gid;
        uint32_t version = 0;
        std::string save;
    };

    struct ApplyObj : TransformFields {
        std::string kind = "add";
        std::string gid;
        std::string save;
        uint32_t version = 0;
        int origin = 0;
        std::string by;
    };

    struct DeferredEdit {
        geode::Ref<GameObject> object;
        LocalEditKind kind = LocalEditKind::Full;
        bool fromReconcile = false;
    };

    struct TrackedObject {
        geode::Ref<GameObject> object;
        uint32_t version = 0;
        int origin = 0;
        uint64_t wireHash = 0;
        uint64_t localSaveHash = 0;
        bool hasLocalSaveHash = false;
        uint64_t sweepGen = 0;
    };

    CollabManager();
    ~CollabManager();

    void setStatus(std::string message, StatusKind kind = StatusKind::Info);
    void onState(ConnState state, std::string const& message);
    void onMessage(matjson::Value const& msg);
    void handleMessage(matjson::Value const& msg);
    void queueRemote(ApplyObj op);
    void handlePeerList(matjson::Value const& peersJson);
    void pushChatMessage(ChatMessage msg);

    void teardownAndNotify(std::string const& text);
    bool tryRecoverSession();
    void discardJoinerLevel();

    void enqueueOp(OutOp op);
    void enqueueOp(std::string kind, std::string const& gid, uint32_t version, std::string save,
                   float x = 0.f, float y = 0.f, bool hasPos = false);
    void flushSelectionIfNeeded();
    void pollLocalSelection();
    void handlePeerSelection(matjson::Value const& msg);
    void clearPeerSelection(int clientId);
    void flushCameraIfNeeded();
    void handlePeerCamera(matjson::Value const& msg);
    void clearPeerCamera(int clientId);
    void flushWorkZoneIfNeeded();
    void handlePeerWorkZone(matjson::Value const& msg);
    void clearPeerWorkZone(int clientId);
    void handlePeerPing(matjson::Value const& msg);
    void tickHeatmap(float dt);
    void tickPings(float dt);
    void handleLayerOwners(matjson::Value const& msg);
    void claimObjectLayer(GameObject* object);
    void handleLevelSettings(matjson::Value const& msg);
    std::string captureLevelMetaSignature() const;
    matjson::Value buildLevelMetaPayload() const;
    void applyLevelSettingsSave(std::string const& save);
    void applyColorsSave(std::string const& save);
    void applySongMeta(matjson::Value const& msg);
    void flushOutgoing();
    void pumpOutbox();
    void sendInflightChunk();
    // acknowledge the in-flight chunk and retry failures in order.
    void onOpsAck(bool ok, int status);
    void handleDigest(matjson::Value const& msg);
    void startBucketReconcile();
    void onReconcileBucketsResult(bool ok, int status, matjson::Value const& body, uint64_t epoch);
    void sweepEditor();
    void queueObjectEdit(GameObject* object, LocalEditKind kind, bool fromReconcile = false);
    void drainDeferredLocalEdits();
    void sendObjectState(GameObject* object, LocalEditKind kind, bool fromReconcile = false);
    void supersedePendingLocal(std::string const& gid, uint64_t remoteKey);

    void openJoinerEditor();
    void openHostEditor();

    void resetEditorState();
    void wipeEditorObjects();
    void beginResync();

    size_t seedFromEditor();
    void flushSeedChunk(bool finalChunk);
    void onSeedAck(bool ok, int status, int accepted, int roomTotal, bool wasFinal, uint64_t epoch);
    void applyRemoteAdd(ApplyObj const& op);
    void applyRemoteAddBatch(std::vector<ApplyObj> const& batch);
    void applyRemoteUpdate(ApplyObj const& op);
    void applyRemoteMove(ApplyObj const& op);
    void applyRemoteTransform(ApplyObj const& op);
    void applyRemoteDelete(ApplyObj const& op);
    void notifyOverlayEdit(ApplyObj const& op, GameObject* object);
    static void fillApplyTransform(TransformFields& op, matjson::Value const& item);
    static void writeOutTransform(matjson::Value& obj, TransformFields const& op);

    GameObject* findTrackedObject(std::string const& gid) const;
    // remote removals must also drop gd undo/redo entries that still point at the object.
    void forgetUndoRefs(GameObject* object);
    void flushUndoPurge();
    std::string saveObject(GameObject* object) const;
    void mapObject(std::string const& gid, GameObject* object, uint32_t version, int origin,
                   uint64_t wireHash, uint64_t localSaveHash, bool hasLocalSaveHash);
    void unmapGid(std::string const& gid, uint64_t tombstoneKey = 0);
    void updateObjectSyncMeta(std::string const& gid, uint32_t version, int origin,
                            uint64_t wireHash, uint64_t localSaveHash, bool hasLocalSaveHash);
    uint64_t knownLwwKey(std::string const& gid) const;
    uint32_t knownVersion(std::string const& gid) const;
    std::string makeLocalGid();
    bool shouldEmit() const;

    CollabNetClient m_net;

    ConnState m_state = ConnState::Disconnected;
    StatusKind m_statusKind = StatusKind::Idle;
    std::string m_status = "Collab apagado";
    std::string m_roomCode;
    std::string m_username;
    int m_clientId = 0;
    bool m_isHost = false;
    uint64_t m_serverSeq = 0;
    RoomStats m_stats;
    float m_rttTimer = 0.f;
    bool m_rttInFlight = false;

    std::unordered_map<int, PeerInfo> m_peers;

    LevelEditorLayer* m_editor = nullptr;
    CollabEditorOverlay* m_overlay = nullptr;
    bool m_applyingRemote = false;

    HostPermissions m_permissions;

    // gid mapping keeps remote lookups alive and o(1) inside one unified table.
    std::unordered_map<int, std::string> m_uidToGid;
    std::unordered_map<std::string, TrackedObject> m_objects;
    std::unordered_map<std::string, uint64_t> m_tombstones;
    std::deque<std::string> m_tombstoneOrder;
    uint64_t m_localSeq = 1;

    // bulk hooks stage refs; saves are generated within the frame budget.
    std::deque<geode::Ref<GameObject>> m_deferredCreates;
    std::deque<int> m_deferredEditOrder;
    std::unordered_map<int, DeferredEdit> m_deferredEdits;
    // objects removed by remote ops; flushed from undo/redo before input runs.
    std::vector<geode::Ref<GameObject>> m_undoPurge;

    std::vector<OutOp> m_pendingOps;
    std::unordered_map<std::string, size_t> m_pendingIndexByGid;
    // throttle updates; structural edits flush on the next tick.
    float m_sinceFlush = 0.f;
    bool m_pendingStructural = false;

    // ordered acknowledged outbox with token-bucket pacing.
    std::deque<OutOp> m_outbox;
    uint64_t m_outboxBaseIdx = 0;
    std::unordered_map<std::string, uint64_t> m_outboxByGid;
    std::vector<OutOp> m_inflight;
    // invalidates stale callbacks after a reset.
    uint64_t m_sendEpoch = 0;
    float m_retryTimer = 0.f;
    int m_sendFailures = 0;
    float m_opTokens = kDefaultOpsPerSecond;
    float m_opsPerSec = kDefaultOpsPerSecond;
    size_t m_maxOpsPerRequest = kDefaultOpsPerRequest;
    size_t m_syncTotal = 0;

    // local gid/version/save digest for periodic server comparison.
    std::array<uint64_t, kSyncBuckets> m_bucketHash{};
    std::array<size_t, kSyncBuckets> m_bucketCount{};
    uint64_t m_wireDigest = 0;
    int m_digestStrikes = 0;
    float m_digestCooldown = 0.f;
    bool m_reconcileInFlight = false;
    uint64_t m_reconcileEpoch = 0;

    // rotating cursors keep large updates within the frame budget.
    size_t m_reconcileCursor = 0;
    int m_sweepTicks = 0;
    int m_fastSweepPasses = 0;
    size_t m_sweepObjectCursor = 0;
    uint64_t m_sweepGen = 0;
    size_t m_sweepBucketCursor = 0;

    // ordered remote queue, drained once the editor exists.
    std::deque<ApplyObj> m_applyQueue;
    uint64_t m_applyBaseIdx = 0;
    std::unordered_map<std::string, uint64_t> m_queuedRemoteByGid;
    size_t m_snapshotReceived = 0;
    bool m_snapshotComplete = false;
    bool m_seeded = false;

    // host snapshot seed, serialized in slices with pipelined upload + chunk retry.
    bool m_seeding = false;
    size_t m_seedCursor = 0;
    size_t m_seedTotal = 0;
    size_t m_seedUploaded = 0;
    matjson::Value m_seedChunk = matjson::Value::array();
    size_t m_seedChunkBytes = 0;
    bool m_seedInflight = false;
    bool m_seedSerializeDone = false;
    matjson::Value m_inflightSeedObjects = matjson::Value::array();
    bool m_inflightSeedFinal = false;
    int m_seedRetries = 0;
    float m_seedRetryTimer = 0.f;
    uint64_t m_seedEpoch = 0;

    int m_reconcileTicks = 0;

    std::deque<ChatMessage> m_chat;
    uint64_t m_chatRevision = 0;
    int m_unreadChat = 0;
    bool m_chatOpen = false;
    bool m_presenceVisible = true;
    struct TypingPeer {
        std::string name;
        float age = 0.f;
    };
    std::unordered_map<int, TypingPeer> m_typingPeers;
    bool m_localTyping = false;
    float m_localTypingTimer = 0.f;

    bool m_joinerEditorOpened = false;
    geode::Ref<GJGameLevel> m_joinerLevel;
    geode::Ref<GJGameLevel> m_hostLevel;
    bool m_needsResyncOnEntry = false;

    bool m_recovering = false;
    int m_recoverAttempts = 0;
    std::chrono::steady_clock::time_point m_lastRecoverAt{};

    std::unordered_map<int, PeerSelection> m_peerSelections;
    matjson::Value m_pendingSelectionJson;
    bool m_selectionDirty = false;
    float m_sinceSelectionFlush = 0.f;
    uint64_t m_selectionFingerprint = 0;
    int m_selectionPollTicks = 0;
    std::vector<geode::Ref<GameObject>> m_lastSelectedObjects;

    std::unordered_map<int, PeerCamera> m_peerCameras;
    matjson::Value m_pendingCameraJson;
    bool m_cameraDirty = false;
    float m_sinceCameraFlush = 0.f;
    float m_lastCamX = 0.f;
    float m_lastCamY = 0.f;
    float m_lastCamZoom = 0.f;
    float m_lastCursorX = 0.f;
    float m_lastCursorY = 0.f;
    bool m_lastCursorVisible = false;
    int m_lastCamLayer = -999;
    bool m_lastCamPlaytesting = false;

    std::unordered_map<int, PeerWorkZone> m_peerWorkZones;
    matjson::Value m_pendingWorkZoneJson;
    bool m_workZoneDirty = false;
    float m_sinceWorkZoneFlush = 0.f;
    float m_lastZoneX = 0.f, m_lastZoneY = 0.f, m_lastZoneW = 0.f, m_lastZoneH = 0.f;
    std::vector<PeerPing> m_peerPings;
    int m_followClientId = 0;
    struct HeatCell {
        int gx = 0;
        int gy = 0;
        float heat = 0.f;
    };
    std::vector<HeatCell> m_heatCells;

    std::unordered_map<int, int> m_layerOwners;

    std::string m_lastMetaSig;
    int m_metaReconcileTicks = 0;
    matjson::Value m_pendingLevelMeta;
    bool m_hasPendingLevelMeta = false;

    bool m_wasPlaytesting = false;
};

}
