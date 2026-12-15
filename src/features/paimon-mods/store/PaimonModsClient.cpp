#include "PaimonModsClient.hpp"
#include "../../../utils/Base64.hpp"
#include "../kernel/PaimonKernel.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/Localization.hpp"

#include <matjson.hpp>
#include <algorithm>

using namespace geode::prelude;

namespace paimon::mods {

namespace {

using paimon::loc::tx;

std::string extractError(std::string const& resp, bool& needsAuth) {
    needsAuth = false;
    auto brace = resp.find('{');
    if (brace != std::string::npos) {
        if (auto p = matjson::parse(std::string_view(resp).substr(brace)); p.isOk() && p.unwrap().isObject()) {
            auto const& j = p.unwrap();
            auto code = j["code"].asString().unwrapOr("");
            if (code == "SESSION_REQUIRED" || code == "SESSION_EXPIRED" || code == "INVALID_SESSION") {
                needsAuth = true;
            }
            auto err = j["error"].asString().unwrapOr("");
            if (!err.empty()) return err;
        }
    }
    if (resp.find("401") != std::string::npos) needsAuth = true;
    return tx("Error de conexion con el servidor de Paimon Mods.", "Connection error with Paimon Mods server.");
}

StoreViewer parseViewer(matjson::Value const& v) {
    StoreViewer out;
    if (!v.isObject()) return out;
    out.authenticated = v["authenticated"].asBool().unwrapOr(false);
    out.accountID = static_cast<int>(v["accountID"].asInt().unwrapOr(0));
    out.username = v["username"].asString().unwrapOr("");
    out.canModerate = v["canModerate"].asBool().unwrapOr(false);
    return out;
}

StoreModSummary parseSummary(matjson::Value const& v) {
    StoreModSummary m;
    if (!v.isObject()) return m;
    m.id = v["id"].asString().unwrapOr("");
    m.slug = v["slug"].asString().unwrapOr("");
    m.accountID = static_cast<int>(v["accountID"].asInt().unwrapOr(0));
    m.username = v["username"].asString().unwrapOr("Unknown");
    m.title = v["title"].asString().unwrapOr("Unnamed Mod");
    m.tagline = v["tagline"].asString().unwrapOr("");
    m.description = v["description"].asString().unwrapOr("");
    m.category = v["category"].asString().unwrapOr("visual");
    m.version = v["version"].asString().unwrapOr("1.0.0");
    m.isFairPlay = v["isFairPlay"].asBool().unwrapOr(true);
    m.allowRemix = v["allowRemix"].asBool().unwrapOr(true);
    m.remixOfId = v["remixOfId"].asString().unwrapOr("");
    m.remixOfAuthor = v["remixOfAuthor"].asString().unwrapOr("");
    m.status = v["status"].asString().unwrapOr("pending");
    m.rejectReason = v["rejectReason"].asString().unwrapOr("");
    m.ratingAvg = v["ratingAvg"].asDouble().unwrapOr(0.0);
    m.ratingCount = static_cast<int>(v["ratingCount"].asInt().unwrapOr(0));
    m.downloads = static_cast<int>(v["downloads"].asInt().unwrapOr(0));
    m.commentCount = static_cast<int>(v["commentCount"].asInt().unwrapOr(0));
    m.reportCount = static_cast<int>(v["reportCount"].asInt().unwrapOr(0));
    m.bundleJson = v["bundleJson"].asString().unwrapOr("");
    m.createdAt = v["createdAt"].asInt().unwrapOr(0);
    m.updatedAt = v["updatedAt"].asInt().unwrapOr(0);
    if (v.contains("tags") && v["tags"].isArray()) {
        for (auto const& t : v["tags"]) {
            if (auto s = t.asString(); s.isOk()) m.tags.push_back(s.unwrap());
        }
    }
    if (v.contains("permissions") && v["permissions"].isArray()) {
        for (auto const& p : v["permissions"]) {
            if (auto s = p.asString(); s.isOk()) m.permissions.push_back(s.unwrap());
        }
    }
    if (v.contains("images") && v["images"].isArray()) {
        std::string base = HttpClient::get().getServerURL();
        for (auto const& im : v["images"]) {
            if (!im.isObject()) continue;
            StoreModImage img;
            img.slot = static_cast<int>(im["slot"].asInt().unwrapOr(0));
            img.url = im["url"].asString().unwrapOr("");
            if (img.url.empty() || img.slot < 0 || img.slot > 3) continue;
            if (img.url.front() == '/') img.url = base + img.url;
            if (img.url.rfind("https://", 0) != 0) continue;
            m.images.push_back(std::move(img));
        }
    }
    if (v.contains("myRating") && v["myRating"].isObject()) {
        m.myStars = static_cast<int>(v["myRating"]["stars"].asInt().unwrapOr(0));
        m.myReview = v["myRating"]["reviewText"].asString().unwrapOr("");
    }
    return m;
}

} // namespace

PaimonModsClient& PaimonModsClient::get() {
    static PaimonModsClient inst;
    return inst;
}

void PaimonModsClient::listMods(
    std::string const& sort, std::string const& category,
    bool fairPlayOnly, std::string const& query, int offset, int limit,
    std::function<void(StoreListResult const&)> cb,
    bool forceRefresh) {
    std::string ep = fmt::format("/api/mods?sort={}&offset={}&limit={}",
        HttpClient::encodeQueryParam(sort.empty() ? "featured" : sort),
        std::max(0, offset), std::clamp(limit, 1, 48));
    if (!category.empty() && category != "all") {
        ep += "&category=" + HttpClient::encodeQueryParam(category);
    }
    if (fairPlayOnly) ep += "&fairPlay=1";
    if (!query.empty()) ep += "&q=" + HttpClient::encodeQueryParam(query);

    auto handler = [cb = std::move(cb)](bool ok, std::string const& resp) {
        if (paimon::isRuntimeShuttingDown() || !cb) return;
        StoreListResult out;
        if (!ok) {
            out.error = extractError(resp, out.needsAuth);
            cb(out);
            return;
        }
        auto parsed = matjson::parse(resp);
        if (!parsed.isOk() || !parsed.unwrap().isObject()) {
            out.error = tx("Respuesta invalida del servidor.", "Invalid server response.");
            cb(out);
            return;
        }
        auto const& j = parsed.unwrap();
        out.ok = j["success"].asBool().unwrapOr(false);
        out.hasMore = j["hasMore"].asBool().unwrapOr(false);
        if (j.contains("viewer")) out.viewer = parseViewer(j["viewer"]);
        if (j.contains("mods") && j["mods"].isArray()) {
            for (auto const& row : j["mods"]) out.mods.push_back(parseSummary(row));
        }
        if (!out.ok) out.error = extractError(resp, out.needsAuth);
        cb(out);
    };
    if (forceRefresh) HttpClient::get().getFresh(ep, std::move(handler));
    else HttpClient::get().get(ep, std::move(handler));
}

void PaimonModsClient::listMine(std::function<void(StoreListResult const&)> cb, bool forceRefresh) {
    auto handler = [cb = std::move(cb)](bool ok, std::string const& resp) {
        if (paimon::isRuntimeShuttingDown() || !cb) return;
        StoreListResult out;
        if (!ok) { out.error = extractError(resp, out.needsAuth); cb(out); return; }
        auto parsed = matjson::parse(resp);
        if (!parsed.isOk() || !parsed.unwrap().isObject()) { out.error = tx("Respuesta invalida", "Invalid response"); cb(out); return; }
        auto const& j = parsed.unwrap();
        out.ok = j["success"].asBool().unwrapOr(false);
        if (j.contains("mods") && j["mods"].isArray()) {
            for (auto const& row : j["mods"]) out.mods.push_back(parseSummary(row));
        }
        if (!out.ok) out.error = extractError(resp, out.needsAuth);
        cb(out);
    };
    if (forceRefresh) HttpClient::get().getFresh("/api/mods/mine", std::move(handler));
    else HttpClient::get().get("/api/mods/mine", std::move(handler));
}

void PaimonModsClient::listModerationQueue(std::function<void(StoreListResult const&)> cb, bool forceRefresh) {
    auto handler = [cb = std::move(cb)](bool ok, std::string const& resp) {
        if (paimon::isRuntimeShuttingDown() || !cb) return;
        StoreListResult out;
        if (!ok) { out.error = extractError(resp, out.needsAuth); cb(out); return; }
        auto parsed = matjson::parse(resp);
        if (!parsed.isOk() || !parsed.unwrap().isObject()) { out.error = tx("Respuesta invalida", "Invalid response"); cb(out); return; }
        auto const& j = parsed.unwrap();
        out.ok = j["success"].asBool().unwrapOr(false);
        if (j.contains("mods") && j["mods"].isArray()) {
            for (auto const& row : j["mods"]) out.mods.push_back(parseSummary(row));
        }
        if (!out.ok) out.error = extractError(resp, out.needsAuth);
        cb(out);
    };
    if (forceRefresh) HttpClient::get().getFresh("/api/mods/moderation/queue", std::move(handler));
    else HttpClient::get().get("/api/mods/moderation/queue", std::move(handler));
}

void PaimonModsClient::getDetail(std::string const& modId, std::function<void(StoreDetailResult const&)> cb, bool forceRefresh) {
    std::string ep = "/api/mods/" + HttpClient::encodeQueryParam(modId);
    auto handler = [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreDetailResult out;
            bool dummyAuth = false;
            if (!ok) { out.error = extractError(resp, dummyAuth); cb(out); return; }
            auto parsed = matjson::parse(resp);
            if (!parsed.isOk() || !parsed.unwrap().isObject()) { out.error = tx("Respuesta invalida", "Invalid response"); cb(out); return; }
            auto const& j = parsed.unwrap();
            out.ok = j["success"].asBool().unwrapOr(false);
            if (j.contains("mod")) out.mod = parseSummary(j["mod"]);
            if (j.contains("viewer")) out.viewer = parseViewer(j["viewer"]);
            if (j.contains("reviews") && j["reviews"].isArray()) {
                for (auto const& r : j["reviews"]) {
                    StoreModReview rv;
                    rv.accountID = static_cast<int>(r["accountID"].asInt().unwrapOr(0));
                    rv.username = r["username"].asString().unwrapOr("Unknown");
                    rv.stars = static_cast<int>(r["stars"].asInt().unwrapOr(5));
                    rv.reviewText = r["reviewText"].asString().unwrapOr("");
                    rv.modVersion = r["modVersion"].asString().unwrapOr("1.0.0");
                    rv.verifiedRun = r["verifiedRun"].asBool().unwrapOr(false);
                    rv.updatedAt = r["updatedAt"].asInt().unwrapOr(0);
                    out.reviews.push_back(std::move(rv));
                }
            }
            if (j.contains("comments") && j["comments"].isArray()) {
                for (auto const& c : j["comments"]) {
                    StoreModComment cm;
                    cm.id = c["id"].asString().unwrapOr("");
                    cm.modId = c["modId"].asString().unwrapOr("");
                    cm.parentId = c["parentId"].asString().unwrapOr("");
                    cm.accountID = static_cast<int>(c["accountID"].asInt().unwrapOr(0));
                    cm.username = c["username"].asString().unwrapOr("Unknown");
                    cm.isCreator = c["isCreator"].asBool().unwrapOr(false);
                    cm.content = c["content"].asString().unwrapOr("");
                    cm.modVersion = c["modVersion"].asString().unwrapOr("1.0.0");
                    cm.verifiedRun = c["verifiedRun"].asBool().unwrapOr(false);
                    cm.isPinned = c["isPinned"].asBool().unwrapOr(false);
                    cm.likes = static_cast<int>(c["likes"].asInt().unwrapOr(0));
                    cm.dislikes = static_cast<int>(c["dislikes"].asInt().unwrapOr(0));
                    cm.myVote = static_cast<int>(c["myVote"].asInt().unwrapOr(0));
                    cm.createdAt = c["createdAt"].asInt().unwrapOr(0);
                    out.comments.push_back(std::move(cm));
                }
            }
            if (!out.ok) out.error = extractError(resp, dummyAuth);
            cb(out);
        };
    if (forceRefresh) HttpClient::get().getFresh(ep, std::move(handler));
    else HttpClient::get().get(ep, std::move(handler));
}

void PaimonModsClient::fetchBundle(std::string const& modId, std::function<void(StoreOpResult const&)> cb, bool forceRefresh) {
    std::string ep = "/api/mods/" + HttpClient::encodeQueryParam(modId) + "/bundle";
    auto handler = [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreOpResult out;
            if (!ok) { out.error = extractError(resp, out.needsAuth); cb(out); return; }
            auto parsed = matjson::parse(resp);
            if (parsed.isOk() && parsed.unwrap().isObject()) {
                auto const& j = parsed.unwrap();
                out.ok = j["success"].asBool().unwrapOr(false);
                out.id = j["id"].asString().unwrapOr("");
                out.bundleJson = j["bundleJson"].asString().unwrapOr("");
            }
            if (!out.ok) out.error = extractError(resp, out.needsAuth);
            cb(out);
        };
    if (forceRefresh) HttpClient::get().getFresh(ep, std::move(handler));
    else HttpClient::get().get(ep, std::move(handler));
}

void PaimonModsClient::publishMod(
    std::string const& bundleJson, std::string const& title,
    std::string const& tagline, std::string const& description,
    std::string const& category, std::string const& changelog,
    bool allowRemix, std::vector<std::string> const& tags,
    std::string const& existingStoreId,
    std::function<void(StoreOpResult const&)> cb) {
    auto tagArr = matjson::Value::array();
    for (auto const& t : tags) {
        if (!t.empty() && tagArr.size() < 8) tagArr.push(t.substr(0, 24));
    }
    auto body = matjson::makeObject({
        {"bundleJson", bundleJson},
        {"title", title},
        {"tagline", tagline},
        {"description", description},
        {"category", category},
        {"changelog", changelog},
        {"allowRemix", allowRemix},
        {"tags", tagArr},
    });
    if (!existingStoreId.empty()) {
        body["modId"] = existingStoreId;
    }
    HttpClient::get().post("/api/mods", body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreOpResult out;
            if (!ok) { out.error = extractError(resp, out.needsAuth); cb(out); return; }
            auto parsed = matjson::parse(resp);
            if (parsed.isOk() && parsed.unwrap().isObject()) {
                auto const& j = parsed.unwrap();
                out.ok = j["success"].asBool().unwrapOr(false);
                out.updated = j["updated"].asBool().unwrapOr(false);
                if (j.contains("mod")) {
                    out.id = j["mod"]["id"].asString().unwrapOr("");
                    out.status = j["mod"]["status"].asString().unwrapOr("");
                }
            }
            if (!out.ok) out.error = extractError(resp, out.needsAuth);
            cb(out);
        });
}

