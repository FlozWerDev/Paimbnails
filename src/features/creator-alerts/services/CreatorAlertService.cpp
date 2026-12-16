#include "CreatorAlertService.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/WebHelper.hpp"
#include "../../collab-editor/CollabPresence.hpp"
#include "../../collab-editor/CollabTypes.hpp"
#include "../../onboarding/WelcomeFlow.hpp"
#include "../../user-status/services/UserStatusService.hpp"
#include "../../../utils/ActivePauseLayer.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../ui/CreatorAlertToast.hpp"

#include <Geode/binding/EditorPauseLayer.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <fmt/format.h>
#include <algorithm>

using namespace geode::prelude;

namespace paimon::creatoralerts {

namespace {

std::atomic<bool> s_initialized{false};

constexpr auto kProfileCacheTtl = std::chrono::seconds(20);
constexpr size_t kMaxPendingAlerts = 12;
constexpr size_t kMaxSeenIds = 256;
constexpr int64_t kMaxAlertAgeSec = 1800; // 30 min

int64_t nowEpochSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();
}

std::string baseUrl() {
    return std::string(paimon::collab::kServerBaseUrl);
}

bool alertsEnabled() {
    auto* mod = Mod::get();
    return !mod || mod->getSettingValue<bool>("creator-alerts-enabled");
}

bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

std::string extractErrorMessage(web::WebResponse const& res, char const* fallback) {
    if (auto parsed = matjson::parse(res.string().unwrapOr(""))) {
        auto const& root = parsed.unwrap();
        if (root.contains("error") && root["error"].isObject()) {
            std::string msg = root["error"]["message"].asString().unwrapOr("");
            if (!msg.empty()) return msg;
        }
    }
    return fallback ? std::string(fallback) : std::string("Request failed");
}

} // namespace

CreatorAlertService& CreatorAlertService::get() {
    static auto* instance = new CreatorAlertService();
    s_initialized.store(true, std::memory_order_release);
    return *instance;
}

bool CreatorAlertService::isInitialized() {
    return s_initialized.load(std::memory_order_acquire);
}

void CreatorAlertService::start() {
    if (paimon::isRuntimeShuttingDown()) return;
    if (!alertsEnabled()) return;
    if (!paimon::onboarding::isAccepted()) return;

    auto* acc = GJAccountManager::sharedState();
    if (!acc || acc->m_accountID <= 0) return;

    if (!m_lifetime->load(std::memory_order_acquire)) {
        m_lifetime = std::make_shared<std::atomic<bool>>(true);
    }
    m_started = true;
    paimon::collab::CollabPresence::get().start();
}

void CreatorAlertService::shutdown() {
    m_started = false;
    m_toastActive = false;
    m_pumpScheduled = false;
    ++m_gen;
    m_lifetime->store(false, std::memory_order_release);
    m_pendingAlerts.clear();
    m_profileCache.clear();
}

void CreatorAlertService::onPresenceRegistered() {
    if (paimon::isRuntimeShuttingDown() || !alertsEnabled()) return;
    if (!m_started) m_started = true;

    auto* mod = Mod::get();
    bool const checkLaunch = !mod || mod->getSettingValue<bool>("creator-alerts-on-launch");
    if (!checkLaunch || m_launchFeedChecked) return;
    m_launchFeedChecked = true;

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    fetchFeed(true, [this, lifetime](bool ok, std::vector<CreatorAlertEvent>, std::vector<CreatorAlertEvent> liveNow, std::string const&) {
        if (!ok || paimon::isRuntimeShuttingDown()) return;
        if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
        for (auto const& ev : liveNow) {
            enqueueAlert(ev);
        }
    });
}

void CreatorAlertService::onIncomingAlert(matjson::Value const& msg) {
    if (paimon::isRuntimeShuttingDown() || !alertsEnabled()) return;
    auto ev = parseAlertEvent(msg);
    if (ev.creatorAccountID <= 0) return;

    // Update cached profile live state if present
    if (auto it = m_profileCache.find(ev.creatorAccountID); it != m_profileCache.end()) {
        auto idx = platformIndex(ev.platform);
        if (ev.isLive) {
            it->second.data.liveState[idx].isLive = true;
            it->second.data.liveState[idx].title = ev.title;
            it->second.data.liveState[idx].category = ev.category;
            it->second.data.liveState[idx].viewers = ev.viewers;
            if (!ev.url.empty()) it->second.data.liveState[idx].url = ev.url;
        }
    }

    enqueueAlert(std::move(ev));
}

