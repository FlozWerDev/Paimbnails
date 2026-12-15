#include "UserStatusService.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../layers/PaimonHubLayer.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../../utils/SafeText.hpp"
#include "../../../utils/WebHelper.hpp"
#include "../../collab-editor/CollabManager.hpp"
#include "../../collab-editor/CollabPresence.hpp"
#include "../../collab-editor/CollabTypes.hpp"
#include "../../onboarding/WelcomeFlow.hpp"
#include "../../paidraw/PaiDrawManager.hpp"
#include "../../paidraw/PaiDrawUI.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GJGarageLayer.hpp>
#include <Geode/binding/LevelBrowserLayer.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>
#include <Geode/binding/LevelSearchLayer.hpp>
#include <Geode/binding/MenuLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/ProfilePage.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <unordered_set>

#ifdef GEODE_IS_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

using namespace geode::prelude;

namespace paimon::status {

namespace {

std::atomic<bool> s_serviceInitialized{false};

constexpr auto kUserCacheTtl = std::chrono::seconds(15);
constexpr auto kSummaryCacheTtl = std::chrono::seconds(20);
constexpr auto kActivityTickSec = 5.0f;
constexpr auto kMinDetailPushInterval = std::chrono::seconds(8);
constexpr auto kIdleAwayDuration = std::chrono::seconds(300);
constexpr auto kUnfocusedAwayDuration = std::chrono::seconds(60);

int64_t nowEpochSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string currentPlatformName() {
#if defined(GEODE_IS_WINDOWS)
    return "windows";
#elif defined(GEODE_IS_ANDROID)
    return "android";
#elif defined(GEODE_IS_MACOS)
    return "macos";
#elif defined(GEODE_IS_IOS)
    return "ios";
#else
    return "";
#endif
}

std::string baseUrl() {
    return std::string(paimon::collab::kServerBaseUrl);
}

CCScene* activeScene() {
    auto* dir = CCDirector::get();
    if (!dir) return nullptr;
    auto* scene = dir->getRunningScene();
    for (int depth = 0; depth < 4; ++depth) {
        auto* transition = typeinfo_cast<CCTransitionScene*>(scene);
        if (!transition || !transition->m_pInScene || transition->m_pInScene == scene) break;
        scene = transition->m_pInScene;
    }
    return scene;
}

template <typename T>
T* findSceneLayer() {
    auto* scene = activeScene();
    return scene ? scene->getChildByType<T>(0) : nullptr;
}

std::string cleanLabel(std::string const& raw, size_t maxLen) {
    return paimon::text::sanitizeDisplayText(raw, maxLen);
}

bool statusEnabledInSettings() {
    auto* mod = Mod::get();
    return !mod || mod->getSettingValue<bool>("user-status-enabled");
}

bool autoAwayEnabledInSettings() {
    auto* mod = Mod::get();
    return !mod || mod->getSettingValue<bool>("user-status-auto-away");
}

bool sharePrivateLevelsInSettings() {
    auto* mod = Mod::get();
    return mod && mod->getSettingValue<bool>("user-status-share-private-levels");
}

} // namespace

std::string formatRelativeTime(int64_t epochSec, bool es) {
    if (epochSec <= 0) return es ? "Desconocido" : "Unknown";
    int64_t diff = std::max<int64_t>(0, nowEpochSec() - epochSec);
    if (diff < 60) return es ? "hace un momento" : "just now";
    if (diff < 3600) {
        int64_t m = diff / 60;
        return es ? fmt::format("hace {} min", m) : fmt::format("{}m ago", m);
    }
    if (diff < 86400) {
        int64_t h = diff / 3600;
        return es ? fmt::format("hace {} h", h) : fmt::format("{}h ago", h);
    }
    if (diff < 604800) {
        int64_t d = diff / 86400;
        return es ? fmt::format("hace {} d", d) : fmt::format("{}d ago", d);
    }
    if (diff < 2592000) {
        int64_t w = diff / 604800;
        return es ? fmt::format("hace {} sem", w) : fmt::format("{}w ago", w);
    }
    int64_t mo = std::max<int64_t>(1, diff / 2592000);
    return es ? fmt::format("hace {} mes", mo) : fmt::format("{}mo ago", mo);
}

std::string formatAbsoluteTime(int64_t epochSec) {
    if (epochSec <= 0) return "";
    std::time_t t = static_cast<std::time_t>(epochSec);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y-%m-%d %H:%M");
    return oss.str();
}

std::string formatDuration(int64_t seconds, bool es) {
    if (seconds <= 0) return es ? "< 1 min" : "< 1m";
    if (seconds < 60) return es ? "< 1 min" : "< 1m";
    if (seconds < 3600) {
        return es ? fmt::format("{} min", seconds / 60) : fmt::format("{}m", seconds / 60);
    }
    int64_t h = seconds / 3600;
    int64_t m = (seconds % 3600) / 60;
    if (m > 0) return fmt::format("{}h {}m", h, m);
    return fmt::format("{}h", h);
}

void paintStatusBadge(PaimonDrawNode* node, PresenceState state, float radius) {
    if (!node || radius <= 0.f) return;
    auto size = node->getContentSize();
    cocos2d::CCPoint center = (size.width > 0.f && size.height > 0.f)
        ? cocos2d::CCPoint{size.width * 0.5f, size.height * 0.5f}
        : cocos2d::CCPoint{radius, radius};

    node->clear();
    // Subtle dark outer bezel so the indicator pops over light or dark profile headers.
    node->drawSolidCircle(center, radius + 1.0f, {0.06f, 0.07f, 0.09f, 0.90f}, 32);
    ccColor4F fill = stateColor4F(state);
    node->drawSolidCircle(center, radius, fill, 32);

    if (state == PresenceState::Online) {
        node->drawSolidCircle(
            {center.x - radius * 0.28f, center.y + radius * 0.28f},
            std::max(0.7f, radius * 0.24f),
            {0.82f, 1.0f, 0.88f, 0.65f},
            16
        );
    } else if (state == PresenceState::Away) {
        node->drawSolidCircle(
            {center.x - radius * 0.28f, center.y + radius * 0.25f},
            std::max(1.1f, radius * 0.42f),
            {0.10f, 0.11f, 0.14f, 0.92f},
            20
        );
    } else if (state == PresenceState::Dnd) {
        float halfW = radius * 0.48f;
        float barR = std::max(0.65f, radius * 0.18f);
        node->drawSegment(
            {center.x - halfW, center.y},
            {center.x + halfW, center.y},
            barR,
            {0.12f, 0.06f, 0.06f, 0.95f}
        );
    } else {
        node->drawSolidCircle(
            center,
            std::max(1.0f, radius * 0.44f),
            {0.16f, 0.18f, 0.22f, 0.92f},
            24
        );
    }
}

UserStatusService& UserStatusService::get() {
    static auto* instance = new UserStatusService();
    s_serviceInitialized.store(true, std::memory_order_release);
    return *instance;
}

bool UserStatusService::isInitialized() {
    return s_serviceInitialized.load(std::memory_order_acquire);
}

void UserStatusService::loadSavedPrefs() {
    if (m_prefsLoaded) return;
    m_prefsLoaded = true;

    auto* mod = Mod::get();
    if (!mod) return;

    std::string savedState = mod->getSavedValue<std::string>("user-status-state", "online");
    PresenceState parsed = stateFromWire(savedState);
    if (parsed == PresenceState::Offline) parsed = PresenceState::Online;
    m_manualState = parsed;

    m_customText = cleanLabel(mod->getSavedValue<std::string>("user-status-custom-text", ""), 80);
    std::string savedEmoji = mod->getSavedValue<std::string>("user-status-custom-emoji", "");
    m_customEmoji = findMoodPreset(savedEmoji) ? savedEmoji : "";
    m_customExpiresAt = mod->getSavedValue<int64_t>("user-status-custom-expires", 0);
    expireLocalCustomIfNeeded();

    m_privacy.showActivity = mod->getSavedValue<bool>("user-status-show-activity", true);
    m_privacy.showLastSeen = mod->getSavedValue<bool>("user-status-show-last-seen", true);
    m_privacy.allowInvites = mod->getSettingValue<bool>("collab-invites");
    m_privacy.shareCollabJoin = mod->getSavedValue<bool>("user-status-share-collab-join", false);
}

void UserStatusService::savePrefs() const {
    auto* mod = Mod::get();
    if (!mod) return;

    mod->setSavedValue("user-status-state", std::string(stateToWire(m_manualState)));
    mod->setSavedValue("user-status-custom-text", m_customText);
    mod->setSavedValue("user-status-custom-emoji", m_customEmoji);
    mod->setSavedValue("user-status-custom-expires", m_customExpiresAt);
    mod->setSavedValue("user-status-show-activity", m_privacy.showActivity);
    mod->setSavedValue("user-status-show-last-seen", m_privacy.showLastSeen);
    mod->setSavedValue("user-status-share-collab-join", m_privacy.shareCollabJoin);
    mod->setSettingValue("collab-invites", m_privacy.allowInvites);
    paimon::requestDeferredModSave();
}

void UserStatusService::start() {
    if (paimon::isRuntimeShuttingDown()) return;
    loadSavedPrefs();
    if (!statusEnabledInSettings()) return;
    if (!paimon::onboarding::isAccepted()) return;

    auto* acc = GJAccountManager::sharedState();
    if (!acc || acc->m_accountID <= 0) return;

    if (!m_lifetime->load(std::memory_order_acquire)) {
        m_lifetime = std::make_shared<std::atomic<bool>>(true);
    }

    if (!m_started) {
        m_started = true;
        m_lastActivity = captureCurrentActivity();
        m_lastActivityChangeAt = std::chrono::steady_clock::now();
        m_wasFocused = isAppFocused();
        scheduleTick();
    }

    paimon::collab::CollabPresence::get().start();
}

void UserStatusService::ensureStarted() {
    if (!m_started) {
        start();
    } else if (!paimon::collab::CollabPresence::get().isRegistered()) {
        paimon::collab::CollabPresence::get().nudgeRegister();
    }
}

void UserStatusService::shutdown() {
    m_started = false;
    m_tickScheduled = false;
    ++m_tickGen;
    m_lifetime->store(false, std::memory_order_release);
    // Swap out callback maps before destroying captured WeakRef/Ref handles:
    // destroying a WeakRef<CCNode> can synchronously run ~CCNode() -> ~Fields()
    // -> removeSelfStatusListener() re-entrantly.
    decltype(m_inFlightUser) inFlight;
    decltype(m_selfListeners) listeners;
    inFlight.swap(m_inFlightUser);
    listeners.swap(m_selfListeners);
    inFlight.clear();
    listeners.clear();
    paimon::collab::CollabPresence::get().stop();
}

void UserStatusService::onPresenceRegistered() {
    m_lastPushedState = effectiveSelfState();
    m_lastPushedActivity = m_lastActivity;
    m_lastPushAt = std::chrono::steady_clock::now();
    if (auto* acc = GJAccountManager::sharedState(); acc && acc->m_accountID > 0) {
        invalidateUserCache(acc->m_accountID);
    }
    notifySelfListeners();
}

StatusPrivacy UserStatusService::privacy() const {
    StatusPrivacy p = m_privacy;
    if (auto* mod = Mod::get()) {
        p.allowInvites = mod->getSettingValue<bool>("collab-invites");
    }
    return p;
}

PresenceState UserStatusService::effectiveSelfState() const {
    if (m_manualState == PresenceState::Online && m_autoAwayActive) {
        return PresenceState::Away;
    }
    return m_manualState;
}

bool UserStatusService::suppressesIncomingInvites() const {
    auto st = effectiveSelfState();
    return st == PresenceState::Dnd || st == PresenceState::Invisible || !privacy().allowInvites;
}

void UserStatusService::expireLocalCustomIfNeeded() {
    if (m_customExpiresAt > 0 && nowEpochSec() >= m_customExpiresAt) {
        m_customText.clear();
        m_customEmoji.clear();
        m_customExpiresAt = 0;
    }
}

matjson::Value UserStatusService::buildRegisterPayload(int accountID, std::string const& username) {
    loadSavedPrefs();
    expireLocalCustomIfNeeded();
    m_lastActivity = captureCurrentActivity();

    int64_t remainingSec = 0;
    if (m_customExpiresAt > 0) {
        remainingSec = std::max<int64_t>(1, m_customExpiresAt - nowEpochSec());
    }

    std::string modVer;
    if (auto* mod = Mod::get()) {
        modVer = mod->getVersion().toNonVString();
    }

    auto actJson = m_lastActivity.toJson();
    return matjson::makeObject({
        {"accountID", static_cast<int64_t>(accountID)},
        {"username", username},
        {"state", std::string(stateToWire(effectiveSelfState()))},
        {"customText", m_customText},
        {"customEmoji", m_customEmoji},
        {"customExpiresInSec", remainingSec},
        {"activity", actJson},
        {"privacy", privacy().toJson()},
        {"platform", currentPlatformName()},
        {"modVersion", modVer},
    });
}

void UserStatusService::setManualState(PresenceState state) {
    loadSavedPrefs();
    if (state == PresenceState::Offline) state = PresenceState::Online;
    m_manualState = state;
    m_autoAwayActive = false;
    m_lastActivityChangeAt = std::chrono::steady_clock::now();
    m_unfocusedSince = {};
    savePrefs();
    if (auto* acc = GJAccountManager::sharedState(); acc && acc->m_accountID > 0) {
        invalidateUserCache(acc->m_accountID);
    }
    notifySelfListeners();
    pushStatusUpdate(true);
}

void UserStatusService::setCustomStatus(std::string text, std::string emoji, int64_t expiresInSec) {
    loadSavedPrefs();
    m_customText = cleanLabel(text, 80);
    m_customEmoji = findMoodPreset(emoji) ? emoji : "";
    if (m_customText.empty() && m_customEmoji.empty()) {
        m_customExpiresAt = 0;
    } else if (expiresInSec > 0) {
        m_customExpiresAt = nowEpochSec() + std::min<int64_t>(expiresInSec, 7 * 86400);
    } else {
        m_customExpiresAt = 0;
    }
    savePrefs();
    if (auto* acc = GJAccountManager::sharedState(); acc && acc->m_accountID > 0) {
        invalidateUserCache(acc->m_accountID);
    }
    notifySelfListeners();
    pushStatusUpdate(true);
}

void UserStatusService::clearCustomStatus() {
    setCustomStatus("", "", 0);
}

void UserStatusService::setPrivacy(StatusPrivacy const& nextPrivacy) {
    loadSavedPrefs();
    m_privacy = nextPrivacy;
    savePrefs();
    if (auto* acc = GJAccountManager::sharedState(); acc && acc->m_accountID > 0) {
        invalidateUserCache(acc->m_accountID);
    }
    notifySelfListeners();
    pushStatusUpdate(true);
}

UserStatusInfo UserStatusService::getLocalSelfStatus() const {
    UserStatusInfo info;
    auto* acc = GJAccountManager::sharedState();
    info.accountID = acc ? acc->m_accountID : 0;
    info.username = acc ? std::string(acc->m_username) : "";
    info.selfState = effectiveSelfState();
    info.state = info.selfState;
    info.online = info.accountID > 0 && paimon::collab::CollabPresence::get().isRegistered() &&
                  info.selfState != PresenceState::Invisible;
    info.lastSeen = nowEpochSec();
    info.customText = m_customText;
    info.customEmoji = m_customEmoji;
    info.customExpiresAt = m_customExpiresAt;
    info.activity = m_lastActivity;
    info.privacy = privacy();
    info.acceptsInvites = info.privacy.allowInvites &&
                          info.selfState != PresenceState::Dnd &&
                          info.selfState != PresenceState::Invisible;
    info.platform = currentPlatformName();
    if (auto* mod = Mod::get()) {
        info.modVersion = mod->getVersion().toNonVString();
    }
    info.isSelf = true;
    return info;
}

uint64_t UserStatusService::addSelfStatusListener(SelfStatusListener cb) {
    if (!cb || paimon::isRuntimeShuttingDown() || !m_lifetime->load(std::memory_order_acquire)) {
        return 0;
    }
    uint64_t id = m_nextListenerId++;
    m_selfListeners[id] = std::move(cb);
    return id;
}

void UserStatusService::removeSelfStatusListener(uint64_t id) {
    if (id == 0) return;
    auto it = m_selfListeners.find(id);
    if (it == m_selfListeners.end()) return;
    auto removed = std::move(it->second);
    m_selfListeners.erase(it);
}

void UserStatusService::notifySelfListeners() {
    if (m_selfListeners.empty()) return;
    auto snapshot = getLocalSelfStatus();
    std::vector<SelfStatusListener> copy;
    copy.reserve(m_selfListeners.size());
    for (auto const& [_, fn] : m_selfListeners) {
        if (fn) copy.push_back(fn);
    }
    for (auto const& fn : copy) {
        fn(snapshot);
    }
}

void UserStatusService::scheduleTick() {
    if (!m_started || m_tickScheduled || paimon::isRuntimeShuttingDown()) return;
    m_tickScheduled = true;
    uint64_t gen = m_tickGen;
    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    paimon::scheduleMainThreadDelay(kActivityTickSec, [this, lifetime, gen]() {
        m_tickScheduled = false;
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
        if (!m_started || gen != m_tickGen) return;
        tickActivity();
        scheduleTick();
    });
}

bool UserStatusService::isAppFocused() const {
#ifdef GEODE_IS_WINDOWS
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid == GetCurrentProcessId();
#else
    return true;
#endif
}

UserActivity UserStatusService::captureCurrentActivity() const {
    UserActivity act;
    bool const sharePrivate = sharePrivateLevelsInSettings();

    auto& collab = paimon::collab::CollabManager::get();
    if (collab.connected()) {
        act.kind = "collab";
        act.label = "Collab Editor";
        if (auto* hostLvl = collab.hostLevel()) {
            bool sensitive = hostLvl->m_unlisted || hostLvl->m_levelType == GJLevelType::Editor;
            if (!sensitive || sharePrivate) {
                act.levelName = cleanLabel(std::string(hostLvl->m_levelName), 64);
                if (hostLvl->m_levelID.value() > 0 && !sensitive) {
                    act.levelId = hostLvl->m_levelID.value();
                }
            }
        } else if (auto* ed = collab.editor(); ed && ed->m_level) {
            bool sensitive = ed->m_level->m_unlisted || ed->m_level->m_levelType == GJLevelType::Editor;
            if (!sensitive || sharePrivate) {
                act.levelName = cleanLabel(std::string(ed->m_level->m_levelName), 64);
            }
        }
        int peers = collab.peerCount();
        act.collabPeers = std::max(1, peers);
        act.detail = fmt::format("{} peers", act.collabPeers);
        if (privacy().shareCollabJoin) {
            act.collabRoom = collab.roomCode();
        }
        return act;
    }

    if (auto* play = findSceneLayer<PlayLayer>()) {
        act.kind = "playing";
        auto* level = play->m_level;
        bool platformer = level && level->isPlatformer();
        act.mode = platformer ? "platformer" : (play->m_isPracticeMode ? "practice" : "normal");
        act.label = play->m_isPracticeMode ? "Practicing" : "Playing";
        if (level) {
            bool sensitive = level->m_unlisted || level->m_levelType == GJLevelType::Editor;
            if (!sensitive || sharePrivate) {
                act.levelName = cleanLabel(std::string(level->m_levelName), 64);
                if (!sensitive && level->m_levelID.value() > 0) {
                    act.levelId = level->m_levelID.value();
                }
            } else {
                act.levelName = "Private level";
            }
        }
        if (!platformer) {
            float progress = play->getCurrentPercent();
            if (std::isfinite(progress)) {
                act.percent = static_cast<int>(std::clamp(progress, 0.f, 100.f));
            }
        }
        if (play->m_hasCompletedLevel) {
            act.detail = "Completed";
        } else if (play->m_isPaused) {
            act.detail = "Paused";
        } else if (act.percent >= 0) {
            act.detail = fmt::format("{}% ({})", act.percent, act.mode);
        } else {
            act.detail = act.mode;
        }
        return act;
    }

    if (auto* editor = findSceneLayer<LevelEditorLayer>()) {
        act.kind = "editing";
        bool testing = editor->m_playbackMode != PlaybackMode::Not;
        act.mode = testing ? "playtest" : "editor";
        act.label = testing ? "Editor playtest" : "Editing level";
        if (auto* level = editor->m_level) {
            bool sensitive = level->m_unlisted || level->m_levelType == GJLevelType::Editor;
            if (!sensitive || sharePrivate) {
                act.levelName = cleanLabel(std::string(level->m_levelName), 64);
                if (!sensitive && level->m_levelID.value() > 0) {
                    act.levelId = level->m_levelID.value();
                }
            }
        }
        if (editor->m_objects) {
            act.detail = fmt::format("{} objects", editor->m_objects->count());
        }
        return act;
    }

    if (findSceneLayer<paidraw::PaiDrawGameLayer>() ||
        findSceneLayer<paidraw::PaiDrawRoomLayer>() ||
        findSceneLayer<paidraw::PaiDrawLobbyLayer>() ||
        findSceneLayer<paidraw::PaiDrawResultsLayer>()) {
        act.kind = "paidraw";
        act.label = "PaiDraw";
        return act;
    }

    if (findSceneLayer<PaimonHubLayer>()) {
        act.kind = "hub";
        act.label = "Paimon Hub";
        return act;
    }

    if (findSceneLayer<GJGarageLayer>()) {
        act.kind = "garage";
        act.label = "Icon Garage";
        return act;
    }

    if (auto* info = findSceneLayer<LevelInfoLayer>()) {
        act.kind = "browsing";
        act.label = "Viewing level";
        if (info->m_level && !info->m_level->m_unlisted && info->m_level->m_levelType != GJLevelType::Editor) {
            act.levelName = cleanLabel(std::string(info->m_level->m_levelName), 64);
            if (info->m_level->m_levelID.value() > 0) {
                act.levelId = info->m_level->m_levelID.value();
            }
        }
        return act;
    }

    if (findSceneLayer<LevelBrowserLayer>() || findSceneLayer<LevelSearchLayer>()) {
        act.kind = "browsing";
        act.label = "Browsing levels";
        return act;
    }

    if (findSceneLayer<ProfilePage>()) {
        act.kind = "profile";
        act.label = "Viewing profile";
        return act;
    }

    if (findSceneLayer<MenuLayer>()) {
        act.kind = "menu";
        act.label = "Main Menu";
        return act;
    }

    act.kind = "other";
    act.label = "In Geometry Dash";
    return act;
}

void UserStatusService::tickActivity() {
    auto nowTp = std::chrono::steady_clock::now();

    if (m_customExpiresAt > 0 && nowEpochSec() >= m_customExpiresAt) {
        m_customText.clear();
        m_customEmoji.clear();
        m_customExpiresAt = 0;
        savePrefs();
        notifySelfListeners();
    }

    UserActivity next = captureCurrentActivity();
    if (!next.sameMeaningAs(m_lastActivity)) {
        if (next.kind != m_lastActivity.kind || next.levelId != m_lastActivity.levelId ||
            next.levelName != m_lastActivity.levelName) {
            next.startedAt = nowEpochSec();
        } else {
            next.startedAt = m_lastActivity.startedAt > 0 ? m_lastActivity.startedAt : nowEpochSec();
        }
        m_lastActivity = next;
        m_lastActivityChangeAt = nowTp;
    }

    bool focused = isAppFocused();
    if (!focused) {
        if (m_wasFocused) m_unfocusedSince = nowTp;
    } else {
        m_unfocusedSince = {};
        if (!m_wasFocused) m_lastActivityChangeAt = nowTp;
    }
    m_wasFocused = focused;

    bool nextAutoAway = false;
    if (autoAwayEnabledInSettings() && m_manualState == PresenceState::Online) {
        bool unfocusedTooLong = !focused && m_unfocusedSince.time_since_epoch().count() > 0 &&
                                (nowTp - m_unfocusedSince >= kUnfocusedAwayDuration);
        bool idleTooLong = (nowTp - m_lastActivityChangeAt >= kIdleAwayDuration);
        nextAutoAway = unfocusedTooLong || idleTooLong;
    }

    bool autoAwayChanged = (nextAutoAway != m_autoAwayActive);
    m_autoAwayActive = nextAutoAway;
    if (autoAwayChanged) {
        if (auto* acc = GJAccountManager::sharedState(); acc && acc->m_accountID > 0) {
            invalidateUserCache(acc->m_accountID);
        }
        notifySelfListeners();
    }

    auto effState = effectiveSelfState();
    bool stateChanged = (effState != m_lastPushedState);
    bool bucketChanged = !m_lastActivity.sameBucketAs(m_lastPushedActivity);
    bool detailChanged = !m_lastActivity.sameMeaningAs(m_lastPushedActivity);

    if (stateChanged || bucketChanged) {
        pushStatusUpdate(true);
    } else if (detailChanged && (nowTp - m_lastPushAt >= kMinDetailPushInterval)) {
        pushStatusUpdate(false);
    }
}

void UserStatusService::pushStatusUpdate(bool force) {
    if (!m_started || paimon::isRuntimeShuttingDown()) return;
    auto& presence = paimon::collab::CollabPresence::get();
    if (!presence.isRegistered() || presence.accountId() <= 0 || presence.token().empty()) {
        return;
    }

    auto nowTp = std::chrono::steady_clock::now();
    if (!force && (nowTp - m_lastPushAt < kMinDetailPushInterval)) return;

    expireLocalCustomIfNeeded();
    int64_t remainingSec = 0;
    if (m_customExpiresAt > 0) {
        remainingSec = std::max<int64_t>(1, m_customExpiresAt - nowEpochSec());
    }

    auto effState = effectiveSelfState();
    auto body = matjson::makeObject({
        {"accountID", static_cast<int64_t>(presence.accountId())},
        {"state", std::string(stateToWire(effState))},
        {"customText", m_customText},
        {"customEmoji", m_customEmoji},
        {"customExpiresInSec", remainingSec},
        {"activity", m_lastActivity.toJson()},
        {"privacy", privacy().toJson()},
    });

    auto pushedState = effState;
    auto pushedActivity = m_lastActivity;

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(10));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + presence.token());
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    int selfAcc = presence.accountId();
    WebHelper::dispatch(std::move(req), "POST", baseUrl() + "/api/status/update",
        [this, lifetime, selfAcc, nowTp, pushedState, pushedActivity](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            if (!res.ok()) {
                if (res.code() == 401) {
                    paimon::collab::CollabPresence::get().reregister();
                }
                return;
            }
            m_lastPushAt = nowTp;
            m_lastPushedState = pushedState;
            m_lastPushedActivity = pushedActivity;
            if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
                auto val = parsed.unwrap();
                if (val.contains("status") && val["status"].isObject()) {
                    auto info = UserStatusInfo::fromJson(val["status"]);
                    if (info.accountID > 0) {
                        m_userCache[info.accountID] = {info, std::chrono::steady_clock::now()};
                    }
                } else {
                    invalidateUserCache(selfAcc);
                }
            }
        });
}

