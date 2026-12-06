#include "IdeasService.hpp"

#include "../../../core/ModAuthFlow.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/AccountVerifier.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SafeText.hpp"

#include <Geode/utils/string.hpp>
#include <algorithm>
#include <charconv>
#include <chrono>

using namespace geode::prelude;

namespace paimon::ideas {

namespace {

struct ParsedFailure {
    int status = 0;
    std::string code;
    std::string message;
    int retryAfter = 0;
};

ParsedFailure parseFailure(std::string const& response) {
    ParsedFailure out;
    if (response.rfind("HTTP ", 0) == 0) {
        auto colon = response.find(':');
        if (colon != std::string::npos) {
            int status = 0;
            auto begin = response.data() + 5;
            std::from_chars(begin, response.data() + colon, status);
            out.status = status;
        }
    }
    auto brace = response.find('{');
    if (brace != std::string::npos) {
        if (auto parsed = matjson::parse(std::string_view(response).substr(brace));
            parsed.isOk() && parsed.unwrap().isObject()) {
            auto const& json = parsed.unwrap();
            out.code = json["code"].asString().unwrapOr("");
            out.message = json["error"].asString().unwrapOr("");
            out.retryAfter = static_cast<int>(json["retryAfter"].asInt().unwrapOr(0));
        }
    }
    return out;
}

bool isAuthErrorCode(std::string_view code) {
    return code == "SESSION_REQUIRED"
        || code == "SESSION_EXPIRED"
        || code == "INVALID_SESSION"
        || code == "IDENTITY_MISMATCH"
        || code == "IDENTITY_REQUIRED";
}

std::string describeIdeaError(ParsedFailure const& f) {
    if (f.code == "SESSION_REQUIRED" || f.code == "IDENTITY_REQUIRED") {
        return tx("Verifica tu cuenta de Geometry Dash en Paimbnails para continuar.",
                  "Verify your Geometry Dash account in Paimbnails to continue.");
    }
    if (f.code == "SESSION_EXPIRED" || f.code == "INVALID_SESSION") {
        return tx("Tu sesion expiro. Vuelve a verificar tu cuenta en Mi Cuenta.",
                  "Your session expired. Verify your account again in My Account.");
    }
    if (f.code == "IDENTITY_MISMATCH") {
        return tx("La sesion no coincide con tu cuenta actual de Geometry Dash.",
                  "Your session does not match your current Geometry Dash account.");
    }
    if (f.code == "BANNED") {
        return tx("Tu cuenta esta baneada en Paimbnails.",
                  "Your account is banned from Paimbnails.");
    }
    if (f.code == "ADMIN_REQUIRED") {
        return tx("Solo el admin flozwer puede aprobar o rechazar ideas.",
                  "Only admin flozwer can approve or reject ideas.");
    }
    if (f.code == "NOT_OWNER") {
        return tx("Solo el autor o un admin puede eliminar esto.",
                  "Only the author or an admin can delete this.");
    }
    if (f.code == "COOLDOWN") {
        if (f.retryAfter > 0) {
            return fmt::format(fmt::runtime(tx("Espera {}s antes de publicar de nuevo.",
                                               "Wait {}s before posting again.")), f.retryAfter);
        }
        return tx("Espera un momento antes de publicar de nuevo.",
                  "Wait a moment before posting again.");
    }
    if (f.code == "DUPLICATE_CONTENT") {
        return tx("Ya publicaste ese mismo contenido recientemente.",
                  "You already posted this exact content recently.");
    }
    if (f.code == "DAILY_LIMIT" || f.code == "RATE_LIMITED" || f.status == 429) {
        return tx("Demasiadas peticiones. Espera un momento e intentalo luego.",
                  "Too many requests. Please wait a moment and try again.");
    }
    if (f.code == "ITEM_LIMIT") {
        return tx("Alcanzaste el limite de ideas. Elimina una anterior primero.",
                  "You reached the idea limit. Delete an older one first.");
    }
    if (f.code == "COMMENT_LIMIT") {
        return tx("Esta idea alcanzo el limite maximo de respuestas.",
                  "This idea reached the maximum number of replies.");
    }
    if (f.code == "INVALID_TITLE") {
        return tx("El titulo debe tener entre 3 y 80 caracteres.",
                  "Title must be between 3 and 80 characters.");
    }
    if (f.code == "INVALID_DESCRIPTION") {
        return tx("La descripcion debe tener entre 5 y 1000 caracteres.",
                  "Description must be between 5 and 1000 characters.");
    }
    if (f.code == "INVALID_COMMENT") {
        return tx("La respuesta debe tener entre 1 y 400 caracteres.",
                  "Reply must be between 1 and 400 characters.");
    }
    if (f.code == "NOT_FOUND" || f.status == 404) {
        return tx("No se encontro el elemento.", "Item not found.");
    }
    if (f.code == "COMMUNITY_UNAVAILABLE" || f.status == 503) {
        return tx("El servidor de Ideas no esta disponible ahora.",
                  "The Ideas server is unavailable right now.");
    }
    if (!f.message.empty()) {
        return paimon::text::sanitizeDisplayText(f.message, 180);
    }
    if (f.status == 0) {
        return tx("Sin conexion con el servidor.", "Could not reach the server.");
    }
    return fmt::format("{} (HTTP {})", tx("Error del servidor", "Server error"), f.status);
}

std::string jsonStr(matjson::Value const& v, char const* key, std::size_t maxBytes = 256) {
    if (!v.isObject() || !v.contains(key)) return {};
    auto raw = v[key].asString().unwrapOr("");
    return paimon::text::sanitizeDisplayText(raw, maxBytes);
}

int64_t jsonInt64(matjson::Value const& v, char const* key, int64_t def = 0) {
    if (!v.isObject() || !v.contains(key)) return def;
    if (auto res = v[key].asInt(); res.isOk()) return res.unwrap();
    if (auto res = v[key].asDouble(); res.isOk()) return static_cast<int64_t>(res.unwrap());
    return def;
}

bool jsonBool(matjson::Value const& v, char const* key, bool def = false) {
    if (!v.isObject() || !v.contains(key)) return def;
    return v[key].asBool().unwrapOr(def);
}

IdeaViewer parseViewer(matjson::Value const& v) {
    IdeaViewer viewer;
    if (!v.isObject()) return viewer;
    viewer.authenticated = jsonBool(v, "authenticated");
    viewer.accountID = static_cast<int>(jsonInt64(v, "accountID"));
    viewer.username = jsonStr(v, "username", 64);
    viewer.isAdmin = jsonBool(v, "isAdmin");
    viewer.canDecide = jsonBool(v, "canDecide");
    return viewer;
}

IdeaItem parseIdea(matjson::Value const& v) {
    IdeaItem item;
    if (!v.isObject()) return item;
    item.id = v["id"].asString().unwrapOr("");
    item.accountID = static_cast<int>(jsonInt64(v, "accountID"));
    item.username = jsonStr(v, "username", 64);
    if (item.username.empty()) item.username = "Unknown";
    item.isAdminAuthor = jsonBool(v, "isAdminAuthor");
    item.title = jsonStr(v, "title", 120);
    item.description = jsonStr(v, "description", 1200);
    item.status = statusFromString(v["status"].asString().unwrapOr("pending"));
    item.decisionNote = jsonStr(v, "decisionNote", 300);
    item.decidedBy = jsonStr(v, "decidedBy", 64);
    item.decidedAt = jsonInt64(v, "decidedAt");
    item.likes = std::max(0, static_cast<int>(jsonInt64(v, "likes")));
    item.dislikes = std::max(0, static_cast<int>(jsonInt64(v, "dislikes")));
    int mv = static_cast<int>(jsonInt64(v, "myVote"));
    item.myVote = (mv == 1 || mv == -1) ? mv : 0;
    item.commentCount = std::max(0, static_cast<int>(jsonInt64(v, "commentCount")));
    item.createdAt = jsonInt64(v, "createdAt");
    item.updatedAt = jsonInt64(v, "updatedAt");
    return item;
}

IdeaComment parseComment(matjson::Value const& v) {
    IdeaComment c;
    if (!v.isObject()) return c;
    c.id = v["id"].asString().unwrapOr("");
    c.ideaId = v["ideaId"].asString().unwrapOr("");
    c.accountID = static_cast<int>(jsonInt64(v, "accountID"));
    c.username = jsonStr(v, "username", 64);
    if (c.username.empty()) c.username = "Unknown";
    c.isAdminAuthor = jsonBool(v, "isAdminAuthor");
    c.content = jsonStr(v, "content", 500);
    c.likes = std::max(0, static_cast<int>(jsonInt64(v, "likes")));
    c.dislikes = std::max(0, static_cast<int>(jsonInt64(v, "dislikes")));
    int mv = static_cast<int>(jsonInt64(v, "myVote"));
    c.myVote = (mv == 1 || mv == -1) ? mv : 0;
    c.createdAt = jsonInt64(v, "createdAt");
    c.updatedAt = jsonInt64(v, "updatedAt");
    return c;
}

char const* filterToQuery(IdeaFilter filter) {
    switch (filter) {
        case IdeaFilter::Pending:  return "pending";
        case IdeaFilter::Approved: return "approved";
        case IdeaFilter::Rejected: return "rejected";
        case IdeaFilter::All:
        default:                   return "all";
    }
}

char const* sortToQuery(IdeaSort sort) {
    switch (sort) {
        case IdeaSort::Top:    return "top";
        case IdeaSort::Likes:  return "likes";
        case IdeaSort::Recent:
        default:               return "recent";
    }
}

template <typename ResultT, typename CallbackT>
void dispatchFail(CallbackT const& cb, std::string const& response) {
    if (paimon::isRuntimeShuttingDown() || !cb) return;
    ResultT res;
    auto f = parseFailure(response);
    res.ok = false;
    res.code = f.code;
    res.needsAuth = isAuthErrorCode(f.code) || f.status == 401;
    res.error = describeIdeaError(f);
    cb(res);
}

template <typename ResultT, typename CallbackT>
void dispatchErrorMsg(CallbackT const& cb, std::string msg, std::string code = "", bool needsAuth = false) {
    if (paimon::isRuntimeShuttingDown() || !cb) return;
    ResultT res;
    res.ok = false;
    res.code = std::move(code);
    res.needsAuth = needsAuth;
    res.error = std::move(msg);
    cb(res);
}

} // namespace

bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

char const* tx(char const* es, char const* en) {
    return isSpanish() ? es : en;
}

bool isValidIdeaId(std::string_view id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

IdeaStatus statusFromString(std::string_view s) {
    if (s == "approved") return IdeaStatus::Approved;
    if (s == "rejected") return IdeaStatus::Rejected;
    return IdeaStatus::Pending;
}

std::string statusToString(IdeaStatus s) {
    switch (s) {
        case IdeaStatus::Approved: return "approved";
        case IdeaStatus::Rejected: return "rejected";
        case IdeaStatus::Pending:
        default:                   return "pending";
    }
}

std::string formatRelativeTimeMs(int64_t epochMs) {
    if (epochMs <= 0) return tx("ahora", "just now");
    int64_t const nowSec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    int64_t const tsSec = epochMs > 100000000000LL ? (epochMs / 1000) : epochMs;
    int64_t diff = std::max<int64_t>(0, nowSec - tsSec);
    bool const es = isSpanish();
    if (diff < 60)       return es ? "ahora" : "just now";
    if (diff < 3600)     return fmt::format(fmt::runtime(es ? "hace {}m" : "{}m ago"), diff / 60);
    if (diff < 86400)    return fmt::format(fmt::runtime(es ? "hace {}h" : "{}h ago"), diff / 3600);
    if (diff < 604800)   return fmt::format(fmt::runtime(es ? "hace {}d" : "{}d ago"), diff / 86400);
    if (diff < 2592000)  return fmt::format(fmt::runtime(es ? "hace {}sem" : "{}w ago"), diff / 604800);
    if (diff < 31536000) return fmt::format(fmt::runtime(es ? "hace {}mes" : "{}mo ago"), diff / 2592000);
    return fmt::format(fmt::runtime(es ? "hace {}a" : "{}y ago"), diff / 31536000);
}

bool hasVerifiedSession() {
    auto acc = AccountVerifier::get().verify();
    if (!acc.loggedIn()) return false;
    return HttpClient::get().hasSessionToken();
}

bool localCanDecide() {
    if (!paimon::modauth::isVerified(true)) return false;
    return geode::utils::string::toLower(paimon::modauth::verifiedUsername()) == "flozwer";
}

IdeasService& IdeasService::get() {
    static IdeasService instance;
    return instance;
}

void IdeasService::listIdeas(IdeaFilter filter, IdeaSort sort, std::string const& query,
    int offset, int limit, ListCallback cb) {
    std::string endpoint = fmt::format(
        "/api/ideas?status={}&sort={}&offset={}&limit={}",
        filterToQuery(filter),
        sortToQuery(sort),
        std::max(0, offset),
        std::clamp(limit, 1, 48)
    );
    std::string cleanQuery = paimon::text::sanitizeDisplayText(query, 64);
    if (!cleanQuery.empty()) {
        endpoint += "&q=" + HttpClient::encodeQueryParam(cleanQuery);
    }

    HttpClient::get().get(endpoint, [cb = std::move(cb)](bool ok, std::string const& resp) {
        if (paimon::isRuntimeShuttingDown() || !cb) return;
        if (!ok) {
            dispatchFail<IdeaListResult>(cb, resp);
            return;
        }
        auto parsed = matjson::parse(resp);
        if (!parsed.isOk() || !parsed.unwrap().isObject()) {
            dispatchErrorMsg<IdeaListResult>(cb, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        auto const& root = parsed.unwrap();
        IdeaListResult out;
        out.ok = root["success"].asBool().unwrapOr(false);
        if (!out.ok) {
            dispatchFail<IdeaListResult>(cb, resp);
            return;
        }
        out.offset = static_cast<int>(jsonInt64(root, "offset"));
        out.hasMore = jsonBool(root, "hasMore");
        if (root.contains("viewer")) out.viewer = parseViewer(root["viewer"]);
        if (root.contains("ideas") && root["ideas"].isArray()) {
            for (auto const& row : root["ideas"]) {
                auto item = parseIdea(row);
                if (isValidIdeaId(item.id)) out.ideas.push_back(std::move(item));
            }
        }
        cb(out);
    });
}

void IdeasService::getIdea(std::string const& ideaId, DetailCallback cb) {
    if (!isValidIdeaId(ideaId)) {
        dispatchErrorMsg<IdeaDetailResult>(cb, tx("ID de idea invalido.", "Invalid idea ID."), "INVALID_ID");
        return;
    }

    HttpClient::get().get("/api/ideas/" + ideaId, [cb = std::move(cb)](bool ok, std::string const& resp) {
        if (paimon::isRuntimeShuttingDown() || !cb) return;
        if (!ok) {
            dispatchFail<IdeaDetailResult>(cb, resp);
            return;
        }
        auto parsed = matjson::parse(resp);
        if (!parsed.isOk() || !parsed.unwrap().isObject()) {
            dispatchErrorMsg<IdeaDetailResult>(cb, tx("Respuesta invalida del servidor.", "Invalid server response."));
            return;
        }
        auto const& root = parsed.unwrap();
        if (!root["success"].asBool().unwrapOr(false) || !root.contains("idea")) {
            dispatchFail<IdeaDetailResult>(cb, resp);
            return;
        }
        IdeaDetailResult out;
        out.ok = true;
        if (root.contains("viewer")) out.viewer = parseViewer(root["viewer"]);
        out.idea = parseIdea(root["idea"]);
        if (root.contains("comments") && root["comments"].isArray()) {
            for (auto const& row : root["comments"]) {
                auto c = parseComment(row);
                if (isValidIdeaId(c.id)) out.comments.push_back(std::move(c));
            }
        }
        cb(out);
    });
}

void IdeasService::createIdea(std::string const& title, std::string const& description, SingleCallback cb) {
    if (!hasVerifiedSession()) {
        dispatchErrorMsg<IdeaSingleResult>(
            cb,
            tx("Verifica tu cuenta de GD en Mi Cuenta para publicar ideas.",
               "Verify your GD account in My Account to post ideas."),
            "SESSION_REQUIRED",
            true
        );
        return;
    }

    auto body = matjson::makeObject({
        {"title", title},
        {"description", description},
    });
    HttpClient::get().postWithAuth("/api/ideas", body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            if (!ok) {
                dispatchFail<IdeaSingleResult>(cb, resp);
                return;
            }
            auto parsed = matjson::parse(resp);
            if (!parsed.isOk() || !parsed.unwrap().isObject() || !parsed.unwrap().contains("idea")) {
                dispatchErrorMsg<IdeaSingleResult>(cb, tx("Respuesta invalida del servidor.", "Invalid server response."));
                return;
            }
            IdeaSingleResult out;
            out.ok = true;
            out.idea = parseIdea(parsed.unwrap()["idea"]);
            cb(out);
        });
}

void IdeasService::createComment(std::string const& ideaId, std::string const& content, CommentCallback cb) {
    if (!isValidIdeaId(ideaId)) {
        dispatchErrorMsg<IdeaCommentResult>(cb, tx("ID de idea invalido.", "Invalid idea ID."), "INVALID_ID");
        return;
    }
    if (!hasVerifiedSession()) {
        dispatchErrorMsg<IdeaCommentResult>(
            cb,
            tx("Verifica tu cuenta de GD en Mi Cuenta para responder.",
               "Verify your GD account in My Account to reply."),
            "SESSION_REQUIRED",
            true
        );
        return;
    }

    auto body = matjson::makeObject({
        {"content", content},
    });
    HttpClient::get().postWithAuth("/api/ideas/" + ideaId + "/comments", body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            if (!ok) {
                dispatchFail<IdeaCommentResult>(cb, resp);
                return;
            }
            auto parsed = matjson::parse(resp);
            if (!parsed.isOk() || !parsed.unwrap().isObject() || !parsed.unwrap().contains("comment")) {
                dispatchErrorMsg<IdeaCommentResult>(cb, tx("Respuesta invalida del servidor.", "Invalid server response."));
                return;
            }
            auto const& root = parsed.unwrap();
            IdeaCommentResult out;
            out.ok = true;
            out.comment = parseComment(root["comment"]);
            out.commentCount = std::max(0, static_cast<int>(jsonInt64(root, "commentCount")));
            cb(out);
        });
}

void IdeasService::voteTarget(std::string const& endpoint, std::string const& targetId, int value, VoteCallback cb) {
    if (!isValidIdeaId(targetId)) {
        dispatchErrorMsg<IdeaVoteResult>(cb, tx("ID invalido.", "Invalid ID."), "INVALID_ID");
        return;
    }
    if (value != -1 && value != 0 && value != 1) {
        dispatchErrorMsg<IdeaVoteResult>(cb, tx("Voto invalido.", "Invalid vote."), "INVALID_VOTE");
        return;
    }
    if (!hasVerifiedSession()) {
        dispatchErrorMsg<IdeaVoteResult>(
            cb,
            tx("Verifica tu cuenta de GD en Mi Cuenta para votar.",
               "Verify your GD account in My Account to vote."),
            "SESSION_REQUIRED",
            true
        );
        return;
    }

    auto body = matjson::makeObject({
        {"value", value},
    });
    HttpClient::get().postWithAuth(endpoint, body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb), targetId](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            if (!ok) {
                dispatchFail<IdeaVoteResult>(cb, resp);
                return;
            }
            auto parsed = matjson::parse(resp);
            if (!parsed.isOk() || !parsed.unwrap().isObject()) {
                dispatchErrorMsg<IdeaVoteResult>(cb, tx("Respuesta invalida del servidor.", "Invalid server response."));
                return;
            }
            auto const& root = parsed.unwrap();
            IdeaVoteResult out;
            out.ok = true;
            out.id = targetId;
            out.likes = std::max(0, static_cast<int>(jsonInt64(root, "likes")));
            out.dislikes = std::max(0, static_cast<int>(jsonInt64(root, "dislikes")));
            int mv = static_cast<int>(jsonInt64(root, "myVote"));
            out.myVote = (mv == 1 || mv == -1) ? mv : 0;
            cb(out);
        });
}

