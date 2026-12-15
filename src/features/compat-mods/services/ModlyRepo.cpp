#include "ModlyRepo.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/JsonHelper.hpp"
#include "../../../utils/Localization.hpp"
#include <Geode/Geode.hpp>
#include <matjson.hpp>
#include <algorithm>
#include <utility>

using namespace geode::prelude;

namespace paimon::compat_mods {

namespace {
    // re-entering the tab within this window reuses what is already in memory.
    constexpr auto kCatalogTTL = std::chrono::minutes(10);

    std::string jsonStr(matjson::Value const& v, std::string const& def = "") {
        if (v.isString()) return v.asString().unwrapOr(def);
        return def;
    }

    bool jsonBool(matjson::Value const& v, bool def = false) {
        if (v.isBool()) return v.asBool().unwrapOr(def);
        return def;
    }

    ModlyMod parseMod(matjson::Value const& v) {
        if (!v.isObject()) return {};
        ModlyMod mod;
        mod.id = jsonStr(v["id"]);
        mod.geodeId = jsonStr(v["geodeId"], mod.id);
        mod.name = jsonStr(v["name"]);
        mod.description = jsonStr(v["description"]);
        mod.aboutMd = jsonStr(v["aboutMd"]);
        mod.changelogMd = jsonStr(v["changelogMd"]);
        mod.version = jsonStr(v["version"]);
        mod.geodeVersion = jsonStr(v["geodeVersion"]);
        mod.developer = jsonStr(v["developer"]);
        mod.link = jsonStr(v["link"]);
        mod.gdps = jsonStr(v["gdps"]);
        mod.discord = jsonStr(v["discord"]);
        mod.kofi = jsonStr(v["kofi"]);
        mod.repo = jsonStr(v["repo"], jsonStr(v["repoUrl"]));
        mod.type = jsonStr(v["type"], "mod");
        mod.state = jsonStr(v["state"], jsonStr(v["releaseState"]));
        mod.status = jsonStr(v["status"], "approved");
        mod.fileSha256 = jsonStr(v["fileSha256"]);
        mod.fileSize = std::max<int64_t>(0, paimon::json::integerOr<int64_t>(v["fileSize"]));
        mod.authorAccountID = std::max(0, paimon::json::integerOr<int>(v["authorAccountID"]));
        mod.authorUid = jsonStr(v["authorUid"]);
        if (mod.authorUid.empty() && mod.authorAccountID > 0) {
            mod.authorUid = std::to_string(mod.authorAccountID);
        }
        mod.authorName = jsonStr(v["authorName"]);
        mod.isPrivateRepo = jsonBool(v["isPrivateRepo"]);
        mod.reviewNote = jsonStr(v["reviewNote"]);
        mod.reviewedBy = jsonStr(v["reviewedBy"]);
        mod.downloads = std::max(0, paimon::json::integerOr<int>(v["downloads"]));
        mod.date = paimon::json::integerOr<int64_t>(v["date"]);
        mod.previewCount = std::max(0, paimon::json::integerOr<int>(v["previewCount"]));
        mod.hasLogo = jsonBool(v["hasLogo"]);

        paimon::json::forEachInArray(v["platforms"], [&](auto const& item) {
            auto p = jsonStr(item);
            if (!p.empty()) mod.platforms.push_back(std::move(p));
        });
        paimon::json::forEachInArray(v["tags"], [&](auto const& item) {
            auto t = jsonStr(item);
            if (!t.empty()) mod.tags.push_back(std::move(t));
        });
        paimon::json::forEachInArray(v["platformWarnings"], [&](auto const& item) {
            auto w = jsonStr(item);
            if (!w.empty()) mod.platformWarnings.push_back(std::move(w));
        });
        paimon::json::forEachInArray(v["binaryEntries"], [&](auto const& item) {
            if (item.isObject()) {
                auto bname = jsonStr(item["name"]);
                if (!bname.empty()) mod.binaryEntries.push_back(std::move(bname));
            } else if (item.isString()) {
                auto bname = jsonStr(item);
                if (!bname.empty()) mod.binaryEntries.push_back(std::move(bname));
            }
        });
        return mod;
    }

