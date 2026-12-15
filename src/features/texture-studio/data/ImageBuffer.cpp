#include "../../../utils/FilesystemPath.hpp"
#include "ImageBuffer.hpp"

#include "../../../utils/stb_image.h"
#include "../../../utils/stb_image_write.h"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <system_error>

using namespace geode::prelude;

namespace paimon::texture_studio {

namespace {

void stbiWriteToVector(void* context, void* data, int size) {
    auto* vec = static_cast<std::vector<std::uint8_t>*>(context);
    auto* bytes = static_cast<std::uint8_t*>(data);
    vec->insert(vec->end(), bytes, bytes + size);
}

}  // namespace

ImageBuffer::ImageBuffer(int width, int height) {
    reset(width, height);
}

ImageBuffer::ImageBuffer(int width, int height, std::uint8_t const* rgbaPixels) {
    reset(width, height);
    if (rgbaPixels && !empty()) {
        std::memcpy(m_pixels.data(), rgbaPixels, m_pixels.size());
    }
}

ImageBuffer::Pixel ImageBuffer::at(int x, int y) const {
    if (x < 0 || y < 0 || x >= m_width || y >= m_height) {
        return {0, 0, 0, 0};
    }
    auto* p = atRef(x, y);
    return {p[0], p[1], p[2], p[3]};
}

void ImageBuffer::setAt(int x, int y, Pixel p) {
    if (x < 0 || y < 0 || x >= m_width || y >= m_height) return;
    auto* dst = atRef(x, y);
    dst[0] = p.r;
    dst[1] = p.g;
    dst[2] = p.b;
    dst[3] = p.a;
}

void ImageBuffer::reset(int width, int height) {
    if (width <= 0 || height <= 0 ||
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) > kMaxPixelCount) {
        m_width = 0;
        m_height = 0;
        m_pixels.clear();
        return;
    }
    m_pixels.assign(static_cast<std::size_t>(width) * height * kBytesPerPixel, 0);
    m_width = width;
    m_height = height;
}

void ImageBuffer::clear(Pixel color) {
    if (empty()) return;
    if (color.r == 0 && color.g == 0 && color.b == 0 && color.a == 0) {
        std::memset(m_pixels.data(), 0, m_pixels.size());
        return;
    }
    std::uint8_t const packed[] = {color.r, color.g, color.b, color.a};
    auto* dst = m_pixels.data();
    auto count = pixelCount();
    for (std::size_t i = 0; i < count; ++i) {
        std::memcpy(dst + i * kBytesPerPixel, packed, sizeof(packed));
    }
}

ImageBuffer ImageBuffer::subRect(int x, int y, int w, int h) const {
    ImageBuffer out(w, h);
    if (out.empty() || empty()) return out;

    int srcX0 = static_cast<int>(std::clamp<std::int64_t>(x, 0, m_width));
    int srcY0 = static_cast<int>(std::clamp<std::int64_t>(y, 0, m_height));
    int srcX1 = static_cast<int>(std::clamp<std::int64_t>(
        static_cast<std::int64_t>(x) + w, 0, m_width));
    int srcY1 = static_cast<int>(std::clamp<std::int64_t>(
        static_cast<std::int64_t>(y) + h, 0, m_height));
    if (srcX0 >= srcX1 || srcY0 >= srcY1) return out;

    int dstX0 = static_cast<int>(static_cast<std::int64_t>(srcX0) - x);
    int dstY0 = static_cast<int>(static_cast<std::int64_t>(srcY0) - y);

    int rowBytes = (srcX1 - srcX0) * static_cast<int>(kBytesPerPixel);
    for (int sy = srcY0; sy < srcY1; ++sy) {
        auto* dst = out.atRef(dstX0, dstY0 + (sy - srcY0));
        auto* src = atRef(srcX0, sy);
        std::memcpy(dst, src, static_cast<std::size_t>(rowBytes));
    }
    return out;
}

void ImageBuffer::blitOverwrite(int dstX, int dstY, ImageBuffer const& src) {
    if (src.empty() || empty()) return;
    if (&src == this) {
        auto copy = src;
        blitOverwrite(dstX, dstY, copy);
        return;
    }

    int srcX0 = static_cast<int>(std::clamp<std::int64_t>(-static_cast<std::int64_t>(dstX), 0, src.width()));
    int srcY0 = static_cast<int>(std::clamp<std::int64_t>(-static_cast<std::int64_t>(dstY), 0, src.height()));
    int srcX1 = static_cast<int>(std::clamp<std::int64_t>(
        static_cast<std::int64_t>(m_width) - dstX, 0, src.width()));
    int srcY1 = static_cast<int>(std::clamp<std::int64_t>(
        static_cast<std::int64_t>(m_height) - dstY, 0, src.height()));
    if (srcX0 >= srcX1 || srcY0 >= srcY1) return;

    dstX += srcX0;
    dstY += srcY0;
    int rowBytes = (srcX1 - srcX0) * static_cast<int>(kBytesPerPixel);
    for (int sy = srcY0; sy < srcY1; ++sy) {
        auto* dst = atRef(dstX, dstY + (sy - srcY0));
        auto const* srcRow = src.atRef(srcX0, sy);
        std::memcpy(dst, srcRow, static_cast<std::size_t>(rowBytes));
    }
}

void ImageBuffer::rotateCCW90() {
    if (empty()) return;
    ImageBuffer rotated(m_height, m_width);
    for (int y = 0; y < m_height; ++y) {
        for (int x = 0; x < m_width; ++x) {
            std::memcpy(rotated.atRef(y, m_width - 1 - x), atRef(x, y), kBytesPerPixel);
        }
    }
    *this = std::move(rotated);
}