bool CreatorAlertService::canDisplayNow() {
    if (paimon::isRuntimeShuttingDown() || !alertsEnabled()) return false;
    if (paimon::isCaptureInProgress()) return false;

    auto* mod = Mod::get();
    bool const respectDnd = !mod || mod->getSettingValue<bool>("creator-alerts-respect-dnd");
    if (respectDnd && paimon::status::UserStatusService::isInitialized()) {
        if (paimon::status::UserStatusService::get().getLocalSelfStatus().state == paimon::status::PresenceState::Dnd) {
            return false;
        }
    }

    if (auto* play = paimon::getLivePlayLayer()) {
        bool const allowPause = !mod || mod->getSettingValue<bool>("creator-alerts-in-pause");
        if (!allowPause) return false;
        if (!play->m_isPaused || paimon::findOpenPauseLayerInScene() == nullptr) {
            return false;
        }
    }

    if (LevelEditorLayer::get()) {
        bool const allowEditor = mod && mod->getSettingValue<bool>("creator-alerts-in-editor");
        if (!allowEditor) {
            auto* scene = CCDirector::get() ? CCDirector::get()->getRunningScene() : nullptr;
            bool const hasEditorPause = paimon::safeGetChildByType<EditorPauseLayer>(scene, 0) != nullptr;
            if (!hasEditorPause) return false;
        }
    }

    return true;
}

void CreatorAlertService::showPreviewAlert() {
    if (paimon::isRuntimeShuttingDown()) return;
    auto* acc = GJAccountManager::sharedState();
    CreatorAlertEvent demo;
    demo.eventId = fmt::format("preview:{}", nowEpochSec());
    demo.creatorAccountID = acc ? acc->m_accountID : 1;
    demo.creatorName = (acc && !acc->m_username.empty()) ? std::string(acc->m_username) : "flozwer";
    demo.platform = Platform::Twitch;
    demo.isLive = true;
    demo.handle = demo.creatorName;
    demo.title = isSpanish()
        ? "Creando nuevo nivel en directo!"
        : "Building a new Geometry Dash level live!";
    demo.viewers = 128;
    demo.url = platformProfileUrl(Platform::Twitch, demo.handle);
    demo.timestamp = nowEpochSec();

    m_toastActive = true;
    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    uint64_t const gen = m_gen;
    if (!CreatorAlertToast::present(demo, true, [this, lifetime, gen]() {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            if (gen != m_gen) return;
            m_toastActive = false;
            scheduleQueuePump(0.5f);
        })) {
        m_toastActive = false;
    }
}

bool CreatorAlertService::markSeen(std::string const& eventId) {
    if (eventId.empty()) return true;
    if (m_seenEventIds.contains(eventId)) return false;
    if (m_seenOrder.size() >= kMaxSeenIds) {
        m_seenEventIds.erase(m_seenOrder.front());
        m_seenOrder.pop_front();
    }
    m_seenEventIds.insert(eventId);
    m_seenOrder.push_back(eventId);
    return true;
}

void CreatorAlertService::enqueueAlert(CreatorAlertEvent ev) {
    if (!alertsEnabled() || paimon::isRuntimeShuttingDown()) return;
    if (!markSeen(ev.eventId)) return;
    if (ev.timestamp <= 0) ev.timestamp = nowEpochSec();
    if (m_pendingAlerts.size() >= kMaxPendingAlerts) {
        m_pendingAlerts.pop_front();
    }
    m_pendingAlerts.push_back(std::move(ev));
    pumpPendingQueue();
}

void CreatorAlertService::scheduleQueuePump(float delaySec) {
    if (m_pumpScheduled || m_pendingAlerts.empty() || paimon::isRuntimeShuttingDown()) return;
    m_pumpScheduled = true;
    uint64_t const gen = m_gen;
    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    paimon::scheduleMainThreadDelay(delaySec, [this, lifetime, gen]() {
        m_pumpScheduled = false;
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
        if (gen != m_gen) return;
        pumpPendingQueue();
    });
}