    ModlyUser parseUser(matjson::Value const& v) {
        if (!v.isObject()) return {};
        ModlyUser user;
        user.uid = jsonStr(v["uid"]);
        user.name = jsonStr(v["name"]);
        user.description = jsonStr(v["description"]);
        user.rank = jsonStr(v["rank"]);
        user.verified = jsonBool(v["verified"]);
        user.hasPhoto = jsonBool(v["hasPhoto"]);
        user.hasBanner = jsonBool(v["hasBanner"]);
        paimon::json::forEachInArray(v["tags"], [&](auto const& tag) {
            auto text = jsonStr(tag);
            if (!text.empty()) user.tags.push_back(std::move(text));
        });
        return user;
    }

    ModlyComment parseComment(matjson::Value const& v) {
        if (!v.isObject()) return {};
        ModlyComment comment;
        comment.text = jsonStr(v["text"]);
        comment.authorUid = jsonStr(v["authorUid"]);
        comment.authorName = jsonStr(v["authorName"]);
        comment.date = paimon::json::integerOr<int64_t>(v["date"]);
        return comment;
    }
} // namespace

ModlyRepo& ModlyRepo::get() {
    static ModlyRepo instance;
    return instance;
}

std::string ModlyRepo::apiBase() const {
    return HttpClient::get().getServerURL() + "/api/compat-mods";
}

std::vector<ModlyMod> ModlyRepo::modsByAuthor(std::string const& uid) const {
    std::vector<ModlyMod> out;
    if (uid.empty()) return out;
    for (auto const& mod : m_mods) {
        if (mod.authorUid == uid) out.push_back(mod);
    }
    return out;
}

ModlyUser const* ModlyRepo::user(std::string const& uid) const {
    auto it = m_users.find(uid);
    return it == m_users.end() ? nullptr : &it->second;
}

void ModlyRepo::deliverCatalog(bool ok) {
    auto pending = std::move(m_pendingCatalog);
    m_pendingCatalog.clear();
    m_catalogInFlight = false;
    for (auto const& cb : pending) cb(ok);
}

void ModlyRepo::fetchCatalog(bool force, CatalogCallback callback) {
    if (!callback || paimon::isRuntimeShuttingDown()) return;
    if (!force && m_hasCatalog && std::chrono::steady_clock::now() - m_catalogFetchedAt < kCatalogTTL) {
        callback(true);
        return;
    }

    m_pendingCatalog.push_back(std::move(callback));
    if (m_catalogInFlight) return;
    m_catalogInFlight = true;

    auto onCatalogResponse = [](bool success, std::string const& response) {
        if (paimon::isRuntimeShuttingDown()) return;
        auto& repo = ModlyRepo::get();

        if (!success) {
            log::warn("[CompatMods] catalog request failed: {}", response);
            repo.deliverCatalog(false);
            return;
        }

        auto parsed = matjson::parse(response);
        if (!parsed.isOk()) {
            log::warn("[CompatMods] catalog is not valid JSON");
            repo.deliverCatalog(false);
            return;
        }

        auto const& json = parsed.unwrap();
        if (!json.isObject() || !json["mods"].isArray() ||
            (json.contains("users") && !json["users"].isArray())) {
            repo.deliverCatalog(false);
            return;
        }
        std::vector<ModlyMod> mods;
        std::unordered_map<std::string, ModlyUser> users;

        paimon::json::forEachInArray(json["users"], [&](auto const& item) {
            auto user = parseUser(item);
            if (!user.uid.empty()) users.emplace(user.uid, std::move(user));
        });
        paimon::json::forEachInArray(json["mods"], [&](auto const& item) {
            auto mod = parseMod(item);
            if (!mod.id.empty() && !mod.name.empty()) {
                if (!mod.authorUid.empty() && users.find(mod.authorUid) == users.end()) {
                    ModlyUser synth;
                    synth.uid = mod.authorUid;
                    synth.name = mod.authorName.empty() ? mod.developer : mod.authorName;
                    synth.verified = true;
                    users.emplace(synth.uid, std::move(synth));
                }
                mods.push_back(std::move(mod));
            }
        });

        repo.m_mods = std::move(mods);
        repo.m_users = std::move(users);
        repo.m_hasCatalog = true;
        repo.m_catalogFetchedAt = std::chrono::steady_clock::now();
        log::info("[CompatMods] catalog loaded: {} mods, {} profiles", repo.m_mods.size(), repo.m_users.size());
        repo.deliverCatalog(true);
    };

    if (force) {
        HttpClient::get().getFresh("/api/compat-mods/catalog", std::move(onCatalogResponse));
    } else {
        HttpClient::get().get("/api/compat-mods/catalog", std::move(onCatalogResponse));
    }
}

void ModlyRepo::fetchPending(PendingCallback callback) {
    if (!callback || paimon::isRuntimeShuttingDown()) return;
    HttpClient::get().getFresh("/api/compat-mods/pending",
        [callback = std::move(callback)](bool success, std::string const& response) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (!success) {
                callback(false, {}, response.empty() ? "Network error" : response);
                return;
            }
            auto parsed = matjson::parse(response);
            if (!parsed.isOk() || !parsed.unwrap().isObject()) {
                callback(false, {}, "Invalid JSON");
                return;
            }
            auto const& json = parsed.unwrap();
            if (!json["mods"].isArray()) {
                callback(false, {}, jsonStr(json["error"], "Forbidden"));
                return;
            }
            std::vector<ModlyMod> pending;
            paimon::json::forEachInArray(json["mods"], [&](auto const& item) {
                auto mod = parseMod(item);
                if (!mod.id.empty() && !mod.name.empty()) pending.push_back(std::move(mod));
            });
            callback(true, pending, "");
        });
}