void IdeasService::voteIdea(std::string const& ideaId, int value, VoteCallback cb) {
    voteTarget("/api/ideas/" + ideaId + "/vote", ideaId, value, std::move(cb));
}

void IdeasService::voteComment(std::string const& commentId, int value, VoteCallback cb) {
    voteTarget("/api/ideas/comments/" + commentId + "/vote", commentId, value, std::move(cb));
}

void IdeasService::decideIdea(std::string const& ideaId, IdeaStatus status, std::string const& note, SingleCallback cb) {
    if (!isValidIdeaId(ideaId)) {
        dispatchErrorMsg<IdeaSingleResult>(cb, tx("ID de idea invalido.", "Invalid idea ID."), "INVALID_ID");
        return;
    }
    if (!hasVerifiedSession()) {
        dispatchErrorMsg<IdeaSingleResult>(
            cb,
            tx("Verifica tu sesion de admin primero.", "Verify your admin session first."),
            "SESSION_REQUIRED",
            true
        );
        return;
    }

    auto body = matjson::makeObject({
        {"status", statusToString(status)},
        {"note", note},
    });
    HttpClient::get().postWithAuth("/api/ideas/" + ideaId + "/decision", body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            if (!ok) {
                dispatchFail<IdeaSingleResult>(cb, resp);
                return;
            }
            auto parsed = matjson::parse(resp);
            if (!parsed.isOk() || !parsed.unwrap().isObject() || !parsed.unwrap().contains("idea")) {
                dispatchErrorMsg<IdeaSingleResult>(cb, tx("Respuesta invalida del servidor.", "Invalid server response."));
                return;
            }
            IdeaSingleResult out;
            out.ok = true;
            out.idea = parseIdea(parsed.unwrap()["idea"]);
            cb(out);
        });
}

