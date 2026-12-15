#include "../../../framework/compat/NativeUI.hpp"
#include "../../../utils/Localization.hpp"
#include "LevelFacts.hpp"
#include "ProgressTracker.hpp"
#include <Geode/Geode.hpp>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace paimon::info {

using paimon::loc::tx;

namespace {

std::string s(std::string const& v) { return std::string(v); }

void add(std::vector<Fact>& out, FactTab tab, std::string label, std::string value,
         bool accent = false) {
    if (value.empty()) return;
    out.push_back({std::move(label), std::move(value), "", tab, FactAction::None, 0, accent});
}

void addAction(std::vector<Fact>& out, FactTab tab, std::string label, std::string value,
               FactAction action, int arg) {
    if (value.empty()) return;
    out.push_back({std::move(label), std::move(value), "", tab, action, arg, true});
}

// only emit numeric rows that carry information. zero downloads on a local
// level is noise; zero likes on an online level is a fact.
void addNumber(std::vector<Fact>& out, FactTab tab, std::string label, int64_t value,
               bool keepZero = false, bool accent = false) {
    if (value == 0 && !keepZero) return;
    add(out, tab, std::move(label), formatThousands(value), accent);
}

void addFlag(std::vector<Fact>& out, FactTab tab, std::string label, bool value) {
    if (!value) return;
    add(out, tab, std::move(label), tx("Si", "Yes"));
}

char const* coinStateName(int verified) {
    switch (verified) {
        case 0:  return tx("Sin verificar", "Unverified");
        case 1:  return tx("Verificadas", "Verified");
        default: return tx("Desconocido", "Unknown");
    }
}

} // namespace

char const* tabName(FactTab tab) {
    switch (tab) {
        case FactTab::Level:    return tx("Nivel", "Level");
        case FactTab::Song:     return "Audio";
        case FactTab::Stats:    return "Stats";
        case FactTab::Raw:      return "Raw";
        default:                return tx("Nivel", "Level");
    }
}

std::string formatThousands(int64_t value) {
    bool negative = value < 0;
    auto digits = std::to_string(negative ? -value : value);

    std::string out;
    out.reserve(digits.size() + digits.size() / 3 + 1);
    int count = 0;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
        if (count > 0 && count % 3 == 0) out.push_back(',');
        out.push_back(*it);
        count++;
    }
    if (negative) out.push_back('-');
    std::reverse(out.begin(), out.end());
    return out;
}

std::string formatDuration(int64_t seconds) {
    if (seconds <= 0) return "";
    int64_t hours = seconds / 3600;
    int64_t minutes = (seconds % 3600) / 60;
    int64_t secs = seconds % 60;
    if (hours > 0) return fmt::format("{}h {}m {}s", hours, minutes, secs);
    if (minutes > 0) return fmt::format("{}m {}s", minutes, secs);
    return fmt::format("{}s", secs);
}

int difficultyValue(GJGameLevel* level) {
    if (!level) return 0;
    if (level->m_autoLevel) return -1;
    if (level->m_demon.value() > 0) {
        switch (level->m_demonDifficulty) {
            case 3:  return 7;
            case 4:  return 8;
            case 5:  return 9;
            case 6:  return 10;
            default: return 6;
        }
    }
    // online levels ship m_difficulty unset, the rating is what the browser
    // reads. main levels are the other way around.
    if (level->m_levelType == GJLevelType::Main) return static_cast<int>(level->m_difficulty);
    return paimon::compat::averageDifficulty(level);
}

// stars the creator asked for, mapped onto the same face values. 0 when the
// level carries no request at all.
int requestedDifficultyValue(GJGameLevel* level) {
    if (!level) return 0;
    if (level->m_autoLevel) return -1;

    int const stars = level->m_starsRequested;
    if (stars <= 0) return 0;
    if (stars == 1) return -1;  // one star is how the game asks for auto
    if (stars == 2) return 1;
    if (stars == 3) return 2;
    if (stars <= 5) return 3;
    if (stars <= 7) return 4;
    if (stars <= 9) return 5;
    return 6;
}

