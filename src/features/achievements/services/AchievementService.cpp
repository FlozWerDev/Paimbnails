#include "AchievementService.hpp"

#include "AchievementCrypto.hpp"
#include "../ui/AchievementToast.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/ThreadTracker.hpp"

#include <matjson.hpp>
#include <algorithm>
#include <charconv>

using namespace geode::prelude;

namespace paimon::achievements {

namespace {

constexpr auto kCatalogTtl = std::chrono::minutes(5);
constexpr auto kUserTtl = std::chrono::minutes(2);
constexpr auto kLeaseRetryCooldown = std::chrono::seconds(20);
constexpr size_t kMaxUserCacheEntries = 128;
constexpr size_t kMaxSummaryCacheEntries = 256;

char const* tx(char const* es, char const* en) {
    return Localization::get().getLanguage() == Localization::Language::SPANISH ? es : en;
}

std::optional<matjson::Value> parseJsonObject(std::string const& body) {
    auto parsed = matjson::parse(body);
    if (!parsed.isOk() || !parsed.unwrap().isObject()) return std::nullopt;
    return parsed.unwrap();
}

std::string extractErrorCode(std::string const& response, std::string& outMsg) {
    auto brace = response.find('{');
    if (brace != std::string::npos) {
        if (auto obj = parseJsonObject(response.substr(brace))) {
            outMsg = (*obj)["error"].asString().unwrapOr("");
            return (*obj)["code"].asString().unwrapOr("");
        }
    }
    return "";
}

AchievementWindowInfo parseWindow(matjson::Value const& obj) {
    AchievementWindowInfo w;
    if (!obj.isObject()) return w;
    w.kind = obj["kind"].asString().unwrapOr("always");
    w.isOpen = obj["isOpen"].asBool().unwrapOr(false);
    w.startMonth = static_cast<int>(obj["startMonth"].asInt().unwrapOr(0));
    w.startDay = static_cast<int>(obj["startDay"].asInt().unwrapOr(0));
    w.endMonth = static_cast<int>(obj["endMonth"].asInt().unwrapOr(0));
    w.endDay = static_cast<int>(obj["endDay"].asInt().unwrapOr(0));
    w.currentWindowStartMs = obj["currentWindowStartMs"].asInt().unwrapOr(0);
    w.currentWindowEndMs = obj["currentWindowEndMs"].asInt().unwrapOr(0);
    w.nextWindowStartMs = obj["nextWindowStartMs"].asInt().unwrapOr(0);
    return w;
}

AchievementEntry parseEntry(matjson::Value const& obj) {
    AchievementEntry e;
    if (!obj.isObject()) return e;
    e.id = obj["id"].asString().unwrapOr("");
    e.order = static_cast<int>(obj["order"].asInt().unwrapOr(0));
    e.category = obj["category"].asString().unwrapOr("");
    e.rarity = obj["rarity"].asString().unwrapOr("");
    e.points = static_cast<int>(obj["points"].asInt().unwrapOr(0));
    e.icon = obj["icon"].asString().unwrapOr("");
    e.titleEs = obj["titleEs"].asString().unwrapOr("");
    e.titleEn = obj["titleEn"].asString().unwrapOr("");
    e.descEs = obj["descEs"].asString().unwrapOr("");
    e.descEn = obj["descEn"].asString().unwrapOr("");
    e.hintEs = obj["hintEs"].asString().unwrapOr("");
    e.hintEn = obj["hintEn"].asString().unwrapOr("");
    e.verificationMode = obj["verificationMode"].asString().unwrapOr("");
    e.secret = obj["secret"].asBool().unwrapOr(false);
    e.window = parseWindow(obj["window"]);
    e.globalUnlockCount = static_cast<int>(obj["globalUnlockCount"].asInt().unwrapOr(0));
    e.unlocked = obj["unlocked"].asBool().unwrapOr(false);
    e.unlockedAt = obj["unlockedAt"].asInt().unwrapOr(0);
    e.earnedYear = static_cast<int>(obj["earnedYear"].asInt().unwrapOr(0));
    return e;
}

UserAchievementsData parseUserData(matjson::Value const& obj, int fallbackAccountID) {
    UserAchievementsData d;
    d.accountID = static_cast<int>(obj["accountID"].asInt().unwrapOr(fallbackAccountID));
    d.username = obj["username"].asString().unwrapOr("");
    d.serverTimeMs = obj["serverTimeMs"].asInt().unwrapOr(0);
    d.unlockedCount = static_cast<int>(obj["unlockedCount"].asInt().unwrapOr(0));
    d.totalCount = static_cast<int>(obj["totalCount"].asInt().unwrapOr(0));
    d.points = static_cast<int>(obj["points"].asInt().unwrapOr(0));
    d.totalPoints = static_cast<int>(obj["totalPoints"].asInt().unwrapOr(0));
    if (obj["achievements"].isArray()) {
        if (auto arr = obj["achievements"].asArray()) {
            for (auto const& item : *arr) {
                auto entry = parseEntry(item);
                if (!entry.id.empty()) d.achievements.push_back(std::move(entry));
            }
        }
    }
    return d;
}

UserAchievementsSummary parseSummary(matjson::Value const& obj, int fallbackAccountID) {
    UserAchievementsSummary s;
    s.accountID = static_cast<int>(obj["accountID"].asInt().unwrapOr(fallbackAccountID));
    s.unlockedCount = static_cast<int>(obj["unlockedCount"].asInt().unwrapOr(0));
    s.totalCount = static_cast<int>(obj["totalCount"].asInt().unwrapOr(0));
    s.points = static_cast<int>(obj["points"].asInt().unwrapOr(0));
    s.totalPoints = static_cast<int>(obj["totalPoints"].asInt().unwrapOr(0));
    return s;
}

std::string currentModVersion() {
    if (auto* mod = Mod::get()) {
        return mod->getVersion().toVString();
    }
    return "";
}

} // namespace

AchievementService& AchievementService::get() {
    static auto* instance = new AchievementService();
    return *instance;
}

void AchievementService::preloadCatalog() {
    if (paimon::isRuntimeShuttingDown()) return;
    fetchCatalog([](bool ok, std::vector<AchievementEntry> const& items, int64_t, std::string const&) {
        if (!ok || paimon::isRuntimeShuttingDown()) return;
        for (auto const& item : items) {
            if (item.id == "snow_snow" && item.window.isOpen) {
                AchievementService::get().ensureSnowmanLease();
                break;
            }
        }
    }, false);
}

void AchievementService::fetchCatalog(CatalogCallback cb, bool forceRefresh) {
    auto const now = std::chrono::steady_clock::now();
    if (!forceRefresh && m_catalogCache && (now - m_catalogCache->fetchedAt) < kCatalogTtl) {
        if (cb) cb(true, m_catalogCache->items, m_catalogCache->serverTimeMs, "");
        return;
    }

    auto handler = [this, cb = std::move(cb)](bool ok, std::string const& resp) mutable {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!ok) {
            std::string msg;
            extractErrorCode(resp, msg);
            if (cb) cb(false, {}, 0, msg.empty() ? tx("Error al cargar logros.", "Failed to load achievements.") : msg);
            return;
        }
        auto obj = parseJsonObject(resp);
        if (!obj || !(*obj)["success"].asBool().unwrapOr(false)) {
            if (cb) cb(false, {}, 0, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        std::vector<AchievementEntry> items;
        if ((*obj)["achievements"].isArray()) {
            if (auto arr = (*obj)["achievements"].asArray()) {
                for (auto const& it : *arr) {
                    auto entry = parseEntry(it);
                    if (!entry.id.empty()) {
                        if (entry.id == "snow_snow") {
                            m_snowWindowKnownClosed = !entry.window.isOpen;
                        }
                        items.push_back(std::move(entry));
                    }
                }
            }
        }
        int64_t const serverTimeMs = (*obj)["serverTimeMs"].asInt().unwrapOr(0);
        m_catalogCache = CachedCatalog{items, serverTimeMs, std::chrono::steady_clock::now()};
        if (cb) cb(true, items, serverTimeMs, "");
    };

    if (forceRefresh) {
        HttpClient::get().getFresh("/api/achievements/catalog", std::move(handler));
    } else {
        HttpClient::get().get("/api/achievements/catalog", std::move(handler));
    }
}

void AchievementService::fetchUserAchievements(int accountID, UserAchievementsCallback cb, bool forceRefresh) {
    if (accountID <= 0) {
        if (cb) cb(false, {}, tx("Cuenta invalida.", "Invalid account."));
        return;
    }

    auto const now = std::chrono::steady_clock::now();
    if (!forceRefresh) {
        auto it = m_userCache.find(accountID);
        if (it != m_userCache.end() && (now - it->second.fetchedAt) < kUserTtl) {
            if (cb) cb(true, it->second.data, "");
            return;
        }
    }

    std::string const ep = "/api/achievements/user/" + std::to_string(accountID);
    auto handler = [this, accountID, cb = std::move(cb)](bool ok, std::string const& resp) mutable {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!ok) {
            std::string msg;
            extractErrorCode(resp, msg);
            if (cb) cb(false, {}, msg.empty() ? tx("No se pudieron cargar los logros.", "Could not load achievements.") : msg);
            return;
        }
        auto obj = parseJsonObject(resp);
        if (!obj || !(*obj)["success"].asBool().unwrapOr(false)) {
            if (cb) cb(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        auto data = parseUserData(*obj, accountID);
        auto const fetchedAt = std::chrono::steady_clock::now();
        m_userCache[accountID] = CachedUserData{data, fetchedAt};
        m_summaryCache[accountID] = CachedUserSummary{
            UserAchievementsSummary{accountID, data.unlockedCount, data.totalCount, data.points, data.totalPoints},
            fetchedAt
        };
        if (auto own = paimon::community::currentIdentity(); own && own->accountID == accountID) {
            for (auto const& a : data.achievements) {
                if (a.id == "snow_snow") {
                    m_snowUnlockedKnown = a.unlocked;
                    m_snowWindowKnownClosed = !a.window.isOpen;
                    break;
                }
            }
        }
        trimUserCaches();
        if (cb) cb(true, data, "");
    };

    if (forceRefresh) {
        HttpClient::get().getFresh(ep, std::move(handler));
    } else {
        HttpClient::get().get(ep, std::move(handler));
    }
}

void AchievementService::fetchUserSummary(int accountID, UserSummaryCallback cb, bool forceRefresh) {
    if (accountID <= 0) {
        if (cb) cb(false, {}, tx("Cuenta invalida.", "Invalid account."));
        return;
    }

    auto const now = std::chrono::steady_clock::now();
    if (!forceRefresh) {
        auto it = m_summaryCache.find(accountID);
        if (it != m_summaryCache.end() && (now - it->second.fetchedAt) < kUserTtl) {
            if (cb) cb(true, it->second.summary, "");
            return;
        }
    }

    std::string const ep = "/api/achievements/summary/" + std::to_string(accountID);
    auto handler = [this, accountID, cb = std::move(cb)](bool ok, std::string const& resp) mutable {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!ok) {
            std::string msg;
            extractErrorCode(resp, msg);
            if (cb) cb(false, {}, msg.empty() ? tx("Error al consultar logros.", "Failed to fetch achievement summary.") : msg);
            return;
        }
        auto obj = parseJsonObject(resp);
        if (!obj || !(*obj)["success"].asBool().unwrapOr(false)) {
            if (cb) cb(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        auto summary = parseSummary(*obj, accountID);
        m_summaryCache[accountID] = CachedUserSummary{summary, std::chrono::steady_clock::now()};
        trimUserCaches();
        if (cb) cb(true, summary, "");
    };

    if (forceRefresh) {
        HttpClient::get().getFresh(ep, std::move(handler));
    } else {
        HttpClient::get().get(ep, std::move(handler));
    }
}

std::optional<UserAchievementsSummary> AchievementService::peekUserSummary(int accountID) const {
    auto it = m_summaryCache.find(accountID);
    if (it == m_summaryCache.end()) return std::nullopt;
    return it->second.summary;
}

void AchievementService::invalidateUser(int accountID) {
    m_userCache.erase(accountID);
    m_summaryCache.erase(accountID);
}

void AchievementService::invalidateAll() {
    m_catalogCache.reset();
    m_userCache.clear();
    m_summaryCache.clear();
    m_snowLease.reset();
    m_snowWindowKnownClosed = false;
}

void AchievementService::trimUserCaches() {
    while (m_userCache.size() > kMaxUserCacheEntries) {
        auto oldest = std::min_element(m_userCache.begin(), m_userCache.end(),
            [](auto const& a, auto const& b) { return a.second.fetchedAt < b.second.fetchedAt; });
        m_userCache.erase(oldest);
    }
    while (m_summaryCache.size() > kMaxSummaryCacheEntries) {
        auto oldest = std::min_element(m_summaryCache.begin(), m_summaryCache.end(),
            [](auto const& a, auto const& b) { return a.second.fetchedAt < b.second.fetchedAt; });
        m_summaryCache.erase(oldest);
    }
}

void AchievementService::ensureSnowmanLease() {
    if (paimon::isRuntimeShuttingDown()) return;
    if (m_snowUnlockedKnown || m_snowRevokedKnown || m_leaseInFlight || m_claimInFlight) return;
    if (!paimon::community::currentIdentity() || !paimon::community::hasAccountProof()) return;

    auto const now = std::chrono::steady_clock::now();
    if (m_snowLease && m_snowLease->localExpiresAt > now + std::chrono::seconds(20)) {
        return;
    }

    if (m_catalogCache) {
        bool windowOpen = false;
        for (auto const& item : m_catalogCache->items) {
            if (item.id == "snow_snow") {
                windowOpen = item.window.isOpen;
                break;
            }
        }
        m_snowWindowKnownClosed = !windowOpen;
        if (!windowOpen) return;
        requestSnowSnowChallenge();
        return;
    }

    if (m_snowWindowKnownClosed) return;
    if (m_lastCatalogCheckAt.time_since_epoch().count() > 0 &&
        (now - m_lastCatalogCheckAt) < kLeaseRetryCooldown) {
        return;
    }
    m_lastCatalogCheckAt = now;

    // Fetch catalog first so we never waste challenge requests outside Dec 10-25 UTC.
    fetchCatalog([](bool ok, std::vector<AchievementEntry> const& items, int64_t, std::string const&) {
        if (!ok || paimon::isRuntimeShuttingDown()) return;
        for (auto const& item : items) {
            if (item.id == "snow_snow" && item.window.isOpen) {
                AchievementService::get().requestSnowSnowChallenge();
                break;
            }
        }
    }, false);
}

void AchievementService::requestSnowSnowChallenge() {
    if (paimon::isRuntimeShuttingDown()) return;
    if (m_snowUnlockedKnown || m_snowRevokedKnown || m_leaseInFlight) return;
    auto identity = paimon::community::currentIdentity();
    if (!identity || !paimon::community::hasAccountProof()) return;

    auto const now = std::chrono::steady_clock::now();
    if (m_lastChallengeAttemptAt.time_since_epoch().count() > 0 &&
        (now - m_lastChallengeAttemptAt) < std::chrono::seconds(3)) {
        return;
    }
    m_lastChallengeAttemptAt = now;
    m_leaseInFlight = true;

    matjson::Value body = matjson::makeObject({
        {"achievementId", "snow_snow"},
        {"username", identity->username},
        {"accountID", identity->accountID}
    });

    int const expectedAccountID = identity->accountID;
    HttpClient::get().post("/api/achievements/challenge", body.dump(matjson::NO_INDENTATION),
        [this, expectedAccountID](bool ok, std::string const& resp) {
            m_leaseInFlight = false;
            if (paimon::isRuntimeShuttingDown()) return;
            auto curId = paimon::community::currentIdentity();
            if (!curId || curId->accountID != expectedAccountID) return;

            if (!ok) {
                std::string msg;
                auto code = extractErrorCode(resp, msg);
                if (code == "ACHIEVEMENT_WINDOW_CLOSED") {
                    m_snowWindowKnownClosed = true;
                    m_snowLease.reset();
                } else if (code == "ACHIEVEMENT_REVOKED") {
                    m_snowRevokedKnown = true;
                    m_snowLease.reset();
                }
                return;
            }

            auto obj = parseJsonObject(resp);
            if (!obj || !(*obj)["success"].asBool().unwrapOr(false)) return;

            if ((*obj)["alreadyUnlocked"].asBool().unwrapOr(false)) {
                m_snowUnlockedKnown = true;
                m_snowLease.reset();
                return;
            }

            AchievementChallengeLease lease;
            lease.achievementId = "snow_snow";
            lease.accountID = expectedAccountID;
            lease.challengeId = (*obj)["challengeId"].asString().unwrapOr("");
            lease.challengeToken = (*obj)["challengeToken"].asString().unwrapOr("");
            lease.nonce = (*obj)["nonce"].asString().unwrapOr("");
            lease.serverSeed = static_cast<uint32_t>((*obj)["serverSeed"].asInt().unwrapOr(0));
            lease.powBits = std::clamp(static_cast<int>((*obj)["powBits"].asInt().unwrapOr(14)), 0, 22);
            lease.minDwellMs = std::max(0, static_cast<int>((*obj)["minDwellMs"].asInt().unwrapOr(2500)));
            lease.serverIssuedAt = (*obj)["issuedAt"].asInt().unwrapOr(0);
            lease.serverExpiresAt = (*obj)["expiresAt"].asInt().unwrapOr(0);
            auto const issuedLocal = std::chrono::steady_clock::now();
            lease.localIssuedAt = issuedLocal;
            int64_t const ttlMs = std::max<int64_t>(10000, lease.serverExpiresAt - lease.serverIssuedAt);
            lease.localExpiresAt = issuedLocal + std::chrono::milliseconds(ttlMs);

            if (!lease.challengeId.empty() && !lease.challengeToken.empty() && !lease.nonce.empty()) {
                m_snowLease = std::move(lease);
                m_snowWindowKnownClosed = false;
            }
        });
}

std::optional<AchievementChallengeLease> AchievementService::peekSnowmanLease() const {
    if (m_snowUnlockedKnown || m_snowRevokedKnown || !m_snowLease) return std::nullopt;
    auto identity = paimon::community::currentIdentity();
    if (!identity || identity->accountID != m_snowLease->accountID) return std::nullopt;
    auto const now = std::chrono::steady_clock::now();
    if (m_snowLease->localExpiresAt <= now + std::chrono::seconds(5)) return std::nullopt;
    return m_snowLease;
}

void AchievementService::onSnowmanShattered(
    paimon::snow::SnowmanShatterEvent const& ev,
    std::string const& boundChallengeId
) {
    if (paimon::isRuntimeShuttingDown()) return;
    if (!ev.naturalSpawn || m_snowUnlockedKnown || m_snowRevokedKnown || m_claimInFlight) return;

    bool windowKnownClosed = m_snowWindowKnownClosed;
    bool windowKnownOpen = false;
    if (m_catalogCache) {
        for (auto const& item : m_catalogCache->items) {
            if (item.id == "snow_snow") {
                windowKnownOpen = item.window.isOpen;
                windowKnownClosed = !item.window.isOpen;
                break;
            }
        }
    }

    if (windowKnownClosed) {
        auto const now = std::chrono::steady_clock::now();
        log::info("[Achievements] Snowman shattered outside Dec 10-25 UTC window; snow_snow cannot unlock today.");
        if (m_lastClosedHintAt.time_since_epoch().count() == 0 ||
            (now - m_lastClosedHintAt) > std::chrono::minutes(5)) {
            m_lastClosedHintAt = now;
            PaimonNotify::show(
                tx(
                    "Muneco roto! El logro 'Snow Snow' solo se desbloquea del 10 al 25 de diciembre (UTC).",
                    "Snowman smashed! 'Snow Snow' can only be unlocked Dec 10 to Dec 25 (UTC)."
                ),
                NotificationIcon::Info,
                3.5f
            );
        }
        return;
    }

    auto identity = paimon::community::currentIdentity();
    if (!identity || !paimon::community::hasAccountProof()) {
        log::info("[Achievements] Snowman shattered without verified account proof.");
        auto const now = std::chrono::steady_clock::now();
        if (windowKnownOpen &&
            (m_lastGuestHintAt.time_since_epoch().count() == 0 ||
             (now - m_lastGuestHintAt) > std::chrono::minutes(5))) {
            m_lastGuestHintAt = now;
            PaimonNotify::show(
                tx(
                    "Logro 'Snow Snow': inicia sesion en Mi Cuenta (Paimon Hub) para desbloquearlo y sincronizarlo.",
                    "'Snow Snow' achievement: sign in via My Account (Paimon Hub) to unlock & sync it."
                ),
                NotificationIcon::Info,
                3.5f
            );
        }
        return;
    }

    auto leaseOpt = peekSnowmanLease();
    if (!leaseOpt || boundChallengeId.empty() || leaseOpt->challengeId != boundChallengeId) {
        log::info(
            "[Achievements] Snowman shattered without matching server challenge lease (bound='{}', active='{}'); refreshing lease.",
            boundChallengeId,
            leaseOpt ? leaseOpt->challengeId : std::string{}
        );
        ensureSnowmanLease();
        return;
    }

    auto quantizedOpt = quantizeSnowSnowTelemetry(
        ev.viewportWidth,
        ev.groundY,
        ev.spawnX,
        ev.intactSeconds,
        ev.cubePos.x,
        ev.cubePos.y,
        ev.cubeVel.x,
        ev.cubeVel.y,
        ev.pieceCount,
        ev.puffCount
    );
    if (!quantizedOpt) {
        log::warn("[Achievements] Snow Snow telemetry failed local quantization checks");
        return;
    }

    AchievementChallengeLease lease = *leaseOpt;
    SnowSnowQuantizedTelemetry telemetry = *quantizedOpt;
    std::string const apiKey = HttpClient::get().getApiKey();
    m_snowLease.reset();
    m_claimInFlight = true;

    paimon::ThreadTracker::get().spawn([this, lease, telemetry, apiKey]() mutable {
        geode::utils::thread::setName("PaimonAchProof");
        if (paimon::isRuntimeShuttingDown()) return;

        std::string const canonical = buildSnowSnowProofCanonical(
            lease.challengeId,
            lease.nonce,
            lease.accountID,
            lease.achievementId,
            lease.serverSeed,
            telemetry
        );
        std::string const proofDigest = computeProofDigestHex(canonical);
        auto powOpt = solveProofOfWork(lease.challengeId, lease.nonce, proofDigest, lease.powBits);
        if (!powOpt) {
            Loader::get()->queueInMainThread([this]() {
                m_claimInFlight = false;
            });
            return;
        }
        uint32_t const powNonce = *powOpt;
        std::string const clientMac = computeClientAttestationMacHex(
            apiKey,
            lease.challengeId,
            lease.nonce,
            lease.accountID,
            lease.achievementId,
            proofDigest,
            powNonce
        );

        Loader::get()->queueInMainThread([this, lease, telemetry, proofDigest, powNonce, clientMac]() mutable {
            if (paimon::isRuntimeShuttingDown()) {
                m_claimInFlight = false;
                return;
            }
            auto const elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - lease.localIssuedAt
            ).count();
            int64_t const minWaitMs = static_cast<int64_t>(lease.minDwellMs) + 200;
            if (elapsedMs < minWaitMs) {
                float const waitSec = static_cast<float>(minWaitMs - elapsedMs) / 1000.f;
                paimon::scheduleMainThreadDelay(waitSec, [this, lease, telemetry, proofDigest, powNonce, clientMac]() mutable {
                    submitClaimWithProof(std::move(lease), telemetry, std::move(proofDigest), powNonce, std::move(clientMac));
                });
            } else {
                submitClaimWithProof(std::move(lease), telemetry, std::move(proofDigest), powNonce, std::move(clientMac));
            }
        });
    });
}

void AchievementService::submitClaimWithProof(
    AchievementChallengeLease lease,
    SnowSnowQuantizedTelemetry telemetry,
    std::string proofDigest,
    uint32_t powNonce,
    std::string clientMac
) {
    if (paimon::isRuntimeShuttingDown()) {
        m_claimInFlight = false;
        return;
    }

    auto identity = paimon::community::currentIdentity();
    if (!identity || identity->accountID != lease.accountID) {
        m_claimInFlight = false;
        return;
    }

    matjson::Value telJson = matjson::makeObject({
        {"viewportW10", telemetry.viewportW10},
        {"groundY10", telemetry.groundY10},
        {"spawnX10", telemetry.spawnX10},
        {"intactMs", telemetry.intactMs},
        {"cubeX10", telemetry.cubeX10},
        {"cubeY10", telemetry.cubeY10},
        {"cubeVx10", telemetry.cubeVx10},
        {"cubeVy10", telemetry.cubeVy10},
        {"pieceCount", telemetry.pieceCount},
        {"puffCount", telemetry.puffCount}
    });

    matjson::Value body = matjson::makeObject({
        {"achievementId", lease.achievementId},
        {"username", identity->username},
        {"accountID", identity->accountID},
        {"challengeId", lease.challengeId},
        {"challengeToken", lease.challengeToken},
        {"telemetry", std::move(telJson)},
        {"proofDigest", proofDigest},
        {"powNonce", static_cast<int64_t>(powNonce)},
        {"clientMac", clientMac},
        {"modVersion", currentModVersion()}
    });

    int const accountID = lease.accountID;
    HttpClient::get().post("/api/achievements/claim", body.dump(matjson::NO_INDENTATION),
        [this, accountID](bool ok, std::string const& resp) {
            m_claimInFlight = false;
            if (paimon::isRuntimeShuttingDown()) return;

            if (!ok) {
                std::string msg;
                auto code = extractErrorCode(resp, msg);
                log::warn("[Achievements] Claim rejected (code={}): {}", code, msg);
                if (code == "ACHIEVEMENT_WINDOW_CLOSED") {
                    m_snowWindowKnownClosed = true;
                } else if (code == "ACHIEVEMENT_REVOKED") {
                    m_snowRevokedKnown = true;
                } else {
                    ensureSnowmanLease();
                }
                return;
            }

            auto obj = parseJsonObject(resp);
            if (!obj || !(*obj)["success"].asBool().unwrapOr(false)) {
                ensureSnowmanLease();
                return;
            }

            bool const unlocked = (*obj)["unlocked"].asBool().unwrapOr(false);
            bool const alreadyUnlocked = (*obj)["alreadyUnlocked"].asBool().unwrapOr(false);
            if (unlocked) {
                m_snowUnlockedKnown = true;
                m_snowLease.reset();
                invalidateUser(accountID);
                m_catalogCache.reset();
                if (!alreadyUnlocked) {
                    AchievementToast::present("Snow Snow", 25, true);
                }
            }
        });
}

} // namespace paimon::achievements
