#include "ThumbnailTransportClient.hpp"
#include "../../../framework/async/CallbackFuture.hpp"
#include <Geode/loader/Loader.hpp>
#include "ThumbnailLoader.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../framework/HookInterceptor.hpp"
#include "../../../utils/FormatDetect.hpp"
#include <Geode/loader/Log.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <algorithm>
#include <optional>

using namespace geode::prelude;

namespace {

using TransportThumbnailInfo = ThumbnailTransportClient::ThumbnailInfo;

std::string buildRatingCacheKey(int levelId, std::string const& username, std::string const& thumbnailId) {
    return fmt::format("{}|{}|{}", levelId, username, thumbnailId);
}

std::string buildRatingRequestKey(std::string const& cacheKey, uint64_t generation) {
    return fmt::format("{}#{}", cacheKey, generation);
}

std::string buildThumbnailRevisionToken(std::vector<TransportThumbnailInfo> const& thumbnails) {
    if (thumbnails.empty()) {
        return "empty";
    }

    std::string token;
    token.reserve(thumbnails.size() * 48);
    for (auto const& thumb : thumbnails) {
        token += std::to_string(thumb.position);
        token.push_back(':');
        token += thumb.id.empty() ? thumb.url : thumb.id;
        token.push_back(':');
        token += thumb.type;
        token.push_back(':');
        token += thumb.format;
        token.push_back(':');
        token += thumb.date;
        token.push_back(';');
    }
    return token;
}

bool parseThumbnailResponse(std::string const& response, std::vector<TransportThumbnailInfo>& thumbnails) {
    // cap response size against memory exhaustion.
    constexpr size_t kMaxResponseSize = 2 * 1024 * 1024; // 2 mb
    if (response.size() > kMaxResponseSize) {
        return false;
    }

    auto res = matjson::parse(response);
    if (!res.isOk()) {
        return false;
    }

    auto json = res.unwrap();
    if (!json.contains("thumbnails") || !json["thumbnails"].isArray()) {
        thumbnails.clear();
        return true;
    }

    auto arrRes = json["thumbnails"].asArray();
    if (!arrRes.isOk()) {
        return false;
    }

    for (auto const& item : arrRes.unwrap()) {
        // cap count against rogue servers.
        constexpr size_t kMaxThumbnails = 200;
        if (thumbnails.size() >= kMaxThumbnails) break;

        TransportThumbnailInfo info;
        info.id = item.isObject() ? item["id"].asString().unwrapOr("") : "";
        if (item.isObject() && item.contains("thumbnailId") && info.id.empty()) {
            info.id = item["thumbnailId"].asString().unwrapOr("");
        }
        info.url = item.isObject() ? item["url"].asString().unwrapOr("") : "";
        // junk items (null, {}, or id-less and url-less) carry nothing to
        // render or download; skipping beats a phantom entry that trips
        // hasGalleryMetadataCached and perturbs the position sort.
        if (info.id.empty() && info.url.empty()) continue;
        info.type = item["type"].asString().unwrapOr("");
        info.format = item["format"].asString().unwrapOr("");
        info.position = item["position"].asInt().unwrapOr(1);

        for (auto const& key : {"creator", "author", "username", "uploader", "uploaded_by", "submitted_by", "user", "owner"}) {
            if (item.contains(key)) {
                info.creator = item[key].asString().unwrapOr("Unknown");
                break;
            }
        }
        if (info.creator.empty()) info.creator = "Unknown";

        for (auto const& key : {"date", "uploaded_at", "created_at", "timestamp"}) {
            if (item.contains(key)) {
                info.date = item[key].asString().unwrapOr("Unknown");
                break;
            }
        }
        if (info.date.empty()) info.date = "Unknown";

        thumbnails.push_back(std::move(info));
    }

    return true;
}

} // namespace

bool ThumbnailTransportClient::isUrlAllowed(std::string const& url) {
    if (url.empty() || url.size() > 2048) return false;
    // allowlist: http(s) only — rejects file://, data:, javascript:, etc.
    std::string prefix = url.substr(0, 8);
    for (auto& c : prefix) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    }
    if (!prefix.starts_with("http://") && !prefix.starts_with("https://")) return false;
    // SSRF: delegates private/loopback/link-local rejection to HttpClient's guard.
    return HttpClient::isUrlSafe(url);
}

bool ThumbnailTransportClient::isGIFData(std::vector<uint8_t> const& data) {
    return data.size() >= 6 && paimon::format::isGif(data.data(), data.size());
}