std::optional<UserStatusInfo> UserStatusService::getCachedStatus(int accountID) const {
    auto it = m_userCache.find(accountID);
    if (it == m_userCache.end()) return std::nullopt;
    if (std::chrono::steady_clock::now() - it->second.fetchedAt > kUserCacheTtl) {
        return std::nullopt;
    }
    return it->second.info;
}

void UserStatusService::invalidateUserCache(int accountID) {
    m_userCache.erase(accountID);
}

void UserStatusService::getUserStatus(int accountID, StatusCallback cb, bool forceRefresh) {
    if (accountID <= 0) {
        UserStatusInfo offline;
        offline.accountID = accountID;
        if (cb) cb(false, offline);
        return;
    }

    if (!forceRefresh) {
        if (auto cached = getCachedStatus(accountID)) {
            if (cb) cb(true, *cached);
            return;
        }
    }

    auto& waiters = m_inFlightUser[accountID];
    bool alreadyInFlight = !waiters.empty();
    if (cb) waiters.push_back(std::move(cb));
    if (alreadyInFlight) return;

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(10));
    auto& presence = paimon::collab::CollabPresence::get();
    if (presence.isRegistered() && presence.accountId() == accountID && !presence.token().empty()) {
        req.header("Authorization", "Bearer " + presence.token());
    }

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    std::string url = baseUrl() + fmt::format("/api/status/user?accountID={}", accountID);
    WebHelper::dispatch(std::move(req), "GET", url,
        [this, lifetime, accountID](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;

            std::vector<StatusCallback> callbacks;
            if (auto it = m_inFlightUser.find(accountID); it != m_inFlightUser.end()) {
                callbacks = std::move(it->second);
                m_inFlightUser.erase(it);
            }

            UserStatusInfo info;
            info.accountID = accountID;
            bool ok = false;
            if (res.ok()) {
                if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
                    info = UserStatusInfo::fromJson(parsed.unwrap());
                    if (info.accountID <= 0) info.accountID = accountID;
                    m_userCache[accountID] = {info, std::chrono::steady_clock::now()};
                    ok = true;
                }
            }
            for (auto& fn : callbacks) {
                if (fn) fn(ok, info);
            }
        });
}

