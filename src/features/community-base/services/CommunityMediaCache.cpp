#include "CommunityMediaCache.hpp"
#include "CommunityClient.hpp"
#include "../../thumbnails/services/ThumbnailTransportClient.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include <memory>

using namespace geode::prelude;

namespace paimon::community {

CommunityMediaCache& CommunityMediaCache::get() {
    // leaked on purpose: cached textures must not be released by a static
    // destructor after the gl context is gone.
    static auto* instance = new CommunityMediaCache();
    return *instance;
}

CCTexture2D* CommunityMediaCache::cached(std::string const& key) const {
    for (auto const& [entryKey, texture] : m_entries) {
        if (entryKey == key) return texture.data();
    }
    return nullptr;
}

void CommunityMediaCache::forget(std::string const& key) {
    m_entries.remove_if([&key](auto const& entry) { return entry.first == key; });
}

void CommunityMediaCache::finishTexture(std::string const& key, cocos2d::CCTexture2D* texture) {
    if (paimon::isRuntimeShuttingDown()) return;
    if (texture) {
        forget(key);
        m_entries.emplace_front(key, texture);
        while (m_entries.size() > kMaxEntries) m_entries.pop_back();
    }
    auto node = m_pending.extract(key);
    if (node.empty()) return;
    for (auto& callback : node.mapped()) {
        if (callback) callback(texture);
    }
}

void CommunityMediaCache::finish(std::string const& key, std::vector<uint8_t> const& data, bool ok) {
    if (paimon::isRuntimeShuttingDown()) return;
    if (!ok || data.empty()) {
        finishTexture(key, nullptr);
        return;
    }
    auto bytes = std::make_shared<std::vector<uint8_t>>(data);
    if (!paimon::ThreadTracker::get().spawn([key, bytes]() {
        if (paimon::isRuntimeShuttingDown()) return;
        int w = 0, h = 0;
        auto px = ImageLoadHelper::decodeRGBAFromMemory(bytes->data(), bytes->size(), w, h);
        if (!px || w <= 0 || h <= 0) {
            Loader::get()->queueInMainThread([key] {
                if (paimon::isRuntimeShuttingDown()) return;
                CommunityMediaCache::get().finishTexture(key, nullptr);
            });
            return;
        }
        auto rgba = std::shared_ptr<unsigned char>(px.release(), &stbi_image_free);
        Loader::get()->queueInMainThread([key, rgba, w, h]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            auto loaded = ImageLoadHelper::createFromRGBA(rgba.get(), w, h, false);
            CCTexture2D* texture = nullptr;
            if (loaded.success && loaded.texture) {
                loaded.texture->autorelease();
                texture = loaded.texture;
            }
            CommunityMediaCache::get().finishTexture(key, texture);
        });
    })) {
        finishTexture(key, nullptr);
    }
}

void CommunityMediaCache::load(std::string const& url, TextureCallback cb) {
    if (auto* texture = cached(url)) {
        if (cb) cb(texture);
        return;
    }
    auto& waiters = m_pending[url];
    bool const first = waiters.empty();
    waiters.push_back(std::move(cb));
    if (!first) return;
    CommunityClient::get().downloadPublic(url, [url](bool ok, std::vector<uint8_t> const& data) {
        CommunityMediaCache::get().finish(url, data, ok);
    });
}

void CommunityMediaCache::loadModeration(std::string const& mediaPath, TextureCallback cb) {
    if (auto* texture = cached(mediaPath)) {
        if (cb) cb(texture);
        return;
    }
    auto& waiters = m_pending[mediaPath];
    bool const first = waiters.empty();
    waiters.push_back(std::move(cb));
    if (!first) return;
    CommunityClient::get().moderationMedia(mediaPath, [mediaPath](bool ok, std::vector<uint8_t> const& data) {
        CommunityMediaCache::get().finish(mediaPath, data, ok);
    });
}

} // namespace paimon::community