void ModlyRepo::reviewMod(std::string const& modId, std::string const& action, std::string const& note, ActionCallback callback) {
    if (paimon::isRuntimeShuttingDown()) return;
    if (modId.empty()) {
        if (callback) callback(false, "Missing mod ID");
        return;
    }
    matjson::Value payload = matjson::makeObject({
        {"action", action},
        {"note", note}
    });
    HttpClient::get().postWithAuth(
        "/api/compat-mods/mod/" + HttpClient::encodeQueryParam(modId) + "/review",
        payload.dump(),
        [callback = std::move(callback), action](bool success, std::string const& response) {
            if (paimon::isRuntimeShuttingDown()) return;
            auto parsed = matjson::parse(response);
            if (!success) {
                std::string msg = parsed.isOk() ? jsonStr(parsed.unwrap()["error"], response) : response;
                if (callback) callback(false, msg);
                return;
            }
            if (action == "approve") ModlyRepo::get().invalidateCatalog();
            if (callback) callback(true, "");
        });
}

void ModlyRepo::postComment(std::string const& modId, std::string const& text, ActionCallback callback) {
    if (paimon::isRuntimeShuttingDown()) return;
    matjson::Value payload = matjson::makeObject({{"text", text}});
    HttpClient::get().postWithAuth(
        "/api/compat-mods/mod/" + HttpClient::encodeQueryParam(modId) + "/comments",
        payload.dump(),
        [this, modId, callback = std::move(callback)](bool success, std::string const& response) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (success) m_comments.erase(modId);
            auto parsed = matjson::parse(response);
            std::string msg = !success && parsed.isOk() ? jsonStr(parsed.unwrap()["error"], response) : "";
            if (callback) callback(success, msg);
        });
}