void PaimonModsClient::uploadModImage(
    std::string const& modId, int slot, std::vector<uint8_t> const& bytes,
    std::string const& mime, std::function<void(StoreOpResult const&)> cb) {
    std::string dataUrl = "data:" + mime + ";base64," + paimon::base64Encode(bytes);
    auto body = matjson::makeObject({{"slot", slot}, {"image", dataUrl}});
    HttpClient::get().post("/api/mods/" + HttpClient::encodeQueryParam(modId) + "/images",
        body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreOpResult out;
            if (!ok) { out.error = extractError(resp, out.needsAuth); cb(out); return; }
            auto parsed = matjson::parse(resp);
            if (parsed.isOk() && parsed.unwrap().isObject()) out.ok = parsed.unwrap()["success"].asBool().unwrapOr(false);
            if (!out.ok) out.error = extractError(resp, out.needsAuth);
            cb(out);
        });
}

void PaimonModsClient::rateMod(
    std::string const& modId, int stars, std::string const& reviewText,
    std::function<void(StoreOpResult const&)> cb) {
    auto body = matjson::makeObject({{"stars", stars}, {"reviewText", reviewText}});
    HttpClient::get().post("/api/mods/" + HttpClient::encodeQueryParam(modId) + "/rate",
        body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreOpResult out;
            if (!ok) { out.error = extractError(resp, out.needsAuth); cb(out); return; }
            auto parsed = matjson::parse(resp);
            if (parsed.isOk() && parsed.unwrap().isObject()) {
                auto const& j = parsed.unwrap();
                out.ok = j["success"].asBool().unwrapOr(false);
                out.ratingAvg = j["ratingAvg"].asDouble().unwrapOr(0.0);
                out.ratingCount = static_cast<int>(j["ratingCount"].asInt().unwrapOr(0));
            }
            if (!out.ok) out.error = extractError(resp, out.needsAuth);
            cb(out);
        });
}

