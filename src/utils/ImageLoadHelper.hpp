#pragma once
#include "FilesystemPath.hpp"

#include <Geode/Geode.hpp>
#include <Geode/utils/string.hpp>
#include "FormatDetect.hpp"
#include <filesystem>
#include <fstream>
#include <vector>
#include <memory>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <new>
#include "ImageConverter.hpp"
#include "LocalAssetStore.hpp"
#include "BoundedFileRead.hpp"
#if defined(PAIMON_HAS_LIBWEBP)
#include "WebPDecoder.hpp"
#endif

// stb_image handles formats outside ccimage's usual png/jpeg path.
#include "stb_image.h"

using cocos2d::CCTexture2D;
using cocos2d::CCSize;
using cocos2d::CCImage;
using cocos2d::ccTexParams;
using cocos2d::kCCTexture2DPixelFormat_RGBA8888;

namespace ImageLoadHelper {

    // main thread only: the snapshot reads gl state.
    inline bool saveTextureToPng(CCTexture2D* texture, std::filesystem::path const& path) {
        if (!texture || texture->getPixelsWide() <= 0 || texture->getPixelsHigh() <= 0) return false;
        std::error_code ec;
        if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return false;
        auto* sprite = cocos2d::CCSprite::createWithTexture(texture);
        if (!sprite) return false;
        sprite->setAnchorPoint({0.f, 0.f});
        sprite->setPosition({0.f, 0.f});
        float const sf = std::max(1.f, cocos2d::CCDirector::sharedDirector()->getContentScaleFactor());
        GLint maxTex = 2048;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
#if defined(GEODE_IS_MOBILE)
        int const maxAllowedPx = std::max(256, std::min<int>(maxTex, 2048));
#else
        int const maxAllowedPx = std::max(256, std::min<int>(maxTex, 4096));
#endif
        int pxW = std::max(1, static_cast<int>(texture->getPixelsWide()));
        int pxH = std::max(1, static_cast<int>(texture->getPixelsHigh()));
        int const maxDim = std::max(pxW, pxH);
        if (maxDim > maxAllowedPx) {
            float const down = static_cast<float>(maxAllowedPx) / static_cast<float>(maxDim);
            pxW = std::max(1, static_cast<int>(std::round(pxW * down)));
            pxH = std::max(1, static_cast<int>(std::round(pxH * down)));
        }
        int const ptW = std::max(1, static_cast<int>(std::round(static_cast<float>(pxW) / sf)));
        int const ptH = std::max(1, static_cast<int>(std::round(static_cast<float>(pxH) / sf)));
        auto const texSz = sprite->getContentSize();
        if (texSz.width > 0.f && texSz.height > 0.f) {
            sprite->setScaleX(static_cast<float>(ptW) / texSz.width);
            sprite->setScaleY(static_cast<float>(ptH) / texSz.height);
        }
        auto* target = cocos2d::CCRenderTexture::create(ptW, ptH);
        if (!target) return false;
        target->beginWithClear(0.f, 0.f, 0.f, 0.f);
        sprite->visit();
        target->end();
        auto* image = target->newCCImage(false);
        if (!image) return false;
        auto const filename = paimon::paths::toUtf8(path);
        bool const saved = image->saveToFile(filename.c_str(), false);
        image->release();
        return saved && std::filesystem::exists(path, ec) && !ec;
    }

    struct LoadedImage {
        CCTexture2D* texture = nullptr;     // retained; caller releases.
        std::shared_ptr<uint8_t> buffer;    // rgba data.
        int width = 0;
        int height = 0;
        bool success = false;
        std::string error;
    };

    // reject dimensions above 4096² (64 mb rgba).
    static constexpr int kMaxImageDim = 4096;

    inline uintmax_t fileSizeLimitBytes(uintmax_t maxSizeMB) {
        constexpr uintmax_t megabyte = 1024ull * 1024ull;
        constexpr auto maxBytes = std::numeric_limits<uintmax_t>::max();
        return maxSizeMB == 0 || maxSizeMB > maxBytes / megabyte
            ? maxBytes
            : maxSizeMB * megabyte;
    }

    inline std::vector<uint8_t> readBinaryFile(std::filesystem::path const& path, size_t maxSizeMB = 10) {
        return paimon::file::readBytes(path, fileSizeLimitBytes(maxSizeMB));
    }

