#include "../../utils/FilesystemPath.hpp"
#include "../../utils/Base64.hpp"
#include "CollabManager.hpp"

#include "CollabOverlay.hpp"
#include "CollabPopups.hpp"
#include "CollabSmoothing.hpp"
#include "CollabVoice.hpp"

#include "../cursor/services/CursorManager.hpp"
#include "../achievements/services/AchievementService.hpp"
#include "../../utils/AccountVerifier.hpp"
#include "../../utils/Localization.hpp"

#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/GameObjectCopy.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/EditorUI.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/LevelSettingsObject.hpp>
#include <Geode/binding/GJEffectManager.hpp>
#include <Geode/binding/UndoObject.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/ui/PopupManager.hpp>

#include "../editor-suite/EditorHelpers.hpp"
#include "../editor-suite/EditorModule.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <unordered_set>

using namespace geode::prelude;

namespace paimon::collab {

namespace {

using paimon::loc::tx;

constexpr size_t kRemoteApplyMaxPerTick = 1000;
constexpr auto kRemoteApplyBudget = std::chrono::milliseconds(4);
constexpr size_t kRemoteAddBatchSize = 32;
constexpr size_t kSeedMaxPerTick = 2048;
constexpr auto kSeedBudget = std::chrono::milliseconds(4);
constexpr size_t kSeedChunkMaxObjects = 800;
constexpr size_t kSeedChunkMaxBytes = 1'200'000;
constexpr int kSeedChunkMaxRetries = 4;
constexpr auto kLocalEditBudget = std::chrono::milliseconds(3);
constexpr size_t kMaxTombstones = 100000;

constexpr float kTickInterval = 0.05f;

constexpr float kUpdateFlushInterval = 0.06f;

constexpr int kReconcileEveryTicks = 20;
constexpr size_t kReconcileMaxObjects = 400;

constexpr int kSweepEveryTicks = 20;
constexpr size_t kSweepMaxAddsPerPass = 1500;
constexpr size_t kSweepMaxChecksPerPass = 2500;
constexpr auto kSweepBudget = std::chrono::milliseconds(2);

constexpr size_t kChatLogCap = 120;

constexpr float kSelectionFlushInterval = 0.08f;
constexpr float kPeerSelectionMaxAge = 8.f;
constexpr size_t kMaxSelectionRects = 64;

// receive-side caps: peers are untrusted, so an oversized message from a
// broken or hostile host must not stall the editor. all are generous vs what
// our own sender ever produces (seed chunks: 800 objects; selections: 64).
constexpr size_t kMaxSaveBytes = 256 * 1024;
constexpr size_t kMaxOpsPerBatch = 4096;
constexpr size_t kMaxChatText = 2000;
constexpr size_t kMaxChatName = 64;

constexpr float kCameraFlushInterval = 0.08f;
constexpr float kPeerCameraMaxAge = 6.f;
constexpr float kCameraMoveEpsilon = 4.f;
constexpr float kCameraZoomEpsilon = 0.015f;
constexpr float kCursorMoveEpsilon = 2.f;
constexpr float kFollowSmoothingHalfLife = 0.055f;
constexpr float kFollowSettleDistancePx = 0.1f;

constexpr float kRttProbeInterval = 5.f;
constexpr float kTypingExpireSec = 4.f;

constexpr float kWorkZoneFlushInterval = 0.75f;
constexpr float kPeerWorkZoneMaxAge = 8.f;
constexpr float kWorkZoneMoveEpsilon = 18.f;

constexpr float kHeatCellSize = 90.f;
constexpr float kHeatDecayPerSec = 0.7f;
constexpr float kHeatGain = 1.15f;
constexpr float kMaxCellHeat = 3.f;
constexpr size_t kMaxHeatCells = 400;

constexpr int kMetaReconcileEveryTicks = 40;

bool isCheapEditKind(std::string const& kind) {
    return kind == "move" || kind == "rotate" || kind == "scale" || kind == "flip";
}

uint64_t remoteOrderKey(uint32_t version, int origin) {
    return lwwOrderKey(version, origin);
}

LocalEditKind mergeEditKind(LocalEditKind a, LocalEditKind b) {
    if (a == LocalEditKind::Full || b == LocalEditKind::Full) return LocalEditKind::Full;
    if (a == b) return a;
    return LocalEditKind::Full;
}

char const* kindName(LocalEditKind kind) {
    switch (kind) {
        case LocalEditKind::Move: return "move";
        case LocalEditKind::Rotate: return "rotate";
        case LocalEditKind::Scale: return "scale";
        case LocalEditKind::Flip: return "flip";
        default: return "update";
    }
}

cocos2d::CCRect objectWorldRect(GameObject* object) {
    if (!object) return {};
    auto pos = object->getPosition();
    auto size = object->getContentSize();
    float sx = std::abs(object->getScaleX());
    float sy = std::abs(object->getScaleY());
    float w = std::max(4.f, size.width * sx);
    float h = std::max(4.f, size.height * sy);
    return cocos2d::CCRect{pos.x - w * 0.5f, pos.y - h * 0.5f, w, h};
}

// gd undo entries keep raw refs: one copy, an object array, or transform copies.
bool undoEntryTouches(UndoObject* undo, std::unordered_set<cocos2d::CCObject*> const& gone) {
    if (auto* copy = undo->m_objectCopy; copy && copy->m_object && gone.count(copy->m_object)) return true;
    if (!undo->m_objects) return false;
    bool const copies = undo->m_command == UndoCommand::Transform;
    for (auto* item : CCArrayExt<cocos2d::CCObject*>(undo->m_objects)) {
        if (!item) continue;
        if (gone.count(item)) return true;
        if (copies) {
            auto* target = static_cast<GameObjectCopy*>(item)->m_object;
            if (target && gone.count(target)) return true;
        }
    }
    return false;
}

// m_redo chains compound steps (undo side: to the entry above, redo side: below);
// the neighbor chained into a dropped entry keeps the link only if that entry chained on.
size_t purgeUndoStack(cocos2d::CCArray* stack, std::unordered_set<cocos2d::CCObject*> const& gone, bool undoSide) {
    if (!stack) return 0;
    size_t removed = 0;
    for (unsigned int i = stack->count(); i-- > 0;) {
        auto* undo = typeinfo_cast<UndoObject*>(stack->objectAtIndex(i));
        if (!undo || !undoEntryTouches(undo, gone)) continue;
        bool const hasLink = undoSide ? i > 0 : i + 1 < stack->count();
        if (hasLink) {
            auto* link = typeinfo_cast<UndoObject*>(stack->objectAtIndex(undoSide ? i - 1 : i + 1));
            if (link) link->m_redo = link->m_redo && undo->m_redo;
        }
        stack->removeObjectAtIndex(i, true);
        ++removed;
    }
    return removed;
}

std::string normalizeBaseUrl(std::string base) {
    geode::utils::string::trimIP(base);
    while (!base.empty() && base.back() == '/') base.pop_back();
    if (!base.starts_with("http://") && !base.starts_with("https://")) {
        base = "https://" + base;
    }
    return base;
}

void addLocalCursorAppearance(PeerAppearance& appearance) {
    if (!paimon::editor::featureEnabled("collab-custom-cursors")) return;

    auto& cursor = CursorManager::get();
    auto const& config = cursor.config();
    if (!config.enabled || config.idleImage.empty()) return;

    auto path = cursor.galleryDir() / config.idleImage;
    std::error_code ec;
    auto fileSize = std::filesystem::file_size(path, ec);
    if (ec || fileSize == 0 || fileSize > kMaxCursorAssetBytes) return;

    auto data = geode::utils::file::readBinary(paimon::paths::toSdkPath(path));
    if (!data || data.unwrap().empty() || data.unwrap().size() > kMaxCursorAssetBytes) return;

    appearance.cursorData = paimon::base64Encode(data.unwrap());
    appearance.cursorScale = std::clamp(config.scale, CURSOR_SCALE_MIN, CURSOR_SCALE_MAX);
    appearance.cursorOpacity = std::clamp(config.opacity, 0, 255);
    appearance.hasCustomCursor = true;
}

PeerAppearance localPeerAppearance() {
    PeerAppearance appearance;
    appearance.accountID = AccountVerifier::get().getAccountID();

    auto* gm = GameManager::get();
    if (gm) {
        IconType iconType = gm->m_playerIconType;
        int iconID = gm->activeIconForType(iconType);
        if (iconID <= 0) {
            iconType = IconType::Cube;
            iconID = gm->m_playerFrame;
        }

        appearance.iconID = std::max(1, iconID);
        appearance.iconType = static_cast<int>(iconType);
        appearance.color1 = gm->getPlayerColor();
        appearance.color2 = gm->getPlayerColor2();
        appearance.glowColor = gm->m_playerGlowColor;
        appearance.glowEnabled = gm->m_playerGlow;
        appearance.hasIcon = true;
    }

    addLocalCursorAppearance(appearance);
    return appearance;
}

}

PeerAppearance CollabManager::localAppearance() {
    return localPeerAppearance();
}

std::vector<std::string> CollabManager::recentRooms() {
    std::vector<std::string> out;
    auto* mod = Mod::get();
    if (!mod) return out;
    auto saved = mod->getSavedValue<matjson::Value>("collab-recent-rooms", matjson::Value::array());
    if (auto arr = saved.asArray()) {
        for (auto const& v : arr.unwrap()) {
            auto s = v.asString().unwrapOr("");
            if (!s.empty() && std::find(out.begin(), out.end(), s) == out.end()) {
                out.push_back(std::move(s));
                if (out.size() >= 4) break;
            }
        }
    }
    return out;
}

void CollabManager::recordRecentRoom(std::string const& code) {
    if (code.size() < 6) return;
    auto* mod = Mod::get();
    if (!mod) return;
    auto list = recentRooms();
    list.erase(std::remove(list.begin(), list.end(), code), list.end());
    list.insert(list.begin(), code);
    if (list.size() > 4) list.resize(4);
    auto arr = matjson::Value::array();
    for (auto const& item : list) arr.push(item);
    mod->setSavedValue("collab-recent-rooms", arr);
}

CollabManager& CollabManager::get() {
    // runtimelifecycle disconnects; a crt destructor would run after geode's async runtime is gone.
    static auto* instance = new CollabManager();
    return *instance;
}

CollabManager::CollabManager() {
    listenForSettingChanges<bool>("collab-enabled", +[](bool enabled) {
        if (!enabled) CollabManager::get().disconnect();
    });
}

CollabManager::~CollabManager() {
    disconnect();
}

void CollabManager::connect(std::string const& roomCode, std::string const& username, ConnectMode mode, GJGameLevel* hostLevel) {
    if (mode == ConnectMode::Join && m_isHost && m_state == ConnState::Connected && m_roomCode == roomCode) {
        log::info("[Collab] already hosting room={}, reopening host editor instead of self-join", roomCode);
        setStatus(tx("Ya eres el host de esta sala. Volviendo a tu editor...",
                     "You are already the host of this room. Returning to your editor..."));
        openHostEditor();
        return;
    }

    disconnect();

    m_hostLevel = hostLevel;
    m_roomCode = roomCode;
    m_username = username.empty() ? "editor" : username;
    m_clientId = 0;
    m_isHost = false;
    m_serverSeq = 0;
    m_localSeq = 1;
    m_applyingRemote = false;
    m_permissions = {};
    m_peers.clear();
    m_chat.clear();
    ++m_chatRevision;
    m_unreadChat = 0;
    m_typingPeers.clear();
    m_localTyping = false;
    m_localTypingTimer = 0.f;
    m_stats = {};
    m_rttTimer = 0.f;
    m_rttInFlight = false;

    m_uidToGid.clear();
    m_objects.clear();
    m_tombstones.clear();
    m_tombstoneOrder.clear();
    m_deferredCreates.clear();
    m_deferredEditOrder.clear();
    m_deferredEdits.clear();
    m_pendingOps.clear();
    m_pendingIndexByGid.clear();
    m_sinceFlush = 0.f;
    m_pendingStructural = false;
    m_outbox.clear();
    m_outboxByGid.clear();
    m_inflight.clear();
    ++m_sendEpoch;
    m_retryTimer = 0.f;
    m_sendFailures = 0;
    m_opTokens = kDefaultOpsPerSecond;
    m_opsPerSec = kDefaultOpsPerSecond;
    m_maxOpsPerRequest = kDefaultOpsPerRequest;
    m_syncTotal = 0;
    m_bucketHash.fill(0);
    m_bucketCount.fill(0);
    m_wireDigest = 0;
    m_digestStrikes = 0;
    m_digestCooldown = 0.f;
    m_reconcileInFlight = false;
    ++m_reconcileEpoch;
    m_reconcileCursor = 0;
    m_sweepTicks = 0;
    m_sweepObjectCursor = 0;
    m_sweepGen = 0;
    m_sweepBucketCursor = 0;
    m_applyQueue.clear();
    m_queuedRemoteByGid.clear();
    m_snapshotReceived = 0;
    m_snapshotComplete = false;
    m_seeded = false;
    m_seeding = false;
    m_seedCursor = 0;
    m_seedTotal = 0;
    m_seedUploaded = 0;
    m_seedChunk = matjson::Value::array();
    m_seedChunkBytes = 0;
    m_seedInflight = false;
    m_seedSerializeDone = false;
    ++m_seedEpoch;
    m_reconcileTicks = 0;
    m_joinerEditorOpened = false;
    m_needsResyncOnEntry = false;
    m_recovering = false;
    m_recoverAttempts = 0;
    m_lastRecoverAt = {};
    m_peerSelections.clear();
    m_pendingSelectionJson = matjson::Value();
    m_selectionDirty = false;
    m_sinceSelectionFlush = 0.f;
    m_selectionFingerprint = 0;
    m_selectionPollTicks = 0;
    m_lastSelectedObjects.clear();
    m_peerCameras.clear();
    m_pendingCameraJson = matjson::Value();
    m_cameraDirty = false;
    m_sinceCameraFlush = 0.f;
    m_lastCamX = 0.f;
    m_lastCamY = 0.f;
    m_lastCamZoom = 0.f;
    m_lastCursorX = 0.f;
    m_lastCursorY = 0.f;
    m_lastCursorVisible = false;
    m_lastCamLayer = -999;
    m_lastCamPlaytesting = false;
    m_peerWorkZones.clear();
    m_pendingWorkZoneJson = matjson::Value();
    m_workZoneDirty = false;
    m_sinceWorkZoneFlush = 0.f;
    m_lastZoneX = m_lastZoneY = m_lastZoneW = m_lastZoneH = 0.f;
    m_peerPings.clear();
    m_followClientId = 0;
    m_heatCells.clear();
    m_layerOwners.clear();
    m_lastMetaSig.clear();
    m_metaReconcileTicks = 0;
    m_pendingLevelMeta = matjson::Value();
    m_hasPendingLevelMeta = false;
    m_wasPlaytesting = false;

    std::string base = normalizeBaseUrl(kServerBaseUrl);

    m_net.setCallbacks(
        [this](matjson::Value const& msg) { onMessage(msg); },
        [this](ConnState st, std::string const& m) { onState(st, m); }
    );

    m_state = ConnState::Connecting;
    setStatus(tx("Conectando... (puede tardar si el servidor estaba dormido)",
                 "Connecting... (may take a moment if server was asleep)"), StatusKind::Syncing);
    log::info("[Collab] connect room={} mode={} host={}", m_roomCode,
              mode == ConnectMode::Create ? "create" : "join", m_hostLevel != nullptr);
    m_net.start(base, m_roomCode, m_username, localPeerAppearance(), mode);
}

void CollabManager::disconnect() {
    bool wasActive = m_state != ConnState::Disconnected;
    m_recovering = false;
    CollabVoice::get().stopAll();
    m_net.stop();
    m_state = ConnState::Disconnected;
    m_clientId = 0;
    m_isHost = false;
    m_peers.clear();
    m_pendingOps.clear();
    m_pendingIndexByGid.clear();
    m_pendingStructural = false;
    m_deferredCreates.clear();
    m_deferredEditOrder.clear();
    m_deferredEdits.clear();
    m_outbox.clear();
    m_outboxByGid.clear();
    m_inflight.clear();
    ++m_sendEpoch;
    m_applyQueue.clear();
    m_queuedRemoteByGid.clear();
    discardJoinerLevel();
    m_hostLevel = nullptr;
    m_stats = {};
    m_typingPeers.clear();
    m_lastSelectedObjects.clear();
    if (wasActive) {
        m_status = tx("Collab apagado", "Collab disconnected");
        m_statusKind = StatusKind::Idle;
    }
}

void CollabManager::closeRoom() {
    if (!m_isHost || m_state == ConnState::Disconnected) {
        disconnect();
        return;
    }
    CollabVoice::get().stopAll();
    m_net.closeRoom();
    m_state = ConnState::Disconnected;
    m_clientId = 0;
    m_isHost = false;
    m_peers.clear();
    m_pendingOps.clear();
    m_pendingIndexByGid.clear();
    m_pendingStructural = false;
    m_deferredCreates.clear();
    m_deferredEditOrder.clear();
    m_deferredEdits.clear();
    m_outbox.clear();
    m_outboxByGid.clear();
    m_inflight.clear();
    ++m_sendEpoch;
    m_applyQueue.clear();
    m_queuedRemoteByGid.clear();
    m_stats = {};
    m_typingPeers.clear();
    m_lastSelectedObjects.clear();
    m_status = tx("Sala cerrada", "Room closed");
    m_statusKind = StatusKind::Idle;
    log::info("[Collab] {}", m_status);
}

ConnState CollabManager::state() const { return m_state; }
bool CollabManager::connected() const { return m_state == ConnState::Connected; }
bool CollabManager::isHost() const { return m_isHost; }
bool CollabManager::isApplyingRemote() const { return m_applyingRemote; }
HostPermissions CollabManager::permissions() const { return m_permissions; }
std::string CollabManager::status() const { return m_status; }
std::string CollabManager::roomCode() const { return m_roomCode; }
int CollabManager::peerCount() const { return static_cast<int>(m_peers.size()); }

std::vector<PeerInfo> CollabManager::peers() const {
    std::vector<PeerInfo> out;
    out.reserve(m_peers.size());
    for (auto const& [id, info] : m_peers) out.push_back(info);
    std::sort(out.begin(), out.end(), [](PeerInfo const& a, PeerInfo const& b) {
        if (a.isHost != b.isHost) return a.isHost;
        return a.clientId < b.clientId;
    });
    return out;
}

std::string CollabManager::peerName(int clientId) const {
    auto it = m_peers.find(clientId);
    if (it != m_peers.end() && !it->second.username.empty()) return it->second.username;
    return fmt::format("editor #{}", clientId);
}

void CollabManager::setStatus(std::string message, StatusKind kind) {
    m_status = std::move(message);
    m_statusKind = kind;
    log::info("[Collab] {}", m_status);
}

void CollabManager::setEditor(LevelEditorLayer* editor) {
    m_editor = editor;
    m_selectionFingerprint = 0;
    m_selectionPollTicks = 0;
    if (editor && connected() && m_needsResyncOnEntry) {
        m_needsResyncOnEntry = false;
        if (m_isHost && editor->m_level) m_hostLevel = editor->m_level;
        beginResync();
    }
    if (editor && m_hasPendingLevelMeta) {
        m_hasPendingLevelMeta = false;
        handleLevelSettings(m_pendingLevelMeta);
        m_pendingLevelMeta = matjson::Value();
    }
    if (editor && connected() && m_isHost && m_snapshotComplete && !m_seeding) {
        sendLevelSettings(true);
    }
}

void CollabManager::clearEditor(LevelEditorLayer* editor) {
    if (m_editor != editor) return;
    m_editor = nullptr;
    m_overlay = nullptr;
    CollabVoice::get().stopAll();

    // hosts keep the room alive outside the editor; joiners disconnect.
    if (connected() && m_isHost) {
        resetEditorState();
        m_needsResyncOnEntry = true;
        setStatus(fmt::format(fmt::runtime(tx("Sala '{}' activa (fuera del editor)",
                                              "Room '{}' active (outside editor)")), m_roomCode));
    } else {
        disconnect();
    }
}

void CollabManager::setOverlay(CollabEditorOverlay* overlay) {
    m_overlay = overlay;
}

void CollabManager::clearOverlay(CollabEditorOverlay* overlay) {
    if (m_overlay == overlay) m_overlay = nullptr;
}

bool CollabManager::shouldEmit() const {
    return m_state == ConnState::Connected && m_clientId > 0 && !m_applyingRemote && m_editor && canEditObjects();
}

bool CollabManager::isViewOnly() const {
    return connected() && !m_isHost && m_permissions.viewOnly;
}

bool CollabManager::canEditObjects() const {
    if (!connected() || m_isHost) return true;
    return !m_permissions.viewOnly;
}

std::string CollabManager::makeLocalGid() {
    return fmt::format("{}:{}", m_clientId, m_localSeq++);
}

void CollabManager::mapObject(std::string const& gid, GameObject* object, uint32_t version, int origin,
                              uint64_t wireHash, uint64_t localSaveHash, bool hasLocalSaveHash) {
    if (!object || gid.empty()) return;

    int uid = object->m_uniqueID;
    if (auto oldUidIt = m_uidToGid.find(uid); oldUidIt != m_uidToGid.end() && oldUidIt->second != gid) {
        unmapGid(oldUidIt->second);
    }

    size_t bucket = syncBucketIndex(gid);
    auto [it, inserted] = m_objects.try_emplace(gid);
    if (!inserted) {
        if (it->second.object && it->second.object.data() != object) {
            int prevUid = it->second.object->m_uniqueID;
            if (auto uIt = m_uidToGid.find(prevUid); uIt != m_uidToGid.end() && uIt->second == gid) {
                m_uidToGid.erase(uIt);
            }
        }
        m_wireDigest ^= it->second.wireHash;
        m_bucketHash[bucket] ^= it->second.wireHash;
    } else {
        ++m_bucketCount[bucket];
    }

    it->second.object = object;
    it->second.version = version;
    it->second.origin = origin;
    it->second.wireHash = wireHash;
    it->second.localSaveHash = localSaveHash;
    it->second.hasLocalSaveHash = hasLocalSaveHash;
    it->second.sweepGen = m_sweepGen;

    m_wireDigest ^= wireHash;
    m_bucketHash[bucket] ^= wireHash;
    m_uidToGid[uid] = gid;
    m_tombstones.erase(gid);
}

void CollabManager::updateObjectSyncMeta(std::string const& gid, uint32_t version, int origin,
                                         uint64_t wireHash, uint64_t localSaveHash, bool hasLocalSaveHash) {
    auto it = m_objects.find(gid);
    if (it == m_objects.end()) return;
    size_t bucket = syncBucketIndex(gid);
    m_wireDigest ^= it->second.wireHash;
    m_bucketHash[bucket] ^= it->second.wireHash;

    it->second.version = version;
    it->second.origin = origin;
    it->second.wireHash = wireHash;
    it->second.localSaveHash = localSaveHash;
    it->second.hasLocalSaveHash = hasLocalSaveHash;
    it->second.sweepGen = m_sweepGen;

    m_wireDigest ^= wireHash;
    m_bucketHash[bucket] ^= wireHash;
}

void CollabManager::unmapGid(std::string const& gid, uint64_t tombstoneKey) {
    auto it = m_objects.find(gid);
    if (it != m_objects.end()) {
        if (it->second.object) {
            int uid = it->second.object->m_uniqueID;
            if (auto uIt = m_uidToGid.find(uid); uIt != m_uidToGid.end() && uIt->second == gid) {
                m_uidToGid.erase(uIt);
            }
        }
        size_t bucket = syncBucketIndex(gid);
        m_wireDigest ^= it->second.wireHash;
        m_bucketHash[bucket] ^= it->second.wireHash;
        if (m_bucketCount[bucket] > 0) --m_bucketCount[bucket];
        m_objects.erase(it);
    }
    if (tombstoneKey > 0) {
        auto [tIt, inserted] = m_tombstones.try_emplace(gid, tombstoneKey);
        if (!inserted) {
            tIt->second = std::max(tIt->second, tombstoneKey);
        } else {
            m_tombstoneOrder.push_back(gid);
            while (m_tombstoneOrder.size() > kMaxTombstones) {
                m_tombstones.erase(m_tombstoneOrder.front());
                m_tombstoneOrder.pop_front();
            }
        }
    }
}

uint64_t CollabManager::knownLwwKey(std::string const& gid) const {
    if (auto it = m_objects.find(gid); it != m_objects.end()) {
        return lwwOrderKey(it->second.version, it->second.origin);
    }
    if (auto tIt = m_tombstones.find(gid); tIt != m_tombstones.end()) {
        return tIt->second;
    }
    return 0;
}

uint32_t CollabManager::knownVersion(std::string const& gid) const {
    if (auto it = m_objects.find(gid); it != m_objects.end()) {
        return it->second.version;
    }
    if (auto tIt = m_tombstones.find(gid); tIt != m_tombstones.end()) {
        return static_cast<uint32_t>(tIt->second >> 32);
    }
    return 0;
}

std::string CollabManager::saveObject(GameObject* object) const {
    if (!m_editor || !object) return {};
    return std::string(object->getSaveString(m_editor));
}

GameObject* CollabManager::findTrackedObject(std::string const& gid) const {
    auto it = m_objects.find(gid);
    return it != m_objects.end() ? it->second.object.data() : nullptr;
}

void CollabManager::forgetUndoRefs(GameObject* object) {
    if (!object || !m_editor) return;
    auto* undo = m_editor->m_undoObjects;
    auto* redo = m_editor->m_redoObjects;
    if ((!undo || undo->count() == 0) && (!redo || redo->count() == 0)) return;
    m_undoPurge.emplace_back(object);
}

void CollabManager::flushUndoPurge() {
    if (m_undoPurge.empty()) return;
    // refs keep the removed objects alive until here, so no pointer gets reused.
    std::unordered_set<CCObject*> gone;
    gone.reserve(m_undoPurge.size());
    for (auto const& ref : m_undoPurge) {
        if (ref) gone.insert(ref.data());
    }
    if (m_editor && !gone.empty()) {
        size_t removed = purgeUndoStack(m_editor->m_undoObjects, gone, true);
        removed += purgeUndoStack(m_editor->m_redoObjects, gone, false);
        if (removed > 0) {
            log::info("[Collab] undo/redo: {} paso(s) descartados por cambios remotos", removed);
            if (m_editor->m_editorUI) m_editor->m_editorUI->updateButtons();
        }
    }
    m_undoPurge.clear();
}

}