void PaimonModsClient::postComment(
    std::string const& modId, std::string const& content,
    std::string const& parentId, std::function<void(StoreOpResult const&)> cb) {
    auto body = matjson::makeObject({{"content", content}, {"parentId", parentId}});
    HttpClient::get().post("/api/mods/" + HttpClient::encodeQueryParam(modId) + "/comments",
        body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreOpResult out;
            if (!ok) { out.error = extractError(resp, out.needsAuth); cb(out); return; }
            auto parsed = matjson::parse(resp);
            if (parsed.isOk() && parsed.unwrap().isObject()) {
                out.ok = parsed.unwrap()["success"].asBool().unwrapOr(false);
            }
            if (!out.ok) out.error = extractError(resp, out.needsAuth);
            cb(out);
        });
}

void PaimonModsClient::voteComment(
    std::string const& commentId, int value, std::function<void(StoreOpResult const&)> cb) {
    auto body = matjson::makeObject({{"value", value}});
    HttpClient::get().post("/api/mods/comments/" + HttpClient::encodeQueryParam(commentId) + "/vote",
        body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreOpResult out;
            out.ok = ok;
            if (!ok) out.error = extractError(resp, out.needsAuth);
            cb(out);
        });
}

void PaimonModsClient::pinComment(std::string const& commentId, std::function<void(StoreOpResult const&)> cb) {
    HttpClient::get().post("/api/mods/comments/" + HttpClient::encodeQueryParam(commentId) + "/pin", "{}",
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreOpResult out;
            out.ok = ok;
            if (!ok) out.error = extractError(resp, out.needsAuth);
            cb(out);
        });
}