cocos2d::CCTexture2D* ThumbnailTransportClient::bytesToTexture(std::vector<uint8_t> const& data) {
    if (data.empty()) return nullptr;
    // abort temprano antes del decode: un mp4 de 500 MB nunca debe llegar a STB.
    if (data.size() > kMaxUrlDownloadBytes) {
        log::debug("[ThumbTransport] bytesToTexture: skipped oversize payload bytes={}", data.size());
        return nullptr;
    }
    log::debug("[ThumbTransport] bytesToTexture: {} bytes", data.size());

    auto loaded = ImageLoadHelper::loadWithSTBFromMemory(data.data(), data.size(), false /* no buffer copy needed */);
    if (loaded.success && loaded.texture) {
        loaded.texture->autorelease();
        return loaded.texture;
    }

    return webpToTexture(data);
}

void ThumbnailTransportClient::decodeTextureAsync(std::vector<uint8_t> const& data,
                                                  DecodedTextureCallback callback) {
    if (data.empty() || data.size() > kMaxUrlDownloadBytes || paimon::isRuntimeShuttingDown()) {
        if (callback) callback(nullptr);
        return;
    }
    auto bytes = std::make_shared<std::vector<uint8_t>>(data);
    if (!paimon::ThreadTracker::get().spawn([bytes, callback]() mutable {
        if (paimon::isRuntimeShuttingDown()) return;
        int w = 0, h = 0;
        auto px = ImageLoadHelper::decodeRGBAFromMemory(bytes->data(), bytes->size(), w, h);
        if (!px || w <= 0 || h <= 0) {
            Loader::get()->queueInMainThread([bytes, callback = std::move(callback)]() mutable {
                if (paimon::isRuntimeShuttingDown()) return;
                auto* texture = bytesToTexture(*bytes);
                if (callback) callback(texture);
            });
            return;
        }
        auto rgba = std::shared_ptr<unsigned char>(px.release(), &stbi_image_free);
        Loader::get()->queueInMainThread([rgba, w, h, callback = std::move(callback)]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            auto loaded = ImageLoadHelper::createFromRGBA(rgba.get(), w, h, false);
            CCTexture2D* texture = nullptr;
            if (loaded.success && loaded.texture) {
                loaded.texture->autorelease();
                texture = loaded.texture;
            }
            if (callback) callback(texture);
        });
    })) {
        if (callback) callback(nullptr);
    }
}

cocos2d::CCTexture2D* ThumbnailTransportClient::webpToTexture(std::vector<uint8_t> const& data) {
    if (data.empty()) return nullptr;
    int wpW = 0;
    int wpH = 0;
    if (!paimon::format::probeWebpDimensions(data.data(), data.size(), wpW, wpH) ||
        wpW <= 0 || wpH <= 0 || wpW > 4096 || wpH > 4096) {
        log::warn("[ThumbTransport] rejected unsafe or oversized WebP ({}x{})", wpW, wpH);
        return nullptr;
    }

    auto* img = new CCImage();
    if (!img->initWithImageData(const_cast<uint8_t*>(data.data()), data.size())) {
        log::error("[ThumbTransport] fallo al iniciar ccimage desde datos");
        img->release();
        return nullptr;
    }

    auto* tex = new CCTexture2D();
    if (!tex->initWithImage(img)) {
        tex->release();
        img->release();
        log::error("[ThumbTransport] fallo al crear textura desde imagen");
        return nullptr;
    }

    img->release();
    tex->autorelease();
    return tex;
}

cocos2d::CCTexture2D* ThumbnailTransportClient::loadFromLocal(int levelId) {
    if (!LocalThumbs::get().has(levelId)) return nullptr;
    return LocalThumbs::get().loadTexture(levelId);
}

bool ThumbnailTransportClient::beginUpload(int levelId) {
    std::lock_guard<std::mutex> lock(m_uploadMutex);
    auto now = std::chrono::steady_clock::now();
    for (auto it = m_uploadsInFlight.begin(); it != m_uploadsInFlight.end();) {
        if (now - it->second >= UPLOAD_GUARD_TIMEOUT) {
            it = m_uploadsInFlight.erase(it);
        } else {
            ++it;
        }
    }
    return m_uploadsInFlight.emplace(levelId, now).second;
}

void ThumbnailTransportClient::finishUpload(int levelId) {
    std::lock_guard<std::mutex> lock(m_uploadMutex);
    m_uploadsInFlight.erase(levelId);
}

bool ThumbnailTransportClient::hasGalleryMetadataCached(int levelId) {
    if (levelId <= 0) return false;
    std::lock_guard<std::mutex> lock(m_galleryMutex);
    auto it = m_galleryCache.find(levelId);
    return it != m_galleryCache.end() && !it->second.thumbnails.empty();
}

bool ThumbnailTransportClient::parseThumbnailList(std::string const& response, std::vector<ThumbnailInfo>& out) {
    out.clear();
    return parseThumbnailResponse(response, out);
}

