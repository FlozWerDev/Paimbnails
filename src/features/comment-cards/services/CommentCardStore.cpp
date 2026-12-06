#include "CommentCardStore.hpp"

#include "../../community-base/services/CommunityClient.hpp"
#include "../../profiles/services/ProfileThumbs.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../managers/ThumbnailAPI.hpp"
#include "../../../utils/HttpClient.hpp"

#include <Geode/binding/GJAccountManager.hpp>
#include <algorithm>
#include <memory>
#include <unordered_set>

using namespace geode::prelude;

namespace paimon::commentcards {

namespace {

using community::tx;

constexpr auto kFoundTtl = std::chrono::minutes(10);
constexpr auto kNoneTtl = std::chrono::minutes(4);
// a failed lookup is retried soon instead of hiding the card for minutes.
constexpr auto kFailTtl = std::chrono::seconds(45);
constexpr auto kStaleWait = std::chrono::seconds(20);
constexpr size_t kMaxEntries = 800;
constexpr size_t kBatchSize = 32;

bool savedBool(char const* key, bool fallback) {
    return Mod::get()->getSavedValue<bool>(key, fallback);
}

// a worker without comment cards answers through its catch-all: a 404 with no error
// code ({"error":"Not found"} or plain text). every comment-card 404 carries a code.
bool routeMissing(std::string const& response) {
    return response.rfind("HTTP 404", 0) == 0 && response.find("\"code\"") == std::string::npos;
}

std::optional<matjson::Value> parseObject(std::string const& body) {
    auto parsed = matjson::parse(body);
    if (!parsed.isOk() || !parsed.unwrap().isObject()) return std::nullopt;
    return parsed.unwrap();
}

std::string notLoggedIn() {
    return tx("Inicia sesion en Geometry Dash para guardar tu tarjeta.", "Log in to Geometry Dash to save your card.");
}

std::string identityQuery(community::Identity const& identity) {
    return "username=" + HttpClient::encodeQueryParam(identity.username)
        + "&accountID=" + std::to_string(identity.accountID);
}

// with account proof the server can mark the viewer's own likes.
std::string viewerSuffix(char separator) {
    auto identity = community::currentIdentity();
    if (!identity || !community::hasAccountProof()) return "";
    return std::string(1, separator) + identityQuery(*identity);
}

std::optional<CardInfo> parseCard(matjson::Value const& json) {
    auto style = parseStyle(json["style"]);
    if (!style) return std::nullopt;
    CardInfo card;
    card.accountID = static_cast<int>(json["accountID"].asInt().unwrapOr(0));
    card.username = json["username"].asString().unwrapOr("");
    card.style = *style;
    card.shareable = json["shareable"].asBool().unwrapOr(true);
    card.likes = static_cast<int>(json["likes"].asInt().unwrapOr(0));
    card.copies = static_cast<int>(json["copies"].asInt().unwrapOr(0));
    card.liked = json["liked"].asBool().unwrapOr(false);
    card.legacy = json["legacy"].asBool().unwrapOr(false);
    return card;
}

std::string failure(std::string const& response) {
    if (community::needsVerification(response)) {
        Loader::get()->queueInMainThread([] { community::promptVerification(); });
    }
    auto brace = response.find('{');
    if (brace != std::string::npos) {
        if (auto json = parseObject(response.substr(brace))) {
            auto code = (*json)["code"].asString().unwrapOr("");
            if (code == "NOT_SHARED") {
                return tx("Ese jugador no comparte su tarjeta.", "That player does not share their card.");
            }
            if (code == "BACKGROUND_NOT_APPROVED") {
                return tx("Ese fondo de la comunidad aun no esta aprobado.", "That community background is not approved yet.");
            }
            if (code == "INVALID_STYLE") {
                return tx("Falta el nivel o el fondo de la tarjeta.", "The card is missing its level or background.");
            }
            if (code == "NOT_FOUND") {
                return tx("Ese jugador no tiene tarjeta.", "That player has no card.");
            }
        }
    }
    return community::describeError(response);
}

// false without sending anything when the player is not logged in.
bool postWithIdentity(std::string const& endpoint, matjson::Value body,
    geode::CopyableFunction<void(bool, std::string const&)> callback) {
    auto identity = community::currentIdentity();
    if (!identity) return false;
    body["username"] = identity->username;
    body["accountID"] = identity->accountID;
    HttpClient::get().post(endpoint, body.dump(matjson::NO_INDENTATION), std::move(callback));
    return true;
}

// keeps the cached profile config in step, so a later profile upload from any
// other editor carries the same legacy fields older clients read.
void syncLegacyCache(int accountID, CommentCardStyle const& style) {
    auto& thumbs = ProfileThumbs::get();
    if (!thumbs.getCachedProfile(accountID)) return;
    auto config = thumbs.getProfileConfig(accountID);
    writeLegacy(style, config);
    thumbs.cacheProfileConfig(accountID, config);
}

// worker without comment cards: same read-modify-write the old editor did.
void legacySave(int accountID, CommentCardStyle const& style, CardCallback callback) {
    ThumbnailAPI::get().downloadProfileConfig(accountID, [accountID, style, callback](bool ok, ProfileConfig const& current) {
        if (!ok) {
            if (callback) callback(false, {}, tx("No se pudo leer tu perfil. Reintenta.", "Could not read your profile. Try again."));
            return;
        }
        ProfileConfig next = current;
        writeLegacy(style, next);
        ThumbnailAPI::get().uploadProfileConfig(accountID, next, [accountID, next, callback](bool saved, std::string const& message) {
            if (!saved) {
                if (callback) callback(false, {}, failure(message));
                return;
            }
            ProfileThumbs::get().cacheProfileConfig(accountID, next);
            CardInfo card;
            card.accountID = accountID;
            card.style = fromLegacy(next);
            card.legacy = true;
            CommentCardStore::get().remember(accountID,
                card.style.type == CardType::None ? std::nullopt : std::optional(card.style));
            if (callback) callback(true, card, "");
        });
    });
}

} // namespace

namespace prefs {
bool showOthers() { return savedBool("comment-cards-show-others", true); }
void setShowOthers(bool value) { Mod::get()->setSavedValue("comment-cards-show-others", value); }
bool motion() { return savedBool("comment-cards-motion", true); }
void setMotion(bool value) { Mod::get()->setSavedValue("comment-cards-motion", value); }
bool readable() { return savedBool("comment-cards-readable", true); }
void setReadable(bool value) { Mod::get()->setSavedValue("comment-cards-readable", value); }
bool shareMine() { return savedBool("comment-cards-share", true); }
void setShareMine(bool value) { Mod::get()->setSavedValue("comment-cards-share", value); }
}

int ownAccountID() {
    auto* account = GJAccountManager::get();
    return account ? account->m_accountID : 0;
}

CommentCardStore& CommentCardStore::get() {
    static CommentCardStore instance;
    return instance;
}

std::optional<std::optional<CommentCardStyle>> CommentCardStore::peek(int accountID) const {
    auto it = m_cache.find(accountID);
    if (it == m_cache.end()) return std::nullopt;
    auto ttl = it->second.style ? kFoundTtl : kNoneTtl;
    if (std::chrono::steady_clock::now() - it->second.fetched > ttl) return std::nullopt;
    return it->second.style;
}

void CommentCardStore::request(int accountID, StyleCallback callback) {
    if (accountID <= 0) {
        if (callback) callback(std::nullopt);
        return;
    }
    if (auto hit = peek(accountID)) {
        if (callback) callback(*hit);
        return;
    }
    auto now = std::chrono::steady_clock::now();
    auto& waiting = m_waiting[accountID];
    bool const first = waiting.empty();
    bool const stale = !first && now - m_waitingSince[accountID] > kStaleWait;
    waiting.push_back(std::move(callback));
    if (!first && !stale) return;
    m_waitingSince[accountID] = now;
    m_queue.push_back(accountID);
    scheduleFlush();
}

void CommentCardStore::remember(int accountID, std::optional<CommentCardStyle> const& style) {
    if (accountID <= 0) return;
    m_cache[accountID] = {style, std::chrono::steady_clock::now()};
    prune();
}

void CommentCardStore::forget(int accountID) {
    m_cache.erase(accountID);
}

void CommentCardStore::scheduleFlush() {
    if (m_flushScheduled) return;
    m_flushScheduled = true;
    // every cell built in this frame joins the same request.
    Loader::get()->queueInMainThread([] {
        if (paimon::isRuntimeShuttingDown()) return;
        CommentCardStore::get().flush();
    });
}

void CommentCardStore::flush() {
    m_flushScheduled = false;
    std::vector<int> ids;
    ids.swap(m_queue);
    std::unordered_set<int> seen;
    std::vector<int> chunk;
    for (int id : ids) {
        if (!seen.insert(id).second) continue;
        chunk.push_back(id);
        if (chunk.size() == kBatchSize) {
            sendBatch(std::move(chunk));
            chunk = {};
        }
    }
    if (!chunk.empty()) sendBatch(std::move(chunk));
}

std::optional<CommentCardStyle> CommentCardStore::legacyFallback(int accountID) const {
    auto style = fromLegacy(ProfileThumbs::get().getProfileConfig(accountID));
    if (style.type == CardType::None) return std::nullopt;
    return style;
}

void CommentCardStore::sendBatch(std::vector<int> ids) {
    if (m_serverMissing) {
        // profile configs fill in later (profile visits, leaderboards): ask again soon.
        for (int id : ids) resolve(id, legacyFallback(id), false);
        return;
    }
    auto list = matjson::Value::array();
    for (int id : ids) list.push(id);
    auto body = matjson::makeObject({{"accountIDs", list}});
    HttpClient::get().post("/api/comment-cards/batch", body.dump(matjson::NO_INDENTATION),
        [ids](bool ok, std::string const& response) {
            if (paimon::isRuntimeShuttingDown()) return;
            auto& store = CommentCardStore::get();
            std::optional<matjson::Value> json;
            if (ok) json = parseObject(response);
            if (!json) {
                if (!ok && routeMissing(response)) {
                    log::info("[CommentCards] server has no comment cards yet; using profile configs");
                    store.m_serverMissing = true;
                }
                for (int id : ids) store.resolve(id, store.legacyFallback(id), false);
                return;
            }
            auto const& styles = (*json)["styles"];
            for (int id : ids) store.resolve(id, parseStyle(styles[std::to_string(id)]), true);
        });
}

void CommentCardStore::resolve(int accountID, std::optional<CommentCardStyle> const& style, bool cacheable) {
    auto fetched = std::chrono::steady_clock::now();
    if (!cacheable) {
        auto ttl = style ? kFoundTtl : kNoneTtl;
        fetched -= std::chrono::duration_cast<std::chrono::steady_clock::duration>(ttl - kFailTtl);
    }
    m_cache[accountID] = {style, fetched};
    prune();

    m_waitingSince.erase(accountID);
    auto it = m_waiting.find(accountID);
    if (it == m_waiting.end()) return;
    auto callbacks = std::move(it->second);
    m_waiting.erase(it);
    for (auto& callback : callbacks) {
        if (callback) callback(style);
    }
}

void CommentCardStore::prune() {
    if (m_cache.size() <= kMaxEntries) return;
    auto now = std::chrono::steady_clock::now();
    std::erase_if(m_cache, [&](auto const& entry) {
        auto ttl = entry.second.style ? kFoundTtl : kNoneTtl;
        return now - entry.second.fetched > ttl;
    });
    while (m_cache.size() > kMaxEntries * 3 / 4) {
        auto oldest = std::min_element(m_cache.begin(), m_cache.end(),
            [](auto const& a, auto const& b) { return a.second.fetched < b.second.fetched; });
        m_cache.erase(oldest);
    }
}

void CommentCardStore::save(CommentCardStyle const& input, bool shareable, int copiedFrom, CardCallback callback) {
    int accountID = ownAccountID();
    if (accountID <= 0) {
        if (callback) callback(false, {}, notLoggedIn());
        return;
    }
    auto style = input;
    style.clamp();
    if (!style.usable()) {
        if (callback) callback(false, {}, tx("Falta el nivel o el fondo de la tarjeta.", "The card is missing its level or background."));
        return;
    }
    if (m_serverMissing) {
        legacySave(accountID, style, std::move(callback));
        return;
    }
    auto body = matjson::makeObject({{"style", serializeStyle(style)}, {"shareable", shareable}});
    if (copiedFrom > 0 && copiedFrom != accountID) body["copiedFrom"] = copiedFrom;
    bool sent = postWithIdentity("/api/comment-cards/save", std::move(body),
        [accountID, style, shareable, callback](bool ok, std::string const& response) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (!ok) {
                if (routeMissing(response)) {
                    CommentCardStore::get().m_serverMissing = true;
                    legacySave(accountID, style, callback);
                    return;
                }
                if (callback) callback(false, {}, failure(response));
                return;
            }
            CardInfo card;
            card.accountID = accountID;
            card.style = style;
            card.shareable = shareable;
            if (auto json = parseObject(response)) {
                if (auto parsed = parseCard((*json)["card"])) card = *parsed;
            }
            CommentCardStore::get().remember(accountID,
                card.style.type == CardType::None ? std::nullopt : std::optional(card.style));
            syncLegacyCache(accountID, card.style);
            prefs::setShareMine(card.shareable);
            if (callback) callback(true, card, "");
        });
    if (!sent && callback) callback(false, {}, notLoggedIn());
}

