#include "GifStampLibrary.hpp"

#include "GifStampCatalog.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/ObjectToolbox.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <string>
#include <unordered_set>
#include <vector>

using namespace geode::prelude;

namespace paimon::gifimport {

namespace {

// each object draws into one atlas cell and the whole sheet reads at once:
// a thousand objects cost four gpu reads instead of a thousand (a blink vs half a minute).
constexpr int kCellSide = kStampMaskSide;
constexpr int kAtlasCells = 16;
constexpr int kAtlasSide = kCellSide * kAtlasCells;
constexpr int kBatch = kAtlasCells * kAtlasCells;
constexpr unsigned char kAlphaFloor = 96;
// below this the object is trim or sparkle: as a mold it only leaves holes,
// and paint tracing already covers that size better.
constexpr float kMinCoverage = 0.12f;
// direct-accept thresholds per shape (radial, vertical, quarters). past them
// the best still stays as fallback up to kSoftMaxFallback before the spare.
constexpr std::array<double, 3> kSoftThresholds{0.05, 0.08, 0.08};
constexpr std::array<double, 3> kSoftMaxFallback{0.12, 0.18, 0.16};
// deterministic spare: circle-with-blending as glow, block only when this gd
// build has no circle.
constexpr int kFallbackGlowCircle = 3637;
constexpr int kFallbackBlock = 211;

bool g_ready = false;

// one batch spawns hundreds of objects and sheets: without its own pool they
// release at frame end and peak memory is the whole library at once.
struct BatchPool {
    BatchPool() { CCPoolManager::sharedPoolManager()->push(); }
    ~BatchPool() { CCPoolManager::sharedPoolManager()->pop(); }
};

struct Pending {
    int objectId = 0;
    CCSize content{30.f, 30.f};
};

bool usableObject(GameObject* object, bool strict = true) {
    if (!object) return false;
    if (object->m_objectType != GameObjectType::Decoration) return false;
    // spare pass ignores tint: a close native that takes no color still draws
    // better than the spare, and the emitter warns when tint won't apply.
    if (strict && !object->m_isSolidColorBlock && !object->canChangeMainColor()) {
        return false;
    }
    auto const size = object->getContentSize();
    return size.width > 4.f && size.height > 4.f &&
        size.width < 512.f && size.height < 512.f;
}

// trims the cell to what paints and returns it as a mold, with the shift
// landing that trim where the plan asks.
bool cutStamp(
    unsigned char const* pixels,
    int stride,
    int cellX,
    int cellY,
    Pending const& pending,
    CatalogEntry& entry
) {
    int minX = kCellSide;
    int minY = kCellSide;
    int maxX = -1;
    int maxY = -1;
    for (int y = 0; y < kCellSide; ++y) {
        for (int x = 0; x < kCellSide; ++x) {
            std::size_t const index =
                (static_cast<std::size_t>(cellY + y) * stride + cellX + x) * 4;
            if (pixels[index + 3] < kAlphaFloor) continue;
            minX = std::min(minX, x);
            minY = std::min(minY, y);
            maxX = std::max(maxX, x);
            maxY = std::max(maxY, y);
        }
    }
    if (maxX < minX || maxY < minY) return false;

    int const width = maxX - minX + 1;
    int const height = maxY - minY + 1;
    int covered = 0;
    entry.mask.width = width;
    entry.mask.height = height;
    entry.mask.coverage.assign(static_cast<std::size_t>(width) * height, 0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            std::size_t const index =
                (static_cast<std::size_t>(cellY + minY + y) * stride + cellX + minX + x) * 4;
            auto const alpha = pixels[index + 3];
            entry.mask.coverage[static_cast<std::size_t>(y) * width + x] = alpha;
            covered += alpha >= kAlphaFloor;
        }
    }
    if (covered < static_cast<int>(width * height * kMinCoverage)) return false;