void ThumbnailTransportClient::getThumbnails(int levelId, ThumbnailListCallback callback, bool forceRefresh) {
    if (!callback) return;
    if (!m_serverEnabled) {
        log::debug("[ThumbTransport] getThumbnails: server disabled");
        callback(false, {});
        return;
    }
    if (levelId <= 0) {
        callback(false, {});
        return;
    }

    std::vector<ThumbnailInfo> cachedThumbnails;
    bool joinedInFlight = false;
    bool hasCachedEntry = false;

    {
        std::lock_guard<std::mutex> lock(m_galleryMutex);

        if (!forceRefresh) {
            auto cacheIt = m_galleryCache.find(levelId);
            if (cacheIt != m_galleryCache.end()) {
                cachedThumbnails = cacheIt->second.thumbnails;
                hasCachedEntry = true;
            }
        }

        if (!hasCachedEntry) {
            auto& callbacks = m_galleryInFlight[levelId];
            joinedInFlight = !callbacks.empty();
            callbacks.push_back(std::move(callback));
            if (forceRefresh) m_forceRefreshInFlight.insert(levelId);
            // touch the entry so the flush captures the current generation.
            (void)m_galleryGenerations[levelId];
        }
    }

    if (hasCachedEntry) {
        callback(true, cachedThumbnails);
        return;
    }

    if (joinedInFlight) {
        log::debug("[ThumbTransport] getThumbnails: joined in-flight request levelId={}", levelId);
        return;
    }

    log::debug("[ThumbTransport] getThumbnails: queued levelId={} forceRefresh={}", levelId, forceRefresh);

    {
        std::lock_guard<std::mutex> lock(m_batchListMutex);
        m_batchListPending.push_back(levelId);
        if (forceRefresh) m_batchListForceRefresh.insert(levelId);
    }
    scheduleBatchListFlush();
}

void ThumbnailTransportClient::scheduleBatchListFlush() {
    bool expected = false;
    if (!m_batchListFlushScheduled.compare_exchange_strong(
            expected, true, std::memory_order_acq_rel, std::memory_order_acquire)) {
        return;
    }
    if (paimon::isRuntimeShuttingDown()) {
        m_batchListFlushScheduled.store(false, std::memory_order_release);
        return;
    }
    float delay = static_cast<float>(BATCH_LIST_FLUSH_DELAY_MS) / 1000.f;
    paimon::scheduleMainThreadDelay(delay, [this]() {
        if (paimon::isRuntimeShuttingDown()) {
            m_batchListFlushScheduled.store(false, std::memory_order_release);
            return;
        }
        flushBatchList();
    });
}