void CreatorAlertService::pumpPendingQueue() {
    if (paimon::isRuntimeShuttingDown() || !alertsEnabled()) return;

    int64_t const cutoff = nowEpochSec() - kMaxAlertAgeSec;
    while (!m_pendingAlerts.empty() && m_pendingAlerts.front().timestamp < cutoff) {
        m_pendingAlerts.pop_front();
    }
    if (m_pendingAlerts.empty() || m_toastActive) return;

    if (!canDisplayNow()) {
        scheduleQueuePump(0.5f);
        return;
    }

    auto ev = std::move(m_pendingAlerts.front());
    m_pendingAlerts.pop_front();
    m_toastActive = true;

    uint64_t const gen = m_gen;
    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    auto* toast = CreatorAlertToast::present(ev, false, [this, lifetime, gen]() {
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
        if (gen != m_gen) return;
        m_toastActive = false;
        if (!m_pendingAlerts.empty()) {
            scheduleQueuePump(0.55f);
        }
    });
    if (!toast) {
        m_toastActive = false;
    }
}

std::optional<CreatorProfileData> CreatorAlertService::peekCachedProfile(int accountID) const {
    auto it = m_profileCache.find(accountID);
    if (it == m_profileCache.end()) return std::nullopt;
    if (std::chrono::steady_clock::now() - it->second.fetchedAt > kProfileCacheTtl) {
        return std::nullopt;
    }
    return it->second.data;
}

void CreatorAlertService::invalidateProfileCache(int accountID) {
    m_profileCache.erase(accountID);
}

void CreatorAlertService::fetchProfile(int accountID, bool forceRefresh, ProfileCallback cb) {
    if (accountID <= 0) {
        if (cb) cb(false, {}, "Invalid accountID");
        return;
    }
    if (!forceRefresh) {
        if (auto cached = peekCachedProfile(accountID)) {
            if (cb) cb(true, *cached, "");
            return;
        }
    }

    auto const& presence = paimon::collab::CollabPresence::get();
    int const viewerID = presence.accountId();
    std::string const token = presence.token();
    if (token.empty()) {
        paimon::collab::CollabPresence::get().nudgeRegister();
    }

    std::string url = baseUrl() + fmt::format("/api/creators/profile?accountID={}", accountID);
    if (viewerID > 0) url += fmt::format("&viewerID={}", viewerID);
    if (forceRefresh) url += "&refresh=1";

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(12));
    if (!token.empty()) req.header("Authorization", "Bearer " + token);

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    WebHelper::dispatch(std::move(req), "GET", url,
        [this, lifetime, accountID, cb = std::move(cb)](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            if (!res.ok()) {
                if (cb) cb(false, {}, extractErrorMessage(res, isSpanish() ? "Error de conexion" : "Connection failed"));
                return;
            }
            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (!parsed) {
                if (cb) cb(false, {}, "Invalid server response");
                return;
            }
            auto data = parseProfileResponse(parsed.unwrap());
            m_profileCache[accountID] = {data, std::chrono::steady_clock::now()};
            if (cb) cb(true, std::move(data), "");
        });
}

void CreatorAlertService::saveOwnProfile(std::array<std::string, kPlatformCount> const& handles, ProfileCallback cb) {
    auto* acc = GJAccountManager::sharedState();
    int const accountID = acc ? acc->m_accountID : 0;
    std::string const username = acc ? std::string(acc->m_username) : "";
    auto const& presence = paimon::collab::CollabPresence::get();
    std::string const token = presence.token();

    if (accountID <= 0 || token.empty()) {
        paimon::collab::CollabPresence::get().nudgeRegister();
        if (cb) {
            cb(false, {}, isSpanish()
                ? "Conectando con el servidor akiomae... intenta en un segundo."
                : "Connecting to akiomae server... try again in a second.");
        }
        return;
    }

    auto socials = matjson::makeObject({
        {"twitch", handles[platformIndex(Platform::Twitch)]},
        {"kick", handles[platformIndex(Platform::Kick)]},
        {"tiktok", handles[platformIndex(Platform::TikTok)]},
        {"youtube", handles[platformIndex(Platform::YouTube)]},
    });
    auto body = matjson::makeObject({
        {"accountID", static_cast<int64_t>(accountID)},
        {"username", username},
        {"socials", std::move(socials)},
    });

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(12));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + token);
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    WebHelper::dispatch(std::move(req), "POST", baseUrl() + "/api/creators/profile",
        [this, lifetime, accountID, cb = std::move(cb)](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            if (!res.ok()) {
                if (res.code() == 401) paimon::collab::CollabPresence::get().reregister();
                if (cb) cb(false, {}, extractErrorMessage(res, isSpanish() ? "No se pudo guardar" : "Could not save"));
                return;
            }
            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (!parsed) {
                if (cb) cb(false, {}, "Invalid server response");
                return;
            }
            auto data = parseProfileResponse(parsed.unwrap());
            m_profileCache[accountID] = {data, std::chrono::steady_clock::now()};
            if (cb) cb(true, std::move(data), "");
        });
}