    // maxDim lets large-format caches (blur tiles, generated previews) use
    // their own bound; the default keeps the 4096 cap.
    inline LoadedImage createFromRGBA(uint8_t const* rgba, int w, int h, bool copyBuffer = true, int maxDim = kMaxImageDim) {
        LoadedImage result;

        if (!rgba || w <= 0 || h <= 0 || maxDim <= 0 || w > maxDim || h > maxDim) {
            result.error = "invalid_dimensions";
            return result;
        }

        size_t rgbaSize = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;

        auto tex = geode::Ref<CCTexture2D>::adopt(new (std::nothrow) CCTexture2D());
        if (!tex) {
            geode::log::error("[ImageLoadHelper] bad_alloc creating {}x{} texture ({} bytes)", w, h, rgbaSize);
            result.error = "out_of_memory";
            return result;
        }

        if (!tex->initWithData(rgba, kCCTexture2DPixelFormat_RGBA8888, w, h, CCSize(w, h))) {
            result.error = "texture_error";
            return result;
        }

        ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
        tex->setTexParameters(&params);

        if (copyBuffer) {
            auto* rawBuffer = new (std::nothrow) uint8_t[rgbaSize];
            if (!rawBuffer) {
                geode::log::error("[ImageLoadHelper] bad_alloc creating {}x{} texture buffer ({} bytes)", w, h, rgbaSize);
                result.error = "out_of_memory";
                return result;
            }

            auto buffer = std::shared_ptr<uint8_t>(rawBuffer, std::default_delete<uint8_t[]>());
            memcpy(buffer.get(), rgba, rgbaSize);
            result.buffer = buffer;
        }

        result.texture = tex.take();
        result.width = w;
        result.height = h;
        result.success = true;
        return result;
    }

    enum class StbDecodeError { None, UnsupportedFormat, InvalidDimensions, DecodeFailed };

    // Only allow PNG/JPEG/GIF/BMP into stb_image for untrusted/network bytes so
    // exotic stb decoders (TGA/PSD/HDR/PIC/PNM) are not exposed to remote inputs.
    inline bool isSafeStbMagic(uint8_t const* data, size_t size) {
        auto const fmt = paimon::format::detect(data, size);
        return fmt == paimon::format::ImageFormat::PNG ||
               fmt == paimon::format::ImageFormat::JPEG ||
               fmt == paimon::format::ImageFormat::GIF ||
               fmt == paimon::format::ImageFormat::BMP;
    }

    // cpu-only stb decode to rgba32: no gl calls, safe off the main thread.
    // validated against kMaxImageDim before and after decode.
    // defaults to remote-safe magic allowlist (PNG/JPEG/GIF/BMP + WebP).
    inline std::unique_ptr<unsigned char, decltype(&stbi_image_free)> decodeRGBAFromMemory(
        uint8_t const* fileData, size_t fileSize, int& outW, int& outH,
        StbDecodeError* outError = nullptr, bool allowExoticFormats = false) {
        auto fail = [outError](StbDecodeError error) {
            if (outError) *outError = error;
            return std::unique_ptr<unsigned char, decltype(&stbi_image_free)>(nullptr, &stbi_image_free);
        };
        outW = 0;
        outH = 0;
        if (outError) *outError = StbDecodeError::None;
        if (!fileData || fileSize == 0 || fileSize > static_cast<size_t>(std::numeric_limits<int>::max())) {
            return fail(StbDecodeError::UnsupportedFormat);
        }

        int const dataSize = static_cast<int>(fileSize);
        int channels = 0;
#if defined(PAIMON_HAS_LIBWEBP)
        if (WebPDecoder::isWebP(fileData, fileSize)) {
            bool animated = false;
            if (!WebPDecoder::getDimensions(fileData, fileSize, outW, outH, animated)) {
                return fail(StbDecodeError::UnsupportedFormat);
            }
            if (outW <= 0 || outH <= 0 || outW > kMaxImageDim || outH > kMaxImageDim) {
                return fail(StbDecodeError::InvalidDimensions);
            }
            auto decoded = WebPDecoder::decode(fileData, fileSize, 1, kMaxImageDim);
            if (decoded.frames.empty() || decoded.frames.front().pixels.empty()) {
                return fail(StbDecodeError::DecodeFailed);
            }
            auto const& px = decoded.frames.front().pixels;
            auto* raw = static_cast<unsigned char*>(std::malloc(px.size()));
            if (!raw) return fail(StbDecodeError::DecodeFailed);
            std::memcpy(raw, px.data(), px.size());
            outW = decoded.width;
            outH = decoded.height;
            return std::unique_ptr<unsigned char, decltype(&stbi_image_free)>(raw, &stbi_image_free);
        }
#endif
        if (!allowExoticFormats && !isSafeStbMagic(fileData, fileSize)) {
            return fail(StbDecodeError::UnsupportedFormat);
        }
        if (!stbi_info_from_memory(fileData, dataSize, &outW, &outH, &channels)) {
            return fail(StbDecodeError::UnsupportedFormat);
        }
        if (outW <= 0 || outH <= 0 || outW > kMaxImageDim || outH > kMaxImageDim) {
            return fail(StbDecodeError::InvalidDimensions);
        }

        std::unique_ptr<unsigned char, decltype(&stbi_image_free)> data(
            stbi_load_from_memory(fileData, dataSize, &outW, &outH, &channels, 4), stbi_image_free);
        if (!data) return fail(StbDecodeError::DecodeFailed);
        if (outW <= 0 || outH <= 0 || outW > kMaxImageDim || outH > kMaxImageDim) {
            return fail(StbDecodeError::InvalidDimensions);
        }
        return data;
    }