void ThumbnailTransportClient::flushBatchList() {
    std::vector<int> ids;
    std::unordered_set<int> forced;
    bool moreLeft = false;
    {
        std::lock_guard<std::mutex> lock(m_batchListMutex);
        if (m_batchListPending.empty()) {
            m_batchListFlushScheduled.store(false, std::memory_order_release);
            return;
        }
        std::unordered_map<int, char> seen;
        seen.reserve(m_batchListPending.size());
        for (int id : m_batchListPending) {
            if (id <= 0) continue;
            if (seen.emplace(id, 1).second) {
                ids.push_back(id);
                if (ids.size() >= BATCH_LIST_MAX_IDS) break;
            }
        }
        // consume the force flags for the ids leaving in this dispatch; ids
        // left behind in remaining keep theirs.
        for (int id : ids) {
            if (m_batchListForceRefresh.erase(id) > 0) forced.insert(id);
        }
        if (ids.size() >= BATCH_LIST_MAX_IDS && m_batchListPending.size() > BATCH_LIST_MAX_IDS) {
            std::vector<int> remaining;
            remaining.reserve(m_batchListPending.size());
            for (int id : m_batchListPending) {
                if (seen.find(id) == seen.end()) remaining.push_back(id);
            }
            m_batchListPending = std::move(remaining);
            moreLeft = !m_batchListPending.empty();
        } else {
            m_batchListPending.clear();
        }
    }

    if (ids.empty()) {
        m_batchListFlushScheduled.store(false, std::memory_order_release);
        return;
    }

    // snapshot generations: catch invalidations between dispatch and response.
    std::unordered_map<int, uint64_t> generations;
    {
        std::lock_guard<std::mutex> lock(m_galleryMutex);
        for (int id : ids) {
            generations[id] = m_galleryGenerations[id];
        }
    }

    log::info("[ThumbTransport] flushBatchList: dispatching {} ids in single request", ids.size());

    HttpClient::get().getThumbnailsBatch(ids,
        [this, ids, generations = std::move(generations), forced = std::move(forced)]
        (bool success, std::unordered_map<int, std::string> const& itemsJson) {
            for (int levelId : ids) {
                std::vector<ThumbnailListCallback> callbacks;
                std::vector<ThumbnailInfo> thumbnails;
                std::string revisionToken;
                bool callbackSuccess = false;
                bool servedCachedFallback = false;
                bool generationChanged = false;

                std::string responseJson;
                bool haveResponse = false;
                if (success) {
                    auto it = itemsJson.find(levelId);
                    if (it != itemsJson.end()) {
                        responseJson = it->second;
                        haveResponse = true;
                    }
                }

                bool parseOk = false;
                if (haveResponse) {
                    parseOk = parseThumbnailResponse(responseJson, thumbnails);
                    if (parseOk) {
                        revisionToken = buildThumbnailRevisionToken(thumbnails);
                    }
                }

                uint64_t requestGeneration = 0;
                auto genIt = generations.find(levelId);
                if (genIt != generations.end()) requestGeneration = genIt->second;

                {
                    std::lock_guard<std::mutex> lock(m_galleryMutex);

                    auto inFlightIt = m_galleryInFlight.find(levelId);
                    if (inFlightIt != m_galleryInFlight.end()) {
                        callbacks = std::move(inFlightIt->second);
                        m_galleryInFlight.erase(inFlightIt);
                    }

                    auto currentGeneration = m_galleryGenerations[levelId];
                    bool const needsFresh = forced.count(levelId) > 0 ||
                        m_forceRefreshInFlight.erase(levelId) > 0;
                    if (currentGeneration == requestGeneration && parseOk) {
                        GalleryMetadataEntry entry;
                        entry.thumbnails = thumbnails;
                        entry.revisionToken = revisionToken;
                        entry.fetchedAt = std::chrono::steady_clock::now();
                        m_galleryCache[levelId] = std::move(entry);
                        if (m_galleryCache.size() > 256) {
                            auto oldest = std::min_element(m_galleryCache.begin(), m_galleryCache.end(),
                                [](auto const& a, auto const& b) {
                                    return a.second.fetchedAt < b.second.fetchedAt;
                                });
                            if (oldest != m_galleryCache.end()) m_galleryCache.erase(oldest);
                        }
                        callbackSuccess = true;
                    } else if (currentGeneration == requestGeneration && !needsFresh) {
                        auto cacheIt = m_galleryCache.find(levelId);
                        if (cacheIt != m_galleryCache.end()) {
                            thumbnails = cacheIt->second.thumbnails;
                            revisionToken = cacheIt->second.revisionToken;
                            callbackSuccess = true;
                            servedCachedFallback = true;
                        }
                    } else {
                        generationChanged = true;
                    }
                }

                if (callbackSuccess) {
                    ThumbnailLoader::get().updateRemoteRevision(levelId, revisionToken);
                } else {
                    log::debug("[ThumbTransport] flushBatchList: callback failed levelId={} generationChanged={}",
                        levelId, generationChanged);
                }

                if (servedCachedFallback) {
                    log::debug("[ThumbTransport] flushBatchList: cached fallback levelId={} count={}",
                        levelId, thumbnails.size());
                } else if (callbackSuccess) {
                    log::debug("[ThumbTransport] flushBatchList: fresh levelId={} count={}",
                        levelId, thumbnails.size());
                }

                for (auto& queued : callbacks) {
                    if (queued) queued(callbackSuccess, thumbnails);
                }
            }

            bool needsAnother = false;
            {
                std::lock_guard<std::mutex> lock(m_batchListMutex);
                needsAnother = !m_batchListPending.empty();
            }
            m_batchListFlushScheduled.store(false, std::memory_order_release);
            if (needsAnother) {
                scheduleBatchListFlush();
            }
        });

    if (moreLeft) {
        // defensive re-schedule for a never-firing callback; compare_exchange dedups.
        m_batchListFlushScheduled.store(false, std::memory_order_release);
        scheduleBatchListFlush();
    }
}

void ThumbnailTransportClient::invalidateGalleryMetadata(int levelId) {
    if (levelId <= 0) return;

    std::lock_guard<std::mutex> lock(m_galleryMutex);
    m_galleryCache.erase(levelId);
    ++m_galleryGenerations[levelId];
}

void ThumbnailTransportClient::getThumbnailInfo(int levelId, ActionCallback callback) {
    if (!m_serverEnabled) { callback(false, "Server disabled"); return; }
    HttpClient::get().getThumbnailInfo(levelId, [callback](bool s, std::string const& r) { callback(s, r); });
}

std::string ThumbnailTransportClient::getThumbnailURL(int levelId) {
    // direct cdn url from the manifest first: zero worker invocations.
    auto manifest = HttpClient::get().getManifestEntry(levelId);
    if (manifest.has_value() && !manifest->cdnUrl.empty()) {
        return manifest->cdnUrl;
    }
    return HttpClient::get().getServerURL() + "/t/" + std::to_string(levelId) + ".webp";
}