void CreatorAlertService::saveSubscription(
    int creatorAccountID,
    std::string const& creatorName,
    bool muted,
    std::array<PlatformSub, kPlatformCount> const& platforms,
    SubscribeCallback cb
) {
    auto* acc = GJAccountManager::sharedState();
    int const accountID = acc ? acc->m_accountID : 0;
    std::string const token = paimon::collab::CollabPresence::get().token();

    if (accountID <= 0 || token.empty()) {
        paimon::collab::CollabPresence::get().nudgeRegister();
        if (cb) {
            cb(false, false, 0, isSpanish()
                ? "Conectando con akiomae... intenta en un segundo."
                : "Connecting to akiomae... try again in a second.");
        }
        return;
    }

    auto makePlat = [&](Platform p) {
        auto const& sub = platforms[platformIndex(p)];
        return matjson::makeObject({{"live", sub.live}, {"upload", sub.upload}});
    };
    auto platsObj = matjson::makeObject({
        {"twitch", makePlat(Platform::Twitch)},
        {"kick", makePlat(Platform::Kick)},
        {"tiktok", makePlat(Platform::TikTok)},
        {"youtube", makePlat(Platform::YouTube)},
    });
    auto body = matjson::makeObject({
        {"accountID", static_cast<int64_t>(accountID)},
        {"creatorAccountID", static_cast<int64_t>(creatorAccountID)},
        {"creatorName", creatorName},
        {"muted", muted},
        {"platforms", std::move(platsObj)},
    });

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(12));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + token);
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    WebHelper::dispatch(std::move(req), "POST", baseUrl() + "/api/creators/subscribe",
        [this, lifetime, creatorAccountID, cb = std::move(cb)](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            if (!res.ok()) {
                if (res.code() == 401) paimon::collab::CollabPresence::get().reregister();
                if (cb) cb(false, false, 0, extractErrorMessage(res, isSpanish() ? "Error al guardar" : "Failed to save"));
                return;
            }
            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (!parsed) {
                if (cb) cb(false, false, 0, "Invalid server response");
                return;
            }
            auto const& root = parsed.unwrap();
            bool const subscribed = root["subscribed"].asBool().unwrapOr(false);
            int const count = static_cast<int>(root["subscriberCount"].asInt().unwrapOr(0));
            m_profileCache.erase(creatorAccountID);
            if (cb) cb(true, subscribed, count, "");
        });
}

void CreatorAlertService::fetchSubscriptions(SubscriptionsCallback cb) {
    auto* acc = GJAccountManager::sharedState();
    int const accountID = acc ? acc->m_accountID : 0;
    std::string const token = paimon::collab::CollabPresence::get().token();

    if (accountID <= 0 || token.empty()) {
        paimon::collab::CollabPresence::get().nudgeRegister();
        if (cb) cb(false, {}, isSpanish() ? "Sin conexion a akiomae" : "Not connected to akiomae");
        return;
    }

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(12));
    req.header("Authorization", "Bearer " + token);
    std::string url = baseUrl() + fmt::format("/api/creators/subscriptions?accountID={}", accountID);

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    WebHelper::dispatch(std::move(req), "GET", url,
        [lifetime, cb = std::move(cb)](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            if (!res.ok()) {
                if (res.code() == 401) paimon::collab::CollabPresence::get().reregister();
                if (cb) cb(false, {}, extractErrorMessage(res, "Request failed"));
                return;
            }
            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (!parsed) {
                if (cb) cb(false, {}, "Invalid JSON");
                return;
            }
            std::vector<SubscriptionItem> items;
            if (auto arr = parsed.unwrap()["subscriptions"].asArray()) {
                for (auto const& obj : arr.unwrap()) {
                    if (!obj.isObject()) continue;
                    SubscriptionItem item;
                    item.sub = parseSubscription(obj);
                    item.subscriberCount = static_cast<int>(obj["subscriberCount"].asInt().unwrapOr(0));
                    for (Platform p : kAllPlatforms) {
                        auto idx = platformIndex(p);
                        char const* key = platformWire(p);
                        if (obj.contains("socials") && obj["socials"].isObject()) {
                            item.socials[idx] = obj["socials"][key].asString().unwrapOr("");
                        }
                        if (obj.contains("liveState") && obj["liveState"].isObject()) {
                            item.liveState[idx] = parseLiveInfo(obj["liveState"][key], p, item.socials[idx]);
                        }
                    }
                    items.push_back(std::move(item));
                }
            }
            if (cb) cb(true, std::move(items), "");
        });
}