void PaimonModsClient::pingInstall(std::string const& modId) {
    if (modId.empty()) return;
    HttpClient::get().post("/api/mods/" + HttpClient::encodeQueryParam(modId) + "/install-ping", "{}",
        [](bool, std::string const&) {});
}

void PaimonModsClient::reportMod(
    std::string const& modId, std::string const& reason, std::function<void(StoreOpResult const&)> cb) {
    auto body = matjson::makeObject({{"reason", reason}});
    HttpClient::get().post("/api/mods/" + HttpClient::encodeQueryParam(modId) + "/report",
        body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreOpResult out;
            out.ok = ok;
            if (!ok) out.error = extractError(resp, out.needsAuth);
            cb(out);
        });
}

void PaimonModsClient::reviewMod(
    std::string const& modId, std::string const& status,
    std::string const& reason, std::function<void(StoreOpResult const&)> cb) {
    auto body = matjson::makeObject({{"status", status}, {"reason", reason}});
    HttpClient::get().post("/api/mods/" + HttpClient::encodeQueryParam(modId) + "/review",
        body.dump(matjson::NO_INDENTATION),
        [cb = std::move(cb)](bool ok, std::string const& resp) {
            if (paimon::isRuntimeShuttingDown() || !cb) return;
            StoreOpResult out;
            out.ok = ok;
            if (!ok) out.error = extractError(resp, out.needsAuth);
            cb(out);
        });
}

void PaimonModsClient::checkUpdatesAndQuarantine() {
    auto mods = PaimonKernel::get().listMods();
    matjson::Value installed = matjson::Value::object();
    int count = 0;
    for (auto const* m : mods) {
        if (!m->storeId.empty()) {
            installed[m->storeId] = m->document.manifest.version;
            ++count;
        }
    }
    if (count == 0) return;
    auto body = matjson::makeObject({{"installed", installed}});
    HttpClient::get().post("/api/mods/check-updates", body.dump(matjson::NO_INDENTATION),
        [](bool ok, std::string const& resp) {
            if (!ok || paimon::isRuntimeShuttingDown()) return;
            auto parsed = matjson::parse(resp);
            if (!parsed.isOk() || !parsed.unwrap().isObject()) return;
            auto const& j = parsed.unwrap();
            if (j.contains("quarantined") && j["quarantined"].isArray()) {
                std::vector<std::string> qIds;
                for (auto const& v : j["quarantined"]) {
                    if (auto s = v.asString(); s.isOk()) qIds.push_back(s.unwrap());
                }
                if (!qIds.empty()) PaimonKernel::get().applyQuarantineList(qIds);
            }
        });
}

} // namespace paimon::mods
