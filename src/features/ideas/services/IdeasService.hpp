#pragma once

#include <Geode/Geode.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::ideas {

enum class IdeaStatus {
    Pending = 0,
    Approved = 1,
    Rejected = 2,
};

enum class IdeaFilter {
    All = 0,
    Pending = 1,
    Approved = 2,
    Rejected = 3,
};

enum class IdeaSort {
    Recent = 0,
    Top = 1,
    Likes = 2,
};

struct IdeaViewer {
    bool authenticated = false;
    int accountID = 0;
    std::string username;
    bool isAdmin = false;
    bool canDecide = false;
};

struct IdeaItem {
    std::string id;
    int accountID = 0;
    std::string username;
    bool isAdminAuthor = false;
    std::string title;
    std::string description;
    IdeaStatus status = IdeaStatus::Pending;
    std::string decisionNote;
    std::string decidedBy;
    int64_t decidedAt = 0;
    int likes = 0;
    int dislikes = 0;
    int myVote = 0; // -1, 0, 1
    int commentCount = 0;
    int64_t createdAt = 0;
    int64_t updatedAt = 0;
};

struct IdeaComment {
    std::string id;
    std::string ideaId;
    int accountID = 0;
    std::string username;
    bool isAdminAuthor = false;
    std::string content;
    int likes = 0;
    int dislikes = 0;
    int myVote = 0; // -1, 0, 1
    int64_t createdAt = 0;
    int64_t updatedAt = 0;
};

struct IdeaListResult {
    bool ok = false;
    std::string error;
    std::string code;
    bool needsAuth = false;
    int offset = 0;
    bool hasMore = false;
    IdeaViewer viewer;
    std::vector<IdeaItem> ideas;
};

struct IdeaDetailResult {
    bool ok = false;
    std::string error;
    std::string code;
    bool needsAuth = false;
    IdeaViewer viewer;
    IdeaItem idea;
    std::vector<IdeaComment> comments;
};

struct IdeaSingleResult {
    bool ok = false;
    std::string error;
    std::string code;
    bool needsAuth = false;
    IdeaItem idea;
};

struct IdeaCommentResult {
    bool ok = false;
    std::string error;
    std::string code;
    bool needsAuth = false;
    IdeaComment comment;
    int commentCount = 0;
};

struct IdeaVoteResult {
    bool ok = false;
    std::string error;
    std::string code;
    bool needsAuth = false;
    std::string id;
    int likes = 0;
    int dislikes = 0;
    int myVote = 0;
};

struct IdeaDeleteResult {
    bool ok = false;
    std::string error;
    std::string code;
    bool needsAuth = false;
    int commentCount = 0;
};

bool isSpanish();
char const* tx(char const* es, char const* en);
bool isValidIdeaId(std::string_view id);
IdeaStatus statusFromString(std::string_view s);
std::string statusToString(IdeaStatus s);
std::string formatRelativeTimeMs(int64_t epochMs);
bool hasVerifiedSession();
bool localCanDecide();

class IdeasService {
public:
    using ListCallback = geode::CopyableFunction<void(IdeaListResult const&)>;
    using DetailCallback = geode::CopyableFunction<void(IdeaDetailResult const&)>;
    using SingleCallback = geode::CopyableFunction<void(IdeaSingleResult const&)>;
    using CommentCallback = geode::CopyableFunction<void(IdeaCommentResult const&)>;
    using VoteCallback = geode::CopyableFunction<void(IdeaVoteResult const&)>;
    using DeleteCallback = geode::CopyableFunction<void(IdeaDeleteResult const&)>;

    static IdeasService& get();

    void listIdeas(IdeaFilter filter, IdeaSort sort, std::string const& query,
        int offset, int limit, ListCallback cb);
    void getIdea(std::string const& ideaId, DetailCallback cb);
    void createIdea(std::string const& title, std::string const& description, SingleCallback cb);
    void createComment(std::string const& ideaId, std::string const& content, CommentCallback cb);
    void voteIdea(std::string const& ideaId, int value, VoteCallback cb);
    void voteComment(std::string const& commentId, int value, VoteCallback cb);
    void decideIdea(std::string const& ideaId, IdeaStatus status, std::string const& note, SingleCallback cb);
    void deleteIdea(std::string const& ideaId, DeleteCallback cb);
    void deleteComment(std::string const& commentId, DeleteCallback cb);

private:
    IdeasService() = default;
    void voteTarget(std::string const& endpoint, std::string const& targetId, int value, VoteCallback cb);
};

} // namespace paimon::ideas