void ThumbnailTransportClient::uploadMedia(int levelId, std::vector<uint8_t> const& data,
                                            std::string const& username, UploadCallback callback,
                                            std::string const& levelMeta, std::string_view kind, bool isGif) {
    using paimon::loc::tx;
    if (GJAccountManager::get()->m_accountID <= 0) {
        callback(false, tx("Debes estar logueado para subir miniaturas.", "You must be logged in to upload thumbnails."));
        return;
    }
    if (!m_serverEnabled) { callback(false, tx("Funcionalidad de servidor desactivada", "Server functionality disabled")); return; }

    paimon::HookContext ctx{"upload", levelId, username, std::string(kind), data.size(), &data};
    auto hookRes = paimon::HookInterceptor::get().runPreHooks(
        ctx, {"upload", "validate", "security-check"}
    );
    if (!hookRes.isAllowed()) { callback(false, hookRes.reason); return; }
    if (!beginUpload(levelId)) {
        callback(false, tx("Ya hay una miniatura subiendose para este nivel.", "A thumbnail is already uploading for this level."));
        return;
    }

    log::info("[ThumbTransport] subiendo {} nivel {} ({} bytes)", kind, levelId, data.size());

    auto onDone = [this, callback, levelId, username, kind = std::string(kind), isGif](bool success, std::string const& message) {
        finishUpload(levelId);
        if (success) {
            m_uploadCount++;
            ThumbnailLoader::get().invalidateLevel(levelId);
            ThumbnailLoader::get().requestLoad(levelId, std::to_string(levelId), [](cocos2d::CCTexture2D*, bool){}, 0, isGif);
        }
        paimon::HookContext postCtx{"upload", levelId, username, kind, 0, nullptr};
        paimon::HookInterceptor::get().runPostHooks(postCtx, success);
        callback(success, message);
    };
    if (kind == "gif") HttpClient::get().uploadGIF(levelId, data, username, onDone, levelMeta);
    else if (kind == "mp4") HttpClient::get().uploadVideo(levelId, data, username, onDone, levelMeta);
    else HttpClient::get().uploadThumbnail(levelId, data, username, onDone, levelMeta);
}

void ThumbnailTransportClient::uploadThumbnail(int levelId, std::vector<uint8_t> const& pngData,
                                               std::string const& username, UploadCallback callback,
                                               std::string const& levelMeta) {
    uploadMedia(levelId, pngData, username, callback, levelMeta, "png", false);
}

void ThumbnailTransportClient::uploadGIF(int levelId, std::vector<uint8_t> const& gifData,
                                         std::string const& username, UploadCallback callback,
                                         std::string const& levelMeta) {
    uploadMedia(levelId, gifData, username, callback, levelMeta, "gif", true);
}

void ThumbnailTransportClient::uploadVideo(int levelId, std::vector<uint8_t> const& mp4Data,
                                           std::string const& username, UploadCallback callback,
                                           std::string const& levelMeta) {
    uploadMedia(levelId, mp4Data, username, callback, levelMeta, "mp4", false);
}

void ThumbnailTransportClient::downloadThumbnail(int levelId, DownloadCallback callback, bool isGif) {
    if (!m_serverEnabled) { callback(false, nullptr); return; }
    log::info("[ThumbTransport] downloadThumbnail: levelId={} isGif={}", levelId, isGif);

    HttpClient::get().downloadThumbnail(levelId, isGif,
        [callback, levelId](bool success, std::vector<uint8_t> const& data, int, int) {
            if (!success || data.empty()) { log::warn("[ThumbTransport] downloadThumbnail callback: FAILED levelId={}", levelId); callback(false, nullptr); return; }
            log::info("[ThumbTransport] downloadThumbnail callback: OK levelId={} bytes={}", levelId, data.size());
            decodeTextureAsync(data, [callback](CCTexture2D* texture) {
                if (texture) callback(true, texture);
                else callback(false, nullptr);
            });
        });
}

void ThumbnailTransportClient::getThumbnail(int levelId, DownloadCallback callback) {
    if (auto* tex = loadFromLocal(levelId)) { log::debug("[ThumbTransport] getThumbnail: local hit levelId={}", levelId); callback(true, tex); return; }
    if (m_serverEnabled) {
        log::debug("[ThumbTransport] getThumbnail: fetching from server levelId={}", levelId);
        downloadThumbnail(levelId, callback);
    } else {
        callback(false, nullptr);
    }
}

