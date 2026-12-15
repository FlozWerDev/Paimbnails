#include "LevelHistoryModel.hpp"
#include "LevelFacts.hpp"
#include "../../../utils/JsonHelper.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>

using namespace geode::prelude;

namespace paimon::info {

using paimon::loc::tx;

namespace {

int64_t number(matjson::Value const& value, int64_t fallback = 0) {
    if (!value.isNumber()) return fallback;
    return value.asInt().unwrapOr(fallback);
}

// api mixes true booleans with the 0/1 the server used to return.
bool truthy(matjson::Value const& value) {
    if (value.isBool()) return value.asBool().unwrapOr(false);
    return value.isNumber() && value.asInt().unwrapOr(0) != 0;
}

std::string dayOf(std::string const& iso) {
    return iso.size() >= 10 ? iso.substr(0, 10) : iso;
}

// listing snapshots keep the day only; downloads carry the exact hour, worth showing.
std::string clockOf(std::string const& iso) {
    if (iso.size() < 19 || iso[10] != 'T') return "";
    if (iso.compare(11, 8, "00:00:00") == 0) return "";
    return iso.substr(11, 5);
}

std::string timestampOf(matjson::Value const& record) {
    auto stamp = paimon::json::stringOr(record["real_date"]);
    if (stamp.empty()) stamp = paimon::json::stringOr(record["cache_real_date"]);
    return stamp;
}

std::string sourceName(std::string const& type) {
    if (type == "download") return tx("Descarga", "Download");
    if (type == "get") return tx("Consulta", "Query");
    if (type == "manual") return "Manual";
    if (type.rfind("glm_", 0) == 0) return "GLM";
    return type.empty() ? tx("Registro", "Record") : type;
}

// same map the game uses to paint an unrated level's face.
int faceFromStars(int stars) {
    switch (stars) {
        case 1:  return -1;
        case 2:  return 1;
        case 3:  return 2;
        case 4:
        case 5:  return 3;
        case 6:
        case 7:  return 4;
        case 8:
        case 9:  return 5;
        default: return stars >= 10 ? 6 : 0;
    }
}

int demonFace(int demonType) {
    switch (demonType) {
        case 3:  return 7;
        case 4:  return 8;
        case 5:  return 9;
        case 6:  return 10;
        default: return 6;
    }
}

// difficulty votes arrive as numerator and denominator, like robtop's server reply.
int faceOf(matjson::Value const& record, int stars) {
    if (truthy(record["auto"])) return -1;
    if (truthy(record["demon"])) return demonFace(static_cast<int>(number(record["demon_type"])));

    auto denominator = number(record["rating"]);
    auto numerator = number(record["rating_sum"]);
    if (denominator > 0 && numerator > 0) {
        auto face = numerator / denominator;
        if (face >= 6) return 6;
        if (face >= 1) return static_cast<int>(face);
    }
    return faceFromStars(stars);
}

// true only when the snapshot really stores difficulty, not star-derived:
// diffing approximate faces invents changes that never happened.
bool faceIsExact(matjson::Value const& record) {
    if (truthy(record["demon"])) return record["demon_type"].isNumber();
    return number(record["rating"]) > 0;
}

GJFeatureState featureFromTiers(int64_t epic, int64_t featureScore) {
    switch (epic) {
        case 1:  return GJFeatureState::Epic;
        case 2:  return GJFeatureState::Legendary;
        case 3:  return GJFeatureState::Mythic;
        default: break;
    }
    return featureScore > 0 ? GJFeatureState::Featured : GJFeatureState::None;
}

// both rating fields must be present before comparing tiers.
bool featureIsExact(matjson::Value const& record) {
    return record["epic"].isNumber() && record["feature_score"].isNumber();
}

// glm dumps date the dump upload, not the sighting: listed but never deciding
// when anything changed.
bool isLiveSnapshot(matjson::Value const& record) {
    return paimon::json::stringOr(record["record_type"]).rfind("glm_", 0) != 0;
}

HistoryMilestone featureMilestone(GJFeatureState state) {
    switch (state) {
        case GJFeatureState::None:     return HistoryMilestone::Unfeatured;
        case GJFeatureState::Featured: return HistoryMilestone::Featured;
        default:                       return HistoryMilestone::Epic;
    }
}

std::string usernameOf(matjson::Value const& record) {
    auto name = paimon::json::stringOr(record["username"]);
    if (name.empty()) name = paimon::json::stringOr(record["cached_user_info"]["username"]);
    if (name.empty()) name = paimon::json::stringOr(record["cached_user_info"]["non_player_username"]);
    if (name.empty()) name = paimon::json::stringOr(record["real_user_record"]["username"]);
    return name;
}

std::string songOf(matjson::Value const& record) {
    auto name = paimon::json::stringOr(record["song"]["song_name"]);
    if (name.empty()) return "";
    auto artist = paimon::json::stringOr(record["song"]["artist_name"]);
    return artist.empty() ? name : fmt::format("{} - {}", name, artist);
}

HistoryEntry buildEntry(matjson::Value const& record) {
    HistoryEntry entry;
    entry.raw = record;

    auto stamp = timestampOf(record);
    entry.date = dayOf(stamp);
    entry.clock = clockOf(stamp);

    entry.levelName = paimon::json::stringOr(record["level_name"]);
    entry.username = usernameOf(record);
    entry.song = songOf(record);
    entry.source = sourceName(paimon::json::stringOr(record["record_type"]));
    entry.recordID = number(record["id"]);
    entry.invalid = truthy(record["is_invalid"]);

    entry.hasRating = record["stars"].isNumber();
    entry.stars = static_cast<int>(number(record["stars"]));
    entry.face = faceOf(record, entry.stars);
    entry.feature = featureFromTiers(number(record["epic"]), number(record["feature_score"]));

    entry.version = static_cast<int>(number(record["level_version"]));
    entry.downloads = number(record["downloads"], -1);
    entry.likes = number(record["likes"], -1);
    entry.objects = number(record["objects_count"], -1);
    entry.length = static_cast<int>(number(record["length"], -1));
    entry.coins = static_cast<int>(number(record["coins"], -1));
    entry.coinsVerified = truthy(record["coins_verified"]);
    return entry;
}

// first snapshot marks no milestones: the level was already like that, with no
// since-when. marking it would lie about the rate date.
void markMilestones(std::vector<matjson::Value> const& records, LevelHistory& history) {
    bool ratingSeeded = false;
    bool featureSeeded = false;
    int lastStars = 0;
    int lastFace = 0;
    int lastVersion = 0;
    bool lastFaceExact = false;
    auto lastFeature = GJFeatureState::None;

    for (size_t i = 0; i < history.entries.size(); i++) {
        auto& entry = history.entries[i];
        auto const& record = records[i];
        auto index = static_cast<int>(i);

        if (i == 0) entry.milestones.push_back(HistoryMilestone::First);
        if (!isLiveSnapshot(record)) continue;

        if (entry.hasRating) {
            bool exact = faceIsExact(record);
            if (!ratingSeeded) {
                ratingSeeded = true;
            } else if (entry.stars > 0 && lastStars == 0) {
                entry.milestones.push_back(HistoryMilestone::Rated);
                if (history.rateIndex < 0) history.rateIndex = index;
            } else if (entry.stars == 0 && lastStars > 0) {
                entry.milestones.push_back(HistoryMilestone::Unrated);
            } else if (entry.stars != lastStars) {
                entry.milestones.push_back(HistoryMilestone::Restarred);
            } else if (entry.stars > 0 && exact && lastFaceExact && entry.face != lastFace) {
                // counts only past the rate. unrated faces come from crowd votes
                // and drift daily on their own.
                entry.milestones.push_back(HistoryMilestone::Difficulty);
            }
            lastStars = entry.stars;
            if (exact || !lastFaceExact) {
                lastFace = entry.face;
                lastFaceExact = exact;
            }
        }

        if (featureIsExact(record)) {
            if (!featureSeeded) {
                featureSeeded = true;
            } else if (entry.feature != lastFeature) {
                entry.milestones.push_back(featureMilestone(entry.feature));
                if (history.featureIndex < 0 && entry.feature > lastFeature) {
                    history.featureIndex = index;
                }
            }
            lastFeature = entry.feature;
        }

        if (entry.version > 0) {
            if (lastVersion > 0 && entry.version > lastVersion) {
                entry.milestones.push_back(HistoryMilestone::Version);
                history.versionIndex = index;
            }
            lastVersion = std::max(lastVersion, entry.version);
        }
    }
}

// today comes from the api's own cache: user-uploaded old snapshots may arrive
// out of order with stale counters.
void fillCurrentState(matjson::Value const& root, LevelHistory& history) {
    history.levelName = paimon::json::stringOr(root["cache_level_name"]);
    history.username = paimon::json::stringOr(root["cache_username"]);
    history.downloads = number(root["cache_downloads"], -1);
    history.likes = number(root["cache_likes"], -1);
    history.objects = number(root["cache_object_count"], -1);
    history.length = static_cast<int>(number(root["cache_length"], -1));
    history.stars = static_cast<int>(number(root["cache_stars"]));
    history.feature = featureFromTiers(number(root["cache_epic"]), number(root["cache_featured"]));
    history.dailyID = static_cast<int>(number(root["cache_daily_id"]));
    history.deleted = truthy(root["is_deleted"]);
    history.deletedDate = dayOf(paimon::json::stringOr(root["deleted_date"]));

    // faces need demon kind, kept by full snapshots only; the api cache stops
    // at stars. a glm dump fills in when nothing live exists.
    auto newestExactFace = [&history](bool liveOnly) {
        for (auto it = history.entries.rbegin(); it != history.entries.rend(); ++it) {
            if (!it->hasRating || it->face == 0 || !faceIsExact(it->raw)) continue;
            if (liveOnly && !isLiveSnapshot(it->raw)) continue;
            return it->face;
        }
        return 0;
    };

    history.face = faceFromStars(history.stars);
    if (int face = newestExactFace(true)) history.face = face;
    else if (int face = newestExactFace(false)) history.face = face;

    for (auto const& entry : history.entries) {
        history.version = std::max(history.version, entry.version);
    }

    for (auto it = history.entries.rbegin(); it != history.entries.rend(); ++it) {
        if (history.levelName.empty()) history.levelName = it->levelName;
        if (history.username.empty()) history.username = it->username;
        if (history.song.empty()) history.song = it->song;
        if (!history.levelName.empty() && !history.username.empty() && !history.song.empty()) {
            break;
        }
    }
}

} // namespace

LevelHistory parseLevelHistory(matjson::Value const& root) {
    LevelHistory history;
    if (!root.isObject()) return history;

    auto records = root["records"].asArray();
    if (!records.isOk()) return history;

    auto sorted = records.unwrap();
    if (sorted.empty()) return history;

    // iso sorts by plain text compare; id breaks same-day ties.
    std::stable_sort(sorted.begin(), sorted.end(),
        [](matjson::Value const& a, matjson::Value const& b) {
            auto left = timestampOf(a);
            auto right = timestampOf(b);
            if (left != right) return left < right;
            return number(a["id"]) < number(b["id"]);
        });

    history.entries.reserve(sorted.size());
    for (auto const& record : sorted) {
        history.entries.push_back(buildEntry(record));
    }

    markMilestones(sorted, history);
    fillCurrentState(root, history);
    return history;
}

std::string milestoneLabel(HistoryEntry const& entry, HistoryMilestone milestone) {
    switch (milestone) {
        case HistoryMilestone::First:      return tx("PRIMER DATO", "FIRST SEEN");
        case HistoryMilestone::Rated:      return fmt::format("RATE {}", entry.stars);
        case HistoryMilestone::Restarred:  return fmt::format(fmt::runtime(tx("AHORA {}", "NOW {}")), entry.stars);
        case HistoryMilestone::Unrated:    return tx("SIN RATE", "UNRATED");
        case HistoryMilestone::Difficulty: return tx("NUEVA DIFICULTAD", "NEW DIFFICULTY");
        case HistoryMilestone::Featured:   return "FEATURED";
        case HistoryMilestone::Unfeatured: return tx("SIN FEATURE", "UNFEATURED");
        case HistoryMilestone::Version:    return fmt::format("v{}", entry.version);
        case HistoryMilestone::Epic:       break;
    }
    switch (entry.feature) {
        case GJFeatureState::Legendary: return "LEGENDARY";
        case GJFeatureState::Mythic:    return "MYTHIC";
        default:                        return "EPIC";
    }
}

std::vector<HistoryField> describeEntry(HistoryEntry const& entry) {
    std::vector<HistoryField> out;
    out.reserve(32);

    auto const& record = entry.raw;

    auto add = [&out](std::string label, std::string value, bool accent = false) {
        if (value.empty()) return;
        out.push_back({std::move(label), std::move(value), accent});
    };
    auto addCount = [&](std::string label, matjson::Value const& value, bool accent = false) {
        if (!value.isNumber()) return;
        add(std::move(label), formatThousands(number(value)), accent);
    };
    auto addFlag = [&](std::string label, matjson::Value const& value) {
        if (!value.isBool() && !value.isNumber()) return;
        add(std::move(label), truthy(value) ? tx("Si", "Yes") : "No");
    };

    add(tx("Fecha", "Date"), entry.clock.empty() ? entry.date : fmt::format("{}  {}", entry.date, entry.clock),
        true);
    add(tx("Origen", "Source"), entry.source);
    add(tx("ID del registro", "Record ID"), fmt::format("#{}", entry.recordID));

    for (auto milestone : entry.milestones) {
        add(tx("Hito", "Milestone"), milestoneLabel(entry, milestone), true);
    }

    add(tx("Nombre", "Name"), entry.levelName);
    if (!truthy(record["description_encoded"])) add(tx("Descripcion", "Description"), paimon::json::stringOr(record["description"]));

    add(tx("Creador", "Creator"), entry.username);
    addCount("User ID", record["real_user_record"]["user_id"]);
    addCount("Account ID", record["cached_user_info"]["account_id"]);

    add(tx("Dificultad", "Difficulty"), difficultyFaceName(entry.face), true);
    if (entry.hasRating) add(tx("Estrellas", "Stars"), std::to_string(entry.stars), true);
    addCount(tx("Estrellas pedidas", "Requested stars"), record["requested_stars"]);
    if (number(record["rating"]) > 0) {
        add(tx("Votos de dificultad", "Difficulty votes"), fmt::format("{} / {}",
            number(record["rating_sum"]), number(record["rating"])));
    }
    add(tx("Estado", "Status"), featureName(static_cast<int>(number(record["feature_score"])),
                              static_cast<int>(number(record["epic"]))), true);

    addCount(tx("Descargas", "Downloads"), record["downloads"]);
    addCount("Likes", record["likes"]);
    addCount("Dislikes", record["dislikes"]);
    addCount(tx("Objetos", "Objects"), record["objects_count"]);
    add(tx("Duracion", "Length"), lengthName(entry.length));

    if (entry.coins > 0) {
        add(tx("Monedas", "Coins"), fmt::format("{} ({})", entry.coins,
            entry.coinsVerified ? tx("verificadas", "verified") : tx("sin verificar", "unverified")));
    }
    addFlag(tx("Dos jugadores", "Two player"), record["two_player"]);

    if (entry.version > 0) add(tx("Version del nivel", "Level version"), fmt::format("v{}", entry.version));
    auto gameVersion = number(record["game_version"]);
    if (gameVersion > 0) {
        // robtop guarda 2.0 como 20 y 2.1 como 21; por debajo de 10 es un 1.x.
        add(tx("Version del juego", "Game version"), gameVersion < 10
            ? fmt::format("1.{}", gameVersion)
            : fmt::format("{}.{}", gameVersion / 10, gameVersion % 10));
    }
    if (number(record["original"]) > 0) {
        add(tx("Copia de", "Copy of"), fmt::format("#{}", number(record["original"])));
    }

    add(tx("Cancion", "Song"), entry.song);
    addCount("Song ID", record["song"]["online_id"]);
    addCount(tx("Track oficial", "Official track"), record["official_song"]);

    add(tx("Tiempo de edicion", "Working time"), formatDuration(number(record["seconds_spent_editing"])));
    add(tx("Tiempo de edicion (copia)", "Working time (copy)"), formatDuration(number(record["seconds_spent_editing_copies"])));

    auto const& stringInfo = record["level_string_info"];
    if (auto fileSize = number(stringInfo["file_size"]); fileSize > 0) {
        add(tx("Tamaño del archivo", "File size"), fmt::format("{} KB", formatThousands(fileSize / 1024)));
    }
    if (auto rawSize = number(stringInfo["decompressed_file_size"]); rawSize > 0) {
        add(tx("Tamaño descomprimido", "Uncompressed size"), fmt::format("{} KB", formatThousands(rawSize / 1024)));
    }
    if (auto hash = paimon::json::stringOr(stringInfo["sha256"]); hash.size() > 16) {
        add("SHA256", hash.substr(0, 16) + "...");
    }

    addCount("Daily ID", record["daily_id"]);
    if (auto password = number(record["password"]); password > 0) {
        add(tx("Contraseña", "Password"), password == 1 ? tx("Copia libre", "Free copy") : fmt::format("{}", password % 1000000));
    }

    if (entry.invalid) add(tx("Registro invalido", "Invalid record"), tx("Si", "Yes"));
    if (truthy(record["cache_is_dupe"])) add(tx("Duplicado", "Duplicate"), tx("Si", "Yes"));
    if (record["cache_is_public"].isBool() && !truthy(record["cache_is_public"])) {
        add(tx("Publico", "Public"), "No");
    }

    return out;
}

} // namespace paimon::info