    inline LoadedImage loadWithSTBFromMemory(
        uint8_t const* fileData, size_t fileSize, bool copyBuffer = true, bool allowExoticFormats = false) {
        LoadedImage result;

        if (!fileData || fileSize == 0 || fileSize > static_cast<size_t>(std::numeric_limits<int>::max())) {
            result.error = "invalid_image_data";
            return result;
        }

        int w = 0, h = 0;
        StbDecodeError decodeError = StbDecodeError::None;
        auto data = decodeRGBAFromMemory(fileData, fileSize, w, h, &decodeError, allowExoticFormats);
        if (!data) {
            result.error = decodeError == StbDecodeError::UnsupportedFormat ? "unsupported_image_format"
                : decodeError == StbDecodeError::InvalidDimensions ? "invalid_dimensions"
                : "image_open_error";
            return result;
        }

        result = createFromRGBA(data.get(), w, h, copyBuffer);

        if (!result.success) {
            result.error = "texture_error";
        }
        return result;
    }

    inline LoadedImage loadWithSTB(std::filesystem::path const& path) {
        LoadedImage result;

        auto fileData = readBinaryFile(path, 64);
        if (fileData.empty()) {
            result.error = "image_open_error";
            return result;
        }

        return loadWithSTBFromMemory(fileData.data(), fileData.size(), /*copyBuffer=*/true, /*allowExoticFormats=*/true);
    }

    // decode a static image, stb_image first, then ccimage.
    // maxsizemb=0 disables the file-size limit.
    inline LoadedImage loadStaticImage(std::filesystem::path const& path, size_t maxSizeMB = 10, bool copyBuffer = true) {
        LoadedImage result;

        if (maxSizeMB > 0) {
            std::error_code ec;
            auto fileSize = std::filesystem::file_size(path, ec);
            if (ec) {
                result.error = "image_open_error";
                return result;
            }
            if (fileSize > fileSizeLimitBytes(maxSizeMB)) {
                result.error = fmt::format("Image too large (max {}MB)", maxSizeMB);
                return result;
            }
        }

        auto fileData = readBinaryFile(path, maxSizeMB);
        if (fileData.empty() || fileData.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            result.error = "image_open_error";
            return result;
        }
        {
            int headerW = 0, headerH = 0;
            if (paimon::format::probeImageDimensions(fileData.data(), fileData.size(), headerW, headerH) &&
                (headerW <= 0 || headerH <= 0 || headerW > kMaxImageDim || headerH > kMaxImageDim)) {
                result.error = "invalid_dimensions";
                return result;
            }
        }

        {
            auto stbResult = loadWithSTBFromMemory(fileData.data(), fileData.size(), copyBuffer, /*allowExoticFormats=*/true);
            if (stbResult.success) return stbResult;
            if (stbResult.error == "invalid_image_data" || stbResult.error == "invalid_dimensions") return stbResult;
        }

        {
            CCImage img;
            if (img.initWithImageData(fileData.data(), static_cast<int>(fileData.size()))) {
                int w = img.getWidth();
                int h = img.getHeight();
                auto raw = img.getData();
                if (raw && w > 0 && h > 0 && w <= kMaxImageDim && h <= kMaxImageDim && img.getBitsPerComponent() == 8) {
                    int bpp = img.hasAlpha() ? 4 : 3;

                    size_t rgbaSize = static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
                    std::vector<uint8_t> rgba(rgbaSize);
                    unsigned char const* src = reinterpret_cast<unsigned char const*>(raw);

                    if (bpp == 4) {
                        memcpy(rgba.data(), src, rgbaSize);
                    } else {
                        ImageConverter::rgbToRgbaFast(src, rgba.data(), static_cast<size_t>(w) * h);
                    }

                    return createFromRGBA(rgba.data(), w, h, copyBuffer);
                }
            }
        }

        result.error = "image_open_error";
        return result;
    }