void CommentCardStore::reset(ResultCallback callback) {
    int accountID = ownAccountID();
    if (accountID <= 0) {
        if (callback) callback(false, notLoggedIn());
        return;
    }
    auto done = [accountID, callback](bool ok, std::string const& error) {
        if (ok) {
            CommentCardStore::get().remember(accountID, std::nullopt);
            syncLegacyCache(accountID, CommentCardStyle{});
        }
        if (callback) callback(ok, error);
    };
    auto legacy = [accountID, done] {
        legacySave(accountID, CommentCardStyle{}, [done](bool ok, CardInfo const&, std::string const& error) {
            done(ok, error);
        });
    };
    if (m_serverMissing) {
        legacy();
        return;
    }
    bool sent = postWithIdentity("/api/comment-cards/reset", matjson::makeObject({}),
        [done, legacy](bool ok, std::string const& response) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (!ok && routeMissing(response)) {
                CommentCardStore::get().m_serverMissing = true;
                legacy();
                return;
            }
            done(ok, ok ? "" : failure(response));
        });
    if (!sent && callback) callback(false, notLoggedIn());
}

void CommentCardStore::fetchUser(int accountID, CardCallback callback) {
    if (accountID <= 0) {
        if (callback) callback(false, {}, tx("Cuenta invalida.", "Invalid account."));
        return;
    }
    // old worker: the card still lives in the profile config.
    auto fallback = [accountID, callback] {
        ThumbnailAPI::get().downloadProfileConfig(accountID, [accountID, callback](bool ok, ProfileConfig const& config) {
            CardInfo card;
            card.accountID = accountID;
            card.legacy = true;
            card.shareable = prefs::shareMine();
            if (ok) card.style = fromLegacy(config);
            else if (auto legacy = CommentCardStore::get().legacyFallback(accountID)) card.style = *legacy;
            if (callback) callback(true, card, "");
        });
    };
    if (m_serverMissing) {
        fallback();
        return;
    }
    HttpClient::get().get(fmt::format("/api/comment-cards/user/{}{}", accountID, viewerSuffix('?')),
        [accountID, callback, fallback](bool ok, std::string const& response) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (!ok) {
                if (routeMissing(response)) {
                    CommentCardStore::get().m_serverMissing = true;
                    fallback();
                    return;
                }
                if (community::isNotFound(response)) {
                    // no card yet: an empty one is a valid answer.
                    CardInfo card;
                    card.accountID = accountID;
                    card.shareable = prefs::shareMine();
                    if (callback) callback(true, card, "");
                    return;
                }
                if (callback) callback(false, {}, failure(response));
                return;
            }
            auto json = parseObject(response);
            auto card = json ? parseCard((*json)["card"]) : std::nullopt;
            if (!card) {
                if (callback) callback(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
                return;
            }
            if (card->accountID <= 0) card->accountID = accountID;
            if (callback) callback(true, *card, "");
        });
}

