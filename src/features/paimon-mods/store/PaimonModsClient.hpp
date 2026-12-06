#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace paimon::mods {

struct StoreModImage {
    int slot = 0;          // 0 = cover, 1..3 = screenshots
    std::string url;       // absolute URL
};

struct StoreModSummary {
    std::string id;
    std::string slug;
    int accountID = 0;
    std::string username;
    std::string title;
    std::string tagline;
    std::string description;
    std::string category = "visual";
    std::vector<std::string> tags;
    std::string version = "1.0.0";
    std::vector<std::string> permissions;
    bool isFairPlay = true;
    bool allowRemix = true;
    std::string remixOfId;
    std::string remixOfAuthor;
    std::string status = "pending";
    std::string rejectReason;
    double ratingAvg = 0.0;
    int ratingCount = 0;
    int downloads = 0;
    int commentCount = 0;
    int reportCount = 0;
    int myStars = 0;
    std::string myReview;
    std::string bundleJson;
    std::vector<StoreModImage> images;
    int64_t createdAt = 0;
    int64_t updatedAt = 0;

    std::string coverUrl() const {
        for (auto const& im : images) if (im.slot == 0) return im.url;
        return images.empty() ? std::string() : images.front().url;
    }
};

struct StoreModReview {
    int accountID = 0;
    std::string username;
    int stars = 5;
    std::string reviewText;
    std::string modVersion;
    bool verifiedRun = false;
    int64_t updatedAt = 0;
};

struct StoreModComment {
    std::string id;
    std::string modId;
    std::string parentId;
    int accountID = 0;
    std::string username;
    bool isCreator = false;
    std::string content;
    std::string modVersion;
    bool verifiedRun = false;
    bool isPinned = false;
    int likes = 0;
    int dislikes = 0;
    int myVote = 0;
    int64_t createdAt = 0;
};

struct StoreViewer {
    bool authenticated = false;
    int accountID = 0;
    std::string username;
    bool canModerate = false;
};

struct StoreListResult {
    bool ok = false;
    std::string error;
    bool needsAuth = false;
    bool hasMore = false;
    StoreViewer viewer;
    std::vector<StoreModSummary> mods;
};

struct StoreDetailResult {
    bool ok = false;
    std::string error;
    StoreModSummary mod;
    std::vector<StoreModReview> reviews;
    std::vector<StoreModComment> comments;
    StoreViewer viewer;
};

struct StoreOpResult {
    bool ok = false;
    bool updated = false;
    std::string error;
    bool needsAuth = false;
    std::string id;
    std::string status;
    std::string bundleJson;
    double ratingAvg = 0.0;
    int ratingCount = 0;
};

class PaimonModsClient {
public:
    static PaimonModsClient& get();

    void listMods(std::string const& sort, std::string const& category,
                  bool fairPlayOnly, std::string const& query, int offset, int limit,
                  std::function<void(StoreListResult const&)> cb,
                  bool forceRefresh = false);
    void listMine(std::function<void(StoreListResult const&)> cb, bool forceRefresh = false);
    void listModerationQueue(std::function<void(StoreListResult const&)> cb, bool forceRefresh = false);
    void getDetail(std::string const& modId, std::function<void(StoreDetailResult const&)> cb,
                   bool forceRefresh = false);
    void fetchBundle(std::string const& modId, std::function<void(StoreOpResult const&)> cb,
                     bool forceRefresh = false);
    void publishMod(std::string const& bundleJson, std::string const& title,
                    std::string const& tagline, std::string const& description,
                    std::string const& category, std::string const& changelog,
                    bool allowRemix, std::vector<std::string> const& tags,
                    std::string const& existingStoreId,
                    std::function<void(StoreOpResult const&)> cb);
    // slot 0 = cover, 1..3 = screenshots. `bytes` must be PNG, JPEG or WebP (<= 900KB).
    void uploadModImage(std::string const& modId, int slot, std::vector<uint8_t> const& bytes,
                        std::string const& mime, std::function<void(StoreOpResult const&)> cb);
    void rateMod(std::string const& modId, int stars, std::string const& reviewText,
                 std::function<void(StoreOpResult const&)> cb);
    void postComment(std::string const& modId, std::string const& content,
                     std::string const& parentId, std::function<void(StoreOpResult const&)> cb);
    void voteComment(std::string const& commentId, int value,
                     std::function<void(StoreOpResult const&)> cb);
    void pinComment(std::string const& commentId, std::function<void(StoreOpResult const&)> cb);
    void pingInstall(std::string const& modId);
    void reportMod(std::string const& modId, std::string const& reason,
                   std::function<void(StoreOpResult const&)> cb);
    void reviewMod(std::string const& modId, std::string const& status,
                   std::string const& reason, std::function<void(StoreOpResult const&)> cb);
    void checkUpdatesAndQuarantine();
};

} // namespace paimon::mods