namespace paimon::collab {

void CollabManager::onState(ConnState st, std::string const& message) {
    m_state = st;
    if (st != ConnState::Connected) {
        CollabVoice::get().stopAll();
    }
    StatusKind kind = st == ConnState::Connecting ? StatusKind::Syncing
                    : st == ConnState::Disconnected ? StatusKind::Idle
                    : StatusKind::Info;
    setStatus(message, kind);

    if (st == ConnState::Disconnected) {
        m_clientId = 0;
        m_isHost = false;
    } else if (st == ConnState::Connected) {
        paimon::achievements::AchievementService::get().claimEventAchievement(
            "collab_editor_session", "session_connected", m_isHost ? "host" : "guest", false
        );
    }
}

void CollabManager::onMessage(matjson::Value const& msg) {
    handleMessage(msg);
}

void CollabManager::tick(float dt) {
    if (!std::isfinite(dt) || dt <= 0.f) dt = kTickInterval;
    dt = std::clamp(dt, 0.001f, 0.25f);

    m_opTokens = std::min(m_opTokens + m_opsPerSec * dt,
                          std::max(m_opsPerSec, static_cast<float>(m_maxOpsPerRequest)));
    if (m_digestCooldown > 0.f) m_digestCooldown -= dt;

    for (auto it = m_typingPeers.begin(); it != m_typingPeers.end();) {
        it->second.age += dt;
        if (it->second.age >= kTypingExpireSec) it = m_typingPeers.erase(it);
        else ++it;
    }
    if (m_localTyping) {
        m_localTypingTimer -= dt;
        if (m_localTypingTimer <= 0.f) sendTyping(false);
    }

    if (connected() && m_net.isOpen() && !m_rttInFlight) {
        m_rttTimer += dt;
        if (m_rttTimer >= kRttProbeInterval) {
            m_rttTimer = 0.f;
            m_rttInFlight = true;
            uint64_t epoch = m_sendEpoch;
            m_net.measureRtt([this, epoch](bool ok, int rttMs, int serverObjects,
                                           size_t serverBytes, int maxObjects, size_t maxRoomBytes) {
                if (epoch != m_sendEpoch) return;
                m_rttInFlight = false;
                if (ok) {
                    m_stats.rttMs = rttMs;
                    m_stats.serverObjects = serverObjects;
                    m_stats.serverBytes = serverBytes;
                    m_stats.maxObjects = maxObjects;
                    m_stats.maxRoomBytes = maxRoomBytes;
                }
            });
        }
    }
    if (!m_inflight.empty() && m_retryTimer > 0.f) {
        m_retryTimer -= dt;
        if (m_retryTimer <= 0.f) {
            if (connected() && m_net.isOpen()) {
                log::info("[Collab] reintentando envio de {} op(s)", m_inflight.size());
                sendInflightChunk();
            } else {
                m_retryTimer = 0.5f;
            }
        }
    }

    // apply remote ops only with an editor and within the frame budget.
    if (m_editor) {
        if (m_seeding) {
            if (m_seedRetryTimer > 0.f) {
                m_seedRetryTimer -= dt;
                if (m_seedRetryTimer <= 0.f && !m_seedInflight && connected() && m_net.isOpen() &&
                    m_inflightSeedObjects.isArray() && (m_inflightSeedObjects.size() > 0 || m_inflightSeedFinal)) {
                    m_seedInflight = true;
                    uint64_t epoch = m_seedEpoch;
                    bool finalChunk = m_inflightSeedFinal;
                    m_net.sendSeed(m_inflightSeedObjects, finalChunk,
                        [this, epoch, finalChunk](bool ok, int status, int accepted, int roomTotal) {
                            onSeedAck(ok, status, accepted, roomTotal, finalChunk, epoch);
                        });
                }
            } else {
                seedFromEditor();
            }
        }
        drainDeferredLocalEdits();

        auto applyDeadline = std::chrono::steady_clock::now() + kRemoteApplyBudget;
        size_t applied = 0;
        while (!m_applyQueue.empty() && applied < kRemoteApplyMaxPerTick &&
               (applied == 0 || std::chrono::steady_clock::now() < applyDeadline)) {
            auto const& front = m_applyQueue.front();
            if (front.kind.empty()) {
                m_applyQueue.pop_front();
                ++m_applyBaseIdx;
                continue;
            }
            if (front.kind == "add" && !front.save.empty() && !m_objects.count(front.gid) &&
                lwwOrderKey(front.version, front.origin) > knownLwwKey(front.gid)) {
                std::vector<ApplyObj> batch;
                batch.reserve(kRemoteAddBatchSize);
                while (!m_applyQueue.empty() && batch.size() < kRemoteAddBatchSize &&
                       applied + batch.size() < kRemoteApplyMaxPerTick) {
                    auto const& next = m_applyQueue.front();
                    if (next.kind.empty()) {
                        m_applyQueue.pop_front();
                        ++m_applyBaseIdx;
                        continue;
                    }
                    if (next.kind != "add" || next.save.empty() || m_objects.count(next.gid) ||
                        lwwOrderKey(next.version, next.origin) <= knownLwwKey(next.gid)) {
                        break;
                    }
                    m_queuedRemoteByGid.erase(next.gid);
                    batch.push_back(std::move(m_applyQueue.front()));
                    m_applyQueue.pop_front();
                    ++m_applyBaseIdx;
                }
                if (batch.size() > 1) {
                    applyRemoteAddBatch(batch);
                    applied += batch.size();
                    continue;
                }
                if (batch.size() == 1) {
                    applyRemoteAdd(batch[0]);
                    ++applied;
                    continue;
                }
            }

            auto op = std::move(m_applyQueue.front());
            m_queuedRemoteByGid.erase(op.gid);
            m_applyQueue.pop_front();
            ++m_applyBaseIdx;
            ++applied;
            if (op.kind == "delete") {
                applyRemoteDelete(op);
            } else if (op.kind == "move") {
                applyRemoteMove(op);
            } else if (op.kind == "rotate" || op.kind == "scale" || op.kind == "flip") {
                applyRemoteTransform(op);
            } else if (op.kind == "update") {
                applyRemoteUpdate(op);
            } else {
                applyRemoteAdd(op);
            }
        }
        // gd undo/redo must not touch objects replaced or deleted above.
        flushUndoPurge();
        if (m_applyQueue.empty()) {
            m_applyBaseIdx = 0;
            m_queuedRemoteByGid.clear();
        }

        for (auto it = m_peerSelections.begin(); it != m_peerSelections.end();) {
            it->second.age += dt;
            if (it->second.age > kPeerSelectionMaxAge) {
                if (m_overlay) m_overlay->onPeerSelectionCleared(it->first);
                it = m_peerSelections.erase(it);
            } else {
                ++it;
            }
        }

        for (auto it = m_peerCameras.begin(); it != m_peerCameras.end();) {
            it->second.age += dt;
            if (it->second.age > kPeerCameraMaxAge) {
                if (m_overlay) m_overlay->onPeerCameraCleared(it->first);
                it = m_peerCameras.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = m_peerWorkZones.begin(); it != m_peerWorkZones.end();) {
            it->second.age += dt;
            if (it->second.age > kPeerWorkZoneMaxAge) {
                if (m_overlay) m_overlay->onPeerWorkZoneCleared(it->first);
                it = m_peerWorkZones.erase(it);
            } else {
                ++it;
            }
        }
        tickPings(dt);
        tickHeatmap(dt);
        // fallback if overlay creation failed; normally it updates follow mode every frame.
        if (!m_overlay) updateFollow(dt);

        bool playtesting = m_editor->m_playbackMode == PlaybackMode::Playing;

        if (connected() && !playtesting) {
            pollLocalSelection();
            sendCameraPresence();
            sendWorkZone();
        }

        if (m_wasPlaytesting && !playtesting && isViewOnly() && connected()) {
            pushChatMessage({0, "", tx("Modo solo lectura: cambios locales descartados",
                                       "View-only mode: local changes discarded")});
            setStatus(tx("Solo lectura - resincronizando el nivel del host...",
                         "View-only - resyncing host level..."), StatusKind::Syncing);
            beginResync();
        }
        m_wasPlaytesting = playtesting;

        if (connected() && !playtesting && ++m_reconcileTicks >= kReconcileEveryTicks) {
            m_reconcileTicks = 0;
            if (m_editor->m_editorUI) {
                auto* selected = m_editor->m_editorUI->getSelectedObjects();
                size_t total = selected ? selected->count() : 0;
                if (total > 0 && total <= kReconcileMaxObjects) {
                    reconcileObjects(selected);
                    m_reconcileCursor = 0;
                } else if (total > kReconcileMaxObjects) {
                    if (m_reconcileCursor >= total) m_reconcileCursor = 0;
                    size_t end = std::min(m_reconcileCursor + kReconcileMaxObjects, total);
                    for (size_t i = m_reconcileCursor; i < end; ++i) {
                        if (auto* o = typeinfo_cast<GameObject*>(selected->objectAtIndex(static_cast<unsigned int>(i)))) {
                            queueObjectEdit(o, LocalEditKind::Full, true);
                        }
                    }
                    m_reconcileCursor = end < total ? end : 0;
                }
            }
        }

        if (connected() && !playtesting && m_snapshotComplete && !m_seeding &&
            m_applyQueue.empty() && m_deferredCreates.empty() && m_deferredEdits.empty()) {
            bool countMismatch = m_editor->m_objects && m_editor->m_objects->count() != m_objects.size();
            if (m_fastSweepPasses > 0 || countMismatch || ++m_sweepTicks >= kSweepEveryTicks) {
                m_sweepTicks = 0;
                if (m_fastSweepPasses > 0) --m_fastSweepPasses;
                sweepEditor();
            }
        }

        if (connected() && !playtesting && m_snapshotComplete && !m_seeding &&
            ++m_metaReconcileTicks >= kMetaReconcileEveryTicks) {
            m_metaReconcileTicks = 0;
            reconcileLevelMeta();
        }
    }

    CollabVoice::get().update(dt);

    if (connected() && m_selectionDirty) {
        m_sinceSelectionFlush += dt;
        if (m_sinceSelectionFlush >= kSelectionFlushInterval) {
            flushSelectionIfNeeded();
        }
    }
    if (connected() && m_cameraDirty) {
        m_sinceCameraFlush += dt;
        if (m_sinceCameraFlush >= kCameraFlushInterval) {
            flushCameraIfNeeded();
        }
    }
    if (connected() && m_workZoneDirty) {
        m_sinceWorkZoneFlush += dt;
        if (m_sinceWorkZoneFlush >= kWorkZoneFlushInterval) {
            flushWorkZoneIfNeeded();
        }
    }

    if (connected() && !m_pendingOps.empty()) {
        m_sinceFlush += dt;
        if (m_pendingStructural || m_sinceFlush >= kUpdateFlushInterval) {
            flushOutgoing();
        }
    }

    if (connected() && m_inflight.empty() && !m_outbox.empty()) {
        pumpOutbox();
    }
}

void CollabManager::handleMessage(matjson::Value const& msg) {
    std::string t = msg.contains("t") ? msg["t"].asString().unwrapOr("") : "";
    if (t.empty()) return;

    if (t == "join_ok") {
        bool wasRecovering = m_recovering;
        m_clientId = static_cast<int>(msg["clientId"].asInt().unwrapOr(0));
        m_isHost = msg.contains("isHost") && msg["isHost"].asBool().unwrapOr(false);
        m_serverSeq = static_cast<uint64_t>(msg["seq"].asInt().unwrapOr(0));
        if (msg.contains("permissions")) m_permissions = HostPermissions::fromJson(msg["permissions"]);
        if (msg.contains("peers")) handlePeerList(msg["peers"]);
        if (msg.contains("layerOwners")) handleLayerOwners(msg["layerOwners"]);
        if (msg.contains("levelMeta") && msg["levelMeta"].isObject()) {
            handleLevelSettings(msg["levelMeta"]);
        }
        if (msg.contains("limits")) {
            auto const& lim = msg["limits"];
            auto perSec = lim["maxOpsPerSec"].asInt().unwrapOr(0);
            auto perReq = lim["maxOpsPerRequest"].asInt().unwrapOr(0);
            if (perSec > 0) m_opsPerSec = std::max(50.f, static_cast<float>(perSec) * 0.8f);
            if (perReq > 0) m_maxOpsPerRequest = std::min<size_t>(static_cast<size_t>(perReq), 2048);
            log::info("[Collab] limites del servidor: {} ops/s, {} ops/req", m_opsPerSec, m_maxOpsPerRequest);
        }
        m_snapshotReceived = 0;
        m_snapshotComplete = false;
        m_seeded = false;
        m_seeding = false;
        m_seedCursor = 0;
        m_rttTimer = kRttProbeInterval; // trigger immediate telemetry probe
        recordRecentRoom(m_roomCode);
        if (m_isHost) {
            setStatus(fmt::format(fmt::runtime(tx("En sala '{}' como host #{}",
                                                  "In room '{}' as host #{}")), m_roomCode, m_clientId), StatusKind::Info);
        } else if (m_permissions.viewOnly) {
            setStatus(fmt::format(fmt::runtime(tx("En sala '{}' en solo lectura #{}",
                                                  "In room '{}' as view-only #{}")), m_roomCode, m_clientId), StatusKind::Warning);
        } else {
            setStatus(fmt::format(fmt::runtime(tx("En sala '{}' como editor #{}",
                                                  "In room '{}' as editor #{}")), m_roomCode, m_clientId), StatusKind::Info);
        }
        if (m_recovering) {
            m_recovering = false;
            m_recoverAttempts = 0;
            pushChatMessage({0, "", tx("Conexion restablecida", "Connection restored")});
        } else {
            pushChatMessage({0, "", fmt::format(fmt::runtime(tx("Conectado a la sala {}", "Connected to room {}")), m_roomCode)});
            if (!m_isHost && m_permissions.viewOnly) {
                pushChatMessage({0, "", tx("Sala en solo lectura: tus edits no se comparten",
                                           "Room is view-only: your edits are not shared")});
            }
            if (!m_isHost && m_permissions.strictLayers) {
                pushChatMessage({0, "", tx("Layers exclusivas: cada editor reclama la layer al editar",
                                           "Exclusive layers: each editor claims a layer when editing")});
            }
        }
        m_recoverAttempts = 0;

        if (m_isHost) {
            m_seeded = true;
            m_seeding = true;
            m_seedCursor = 0;
            m_seedTotal = 0;
            m_seedUploaded = 0;
            m_seedChunk = matjson::Value::array();
            m_seedChunkBytes = 0;
            m_seedInflight = false;
            m_seedSerializeDone = false;
            m_inflightSeedObjects = matjson::Value::array();
            m_inflightSeedFinal = false;
            m_seedRetries = 0;
            m_seedRetryTimer = 0.f;
            ++m_seedEpoch;
            m_snapshotComplete = true;
            log::info("[Collab] join_ok -> host path (recovered={})", wasRecovering);
            if (!wasRecovering) openHostEditor();
        } else {
            log::info("[Collab] join_ok -> joiner path (recovered={})", wasRecovering);
            if (!wasRecovering) openJoinerEditor();
        }
        return;
    }

    if (t == "snapshot") {
        int idx = static_cast<int>(msg["chunkIndex"].asInt().unwrapOr(0));
        int cnt = static_cast<int>(msg["chunkCount"].asInt().unwrapOr(1));
        if (msg.contains("objects")) {
            if (auto arr = msg["objects"].asArray()) {
                size_t accepted = 0;
                for (auto const& item : arr.unwrap()) {
                    if (!item.isObject()) continue;
                    if (++accepted > kSeedChunkMaxObjects) break;
                    ApplyObj op;
                    op.kind = "add";
                    op.gid = item["gid"].asString().unwrapOr("");
                    op.save = item["save"].asString().unwrapOr("");
                    op.version = static_cast<uint32_t>(item["version"].asInt().unwrapOr(0));
                    op.origin = static_cast<int>(item["editor"].asInt().unwrapOr(0));
                    queueRemote(std::move(op));
                    ++m_snapshotReceived;
                    ++m_stats.opsRecv;
                }
            }
        }
        if (idx >= cnt - 1) {
            m_snapshotComplete = true;
            if (!m_isHost && m_snapshotReceived > 0) {
                setStatus(fmt::format(fmt::runtime(tx("Nivel recibido: {} objetos", "Level received: {} objects")), m_snapshotReceived), StatusKind::Info);
            }
            if (m_isHost && m_snapshotReceived == 0 && !m_seeded) {
                m_seeded = true;
                m_seeding = true;
                m_seedCursor = 0;
            }
        }
        return;
    }

    if (t == "op_batch") {
        m_serverSeq = static_cast<uint64_t>(msg["seq"].asInt().unwrapOr(m_serverSeq));
        int origin = static_cast<int>(msg["origin"].asInt().unwrapOr(0));
        std::string by = msg.contains("by") ? msg["by"].asString().unwrapOr("") : "";
        if (auto arr = msg["ops"].asArray()) {
            size_t accepted = 0;
            for (auto const& item : arr.unwrap()) {
                if (!item.isObject()) continue;
                if (++accepted > kMaxOpsPerBatch) break;
                ApplyObj op;
                op.kind = item["kind"].asString().unwrapOr("");
                op.gid = item["gid"].asString().unwrapOr("");
                op.version = static_cast<uint32_t>(item["version"].asInt().unwrapOr(0));
                op.save = item["save"].asString().unwrapOr("");
                op.origin = origin;
                op.by = by;
                fillApplyTransform(op, item);
                if (op.gid.empty() || op.kind.empty()) continue;
                queueRemote(std::move(op));
                ++m_stats.opsRecv;
            }
        }
        return;
    }

    if (t == "select") {
        handlePeerSelection(msg);
        return;
    }

    if (t == "camera") {
        handlePeerCamera(msg);
        return;
    }

    if (t == "workzone") {
        handlePeerWorkZone(msg);
        return;
    }

    if (t == "ping") {
        handlePeerPing(msg);
        return;
    }

    if (t == "layer_owners") {
        handleLayerOwners(msg);
        return;
    }

    if (t == "level_settings") {
        handleLevelSettings(msg);
        return;
    }

    if (t == "resync_ready") {
        if (m_isHost) {
            m_seeded = true;
            m_seeding = true;
            m_snapshotComplete = true;
            m_seedCursor = 0;
            m_seedTotal = 0;
            m_seedUploaded = 0;
            m_seedChunk = matjson::Value::array();
            m_seedChunkBytes = 0;
            m_seedInflight = false;
            m_seedSerializeDone = false;
            m_inflightSeedObjects = matjson::Value::array();
            m_inflightSeedFinal = false;
            m_seedRetries = 0;
            m_seedRetryTimer = 0.f;
            ++m_seedEpoch;
        }
        return;
    }

    if (t == "resync") {
        resetEditorState();
        m_snapshotReceived = 0;
        m_snapshotComplete = false;
        m_seeded = false;
        wipeEditorObjects();
        return;
    }

    if (t == "digest") {
        handleDigest(msg);
        return;
    }

    if (t == "chat") {
        ChatMessage cm;
        cm.from = static_cast<int>(msg["from"].asInt().unwrapOr(0));
        cm.name = msg["name"].asString().unwrapOr("");
        cm.text = msg["text"].asString().unwrapOr("");
        if (cm.name.size() > kMaxChatName) cm.name.resize(kMaxChatName);
        if (cm.text.size() > kMaxChatText) cm.text.resize(kMaxChatText);
        if (cm.from > 0) m_typingPeers.erase(cm.from);
        if (!cm.text.empty()) {
            // Detect "@pos(x,y)" or "(x, y)" coordinate link inside peer chat messages
            auto posOpen = cm.text.find('(');
            auto posComma = posOpen != std::string::npos ? cm.text.find(',', posOpen + 1) : std::string::npos;
            auto posClose = posComma != std::string::npos ? cm.text.find(')', posComma + 1) : std::string::npos;
            if (posOpen != std::string::npos && posComma != std::string::npos && posClose != std::string::npos) {
                auto sx = cm.text.substr(posOpen + 1, posComma - posOpen - 1);
                auto sy = cm.text.substr(posComma + 1, posClose - posComma - 1);
                geode::utils::string::trimIP(sx);
                geode::utils::string::trimIP(sy);
                auto rx = geode::utils::numFromString<float>(sx);
                auto ry = geode::utils::numFromString<float>(sy);
                if (rx.isOk() && ry.isOk() && std::isfinite(rx.unwrap()) && std::isfinite(ry.unwrap())) {
                    cm.hasJump = true;
                    cm.jumpX = rx.unwrap();
                    cm.jumpY = ry.unwrap();
                }
            }
            pushChatMessage(std::move(cm));
        }
        return;
    }

    if (t == "typing") {
        int from = static_cast<int>(msg["from"].asInt().unwrapOr(0));
        if (from > 0 && from != m_clientId) {
            bool typing = msg.contains("typing") && msg["typing"].asBool().unwrapOr(false);
            if (typing) {
                std::string name = msg["name"].asString().unwrapOr("");
                m_typingPeers[from] = TypingPeer{name.empty() ? peerName(from) : name, 0.f};
            } else {
                m_typingPeers.erase(from);
            }
        }
        return;
    }

    if (t == "voice") {
        int from = static_cast<int>(msg["from"].asInt().unwrapOr(0));
        if (from > 0 && from != m_clientId) {
            std::string name = msg["name"].asString().unwrapOr("");
            std::string data = msg["data"].asString().unwrapOr("");
            if (!data.empty()) {
                CollabVoice::get().onRemoteFrame(from, name.empty() ? peerName(from) : name, data);
            }
        }
        return;
    }

    if (t == "perms") {
        int from = static_cast<int>(msg["from"].asInt().unwrapOr(0));
        if (from > 0 && from != m_clientId) {
            auto host = m_peers.find(from);
            if (host == m_peers.end() || !host->second.isHost) return;
        }
        bool wasViewOnly = isViewOnly();
        if (msg.contains("permissions")) m_permissions = HostPermissions::fromJson(msg["permissions"]);
        if (!m_permissions.strictLayers) m_layerOwners.clear();
        bool nowViewOnly = isViewOnly();
        if (nowViewOnly != wasViewOnly) {
            if (nowViewOnly) {
                pushChatMessage({0, "", tx("El host te puso en solo lectura. Tus edits no se comparten.",
                                           "The host set you to view-only. Your edits are not shared.")});
                setStatus(tx("Modo solo lectura (view only)", "View-only mode"), StatusKind::Warning);
                auto popup = PopupManager::get().alert(
                    "Collab Editor",
                    tx("Estas en <cy>solo lectura</c>. Puedes editar en local pero no se comparte. "
                       "Al salir del playtest se descartan tus cambios locales.",
                       "You are in <cy>view-only mode</c>. You can edit locally, but changes are not shared. "
                       "Local changes are discarded after exiting playtest.")
                );
                popup.setPriority(true);
                popup.showQueue();
            } else {
                pushChatMessage({0, "", tx("El host te dio modo editor. Tus edits se comparten.",
                                           "The host granted editor mode. Your edits are shared.")});
                setStatus(fmt::format(fmt::runtime(tx("En sala '{}' como editor #{}",
                                                      "In room '{}' as editor #{}")), m_roomCode, m_clientId));
                auto popup = PopupManager::get().alert(
                    "Collab Editor",
                    tx("Estas en <cg>modo editor</c>. Todos tus cambios se comparten con la sala.",
                       "You are in <cg>editor mode</c>. All your changes are shared with the room.")
                );
                popup.setPriority(true);
                popup.showQueue();
            }
        }
        return;
    }

    if (t == "kicked") {
        teardownAndNotify(tx("El host te expulso de la sala.", "The host kicked you from the room."));
        return;
    }

    if (t == "peers") {
        if (msg.contains("peers")) handlePeerList(msg["peers"]);
        return;
    }

    if (t == "error") {
        std::string code = msg["code"].asString().unwrapOr("");
        std::string message = msg["message"].asString().unwrapOr("Error");

        // recover before tearing down; hosts reseed and peers rebuild.
        if (code == "not_joined") {
            if (m_state == ConnState::Disconnected) return;
            if (tryRecoverSession()) return;
            teardownAndNotify(tx("Se perdio la conexion con la sala y no se pudo recuperar. Vuelve a conectar.",
                                 "Lost connection to the room and could not recover. Reconnect."));
            return;
        }

        setStatus(fmt::format("Error: {}", message), StatusKind::Error);
        if (code == "room_full" || code == "room_locked" || code == "bad_room" ||
            code == "room_not_found" || code == "room_exists" ||
            code == "create_failed" || code == "join_failed" ||
            code == "upgrade_required" || code == "server_full") {
            m_recovering = false;
            teardownAndNotify(message);
        }
        return;
    }

    if (t == "room_closed") {
        std::string reason = msg["reason"].asString().unwrapOr("");
        std::string text = (reason == "host_closed")
            ? tx("El host cerro la sala.", "The host closed the room.")
            : tx("El host se fue, la sala se cerro.", "The host left; the room was closed.");
        teardownAndNotify(text);
        return;
    }

}

void CollabManager::queueRemote(ApplyObj op) {
    if (op.gid.empty()) return;
    // a single object's save string is a few hundred bytes; anything near the
    // cap only adds memory pressure and apply time.
    if (op.save.size() > kMaxSaveBytes) {
        static size_t droppedSaves = 0;
        if ((++droppedSaves % 64) == 1) {
            log::warn("[Collab] dropped oversized remote save ({} bytes)", op.save.size());
        }
        return;
    }
    auto order = remoteOrderKey(op.version, op.origin);
    auto queued = m_queuedRemoteByGid.find(op.gid);
    if (queued != m_queuedRemoteByGid.end() && queued->second >= m_applyBaseIdx) {
        size_t idx = static_cast<size_t>(queued->second - m_applyBaseIdx);
        if (idx < m_applyQueue.size()) {
            auto& current = m_applyQueue[idx];
            if (!current.kind.empty() && order <= remoteOrderKey(current.version, current.origin)) return;
            current.kind.clear(); // tombstone older slot; push newest at tail
        }
    }
    constexpr size_t kMaxQueuedRemoteOps = 4096;
    if (m_applyQueue.size() >= kMaxQueuedRemoteOps && queued == m_queuedRemoteByGid.end()) {
        static size_t droppedQueue = 0;
        if ((++droppedQueue % 64) == 1) {
            log::warn("[Collab] remote apply queue full ({} entries); dropping gid={}", m_applyQueue.size(), op.gid);
        }
        return;
    }
    uint64_t newIdx = m_applyBaseIdx + m_applyQueue.size();
    m_queuedRemoteByGid[op.gid] = newIdx;
    m_applyQueue.push_back(std::move(op));
}

void CollabManager::handlePeerList(matjson::Value const& peersJson) {
    auto arr = peersJson.asArray();
    if (!arr) return;

    std::unordered_map<int, PeerInfo> next;
    for (auto const& item : arr.unwrap()) {
        if (!item.isObject()) continue;
        PeerInfo info;
        info.clientId = static_cast<int>(item["clientId"].asInt().unwrapOr(0));
        info.username = item["username"].asString().unwrapOr("");
        info.isHost = item.contains("isHost") && item["isHost"].asBool().unwrapOr(false);
        info.appearance.accountID = static_cast<int>(item["accountID"].asInt().unwrapOr(0));
        info.appearance.iconID = static_cast<int>(item["iconID"].asInt().unwrapOr(0));
        info.appearance.iconType = static_cast<int>(item["iconType"].asInt().unwrapOr(0));
        info.appearance.color1 = static_cast<int>(item["color1"].asInt().unwrapOr(0));
        info.appearance.color2 = static_cast<int>(item["color2"].asInt().unwrapOr(0));
        info.appearance.glowColor = static_cast<int>(item["glowColor"].asInt().unwrapOr(0));
        info.appearance.glowEnabled = item.contains("glowEnabled") &&
            item["glowEnabled"].asBool().unwrapOr(false);
        info.appearance.hasIcon = info.appearance.iconID > 0;
        auto cursorData = item.contains("cursorData")
            ? item["cursorData"].asString().unwrapOr("") : std::string();
        if (cursorData.size() <= kMaxCursorDataLength) {
            info.appearance.cursorData = std::move(cursorData);
        }
        info.appearance.cursorScale = std::clamp(
            static_cast<float>(item["cursorScale"].asDouble().unwrapOr(0.3)),
            CURSOR_SCALE_MIN, CURSOR_SCALE_MAX);
        info.appearance.cursorOpacity = std::clamp(
            static_cast<int>(item["cursorOpacity"].asInt().unwrapOr(255)), 0, 255);
        info.appearance.hasCustomCursor = !info.appearance.cursorData.empty();
        if (info.clientId > 0) next[info.clientId] = info;
    }

    if (!m_peers.empty()) {
        for (auto const& [id, info] : next) {
            if (id != m_clientId && !m_peers.count(id)) {
                pushChatMessage({0, "", fmt::format(fmt::runtime(tx("{} se unio a la sala", "{} joined the room")), info.username)});
            }
        }
        for (auto const& [id, info] : m_peers) {
            if (id != m_clientId && !next.count(id)) {
                pushChatMessage({0, "", fmt::format(fmt::runtime(tx("{} salio de la sala", "{} left the room")), info.username)});
                CollabVoice::get().dropPeer(id);
                clearPeerSelection(id);
                clearPeerCamera(id);
                clearPeerWorkZone(id);
                if (m_followClientId == id) clearFollow();
            }
        }
    }

    m_peers = std::move(next);
}

void CollabManager::pushChatMessage(ChatMessage msg) {
    bool isPeerMsg = msg.from > 0 && msg.from != m_clientId;
    m_chat.push_back(msg);
    while (m_chat.size() > kChatLogCap) m_chat.pop_front();
    ++m_chatRevision;
    if (isPeerMsg && !m_chatOpen) {
        ++m_unreadChat;
    }
    if (m_overlay) m_overlay->onChat(msg);
}

std::vector<ChatMessage> CollabManager::recentChat(size_t maxCount) const {
    size_t n = std::min(maxCount, m_chat.size());
    return {m_chat.end() - static_cast<long>(n), m_chat.end()};
}

void CollabManager::sendChat(std::string const& text) {
    if (!connected() || text.empty()) return;
    std::string out = text;
    if (out.find("@pos") != std::string::npos && m_editor && m_editor->m_objectLayer) {
        auto win = CCDirector::sharedDirector()->getWinSize();
        auto cam = m_editor->m_objectLayer->convertToNodeSpace(win / 2.f);
        std::string coord = fmt::format("({:.0f}, {:.0f})", cam.x, cam.y);
        size_t pos = 0;
        while ((pos = out.find("@pos", pos)) != std::string::npos) {
            out.replace(pos, 4, coord);
            pos += coord.size();
        }
    }
    sendTyping(false);
    m_net.sendJson(matjson::makeObject({
        {"t", "chat"},
        {"text", out},
    }));
}

void CollabManager::markChatRead() {
    m_unreadChat = 0;
}

void CollabManager::setChatOpen(bool open) {
    m_chatOpen = open;
    if (open) m_unreadChat = 0;
}

void CollabManager::sendTyping(bool typing) {
    if (!connected() || !m_net.isOpen()) {
        m_localTyping = false;
        return;
    }
    if (typing) {
        m_localTypingTimer = 3.f;
        if (m_localTyping) return;
        m_localTyping = true;
    } else {
        if (!m_localTyping) return;
        m_localTyping = false;
        m_localTypingTimer = 0.f;
    }
    m_net.sendTyping(typing);
}

std::vector<std::string> CollabManager::typingPeers() const {
    std::vector<std::string> out;
    out.reserve(m_typingPeers.size());
    for (auto const& [id, tp] : m_typingPeers) {
        if (!tp.name.empty()) out.push_back(tp.name);
    }
    return out;
}

void CollabManager::setPresenceVisible(bool visible) {
    m_presenceVisible = visible;
}

void CollabManager::inviteUser(int accountId, InviteCb cb) {
    if (!connected() || !m_isHost) {
        if (cb) cb(false, false, tx("Solo el host puede invitar", "Only the host can invite"));
        return;
    }
    if (accountId <= 0) {
        if (cb) cb(false, false, tx("Cuenta invalida", "Invalid account"));
        return;
    }
    m_net.sendInvite(accountId, m_username, std::move(cb));
}

void CollabManager::sendVoiceFrame(uint32_t seq, std::string const& b64) {
    if (!connected() || b64.empty()) return;
    m_net.sendJson(matjson::makeObject({
        {"t", "voice"},
        {"seq", static_cast<int64_t>(seq)},
        {"data", b64},
    }));
}

bool CollabManager::tryRecoverSession() {
    // hosts can recover outside the editor; peers need one to rebuild.
    if (!m_isHost && !m_editor) return false;

    auto nowTp = std::chrono::steady_clock::now();
    if (m_lastRecoverAt.time_since_epoch().count() != 0 &&
        nowTp - m_lastRecoverAt > std::chrono::minutes(2)) {
        m_recoverAttempts = 0;
    }
    if (m_recoverAttempts >= 3) return false;
    ++m_recoverAttempts;
    m_lastRecoverAt = nowTp;

    bool asHost = m_isHost;
    m_recovering = true;

    resetEditorState();
    if (!asHost) wipeEditorObjects();

    log::info("[Collab] session lost, recovery attempt {} as {} room={}",
              m_recoverAttempts, asHost ? "host" : "peer", m_roomCode);
    m_net.restart(asHost ? ConnectMode::Create : ConnectMode::Join);
    setStatus(asHost ? tx("Se perdio la sesion; recreando tu sala...", "Session lost; recreating your room...")
                     : tx("Se perdio la sesion; reconectando a la sala...", "Session lost; reconnecting to room..."), StatusKind::Syncing);
    return true;
}

void CollabManager::teardownAndNotify(std::string const& text) {
    bool wasJoiner = m_joinerEditorOpened && !m_isHost;

    setStatus(text, StatusKind::Error);

    m_state = ConnState::Disconnected;
    m_clientId = 0;
    m_isHost = false;
    m_peers.clear();
    m_pendingOps.clear();
    m_pendingIndexByGid.clear();
    m_pendingStructural = false;
    m_deferredCreates.clear();
    m_deferredEditOrder.clear();
    m_deferredEdits.clear();
    m_outbox.clear();
    m_outboxByGid.clear();
    m_inflight.clear();
    ++m_sendEpoch;
    m_applyQueue.clear();
    m_queuedRemoteByGid.clear();
    CollabVoice::get().stopAll();
    m_net.stop();

    queueInMainThread([text, wasJoiner]() {
        if (wasJoiner && LevelEditorLayer::get()) {
            CCDirector::sharedDirector()->popScene();
        }
        if (wasJoiner) closeSessionPopups();
        auto popup = PopupManager::get().alert("Collab Editor", text);
        popup.setPriority(true);
        popup.showQueue();
    });
}

void CollabManager::discardJoinerLevel() {
    if (!m_joinerLevel) return;
    Ref<GJGameLevel> level = m_joinerLevel;
    m_joinerLevel = nullptr;
    m_joinerEditorOpened = false;
    queueInMainThread([level]() {
        if (LevelEditorLayer::get()) return;
        if (auto* glm = GameLevelManager::get()) glm->deleteLevel(level);
    });
}

}

namespace paimon::collab {

void CollabManager::enqueueOp(std::string kind, std::string const& gid, uint32_t version, std::string save,
                              float x, float y, bool hasPos) {
    OutOp op;
    op.kind = std::move(kind);
    op.gid = gid;
    op.version = version;
    op.save = std::move(save);
    op.x = x;
    op.y = y;
    op.hasPos = hasPos;
    enqueueOp(std::move(op));
}

void CollabManager::enqueueOp(OutOp op) {
    if (m_pendingOps.size() >= kMaxOpsPerFlush) flushOutgoing();

    auto pending = m_pendingIndexByGid.find(op.gid);
    if (pending != m_pendingIndexByGid.end()) {
        auto& existing = m_pendingOps[pending->second];
        if (existing.kind == "add" && op.kind == "delete") {
            existing.kind.clear();
            m_pendingIndexByGid.erase(pending);
            return;
        }
        if ((existing.kind == "add" || existing.kind == "delete") &&
            (op.kind == "update" || isCheapEditKind(op.kind))) {
            op.kind = "add";
        }
        if (op.kind == "add" || op.kind == "delete") m_pendingStructural = true;
        existing = std::move(op);
        return;
    }

    if (op.kind == "add" || op.kind == "delete") m_pendingStructural = true;
    m_pendingIndexByGid[op.gid] = m_pendingOps.size();
    m_pendingOps.push_back(std::move(op));
}

void CollabManager::writeOutTransform(matjson::Value& obj, TransformFields const& op) {
    if (op.hasPos) {
        obj["x"] = static_cast<double>(op.x);
        obj["y"] = static_cast<double>(op.y);
    }
    if (op.hasRot) obj["rot"] = static_cast<double>(op.rot);
    if (op.hasScale) {
        obj["sx"] = static_cast<double>(op.scaleX);
        obj["sy"] = static_cast<double>(op.scaleY);
    }
    if (op.hasFlip) {
        obj["fx"] = op.flipX;
        obj["fy"] = op.flipY;
    }
}

void CollabManager::fillApplyTransform(TransformFields& op, matjson::Value const& item) {
    constexpr double kMaxCoord = 1e7;
    constexpr double kMaxScale = 256.0;
    if (item.contains("x") && item.contains("y")) {
        auto xRes = item["x"].asDouble();
        auto yRes = item["y"].asDouble();
        if (xRes.isOk() && yRes.isOk()) {
            double const x = xRes.unwrap();
            double const y = yRes.unwrap();
            float const fx = static_cast<float>(x);
            float const fy = static_cast<float>(y);
            if (std::isfinite(x) && std::isfinite(y) &&
                std::isfinite(fx) && std::isfinite(fy) &&
                std::abs(x) <= kMaxCoord && std::abs(y) <= kMaxCoord) {
                op.x = fx;
                op.y = fy;
                op.hasPos = true;
            }
        }
    }
    if (item.contains("rot")) {
        auto rotRes = item["rot"].asDouble();
        if (rotRes.isOk()) {
            double const rot = rotRes.unwrap();
            float const frot = static_cast<float>(rot);
            if (std::isfinite(rot) && std::isfinite(frot)) {
                op.rot = frot;
                op.hasRot = true;
            }
        }
    }
    if (item.contains("sx") && item.contains("sy")) {
        auto sxRes = item["sx"].asDouble();
        auto syRes = item["sy"].asDouble();
        if (sxRes.isOk() && syRes.isOk()) {
            double const sx = sxRes.unwrap();
            double const sy = syRes.unwrap();
            float const fsx = static_cast<float>(sx);
            float const fsy = static_cast<float>(sy);
            if (std::isfinite(sx) && std::isfinite(sy) &&
                std::isfinite(fsx) && std::isfinite(fsy) &&
                std::abs(sx) <= kMaxScale && std::abs(sy) <= kMaxScale) {
                op.scaleX = fsx;
                op.scaleY = fsy;
                op.hasScale = true;
            }
        }
    }
    if (item.contains("fx") || item.contains("fy")) {
        op.flipX = item.contains("fx") && item["fx"].asBool().unwrapOr(false);
        op.flipY = item.contains("fy") && item["fy"].asBool().unwrapOr(false);
        op.hasFlip = true;
    }
}

void CollabManager::flushOutgoing() {
    m_sinceFlush = 0.f;
    m_pendingStructural = false;
    if (m_pendingOps.empty()) return;
    for (auto& op : m_pendingOps) {
        if (op.kind.empty()) continue;

        auto queued = m_outboxByGid.find(op.gid);
        if (queued == m_outboxByGid.end() || queued->second < m_outboxBaseIdx) {
            uint64_t idx = m_outboxBaseIdx + m_outbox.size();
            m_outboxByGid[op.gid] = idx;
            m_outbox.push_back(std::move(op));
            continue;
        }

        size_t pos = static_cast<size_t>(queued->second - m_outboxBaseIdx);
        if (pos >= m_outbox.size() || m_outbox[pos].kind.empty()) {
            uint64_t idx = m_outboxBaseIdx + m_outbox.size();
            m_outboxByGid[op.gid] = idx;
            m_outbox.push_back(std::move(op));
            continue;
        }

        auto& current = m_outbox[pos];
        if (current.kind == "add" && op.kind == "delete") {
            current.kind.clear();
            m_outboxByGid.erase(queued);
            continue;
        }
        if (current.kind == "add" && (op.kind == "update" || isCheapEditKind(op.kind))) {
            op.kind = "add";
        }
        current.kind.clear(); // tombstone older slot; push newest at tail
        uint64_t idx = m_outboxBaseIdx + m_outbox.size();
        m_outboxByGid[op.gid] = idx;
        m_outbox.push_back(std::move(op));
    }
    m_pendingOps.clear();
    m_pendingIndexByGid.clear();
    m_syncTotal = std::max(m_syncTotal, m_outbox.size() + m_inflight.size());
    pumpOutbox();
}

void CollabManager::pumpOutbox() {
    if (m_state != ConnState::Connected || !m_net.isOpen()) return;
    // one in-flight chunk preserves operation order.
    if (!m_inflight.empty()) return;
    while (!m_outbox.empty() && m_outbox.front().kind.empty()) {
        m_outbox.pop_front();
        ++m_outboxBaseIdx;
    }
    if (m_outbox.empty()) {
        m_outboxBaseIdx = 0;
        m_outboxByGid.clear();
        return;
    }

    size_t budget = static_cast<size_t>(m_opTokens);
    if (budget == 0) return;

    size_t limit = std::min(budget, m_maxOpsPerRequest);
    size_t bytes = 0;
    m_inflight.clear();
    m_inflight.reserve(std::min(limit, m_outbox.size()));

    while (!m_outbox.empty() && m_inflight.size() < limit) {
        auto& front = m_outbox.front();
        if (front.kind.empty()) {
            m_outbox.pop_front();
            ++m_outboxBaseIdx;
            continue;
        }
        size_t opBytes = front.save.size() + front.gid.size() + 48;
        if (!m_inflight.empty() && bytes + opBytes > kMaxSaveBytesPerRequest) break;
        bytes += opBytes;
        m_outboxByGid.erase(front.gid);
        m_inflight.push_back(std::move(front));
        m_outbox.pop_front();
        ++m_outboxBaseIdx;
    }
    if (m_outbox.empty()) {
        m_outboxBaseIdx = 0;
        m_outboxByGid.clear();
    }
    if (m_inflight.empty()) return;
    m_opTokens -= static_cast<float>(m_inflight.size());

    if (m_syncTotal > 800) {
        setStatus(fmt::format(fmt::runtime(tx("Sincronizando objetos... faltan {}", "Syncing objects... {} left")), m_outbox.size() + m_inflight.size()), StatusKind::Syncing);
    }
    sendInflightChunk();
}

void CollabManager::sendInflightChunk() {
    if (m_inflight.empty()) return;
    m_retryTimer = 0.f;

    auto ops = matjson::Value::array();
    for (auto const& op : m_inflight) {
        auto obj = matjson::makeObject({
            {"kind", op.kind},
            {"gid", op.gid},
            {"version", static_cast<int64_t>(op.version)},
            {"save", op.save},
        });
        writeOutTransform(obj, op);
        ops.push(std::move(obj));
    }

    log::info("[Collab] enviando {} op(s) ({} en cola)", m_inflight.size(), m_outbox.size());
    uint64_t epoch = m_sendEpoch;
    m_net.sendOps(ops, [this, epoch](bool ok, int status, int /*accepted*/) {
        if (epoch != m_sendEpoch) return;
        onOpsAck(ok, status);
    });
}

void CollabManager::onOpsAck(bool ok, int status) {
    if (ok) {
        m_stats.opsSent += m_inflight.size();
        m_inflight.clear();
        m_sendFailures = 0;
        if (m_outbox.empty()) {
            if (m_syncTotal > 800) {
                setStatus(fmt::format(fmt::runtime(tx("Sincronizacion completa ({} objetos)", "Sync complete ({} objects)")), m_syncTotal), StatusKind::Info);
            }
            m_syncTotal = 0;
        } else {
            pumpOutbox();
        }
        return;
    }

    if (status == 409) {
        log::warn("[Collab] /api/ops devolvio 409 (not_joined); iniciando recuperacion");
        if (!tryRecoverSession()) {
            teardownAndNotify(tx("Se perdio la sesion con la sala. Vuelve a conectar.", "Lost session with the room. Reconnect."));
        }
        return;
    }

    if (status == 413 && m_inflight.size() > 1) {
        // payload too large for server limit: split the chunk in half and retry immediately.
        size_t mid = m_inflight.size() / 2;
        for (size_t i = m_inflight.size(); i > mid; --i) {
            auto op = std::move(m_inflight[i - 1]);
            std::string gid = op.gid;
            // Never overwrite a newer edit for the same gid already waiting in m_outbox.
            if (!m_outboxByGid.count(gid)) {
                if (m_outboxBaseIdx > 0) {
                    --m_outboxBaseIdx;
                    m_outbox.push_front(std::move(op));
                    m_outboxByGid[gid] = m_outboxBaseIdx;
                } else {
                    m_outbox.push_front(std::move(op));
                    // Shift existing index entries by +1 when base is 0 (rare 413 path)
                    for (auto& kv : m_outboxByGid) ++kv.second;
                    m_outboxByGid[gid] = 0;
                }
            }
        }
        m_inflight.resize(mid);
        log::warn("[Collab] /api/ops 413: dividiendo chunk a {} op(s)", mid);
        sendInflightChunk();
        return;
    }

    // keep the chunk in flight while retrying with backoff.
    ++m_sendFailures;
    float delay = 0.5f * static_cast<float>(1 << std::min(m_sendFailures - 1, 4));
    if (status == 429) delay = std::max(delay, 2.f);
    m_retryTimer = std::min(delay, 8.f);
    log::warn("[Collab] envio de ops fallo (HTTP {}), reintento en {:.1f}s ({} op(s) pendientes)",
              status, m_retryTimer, m_inflight.size() + m_outbox.size());
}

void CollabManager::openJoinerEditor() {
    if (m_isHost || m_joinerEditorOpened) {
        log::info("[Collab] openJoinerEditor skipped (isHost={} alreadyOpened={})", m_isHost, m_joinerEditorOpened);
        return;
    }
    if (LevelEditorLayer::get()) {
        log::info("[Collab] openJoinerEditor: editor already live, staying");
        m_joinerEditorOpened = true;
        return;
    }
    m_joinerEditorOpened = true;

    std::string room = m_roomCode;
    Loader::get()->queueInMainThread([room]() {
        auto& mgr = CollabManager::get();
        if (LevelEditorLayer::get()) return;

        auto* glm = GameLevelManager::get();
        auto* level = glm ? glm->createNewLevel() : nullptr;
        auto* scene = level ? LevelEditorLayer::scene(level, false) : nullptr;
        if (!scene) {
            log::error("[Collab] openJoinerEditor failed (glm={} level={} scene=null)",
                       (void*)glm, (void*)level);
            mgr.m_joinerEditorOpened = false;
            mgr.setStatus(tx("No se pudo abrir el editor. Reintenta conectar.", "Could not open editor. Try reconnecting."));
            auto popup = PopupManager::get().alert(
                "Collab Editor",
                tx("No se pudo abrir el editor de la sala. Vuelve a intentarlo.", "Could not open room editor. Try again.")
            );
            popup.setPriority(true);
            popup.showQueue();
            return;
        }

        level->m_levelName = room.empty() ? std::string("Collab") : std::string("Collab " + room);
        level->m_levelType = GJLevelType::Editor;
        mgr.m_joinerLevel = level;

        log::info("[Collab] opening joiner editor for room={}", room);
        closeSessionPopups();
        CCDirector::get()->pushScene(CCTransitionFade::create(0.5f, scene));
    });
}

void CollabManager::openHostEditor() {
    if (!m_isHost || LevelEditorLayer::get()) return;
    if (!m_hostLevel) {
        log::warn("[Collab] openHostEditor: no host level to open");
        setStatus(fmt::format(fmt::runtime(tx("Sala '{}' creada. Abre un nivel para editar.",
                                              "Room '{}' created. Open a level to edit.")), m_roomCode));
        return;
    }

    Ref<GJGameLevel> level = m_hostLevel;
    Loader::get()->queueInMainThread([level]() {
        if (LevelEditorLayer::get()) return;
        auto* scene = LevelEditorLayer::scene(level, false);
        if (!scene) {
            log::error("[Collab] openHostEditor: scene creation failed");
            return;
        }
        log::info("[Collab] opening host editor");
        closeSessionPopups();
        CCDirector::get()->pushScene(CCTransitionFade::create(0.5f, scene));
    });
}

void CollabManager::resetEditorState() {
    flushUndoPurge();
    m_uidToGid.clear();
    m_objects.clear();
    m_tombstones.clear();
    m_tombstoneOrder.clear();
    m_deferredCreates.clear();
    m_deferredEditOrder.clear();
    m_deferredEdits.clear();
    m_pendingOps.clear();
    m_pendingIndexByGid.clear();
    m_pendingStructural = false;
    m_outbox.clear();
    m_outboxBaseIdx = 0;
    m_outboxByGid.clear();
    m_inflight.clear();
    ++m_sendEpoch;
    m_retryTimer = 0.f;
    m_sendFailures = 0;
    m_syncTotal = 0;
    m_bucketHash.fill(0);
    m_bucketCount.fill(0);
    m_wireDigest = 0;
    m_digestStrikes = 0;
    m_reconcileInFlight = false;
    ++m_reconcileEpoch;
    m_applyQueue.clear();
    m_applyBaseIdx = 0;
    m_queuedRemoteByGid.clear();
    m_sinceFlush = 0.f;
    m_seeding = false;
    m_seedCursor = 0;
    m_seedTotal = 0;
    m_seedUploaded = 0;
    m_seedChunk = matjson::Value::array();
    m_seedChunkBytes = 0;
    m_seedInflight = false;
    m_seedSerializeDone = false;
    m_inflightSeedObjects = matjson::Value::array();
    m_inflightSeedFinal = false;
    m_seedRetries = 0;
    m_seedRetryTimer = 0.f;
    ++m_seedEpoch;
    m_reconcileTicks = 0;
    m_reconcileCursor = 0;
    m_sweepTicks = 0;
    m_fastSweepPasses = 0;
    m_sweepObjectCursor = 0;
    m_sweepGen = 0;
    m_sweepBucketCursor = 0;
    m_selectionDirty = false;
    m_sinceSelectionFlush = 0.f;
    m_pendingSelectionJson = matjson::Value();
    m_cameraDirty = false;
    m_sinceCameraFlush = 0.f;
    m_pendingCameraJson = matjson::Value();
    m_lastCamX = 0.f;
    m_lastCamY = 0.f;
    m_lastCamZoom = 0.f;
    m_lastCursorX = 0.f;
    m_lastCursorY = 0.f;
    m_lastCursorVisible = false;
    if (m_overlay) {
        for (auto const& [id, _] : m_peerSelections) {
            m_overlay->onPeerSelectionCleared(id);
        }
        for (auto const& [id, _] : m_peerCameras) {
            m_overlay->onPeerCameraCleared(id);
        }
        for (auto const& [id, _] : m_peerWorkZones) {
            m_overlay->onPeerWorkZoneCleared(id);
        }
    }
    m_peerSelections.clear();
    m_peerCameras.clear();
    m_peerWorkZones.clear();
    m_peerPings.clear();
    m_followClientId = 0;
}

void CollabManager::wipeEditorObjects() {
    if (!m_editor) return;
    TrackerGuard guard(m_applyingRemote);
    if (m_editor->m_editorUI) m_editor->m_editorUI->deselectAll();
    m_editor->removeAllObjects();
}

void CollabManager::beginResync() {
    resetEditorState();
    m_snapshotComplete = false;
    m_snapshotReceived = 0;
    if (m_isHost) {
        m_seeded = true;
        m_seeding = false;
    } else {
        wipeEditorObjects();
        m_seeded = false;
    }
    uint64_t epoch = m_sendEpoch;
    m_net.requestResync([this, epoch](bool ok, int status) {
        if (epoch != m_sendEpoch || !connected()) return;
        if (!ok) {
            log::warn("[Collab] /api/resync fallo (HTTP {})", status);
            if (status == 409) {
                tryRecoverSession();
            } else if (m_isHost) {
                // fallback: keep host operational and force fresh seed.
                m_snapshotComplete = true;
                m_seeding = true;
                m_seedCursor = 0;
                m_seedTotal = 0;
                m_seedUploaded = 0;
                m_seedChunk = matjson::Value::array();
                m_seedChunkBytes = 0;
                m_seedInflight = false;
                m_seedSerializeDone = false;
                ++m_seedEpoch;
            }
        }
    });
}

size_t CollabManager::seedFromEditor() {
    if (!m_editor || !m_editor->m_objects) {
        if (!m_seedSerializeDone) {
            m_seedSerializeDone = true;
            if (!m_seedInflight) flushSeedChunk(true);
        } else if (!m_seedInflight) {
            m_seeding = false;
        }
        return 0;
    }

    auto* objects = m_editor->m_objects;
    size_t total = objects->count();
    if (m_seedTotal == 0) m_seedTotal = total;

    if (m_seedSerializeDone) {
        if (!m_seedInflight) {
            if (m_seedChunk.isArray() && m_seedChunk.size() > 0) {
                flushSeedChunk(true);
            } else {
                m_seeding = false;
            }
        }
        return 0;
    }

    // Pipeline serialization: keep filling m_seedChunk (up to cap) even while
    // the previous chunk is in flight, hiding network RTT behind the 4ms budget.
    if (!m_seedChunk.isArray()) m_seedChunk = matjson::Value::array();
    if (m_seedChunk.size() >= kSeedChunkMaxObjects || m_seedChunkBytes >= kSeedChunkMaxBytes) {
        if (!m_seedInflight) flushSeedChunk(false);
        return 0;
    }

    auto deadline = std::chrono::steady_clock::now() + kSeedBudget;
    size_t added = 0;
    size_t processed = 0;

    while (m_seedCursor < total && processed < kSeedMaxPerTick &&
           (processed == 0 || std::chrono::steady_clock::now() < deadline)) {
        auto* o = typeinfo_cast<GameObject*>(
            objects->objectAtIndex(static_cast<unsigned int>(m_seedCursor++))
        );
        ++processed;
        if (!o) continue;
        if (m_uidToGid.count(o->m_uniqueID)) continue;
        std::string save = saveObject(o);
        if (save.empty()) continue;
        std::string gid = makeLocalGid();
        uint64_t wHash = objectSyncHash(gid, 1, save);
        uint64_t lHash = stringHash64(save);
        mapObject(gid, o, 1, m_clientId, wHash, lHash, true);

        m_seedChunkBytes += save.size() + gid.size() + 48;
        m_seedChunk.push(matjson::makeObject({
            {"gid", gid},
            {"save", std::move(save)},
            {"version", static_cast<int64_t>(1)},
        }));
        ++added;

        if (m_seedChunk.size() >= kSeedChunkMaxObjects || m_seedChunkBytes >= kSeedChunkMaxBytes) {
            break;
        }
    }

    bool serializeDone = m_seedCursor >= total;
    if (serializeDone) m_seedSerializeDone = true;

    size_t remaining = total > m_seedCursor ? total - m_seedCursor : 0;
    if (added > 0 || serializeDone) {
        setStatus(fmt::format(
            fmt::runtime(tx("Subiendo nivel a la sala... {}/{} (faltan {})",
                            "Uploading level to room... {}/{} ({} left)")),
            m_seedUploaded + m_seedChunk.size(),
            m_seedTotal,
            remaining
        ), StatusKind::Syncing);
    }

    bool chunkReady = m_seedChunk.size() >= kSeedChunkMaxObjects ||
                      m_seedChunkBytes >= kSeedChunkMaxBytes ||
                      (serializeDone && (m_seedChunk.size() > 0 || (m_seedUploaded == 0 && !m_seedInflight)));
    if (chunkReady && !m_seedInflight) {
        flushSeedChunk(serializeDone);
    }
    return added;
}

void CollabManager::flushSeedChunk(bool finalChunk) {
    if (m_seedInflight) return;
    if (!m_net.isOpen()) {
        m_seeding = false;
        return;
    }

    if (!m_seedChunk.isArray()) m_seedChunk = matjson::Value::array();
    if (m_seedChunk.size() == 0 && !finalChunk) return;

    m_seedInflight = true;
    m_seedRetries = 0;
    m_seedRetryTimer = 0.f;
    uint64_t epoch = m_seedEpoch;
    size_t chunkCount = m_seedChunk.size();
    m_inflightSeedObjects = std::move(m_seedChunk);
    m_inflightSeedFinal = finalChunk;
    m_seedChunk = matjson::Value::array();
    m_seedChunkBytes = 0;

    log::info("[Collab] seed chunk: {} objetos (final={} subidos={}/{})",
              chunkCount, finalChunk, m_seedUploaded, m_seedTotal);
    m_net.sendSeed(m_inflightSeedObjects, finalChunk,
        [this, epoch, finalChunk, chunkCount](bool ok, int status, int accepted, int roomTotal) {
            onSeedAck(ok, status, accepted, roomTotal, finalChunk, epoch);
            (void)chunkCount;
        });
}

void CollabManager::onSeedAck(bool ok, int status, int accepted, int roomTotal, bool wasFinal, uint64_t epoch) {
    if (epoch != m_seedEpoch) return;
    m_seedInflight = false;

    if (!ok) {
        if (status == 409) {
            log::warn("[Collab] seed chunk devolvio 409; recuperando sesion");
            tryRecoverSession();
            return;
        }
        if (m_seedRetries < kSeedChunkMaxRetries &&
            m_inflightSeedObjects.isArray() && (m_inflightSeedObjects.size() > 0 || m_inflightSeedFinal)) {
            ++m_seedRetries;
            m_seedRetryTimer = 0.6f * static_cast<float>(m_seedRetries);
            log::warn("[Collab] seed chunk fallo HTTP {}; reintento {}/{} en {:.1f}s",
                      status, m_seedRetries, kSeedChunkMaxRetries, m_seedRetryTimer);
            return;
        }
        log::warn("[Collab] seed chunk agoto reintentos HTTP {}; resincronizando desde cero", status);
        setStatus(tx("Error subiendo el nivel; resincronizando desde el principio...",
                     "Error uploading level; resyncing from the start..."), StatusKind::Syncing);
        beginResync();
        return;
    }

    m_inflightSeedObjects = matjson::Value::array();
    m_inflightSeedFinal = false;
    m_seedRetries = 0;
    m_seedRetryTimer = 0.f;
    m_seedUploaded += static_cast<size_t>(std::max(0, accepted));
    if (wasFinal) {
        m_seeding = false;
        m_seedCursor = 0;
        setStatus(fmt::format(
            fmt::runtime(tx("Nivel cargado en la sala ({} objetos)", "Level loaded in room ({} objects)")),
            roomTotal > 0 ? roomTotal : static_cast<int>(m_seedUploaded)), StatusKind::Info);
        log::info("[Collab] seed completo: roomTotal={} localMaps={}", roomTotal, m_objects.size());
        sendLevelSettings(true);
        return;
    }

    setStatus(fmt::format(
        fmt::runtime(tx("Subiendo nivel a la sala... {}/{}", "Uploading level to room... {}/{}")),
        m_seedUploaded,
        m_seedTotal > 0 ? m_seedTotal : m_seedUploaded
    ), StatusKind::Syncing);

    // If the next chunk was already serialized while this one was in flight, send it now.
    if (m_seedChunk.isArray() &&
        (m_seedChunk.size() >= kSeedChunkMaxObjects ||
         m_seedChunkBytes >= kSeedChunkMaxBytes ||
         (m_seedSerializeDone && m_seedChunk.size() > 0))) {
        flushSeedChunk(m_seedSerializeDone);
    } else if (m_seedSerializeDone) {
        flushSeedChunk(true);
    }
}

void CollabManager::sendCreatedObject(GameObject* object) {
    if (!shouldEmit() || !object) return;
    if (!canEditObjectLayer(object)) return;
    if (m_uidToGid.count(object->m_uniqueID)) return;
    std::string save = saveObject(object);
    if (save.empty()) return;
    claimObjectLayer(object);
    std::string gid = makeLocalGid();
    mapObject(gid, object, 1, m_clientId, objectSyncHash(gid, 1, save), stringHash64(save), true);
    enqueueOp("add", gid, 1, std::move(save));
}

void CollabManager::sendCreatedObjects(CCArray* objects) {
    if (!objects || !shouldEmit()) return;
    for (auto* o : CCArrayExt<GameObject*>(objects)) {
        if (o && !m_uidToGid.count(o->m_uniqueID)) m_deferredCreates.emplace_back(o);
    }
}

void CollabManager::sendUpdatedObject(GameObject* object) {
    queueObjectEdit(object, LocalEditKind::Full, false);
}

void CollabManager::sendMovedObject(GameObject* object) {
    queueObjectEdit(object, LocalEditKind::Move, false);
}

void CollabManager::sendRotatedObject(GameObject* object) {
    queueObjectEdit(object, LocalEditKind::Rotate, false);
}

void CollabManager::sendScaledObject(GameObject* object) {
    queueObjectEdit(object, LocalEditKind::Scale, false);
}

void CollabManager::sendFlippedObject(GameObject* object) {
    queueObjectEdit(object, LocalEditKind::Flip, false);
}

void CollabManager::queueObjectEdit(GameObject* object, LocalEditKind kind, bool fromReconcile) {
    if (!shouldEmit() || !object) return;
    if (!canEditObjectLayer(object)) return;
    int uid = object->m_uniqueID;
    auto [it, inserted] = m_deferredEdits.try_emplace(uid, DeferredEdit{object, kind, fromReconcile});
    if (!inserted) {
        it->second.object = object;
        if (!fromReconcile) {
            it->second.kind = mergeEditKind(it->second.kind, kind);
            it->second.fromReconcile = false;
        }
        return;
    }
    m_deferredEditOrder.push_back(uid);
}

void CollabManager::drainDeferredLocalEdits() {
    auto deadline = std::chrono::steady_clock::now() + kLocalEditBudget;
    size_t processed = 0;

    while (!m_deferredCreates.empty() &&
           (processed == 0 || std::chrono::steady_clock::now() < deadline)) {
        auto object = std::move(m_deferredCreates.front());
        m_deferredCreates.pop_front();
        if (object && object->getParent()) sendCreatedObject(object.data());
        ++processed;
    }

    while (!m_deferredEditOrder.empty() &&
           (processed == 0 || std::chrono::steady_clock::now() < deadline)) {
        int uid = m_deferredEditOrder.front();
        m_deferredEditOrder.pop_front();
        auto it = m_deferredEdits.find(uid);
        if (it == m_deferredEdits.end()) continue;
        auto edit = std::move(it->second);
        m_deferredEdits.erase(it);
        if (edit.object && edit.object->getParent()) {
            sendObjectState(edit.object.data(), edit.kind, edit.fromReconcile);
        }
        ++processed;
    }
}

void CollabManager::sendObjectState(GameObject* object, LocalEditKind kind, bool fromReconcile) {
    if (!shouldEmit() || !object) return;
    if (!canEditObjectLayer(object)) return;

    auto uIt = m_uidToGid.find(object->m_uniqueID);
    if (uIt == m_uidToGid.end()) {
        std::string save = saveObject(object);
        if (save.empty()) return;
        claimObjectLayer(object);
        std::string gid = makeLocalGid();
        mapObject(gid, object, 1, m_clientId, objectSyncHash(gid, 1, save), stringHash64(save), true);
        enqueueOp("add", gid, 1, std::move(save));
        return;
    }

    std::string gid = uIt->second;
    auto objIt = m_objects.find(gid);
    if (objIt == m_objects.end()) return;

    std::string save = saveObject(object);
    if (save.empty()) return;
    uint64_t newLocalHash = stringHash64(save);

    if (!objIt->second.hasLocalSaveHash && fromReconcile) {
        objIt->second.localSaveHash = newLocalHash;
        objIt->second.hasLocalSaveHash = true;
        return;
    }

    // reconcile callbacks often repeat unchanged updates; skip no-ops.
    if (objIt->second.hasLocalSaveHash && objIt->second.localSaveHash == newLocalHash) return;

    claimObjectLayer(object);
    uint32_t version = objIt->second.version + 1;
    updateObjectSyncMeta(gid, version, m_clientId, objectSyncHash(gid, version, save), newLocalHash, true);

    OutOp op;
    op.kind = kindName(kind);
    op.gid = gid;
    op.version = version;
    op.save = std::move(save);
    auto pos = object->getPosition();
    op.x = pos.x;
    op.y = pos.y;
    op.hasPos = true;
    if (kind == LocalEditKind::Rotate) {
        op.rot = object->getRotation();
        op.hasRot = true;
    } else if (kind == LocalEditKind::Scale) {
        op.scaleX = object->getScaleX();
        op.scaleY = object->getScaleY();
        op.hasScale = true;
    } else if (kind == LocalEditKind::Flip) {
        op.flipX = object->isFlipX();
        op.flipY = object->isFlipY();
        op.hasFlip = true;
    } else if (kind == LocalEditKind::Full) {
        op.hasPos = false;
    }
    enqueueOp(std::move(op));
}

void CollabManager::sendUpdatedObjects(CCArray* objects) {
    if (!objects) return;
    for (auto* o : CCArrayExt<GameObject*>(objects)) sendUpdatedObject(o);
}

void CollabManager::sendMovedObjects(CCArray* objects) {
    if (!objects) return;
    for (auto* o : CCArrayExt<GameObject*>(objects)) sendMovedObject(o);
}

void CollabManager::sendRotatedObjects(CCArray* objects) {
    if (!objects) return;
    for (auto* o : CCArrayExt<GameObject*>(objects)) sendRotatedObject(o);
}

void CollabManager::sendScaledObjects(CCArray* objects) {
    if (!objects) return;
    for (auto* o : CCArrayExt<GameObject*>(objects)) sendScaledObject(o);
}

void CollabManager::sendFlippedObjects(CCArray* objects) {
    if (!objects) return;
    for (auto* o : CCArrayExt<GameObject*>(objects)) sendFlippedObject(o);
}

void CollabManager::reconcileObjects(CCArray* objects) {
    if (!objects) return;
    for (auto* obj : CCArrayExt<CCObject*>(objects)) {
        if (auto* o = typeinfo_cast<GameObject*>(obj)) queueObjectEdit(o, LocalEditKind::Full, true);
    }
}

void CollabManager::requestFastSweep() {
    m_sweepTicks = kSweepEveryTicks;
    m_fastSweepPasses = std::max(m_fastSweepPasses, 16);
}

void CollabManager::sendSelection(CCArray* selected) {
    // selection presence is allowed in view-only, but not during remote apply.
    if (m_state != ConnState::Connected || m_clientId <= 0 || m_applyingRemote || !m_editor) return;

    auto rects = matjson::Value::array();
    size_t count = selected ? selected->count() : 0;

    if (count == 0) {
        m_pendingSelectionJson = matjson::makeObject({
            {"t", "select"},
            {"rects", rects},
        });
        m_selectionDirty = true;
        return;
    }

    if (count <= kMaxSelectionRects) {
        for (unsigned int i = 0; i < static_cast<unsigned int>(count); ++i) {
            auto* o = typeinfo_cast<GameObject*>(selected->objectAtIndex(i));
            if (!o) continue;
            auto r = objectWorldRect(o);
            rects.push(matjson::makeObject({
                {"x", static_cast<double>(r.origin.x)},
                {"y", static_cast<double>(r.origin.y)},
                {"w", static_cast<double>(r.size.width)},
                {"h", static_cast<double>(r.size.height)},
            }));
        }
    } else {
    // large selections use one union aabb.
        float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
        for (unsigned int i = 0; i < static_cast<unsigned int>(count); ++i) {
            auto* o = typeinfo_cast<GameObject*>(selected->objectAtIndex(i));
            if (!o) continue;
            auto r = objectWorldRect(o);
            minX = std::min(minX, r.origin.x);
            minY = std::min(minY, r.origin.y);
            maxX = std::max(maxX, r.origin.x + r.size.width);
            maxY = std::max(maxY, r.origin.y + r.size.height);
        }
        if (minX < maxX && minY < maxY) {
            rects.push(matjson::makeObject({
                {"x", static_cast<double>(minX)},
                {"y", static_cast<double>(minY)},
                {"w", static_cast<double>(maxX - minX)},
                {"h", static_cast<double>(maxY - minY)},
            }));
        }
    }

    m_pendingSelectionJson = matjson::makeObject({
        {"t", "select"},
        {"rects", std::move(rects)},
    });
    m_selectionDirty = true;
}

void CollabManager::pollLocalSelection() {
    if (!connected() || m_applyingRemote || !m_editor || !m_editor->m_editorUI) return;
    // polling dodges editorui select/deselect/undo hooks, collision points for betteredit/tinker/tabs.
    if (++m_selectionPollTicks < 2) return;
    m_selectionPollTicks = 0;

    auto* selected = m_editor->m_editorUI->getSelectedObjects();
    uint64_t hash = 1469598103934665603ull;
    auto mix = [&hash](uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };

    unsigned int const count = selected ? selected->count() : 0;
    mix(count);
    for (unsigned int i = 0; i < count; ++i) {
        auto* object = typeinfo_cast<GameObject*>(selected->objectAtIndex(i));
        if (!object) continue;
        auto const rect = objectWorldRect(object);
        mix(reinterpret_cast<uintptr_t>(object));
        mix(static_cast<uint64_t>(std::llround(rect.origin.x * 4.f)));
        mix(static_cast<uint64_t>(std::llround(rect.origin.y * 4.f)));
        mix(static_cast<uint64_t>(std::llround(rect.size.width * 4.f)));
        mix(static_cast<uint64_t>(std::llround(rect.size.height * 4.f)));
    }

    if (hash == m_selectionFingerprint) return;
    m_selectionFingerprint = hash;

    std::unordered_set<GameObject*> currentPtrs;
    if (count > 0 && count <= kReconcileMaxObjects) {
        currentPtrs.reserve(count);
        for (unsigned int i = 0; i < count; ++i) {
            if (auto* object = typeinfo_cast<GameObject*>(selected->objectAtIndex(i))) {
                currentPtrs.insert(object);
            }
        }
    }
    // Reconcile objects that just left selection (catches popup edits right before deselect).
    if (shouldEmit()) {
        for (auto const& prevRef : m_lastSelectedObjects) {
            auto* prev = prevRef.data();
            if (!prev || currentPtrs.count(prev)) continue;
            if (m_uidToGid.count(prev->m_uniqueID)) {
                queueObjectEdit(prev, LocalEditKind::Full, true);
            }
        }
    }
    m_lastSelectedObjects.clear();
    if (count > 0 && count <= kReconcileMaxObjects) {
        m_lastSelectedObjects.reserve(count);
        for (unsigned int i = 0; i < count; ++i) {
            if (auto* object = typeinfo_cast<GameObject*>(selected->objectAtIndex(i))) {
                m_lastSelectedObjects.emplace_back(object);
            }
        }
    }

    // prime localSaveHash lazily for newly selected snapshot objects so edit popups detect changes.
    if (count > 0 && count <= kReconcileMaxObjects) {
        for (unsigned int i = 0; i < count; ++i) {
            auto* object = typeinfo_cast<GameObject*>(selected->objectAtIndex(i));
            if (!object) continue;
            auto uIt = m_uidToGid.find(object->m_uniqueID);
            if (uIt == m_uidToGid.end()) continue;
            auto oIt = m_objects.find(uIt->second);
            if (oIt != m_objects.end() && !oIt->second.hasLocalSaveHash) {
                std::string save = saveObject(object);
                if (!save.empty()) {
                    oIt->second.localSaveHash = stringHash64(save);
                    oIt->second.hasLocalSaveHash = true;
                }
            }
        }
    }
    sendSelection(selected);
}

void CollabManager::flushSelectionIfNeeded() {
    if (!m_selectionDirty || !connected() || !m_net.isOpen()) return;
    m_selectionDirty = false;
    m_sinceSelectionFlush = 0.f;
    if (m_pendingSelectionJson.isObject()) {
        m_net.sendJson(m_pendingSelectionJson);
    }
}

void CollabManager::handlePeerSelection(matjson::Value const& msg) {
    int from = static_cast<int>(msg["from"].asInt().unwrapOr(0));
    if (from <= 0 || from == m_clientId) return;

    PeerSelection sel;
    sel.clientId = from;
    sel.name = msg.contains("name") ? msg["name"].asString().unwrapOr("") : peerName(from);
    sel.age = 0.f;

    if (auto arr = msg["rects"].asArray()) {
        for (auto const& item : arr.unwrap()) {
            if (!item.isObject()) continue;
            float x = static_cast<float>(item["x"].asDouble().unwrapOr(0.0));
            float y = static_cast<float>(item["y"].asDouble().unwrapOr(0.0));
            float w = static_cast<float>(item["w"].asDouble().unwrapOr(0.0));
            float h = static_cast<float>(item["h"].asDouble().unwrapOr(0.0));
            if (w > 0.f && h > 0.f) {
                sel.rects.push_back(cocos2d::CCRect{x, y, w, h});
                // our sender caps at kMaxSelectionRects; ignore anything beyond.
                if (sel.rects.size() >= kMaxSelectionRects) break;
            }
        }
    }

    if (sel.rects.empty()) {
        clearPeerSelection(from);
        return;
    }

    m_peerSelections[from] = sel;
    if (m_overlay) m_overlay->onPeerSelection(from, sel.name, sel.rects);
}

void CollabManager::clearPeerSelection(int clientId) {
    m_peerSelections.erase(clientId);
    if (m_overlay) m_overlay->onPeerSelectionCleared(clientId);
}

void CollabManager::sendDeletedObject(GameObject* object) {
    if (!shouldEmit() || !object) return;
    m_deferredEdits.erase(object->m_uniqueID);
    auto it = m_uidToGid.find(object->m_uniqueID);
    if (it == m_uidToGid.end()) return; // never synced
    if (!canEditObjectLayer(object)) return;
    std::string gid = it->second;
    uint32_t version = knownVersion(gid) + 1;
    enqueueOp("delete", gid, version, "");
    unmapGid(gid, lwwOrderKey(version, m_clientId));
}

void CollabManager::sweepEditor() {
    if (!m_editor || !m_editor->m_objects || !shouldEmit()) return;

    auto started = std::chrono::steady_clock::now();
    auto objectDeadline = started + kSweepBudget / 2;
    auto* objects = m_editor->m_objects;
    size_t total = objects->count();
    if (total == 0) {
        m_sweepObjectCursor = 0;
        ++m_sweepGen;
    } else {
        if (m_sweepObjectCursor >= total) m_sweepObjectCursor = 0;
        if (m_sweepObjectCursor == 0) ++m_sweepGen;
    }

    size_t adds = 0;
    size_t checked = 0;
    bool wrapped = (total == 0);
    while (total > 0 && checked < total && checked < kSweepMaxChecksPerPass &&
           (checked == 0 || std::chrono::steady_clock::now() < objectDeadline)) {
        size_t index = m_sweepObjectCursor;
        m_sweepObjectCursor = (m_sweepObjectCursor + 1) % total;
        if (m_sweepObjectCursor == 0) wrapped = true;
        ++checked;
        auto* o = typeinfo_cast<GameObject*>(
            objects->objectAtIndex(static_cast<unsigned int>(index))
        );
        if (!o) continue;
        auto uIt = m_uidToGid.find(o->m_uniqueID);
        if (uIt == m_uidToGid.end()) {
            sendCreatedObject(o);
            if (auto newIt = m_uidToGid.find(o->m_uniqueID); newIt != m_uidToGid.end()) {
                if (auto oIt = m_objects.find(newIt->second); oIt != m_objects.end()) {
                    oIt->second.sweepGen = m_sweepGen;
                }
            }
            if (++adds >= kSweepMaxAddsPerPass) break;
        } else if (auto oIt = m_objects.find(uIt->second); oIt != m_objects.end()) {
            oIt->second.sweepGen = m_sweepGen;
        }
    }

    std::vector<std::string> gone;
    if (wrapped) {
        for (auto const& [gid, tracked] : m_objects) {
            if (tracked.sweepGen == m_sweepGen) continue;
            if (!tracked.object || !objects->containsObject(tracked.object.data())) {
                gone.push_back(gid);
            }
        }
    }
    for (auto const& gid : gone) {
        if (auto* obj = findTrackedObject(gid); obj && !canEditObjectLayer(obj)) {
            unmapGid(gid);
            continue;
        }
        uint32_t version = knownVersion(gid) + 1;
        enqueueOp("delete", gid, version, "");
        unmapGid(gid, lwwOrderKey(version, m_clientId));
    }

    if (adds > 0 || !gone.empty()) {
        log::info("[Collab] sweep: +{} adds, -{} deletes", adds, gone.size());
    }
    if (wrapped) {
        m_fastSweepPasses = 0;
    }
}

void CollabManager::handleDigest(matjson::Value const& msg) {
    // compare digests only when both sides are quiescent.
    if (!m_editor || !connected()) return;
    if (m_seeding || !m_snapshotComplete || m_reconcileInFlight) return;
    if (!m_applyQueue.empty() || !m_deferredCreates.empty() || !m_deferredEdits.empty() ||
        !m_pendingOps.empty() || !m_outbox.empty() || !m_inflight.empty()) return;
    if (m_digestCooldown > 0.f) return;

    int64_t count = msg["count"].asInt().unwrapOr(-1);
    std::string hash = msg["hash"].asString().unwrapOr("");
    if (count < 0 || hash.empty()) return;

    std::string local = fmt::format("{:016x}", m_wireDigest);

    if (count == static_cast<int64_t>(m_objects.size()) && hash == local) {
        m_digestStrikes = 0;
        return;
    }

    // two quiet mismatches indicate divergence; reconcile mismatched buckets first.
    if (++m_digestStrikes < 2) return;
    m_digestStrikes = 0;
    m_digestCooldown = m_isHost ? 30.f : 15.f;
    log::warn("[Collab] desync detectado (server: {} obj hash={} | local: {} obj hash={}); reconciliando buckets",
              count, hash, m_objects.size(), local);
    startBucketReconcile();
}

void CollabManager::startBucketReconcile() {
    if (m_reconcileInFlight || !connected() || !m_net.isOpen()) return;
    m_reconcileInFlight = true;
    uint64_t epoch = ++m_reconcileEpoch;

    auto buckets = matjson::Value::array();
    for (size_t i = 0; i < kSyncBuckets; ++i) {
        auto pair = matjson::Value::array();
        pair.push(static_cast<int64_t>(m_bucketCount[i]));
        pair.push(fmt::format("{:016x}", m_bucketHash[i]));
        buckets.push(std::move(pair));
    }

    m_net.sendReconcileBuckets(buckets, [this, epoch](bool ok, int status, matjson::Value const& body) {
        onReconcileBucketsResult(ok, status, body, epoch);
    });
}

void CollabManager::onReconcileBucketsResult(bool ok, int status, matjson::Value const& body, uint64_t epoch) {
    if (epoch != m_reconcileEpoch) return;
    m_reconcileInFlight = false;
    if (!connected() || !m_editor) return;

    if (!ok) {
        if (status == 409) {
            tryRecoverSession();
        } else {
            setStatus(tx("Desync detectado; resincronizando...", "Desync detected; resyncing..."), StatusKind::Syncing);
            beginResync();
        }
        return;
    }

    if (body.contains("inSync") && body["inSync"].asBool().unwrapOr(false)) return;
    if (body.contains("fullResync") && body["fullResync"].asBool().unwrapOr(false)) {
        log::info("[Collab] bucket reconcile solicita resync completo");
        setStatus(tx("Desync detectado; resincronizando...", "Desync detected; resyncing..."), StatusKind::Syncing);
        beginResync();
        return;
    }

    std::unordered_set<int> mismatchSet;
    if (auto arr = body["mismatched"].asArray()) {
        for (auto const& v : arr.unwrap()) {
            int b = static_cast<int>(v.asInt().unwrapOr(-1));
            if (b >= 0 && b < static_cast<int>(kSyncBuckets)) mismatchSet.insert(b);
        }
    }
    if (mismatchSet.empty()) return;

    if (m_isHost) {
        struct ServerEntry {
            uint32_t version = 0;
            int editor = 0;
            std::string hash;
        };
        std::unordered_map<std::string, ServerEntry> serverMap;
        if (auto arr = body["serverEntries"].asArray()) {
            for (auto const& item : arr.unwrap()) {
                if (!item.isObject()) continue;
                std::string gid = item["gid"].asString().unwrapOr("");
                if (gid.empty()) continue;
                ServerEntry se;
                se.version = static_cast<uint32_t>(item["version"].asInt().unwrapOr(0));
                se.editor = static_cast<int>(item["editor"].asInt().unwrapOr(0));
                se.hash = item["hash"].asString().unwrapOr("");
                serverMap.emplace(std::move(gid), std::move(se));
            }
        }

        size_t pushed = 0;
        std::vector<std::string> missingLocal;
        for (auto& [gid, tracked] : m_objects) {
            if (!mismatchSet.count(static_cast<int>(syncBucketIndex(gid)))) continue;
            if (!tracked.object || !tracked.object->getParent()) {
                missingLocal.push_back(gid);
                continue;
            }
            auto sIt = serverMap.find(gid);
            std::string localHex = fmt::format("{:016x}", tracked.wireHash);
            bool matches = sIt != serverMap.end() &&
                sIt->second.version == tracked.version &&
                sIt->second.editor == tracked.origin &&
                sIt->second.hash == localHex;
            if (matches) continue;

            // Force version bump and queue through budgeted deferred edits so
            // large bucket repairs never stall a frame.
            uint32_t minVer = std::max(tracked.version, sIt != serverMap.end() ? sIt->second.version : 0u);
            tracked.version = minVer;
            tracked.hasLocalSaveHash = false;
            queueObjectEdit(tracked.object.data(), LocalEditKind::Full, false);
            ++pushed;
        }
        for (auto const& gid : missingLocal) {
            auto sIt = serverMap.find(gid);
            uint32_t nextVer = std::max(knownVersion(gid), sIt != serverMap.end() ? sIt->second.version : 0u) + 1;
            enqueueOp("delete", gid, nextVer, "");
            unmapGid(gid, lwwOrderKey(nextVer, m_clientId));
            ++pushed;
        }
        for (auto const& [gid, se] : serverMap) {
            if (m_objects.count(gid)) continue;
            uint32_t nextVer = std::max(knownVersion(gid), se.version) + 1;
            enqueueOp("delete", gid, nextVer, "");
            unmapGid(gid, lwwOrderKey(nextVer, m_clientId));
            ++pushed;
        }
        if (pushed > 0) {
            flushOutgoing();
            log::info("[Collab] host bucket reconcile: {} op(s) encoladas para reparar", pushed);
        }
        return;
    }

    // non-host peer: remove ghost objects in mismatched buckets and apply missing/changed ones.
    struct ServerObj {
        std::string save;
        uint32_t version = 0;
        int origin = 0;
        uint64_t wireHash = 0;
    };
    std::unordered_map<std::string, ServerObj> serverMap;
    if (auto arr = body["objects"].asArray()) {
        for (auto const& item : arr.unwrap()) {
            if (!item.isObject()) continue;
            std::string gid = item["gid"].asString().unwrapOr("");
            std::string save = item["save"].asString().unwrapOr("");
            uint32_t ver = static_cast<uint32_t>(item["version"].asInt().unwrapOr(0));
            int origin = static_cast<int>(item["editor"].asInt().unwrapOr(0));
            if (gid.empty() || save.empty() || save.size() > kMaxSaveBytes) continue;
            uint64_t wh = objectSyncHash(gid, ver, save);
            serverMap.emplace(std::move(gid), ServerObj{std::move(save), ver, origin, wh});
        }
    }

    std::vector<std::string> toDelete;
    for (auto const& [gid, _] : m_objects) {
        if (!mismatchSet.count(static_cast<int>(syncBucketIndex(gid)))) continue;
        if (!serverMap.count(gid)) toDelete.push_back(gid);
    }
    for (auto const& gid : toDelete) {
        ApplyObj del;
        del.kind = "delete";
        del.gid = gid;
        del.version = knownVersion(gid) + 1;
        applyRemoteDelete(del);
    }
    flushUndoPurge();

    size_t queuedCount = 0;
    for (auto& [gid, so] : serverMap) {
        auto it = m_objects.find(gid);
        if (it != m_objects.end() &&
            it->second.version == so.version &&
            it->second.origin == so.origin &&
            it->second.wireHash == so.wireHash) {
            continue;
        }
        ApplyObj op;
        op.kind = (it != m_objects.end()) ? "update" : "add";
        op.gid = gid;
        op.version = so.version;
        op.origin = so.origin;
        op.save = std::move(so.save);
        queueRemote(std::move(op));
        ++queuedCount;
    }
    log::info("[Collab] peer bucket reconcile: {} borrados, {} actualizados ({} buckets)",
              toDelete.size(), queuedCount, mismatchSet.size());
}

void CollabManager::notifyOverlayEdit(ApplyObj const& op, GameObject* object) {
    std::string name = !op.by.empty() ? op.by : peerName(op.origin);
    CCPoint pos = object ? object->getPosition() : CCPoint{0.f, 0.f};

    if (object) recordHeat(pos.x, pos.y, op.kind == "delete" ? 0.55f : 1.f);

    if (!m_overlay || op.origin <= 0 || op.origin == m_clientId) return;
    if (!object) return;
    m_overlay->onRemoteEdit(op.origin, name, pos, op.kind == "delete");
}

void CollabManager::supersedePendingLocal(std::string const& gid, uint64_t remoteKey) {
    if (auto pIt = m_pendingIndexByGid.find(gid); pIt != m_pendingIndexByGid.end()) {
        auto& pOp = m_pendingOps[pIt->second];
        if (!pOp.kind.empty() && lwwOrderKey(pOp.version, m_clientId) < remoteKey) {
            pOp.kind.clear();
            m_pendingIndexByGid.erase(pIt);
        }
    }
    if (auto oIt = m_outboxByGid.find(gid); oIt != m_outboxByGid.end()) {
        if (oIt->second < m_outboxBaseIdx) {
            m_outboxByGid.erase(oIt);
        } else {
            size_t pos = static_cast<size_t>(oIt->second - m_outboxBaseIdx);
            if (pos >= m_outbox.size() || m_outbox[pos].kind.empty()) {
                m_outboxByGid.erase(oIt);
            } else if (lwwOrderKey(m_outbox[pos].version, m_clientId) < remoteKey) {
                m_outbox[pos].kind.clear();
                m_outboxByGid.erase(oIt);
            }
        }
    }
}

void CollabManager::applyRemoteAddBatch(std::vector<ApplyObj> const& batch) {
    if (batch.empty() || !m_editor) return;

    auto singleObjectSave = [](std::string const& save) {
        auto semi = save.find(';');
        return semi == std::string::npos || save.find_first_not_of(';', semi) == std::string::npos;
    };
    for (auto const& op : batch) {
        if (!singleObjectSave(op.save)) {
            for (auto const& item : batch) applyRemoteAdd(item);
            return;
        }
    }

    std::string joined;
    size_t totalBytes = batch.size();
    for (auto const& op : batch) totalBytes += op.save.size();
    joined.reserve(totalBytes);
    for (size_t i = 0; i < batch.size(); ++i) {
        if (i > 0) joined.push_back(';');
        joined += batch[i].save;
    }

    CCArray* created = nullptr;
    {
        TrackerGuard guard(m_applyingRemote);
        created = m_editor->createObjectsFromString(std::string(joined), true, true);
        if (created && created->count() == batch.size()) {
            m_editor->updateObjectColors(created);
            for (size_t i = 0; i < batch.size(); ++i) {
                auto const& op = batch[i];
                auto* obj = typeinfo_cast<GameObject*>(created->objectAtIndex(static_cast<unsigned int>(i)));
                if (!obj) continue;
                supersedePendingLocal(op.gid, lwwOrderKey(op.version, op.origin));
                mapObject(op.gid, obj, op.version, op.origin,
                          objectSyncHash(op.gid, op.version, op.save), 0, false);
                notifyOverlayEdit(op, obj);
            }
            return;
        }
        // mismatch (corrupt/merged entry in batch): roll back batch and apply 1-by-1.
        if (created) {
            for (auto* item : CCArrayExt<CCObject*>(created)) {
                if (auto* obj = typeinfo_cast<GameObject*>(item)) {
                    if (obj->getParent()) m_editor->removeObject(obj, true);
                }
            }
        }
    }

    for (auto const& op : batch) applyRemoteAdd(op);
}

void CollabManager::applyRemoteAdd(ApplyObj const& op) {
    if (op.save.empty() || op.gid.empty()) return;

    if (m_objects.count(op.gid)) {
        applyRemoteUpdate(op);
        return;
    }

    uint64_t incomingKey = lwwOrderKey(op.version, op.origin);
    if (incomingKey <= knownLwwKey(op.gid)) return;

    if (!m_editor) return;

    supersedePendingLocal(op.gid, incomingKey);

    GameObject* mapped = nullptr;
    {
        TrackerGuard guard(m_applyingRemote);
        CCArray* created = m_editor->createObjectsFromString(std::string(op.save), true, true);
        if (created && created->count() == 1) {
            if (auto* obj = typeinfo_cast<GameObject*>(created->objectAtIndex(0))) {
                mapObject(op.gid, obj, op.version, op.origin,
                          objectSyncHash(op.gid, op.version, op.save), 0, false);
                mapped = obj;
            }
            m_editor->updateObjectColors(created);
        } else if (created) {
            for (auto* item : CCArrayExt<CCObject*>(created)) {
                if (auto* obj = typeinfo_cast<GameObject*>(item)) {
                    if (obj->getParent()) m_editor->removeObject(obj, true);
                }
            }
        }
    }

    if (!mapped) {
        log::warn("[Collab] no se pudo materializar objeto remoto gid={} ({} bytes)", op.gid, op.save.size());
    }
    notifyOverlayEdit(op, mapped);
}

void CollabManager::applyRemoteUpdate(ApplyObj const& op) {
    if (op.save.empty() || op.gid.empty()) return;

    uint64_t incomingKey = lwwOrderKey(op.version, op.origin);
    if (incomingKey <= knownLwwKey(op.gid)) return;

    if (!m_editor) return;

    supersedePendingLocal(op.gid, incomingKey);
    GameObject* existing = findTrackedObject(op.gid);

    GameObject* mapped = nullptr;
    {
        TrackerGuard guard(m_applyingRemote);
        // gd undo would remove/re-add the replaced object a second time.
        if (existing) forgetUndoRefs(existing);
        if (existing && existing->getParent()) {
            // drop the editorui pointer before freeing the object.
            if (m_editor->m_editorUI) m_editor->m_editorUI->deselectObject(existing);
            m_editor->removeObject(existing, true);
        }
        if (existing) unmapGid(op.gid);
        CCArray* created = m_editor->createObjectsFromString(std::string(op.save), true, true);
        if (created && created->count() == 1) {
            if (auto* obj = typeinfo_cast<GameObject*>(created->objectAtIndex(0))) {
                mapObject(op.gid, obj, op.version, op.origin,
                          objectSyncHash(op.gid, op.version, op.save), 0, false);
                mapped = obj;
            }
            m_editor->updateObjectColors(created);
        } else if (created) {
            for (auto* item : CCArrayExt<CCObject*>(created)) {
                if (auto* obj = typeinfo_cast<GameObject*>(item)) {
                    if (obj->getParent()) m_editor->removeObject(obj, true);
                }
            }
        }
    }

    if (!mapped) {
        log::warn("[Collab] no se pudo materializar update remoto gid={} ({} bytes)", op.gid, op.save.size());
    }
    notifyOverlayEdit(op, mapped);
}

void CollabManager::applyRemoteMove(ApplyObj const& op) {
    if (op.gid.empty()) return;

    uint64_t incomingKey = lwwOrderKey(op.version, op.origin);
    if (incomingKey <= knownLwwKey(op.gid)) return;

    if (!m_editor) return;

    GameObject* existing = findTrackedObject(op.gid);
    if (!existing || !existing->getParent()) {
        if (!op.save.empty()) {
            ApplyObj asUpdate = op;
            asUpdate.kind = "update";
            asUpdate.hasPos = false;
            applyRemoteUpdate(asUpdate);
        }
        return;
    }

    supersedePendingLocal(op.gid, incomingKey);
    {
        TrackerGuard guard(m_applyingRemote);
        if (op.hasPos) {
            existing->setPosition({op.x, op.y});
            m_editor->updateObjectSection(existing);
            if (existing->m_isSelected && m_editor->m_editorUI) {
                m_editor->m_editorUI->updateObjectInfoLabel();
            }
        } else if (!op.save.empty()) {
            ApplyObj asUpdate = op;
            asUpdate.kind = "update";
            applyRemoteUpdate(asUpdate);
            return;
        }
    }

    if (!op.save.empty()) {
        updateObjectSyncMeta(op.gid, op.version, op.origin,
                             objectSyncHash(op.gid, op.version, op.save), 0, false);
    } else {
        std::string save = saveObject(existing);
        updateObjectSyncMeta(op.gid, op.version, op.origin,
                             objectSyncHash(op.gid, op.version, save), stringHash64(save), true);
    }
    notifyOverlayEdit(op, existing);
}

void CollabManager::applyRemoteTransform(ApplyObj const& op) {
    if (op.gid.empty()) return;

    uint64_t incomingKey = lwwOrderKey(op.version, op.origin);
    if (incomingKey <= knownLwwKey(op.gid)) return;

    if (!m_editor) return;

    GameObject* existing = findTrackedObject(op.gid);
    if (!existing || !existing->getParent()) {
        if (!op.save.empty()) {
            ApplyObj asUpdate = op;
            asUpdate.kind = "update";
            applyRemoteUpdate(asUpdate);
        }
        return;
    }

    supersedePendingLocal(op.gid, incomingKey);
    bool applied = false;
    {
        TrackerGuard guard(m_applyingRemote);
        if (op.hasPos) existing->setPosition({op.x, op.y});
        if (op.kind == "rotate" && op.hasRot) {
            existing->setRotation(op.rot);
            applied = true;
        } else if (op.kind == "scale" && op.hasScale) {
            existing->setScaleX(op.scaleX);
            existing->setScaleY(op.scaleY);
            applied = true;
        } else if (op.kind == "flip" && op.hasFlip) {
            existing->setFlipX(op.flipX);
            existing->setFlipY(op.flipY);
            applied = true;
        }
        if (!applied && !op.save.empty()) {
            ApplyObj asUpdate = op;
            asUpdate.kind = "update";
            applyRemoteUpdate(asUpdate);
            return;
        }
        m_editor->updateObjectSection(existing);
        if (existing->m_isSelected && m_editor->m_editorUI) {
            m_editor->m_editorUI->updateObjectInfoLabel();
        }
    }

    if (!op.save.empty()) {
        updateObjectSyncMeta(op.gid, op.version, op.origin,
                             objectSyncHash(op.gid, op.version, op.save), 0, false);
    } else {
        std::string save = saveObject(existing);
        updateObjectSyncMeta(op.gid, op.version, op.origin,
                             objectSyncHash(op.gid, op.version, save), stringHash64(save), true);
    }
    notifyOverlayEdit(op, existing);
}

void CollabManager::applyRemoteDelete(ApplyObj const& op) {
    if (op.gid.empty()) return;

    uint64_t incomingKey = lwwOrderKey(op.version, op.origin);
    if (incomingKey <= knownLwwKey(op.gid)) return;

    supersedePendingLocal(op.gid, incomingKey);
    GameObject* existing = findTrackedObject(op.gid);
    if (existing) forgetUndoRefs(existing);

    if (m_editor && existing && existing->getParent()) {
        notifyOverlayEdit(op, existing);
        TrackerGuard guard(m_applyingRemote);
        if (m_editor->m_editorUI) m_editor->m_editorUI->deselectObject(existing);
        m_editor->removeObject(existing, true);
    }

    unmapGid(op.gid, incomingKey);
}

void CollabManager::setHostPermissions(HostPermissions permissions) {
    if (!m_isHost) return;
    m_permissions = permissions;
    m_net.sendJson(matjson::makeObject({
        {"t", "set_perms"},
        {"permissions", permissions.toJson()},
    }));
}

void CollabManager::kickPeer(int targetClientId) {
    if (!connected() || !m_isHost) return;
    if (targetClientId <= 0 || targetClientId == m_clientId) return;
    m_net.sendJson(matjson::makeObject({
        {"t", "kick"},
        {"target", static_cast<int64_t>(targetClientId)},
    }));
    auto name = peerName(targetClientId);
    pushChatMessage({0, "", fmt::format(fmt::runtime(tx("Expulsaste a {}", "You kicked {}")),
                                        name.empty() ? fmt::format("#{}", targetClientId) : name)});
}

bool CollabManager::clientCanOpenSong() const {
    if (!connected() || m_isHost) return true;
    if (m_permissions.viewOnly) return false;
    return m_permissions.allowSong;
}

bool CollabManager::clientCanOpenOptions() const {
    if (!connected() || m_isHost) return true;
    if (m_permissions.viewOnly) return false;
    return m_permissions.allowOptions;
}

bool CollabManager::clientCanOpenLevelSettings() const {
    if (!connected() || m_isHost) return true;
    if (m_permissions.viewOnly) return false;
    return m_permissions.allowLevelSettings;
}

bool CollabManager::clientCanEditColors() const {
    if (!connected() || m_isHost) return true;
    if (m_permissions.viewOnly) return false;
    return m_permissions.allowColors || m_permissions.allowLevelSettings;
}

bool CollabManager::canEditObjectLayer(GameObject* object) const {
    if (!object) return true;
    if (!m_permissions.strictLayers || m_isHost) return true;
    auto it = m_layerOwners.find(static_cast<int>(object->m_editorLayer));
    if (it == m_layerOwners.end()) return true;
    return it->second == m_clientId;
}

void CollabManager::claimObjectLayer(GameObject* object) {
    if (!object || !m_permissions.strictLayers || m_clientId <= 0) return;
    int layer = static_cast<int>(object->m_editorLayer);
    auto it = m_layerOwners.find(layer);
    if (it != m_layerOwners.end() && it->second != 0 && it->second != m_clientId) return;
    if (it != m_layerOwners.end() && it->second == m_clientId) return;
    m_layerOwners[layer] = m_clientId;
    m_net.sendJson(matjson::makeObject({
        {"t", "claim_layer"},
        {"layer", static_cast<int64_t>(layer)},
    }));
}

void CollabManager::handleLayerOwners(matjson::Value const& msg) {
    matjson::Value const* src = &msg;
    if (msg.isObject() && msg.contains("owners") && msg["owners"].isObject()) {
        src = &msg["owners"];
    }
    if (!src->isObject()) return;

    m_layerOwners.clear();
    for (auto const& value : *src) {
        auto key = value.getKey();
        if (!key) continue;
        auto layerResult = geode::utils::numFromString<int>(*key);
        if (!layerResult.isOk()) continue;
        int layer = layerResult.unwrap();
        int owner = static_cast<int>(value.asInt().unwrapOr(0));
        if (owner > 0) m_layerOwners[layer] = owner;
    }
}

void CollabManager::sendCameraPresence() {
    if (m_state != ConnState::Connected || m_clientId <= 0 || !m_editor || !m_editor->m_objectLayer) return;
    auto* layer = m_editor->m_objectLayer;
    auto win = CCDirector::sharedDirector()->getWinSize();
    auto cam = layer->convertToNodeSpace(win / 2.f);
#if defined(GEODE_IS_MOBILE)
    auto mouse = CursorManager::get().pointerPos();
#else
    auto mouse = geode::cocos::getMousePos();
#endif
    bool cursorVisible = mouse.x >= 0.f && mouse.y >= 0.f &&
        mouse.x <= win.width && mouse.y <= win.height;
    auto cursor = layer->convertToNodeSpace(mouse);
    float zoom = layer->getScale();
    int editorLayer = static_cast<int>(m_editor->m_currentLayer);
    bool playtesting = m_editor->m_playbackMode == PlaybackMode::Playing;
    if (std::abs(cam.x - m_lastCamX) < kCameraMoveEpsilon &&
        std::abs(cam.y - m_lastCamY) < kCameraMoveEpsilon &&
        std::abs(zoom - m_lastCamZoom) < kCameraZoomEpsilon &&
        std::abs(cursor.x - m_lastCursorX) < kCursorMoveEpsilon &&
        std::abs(cursor.y - m_lastCursorY) < kCursorMoveEpsilon &&
        cursorVisible == m_lastCursorVisible &&
        editorLayer == m_lastCamLayer &&
        playtesting == m_lastCamPlaytesting &&
        !m_cameraDirty) {
        return;
    }
    m_lastCamX = cam.x;
    m_lastCamY = cam.y;
    m_lastCamZoom = zoom;
    m_lastCursorX = cursor.x;
    m_lastCursorY = cursor.y;
    m_lastCursorVisible = cursorVisible;
    m_lastCamLayer = editorLayer;
    m_lastCamPlaytesting = playtesting;
    m_pendingCameraJson = matjson::makeObject({
        {"t", "camera"},
        {"x", static_cast<double>(cam.x)},
        {"y", static_cast<double>(cam.y)},
        {"z", static_cast<double>(zoom)},
        {"mx", static_cast<double>(cursor.x)},
        {"my", static_cast<double>(cursor.y)},
        {"mv", cursorVisible},
        {"l", static_cast<int64_t>(editorLayer)},
        {"pt", playtesting},
    });
    m_cameraDirty = true;
}

void CollabManager::flushCameraIfNeeded() {
    if (!m_cameraDirty || !connected() || !m_net.isOpen()) return;
    m_cameraDirty = false;
    m_sinceCameraFlush = 0.f;
    if (m_pendingCameraJson.isObject()) {
        m_net.sendJson(m_pendingCameraJson);
    }
}

void CollabManager::handlePeerCamera(matjson::Value const& msg) {
    int from = static_cast<int>(msg["from"].asInt().unwrapOr(0));
    if (from <= 0 || from == m_clientId) return;

    PeerCamera cam;
    cam.clientId = from;
    cam.name = msg.contains("name") ? msg["name"].asString().unwrapOr("") : peerName(from);
    cam.x = static_cast<float>(msg["x"].asDouble().unwrapOr(0.0));
    cam.y = static_cast<float>(msg["y"].asDouble().unwrapOr(0.0));
    cam.zoom = static_cast<float>(msg["z"].asDouble().unwrapOr(1.0));
    cam.cursorX = static_cast<float>(msg["mx"].asDouble().unwrapOr(cam.x));
    cam.cursorY = static_cast<float>(msg["my"].asDouble().unwrapOr(cam.y));
    cam.cursorVisible = !msg.contains("mv") || msg["mv"].asBool().unwrapOr(true);
    cam.layer = msg.contains("l") ? static_cast<int>(msg["l"].asInt().unwrapOr(-1)) : -1;
    cam.playtesting = msg.contains("pt") && msg["pt"].asBool().unwrapOr(false);
    cam.age = 0.f;
    m_peerCameras[from] = cam;

    PeerAppearance appearance;
    if (auto it = m_peers.find(from); it != m_peers.end()) appearance = it->second.appearance;
    if (m_overlay) {
        m_overlay->onPeerCamera(from, cam.name, cam.cursorX, cam.cursorY,
                                cam.cursorVisible, appearance);
    }
}

void CollabManager::clearPeerCamera(int clientId) {
    m_peerCameras.erase(clientId);
    if (m_overlay) m_overlay->onPeerCameraCleared(clientId);
}

void CollabManager::sendWorkZone() {
    if (m_state != ConnState::Connected || m_clientId <= 0 || !m_editor || !m_editor->m_objectLayer) return;
    auto* layer = m_editor->m_objectLayer;
    auto win = CCDirector::sharedDirector()->getWinSize();
    auto bl = layer->convertToNodeSpace({0.f, 0.f});
    auto tr = layer->convertToNodeSpace({win.width, win.height});
    float x = std::min(bl.x, tr.x);
    float y = std::min(bl.y, tr.y);
    float w = std::abs(tr.x - bl.x);
    float h = std::abs(tr.y - bl.y);
    if (w < 8.f || h < 8.f) return;

    if (std::abs(x - m_lastZoneX) < kWorkZoneMoveEpsilon &&
        std::abs(y - m_lastZoneY) < kWorkZoneMoveEpsilon &&
        std::abs(w - m_lastZoneW) < kWorkZoneMoveEpsilon * 2.f &&
        std::abs(h - m_lastZoneH) < kWorkZoneMoveEpsilon * 2.f &&
        !m_workZoneDirty) {
        return;
    }
    m_lastZoneX = x;
    m_lastZoneY = y;
    m_lastZoneW = w;
    m_lastZoneH = h;
    m_pendingWorkZoneJson = matjson::makeObject({
        {"t", "workzone"},
        {"x", static_cast<double>(x)},
        {"y", static_cast<double>(y)},
        {"w", static_cast<double>(w)},
        {"h", static_cast<double>(h)},
    });
    m_workZoneDirty = true;
}

void CollabManager::flushWorkZoneIfNeeded() {
    if (!m_workZoneDirty || !connected() || !m_net.isOpen()) return;
    m_workZoneDirty = false;
    m_sinceWorkZoneFlush = 0.f;
    if (m_pendingWorkZoneJson.isObject()) {
        m_net.sendJson(m_pendingWorkZoneJson);
    }
}

void CollabManager::handlePeerWorkZone(matjson::Value const& msg) {
    int from = static_cast<int>(msg["from"].asInt().unwrapOr(0));
    if (from <= 0 || from == m_clientId) return;

    PeerWorkZone z;
    z.clientId = from;
    z.name = msg.contains("name") ? msg["name"].asString().unwrapOr("") : peerName(from);
    z.x = static_cast<float>(msg["x"].asDouble().unwrapOr(0.0));
    z.y = static_cast<float>(msg["y"].asDouble().unwrapOr(0.0));
    z.w = static_cast<float>(msg["w"].asDouble().unwrapOr(0.0));
    z.h = static_cast<float>(msg["h"].asDouble().unwrapOr(0.0));
    z.age = 0.f;
    if (z.w <= 0.f || z.h <= 0.f) {
        clearPeerWorkZone(from);
        return;
    }
    m_peerWorkZones[from] = z;
    if (m_overlay) m_overlay->onPeerWorkZone(from, z.name, z.x, z.y, z.w, z.h);
}

void CollabManager::clearPeerWorkZone(int clientId) {
    m_peerWorkZones.erase(clientId);
    if (m_overlay) m_overlay->onPeerWorkZoneCleared(clientId);
}

void CollabManager::sendPing(float x, float y) {
    if (m_state != ConnState::Connected || m_clientId <= 0 || !m_net.isOpen()) return;
    m_net.sendJson(matjson::makeObject({
        {"t", "ping"},
        {"x", static_cast<double>(x)},
        {"y", static_cast<double>(y)},
    }));
    PeerPing local;
    local.clientId = m_clientId;
    local.name = m_username.empty() ? std::string(tx("Tu", "You")) : m_username;
    local.x = x;
    local.y = y;
    local.age = 0.f;
    m_peerPings.push_back(local);
    if (m_overlay) m_overlay->onPeerPing(local.clientId, local.name, x, y);
    pushChatMessage({0, "", fmt::format(fmt::runtime(tx("Ping en ({:.0f}, {:.0f})", "Ping at ({:.0f}, {:.0f})")), x, y), true, x, y});
    recordHeat(x, y, 1.4f);
}

void CollabManager::handlePeerPing(matjson::Value const& msg) {
    int from = static_cast<int>(msg["from"].asInt().unwrapOr(0));
    if (from <= 0 || from == m_clientId) return;
    PeerPing p;
    p.clientId = from;
    p.name = msg.contains("name") ? msg["name"].asString().unwrapOr("") : peerName(from);
    p.x = static_cast<float>(msg["x"].asDouble().unwrapOr(0.0));
    p.y = static_cast<float>(msg["y"].asDouble().unwrapOr(0.0));
    p.age = 0.f;
    if (m_peerPings.size() >= 24) m_peerPings.erase(m_peerPings.begin());
    m_peerPings.push_back(p);
    if (m_overlay) m_overlay->onPeerPing(p.clientId, p.name, p.x, p.y);
    pushChatMessage({0, "", fmt::format(fmt::runtime(tx("{}: mira aqui ({:.0f}, {:.0f})", "{}: look here ({:.0f}, {:.0f})")), p.name, p.x, p.y), true, p.x, p.y});
    recordHeat(p.x, p.y, 1.2f);
}

void CollabManager::tickPings(float dt) {
    for (size_t i = 0; i < m_peerPings.size();) {
        m_peerPings[i].age += dt;
        if (m_peerPings[i].age >= m_peerPings[i].life) {
            m_peerPings.erase(m_peerPings.begin() + static_cast<long>(i));
        } else {
            ++i;
        }
    }
    while (m_peerPings.size() > 24) m_peerPings.erase(m_peerPings.begin());
}

std::string CollabManager::cycleFollowPeer() {
    if (!connected() || m_peers.empty()) {
        clearFollow();
        return {};
    }
    std::vector<int> ids;
    ids.reserve(m_peers.size());
    for (auto const& [id, info] : m_peers) {
        if (id != m_clientId) ids.push_back(id);
    }
    std::sort(ids.begin(), ids.end());
    if (ids.empty()) {
        clearFollow();
        return {};
    }

    int next = 0;
    if (m_followClientId == 0) {
        next = ids.front();
    } else {
        auto it = std::find(ids.begin(), ids.end(), m_followClientId);
        if (it == ids.end() || it + 1 == ids.end()) {
            clearFollow();
            return {};
        }
        next = *(it + 1);
    }
    m_followClientId = next;
    auto name = peerName(next);
    setStatus(fmt::format(fmt::runtime(tx("Siguiendo a {}", "Following {}")),
                          name.empty() ? fmt::format("#{}", next) : name), StatusKind::LiveFollow);
    return name;
}

void CollabManager::followPeer(int clientId) {
    if (!connected() || clientId <= 0 || clientId == m_clientId) {
        clearFollow();
        return;
    }
    if (!m_peers.count(clientId)) return;
    m_followClientId = clientId;
    auto name = peerName(clientId);
    setStatus(fmt::format(fmt::runtime(tx("Siguiendo a {}", "Following {}")),
                          name.empty() ? fmt::format("#{}", clientId) : name), StatusKind::LiveFollow);
}

void CollabManager::jumpToPosition(float x, float y) {
    if (!m_editor || !std::isfinite(x) || !std::isfinite(y)) return;
    clearFollow();
    paimon::editor::focusCameraOnPoint(m_editor, cocos2d::CCPoint{x, y});
    if (m_editor->m_editorUI) m_editor->m_editorUI->updateSlider();
}

void CollabManager::jumpToPeer(int clientId) {
    if (!m_editor || clientId <= 0) return;
    if (auto it = m_peerCameras.find(clientId); it != m_peerCameras.end()) {
        jumpToPosition(it->second.x, it->second.y);
        return;
    }
    if (auto it = m_peerWorkZones.find(clientId); it != m_peerWorkZones.end()) {
        jumpToPosition(it->second.x + it->second.w * 0.5f, it->second.y + it->second.h * 0.5f);
        return;
    }
    if (auto it = m_peerSelections.find(clientId); it != m_peerSelections.end() && !it->second.rects.empty()) {
        auto const& r = it->second.rects.front();
        jumpToPosition(r.getMidX(), r.getMidY());
    }
}

int CollabManager::currentLayer() const {
    return m_editor ? static_cast<int>(m_editor->m_currentLayer) : -1;
}

int CollabManager::layerOwner(int layer) const {
    auto it = m_layerOwners.find(layer);
    return it != m_layerOwners.end() ? it->second : 0;
}

void CollabManager::releaseLayers(int layer) {
    if (!connected() || !m_net.isOpen()) return;
    m_net.sendReleaseLayers(layer);
}

void CollabManager::manualResync() {
    if (!connected() || !m_editor) return;
    setStatus(tx("Resincronizando sala...", "Resyncing room..."), StatusKind::Syncing);
    beginResync();
}

void CollabManager::clearFollow() {
    if (m_followClientId == 0) return;
    m_followClientId = 0;
    if (connected()) {
        setStatus(fmt::format(fmt::runtime(tx("En sala '{}' #{}", "In room '{}' #{}")), m_roomCode, m_clientId),
                  isViewOnly() ? StatusKind::Warning : StatusKind::Info);
    }
}

void CollabManager::updateFollow(float dt) {
    if (m_followClientId <= 0 || !m_editor) return;
    auto it = m_peerCameras.find(m_followClientId);
    if (it == m_peerCameras.end()) return;
    auto* layer = m_editor->m_objectLayer;
    if (!layer || !std::isfinite(it->second.x) || !std::isfinite(it->second.y)) return;

    auto const win = CCDirector::sharedDirector()->getWinSize();
    auto const current = layer->convertToNodeSpace(win / 2.f);
    float const dx = it->second.x - current.x;
    float const dy = it->second.y - current.y;
    float const distancePx = std::hypot(dx, dy) *
        std::max(std::abs(layer->getScale()), 0.0001f);
    if (distancePx <= kFollowSettleDistancePx) return;

    float const alpha = smoothingAlpha(dt, kFollowSmoothingHalfLife);
    if (alpha <= 0.f) return;
    cocos2d::CCPoint next{
        current.x + dx * alpha,
        current.y + dy * alpha,
    };
    if (distancePx * (1.f - alpha) <= kFollowSettleDistancePx) {
        next = cocos2d::CCPoint{it->second.x, it->second.y};
    }
    paimon::editor::focusCameraOnPoint(m_editor, next);
    if (m_editor->m_editorUI) m_editor->m_editorUI->updateSlider();
}

void CollabManager::recordHeat(float x, float y, float amount) {
    int gx = static_cast<int>(std::floor(x / kHeatCellSize));
    int gy = static_cast<int>(std::floor(y / kHeatCellSize));
    for (auto& c : m_heatCells) {
        if (c.gx == gx && c.gy == gy) {
            c.heat = std::min(kMaxCellHeat, c.heat + amount * kHeatGain);
            return;
        }
    }
    if (m_heatCells.size() >= kMaxHeatCells) {
        auto cold = std::min_element(m_heatCells.begin(), m_heatCells.end(),
            [](HeatCell const& a, HeatCell const& b) { return a.heat < b.heat; });
        if (cold != m_heatCells.end()) m_heatCells.erase(cold);
    }
    m_heatCells.push_back({gx, gy, amount * kHeatGain});
}

void CollabManager::tickHeatmap(float dt) {
    for (auto it = m_heatCells.begin(); it != m_heatCells.end();) {
        it->heat -= kHeatDecayPerSec * dt;
        if (it->heat <= 0.05f) it = m_heatCells.erase(it);
        else ++it;
    }
}

std::vector<CollabManager::HeatSample> CollabManager::heatmapSamples(size_t maxCount) const {
    std::vector<HeatSample> out;
    if (m_heatCells.empty() || maxCount == 0) return out;
    out.reserve(std::min(maxCount, m_heatCells.size()));
    float peak = 0.01f;
    for (auto const& c : m_heatCells) peak = std::max(peak, c.heat);
    for (auto const& c : m_heatCells) {
        HeatSample s;
        s.x = (static_cast<float>(c.gx) + 0.5f) * kHeatCellSize;
        s.y = (static_cast<float>(c.gy) + 0.5f) * kHeatCellSize;
        s.intensity = std::clamp(c.heat / peak, 0.f, 1.f);
        out.push_back(s);
        if (out.size() >= maxCount) break;
    }
    return out;
}

std::string CollabManager::captureLevelMetaSignature() const {
    if (!m_editor) return {};
    std::string sig;
    sig.reserve(256);
    if (m_editor->m_levelSettings) {
        sig += std::string(m_editor->m_levelSettings->getSaveString());
    }
    sig += '|';
    GJEffectManager* em = nullptr;
    if (m_editor->m_levelSettings) em = m_editor->m_levelSettings->m_effectManager;
    if (!em) em = m_editor->m_effectManager;
    if (em) sig += std::string(em->getSaveString());
    sig += '|';
    if (auto* level = m_editor->m_level) {
        sig += std::to_string(level->m_audioTrack);
        sig += ':';
        sig += std::to_string(level->m_songID);
        sig += ':';
        sig += std::string(level->m_songIDs);
        sig += ':';
        sig += std::string(level->m_sfxIDs);
    }
    return sig;
}

matjson::Value CollabManager::buildLevelMetaPayload() const {
    auto payload = matjson::makeObject({{"t", "level_settings"}});
    if (!m_editor) return payload;

    if (m_editor->m_levelSettings) {
        payload["settings"] = std::string(m_editor->m_levelSettings->getSaveString());
        auto* s = m_editor->m_levelSettings;
        payload["startMode"] = static_cast<int64_t>(s->m_startMode);
        payload["startSpeed"] = static_cast<int64_t>(static_cast<int>(s->m_startSpeed));
        payload["startMini"] = s->m_startMini;
        payload["startDual"] = s->m_startDual;
        payload["twoPlayer"] = s->m_twoPlayerMode;
        payload["platformer"] = s->m_platformerMode;
        payload["songOffset"] = static_cast<double>(s->m_songOffset);
        payload["bg"] = static_cast<int64_t>(s->m_backgroundIndex);
        payload["gnd"] = static_cast<int64_t>(s->m_groundIndex);
        payload["font"] = static_cast<int64_t>(s->m_fontIndex);
        payload["mg"] = static_cast<int64_t>(s->m_middleGroundIndex);
    }

    GJEffectManager* em = nullptr;
    if (m_editor->m_levelSettings) em = m_editor->m_levelSettings->m_effectManager;
    if (!em) em = m_editor->m_effectManager;
    if (em) payload["colors"] = std::string(em->getSaveString());

    if (auto* level = m_editor->m_level) {
        payload["audioTrack"] = static_cast<int64_t>(level->m_audioTrack);
        payload["songID"] = static_cast<int64_t>(level->m_songID);
        payload["songIDs"] = std::string(level->m_songIDs);
        payload["sfxIDs"] = std::string(level->m_sfxIDs);
    }
    return payload;
}

void CollabManager::sendLevelSettings(bool force) {
    if (m_state != ConnState::Connected || m_clientId <= 0 || m_applyingRemote) return;
    if (!m_editor) return;
    if (!m_isHost && m_permissions.viewOnly) return;
    if (!m_isHost && !m_permissions.allowLevelSettings && !m_permissions.allowSong &&
        !m_permissions.allowColors) {
        return;
    }

    auto sig = captureLevelMetaSignature();
    if (!force && !sig.empty() && sig == m_lastMetaSig) return;
    m_lastMetaSig = sig;

    auto payload = buildLevelMetaPayload();
    m_net.sendJson(payload);
    log::info("[Collab] level meta enviado (settings={} colors={} song={})",
              payload.contains("settings"), payload.contains("colors"),
              payload.contains("songID"));
}

void CollabManager::reconcileLevelMeta() {
    if (!shouldEmit() || !m_editor) return;
    if (!m_isHost && !m_permissions.allowLevelSettings && !m_permissions.allowSong &&
        !m_permissions.allowColors) {
        return;
    }
    sendLevelSettings(false);
}

void CollabManager::applyLevelSettingsSave(std::string const& save) {
    if (save.empty() || !m_editor || !m_editor->m_levelSettings) return;
    auto* live = m_editor->m_levelSettings;
    auto* parsed = LevelSettingsObject::objectFromString(std::string(save));
    if (!parsed) return;

    live->m_startMode = parsed->m_startMode;
    live->m_startSpeed = parsed->m_startSpeed;
    live->m_startMini = parsed->m_startMini;
    live->m_startDual = parsed->m_startDual;
    live->m_mirrorMode = parsed->m_mirrorMode;
    live->m_rotateGameplay = parsed->m_rotateGameplay;
    live->m_twoPlayerMode = parsed->m_twoPlayerMode;
    live->m_platformerMode = parsed->m_platformerMode;
    live->m_songOffset = parsed->m_songOffset;
    live->m_fadeIn = parsed->m_fadeIn;
    live->m_fadeOut = parsed->m_fadeOut;
    live->m_dontReset = parsed->m_dontReset;
    live->m_backgroundIndex = parsed->m_backgroundIndex;
    live->m_groundIndex = parsed->m_groundIndex;
    live->m_fontIndex = parsed->m_fontIndex;
    live->m_middleGroundIndex = parsed->m_middleGroundIndex;
    live->m_startsWithStartPos = parsed->m_startsWithStartPos;
    live->m_isFlipped = parsed->m_isFlipped;
    live->m_reverseGameplay = parsed->m_reverseGameplay;
    live->m_disableStartPos = parsed->m_disableStartPos;
    live->m_targetOrder = parsed->m_targetOrder;
    live->m_targetChannel = parsed->m_targetChannel;
    live->m_guidelineString = parsed->m_guidelineString;
    live->m_guidelinesUpdated = parsed->m_guidelinesUpdated;
    live->m_colorPage = parsed->m_colorPage;
    live->m_groundLineIndex = parsed->m_groundLineIndex;
    live->m_propertykA23 = parsed->m_propertykA23;
    live->m_propertykA24 = parsed->m_propertykA24;
    live->m_noTimePenalty = parsed->m_noTimePenalty;
    live->m_propertykA44 = parsed->m_propertykA44;
    live->m_nextFreeID = parsed->m_nextFreeID;
    live->m_resetCamera = parsed->m_resetCamera;
    live->m_spawnGroup = parsed->m_spawnGroup;
    live->m_allowMultiRotation = parsed->m_allowMultiRotation;
    live->m_enablePlayerSqueeze = parsed->m_enablePlayerSqueeze;
    live->m_fixGravityBug = parsed->m_fixGravityBug;
    live->m_fixNegativeScale = parsed->m_fixNegativeScale;
    live->m_fixRobotJump = parsed->m_fixRobotJump;
    live->m_dynamicLevelHeight = parsed->m_dynamicLevelHeight;
    live->m_sortGroups = parsed->m_sortGroups;
    live->m_fixRadiusCollision = parsed->m_fixRadiusCollision;
    live->m_enable22Changes = parsed->m_enable22Changes;
    live->m_allowStaticRotate = parsed->m_allowStaticRotate;
    live->m_reverseSync = parsed->m_reverseSync;
    live->m_decreaseBoostSlide = parsed->m_decreaseBoostSlide;
    live->m_enableImpulseFix = parsed->m_enableImpulseFix;
}

void CollabManager::applyColorsSave(std::string const& save) {
    if (save.empty() || !m_editor) return;
    GJEffectManager* em = nullptr;
    if (m_editor->m_levelSettings) em = m_editor->m_levelSettings->m_effectManager;
    if (!em) em = m_editor->m_effectManager;
    if (!em) return;
    em->setupFromString(std::string(save));
}

void CollabManager::applySongMeta(matjson::Value const& msg) {
    if (!m_editor || !m_editor->m_level) return;
    auto* level = m_editor->m_level;
    if (msg.contains("audioTrack")) {
        level->m_audioTrack = static_cast<int>(msg["audioTrack"].asInt().unwrapOr(level->m_audioTrack));
    }
    if (msg.contains("songID")) {
        level->m_songID = static_cast<int>(msg["songID"].asInt().unwrapOr(level->m_songID));
    }
    if (msg.contains("songIDs")) {
        level->m_songIDs = std::string(msg["songIDs"].asString().unwrapOr(std::string(level->m_songIDs)));
    }
    if (msg.contains("sfxIDs")) {
        level->m_sfxIDs = std::string(msg["sfxIDs"].asString().unwrapOr(std::string(level->m_sfxIDs)));
    }
}

void CollabManager::handleLevelSettings(matjson::Value const& msg) {
    int from = static_cast<int>(msg["from"].asInt().unwrapOr(0));
    if (from > 0 && from == m_clientId) return;
    if (from > 0) {
        // server enforces allowLevelSettings/allowColors/allowSong; live changes
        // from authorised peers are relayed with their own clientId.
        if (m_peers.find(from) == m_peers.end()) return;
    }
    if (!m_editor) {
        m_pendingLevelMeta = msg;
        m_hasPendingLevelMeta = true;
        return;
    }

    TrackerGuard guard(m_applyingRemote);

    if (msg.contains("settings")) {
        auto save = msg["settings"].asString().unwrapOr("");
        if (!save.empty()) applyLevelSettingsSave(save);
    } else if (m_editor->m_levelSettings) {
        auto* s = m_editor->m_levelSettings;
        if (msg.contains("startMode")) s->m_startMode = static_cast<int>(msg["startMode"].asInt().unwrapOr(s->m_startMode));
        if (msg.contains("startSpeed")) s->m_startSpeed = static_cast<Speed>(static_cast<int>(msg["startSpeed"].asInt().unwrapOr(static_cast<int>(s->m_startSpeed))));
        if (msg.contains("startMini")) s->m_startMini = msg["startMini"].asBool().unwrapOr(s->m_startMini);
        if (msg.contains("startDual")) s->m_startDual = msg["startDual"].asBool().unwrapOr(s->m_startDual);
        if (msg.contains("twoPlayer")) s->m_twoPlayerMode = msg["twoPlayer"].asBool().unwrapOr(s->m_twoPlayerMode);
        if (msg.contains("platformer")) s->m_platformerMode = msg["platformer"].asBool().unwrapOr(s->m_platformerMode);
        if (msg.contains("songOffset")) s->m_songOffset = static_cast<float>(msg["songOffset"].asDouble().unwrapOr(s->m_songOffset));
        if (msg.contains("bg")) s->m_backgroundIndex = static_cast<int>(msg["bg"].asInt().unwrapOr(s->m_backgroundIndex));
        if (msg.contains("gnd")) s->m_groundIndex = static_cast<int>(msg["gnd"].asInt().unwrapOr(s->m_groundIndex));
        if (msg.contains("font")) s->m_fontIndex = static_cast<int>(msg["font"].asInt().unwrapOr(s->m_fontIndex));
        if (msg.contains("mg")) s->m_middleGroundIndex = static_cast<int>(msg["mg"].asInt().unwrapOr(s->m_middleGroundIndex));
    }

    if (msg.contains("colors")) {
        auto colors = msg["colors"].asString().unwrapOr("");
        if (!colors.empty()) applyColorsSave(colors);
    }

    applySongMeta(msg);

    if (m_editor->m_levelSettings) {
        m_editor->levelSettingsUpdated();
    }
    m_lastMetaSig = captureLevelMetaSignature();
}

}