void CommentCardStore::fetchOwn(CardCallback callback) {
    int accountID = ownAccountID();
    if (accountID <= 0) {
        if (callback) callback(false, {}, notLoggedIn());
        return;
    }
    fetchUser(accountID, [accountID, callback](bool ok, CardInfo const& card, std::string const& error) {
        if (!ok) {
            // offline: start from whatever this client already knows.
            CardInfo local;
            local.accountID = accountID;
            local.shareable = prefs::shareMine();
            if (auto cached = CommentCardStore::get().peek(accountID); cached && *cached) local.style = **cached;
            else if (auto legacy = CommentCardStore::get().legacyFallback(accountID)) local.style = *legacy;
            if (callback) callback(false, local, error);
            return;
        }
        if (callback) callback(true, card, "");
    });
}

void CommentCardStore::findByUsername(std::string const& username, CardCallback callback) {
    if (username.empty() || username.size() > 32) {
        if (callback) callback(false, {}, tx("Escribe un nombre de usuario.", "Type a username."));
        return;
    }
    if (m_serverMissing) {
        if (callback) callback(false, {}, tx("El servidor aun no tiene tarjetas.", "The server has no cards yet."));
        return;
    }
    HttpClient::get().get("/api/comment-cards/find?username=" + HttpClient::encodeQueryParam(username),
        [callback](bool ok, std::string const& response) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (!ok) {
                if (callback) callback(false, {}, failure(response));
                return;
            }
            auto json = parseObject(response);
            auto card = json ? parseCard((*json)["card"]) : std::nullopt;
            if (!card) {
                if (callback) callback(false, {}, tx("Ese jugador no tiene tarjeta.", "That player has no card."));
                return;
            }
            if (callback) callback(true, *card, "");
        });
}

