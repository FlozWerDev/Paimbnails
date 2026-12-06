#pragma once

#include "../GifImportTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace paimon::gifimport {

inline constexpr std::size_t kMaxHistoryUnpinned = 40;
inline constexpr std::size_t kMaxHistoryPinned = 40;
inline constexpr std::size_t kMaxHistoryCachedFileBytes = 16 * 1024 * 1024;
inline constexpr int kHistoryThumbMaxDim = 96;

struct HistoryEntry {
    std::string id;
    std::string fileName;
    std::string originalPath;
    std::string cachedFile; // relative filename inside <baseDir>/files/
    std::string thumbFile;  // relative filename inside <baseDir>/thumbs/
    std::string mediaType;  // "IMG", "GIF", "WEBP", "SVG", "VIDEO"
    std::uint64_t contentHash = 0;
    std::uint64_t fileSize = 0;
    int width = 0;
    int height = 0;
    int frameCount = 1;
    std::int64_t addedAt = 0;
    std::int64_t lastUsedAt = 0;
    std::int64_t lastImportedAt = 0;
    int importCount = 0;
    bool pinned = false;
    Options options;
};

struct HistoryRecordRequest {
    std::string existingId;
    std::filesystem::path originalPath;
    std::string fileName;
    std::string mediaType;
    std::vector<std::uint8_t> sourceBytes;
    std::vector<std::uint8_t> thumbPng;
    std::uint64_t contentHash = 0;
    std::uint64_t fileSize = 0;
    int width = 0;
    int height = 0;
    int frameCount = 1;
    Options options;
    std::int64_t timestamp = 0;
    bool markImported = false;
};

struct DownsampledRgba {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
};

DownsampledRgba downsampleRgbaForThumbnail(
    std::uint8_t const* rgba,
    int width,
    int height,
    int maxDim = kHistoryThumbMaxDim
);

std::uint64_t computeHistoryHash(std::uint8_t const* data, std::size_t size);
std::uint64_t computeHistoryHash(std::string const& text);

class GifImportHistoryStore {
public:
    explicit GifImportHistoryStore(std::filesystem::path baseDir);

    void load();
    bool save() const;

    std::filesystem::path const& baseDir() const { return m_baseDir; }

    std::string record(HistoryRecordRequest const& request);
    bool updateThumbnail(std::string const& id, std::vector<std::uint8_t> const& thumbPng);
    bool updateOptions(std::string const& id, Options const& options);
    bool markImported(std::string const& id, Options const& options, std::int64_t timestamp = 0);
    bool setPinned(std::string const& id, bool pinned);
    bool remove(std::string const& id);
    std::size_t clear(bool keepPinned = true);

    bool restoreOptions() const;
    void setRestoreOptions(bool enabled);

    std::vector<HistoryEntry> entries() const;
    std::optional<HistoryEntry> findById(std::string const& id) const;

    std::filesystem::path resolveLoadPath(HistoryEntry const& entry) const;
    std::filesystem::path resolveThumbPath(HistoryEntry const& entry) const;
    bool isSourceAvailable(HistoryEntry const& entry) const;

private:
    void ensureLoadedLocked();
    void loadLocked();
    bool saveLocked() const;
    void pruneLocked();
    void deleteEntryFilesLocked(HistoryEntry const& entry) const;

    std::filesystem::path filesDir() const;
    std::filesystem::path thumbsDir() const;
    std::filesystem::path indexPath() const;

    mutable std::mutex m_mutex;
    std::filesystem::path m_baseDir;
    std::vector<HistoryEntry> m_entries;
    bool m_restoreOptions = true;
    bool m_loaded = false;
    std::uint64_t m_sequence = 0;
};

#ifdef PAIM_USE_GEODE
GifImportHistoryStore& historyStore();
std::vector<std::uint8_t> encodeThumbnailPng(std::uint8_t const* rgba, int width, int height);
#endif

} // namespace paimon::gifimport
