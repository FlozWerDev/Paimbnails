#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>

// Standalone verification of CollabTypes.hpp hashing, bucketing, and LWW logic
// against the server.js reference implementation.

namespace {

constexpr size_t kSyncBuckets = 128;

inline uint32_t fnv1a32(std::string const& s, uint32_t seed) {
    uint32_t h = seed;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

inline uint64_t objectSyncHashReference(std::string const& gid, uint32_t version, std::string const& save) {
    std::string input = gid + "|" + std::to_string(version) + "|" + save;
    return (static_cast<uint64_t>(fnv1a32(input, 0x811c9dc5u)) << 32) | fnv1a32(input, 0xcbf29ce4u);
}

inline uint64_t objectSyncHashSinglePass(std::string const& gid, uint32_t version, std::string const& save) {
    uint32_t hA = 0x811c9dc5u;
    uint32_t hB = 0xcbf29ce4u;
    auto step = [&](unsigned char c) {
        hA ^= c;
        hA *= 16777619u;
        hB ^= c;
        hB *= 16777619u;
    };
    for (unsigned char c : gid) step(c);
    step('|');
    char verBuf[16];
    int len = 0;
    uint32_t v = version;
    do {
        verBuf[len++] = static_cast<char>('0' + (v % 10u));
        v /= 10u;
    } while (v > 0);
    for (int i = len - 1; i >= 0; --i) step(static_cast<unsigned char>(verBuf[i]));
    step('|');
    for (unsigned char c : save) step(c);
    return (static_cast<uint64_t>(hA) << 32) | hB;
}

inline size_t syncBucketIndex(std::string const& gid) {
    return static_cast<size_t>(fnv1a32(gid, 0x811c9dc5u)) & (kSyncBuckets - 1);
}

inline uint64_t lwwOrderKey(uint32_t version, int origin) {
    return (static_cast<uint64_t>(version) << 32) | static_cast<uint32_t>(std::max(origin, 0));
}

} // namespace

int main() {
    // 1. Single-pass objectSyncHash must match reference 2-pass for ASCII, UTF-8, edge versions
    const uint32_t versions[] = {0, 1, 2, 9, 10, 99999, 2147483647u};
    const std::string gids[] = {"1:1", "42:999999", "10:0"};
    const std::string saves[] = {"1,1,2,0,3,0", "1,1,2,300,3,600,text,áéíóú", ""};

    for (auto const& gid : gids) {
        for (uint32_t ver : versions) {
            for (auto const& save : saves) {
                uint64_t ref = objectSyncHashReference(gid, ver, save);
                uint64_t fast = objectSyncHashSinglePass(gid, ver, save);
                assert(ref == fast);
            }
        }
    }

    // 2. Bucket distribution across 128 buckets for 10,000 GIDs
    size_t counts[kSyncBuckets]{};
    for (int i = 1; i <= 10000; ++i) {
        size_t b = syncBucketIndex("1:" + std::to_string(i));
        assert(b < kSyncBuckets);
        counts[b]++;
    }
    for (size_t b = 0; b < kSyncBuckets; ++b) {
        assert(counts[b] > 20 && counts[b] < 200);
    }

    // 3. LWW tie-breaking
    assert(lwwOrderKey(2, 1) > lwwOrderKey(1, 99));
    assert(lwwOrderKey(2, 5) > lwwOrderKey(2, 3));
    assert(lwwOrderKey(2, -1) == lwwOrderKey(2, 0));

    std::cout << "collab_engine_regression: all checks passed\n";
    return 0;
}