void ThumbnailTransportClient::downloadFromUrl(std::string const& url, DownloadCallback callback) {
    if (!isUrlAllowed(url)) {
        log::debug("[ThumbTransport] downloadFromUrl: skipped unsafe url");
        callback(false, nullptr);
        return;
    }
    log::debug("[ThumbTransport] downloadFromUrl: {}", url);
    HttpClient::get().downloadFromUrl(url, [callback, url](bool success, std::vector<uint8_t> const& data, int, int) {
        if (success && data.size() > kMaxUrlDownloadBytes) {
            log::debug("[ThumbTransport] downloadFromUrl: skipped oversize bytes={}", data.size());
            callback(false, nullptr);
            return;
        }
        if (success && !data.empty()) {
            log::debug("[ThumbTransport] downloadFromUrl callback: OK bytes={}", data.size());
            decodeTextureAsync(data, [callback](CCTexture2D* texture) {
                if (texture) callback(true, texture);
                else callback(false, nullptr);
            });
        } else if (success && data.empty()) {
            // cctexturecache is main-thread only.
            Loader::get()->queueInMainThread([callback, url]() {
                auto* tex = CCTextureCache::sharedTextureCache()->textureForKey(url.c_str());
                if (tex) {
                    log::debug("[ThumbTransport] downloadFromUrl callback: CCTextureCache hit url={}", url);
                    callback(true, tex);
                } else {
                    log::warn("[ThumbTransport] downloadFromUrl callback: empty data but no cache tex url={}", url);
                    callback(false, nullptr);
                }
            });
        } else {
            log::warn("[ThumbTransport] downloadFromUrl callback: FAILED url={}", url);
            callback(false, nullptr);
        }
    });
}

void ThumbnailTransportClient::downloadFromUrlData(std::string const& url, DownloadDataCallback callback) {
    if (!isUrlAllowed(url)) {
        log::debug("[ThumbTransport] downloadFromUrlData: skipped unsafe url");
        callback(false, {});
        return;
    }
    HttpClient::get().downloadFromUrl(url, [callback](bool success, std::vector<uint8_t> const& data, int, int) {
        if (success && data.size() > kMaxUrlDownloadBytes) {
            log::debug("[ThumbTransport] downloadFromUrlData: skipped oversize bytes={}", data.size());
            callback(false, {});
            return;
        }
        callback(success, data);
    });
}

void ThumbnailTransportClient::checkExists(int levelId, ExistsCallback callback) {
    if (!m_serverEnabled) { callback(false); return; }
    log::debug("[ThumbTransport] checkExists: levelId={}", levelId);
    HttpClient::get().checkThumbnailExists(levelId, callback);
}

void ThumbnailTransportClient::deleteThumbnail(int levelId, std::string const& thumbnailId, std::string const& username,
                                               int accountID, ActionCallback callback) {
    using paimon::loc::tx;
    if (!m_serverEnabled) { callback(false, tx("servidor desactivado", "server disabled")); return; }
    log::info("[ThumbTransport] deleteThumbnail: levelId={} thumbId={} user={}", levelId, thumbnailId, username);

    std::string endpoint = fmt::format("/api/thumbnails/delete/{}", levelId);

    matjson::Value json = matjson::makeObject({
        {"username", username},
        {"levelId", levelId},
        {"thumbnailId", thumbnailId},
        {"accountID", accountID}
    });
    std::string postData = json.dump();

    HttpClient::get().postWithAuth(endpoint, postData,
        [callback, levelId](bool success, std::string const& response) {
            if (success) {
                log::info("[ThumbTransport] deleteThumbnail callback: OK levelId={}", levelId);
                ThumbnailLoader::get().invalidateLevel(levelId);
                callback(true, paimon::loc::tx("miniatura borrada con exito", "thumbnail deleted successfully"));
            } else {
                log::warn("[ThumbTransport] deleteThumbnail callback: FAILED levelId={} resp={}", levelId, response);
                callback(false, response);
            }
        });
}

void ThumbnailTransportClient::reorderThumbnails(int levelId, std::vector<std::string> const& thumbnailIds,
                                                 ActionCallback callback) {
    using paimon::loc::tx;
    if (!m_serverEnabled) { callback(false, tx("servidor desactivado", "server disabled")); return; }
    if (levelId <= 0 || thumbnailIds.size() < 2) { callback(false, tx("datos invalidos para reordenar", "invalid data for reordering")); return; }

    log::info("[ThumbTransport] reorderThumbnails: levelId={} count={}", levelId, thumbnailIds.size());

    HttpClient::get().reorderThumbnails(levelId, thumbnailIds,
        [callback, levelId](bool success, std::string const& response) {
            if (success) {
                log::info("[ThumbTransport] reorderThumbnails callback: OK levelId={}", levelId);
                ThumbnailLoader::get().invalidateLevel(levelId);
                ThumbnailTransportClient::get().invalidateGalleryMetadata(levelId);
                callback(true, response);
            } else {
                log::warn("[ThumbTransport] reorderThumbnails callback: FAILED levelId={} resp={}", levelId, response);
                callback(false, response);
            }
        });
}

