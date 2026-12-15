#include "CommentCardRenderer.hpp"

#include "../services/CommentCardStore.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../community-base/services/CommunityMediaCache.hpp"
#include "../../profiles/services/ProfileImageService.hpp"
#include "../../profiles/services/ProfileThumbs.hpp"
#include "../../thumbnails/services/ThumbnailTransportClient.hpp"
#include "../../../blur/BlurSystem.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../managers/ThumbnailAPI.hpp"
#include "../../../utils/AnimatedGIFSprite.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/VideoThumbnailSprite.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <list>
#include <random>
#include <unordered_map>
#include <vector>

using namespace geode::prelude;

namespace paimon::commentcards {

namespace {

constexpr float kInsetX = 2.f;
constexpr float kInsetY = 1.f;
constexpr GLubyte kDefaultPanelOpacity = 60;
constexpr ccColor3B kDefaultPanelColor{30, 33, 48};

// every node gets a "paimon-" id: the comment list cleaners hide any CCLayerColor
// or CCScale9Sprite inside a cell unless its id says it belongs to the mod.
template <class T>
T* tag(T* node, char const* id) {
    if (node) node->setID(id);
    return node;
}

ccColor4B rgba(ccColor3B color, int alpha) {
    return {color.r, color.g, color.b, static_cast<GLubyte>(std::clamp(alpha, 0, 255))};
}

ccColor4F rgbaF(ccColor3B color, float alpha) {
    return {color.r / 255.f, color.g / 255.f, color.b / 255.f, alpha};
}

float luminance(ccColor3B color) {
    return (0.2126f * color.r + 0.7152f * color.g + 0.0722f * color.b) / 255.f;
}

ccColor3B scaled(ccColor3B color, float factor) {
    auto channel = [factor](GLubyte c) { return static_cast<GLubyte>(std::clamp(c * factor, 0.f, 255.f)); };
    return {channel(color.r), channel(color.g), channel(color.b)};
}

CCPoint gradientVector(GradientDir dir) {
    switch (dir) {
        case GradientDir::Vertical: return {0.f, -1.f};
        case GradientDir::Diagonal: return {1.f, -1.f};
        default: return {1.f, 0.f};
    }
}

float randomDelay(float maxSeconds) {
    static std::mt19937 rng{std::random_device{}()};
    return std::uniform_real_distribution<float>(0.f, maxSeconds)(rng);
}

// ── source images ───────────────────────────────────────────────────────────
// a profile comment list shows the same author ten times: one download per source.

struct Source {
    geode::Ref<CCTexture2D> texture;
    std::string videoKey;
    // names the exact picture for the blur cache, which also lives on disk. empty =
    // keyed by the texture itself (memory only), for banners and photos that change.
    std::string blurKey;
    bool empty() const { return !texture && videoKey.empty(); }
};

using SourceCallback = std::function<void(Source const&)>;

struct SourceEntry {
    Source source;
    std::chrono::steady_clock::time_point loaded;
};

constexpr size_t kMaxSources = 40;
// profile photos and level thumbnails can be replaced; community images never change.
constexpr auto kPhotoSourceTtl = std::chrono::minutes(10);
constexpr auto kThumbnailSourceTtl = std::chrono::minutes(30);

std::list<std::pair<std::string, SourceEntry>>& sourceLru() {
    // leaked on purpose: source textures must not be released by a static
    // destructor after the gl context is gone.
    static auto& list = *new std::list<std::pair<std::string, SourceEntry>>();
    return list;
}

struct PendingSource {
    std::vector<SourceCallback> callbacks;
    std::chrono::steady_clock::time_point started;
};

std::unordered_map<std::string, PendingSource>& sourcePending() {
    static std::unordered_map<std::string, PendingSource> pending;
    return pending;
}

// a loader that never answers (its queue was cleared) must not block the source forever.
constexpr auto kStaleSource = std::chrono::seconds(25);

std::optional<std::chrono::steady_clock::duration> sourceTtl(std::string const& key) {
    if (key.empty()) return std::nullopt;
    if (key[0] == 'p') return kPhotoSourceTtl;
    if (key[0] == 't') return kThumbnailSourceTtl;
    return std::nullopt;
}

std::optional<Source> cachedSource(std::string const& key) {
    auto& lru = sourceLru();
    for (auto it = lru.begin(); it != lru.end(); ++it) {
        if (it->first != key) continue;
        auto ttl = sourceTtl(key);
        if (ttl && std::chrono::steady_clock::now() - it->second.loaded > *ttl) {
            lru.erase(it);
            return std::nullopt;
        }
        lru.splice(lru.begin(), lru, it);
        return lru.front().second.source;
    }
    return std::nullopt;
}

void finishSource(std::string const& key, Source const& source) {
    // banners are read from ProfileThumbs every time, so a new banner shows at once.
    if (!source.empty() && !key.empty() && key[0] != 'b') {
        auto& lru = sourceLru();
        lru.remove_if([&](auto const& entry) { return entry.first == key; });
        lru.emplace_front(key, SourceEntry{source, std::chrono::steady_clock::now()});
        while (lru.size() > kMaxSources) lru.pop_back();
    }
    auto& pending = sourcePending();
    auto it = pending.find(key);
    if (it == pending.end()) return;
    auto callbacks = std::move(it->second.callbacks);
    pending.erase(it);
    for (auto& callback : callbacks) {
        if (callback) callback(source);
    }
}

// some loaders answer from worker threads: hop to the main thread before touching cocos.
void finishOnMain(std::string key, Source source) {
    Loader::get()->queueInMainThread([key = std::move(key), source = std::move(source)] {
        if (paimon::isRuntimeShuttingDown()) return;
        finishSource(key, source);
    });
}

std::optional<Source> bannerFromCache(int accountID) {
    auto cached = ProfileThumbs::get().getCachedProfile(accountID);
    if (!cached) return std::nullopt;
    if (cached->texture) return Source{cached->texture, "", ""};
    auto const& key = cached->gifKey;
    if (key.empty()) return std::nullopt;
    if (AnimatedGIFSprite::isCached(key)) {
        // the first frame stands still: realtime gif blur per cell would be too costly.
        if (auto* gif = AnimatedGIFSprite::createFromCache(key)) {
            if (auto* texture = gif->getTexture()) return Source{texture, "", ""};
        }
    }
    if (VideoThumbnailSprite::isCached(key)) return Source{nullptr, key, ""};
    return std::nullopt;
}

void fetchThumbnail(std::string const& key, int levelId, int position) {
    ThumbnailAPI::get().getThumbnails(levelId, [key, position](bool ok, std::vector<ThumbnailInfo> const& thumbs) {
        if (!ok || thumbs.empty()) {
            finishOnMain(key, {});
            return;
        }
        size_t index = static_cast<size_t>(std::clamp(position, 1, static_cast<int>(thumbs.size())) - 1);
        // videos cannot be decoded into a still: fall back to the first picture.
        if (thumbs[index].isVideo()) {
            auto still = std::find_if(thumbs.begin(), thumbs.end(), [](auto const& t) { return !t.isVideo(); });
            if (still == thumbs.end()) {
                finishOnMain(key, {});
                return;
            }
            index = static_cast<size_t>(still - thumbs.begin());
        }
        auto url = thumbs[index].url;
        if (url.empty()) {
            finishOnMain(key, {});
            return;
        }
        // a replaced thumbnail gets a new id, and with it a new blur.
        auto blurKey = fmt::format("{}_{}", key, thumbs[index].id.empty() ? url : thumbs[index].id);
        HttpClient::get().downloadFromUrl(url, [key, blurKey](bool success, std::vector<uint8_t> const& data, int, int) {
            if (!success || data.empty()) {
                finishOnMain(key, {});
                return;
            }
            auto bytes = std::make_shared<std::vector<uint8_t>>(data);
            Loader::get()->queueInMainThread([key, blurKey, bytes] {
                if (paimon::isRuntimeShuttingDown()) return;
                geode::Ref<CCTexture2D> texture = ThumbnailTransportClient::bytesToTexture(*bytes);
                finishSource(key, Source{texture, "", blurKey});
            });
        });
    });
}

void loadSource(CommentCardStyle const& style, int accountID, std::string const& username, SourceCallback callback) {
    auto key = sourceKey(style, accountID);
    if (key.empty()) {
        callback({});
        return;
    }
    if (style.type == CardType::Banner && style.bannerSource == BannerSource::Banner) {
        if (auto hit = bannerFromCache(accountID)) {
            callback(*hit);
            return;
        }
    } else if (auto hit = cachedSource(key)) {
        callback(*hit);
        return;
    }
    auto now = std::chrono::steady_clock::now();
    auto& waiting = sourcePending()[key];
    bool const first = waiting.callbacks.empty();
    bool const stale = !first && now - waiting.started > kStaleSource;
    waiting.callbacks.push_back(std::move(callback));
    if (!first && !stale) return;
    waiting.started = now;

    switch (style.type) {
        case CardType::Thumbnail:
            fetchThumbnail(key, style.levelId, style.thumbPos);
            break;
        case CardType::Community:
            community::CommunityMediaCache::get().load(community::CommunityClient::backgroundUrl(style.communityId),
                [key](CCTexture2D* texture) { finishOnMain(key, Source{texture, "", key}); });
            break;
        case CardType::Banner:
            if (style.bannerSource == BannerSource::ProfileImage) {
                ThumbnailAPI::get().downloadProfileImg(accountID, [key, accountID](bool ok, CCTexture2D* texture) {
                    if (!ok) {
                        finishOnMain(key, {});
                        return;
                    }
                    // an mp4 profile photo answers without a texture and leaves a video key.
                    if (!texture) {
                        finishOnMain(key, Source{nullptr, ProfileImageService::get().getProfileImgGifKey(accountID), ""});
                        return;
                    }
                    finishOnMain(key, Source{texture, "", ""});
                }, accountID == ownAccountID());
                break;
            }
            if (ProfileThumbs::get().isNoProfile(accountID)) {
                finishSource(key, {});
            } else {
                ProfileThumbs::get().queueLoad(accountID, username, [key, accountID](bool, CCTexture2D*) {
                    Loader::get()->queueInMainThread([key, accountID] {
                        if (paimon::isRuntimeShuttingDown()) return;
                        finishSource(key, bannerFromCache(accountID).value_or(Source{}));
                    });
                });
            }
            break;
        default:
            finishSource(key, {});
            break;
    }
}

// blur keeps the image's own aspect so the card can still choose which part shows.
CCSize blurTarget(CCTexture2D* texture, CCSize card) {
    auto source = texture->getContentSize();
    float aspect = std::clamp(source.width / std::max(1.f, source.height), 0.25f, 8.f);
    float minH = std::max(card.height, 64.f);
    float w = std::max(card.width, 256.f);
    float h = w / aspect;
    if (h < minH) {
        h = minH;
        w = h * aspect;
    }
    float over = std::max(w, h) / 1024.f;
    if (over > 1.f) {
        w /= over;
        h /= over;
    }
    return {std::round(w), std::round(h)};
}

CCNode* makeVideoNode(std::string const& key) {
    if (!VideoThumbnailSprite::isCached(key)) return nullptr;
    auto* video = VideoThumbnailSprite::createFromCache(key);
    if (!video) return nullptr;
    if (video->hasVisibleFrame()) {
        video->pause();
    } else {
        video->setOnFirstVisibleFrame([](VideoThumbnailSprite* sprite) {
            if (sprite) sprite->pause();
        });
        video->play();
    }
    return video;
}

} // namespace

CardLayout layoutForCell(CCSize cellSize) {
    CCSize size{std::max(8.f, cellSize.width - kInsetX * 2.f), std::max(8.f, cellSize.height - kInsetY * 2.f)};
    return {{kInsetX, kInsetY}, size, std::clamp(size.height * 0.16f, 4.f, 6.5f)};
}

CCNode* makeDefaultPanel(CardLayout const& layout) {
    auto* panel = paimon::SpriteHelper::createColorPanel(layout.size.width, layout.size.height,
        kDefaultPanelColor, kDefaultPanelOpacity, layout.radius);
    if (!panel) return nullptr;
    panel->setPosition(layout.origin);
    return panel;
}

CommentCardStyle readableStyle(CommentCardStyle style) {
    if (style.isImage()) {
        style.darkness = std::max(style.darkness, 0.25f);
        // a strong light tint washes the text out as much as a light image.
        if (luminance(style.tint) > 0.7f) style.tintAmount = std::min(style.tintAmount, 0.45f);
        return style;
    }
    if (style.type != CardType::Solid && style.type != CardType::Gradient) return style;
    float alpha = style.opacity / 255.f;
    float brightest = luminance(style.color);
    if (style.type == CardType::Gradient) brightest = std::max(brightest, luminance(style.colorB));
    // over the dark comment list a translucent card shows the list through it.
    float shown = brightest * alpha + 0.09f * (1.f - alpha);
    constexpr float kMaxShown = 0.55f;
    if (shown > kMaxShown && brightest > 0.f) {
        float factor = std::max(0.f, (kMaxShown - 0.09f * (1.f - alpha)) / (brightest * alpha));
        style.color = scaled(style.color, factor);
        style.colorB = scaled(style.colorB, factor);
    }
    return style;
}

CommentCardNode* CommentCardNode::create(CommentCardStyle const& style, CCSize size, float radius, bool motion) {
    auto* node = new CommentCardNode();
    if (node->init(style, size, radius, motion)) {
        node->autorelease();
        return node;
    }
    delete node;
    return nullptr;
}

bool CommentCardNode::init(CommentCardStyle const& style, CCSize size, float radius, bool motion) {
    if (!CCNode::init()) return false;
    m_style = style;
    this->setContentSize(size);
    this->setAnchorPoint({0.f, 0.f});
    tag(this, "paimon-comment-card");

    auto* stencil = paimon::SpriteHelper::createRoundedRectStencil(size.width, size.height, radius);
    auto* clip = stencil ? CCClippingNode::create(stencil) : nullptr;
    if (!clip) return false;
    clip->setContentSize(size);
    tag(clip, "paimon-card-clip");
    this->addChild(clip, 0);

    CCLayerColor* base = nullptr;
    switch (style.type) {
        case CardType::Solid:
            base = CCLayerColor::create(rgba(style.color, style.opacity), size.width, size.height);
            break;
        case CardType::Gradient: {
            auto* gradient = CCLayerGradient::create(rgba(style.color, style.opacity), rgba(style.colorB, style.opacity),
                gradientVector(style.gradientDir));
            if (gradient) gradient->setContentSize(size);
            base = gradient;
            break;
        }
        default:
            // holds the card while its image is on the way.
            base = CCLayerColor::create({18, 18, 26, 215}, size.width, size.height);
            m_needsImage = style.isImage();
            break;
    }
    if (base) clip->addChild(tag(base, "paimon-card-base"), 0);

    m_imageSlot = tag(CCNode::create(), "paimon-card-image-slot");
    m_imageSlot->setContentSize(size);
    clip->addChild(m_imageSlot, 1);

    if (style.tintAmount > 0.f) {
        auto* tint = CCLayerColor::create(rgba(style.tint, static_cast<int>(style.tintAmount * 255.f)), size.width, size.height);
        clip->addChild(tag(tint, "paimon-card-tint"), 2);
    }
    if (style.isImage() && style.darkness > 0.f) {
        auto* dark = CCLayerColor::create({0, 0, 0, static_cast<GLubyte>(style.darkness * 255.f)}, size.width, size.height);
        clip->addChild(tag(dark, "paimon-card-dark"), 3);
    }
    addEffects(clip, size, motion);
    addEdge(clip, size, radius);
    return true;
}

void CommentCardNode::addEffects(CCNode* clip, CCSize size, bool motion) {
    if (!motion) return;
    if (m_style.effect == Effect::Shimmer) {
        // a soft light band that sweeps across now and then.
        float bandW = std::clamp(size.height * 1.3f, 34.f, 96.f);
        float bandH = size.height * 2.2f;
        auto* band = tag(CCNode::create(), "paimon-card-shimmer");
        band->setContentSize({bandW, bandH});
        band->setAnchorPoint({0.5f, 0.5f});
        ccBlendFunc additive{GL_SRC_ALPHA, GL_ONE};
        auto* rise = CCLayerGradient::create({255, 255, 255, 0}, {255, 255, 255, 62}, {1.f, 0.f});
        auto* fall = CCLayerGradient::create({255, 255, 255, 62}, {255, 255, 255, 0}, {1.f, 0.f});
        if (!rise || !fall) return;
        rise->setContentSize({bandW / 2.f, bandH});
        fall->setContentSize({bandW / 2.f, bandH});
        fall->setPosition({bandW / 2.f, 0.f});
        rise->setBlendFunc(additive);
        fall->setBlendFunc(additive);
        band->addChild(tag(rise, "paimon-card-shimmer-a"));
        band->addChild(tag(fall, "paimon-card-shimmer-b"));
        band->setRotation(18.f);
        CCPoint start{-bandW, size.height / 2.f};
        CCPoint end{size.width + bandW, size.height / 2.f};
        band->setPosition(start);
        float travel = (end.x - start.x) / 170.f;
        band->runAction(CCRepeatForever::create(CCSequence::create(
            CCDelayTime::create(randomDelay(2.f)),
            CCEaseSineInOut::create(CCMoveTo::create(travel, end)),
            CCDelayTime::create(2.8f),
            CCPlace::create(start),
            nullptr)));
        clip->addChild(band, 4);
    } else if (m_style.effect == Effect::Pulse) {
        auto* glow = CCLayerColor::create(rgba(m_style.edgeColor, 0), size.width, size.height);
        if (!glow) return;
        glow->setBlendFunc({GL_SRC_ALPHA, GL_ONE});
        glow->runAction(CCRepeatForever::create(CCSequence::create(
            CCDelayTime::create(randomDelay(1.2f)),
            CCEaseSineInOut::create(CCFadeTo::create(1.5f, 44)),
            CCEaseSineInOut::create(CCFadeTo::create(1.5f, 0)),
            nullptr)));
        clip->addChild(tag(glow, "paimon-card-pulse"), 4);
    }
}

void CommentCardNode::addEdge(CCNode* clip, CCSize size, float radius) {
    switch (m_style.edge) {
        case Edge::Stripe: {
            auto* stripe = CCLayerColor::create(rgba(m_style.edgeColor, 235), 3.f, size.height);
            clip->addChild(tag(stripe, "paimon-card-stripe"), 5);
            break;
        }
        case Edge::Outline: {
            auto* line = paimon::SpriteHelper::createRoundedRectOutline(size.width, size.height, radius,
                rgbaF(m_style.edgeColor, 0.85f), 1.2f);
            if (line) this->addChild(tag(line, "paimon-card-outline"), 6);
            break;
        }
        case Edge::Glow: {
            auto* halo = paimon::SpriteHelper::createRoundedRectOutline(size.width, size.height, radius,
                rgbaF(m_style.edgeColor, 0.28f), 3.4f);
            auto* line = paimon::SpriteHelper::createRoundedRectOutline(size.width, size.height, radius,
                rgbaF(m_style.edgeColor, 0.95f), 1.f);
            if (halo) this->addChild(tag(halo, "paimon-card-glow"), 6);
            if (line) this->addChild(tag(line, "paimon-card-outline"), 7);
            break;
        }
        default:
            break;
    }
}

void CommentCardNode::setImage(CCNode* image) {
    if (!image || !m_imageSlot) return;
    m_imageSlot->removeAllChildren();
    auto size = this->getContentSize();
    auto imageSize = image->getContentSize();
    float w = std::max(1.f, imageSize.width);
    float h = std::max(1.f, imageSize.height);
    float scale = std::max(size.width / w, size.height / h);
    image->setScale(scale);
    image->setAnchorPoint({0.5f, 0.5f});
    // focus 0 keeps the top edge of the image on the card, 1 the bottom edge.
    float spare = h * scale - size.height;
    image->setPosition({size.width / 2.f, size.height / 2.f + (m_style.focus - 0.5f) * spare});
    if (image->getID().empty()) tag(image, "paimon-card-image");
    m_imageSlot->addChild(image);
    m_hasImage = true;
}

void loadCardImage(CommentCardStyle const& style, int accountID, std::string const& username,
    CCSize cardSize, bool priority, ImageCallback callback) {
    if (!style.isImage() || !style.usable()) {
        callback(nullptr);
        return;
    }
    loadSource(style, accountID, username, [style, cardSize, priority, callback](Source const& source) {
        if (!source.videoKey.empty()) {
            callback(makeVideoNode(source.videoKey));
            return;
        }
        if (!source.texture) {
            callback(nullptr);
            return;
        }
        geode::Ref<CCTexture2D> texture = source.texture;
        if (style.blur < 0.05f) {
            callback(CCSprite::createWithTexture(texture.data()));
            return;
        }
        auto target = blurTarget(texture.data(), cardSize);
        auto cacheKey = source.blurKey.empty() ? std::string()
            : fmt::format("cc:{}:{}", source.blurKey, style.blurKind == BlurKind::Paimon ? "p" : "g");
        auto done = [texture, callback](CCSprite* blurred) {
            callback(blurred ? blurred : CCSprite::createWithTexture(texture.data()));
        };
        auto* blur = BlurSystem::getInstance();
        if (style.blurKind == BlurKind::Paimon) {
            if (priority) blur->buildPaimonBlurPriority(texture.data(), target, style.blur, cacheKey, done);
            else blur->buildPaimonBlurAsync(texture.data(), target, style.blur, cacheKey, done);
        } else {
            if (priority) blur->buildGaussianBlurPriority(texture.data(), target, style.blur, cacheKey, done);
            else blur->buildGaussianBlurAsync(texture.data(), target, style.blur, cacheKey, done);
        }
    });
}

void forgetSources(int accountID) {
    auto banner = fmt::format("b{}", accountID);
    auto photo = fmt::format("p{}", accountID);
    sourceLru().remove_if([&](auto const& entry) { return entry.first == banner || entry.first == photo; });
}

} // namespace paimon::commentcards