std::string difficultyFaceName(int face) {
    switch (face) {
        case -1: return "Auto";
        case 1:  return tx("Facil", "Easy");
        case 2:  return "Normal";
        case 3:  return tx("Dificil", "Hard");
        case 4:  return tx("Muy dificil", "Harder");
        case 5:  return tx("Insano", "Insane");
        case 6:  return "Demon";
        case 7:  return tx("Demon Facil", "Easy Demon");
        case 8:  return tx("Demon Medio", "Medium Demon");
        case 9:  return tx("Demon Insano", "Insane Demon");
        case 10: return tx("Demon Extremo", "Extreme Demon");
        default: return tx("Sin calificar", "Unrated");
    }
}

std::string difficultyName(GJGameLevel* level) {
    if (!level) return "";

    // an unsubtyped demon is a hard demon; the generic face only shows when
    // difficulty came from stars.
    if (level->m_demon.value() > 0 && difficultyValue(level) == 6) return tx("Demon Duro", "Hard Demon");
    return difficultyFaceName(difficultyValue(level));
}

std::string lengthName(int length) {
    switch (length) {
        case 0:  return "Tiny";
        case 1:  return "Short";
        case 2:  return "Medium";
        case 3:  return "Long";
        case 4:  return "XL";
        case 5:  return tx("Plataformas", "Platformer");
        default: return "";
    }
}

std::string featureName(int featured, int isEpic) {
    switch (isEpic) {
        case 1:  return "Epic";
        case 2:  return "Legendary";
        case 3:  return "Mythic";
        default: break;
    }
    if (featured > 0) return fmt::format("Featured ({})", featured);
    return "";
}