void IdeasService::deleteIdea(std::string const& ideaId, DeleteCallback cb) {
    if (!isValidIdeaId(ideaId)) {
        dispatchErrorMsg<IdeaDeleteResult>(cb, tx("ID de idea invalido.", "Invalid idea ID."), "INVALID_ID");
        return;
    }
    if (!hasVerifiedSession()) {
        dispatchErrorMsg<IdeaDeleteResult>(
            cb,
            tx("Verifica tu cuenta para eliminar.", "Verify your account to delete."),
            "SESSION_REQUIRED",
            true
        );
        return;
    }
    HttpClient::get().postWithAuth("/api/ideas/" + ideaId + "/delete", "{}",
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            if (!ok) {
                dispatchFail<IdeaDeleteResult>(cb, resp);
                return;
            }
            IdeaDeleteResult out;
            out.ok = true;
            cb(out);
        });
}

void IdeasService::deleteComment(std::string const& commentId, DeleteCallback cb) {
    if (!isValidIdeaId(commentId)) {
        dispatchErrorMsg<IdeaDeleteResult>(cb, tx("ID de comentario invalido.", "Invalid comment ID."), "INVALID_ID");
        return;
    }
    if (!hasVerifiedSession()) {
        dispatchErrorMsg<IdeaDeleteResult>(
            cb,
            tx("Verifica tu cuenta para eliminar.", "Verify your account to delete."),
            "SESSION_REQUIRED",
            true
        );
        return;
    }
    HttpClient::get().postWithAuth("/api/ideas/comments/" + commentId + "/delete", "{}",
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            if (!ok) {
                dispatchFail<IdeaDeleteResult>(cb, resp);
                return;
            }
            IdeaDeleteResult out;
            out.ok = true;
            if (auto parsed = matjson::parse(resp); parsed.isOk() && parsed.unwrap().isObject()) {
                out.commentCount = std::max(0, static_cast<int>(jsonInt64(parsed.unwrap(), "commentCount")));
            }
            cb(out);
        });
}

} // namespace paimon::ideas