    entry.objectId = pending.objectId;
    entry.baseWidth = pending.content.width * width / kCellSide;
    entry.baseHeight = pending.content.height * height / kCellSide;
    float const centerX = (minX + maxX + 1) * 0.5f;
    float const centerY = (minY + maxY + 1) * 0.5f;
    entry.offsetX = (kCellSide * 0.5f - centerX) / width;
    entry.offsetY = (kCellSide * 0.5f - centerY) / height;
    return true;
}

void drawBatch(
    std::vector<Pending> const& batch,
    std::vector<CCSpriteFrame*> const& frames,
    std::vector<CatalogEntry>& entries
) {
    auto* canvas = CCRenderTexture::create(
        kAtlasSide, kAtlasSide, kCCTexture2DPixelFormat_RGBA8888);
    if (!canvas) return;
    canvas->beginWithClear(0.f, 0.f, 0.f, 0.f);
    for (std::size_t slot = 0; slot < batch.size(); ++slot) {
        auto* sprite = CCSprite::createWithSpriteFrame(frames[slot]);
        if (!sprite) continue;
        auto const content = sprite->getContentSize();
        if (content.width < 1.f || content.height < 1.f) continue;
        int const column = static_cast<int>(slot) % kAtlasCells;
        int const row = static_cast<int>(slot) / kAtlasCells;
        sprite->setAnchorPoint({0.5f, 0.5f});
        sprite->setScaleX(kCellSide / content.width);
        sprite->setScaleY(kCellSide / content.height);
        // sheets read top-down, so atlas row 0 draws at the very top to keep indices straight.
        sprite->setPosition({
            (column + 0.5f) * kCellSide,
            kAtlasSide - (row + 0.5f) * kCellSide
        });
        sprite->visit();
    }
    canvas->end();

    auto* image = canvas->newCCImage(true);
    if (!image) return;
    auto const* pixels = image->getData();
    int const stride = image->getWidth();
    if (pixels && stride >= kAtlasSide && image->getHeight() >= kAtlasSide) {
        for (std::size_t slot = 0; slot < batch.size(); ++slot) {
            CatalogEntry entry;
            int const column = static_cast<int>(slot) % kAtlasCells;
            int const row = static_cast<int>(slot) / kAtlasCells;
            if (cutStamp(
                    pixels, stride, column * kCellSide, row * kCellSide,
                    batch[slot], entry)) {
                entries.push_back(std::move(entry));
            }
        }
    }
    image->release();
}

struct SoftMaskSample {
    int objectId = 0;
    CCSize content{30.f, 30.f};
    StampMask mask;
};

bool usableSoftObject(GameObject* object, int id, bool strict) {
    if (!usableObject(object, strict)) return false;
    // 1765 (d_small_ball_02) renders as an X-marker in GD 2.2.
    if (id == 1765) return false;
    if (!strict) return true;
    // Reject two-layer objects with a visible detail sprite (channel 22) or extra
    // child artwork: soft primitives only tint main color (channel 21) and suppress
    // automatic outline glow with key 96,1.
    if (auto* detail = object->m_colorSprite;
        detail && detail->isVisible() && detail->displayFrame()) {
        return false;
    }
    if (auto* children = object->getChildren()) {
        for (auto* child : CCArrayExt<CCObject*>(children)) {
            auto* sp = typeinfo_cast<CCSprite*>(child);
            if (!sp || !sp->isVisible() || sp == object->m_glowSprite) continue;
            if (sp->displayFrame()) return false;
        }
    }
    return true;
}

ccBlendFunc resolveEditorAdditiveBlend(LevelEditorLayer* editor, GameObject* object) {
    ccBlendFunc blend{GL_SRC_ALPHA, GL_ONE};
    if (!editor) return blend;
    if (object) {
        if (auto* parent = editor->parentForZLayer(
                static_cast<int>(ZLayer::T1), true, object->m_parentMode, 0)) {
            if (auto* batch = typeinfo_cast<CCSpriteBatchNode*>(parent)) {
                return batch->getBlendFunc();
            }
        }
    }
    if (editor->m_gameBlendingLayerT1) {
        return editor->m_gameBlendingLayerT1->getBlendFunc();
    }
    return blend;
}

std::vector<SoftMaskSample> drawSoftBatch(
    std::vector<int> const& objectIds,
    std::size_t begin,
    std::size_t end,
    bool relaxed
) {
    constexpr int side = 32;
    constexpr int atlasCells = 8;
    constexpr int atlasSide = side * atlasCells;
    BatchPool const pool;
    auto* canvas = CCRenderTexture::create(
        atlasSide, atlasSide, kCCTexture2DPixelFormat_RGBA8888);
    if (!canvas) return {};

    auto* editor = LevelEditorLayer::get();
    struct DrawnObject {
        int id = 0;
        CCSize content{30.f, 30.f};
    };
    std::vector<DrawnObject> drawn;
    drawn.reserve(end - begin);
    // Render onto solid black using GD's exact additive blending function so the
    // measured mask matches what GD actually adds to the framebuffer (including
    // premultiplied-alpha textures rendered with GL_SRC_ALPHA, GL_ONE).
    canvas->beginWithClear(0.f, 0.f, 0.f, 1.f);
    for (std::size_t index = begin; index < end; ++index) {
        int const id = objectIds[index];
        auto* object = GameObject::createWithKey(id);
        if (!usableSoftObject(object, id, !relaxed)) continue;
        auto* frame = object->displayFrame();
        if (!frame) continue;
        auto const rectPx = frame->getRectInPixels().size;
        if (rectPx.width <= 2.f || rectPx.height <= 2.f) continue;
        auto* sprite = CCSprite::createWithSpriteFrame(frame);
        if (!sprite) continue;
        auto const spriteSize = sprite->getContentSize();
        if (spriteSize.width <= 4.f || spriteSize.height <= 4.f ||
            spriteSize.width >= 512.f || spriteSize.height >= 512.f) {
            continue;
        }

        std::size_t const slot = drawn.size();
        int const column = static_cast<int>(slot) % atlasCells;
        int const row = static_cast<int>(slot) / atlasCells;
        sprite->setAnchorPoint({0.5f, 0.5f});
        sprite->setScaleX(side / spriteSize.width);
        sprite->setScaleY(side / spriteSize.height);
        sprite->setPosition({
            (column + 0.5f) * side,
            atlasSide - (row + 0.5f) * side
        });
        sprite->setColor({255, 255, 255});
        sprite->setOpacity(255);
        sprite->setBlendFunc(resolveEditorAdditiveBlend(editor, object));
        sprite->visit();
        // Record spriteSize (the quad scaled by keys 128/129 in GD) rather than
        // object->getContentSize() in case custom hitbox sizing differs.
        drawn.push_back({id, spriteSize});
    }
    canvas->end();

    auto* image = canvas->newCCImage(true);
    if (!image) return {};
    auto const* pixels = image->getData();
    int const stride = image->getWidth();
    if (!pixels || stride < atlasSide ||
        image->getHeight() < atlasSide) {
        image->release();
        return {};
    }

    std::vector<SoftMaskSample> samples;
    samples.reserve(drawn.size());
    for (std::size_t slot = 0; slot < drawn.size(); ++slot) {
        int const column = static_cast<int>(slot) % atlasCells;
        int const row = static_cast<int>(slot) / atlasCells;
        StampMask mask{side, side, std::vector<std::uint8_t>(side * side)};
        for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
            std::size_t const pixel =
                (static_cast<std::size_t>(row * side + y) * stride +
                    column * side + x) * 4;
            mask.coverage[static_cast<std::size_t>(y) * side + x] =
                std::max({pixels[pixel], pixels[pixel + 1], pixels[pixel + 2]});
        }
        samples.push_back({drawn[slot].id, drawn[slot].content, std::move(mask)});
    }
    image->release();
    return samples;
}

} // namespace