void ThumbnailTransportClient::getRating(int levelId, std::string const& username,
                                         std::string const& thumbnailId,
                                         RatingCallback callback) {
    if (!m_serverEnabled) { callback(false, 0, 0, 0); return; }
    log::debug("[ThumbTransport] getRating: levelId={} thumbId={}", levelId, thumbnailId);

    auto cacheKey = buildRatingCacheKey(levelId, username, thumbnailId);
    uint64_t requestGeneration = 0;
    std::optional<RatingCacheEntry> cachedEntry;
    std::string requestKey;
    {
        std::lock_guard<std::mutex> lock(m_ratingMutex);

        auto cacheIt = m_ratingCache.find(cacheKey);
        if (cacheIt != m_ratingCache.end()) {
            auto age = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - cacheIt->second.fetchedAt);
            if (age.count() <= RATING_CACHE_TTL_SECONDS) {
                cachedEntry = cacheIt->second;
            } else {
                m_ratingCache.erase(cacheIt);
            }
        }

        if (cachedEntry.has_value()) {
            requestGeneration = m_ratingGenerations[cacheKey];
        } else {
            requestGeneration = m_ratingGenerations[cacheKey];
            requestKey = buildRatingRequestKey(cacheKey, requestGeneration);
            auto& callbacks = m_ratingInFlight[requestKey];
            if (!callbacks.empty()) {
                callbacks.push_back(std::move(callback));
                return;
            }
            callbacks.push_back(std::move(callback));
        }
    }

    if (cachedEntry.has_value()) {
        callback(true, cachedEntry->average, cachedEntry->count, cachedEntry->userVote);
        return;
    }

    HttpClient::get().getRating(levelId, username, thumbnailId,
        [this, cacheKey, requestKey, requestGeneration](bool success, std::string const& response) {
            std::vector<RatingCallback> callbacks;
            RatingCacheEntry parsedEntry;
            bool parsedSuccess = false;

            if (success) {
                auto jsonRes = matjson::parse(response);
                if (jsonRes.isOk()) {
                    auto json = jsonRes.unwrap();
                    parsedEntry.average = static_cast<float>(json["average"].asDouble().unwrapOr(0.0));
                    parsedEntry.count = static_cast<int>(json["count"].asInt().unwrapOr(0));
                    parsedEntry.userVote = static_cast<int>(json["userVote"].asInt().unwrapOr(0));
                    parsedEntry.fetchedAt = std::chrono::steady_clock::now();
                    parsedSuccess = true;
                }
            }

            {
                std::lock_guard<std::mutex> lock(m_ratingMutex);
                auto inflightIt = m_ratingInFlight.find(requestKey);
                if (inflightIt != m_ratingInFlight.end()) {
                    callbacks = std::move(inflightIt->second);
                    m_ratingInFlight.erase(inflightIt);
                }
                if (parsedSuccess && m_ratingGenerations[cacheKey] == requestGeneration) {
                    m_ratingCache[cacheKey] = parsedEntry;
                    if (m_ratingCache.size() > 512) {
                        auto oldest = std::min_element(m_ratingCache.begin(), m_ratingCache.end(),
                            [](auto const& a, auto const& b) {
                                return a.second.fetchedAt < b.second.fetchedAt;
                            });
                        if (oldest != m_ratingCache.end()) m_ratingCache.erase(oldest);
                    }
                    if (m_ratingGenerations.size() > 2048) {
                        for (auto it = m_ratingGenerations.begin(); it != m_ratingGenerations.end();) {
                            if (!m_ratingCache.contains(it->first) && !m_ratingInFlight.contains(it->first)) {
                                it = m_ratingGenerations.erase(it);
                            } else {
                                ++it;
                            }
                        }
                    }
                }
            }

            for (auto& queued : callbacks) {
                if (queued) queued(parsedSuccess, parsedEntry.average, parsedEntry.count, parsedEntry.userVote);
            }
        });
}

void ThumbnailTransportClient::invalidateRatingCache(int levelId, std::string const& thumbnailId) {
    std::lock_guard<std::mutex> lock(m_ratingMutex);

    for (auto it = m_ratingCache.begin(); it != m_ratingCache.end();) {
        std::string prefix = fmt::format("{}|", levelId);
        if (!it->first.starts_with(prefix)) {
            ++it;
            continue;
        }

        if (!thumbnailId.empty()) {
            std::string suffix = fmt::format("|{}", thumbnailId);
            if (!it->first.ends_with(suffix)) {
                ++it;
                continue;
            }
        }

        it = m_ratingCache.erase(it);
    }
    for (auto& [key, generation] : m_ratingGenerations) {
        std::string prefix = fmt::format("{}|", levelId);
        if (!key.starts_with(prefix)) {
            continue;
        }

        if (!thumbnailId.empty()) {
            std::string suffix = fmt::format("|{}", thumbnailId);
            if (!key.ends_with(suffix)) {
                continue;
            }
        }

        ++generation;
    }
}

