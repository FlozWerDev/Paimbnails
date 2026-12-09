#include "../src/features/paimbnails-news/services/NewsPrivacyHelpers.hpp"

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct TestProvider {
    std::string channelId;
    std::string name;
    bool isPrivate = false;
    bool adminAudit = false;
};

} // namespace

int main() {
    using namespace paimon::news::detail;

    // 1. Discord channel ID validation (17-22 ASCII digits only)
    {
        assert(isValidDiscordChannelId("1476641913582129353"));
        assert(isValidDiscordChannelId("12345678901234567"));      // 17 digits
        assert(isValidDiscordChannelId("1234567890123456789012")); // 22 digits

        assert(!isValidDiscordChannelId(""));
        assert(!isValidDiscordChannelId("1234567890123456"));      // 16 digits
        assert(!isValidDiscordChannelId("12345678901234567890123"));// 23 digits
        assert(!isValidDiscordChannelId("147664191358212935a"));
        assert(!isValidDiscordChannelId("1476;DROP TABLE news;"));
        assert(!isValidDiscordChannelId(" 1476641913582129353"));
    }

    // 2. Private invite code normalization (PAIM-XXXX-XXXX-XXXX)
    {
        assert(normalizePrivateForumCode("PAIM-ABCD-EFGH-2345") == "PAIM-ABCD-EFGH-2345");
        assert(normalizePrivateForumCode("  paim abcd_efgh 2345 ") == "PAIM-ABCD-EFGH-2345");
        assert(normalizePrivateForumCode("abcdefgh2345") == "PAIM-ABCD-EFGH-2345");
        assert(normalizePrivateForumCode("PAIM-WXYZ-JKLM-6789") == "PAIM-WXYZ-JKLM-6789");

        // Reject ambiguous characters (0, O, 1, I), wrong lengths, and bad prefixes
        assert(normalizePrivateForumCode("").empty());
        assert(normalizePrivateForumCode("PAIM-0000-ABCD-2345").empty());
        assert(normalizePrivateForumCode("PAIM-OOOO-ABCD-2345").empty());
        assert(normalizePrivateForumCode("PAIM-1111-ABCD-2345").empty());
        assert(normalizePrivateForumCode("PAIM-IIII-ABCD-2345").empty());
        assert(normalizePrivateForumCode("PAIM-ABCD-EFGH-234").empty());
        assert(normalizePrivateForumCode("TEST-ABCD-EFGH-2345").empty());
        assert(normalizePrivateForumCode("PAIM-ABCD-EFGH-2345-6789").empty());
    }

    // 3. Disk cache filter must exclude private & admin-audited hidden forums
    {
        std::vector<TestProvider> mixed{
            {"1476641913582129353", "Paimbnails", false, false},
            {"888000111222333444", "Secret Community", true, false},
            {"999000111222333444", "Admin Audited", false, true},
            {"1565726192357605446", "Partner Public", false, false},
        };
        auto filtered = filterPublicProvidersForDiskCache(mixed);
        assert(filtered.size() == 2);
        assert(filtered[0].channelId == "1476641913582129353");
        assert(filtered[1].channelId == "1565726192357605446");
        for (auto const& item : filtered) {
            assert(!item.isPrivate);
            assert(!item.adminAudit);
        }
    }

    std::cout << "news_privacy_code_regression: PASS\n";
    return 0;
}