void ModlyRepo::fetchComments(std::string const& modId, bool force, CommentsCallback callback) {
    if (!callback || paimon::isRuntimeShuttingDown()) return;
    if (modId.empty()) {
        callback(false, {});
        return;
    }

    if (!force) {
        auto it = m_comments.find(modId);
        if (it != m_comments.end()) {
            callback(true, it->second);
            return;
        }
    }

    HttpClient::get().get("/api/compat-mods/mod/" + HttpClient::encodeQueryParam(modId) + "/comments",
        [modId, callback = std::move(callback)](bool success, std::string const& response) {
        if (paimon::isRuntimeShuttingDown()) return;

        if (!success) {
            log::warn("[Modly] comments request failed for {}: {}", modId, response);
            callback(false, {});
            return;
        }

        auto parsed = matjson::parse(response);
        if (!parsed.isOk()) {
            callback(false, {});
            return;
        }

        std::vector<ModlyComment> comments;
        auto const& json = parsed.unwrap();
        if (!json.isObject() || !json["comments"].isArray() ||
            (json.contains("users") && !json["users"].isArray())) {
            callback(false, {});
            return;
        }
        paimon::json::forEachInArray(json["comments"], [&](auto const& item) {
            auto comment = parseComment(item);
            if (!comment.text.empty()) comments.push_back(std::move(comment));
        });

        auto& repo = ModlyRepo::get();

        // commenters aren't authors; profiles ride the comments payload.
        paimon::json::forEachInArray(json["users"], [&](auto const& item) {
            auto user = parseUser(item);
            if (!user.uid.empty()) repo.m_users.insert_or_assign(user.uid, std::move(user));
        });

        repo.m_comments[modId] = comments;
        callback(true, comments);
    });
}

std::string ModlyRepo::logoUrl(ModlyMod const& mod) const {
    return apiBase() + "/mod/" + HttpClient::encodeQueryParam(mod.id) + "/logo";
}

std::string ModlyRepo::previewUrl(ModlyMod const& mod, int index) const {
    return previewUrlBase(mod) + std::to_string(index) + ".png";
}

std::string ModlyRepo::previewUrlBase(ModlyMod const& mod) const {
    return apiBase() + "/mod/" + HttpClient::encodeQueryParam(mod.id) + "/screenshot/";
}

std::string ModlyRepo::downloadUrl(ModlyMod const& mod) const {
    if (mod.link.starts_with("http://") || mod.link.starts_with("https://")) return mod.link;
    if (mod.link.starts_with("/")) return HttpClient::get().getServerURL() + mod.link;
    return apiBase() + "/mod/" + HttpClient::encodeQueryParam(mod.id) + "/download";
}

std::string ModlyRepo::photoUrl(ModlyUser const& user) const {
    return HttpClient::get().getServerURL() + "/api/modly/img/user/" + HttpClient::encodeQueryParam(user.uid) + "/photo.png";
}

std::string ModlyRepo::bannerUrl(ModlyUser const& user) const {
    return HttpClient::get().getServerURL() + "/api/modly/img/user/" + HttpClient::encodeQueryParam(user.uid) + "/banner.png";
}

std::string formatModlyDate(int64_t epoch) {
    if (epoch <= 0 || !std::in_range<std::time_t>(epoch)) return "";

    static char const* monthsEs[] = {"ene", "feb", "mar", "abr", "may", "jun",
                                     "jul", "ago", "sep", "oct", "nov", "dic"};
    static char const* monthsEn[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

    std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tm{};
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) return "";
#else
    if (!localtime_r(&t, &tm)) return "";
#endif

    int month = std::clamp(tm.tm_mon, 0, 11);
    bool spanish = Localization::get().getLanguage() == Localization::Language::SPANISH;
    return fmt::format("{} {} {}", tm.tm_mday, spanish ? monthsEs[month] : monthsEn[month], static_cast<int64_t>(tm.tm_year) + 1900);
}

} // namespace paimon::compat_mods