std::vector<Fact> collectFacts(GJGameLevel* level) {
    std::vector<Fact> out;
    if (!level) return out;

    out.reserve(72);

    int levelID = level->m_levelID.value();
    addNumber(out, FactTab::Level, tx("ID del nivel", "Level ID"), levelID, true, true);
    add(out, FactTab::Level, tx("Nombre", "Name"), s(level->m_levelName));

    int original = level->m_originalLevel.value();
    if (original > 0) {
        addAction(out, FactTab::Level, tx("Copia de", "Copy of"), fmt::format("#{}", original),
                  FactAction::OpenOriginal, original);
    }

    auto creator = s(level->m_creatorName);
    int accountID = level->m_accountID.value();
    if (!creator.empty()) {
        if (accountID > 0) {
            addAction(out, FactTab::Level, tx("Creador", "Creator"), creator, FactAction::OpenCreator, accountID);
        } else {
            add(out, FactTab::Level, tx("Creador", "Creator"), creator);
        }
    }
    addNumber(out, FactTab::Level, "User ID", level->m_userID.value());
    addNumber(out, FactTab::Level, "Account ID", accountID);

    auto desc = s(level->getUnpackedLevelDescription());
    if (desc.empty()) desc = s(level->m_levelDesc);
    add(out, FactTab::Level, tx("Descripcion", "Description"), desc);

    addNumber(out, FactTab::Level, tx("Objetos", "Objects"), level->m_objectCount.value(), true);
    add(out, FactTab::Level, tx("Duracion", "Length"), lengthName(level->m_levelLength));
    addNumber(out, FactTab::Level, tx("Version del nivel", "Level version"), level->m_levelVersion, true);

    if (level->m_gameVersion > 0) {
        // robtop stores 2.0 as 20, 2.1 as 21… anything below 10 is a 1.x build.
        int gv = level->m_gameVersion;
        std::string pretty = gv < 10
            ? fmt::format("1.{}", gv)
            : fmt::format("{}.{}", gv / 10, gv % 10);
        add(out, FactTab::Level, tx("Version del juego", "Game version"), fmt::format("{} ({})", pretty, gv));
    }

    add(out, FactTab::Level, tx("Tiempo de edicion", "Working time"), formatDuration(level->m_workingTime));
    add(out, FactTab::Level, tx("Tiempo de edicion (copia)", "Working time (copy)"), formatDuration(level->m_workingTime2));

    add(out, FactTab::Level, tx("Subido", "Uploaded"), s(level->m_uploadDate));
    add(out, FactTab::Level, tx("Actualizado", "Updated"), s(level->m_updateDate));

    addFlag(out, FactTab::Level, tx("Dos jugadores", "Two player"), level->m_twoPlayerMode);
    addFlag(out, FactTab::Level, "Low detail", level->m_lowDetailMode);
    addFlag(out, FactTab::Level, tx("No listado", "Unlisted"), level->m_unlisted);
    addFlag(out, FactTab::Level, tx("Solo amigos", "Friends only"), level->m_friendsOnly);
    addFlag(out, FactTab::Level, tx("Favorito", "Favorited"), level->m_levelFavorited);
    addFlag(out, FactTab::Level, tx("Verificado", "Verified"), level->m_isVerifiedRaw);
    addFlag(out, FactTab::Level, tx("Subido por ti", "Uploaded by you"), level->m_isUploaded);
    addFlag(out, FactTab::Level, "Editable", level->m_isEditable);
    addFlag(out, FactTab::Level, tx("Objetos altos", "High object"), level->m_highObjectsEnabled);
    addFlag(out, FactTab::Level, tx("Objetos ilimitados", "Unlimited objects"), level->m_unlimitedObjectsEnabled);

    int password = level->m_password.value();
    if (password > 0) {
        // 1 means "free copy"; anything else is the 6 digit code with a leading 1.
        add(out, FactTab::Level, tx("Contraseña", "Password"),
            password == 1 ? tx("Copia libre", "Free copy") : fmt::format("{}", password % 1000000), true);
    }

    addNumber(out, FactTab::Level, tx("Carpeta", "Folder"), level->m_levelFolder);
    addNumber(out, FactTab::Level, "Daily ID", level->m_dailyID.value());
    addFlag(out, FactTab::Level, tx("En gauntlet", "In gauntlet"), level->m_gauntletLevel || level->m_gauntletLevelUnlocked);
    addNumber(out, FactTab::Level, tx("Posicion en lista", "List position"), level->m_listPosition);

    if (level->m_songID > 0) {
        addAction(out, FactTab::Song, "Song ID", fmt::format("{}", level->m_songID),
                  FactAction::OpenSong, level->m_songID);
    } else {
        addNumber(out, FactTab::Song, tx("Track oficial", "Official track"), level->m_audioTrack, true);
    }
    add(out, FactTab::Song, tx("Cancion", "Song"), s(level->getSongName()));
    add(out, FactTab::Song, tx("Archivo", "File"), s(level->getAudioFileName()));
    addNumber(out, FactTab::Song, tx("Tamaño (KB)", "Size (KB)"), level->m_songSize);
    add(out, FactTab::Song, tx("Canciones extra", "Extra songs"), s(level->m_songIDs));
    add(out, FactTab::Song, "SFX", s(level->m_sfxIDs));

    add(out, FactTab::Stats, tx("Dificultad", "Difficulty"), difficultyName(level), true);
    addNumber(out, FactTab::Stats, tx("Estrellas", "Stars"), level->m_stars.value(), false, true);
    addNumber(out, FactTab::Stats, tx("Estrellas pedidas", "Requested stars"), level->m_starsRequested);
    add(out, FactTab::Stats, tx("Estado", "Status"), featureName(level->m_featured, level->m_isEpic), true);

    addNumber(out, FactTab::Stats, tx("Descargas", "Downloads"), level->m_downloads, true);
    addNumber(out, FactTab::Stats, "Likes", level->m_likes, true);
    addNumber(out, FactTab::Stats, "Dislikes", level->m_dislikes);

    int votes = level->m_likes + level->m_dislikes;
    if (votes > 0) {
        double ratio = 100.0 * static_cast<double>(level->m_likes) / static_cast<double>(votes);
        add(out, FactTab::Stats, tx("Aprobacion", "Approval"), fmt::format("{:.1f}%", ratio));
    }

    if (level->m_coins > 0) {
        add(out, FactTab::Stats, tx("Monedas", "Coins"),
            fmt::format("{} ({})", level->m_coins, coinStateName(level->m_coinsVerified.value())));
    }
    addNumber(out, FactTab::Stats, tx("Monedas requeridas", "Required coins"), level->m_requiredCoins);

    addNumber(out, FactTab::Stats, tx("Votos de dificultad", "Difficulty votes"), level->m_ratings);
    addNumber(out, FactTab::Stats, tx("Suma de votos", "Vote sum"), level->m_ratingsSum);
    addNumber(out, FactTab::Stats, tx("Votos de estrellas", "Star votes"), level->m_starRatings);
    addNumber(out, FactTab::Stats, tx("Suma de estrellas", "Star sum"), level->m_starRatingsSum);
    addNumber(out, FactTab::Stats, tx("Estrellas minimas", "Min stars"), level->m_minStarRatings);
    addNumber(out, FactTab::Stats, tx("Estrellas maximas", "Max stars"), level->m_maxStarRatings);
    addNumber(out, FactTab::Stats, tx("Votos de demon", "Demon votes"), level->m_demonVotes);

    if (level->m_ratings > 0) {
        double avgVote = static_cast<double>(level->m_ratingsSum) / level->m_ratings;
        add(out, FactTab::Stats, tx("Voto medio de dificultad", "Avg difficulty vote"), fmt::format("{:.2f}", avgVote));
    }

    addNumber(out, FactTab::Stats, tx("Rate sugerido", "Suggested rate"), level->m_rateStars);
    addFlag(out, FactTab::Stats, tx("Feature sugerido", "Suggested feature"), level->m_rateFeature);
    add(out, FactTab::Stats, tx("Sugerido por", "Suggested by"), s(level->m_rateUser));

    // personal records the game keeps per level. attempts, jumps and the two
    // best percentages are not here: levelstatspopup owns those, with charts.
    addNumber(out, FactTab::Stats, tx("Clics", "Clicks"), level->m_clicks.value());
    add(out, FactTab::Stats, tx("Tiempo jugado", "Time played"), formatDuration(level->m_attemptTime.value()));
    addNumber(out, FactTab::Stats, tx("Orbes obtenidos", "Orbs earned"), level->m_orbCompletion.value());

    if (level->isPlatformer()) {
        if (level->m_bestTime > 0) {
            add(out, FactTab::Stats, tx("Mejor tiempo", "Best time"),
                fmt::format("{:.3f}s", static_cast<double>(level->m_bestTime) / 1000.0), true);
        }
        addNumber(out, FactTab::Stats, tx("Mejores puntos", "Best points"), level->m_bestPoints);
    }
    addFlag(out, FactTab::Stats, tx("Completado legitimo", "Legitimate completion"), level->m_isCompletionLegitimate);

    if (auto const* tracked = ProgressTracker::get().find(levelID)) {
        addNumber(out, FactTab::Stats, tx("Veces completado", "Completions"), tracked->completions);
        add(out, FactTab::Stats, tx("Tiempo registrado", "Tracked time"),
            formatDuration(tracked->playSeconds));
    }

    addNumber(out, FactTab::Raw, "Level string (bytes)",
              static_cast<int64_t>(level->m_levelString.size()));
    addNumber(out, FactTab::Raw, "Level rev", level->m_levelRev);
    addNumber(out, FactTab::Raw, "Level index", level->m_levelIndex);
    addNumber(out, FactTab::Raw, "Timestamp", level->m_timestamp);
    addNumber(out, FactTab::Raw, tx("Tipo de nivel", "Level type"), static_cast<int>(level->m_levelType), true);
    addNumber(out, FactTab::Raw, "M_ID", level->m_M_ID);
    addNumber(out, FactTab::Raw, "CHK", level->m_chk);
    add(out, FactTab::Raw, "Capacity string", s(level->m_capacityString));
    add(out, FactTab::Raw, "Record string", s(level->m_recordString));
    add(out, FactTab::Raw, "Personal bests", s(level->m_personalBests));

    return out;
}

} // namespace paimon::info