SoftStampLibrary buildSoftStampLibrary() {
    static SoftStampLibrary cached;
    if (!cached.stamps.empty()) return cached;
    SoftStampLibrary library;
    auto* toolbox = ObjectToolbox::sharedState();
    if (!toolbox) return library;
    constexpr int side = 32;
    library.stamps.assign(7, PlanStamp{});
    auto& best = library.stamps;
    auto& errors = library.errors;
    std::array<double, 3> accepted{kSoftThresholds[0], kSoftThresholds[1], kSoftThresholds[2]};
    struct Overall {
        double score = 1.0;
        int id = 0;
        int quarter = 0;
        StampMask mask;
        CCSize content{30.f, 30.f};
    };
    std::array<Overall, 3> overall;
    std::array<float, side * side> radialTarget{};
    std::array<float, side * side> radialTargetSq{};
    std::array<float, side * side> verticalTarget{};
    std::array<float, side * side> verticalTargetSq{};
    std::array<float, side * side> quarterTarget{};
    std::array<float, side * side> quarterTargetSq{};
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        std::size_t const index = static_cast<std::size_t>(y) * side + x;
        float const u = (x + 0.5f) / side;
        float const v = (y + 0.5f) / side;
        radialTarget[index] = analyticAlpha(AnalyticAlphaKind::RadialGlow, u, v);
        radialTargetSq[index] = radialTarget[index] * radialTarget[index];
        verticalTarget[index] = analyticAlpha(AnalyticAlphaKind::VerticalGradient, u, v);
        verticalTargetSq[index] = verticalTarget[index] * verticalTarget[index];
        quarterTarget[index] = analyticAlpha(AnalyticAlphaKind::QuarterGlow, u, v);
        quarterTargetSq[index] = quarterTarget[index] * quarterTarget[index];
    }

    auto install = [&](int kind, int id, int quarter, StampMask mask, CCSize content) {
        auto& stamp = best[kind == 2 ? 3 : kind];
        stamp.objectId = id;
        stamp.baseWidth = quarter % 2 ? content.height : content.width;
        stamp.baseHeight = quarter % 2 ? content.width : content.height;
        stamp.rotation = quarter * 90.f;
        stamp.mask = std::move(mask);
    };

    auto validRadialStructure = [&](StampMask const& mask, CCSize const& content) {
        float const minSide = std::max(1.f, std::min(content.width, content.height));
        float const maxSide = std::max(content.width, content.height);
        if (maxSide / minSide > 1.35f) return false;
        double centerSum = 0., midSum = 0., outerSum = 0., cornerMax = 0.;
        int centerCount = 0, midCount = 0, outerCount = 0;
        for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
            float const a = mask.coverage[static_cast<std::size_t>(y) * side + x] / 255.f;
            float const dx = (x + 0.5f) / side - 0.5f;
            float const dy = (y + 0.5f) / side - 0.5f;
            float const r = 2.f * std::hypot(dx, dy);
            if (r <= 0.22f) { centerSum += a; ++centerCount; }
            else if (r >= 0.42f && r <= 0.62f) { midSum += a; ++midCount; }
            else if (r >= 0.88f && r <= 1.05f) { outerSum += a; ++outerCount; }
            if ((x < 2 || x >= side - 2) && (y < 2 || y >= side - 2)) {
                cornerMax = std::max(cornerMax, static_cast<double>(a));
            }
        }
        double const center = centerCount > 0 ? centerSum / centerCount : 0.;
        double const mid = midCount > 0 ? midSum / midCount : 0.;
        double const outer = outerCount > 0 ? outerSum / outerCount : 1.;
        // true radial glow: bright peak at center, smooth monotonic falloff, dark corners.
        // rejects solid discs (center ~= mid), hollow rings (center < mid), and full blocks.
        return center >= 0.48 && cornerMax <= 0.15 &&
            center > mid * 1.12 && mid > outer * 1.15;
    };

    auto validQuarterStructure = [&](StampMask const& mask, CCSize const& content) {
        float const minSide = std::max(1.f, std::min(content.width, content.height));
        float const maxSide = std::max(content.width, content.height);
        if (maxSide / minSide > 1.35f) return false;
        double peakSum = 0., midSum = 0., farSum = 0., farMax = 0.;
        int peakCount = 0, midCount = 0, farCount = 0;
        for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
            float const a = mask.coverage[static_cast<std::size_t>(y) * side + x] / 255.f;
            float const u = (x + 0.5f) / side;
            float const v = (y + 0.5f) / side;
            float const r = std::hypot(1.f - u, 1.f - v);
            if (r <= 0.24f) { peakSum += a; ++peakCount; }
            else if (r >= 0.45f && r <= 0.68f) { midSum += a; ++midCount; }
            else if (r >= 0.92f) { farSum += a; ++farCount; farMax = std::max(farMax, static_cast<double>(a)); }
        }
        double const peak = peakCount > 0 ? peakSum / peakCount : 0.;
        double const mid = midCount > 0 ? midSum / midCount : 0.;
        double const farAvg = farCount > 0 ? farSum / farCount : 1.;
        return peak >= 0.45 && farMax <= 0.15 &&
            peak > mid * 1.10 && mid > farAvg * 1.15;
    };

    auto scoreSample = [&](SoftMaskSample const& sample) {
        bool const radialOk = validRadialStructure(sample.mask, sample.content);
        for (int quarter = 0; quarter < 4; ++quarter) {
            StampMask mask = sample.mask;
            for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
                int sx = x, sy = y;
                if (quarter == 1) { sx = y; sy = side - 1 - x; }
                if (quarter == 2) { sx = side - 1 - x; sy = side - 1 - y; }
                if (quarter == 3) { sx = side - 1 - y; sy = x; }
                mask.coverage[y * side + x] = sample.mask.coverage[sy * side + sx];
            }
            bool const quarterOk = validQuarterStructure(mask, sample.content);
            double radialError = 0., radialErrorSq = 0.;
            double verticalError = 0., verticalErrorSq = 0.;
            double quarterError = 0., quarterErrorSq = 0.;
            for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
                std::size_t const index = static_cast<std::size_t>(y) * side + x;
                float const alpha = mask.coverage[index] / 255.f;
                float const rd1 = alpha - radialTarget[index];
                float const rd2 = alpha - radialTargetSq[index];
                float const vd1 = alpha - verticalTarget[index];
                float const vd2 = alpha - verticalTargetSq[index];
                float const qd1 = alpha - quarterTarget[index];
                float const qd2 = alpha - quarterTargetSq[index];
                radialError += rd1 * rd1;
                radialErrorSq += rd2 * rd2;
                verticalError += vd1 * vd1;
                verticalErrorSq += vd2 * vd2;
                quarterError += qd1 * qd1;
                quarterErrorSq += qd2 * qd2;
            }
            constexpr double invPixels = 1.0 / (side * side);
            std::array<double, 3> const scores{
                radialOk ? std::min(radialError, radialErrorSq) * invPixels : 1.0,
                std::min(verticalError, verticalErrorSq) * invPixels,
                quarterOk ? std::min(quarterError, quarterErrorSq) * invPixels : 1.0};
            for (int kind = 0; kind < 3; ++kind) {
                if (scores[kind] < errors[kind]) errors[kind] = scores[kind];
                if (scores[kind] < overall[kind].score) {
                    overall[kind] = {
                        scores[kind], sample.objectId, quarter, mask, sample.content};
                }
                if (scores[kind] >= accepted[kind]) continue;
                accepted[kind] = scores[kind];
                install(kind, sample.objectId, quarter, mask, sample.content);
            }
        }
    };

    auto nameMatches = [](std::string const& frameName) {
        // the bindings expose the runtime key/frame map, not a fixed glow id.
        // match the actual alpha field, including texture packs and sprite quality.
        std::string lower;
        lower.reserve(frameName.size());
        for (unsigned char ch : frameName) lower.push_back(static_cast<char>(std::tolower(ch)));
        return lower.find("light") != std::string::npos ||
            lower.find("glow") != std::string::npos ||
            lower.find("gradient") != std::string::npos ||
            lower.find("particle") != std::string::npos ||
            lower.find("halo") != std::string::npos ||
            lower.find("bloom") != std::string::npos ||
            lower.find("fade") != std::string::npos ||
            lower.find("shine") != std::string::npos ||
            lower.find("flare") != std::string::npos ||
            lower.find("soft") != std::string::npos ||
            lower.find("aura") != std::string::npos ||
            lower.find("orb") != std::string::npos;
    };
    std::unordered_set<int> considered;
    std::vector<int> namedObjects;
    std::vector<int> allObjects;
    for (auto const& [id, name] : toolbox->m_allKeys) {
        allObjects.push_back(id);
        std::string const frameName(name.c_str());
        if (nameMatches(frameName)) namedObjects.push_back(id);
    }
    auto scanBatches = [&](std::vector<int> const& objectIds, bool relaxed) {
        constexpr std::size_t batchSize = 64;
        for (std::size_t begin = 0; begin < objectIds.size(); begin += batchSize) {
            auto const end = std::min(begin + batchSize, objectIds.size());
            for (auto const& sample : drawSoftBatch(objectIds, begin, end, relaxed)) {
                if (!relaxed) considered.insert(sample.objectId);
                scoreSample(sample);
            }
        }
    };
    scanBatches(namedObjects, false);
    bool const allStrictFound =
        best[0].objectId && best[1].objectId && best[3].objectId;
    // exhaustive tintable second pass whenever any of the 3 soft shapes was
    // missed by the filename filter (texture packs and gd versions vary).
    if (!allStrictFound) {
        std::vector<int> remaining;
        remaining.reserve(allObjects.size() - std::min(allObjects.size(), considered.size()));
        for (int id : allObjects) if (!considered.count(id)) remaining.push_back(id);
        scanBatches(remaining, false);
    }
    // last-resort relaxed pass (allows untintable decorations) only if nothing
    // matched even after scanning all tintable decorations.
    if (!best[0].objectId && !best[1].objectId && !best[3].objectId) {
        scanBatches(allObjects, true);
    }
    // accept the closest native below kSoftMaxFallback; never install a non-glow
    // sprite as radial glow when a clean native quarter glow is available.
    for (int kind = 0; kind < 3; ++kind) {
        int const slot = kind == 2 ? 3 : kind;
        if (best[slot].objectId || !overall[kind].id) continue;
        if (overall[kind].score >= kSoftMaxFallback[kind]) continue;
        install(kind, overall[kind].id, overall[kind].quarter,
            std::move(overall[kind].mask), overall[kind].content);
    }
    if (best[1].objectId) {
        best[2] = best[1];
        best[2].rotation = std::fmod(best[1].rotation + 180.f, 360.f);
        std::reverse(best[2].mask.coverage.begin(), best[2].mask.coverage.end());
    }
    // some gd catalogs expose the radial glow as four quarter-circle pieces.
    // assemble those native pieces around one centre, without a solid stand-in.
    if (best[3].objectId) for (int q = 1; q < 4; ++q) {
        best[3 + q] = best[3];
        auto& stamp = best[3 + q];
        stamp.rotation = std::fmod(best[3].rotation + q * 90.f, 360.f);
        if (q % 2) std::swap(stamp.baseWidth, stamp.baseHeight);
        for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
            int sx = x, sy = y;
            if (q == 1) { sx = y; sy = side - 1 - x; }
            if (q == 2) { sx = side - 1 - x; sy = side - 1 - y; }
            if (q == 3) { sx = side - 1 - y; sy = x; }
            stamp.mask.coverage[y * side + x] = best[3].mask.coverage[sy * side + sx];
        }
    }
    // deterministic spare with fixed ids when no native. 2903 is useless per
    // cell: a full-screen quad, only telling when it fires.
    {
        int fallbackId = 0;
        CCSize fallbackSize{50.f, 50.f};
        StampMask fallbackMeasuredMask;
        for (int candidate : {kFallbackGlowCircle, kFallbackBlock}) {
            BatchPool const pool;
            auto* object = GameObject::createWithKey(candidate);
            auto* frame = object ? object->displayFrame() : nullptr;
            if (!frame) continue;
            auto* sprite = CCSprite::createWithSpriteFrame(frame);
            auto const size = sprite ? sprite->getContentSize() : object->getContentSize();
            fallbackId = candidate;
            fallbackSize = size.width > 4.f && size.width < 512.f &&
                    size.height > 4.f && size.height < 512.f
                ? size
                : (candidate == kFallbackGlowCircle ? CCSize{50.f, 50.f}
                                                   : CCSize{30.f, 30.f});
            auto samples = drawSoftBatch(std::vector<int>{candidate}, 0, 1, true);
            if (!samples.empty() && !samples.front().mask.empty()) {
                fallbackMeasuredMask = std::move(samples.front().mask);
            }
            break;
        }
        if (fallbackId) {
            auto makeFallback = [&](int slot, StampMask mask, float rotation) {
                auto& stamp = best[slot];
                if (stamp.objectId) return;
                stamp.objectId = fallbackId;
                bool const swapped =
                    std::abs(std::fmod(std::abs(rotation), 180.f) - 90.f) < 0.5f;
                stamp.baseWidth = swapped ? fallbackSize.height : fallbackSize.width;
                stamp.baseHeight = swapped ? fallbackSize.width : fallbackSize.height;
                stamp.rotation = rotation;
                stamp.analyticFallback = true;
                stamp.mask = std::move(mask);
            };
            // Use the real rendered mask of the fallback object so additive light
            // conservation stays accurate even if no native radial/quarter glow exists.
            makeFallback(0, !fallbackMeasuredMask.empty()
                ? fallbackMeasuredMask : analyticRadialGlowMask(), 0.f);
            auto ramp = analyticVerticalGradientMask();
            auto mirrored = ramp;
            std::reverse(mirrored.coverage.begin(), mirrored.coverage.end());
            makeFallback(1, std::move(ramp), 0.f);
            makeFallback(2, std::move(mirrored), 180.f);
            auto quarter = analyticQuarterGlowMask();
            for (int q = 0; q < 4; ++q) {
                StampMask rotated{side, side, std::vector<std::uint8_t>(side * side)};
                for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
                    int sx = x, sy = y;
                    if (q == 1) { sx = y; sy = side - 1 - x; }
                    if (q == 2) { sx = side - 1 - x; sy = side - 1 - y; }
                    if (q == 3) { sx = side - 1 - y; sy = x; }
                    rotated.coverage[y * side + x] = quarter.coverage[sy * side + sx];
                }
                makeFallback(3 + q, std::move(rotated), q * 90.f);
            }
        }
    }
    bool fallbackUsed = false;
    for (auto const& stamp : best) fallbackUsed = fallbackUsed || stamp.analyticFallback;
    auto maskMean = [](StampMask const& m) {
        if (m.empty()) return 0.f;
        double sum = 0.0;
        for (auto a : m.coverage) sum += a / 255.0;
        return static_cast<float>(sum / m.coverage.size());
    };
    log::info(
        "[GifImport] Native soft shapes: round={} ({:.4f}, {:.0f}x{:.0f}, mean={:.3f}{}), "
        "vert={} ({:.4f}), quarter={} ({:.4f}, {:.0f}x{:.0f}, mean={:.3f}{}){}",
        best[0].objectId, errors[0], best[0].baseWidth, best[0].baseHeight, maskMean(best[0].mask),
        best[0].analyticFallback ? " fallback" : "",
        best[1].objectId, errors[1],
        best[3].objectId, errors[2], best[3].baseWidth, best[3].baseHeight, maskMean(best[3].mask),
        best[3].analyticFallback ? " fallback" : "",
        fallbackUsed ? " +repuesto" : "");
    // caches only when complete (natives + spare): unready gl/toolbox retries
    // on the next process, as before.
    bool complete = best.size() == 7;
    for (auto const& stamp : best) complete = complete && stamp.objectId > 0;
    if (complete) cached = library;
    return library;
}

