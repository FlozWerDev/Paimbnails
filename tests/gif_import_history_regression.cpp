#include "../src/features/gif-import/services/GifImportHistory.hpp"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace paimon::gifimport;

int main() {
    auto const root = fs::temp_directory_path() /
        ("paimbnails-history-regression-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);

    {
        auto const sourceDir = root / "user-images";
        fs::create_directories(sourceDir);
        auto const originalFile = sourceDir / "cat \"test\"\\sprite.png";
        auto const fallbackFile = sourceDir / "sprite_two.png";

        {
            std::ofstream out(fallbackFile, std::ios::binary);
            std::string dummy = "PNGDATA_TWO";
            out.write(dummy.data(), static_cast<std::streamsize>(dummy.size()));
        }

        GifImportHistoryStore store(root / "history");
        store.load();
        assert(store.entries().empty());
        assert(store.restoreOptions() == true);

        Options optsA;
        optsA.mode = ImportMode::Paint;
        optsA.maxDimension = 256;
        optsA.autoResolution = false;
        optsA.maxColors = 32;
        optsA.objectBudget = 15000;
        optsA.pixelSize = 4.f;
        optsA.background = BackgroundMode::Keep;
        optsA.backgroundTolerance = 12;
        optsA.svgQuality = 1;
        optsA.optimize = false;
        optsA.loop = false;

        HistoryRecordRequest reqA;
        reqA.originalPath = fallbackFile;
        reqA.fileName = "sprite_two.png";
        reqA.mediaType = "IMG";
        reqA.sourceBytes = {'P', 'N', 'G', 'D', 'A', 'T', 'A', '_', 'T', 'W', 'O'};
        reqA.thumbPng = {'T', 'H', 'U', 'M', 'B', 'A'};
        reqA.width = 128;
        reqA.height = 64;
        reqA.frameCount = 1;
        reqA.options = optsA;
        reqA.timestamp = 1000;

        auto const idA = store.record(reqA);
        assert(!idA.empty());
        assert(store.entries().size() == 1);

        // Reload from disk and verify JSON round-trip of all fields + options.
        GifImportHistoryStore reloaded(root / "history");
        reloaded.load();
        auto const loadedEntries = reloaded.entries();
        assert(loadedEntries.size() == 1);
        auto const& eA = loadedEntries[0];
        assert(eA.id == idA);
        assert(eA.fileName == "sprite_two.png");
        assert(eA.mediaType == "IMG");
        assert(eA.width == 128 && eA.height == 64);
        assert(eA.options.mode == ImportMode::Paint);
        assert(eA.options.maxDimension == 256);
        assert(eA.options.autoResolution == false);
        assert(eA.options.maxColors == 32);
        assert(eA.options.objectBudget == 15000);
        assert(eA.options.pixelSize == 4.f);
        assert(eA.options.background == BackgroundMode::Keep);
        assert(eA.options.backgroundTolerance == 12);
        assert(eA.options.svgQuality == 1);
        assert(eA.options.optimize == false);
        assert(eA.options.loop == false);
        assert(!eA.cachedFile.empty());
        assert(!eA.thumbFile.empty());
        assert(fs::exists(reloaded.resolveThumbPath(eA)));

        // Delete original file: resolveLoadPath must transparently fall back to cachedFile.
        fs::remove(fallbackFile);
        auto const resolvedFallback = reloaded.resolveLoadPath(eA);
        assert(!resolvedFallback.empty());
        assert(fs::exists(resolvedFallback));
        assert(resolvedFallback != fallbackFile);

        // Re-recording from the cached path using existingId must not overwrite originalPath
        // or create a duplicate entry.
        HistoryRecordRequest reloadReq = reqA;
        reloadReq.existingId = idA;
        reloadReq.originalPath = resolvedFallback;
        reloadReq.timestamp = 1050;
        reloadReq.markImported = true;
        auto const idA2 = reloaded.record(reloadReq);
        assert(idA2 == idA);
        assert(reloaded.entries().size() == 1);
        auto const updatedA = reloaded.findById(idA);
        assert(updatedA.has_value());
        assert(updatedA->importCount == 1);
        assert(updatedA->lastImportedAt == 1050);
        assert(updatedA->originalPath == eA.originalPath);

        // Test pinning, eviction, and clear(keepPinned = true).
        assert(reloaded.setPinned(idA, true));
        reloaded.setRestoreOptions(false);

        for (int i = 0; i < static_cast<int>(kMaxHistoryUnpinned) + 5; ++i) {
            HistoryRecordRequest r;
            r.originalPath = sourceDir / ("img_" + std::to_string(i) + ".gif");
            r.fileName = "img_" + std::to_string(i) + ".gif";
            r.mediaType = "GIF";
            std::string payload = "GIF_" + std::to_string(i);
            r.sourceBytes.assign(payload.begin(), payload.end());
            r.thumbPng = {'T', 'H', static_cast<std::uint8_t>(i)};
            r.width = 64;
            r.height = 64;
            r.frameCount = 10;
            r.timestamp = 2000 + i;
            reloaded.record(r);
        }

        auto const afterOverflow = reloaded.entries();
        // 1 pinned + kMaxHistoryUnpinned unpinned = 41
        assert(afterOverflow.size() == kMaxHistoryUnpinned + 1);
        assert(reloaded.findById(idA).has_value());
        // Oldest unpinned (img_0..img_4) should be evicted; newest kept.
        bool foundImg0 = false;
        bool foundNewest = false;
        for (auto const& e : afterOverflow) {
            if (e.fileName == "img_0.gif") foundImg0 = true;
            if (e.fileName == "img_" + std::to_string(static_cast<int>(kMaxHistoryUnpinned) + 4) + ".gif") {
                foundNewest = true;
            }
        }
        assert(!foundImg0);
        assert(foundNewest);

        // Reload again and verify restoreOptions == false persisted & clear(true) keeps pinned.
        GifImportHistoryStore reloaded2(root / "history");
        reloaded2.load();
        assert(reloaded2.restoreOptions() == false);
        auto const cleared = reloaded2.clear(true);
        assert(cleared == kMaxHistoryUnpinned);
        assert(reloaded2.entries().size() == 1);
        assert(reloaded2.entries()[0].id == idA);

        assert(reloaded2.remove(idA));
        assert(reloaded2.entries().empty());
        assert(!fs::exists(resolvedFallback));
        (void)originalFile;
    }

    // Test thumbnail downsampling (premultiplied alpha & aspect ratio).
    {
        std::vector<std::uint8_t> rgba(200 * 100 * 4, 0);
        for (int y = 0; y < 100; ++y) {
            for (int x = 0; x < 200; ++x) {
                std::size_t const idx = (static_cast<std::size_t>(y) * 200 + x) * 4;
                rgba[idx + 0] = 200;
                rgba[idx + 1] = 100;
                rgba[idx + 2] = 50;
                rgba[idx + 3] = (x < 100) ? 255 : 0;
            }
        }
        auto const thumb = downsampleRgbaForThumbnail(rgba.data(), 200, 100, 96);
        assert(thumb.width == 96);
        assert(thumb.height == 48);
        assert(thumb.rgba.size() == 96 * 48 * 4);
        // Left side should stay bright warm color (not darkened by transparent neighbors).
        assert(thumb.rgba[0] == 200);
        assert(thumb.rgba[1] == 100);
        assert(thumb.rgba[2] == 50);
        assert(thumb.rgba[3] == 255);
    }

    fs::remove_all(root);
    return 0;
}