void CreatorAlertService::fetchFeed(bool liveOnly, FeedCallback cb) {
    auto* acc = GJAccountManager::sharedState();
    int const accountID = acc ? acc->m_accountID : 0;
    std::string const token = paimon::collab::CollabPresence::get().token();

    if (accountID <= 0 || token.empty()) {
        if (cb) cb(false, {}, {}, "Not registered");
        return;
    }

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(12));
    req.header("Authorization", "Bearer " + token);
    std::string url = baseUrl() + fmt::format("/api/creators/feed?accountID={}&liveOnly={}", accountID, liveOnly ? 1 : 0);

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    WebHelper::dispatch(std::move(req), "GET", url,
        [lifetime, cb = std::move(cb)](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            if (!res.ok()) {
                if (cb) cb(false, {}, {}, extractErrorMessage(res, "Request failed"));
                return;
            }
            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (!parsed) {
                if (cb) cb(false, {}, {}, "Invalid JSON");
                return;
            }
            auto const& root = parsed.unwrap();
            std::vector<CreatorAlertEvent> alerts;
            std::vector<CreatorAlertEvent> liveNow;
            if (auto arr = root["alerts"].asArray()) {
                for (auto const& obj : arr.unwrap()) {
                    if (obj.isObject()) alerts.push_back(parseAlertEvent(obj));
                }
            }
            if (auto arr = root["liveNow"].asArray()) {
                for (auto const& obj : arr.unwrap()) {
                    if (obj.isObject()) liveNow.push_back(parseAlertEvent(obj));
                }
            }
            if (cb) cb(true, std::move(alerts), std::move(liveNow), "");
        });
}

void CreatorAlertService::sendManualAnnouncement(
    Platform platform,
    std::string const& kind,
    std::string const& title,
    AnnounceCallback cb
) {
    auto* acc = GJAccountManager::sharedState();
    int const accountID = acc ? acc->m_accountID : 0;
    std::string const token = paimon::collab::CollabPresence::get().token();
    if (accountID <= 0 || token.empty()) {
        paimon::collab::CollabPresence::get().nudgeRegister();
        if (cb) cb(false, 0, 0, isSpanish() ? "Sin conexion a akiomae" : "Not connected to akiomae");
        return;
    }

    auto body = matjson::makeObject({
        {"accountID", static_cast<int64_t>(accountID)},
        {"platform", std::string(platformWire(platform))},
        {"kind", kind == "upload" ? std::string("upload") : std::string("live")},
        {"title", title},
    });

    auto req = web::WebRequest();
    req.timeout(asp::Duration::fromSecs(12));
    req.header("Content-Type", "application/json");
    req.header("Authorization", "Bearer " + token);
    req.bodyString(body.dump(matjson::NO_INDENTATION));

    auto lifetime = std::weak_ptr<std::atomic<bool>>(m_lifetime);
    WebHelper::dispatch(std::move(req), "POST", baseUrl() + "/api/creators/announce",
        [lifetime, cb = std::move(cb)](web::WebResponse res) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto alive = lifetime.lock(); !alive || !alive->load(std::memory_order_acquire)) return;
            auto parsed = matjson::parse(res.string().unwrapOr(""));
            if (!res.ok()) {
                int retry = 0;
                if (parsed && parsed.unwrap().contains("error")) {
                    retry = static_cast<int>(parsed.unwrap()["error"]["retryAfterSec"].asInt().unwrapOr(0));
                }
                if (cb) cb(false, 0, retry, extractErrorMessage(res, "Failed to announce"));
                return;
            }
            int delivered = 0;
            if (parsed) {
                delivered = static_cast<int>(parsed.unwrap()["deliveredOnline"].asInt().unwrapOr(0));
            }
            if (cb) cb(true, delivered, 0, "");
        });
}

} // namespace paimon::creatoralerts