void UserStatusService::getBatchStatuses(
    std::vector<int> const& accountIDs,
    BatchCallback cb,
    bool forceRefresh
) {
    std::unordered_map<int, UserStatusInfo> resolved;
    std::vector<int> missing;
    std::unordered_set<int> seen;

    auto nowTp = std::chrono::steady_clock::now();
    for (int id : accountIDs) {
        if (id <= 0 || !seen.insert(id).second) continue;
        if (!forceRefresh) {
            if (auto it = m_userCache.find(id);
                it != m_userCache.end() && (nowTp - it->second.fetchedAt <= kUserCacheTtl)) {
                resolved[id] = it->second.info;
                continue;
            }
        }
        missing.push_back(id);
    }

    if (missing.empty()) {
        if (cb) cb(true, resolved, m_cachedSummary);
        return;
    }

    if (missing.size() > 100) missing.resize(100);

    std::vector<matjson::Value> idArray;
    idArray.reserve(missing.size());
    for (int id : missing) idArray.emplace_back(static_cast<int64_t>(id));

    auto body = matjson::makeObject({{"accountIDs", matjson::Value(std::move(idArray))}});
    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(12));
    req.header("Content-Type", "application/json");
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    WebHelper::dispatch(std::move(req), "POST", baseUrl() + "/api/status/batch",
        [this, lifetime, resolved = std::move(resolved), cb = std::move(cb)](web::WebResponse res) mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;

            bool ok = false;
            auto fetchTp = std::chrono::steady_clock::now();
            if (res.ok()) {
                if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
                    auto root = parsed.unwrap();
                    if (root["summary"].isObject()) {
                        m_cachedSummary = ServerStatusSummary::fromJson(root["summary"]);
                        m_summaryFetchedAt = fetchTp;
                    }
                    if (root["statuses"].isObject()) {
                        for (auto const& [k, v] : root["statuses"]) {
                            UserStatusInfo info = UserStatusInfo::fromJson(v);
                            int id = info.accountID;
                            if (id <= 0) {
                                id = geode::utils::numFromString<int>(k).unwrapOr(0);
                                info.accountID = id;
                            }
                            if (id > 0) {
                                m_userCache[id] = {info, fetchTp};
                                resolved[id] = std::move(info);
                            }
                        }
                        ok = true;
                    }
                }
            }
            if (cb) cb(ok, resolved, m_cachedSummary);
        });
}

void UserStatusService::getSummary(SummaryCallback cb, bool forceRefresh) {
    auto nowTp = std::chrono::steady_clock::now();
    if (!forceRefresh && m_summaryFetchedAt.time_since_epoch().count() > 0 &&
        (nowTp - m_summaryFetchedAt <= kSummaryCacheTtl)) {
        if (cb) cb(true, m_cachedSummary);
        return;
    }

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(10));
    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    WebHelper::dispatch(std::move(req), "GET", baseUrl() + "/api/status/summary",
        [this, lifetime, cb = std::move(cb)](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;

            bool ok = false;
            if (res.ok()) {
                if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
                    m_cachedSummary = ServerStatusSummary::fromJson(parsed.unwrap());
                    m_summaryFetchedAt = std::chrono::steady_clock::now();
                    ok = true;
                }
            }
            if (cb) cb(ok, m_cachedSummary);
        });
}

} // namespace paimon::status