bool stampLibraryReady() {
    return g_ready;
}

std::size_t buildStampLibrary() {
    if (g_ready) return stampVariants().size();
    auto* toolbox = ObjectToolbox::sharedState();
    if (!toolbox) return 0;

    std::vector<int> ids;
    ids.reserve(toolbox->m_allKeys.size());
    for (auto const& key : toolbox->m_allKeys) ids.push_back(key.first);

    std::vector<CatalogEntry> entries;
    for (std::size_t start = 0; start < ids.size(); start += kBatch) {
        // displayframe() returns a fresh sheet each call, owned by the pool, so
        // the batch draws in the same scope the objects came from.
        BatchPool const pool;
        std::vector<Pending> batch;
        std::vector<CCSpriteFrame*> frames;
        std::size_t const end = std::min(start + kBatch, ids.size());
        for (std::size_t index = start; index < end; ++index) {
            auto* object = GameObject::createWithKey(ids[index]);
            if (!usableObject(object)) continue;
            auto* frame = object->displayFrame();
            if (!frame) continue;
            batch.push_back({ids[index], object->getContentSize()});
            frames.push_back(frame);
        }
        if (!batch.empty()) drawBatch(batch, frames, entries);
    }

    g_ready = true;
    setStampCatalog(std::move(entries));
    auto const variants = stampVariants().size();
    log::info("[GifImport] Mold library: {} orientations", variants);
    return variants;
}

} // namespace paimon::gifimport