void ThumbnailTransportClient::submitVote(int levelId, int stars, std::string const& username,
                                          std::string const& thumbnailId, ActionCallback callback) {
    if (!m_serverEnabled) { callback(false, "Server disabled"); return; }
    log::info("[ThumbTransport] submitVote: levelId={} stars={} thumbId={}", levelId, stars, thumbnailId);
    HttpClient::get().submitVote(levelId, stars, username, thumbnailId,
        [this, callback, levelId, thumbnailId](bool success, std::string const& response) {
            if (success) {
                invalidateRatingCache(levelId, thumbnailId);
            }
            callback(success, response);
        });
}

void ThumbnailTransportClient::getTopCreators(ActionCallback callback) {
    if (!m_serverEnabled) { callback(false, paimon::loc::tx("servidor desactivado", "server disabled")); return; }
    HttpClient::get().getTopCreators([callback](bool s, std::string const& r) { callback(s, r); });
}

void ThumbnailTransportClient::getTopThumbnails(ActionCallback callback) {
    if (!m_serverEnabled) { callback(false, paimon::loc::tx("servidor desactivado", "server disabled")); return; }
    HttpClient::get().getTopThumbnails([callback](bool s, std::string const& r) { callback(s, r); });
}

void ThumbnailTransportClient::getUserUploads(std::string const& username, ActionCallback callback) {
    if (!m_serverEnabled) { callback(false, paimon::loc::tx("servidor desactivado", "server disabled")); return; }
    HttpClient::get().getUserUploads(username, [callback](bool s, std::string const& r) { callback(s, r); });
}

arc::Future<ThumbnailGalleryResult> ThumbnailTransportClient::fetchThumbnailsFuture(int levelId, bool forceRefresh) {
    struct Pending {
        std::shared_ptr<arc::oneshot::Sender<ThumbnailGalleryResult>> sender;
    };

    auto [tx, rx] = arc::oneshot::channel<ThumbnailGalleryResult>();
    auto pending = std::make_shared<Pending>(Pending{
        std::make_shared<arc::oneshot::Sender<ThumbnailGalleryResult>>(std::move(tx)),
    });

    geode::Loader::get()->queueInMainThread([pending, levelId, forceRefresh]() {
        ThumbnailTransportClient::get().getThumbnails(
            levelId,
            [pending](bool success, std::vector<ThumbnailInfo> const& thumbs) {
                ThumbnailGalleryResult result{
                    .success = success,
                    .thumbnails = thumbs,
                };
                geode::Loader::get()->queueInMainThread([pending, result = std::move(result)]() mutable {
                    (void)pending->sender->send(std::move(result));
                });
            },
            forceRefresh
        );
    });

    auto received = co_await rx.recv();
    if (received.isOk()) {
        co_return std::move(received).unwrap();
    }
    co_return ThumbnailGalleryResult{};
}

arc::Future<ThumbnailTextureResult> ThumbnailTransportClient::downloadFromUrlFuture(std::string url) {
    return paimon::async_api::awaitCallback<ThumbnailTextureResult>([url = std::move(url)](auto const& cb) {
        ThumbnailTransportClient::get().downloadFromUrl(url, [cb](bool success, CCTexture2D* texture) {
            ThumbnailTextureResult result{.success = success};
            if (texture) result.texture = texture;
            cb(std::move(result));
        });
    });
}

arc::Future<ThumbnailDataResult> ThumbnailTransportClient::downloadFromUrlDataFuture(std::string url) {
    return paimon::async_api::awaitCallback<ThumbnailDataResult>([url = std::move(url)](auto const& cb) {
        ThumbnailTransportClient::get().downloadFromUrlData(url, [cb](bool success, std::vector<uint8_t> const& data) {
            cb(ThumbnailDataResult{.success = success, .data = data});
        });
    });
}

arc::Future<ThumbnailTextureResult> ThumbnailTransportClient::downloadThumbnailFuture(int levelId, bool isGif) {
    return paimon::async_api::awaitCallback<ThumbnailTextureResult>([levelId, isGif](auto const& cb) {
        ThumbnailTransportClient::get().downloadThumbnail(levelId, [cb](bool success, CCTexture2D* texture) {
            ThumbnailTextureResult result{.success = success};
            if (texture) result.texture = texture;
            cb(std::move(result));
        }, isGif);
    });
}

arc::Future<ThumbnailTextureResult> ThumbnailTransportClient::getThumbnailFuture(int levelId) {
    return paimon::async_api::awaitCallback<ThumbnailTextureResult>([levelId](auto const& cb) {
        ThumbnailTransportClient::get().getThumbnail(levelId, [cb](bool success, CCTexture2D* texture) {
            ThumbnailTextureResult result{.success = success};
            if (texture) result.texture = texture;
            cb(std::move(result));
        });
    });
}

arc::Future<bool> ThumbnailTransportClient::checkExistsFuture(int levelId) {
    return paimon::async_api::awaitCallback<bool>([levelId](auto const& cb) {
        ThumbnailTransportClient::get().checkExists(levelId, [cb](bool exists) { cb(exists); });
    });
}