void ImageBuffer::rotateCW90() {
    if (empty()) return;
    ImageBuffer rotated(m_height, m_width);
    for (int y = 0; y < m_height; ++y) {
        for (int x = 0; x < m_width; ++x) {
            std::memcpy(rotated.atRef(m_height - 1 - y, x), atRef(x, y), kBytesPerPixel);
        }
    }
    *this = std::move(rotated);
}

ImageBuffer ImageBuffer::resizedBilinear(int width, int height) const {
    if (empty() || width <= 0 || height <= 0) return ImageBuffer();
    if (width == m_width && height == m_height) return *this;

    ImageBuffer out(width, height);
    if (out.empty()) return out;
    float scaleX = static_cast<float>(m_width) / static_cast<float>(width);
    float scaleY = static_cast<float>(m_height) / static_cast<float>(height);
    for (int y = 0; y < height; ++y) {
        float sourceY = std::clamp((static_cast<float>(y) + 0.5f) * scaleY - 0.5f,
                                   0.f, static_cast<float>(m_height - 1));
        int y0 = std::clamp(static_cast<int>(std::floor(sourceY)), 0, m_height - 1);
        int y1 = std::min(y0 + 1, m_height - 1);
        float fy = std::clamp(sourceY - std::floor(sourceY), 0.f, 1.f);
        for (int x = 0; x < width; ++x) {
            float sourceX = std::clamp((static_cast<float>(x) + 0.5f) * scaleX - 0.5f,
                                       0.f, static_cast<float>(m_width - 1));
            int x0 = std::clamp(static_cast<int>(std::floor(sourceX)), 0, m_width - 1);
            int x1 = std::min(x0 + 1, m_width - 1);
            float fx = std::clamp(sourceX - std::floor(sourceX), 0.f, 1.f);

            auto const* p00 = atRef(x0, y0);
            auto const* p10 = atRef(x1, y0);
            auto const* p01 = atRef(x0, y1);
            auto const* p11 = atRef(x1, y1);
            auto* dst = out.atRef(x, y);
            for (int channel = 0; channel < 4; ++channel) {
                float top = p00[channel] + (p10[channel] - p00[channel]) * fx;
                float bottom = p01[channel] + (p11[channel] - p01[channel]) * fx;
                dst[channel] = static_cast<std::uint8_t>(std::clamp(
                    static_cast<int>(std::lround(top + (bottom - top) * fy)), 0, 255));
            }
        }
    }
    return out;
}

geode::Result<ImageBuffer> ImageBuffer::loadFromFile(std::filesystem::path const& path) {
    std::error_code sizeEc;
    auto fileSize = std::filesystem::file_size(path, sizeEc);
    if (sizeEc || fileSize > kMaxEncodedBytes) {
        return Err("ImageBuffer::loadFromFile: invalid file size");
    }
    auto bytes = geode::utils::file::readBinary(paimon::paths::toSdkPath(path));
    if (!bytes) {
        return Err("ImageBuffer::loadFromFile: cannot read {}: {}",
            paimon::paths::toUtf8(path), bytes.unwrapErr());
    }
    if (bytes.unwrap().size() > kMaxEncodedBytes) {
        return Err("ImageBuffer::loadFromFile: invalid file size");
    }
    return loadFromMemory(std::span<std::uint8_t const>(
        bytes.unwrap().data(), bytes.unwrap().size()));
}

geode::Result<ImageBuffer> ImageBuffer::loadFromMemory(std::span<std::uint8_t const> bytes) {
    if (bytes.empty()) return Err("ImageBuffer::loadFromMemory: empty input");
    if (bytes.size() > kMaxEncodedBytes || bytes.size() > std::numeric_limits<int>::max()) {
        return Err("ImageBuffer::loadFromMemory: input too large");
    }

    int w = 0, h = 0, channels = 0;
    if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels) ||
        w <= 0 || h <= 0 ||
        static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) > kMaxPixelCount) {
        return Err("ImageBuffer::loadFromMemory: invalid dimensions {}x{}", w, h);
    }
    auto* px = stbi_load_from_memory(
        bytes.data(),
        static_cast<int>(bytes.size()),
        &w, &h, &channels, 4);

    if (!px) {
        return Err("ImageBuffer::loadFromMemory: stbi_load failed: {}",
            stbi_failure_reason() ? stbi_failure_reason() : "unknown");
    }
    if (w <= 0 || h <= 0 ||
        static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) > kMaxPixelCount) {
        stbi_image_free(px);
        return Err("ImageBuffer::loadFromMemory: invalid dimensions {}x{}", w, h);
    }

    ImageBuffer out(w, h, px);
    stbi_image_free(px);
    return Ok(std::move(out));
}

geode::Result<> ImageBuffer::saveToPng(std::filesystem::path const& path) const {
    auto encoded = encodeAsPng();
    if (!encoded) return Err(encoded.unwrapErr());

    auto res = geode::utils::file::writeBinary(paimon::paths::toSdkPath(path), encoded.unwrap());
    if (!res) {
        return Err("ImageBuffer::saveToPng: write failed: {}", res.unwrapErr());
    }
    return Ok();
}

geode::Result<std::vector<std::uint8_t>> ImageBuffer::encodeAsPng() const {
    if (empty()) return Err("ImageBuffer::encodeAsPng: empty image");

    std::vector<std::uint8_t> out;
    out.reserve(pixelCount());

    int ok = stbi_write_png_to_func(
        &stbiWriteToVector, &out,
        m_width, m_height, 4,
        m_pixels.data(),
        static_cast<int>(stride()));
    if (!ok) return Err("ImageBuffer::encodeAsPng: stbi_write_png_to_func failed");
    return Ok(std::move(out));
}

}  // namespace paimon::texture_studio
