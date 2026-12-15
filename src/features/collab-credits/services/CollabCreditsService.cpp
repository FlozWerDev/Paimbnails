#include "CollabCreditsService.hpp"

#include "../../community-base/services/CommunityClient.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/HttpClient.hpp"

#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/GJUserScore.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/LevelManagerDelegate.hpp>
#include <matjson.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <deque>

using namespace geode::prelude;

namespace paimon::collabs {

namespace {

using community::tx;

constexpr auto kSummaryTtl = std::chrono::minutes(2);
constexpr auto kLevelTtl = std::chrono::minutes(2);
constexpr size_t kMaxCacheEntries = 256;

std::optional<matjson::Value> parseJsonObject(std::string const& body) {
    auto parsed = matjson::parse(body);
    if (!parsed.isOk() || !parsed.unwrap().isObject()) return std::nullopt;
    return parsed.unwrap();
}

std::string formatError(std::string const& response) {
    if (community::needsVerification(response)) {
        Loader::get()->queueInMainThread([] { community::promptVerification(); });
    }
    auto brace = response.find('{');
    if (brace != std::string::npos) {
        if (auto json = parseJsonObject(response.substr(brace))) {
            auto code = (*json)["code"].asString().unwrapOr("");
            if (code == "FORBIDDEN") {
                return tx(
                    "Solo admins, moderadores o el creador verificado del nivel pueden editar los participantes.",
                    "Only admins, moderators, or the verified level creator can edit participants."
                );
            }
            if (code == "IDENTITY_REQUIRED") {
                return tx(
                    "Verifica tu cuenta de Geometry Dash para editar collabs.",
                    "Verify your Geometry Dash account to edit collab credits."
                );
            }
            if (code == "PARTICIPANT_NOT_FOUND") {
                return tx(
                    "No se encontro ese usuario en Geometry Dash.",
                    "That Geometry Dash player was not found."
                );
            }
            if (code == "LEVEL_NOT_FOUND") {
                return tx(
                    "No se encontro el nivel en los servidores de Geometry Dash.",
                    "Level not found on Geometry Dash servers."
                );
            }
            if (code == "GD_LOOKUP_FAILED") {
                return tx(
                    "No se pudo verificar el nivel con los servidores de GD. Reintenta.",
                    "Could not verify level with GD servers. Try again."
                );
            }
            if (code == "TOO_MANY_PARTICIPANTS") {
                return tx(
                    "Se alcanzo el maximo de 50 participantes por nivel.",
                    "Maximum of 50 participants per level reached."
                );
            }
            if (code == "REFRESH_COOLDOWN") {
                return tx(
                    "Espera unos minutos antes de actualizar el rate de nuevo.",
                    "Wait a few minutes before refreshing the rate again."
                );
            }
            auto msg = (*json)["error"].asString().unwrapOr("");
            if (!msg.empty()) return msg;
        }
    }
    return community::describeError(response);
}

CollabLevelInfo parseLevel(matjson::Value const& obj) {
    CollabLevelInfo info;
    if (!obj.isObject()) return info;
    info.levelID = static_cast<int>(obj["levelID"].asInt().unwrapOr(0));
    info.levelName = obj["levelName"].asString().unwrapOr("");
    info.creatorAccountID = static_cast<int>(obj["creatorAccountID"].asInt().unwrapOr(0));
    info.creatorName = obj["creatorName"].asString().unwrapOr("");
    info.stars = static_cast<int>(obj["stars"].asInt().unwrapOr(0));
    info.featured = obj["featured"].asBool().unwrapOr(false);
    info.epicValue = static_cast<int>(obj["epicValue"].asInt().unwrapOr(0));
    info.rateTier = rateTierFromInt(static_cast<int>(obj["rateTier"].asInt().unwrapOr(0)));
    info.collabPoints = static_cast<int>(obj["collabPoints"].asInt().unwrapOr(0));
    info.likes = static_cast<int>(obj["likes"].asInt().unwrapOr(0));
    info.downloads = static_cast<int>(obj["downloads"].asInt().unwrapOr(0));
    info.difficulty = obj["difficulty"].asString().unwrapOr("");
    info.partialDiff = obj["partialDiff"].asString().unwrapOr("");
    info.length = obj["length"].asString().unwrapOr("");
    info.platformer = obj["platformer"].asBool().unwrapOr(false);
    info.participantCount = static_cast<int>(obj["participantCount"].asInt().unwrapOr(0));
    info.role = obj["role"].asString().unwrapOr("");
    info.isHost = obj["isHost"].asBool().unwrapOr(false);
    info.earnedPoints = static_cast<int>(obj["earnedPoints"].asInt().unwrapOr(0));
    info.joinedAt = obj["joinedAt"].asInt().unwrapOr(0);
    info.createdAt = obj["createdAt"].asInt().unwrapOr(0);
    info.updatedAt = obj["updatedAt"].asInt().unwrapOr(0);
    return info;
}

CollabParticipant parseParticipant(matjson::Value const& obj) {
    CollabParticipant p;
    if (!obj.isObject()) return p;
    p.accountID = static_cast<int>(obj["accountID"].asInt().unwrapOr(0));
    p.username = obj["username"].asString().unwrapOr("");
    p.role = obj["role"].asString().unwrapOr("");
    p.isHost = obj["isHost"].asBool().unwrapOr(false);
    p.earnedPoints = static_cast<int>(obj["earnedPoints"].asInt().unwrapOr(0));
    p.addedByUsername = obj["addedByUsername"].asString().unwrapOr("");
    p.createdAt = obj["createdAt"].asInt().unwrapOr(0);
    p.updatedAt = obj["updatedAt"].asInt().unwrapOr(0);
    return p;
}

UserCollabSummary parseSummary(matjson::Value const& obj) {
    UserCollabSummary s;
    if (!obj.isObject()) return s;
    s.accountID = static_cast<int>(obj["accountID"].asInt().unwrapOr(0));
    s.username = obj["username"].asString().unwrapOr("");
    s.collabPoints = static_cast<int>(obj["collabPoints"].asInt().unwrapOr(0));
    s.totalCollabs = static_cast<int>(obj["totalCollabs"].asInt().unwrapOr(0));
    s.nonHostCollabs = static_cast<int>(obj["nonHostCollabs"].asInt().unwrapOr(0));
    s.ratedCollabs = static_cast<int>(obj["ratedCollabs"].asInt().unwrapOr(0));
    auto const& tiers = obj["tierCounts"];
    if (tiers.isObject()) {
        s.tiers.unrated = static_cast<int>(tiers["unrated"].asInt().unwrapOr(0));
        s.tiers.star = static_cast<int>(tiers["star"].asInt().unwrapOr(0));
        s.tiers.featured = static_cast<int>(tiers["featured"].asInt().unwrapOr(0));
        s.tiers.epic = static_cast<int>(tiers["epic"].asInt().unwrapOr(0));
        s.tiers.legendary = static_cast<int>(tiers["legendary"].asInt().unwrapOr(0));
        s.tiers.mythic = static_cast<int>(tiers["mythic"].asInt().unwrapOr(0));
    }
    return s;
}

LevelCollabResponse parseLevelResponse(matjson::Value const& json) {
    LevelCollabResponse out;
    out.exists = json["exists"].asBool().unwrapOr(false);
    out.canEdit = json["canEdit"].asBool().unwrapOr(false);
    out.editorRole = json["editorRole"].asString().unwrapOr("");
    out.level = parseLevel(json["level"]);
    if (json["participants"].isArray()) {
        if (auto arr = json["participants"].asArray()) {
            for (auto const& item : *arr) {
                auto parsed = parseParticipant(item);
                if (parsed.accountID > 0) out.participants.push_back(std::move(parsed));
            }
        }
    }
    return out;
}

std::string optionalIdentityQuery() {
    auto identity = community::currentIdentity();
    if (!identity) return "";
    return "?username=" + HttpClient::encodeQueryParam(identity->username)
        + "&accountID=" + std::to_string(identity->accountID);
}

void invalidateParticipants(CollabCreditsService& svc, LevelCollabResponse const& res) {
    for (auto const& p : res.participants) {
        if (p.accountID > 0) svc.invalidateUser(p.accountID);
    }
}

std::string trimString(std::string const& s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string toLowerString(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

matjson::Value serializeLevelMeta(CollabLevelInfo const& meta) {
    return matjson::makeObject({
        {"levelID", meta.levelID},
        {"levelName", meta.levelName},
        {"creatorAccountID", meta.creatorAccountID},
        {"creatorName", meta.creatorName},
        {"stars", meta.stars},
        {"featured", meta.featured},
        {"epicValue", meta.epicValue},
        {"likes", meta.likes},
        {"downloads", meta.downloads},
        {"difficulty", meta.difficulty},
        {"partialDiff", meta.partialDiff},
        {"length", meta.length},
        {"platformer", meta.platformer}
    });
}

class CollabGdSearchRunner : public CCNode, public LevelManagerDelegate {
public:
    static CollabGdSearchRunner& get() {
        static CollabGdSearchRunner* instance = nullptr;
        if (!instance) {
            instance = new CollabGdSearchRunner();
            instance->init();
            instance->retain();
        }
        return *instance;
    }

    CollabCreditsService::GdLookupToken enqueueUser(std::string const& username, CollabCreditsService::GdUserLookupCallback callback) {
        auto trimmed = trimString(username);
        if (trimmed.empty()) {
            if (callback) callback(false, {}, tx("Escribe un nombre de usuario de GD.", "Enter a GD username."));
            return 0;
        }
        auto* searchObj = GJSearchObject::create(SearchType::Users, trimmed);
        char const* rawKey = searchObj ? searchObj->getKey() : nullptr;
        if (!searchObj || !rawKey || !*rawKey) {
            if (callback) callback(false, {}, tx("No se pudo iniciar la busqueda de usuario en GD.", "Could not start GD user search."));
            return 0;
        }
        auto const token = m_nextToken++;
        Request req;
        req.token = token;
        req.isUserSearch = true;
        req.query = trimmed;
        req.key = rawKey;
        req.searchObj = searchObj;
        req.userCb = std::move(callback);
        m_queue.push_back(std::move(req));
        pumpNext();
        return token;
    }

    CollabCreditsService::GdLookupToken enqueueLevel(
        int levelID,
        CollabCreditsService::GdLevelLookupCallback callback,
        bool bypassCache = false
    ) {
        if (levelID <= 0) {
            if (callback) callback(false, {}, tx("ID de nivel invalido.", "Invalid level ID."));
            return 0;
        }
        auto* searchObj = GJSearchObject::create(SearchType::Search, std::to_string(levelID));
        char const* rawKey = searchObj ? searchObj->getKey() : nullptr;
        if (!searchObj || !rawKey || !*rawKey) {
            if (callback) callback(false, {}, tx("No se pudo iniciar la busqueda del nivel en GD.", "Could not start GD level search."));
            return 0;
        }
        if (!bypassCache) {
            if (auto* glm = GameLevelManager::get()) {
                if (auto* stored = glm->getStoredOnlineLevels(rawKey)) {
                    for (auto* obj : CCArrayExt<CCObject*>(stored)) {
                        auto* lvl = typeinfo_cast<GJGameLevel*>(obj);
                        if (lvl && lvl->m_levelID.value() == levelID) {
                            auto meta = CollabCreditsService::extractLevelMeta(lvl);
                            if (callback) callback(true, meta, "");
                            return 0;
                        }
                    }
                }
            }
        }
        auto const token = m_nextToken++;
        Request req;
        req.token = token;
        req.isUserSearch = false;
        req.levelID = levelID;
        req.key = rawKey;
        req.searchObj = searchObj;
        req.levelCb = std::move(callback);
        m_queue.push_back(std::move(req));
        pumpNext();
        return token;
    }

    void cancel(CollabCreditsService::GdLookupToken token) {
        if (token == 0) return;
        m_queue.erase(
            std::remove_if(m_queue.begin(), m_queue.end(), [token](Request const& r) {
                return r.token == token;
            }),
            m_queue.end()
        );
        if (m_inFlight && m_current.token == token) {
            finishInFlight();
            schedulePump(0.f);
        }
    }

    void loadLevelsFinished(CCArray* items, char const* key) override {
        handleFinished(items, key);
    }

    void loadLevelsFailed(char const* key) override {
        handleFailed(key);
    }

    void loadLevelsFinished(CCArray* items, char const* key, int) override {
        handleFinished(items, key);
    }

    void loadLevelsFailed(char const* key, int) override {
        handleFailed(key);
    }

    void setupPageInfo(std::string, char const*) override {}

private:
    struct Request {
        CollabCreditsService::GdLookupToken token = 0;
        bool isUserSearch = true;
        std::string query;
        int levelID = 0;
        std::string key;
        geode::Ref<GJSearchObject> searchObj;
        CollabCreditsService::GdUserLookupCallback userCb;
        CollabCreditsService::GdLevelLookupCallback levelCb;
    };

    static constexpr float kTimeoutSeconds = 12.0f;

    CollabCreditsService::GdLookupToken m_nextToken = 1;
    std::deque<Request> m_queue;
    Request m_current;
    bool m_inFlight = false;
    bool m_pumpScheduled = false;
    bool m_delegateWaiting = false;
    std::chrono::steady_clock::time_point m_delegateWaitStart{};

    bool isCurrentRequest(char const* key) const {
        return m_inFlight && key && !m_current.key.empty() && m_current.key == key;
    }

    void clearDelegate() {
        if (auto* glm = GameLevelManager::get()) {
            if (glm->m_levelManagerDelegate == this) {
                glm->m_levelManagerDelegate = nullptr;
            }
        }
    }

    void schedulePump(float delay) {
        if (m_pumpScheduled) return;
        auto* scheduler = CCDirector::get() ? CCDirector::get()->getScheduler() : nullptr;
        if (!scheduler) return;
        m_pumpScheduled = true;
        scheduler->scheduleSelector(
            schedule_selector(CollabGdSearchRunner::onPump),
            this,
            0.f,
            0,
            std::max(0.f, delay),
            false
        );
    }

    void onPump(float) {
        m_pumpScheduled = false;
        if (auto* scheduler = CCDirector::get() ? CCDirector::get()->getScheduler() : nullptr) {
            scheduler->unscheduleSelector(schedule_selector(CollabGdSearchRunner::onPump), this);
        }
        pumpNext();
    }

    void pumpNext() {
        if (paimon::isRuntimeShuttingDown() || m_inFlight || m_queue.empty()) return;

        auto* glm = GameLevelManager::get();
        if (!glm) {
            auto req = std::move(m_queue.front());
            m_queue.pop_front();
            failRequest(req, tx("No se pudo acceder al buscador de Geometry Dash.", "Could not access Geometry Dash search."));
            schedulePump(0.f);
            return;
        }

        // m_levelManagerDelegate is a single shared slot used by GD and other
        // lookup clients. Wait for the current owner instead of overwriting it;
        // clearing it later would drop their in-flight callbacks.
        if (glm->m_levelManagerDelegate && glm->m_levelManagerDelegate != this) {
            auto const now = std::chrono::steady_clock::now();
            if (!m_delegateWaiting) {
                m_delegateWaiting = true;
                m_delegateWaitStart = now;
            }
            if (now - m_delegateWaitStart < std::chrono::seconds(5)) {
                schedulePump(0.1f);
                return;
            }
            m_delegateWaiting = false;
            auto req = std::move(m_queue.front());
            m_queue.pop_front();
            failRequest(req, tx(
                "El buscador de Geometry Dash esta ocupado. Intenta de nuevo.",
                "The Geometry Dash search is busy. Try again."
            ));
            schedulePump(0.f);
            return;
        }
        m_delegateWaiting = false;

        m_current = std::move(m_queue.front());
        m_queue.pop_front();
        m_inFlight = true;
        glm->m_levelManagerDelegate = this;

        if (auto* scheduler = CCDirector::get() ? CCDirector::get()->getScheduler() : nullptr) {
            scheduler->unscheduleSelector(schedule_selector(CollabGdSearchRunner::onTimeout), this);
            scheduler->scheduleSelector(
                schedule_selector(CollabGdSearchRunner::onTimeout),
                this,
                0.f,
                0,
                kTimeoutSeconds,
                false
            );
        }

        auto obj = m_current.searchObj;
        if (m_current.isUserSearch) {
            glm->getUsers(obj.data());
        } else {
            glm->getOnlineLevels(obj.data());
        }
    }

    void onTimeout(float) {
        if (!m_inFlight) return;
        auto req = finishInFlight();
        if (req.isUserSearch) {
            failRequest(req, tx(
                "Tiempo de espera agotado al buscar el usuario en Geometry Dash.",
                "Timed out searching Geometry Dash for that player."
            ));
        } else {
            failRequest(req, tx(
                "Tiempo de espera agotado al obtener el nivel desde Geometry Dash.",
                "Timed out fetching level data from Geometry Dash."
            ));
        }
        schedulePump(0.f);
    }

    Request finishInFlight() {
        if (auto* scheduler = CCDirector::get() ? CCDirector::get()->getScheduler() : nullptr) {
            scheduler->unscheduleSelector(schedule_selector(CollabGdSearchRunner::onTimeout), this);
        }
        clearDelegate();
        m_inFlight = false;
        auto req = std::move(m_current);
        m_current = Request{};
        return req;
    }

    static void failRequest(Request const& req, std::string const& err) {
        if (req.isUserSearch) {
            if (req.userCb) req.userCb(false, {}, err);
        } else {
            if (req.levelCb) req.levelCb(false, {}, err);
        }
    }

    void handleFinished(CCArray* items, char const* key) {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!isCurrentRequest(key)) return;

        auto req = finishInFlight();
        if (req.isUserSearch) {
            resolveUserResults(req, items);
        } else {
            resolveLevelResults(req, items);
        }
        schedulePump(0.f);
    }

    void handleFailed(char const* key) {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!isCurrentRequest(key)) return;

        auto req = finishInFlight();
        if (req.isUserSearch) {
            failRequest(req, tx(
                "No se encontro ese usuario en Geometry Dash.",
                "That Geometry Dash player was not found."
            ));
        } else {
            failRequest(req, tx(
                "No se pudo obtener el nivel desde Geometry Dash.",
                "Could not fetch level data from Geometry Dash."
            ));
        }
        schedulePump(0.f);
    }

    static void resolveUserResults(Request const& req, CCArray* items) {
        auto* glm = GameLevelManager::get();
        std::string const wanted = toLowerString(req.query);
        std::string suggestion;
        bool matchedWithoutAccount = false;

        if (items) {
            for (auto* obj : CCArrayExt<CCObject*>(items)) {
                auto* score = typeinfo_cast<GJUserScore*>(obj);
                if (!score) continue;
                std::string candidate = trimString(std::string(score->m_userName));
                if (candidate.empty()) continue;
                if (suggestion.empty()) suggestion = candidate;

                if (toLowerString(candidate) != wanted) continue;

                int accID = score->m_accountID;
                if (accID <= 0 && score->m_userID > 0 && glm) {
                    accID = glm->accountIDForUserID(score->m_userID);
                }
                if (accID > 0) {
                    if (req.userCb) {
                        req.userCb(true, ResolvedGdUser{accID, score->m_userID, candidate}, "");
                    }
                    return;
                }
                matchedWithoutAccount = true;
            }
        }

        if (matchedWithoutAccount) {
            failRequest(req, tx(
                "Ese jugador no tiene cuenta registrada en Geometry Dash.",
                "That player does not have a registered Geometry Dash account."
            ));
            return;
        }
        if (!suggestion.empty()) {
            failRequest(req, fmt::format(
                "{}",
                std::string_view(tx("es", "en")) == "es"
                    ? fmt::format("No se encontro el usuario exacto '{}'. Quisiste decir '{}'?", req.query, suggestion)
                    : fmt::format("Exact player '{}' not found. Did you mean '{}'?", req.query, suggestion)
            ));
            return;
        }
        failRequest(req, tx(
            "No se encontro ese usuario en Geometry Dash.",
            "That Geometry Dash player was not found."
        ));
    }

    static void resolveLevelResults(Request const& req, CCArray* items) {
        if (items) {
            for (auto* obj : CCArrayExt<CCObject*>(items)) {
                auto* lvl = typeinfo_cast<GJGameLevel*>(obj);
                if (!lvl || lvl->m_levelID.value() != req.levelID) continue;
                auto meta = CollabCreditsService::extractLevelMeta(lvl);
                if (req.levelCb) req.levelCb(true, meta, "");
                return;
            }
        }
        failRequest(req, tx(
            "No se encontro el nivel en Geometry Dash.",
            "Level not found on Geometry Dash."
        ));
    }
};

} // namespace

CollabCreditsService& CollabCreditsService::get() {
    static auto* instance = new CollabCreditsService();
    return *instance;
}

CollabLevelInfo CollabCreditsService::extractLevelMeta(GJGameLevel* level) {
    CollabLevelInfo info;
    if (!level || level->m_levelID.value() <= 0) return info;

    auto* glm = GameLevelManager::get();
    info.levelID = level->m_levelID.value();
    info.levelName = std::string(level->m_levelName);

    int const userID = level->m_userID.value();
    int creatorAccountID = level->m_accountID.value();
    if (creatorAccountID <= 0 && userID > 0 && glm) {
        creatorAccountID = glm->accountIDForUserID(userID);
    }
    info.creatorAccountID = std::max(0, creatorAccountID);

    info.creatorName = std::string(level->m_creatorName);
    if (info.creatorName.empty() && userID > 0 && glm) {
        info.creatorName = glm->userNameForUserID(userID);
    }

    info.stars = std::max(0, level->m_stars.value());
    info.featured = level->m_featured > 0;
    info.epicValue = std::clamp(level->m_isEpic, 0, 3);
    if (info.stars <= 0) {
        info.rateTier = RateTier::Unrated;
    } else if (info.epicValue >= 3) {
        info.rateTier = RateTier::Mythic;
    } else if (info.epicValue == 2) {
        info.rateTier = RateTier::Legendary;
    } else if (info.epicValue == 1) {
        info.rateTier = RateTier::Epic;
    } else if (info.featured) {
        info.rateTier = RateTier::Featured;
    } else {
        info.rateTier = RateTier::Star;
    }
    info.collabPoints = rateTierPoints(info.rateTier);
    info.likes = level->m_likes;
    info.downloads = std::max(0, level->m_downloads);
    info.platformer = level->isPlatformer();

    static constexpr char const* kLengths[] = {"Tiny", "Short", "Medium", "Long", "XL"};
    info.length = info.platformer ? "Plat" : kLengths[std::clamp(level->m_levelLength, 0, 4)];

    if (level->m_autoLevel) {
        info.difficulty = "Auto";
        info.partialDiff = "auto";
    } else if (level->m_demon.value() > 0) {
        switch (level->m_demonDifficulty) {
            case 3:
                info.difficulty = "Easy Demon";
                info.partialDiff = "demon-easy";
                break;
            case 4:
                info.difficulty = "Medium Demon";
                info.partialDiff = "demon-medium";
                break;
            case 5:
                info.difficulty = "Insane Demon";
                info.partialDiff = "demon-insane";
                break;
            case 6:
                info.difficulty = "Extreme Demon";
                info.partialDiff = "demon-extreme";
                break;
            default:
                info.difficulty = "Hard Demon";
                info.partialDiff = "demon-hard";
                break;
        }
    } else {
        switch (level->getAverageDifficulty()) {
            case 1:
                info.difficulty = "Easy";
                info.partialDiff = "easy";
                break;
            case 2:
                info.difficulty = "Normal";
                info.partialDiff = "normal";
                break;
            case 3:
                info.difficulty = "Hard";
                info.partialDiff = "hard";
                break;
            case 4:
                info.difficulty = "Harder";
                info.partialDiff = "harder";
                break;
            case 5:
                info.difficulty = "Insane";
                info.partialDiff = "insane";
                break;
            default:
                info.difficulty = "NA";
                info.partialDiff = "unrated";
                break;
        }
    }

    return info;
}

CollabCreditsService::GdLookupToken CollabCreditsService::lookupUserInGD(
    std::string const& username,
    GdUserLookupCallback callback
) {
    return CollabGdSearchRunner::get().enqueueUser(username, std::move(callback));
}

CollabCreditsService::GdLookupToken CollabCreditsService::lookupLevelInGD(
    int levelID,
    GdLevelLookupCallback callback,
    bool bypassCache
) {
    return CollabGdSearchRunner::get().enqueueLevel(levelID, std::move(callback), bypassCache);
}

void CollabCreditsService::cancelGdLookup(GdLookupToken token) {
    CollabGdSearchRunner::get().cancel(token);
}

std::optional<UserCollabSummary> CollabCreditsService::peekUserSummary(int accountID) const {
    auto it = m_summaryCache.find(accountID);
    if (it == m_summaryCache.end()) return std::nullopt;
    if (std::chrono::steady_clock::now() - it->second.fetched > kSummaryTtl) return std::nullopt;
    return it->second.value;
}

std::optional<LevelCollabResponse> CollabCreditsService::peekLevelCollabs(int levelID) const {
    auto it = m_levelCache.find(levelID);
    if (it == m_levelCache.end()) return std::nullopt;
    if (std::chrono::steady_clock::now() - it->second.fetched > kLevelTtl) return std::nullopt;
    return it->second.value;
}

void CollabCreditsService::invalidateUser(int accountID) {
    m_summaryCache.erase(accountID);
}

void CollabCreditsService::invalidateLevel(int levelID) {
    m_levelCache.erase(levelID);
}

void CollabCreditsService::invalidateAll() {
    m_summaryCache.clear();
    m_levelCache.clear();
}

void CollabCreditsService::fetchUserSummary(int accountID, SummaryCallback callback, bool force) {
    if (accountID <= 0) {
        if (callback) callback(false, {}, "Invalid accountID");
        return;
    }
    if (!force) {
        if (auto hit = peekUserSummary(accountID)) {
            if (callback) callback(true, *hit, "");
            return;
        }
    }
    std::string endpoint = "/api/collabs/user/" + std::to_string(accountID) + "/summary";
    HttpClient::get().get(endpoint, [this, accountID, callback](bool ok, std::string const& response) {
        if (!ok) {
            if (callback) callback(false, {}, formatError(response));
            return;
        }
        auto json = parseJsonObject(response);
        if (!json || !(*json)["summary"].isObject()) {
            if (callback) callback(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        auto summary = parseSummary((*json)["summary"]);
        if (m_summaryCache.size() >= kMaxCacheEntries) m_summaryCache.clear();
        m_summaryCache[accountID] = {summary, std::chrono::steady_clock::now()};
        if (callback) callback(true, summary, "");
    });
}

void CollabCreditsService::fetchUserLevels(
    int accountID,
    std::string const& sort,
    std::string const& tier,
    std::string const& query,
    bool includeHost,
    int offset,
    int limit,
    UserLevelsCallback callback
) {
    if (accountID <= 0) {
        if (callback) callback(false, {}, "Invalid accountID");
        return;
    }
    std::string endpoint = "/api/collabs/user/" + std::to_string(accountID)
        + "?sort=" + HttpClient::encodeQueryParam(sort.empty() ? "rate" : sort)
        + "&tier=" + HttpClient::encodeQueryParam(tier.empty() ? "all" : tier)
        + "&includeHost=" + (includeHost ? "1" : "0")
        + "&offset=" + std::to_string(std::max(0, offset))
        + "&limit=" + std::to_string(std::clamp(limit, 1, 100));
    if (!query.empty()) {
        endpoint += "&q=" + HttpClient::encodeQueryParam(query);
    }
    HttpClient::get().get(endpoint, [this, accountID, callback](bool ok, std::string const& response) {
        if (!ok) {
            if (callback) callback(false, {}, formatError(response));
            return;
        }
        auto json = parseJsonObject(response);
        if (!json) {
            if (callback) callback(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        UserCollabListResponse out;
        out.summary = parseSummary((*json)["summary"]);
        out.sort = (*json)["sort"].asString().unwrapOr("rate");
        out.total = static_cast<int>((*json)["total"].asInt().unwrapOr(0));
        out.offset = static_cast<int>((*json)["offset"].asInt().unwrapOr(0));
        out.limit = static_cast<int>((*json)["limit"].asInt().unwrapOr(50));
        out.hasMore = (*json)["hasMore"].asBool().unwrapOr(false);
        if ((*json)["levels"].isArray()) {
            if (auto arr = (*json)["levels"].asArray()) {
                for (auto const& item : *arr) {
                    auto lvl = parseLevel(item);
                    if (lvl.levelID > 0) out.levels.push_back(std::move(lvl));
                }
            }
        }
        if (m_summaryCache.size() >= kMaxCacheEntries) m_summaryCache.clear();
        m_summaryCache[accountID] = {out.summary, std::chrono::steady_clock::now()};
        if (callback) callback(true, out, "");
    });
}

void CollabCreditsService::fetchLevelCollabs(int levelID, LevelCallback callback, bool force, int creatorAccountID) {
    if (levelID <= 0) {
        if (callback) callback(false, {}, "Invalid levelID");
        return;
    }
    if (!force) {
        if (auto hit = peekLevelCollabs(levelID)) {
            if (callback) callback(true, *hit, "");
            return;
        }
    }
    std::string endpoint = "/api/collabs/level/" + std::to_string(levelID) + optionalIdentityQuery();
    if (creatorAccountID > 0) {
        endpoint += (endpoint.find('?') == std::string::npos ? "?" : "&");
        endpoint += "creatorAccountID=" + std::to_string(creatorAccountID);
    }
    HttpClient::get().get(endpoint, [this, levelID, callback](bool ok, std::string const& response) {
        if (!ok) {
            if (callback) callback(false, {}, formatError(response));
            return;
        }
        auto json = parseJsonObject(response);
        if (!json) {
            if (callback) callback(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        auto parsed = parseLevelResponse(*json);
        if (m_levelCache.size() >= kMaxCacheEntries) m_levelCache.clear();
        m_levelCache[levelID] = {parsed, std::chrono::steady_clock::now()};
        if (callback) callback(true, parsed, "");
    });
}

void CollabCreditsService::addParticipant(
    int levelID,
    int participantAccountID,
    std::string const& participantUsername,
    std::string const& role,
    std::optional<CollabLevelInfo> const& levelMeta,
    LevelCallback callback
) {
    auto identity = community::currentIdentity();
    if (!identity) {
        if (callback) callback(false, {}, tx("Inicia sesion en Geometry Dash primero.", "Log in to Geometry Dash first."));
        return;
    }
    matjson::Value body = matjson::makeObject({
        {"username", identity->username},
        {"accountID", identity->accountID},
        {"participantUsername", participantUsername},
        {"role", role}
    });
    if (participantAccountID > 0) {
        body["participantAccountID"] = participantAccountID;
    }
    if (levelMeta && levelMeta->levelID == levelID) {
        body["levelMeta"] = serializeLevelMeta(*levelMeta);
    }
    std::string endpoint = "/api/collabs/level/" + std::to_string(levelID) + "/add";
    HttpClient::get().post(endpoint, body.dump(matjson::NO_INDENTATION), [this, levelID, callback](bool ok, std::string const& response) {
        if (!ok) {
            if (callback) callback(false, {}, formatError(response));
            return;
        }
        auto json = parseJsonObject(response);
        if (!json) {
            if (callback) callback(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        auto parsed = parseLevelResponse(*json);
        m_levelCache[levelID] = {parsed, std::chrono::steady_clock::now()};
        invalidateParticipants(*this, parsed);
        if (callback) callback(true, parsed, "");
    });
}

void CollabCreditsService::removeParticipant(
    int levelID,
    int targetAccountID,
    std::string const& targetUsername,
    std::optional<CollabLevelInfo> const& levelMeta,
    LevelCallback callback
) {
    auto identity = community::currentIdentity();
    if (!identity) {
        if (callback) callback(false, {}, tx("Inicia sesion en Geometry Dash primero.", "Log in to Geometry Dash first."));
        return;
    }
    matjson::Value body = matjson::makeObject({
        {"username", identity->username},
        {"accountID", identity->accountID},
        {"targetAccountID", targetAccountID},
        {"targetUsername", targetUsername}
    });
    if (levelMeta && levelMeta->levelID == levelID) {
        body["levelMeta"] = serializeLevelMeta(*levelMeta);
    }
    std::string endpoint = "/api/collabs/level/" + std::to_string(levelID) + "/remove";
    HttpClient::get().post(endpoint, body.dump(matjson::NO_INDENTATION), [this, levelID, targetAccountID, callback](bool ok, std::string const& response) {
        if (!ok) {
            if (callback) callback(false, {}, formatError(response));
            return;
        }
        auto json = parseJsonObject(response);
        if (!json) {
            if (callback) callback(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        auto parsed = parseLevelResponse(*json);
        m_levelCache[levelID] = {parsed, std::chrono::steady_clock::now()};
        if (targetAccountID > 0) invalidateUser(targetAccountID);
        invalidateParticipants(*this, parsed);
        if (callback) callback(true, parsed, "");
    });
}

void CollabCreditsService::refreshLevelMeta(
    int levelID,
    std::optional<CollabLevelInfo> const& levelMeta,
    LevelCallback callback
) {
    auto identity = community::currentIdentity();
    if (!identity) {
        if (callback) callback(false, {}, tx("Inicia sesion en Geometry Dash primero.", "Log in to Geometry Dash first."));
        return;
    }
    matjson::Value body = matjson::makeObject({
        {"username", identity->username},
        {"accountID", identity->accountID}
    });
    if (levelMeta && levelMeta->levelID == levelID) {
        body["levelMeta"] = serializeLevelMeta(*levelMeta);
    }
    std::string endpoint = "/api/collabs/level/" + std::to_string(levelID) + "/refresh";
    HttpClient::get().post(endpoint, body.dump(matjson::NO_INDENTATION), [this, levelID, callback](bool ok, std::string const& response) {
        if (!ok) {
            if (callback) callback(false, {}, formatError(response));
            return;
        }
        auto json = parseJsonObject(response);
        if (!json) {
            if (callback) callback(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        auto parsed = parseLevelResponse(*json);
        m_levelCache[levelID] = {parsed, std::chrono::steady_clock::now()};
        invalidateParticipants(*this, parsed);
        if (callback) callback(true, parsed, "");
    });
}

} // namespace paimon::collabs