void CommentCardStore::gallery(std::string const& sort, int offset, GalleryCallback callback) {
    if (m_serverMissing) {
        if (callback) callback(false, {}, tx("El servidor aun no tiene la galeria.", "The server has no gallery yet."));
        return;
    }
    auto endpoint = fmt::format("/api/comment-cards/gallery?sort={}&offset={}&limit=4{}",
        sort == "top" ? "top" : "new", std::max(0, offset), viewerSuffix('&'));
    HttpClient::get().get(endpoint, [callback](bool ok, std::string const& response) {
        if (paimon::isRuntimeShuttingDown()) return;
        if (!ok) {
            if (routeMissing(response)) CommentCardStore::get().m_serverMissing = true;
            if (callback) callback(false, {}, failure(response));
            return;
        }
        auto json = parseObject(response);
        if (!json) {
            if (callback) callback(false, {}, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        GalleryPage page;
        page.hasMore = (*json)["hasMore"].asBool().unwrapOr(false);
        page.total = static_cast<int>((*json)["total"].asInt().unwrapOr(0));
        if ((*json)["items"].isArray()) {
            for (auto const& item : (*json)["items"]) {
                if (auto card = parseCard(item)) page.items.push_back(*card);
            }
        }
        if (callback) callback(true, page, "");
    });
}

void CommentCardStore::like(int target, bool liked, LikeCallback callback) {
    bool sent = postWithIdentity("/api/comment-cards/like", matjson::makeObject({{"target", target}, {"value", liked ? 1 : 0}}),
        [liked, callback](bool ok, std::string const& response) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (!ok) {
                if (callback) callback(false, 0, !liked, failure(response));
                return;
            }
            auto json = parseObject(response);
            int likes = json ? static_cast<int>((*json)["likes"].asInt().unwrapOr(0)) : 0;
            bool state = json ? (*json)["liked"].asBool().unwrapOr(liked) : liked;
            if (callback) callback(true, likes, state, "");
        });
    if (!sent && callback) callback(false, 0, !liked, notLoggedIn());
}

void CommentCardStore::useCommunityBackground(std::string const& id, ResultCallback callback) {
    fetchOwn([id, callback](bool ok, CardInfo const& current, std::string const& error) {
        if (!ok) {
            if (callback) callback(false, error);
            return;
        }
        auto style = current.style;
        if (!style.isImage()) {
            // a color card keeps its edge, tint and effect; image settings start from defaults.
            CommentCardStyle base;
            base.edge = style.edge;
            base.edgeColor = style.edgeColor;
            base.effect = style.effect;
            base.tint = style.tint;
            base.tintAmount = style.tintAmount;
            style = base;
        }
        style.type = CardType::Community;
        style.communityId = id;
        CommentCardStore::get().save(style, current.legacy ? prefs::shareMine() : current.shareable, 0,
            [callback](bool saved, CardInfo const&, std::string const& message) {
                if (callback) callback(saved, message);
            });
    });
}

} // namespace paimon::commentcards