    // detect gif/apng from the first 64 bytes, then fall back to .gif.
    inline bool isGIF(std::filesystem::path const& path) {
        {
            std::ifstream file(path, std::ios::binary);
            if (file) {
                char buf[64];
                file.read(buf, sizeof(buf));
                auto n = static_cast<size_t>(file.gcount());
                if (n >= 6) {
                    if (paimon::format::isGif(reinterpret_cast<uint8_t const*>(buf), n)) return true;
                }
            }
        }
        std::string ext = paimon::paths::toUtf8(path.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return ext == ".gif";
    }

    inline bool isAnimatedImage(std::filesystem::path const& path) {
        return isGIF(path);
    }

    inline cocos2d::CCSprite* loadAnimatedOrStatic(
        std::filesystem::path const& path,
        size_t maxSizeMB,
        std::function<cocos2d::CCSprite*(std::string const&)> const& createAnimated
    ) {
        if (isAnimatedImage(path)) {
            auto pathStr = paimon::paths::toUtf8(path);
            auto* anim = createAnimated(pathStr);
            if (anim) return anim;
        }

        auto img = loadStaticImage(path, maxSizeMB);
        if (img.success && img.texture) {
            auto spr = cocos2d::CCSprite::createWithTexture(img.texture);
            img.texture->release(); // sprite retains it
            return spr;
        }
        return nullptr;
    }

    inline LoadedImage loadStaticImage(std::string_view pathStr, size_t maxSizeMB = 10, bool copyBuffer = true) {
        return loadStaticImage(paimon::assets::pathFromUtf8(pathStr), maxSizeMB, copyBuffer);
    }
    inline LoadedImage loadStaticImage(std::string const& pathStr, size_t maxSizeMB = 10, bool copyBuffer = true) {
        return loadStaticImage(paimon::assets::pathFromUtf8(pathStr), maxSizeMB, copyBuffer);
    }
    inline LoadedImage loadStaticImage(char const* pathStr, size_t maxSizeMB = 10, bool copyBuffer = true) {
        return loadStaticImage(paimon::assets::pathFromUtf8(pathStr), maxSizeMB, copyBuffer);
    }

    inline std::vector<uint8_t> readBinaryFile(std::string_view pathStr, size_t maxSizeMB = 10) {
        return readBinaryFile(paimon::assets::pathFromUtf8(pathStr), maxSizeMB);
    }
    inline std::vector<uint8_t> readBinaryFile(std::string const& pathStr, size_t maxSizeMB = 10) {
        return readBinaryFile(paimon::assets::pathFromUtf8(pathStr), maxSizeMB);
    }
    inline std::vector<uint8_t> readBinaryFile(char const* pathStr, size_t maxSizeMB = 10) {
        return readBinaryFile(paimon::assets::pathFromUtf8(pathStr), maxSizeMB);
    }

    inline bool isGIF(std::string_view pathStr) {
        return isGIF(paimon::assets::pathFromUtf8(pathStr));
    }
    inline bool isGIF(std::string const& pathStr) {
        return isGIF(paimon::assets::pathFromUtf8(pathStr));
    }
    inline bool isGIF(char const* pathStr) {
        return isGIF(paimon::assets::pathFromUtf8(pathStr));
    }

    inline bool isAnimatedImage(std::string_view pathStr) {
        return isAnimatedImage(paimon::assets::pathFromUtf8(pathStr));
    }
    inline bool isAnimatedImage(std::string const& pathStr) {
        return isAnimatedImage(paimon::assets::pathFromUtf8(pathStr));
    }
    inline bool isAnimatedImage(char const* pathStr) {
        return isAnimatedImage(paimon::assets::pathFromUtf8(pathStr));
    }

    inline cocos2d::CCSprite* loadAnimatedOrStatic(
        std::string_view pathStr,
        size_t maxSizeMB,
        std::function<cocos2d::CCSprite*(std::string const&)> const& createAnimated
    ) {
        return loadAnimatedOrStatic(paimon::assets::pathFromUtf8(pathStr), maxSizeMB, createAnimated);
    }
    inline cocos2d::CCSprite* loadAnimatedOrStatic(
        std::string const& pathStr,
        size_t maxSizeMB,
        std::function<cocos2d::CCSprite*(std::string const&)> const& createAnimated
    ) {
        return loadAnimatedOrStatic(paimon::assets::pathFromUtf8(pathStr), maxSizeMB, createAnimated);
    }
    inline cocos2d::CCSprite* loadAnimatedOrStatic(
        char const* pathStr,
        size_t maxSizeMB,
        std::function<cocos2d::CCSprite*(std::string const&)> const& createAnimated
    ) {
        return loadAnimatedOrStatic(paimon::assets::pathFromUtf8(pathStr), maxSizeMB, createAnimated);
    }

    // cpu bilinear fallback for cache downsampling when gpu rendering is unavailable.
    struct DownsampleResult {
        std::vector<uint8_t> pixels;
        int width = 0;
        int height = 0;
    };

    inline DownsampleResult downsampleForCache(
        uint8_t const* pixels, int width, int height, int maxDim
    ) {
        DownsampleResult result;
        if (!pixels || width <= 0 || height <= 0 || maxDim <= 0) return result;
        if (width <= maxDim && height <= maxDim) {
            result.width = width;
            result.height = height;
            result.pixels.assign(pixels, pixels + static_cast<size_t>(width) * height * 4);
            return result;
        }

        float scale = static_cast<float>(maxDim) / std::max(width, height);
        int newW = std::max(1, static_cast<int>(width * scale));
        int newH = std::max(1, static_cast<int>(height * scale));
        newW = (newW / 2) * 2;
        newH = (newH / 2) * 2;
        if (newW < 2) newW = 2;
        if (newH < 2) newH = 2;

        size_t outSize = static_cast<size_t>(newW) * newH * 4;
        result.pixels.resize(outSize);
        result.width = newW;
        result.height = newH;

        float xRatio = static_cast<float>(width) / newW;
        float yRatio = static_cast<float>(height) / newH;

        for (int y = 0; y < newH; ++y) {
            float srcY = y * yRatio;
            int y0 = std::min(static_cast<int>(srcY), height - 1);
            int y1 = std::min(y0 + 1, height - 1);
            float fy = srcY - y0;

            for (int x = 0; x < newW; ++x) {
                float srcX = x * xRatio;
                int x0 = std::min(static_cast<int>(srcX), width - 1);
                int x1 = std::min(x0 + 1, width - 1);
                float fx = srcX - x0;

                auto sample = [&](int sx, int sy) -> uint8_t const* {
                    return pixels + (static_cast<size_t>(sy) * width + sx) * 4;
                };

                uint8_t const* p00 = sample(x0, y0);
                uint8_t const* p10 = sample(x1, y0);
                uint8_t const* p01 = sample(x0, y1);
                uint8_t const* p11 = sample(x1, y1);

                size_t outIdx = (static_cast<size_t>(y) * newW + x) * 4;
                for (int c = 0; c < 4; ++c) {
                    float top = p00[c] * (1.f - fx) + p10[c] * fx;
                    float bot = p01[c] * (1.f - fx) + p11[c] * fx;
                    result.pixels[outIdx + c] = static_cast<uint8_t>(top * (1.f - fy) + bot * fy + 0.5f);
                }
            }
        }

        return result;
    }
}
