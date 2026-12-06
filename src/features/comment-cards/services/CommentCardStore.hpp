#pragma once

// client for /api/comment-cards/* on the paimbnails worker. comment lists ask for
// the author of every cell; requests made in the same frame travel as one batch and
// answers stay cached, so scrolling never waits on the network twice.

#include "../model/CommentCardStyle.hpp"

#include <Geode/Geode.hpp>
#include <chrono>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace paimon::commentcards {

struct CardInfo {
    int accountID = 0;
    std::string username;
    CommentCardStyle style;
    bool shareable = true;
    int likes = 0;
    int copies = 0;
    bool liked = false;
    // read from an old profile config: never saved with comment cards.
    bool legacy = false;
};

struct GalleryPage {
    std::vector<CardInfo> items;
    bool hasMore = false;
    int total = 0;
};

using StyleCallback = geode::CopyableFunction<void(std::optional<CommentCardStyle> const& style)>;
using ResultCallback = geode::CopyableFunction<void(bool ok, std::string const& error)>;
using CardCallback = geode::CopyableFunction<void(bool ok, CardInfo const& card, std::string const& error)>;
using GalleryCallback = geode::CopyableFunction<void(bool ok, GalleryPage const& page, std::string const& error)>;
using LikeCallback = geode::CopyableFunction<void(bool ok, int likes, bool liked, std::string const& error)>;

// what this player sees on screen; nothing here leaves the device.
namespace prefs {
bool showOthers();
void setShowOthers(bool value);
bool motion();
void setMotion(bool value);
bool readable();
void setReadable(bool value);
// remembered answer to "share my card"; the server keeps the real flag.
bool shareMine();
void setShareMine(bool value);
}

int ownAccountID();

class CommentCardStore {
public:
    static CommentCardStore& get();

    // cached card without asking the server; nullopt = not known yet.
    std::optional<std::optional<CommentCardStyle>> peek(int accountID) const;
    // answers from the cache right away, otherwise joins the next batch.
    void request(int accountID, StyleCallback callback);
    void remember(int accountID, std::optional<CommentCardStyle> const& style);
    void forget(int accountID);

    void save(CommentCardStyle const& style, bool shareable, int copiedFrom, CardCallback callback);
    void reset(ResultCallback callback);
    // the player's own card, with likes and copies; falls back to the old profile config.
    void fetchOwn(CardCallback callback);
    void fetchUser(int accountID, CardCallback callback);
    void findByUsername(std::string const& username, CardCallback callback);
    void gallery(std::string const& sort, int offset, GalleryCallback callback);
    void like(int target, bool liked, LikeCallback callback);
    // sets an approved paimon base background, keeping the rest of the card.
    void useCommunityBackground(std::string const& id, ResultCallback callback);

private:
    CommentCardStore() = default;

    struct Entry {
        std::optional<CommentCardStyle> style;
        std::chrono::steady_clock::time_point fetched;
    };

    void scheduleFlush();
    void flush();
    void sendBatch(std::vector<int> ids);
    void resolve(int accountID, std::optional<CommentCardStyle> const& style, bool cacheable);
    std::optional<CommentCardStyle> legacyFallback(int accountID) const;
    void prune();

    std::unordered_map<int, Entry> m_cache;
    std::unordered_map<int, std::vector<StyleCallback>> m_waiting;
    // a request whose answer never came (dropped by HttpClient::cleanTasks) is sent again.
    std::unordered_map<int, std::chrono::steady_clock::time_point> m_waitingSince;
    std::vector<int> m_queue;
    bool m_flushScheduled = false;
    // the worker answered 404: it predates comment cards, use profile configs only.
    bool m_serverMissing = false;
};

} // namespace paimon::commentcards
