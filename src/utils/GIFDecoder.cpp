#include "GIFDecoder.hpp"
#include <Geode/loader/Log.hpp>
#include <cstring>
#include <algorithm>
#include <utility>

using namespace geode::prelude;

bool GIFDecoder::isGIF(uint8_t const* data, size_t size) {
    if (!data || size < 6) return false;
    return (memcmp(data, "GIF87a", 6) == 0 || memcmp(data, "GIF89a", 6) == 0);
}

bool GIFDecoder::getDimensions(uint8_t const* data, size_t size, int& width, int& height) {
    if (!isGIF(data, size)) return false;
    uint8_t const* ptr = data;
    uint8_t const* end = data + size;
    return parseHeader(ptr, end, width, height);
}

GIFDecoder::GIFData GIFDecoder::decode(uint8_t const* data, size_t size, int maxFrames) {
    GIFData result{};
    result.isAnimated = false;

    if (!isGIF(data, size)) {
        log::error("[GIFDecoder] Not a valid GIF");
        return result;
    }

    uint8_t const* ptr = data;
    uint8_t const* end = data + size;

    if (!parseHeader(ptr, end, result.width, result.height)) {
        log::error("[GIFDecoder] Failed to parse header");
        return result;
    }

    // cap the canvas to bound decoder memory.
#if defined(GEODE_IS_MOBILE)
    constexpr int kMaxDimension = 2048;
#else
    constexpr int kMaxDimension = 4096;
#endif
    if (result.width <= 0 || result.height <= 0 ||
        result.width > kMaxDimension || result.height > kMaxDimension) {
        log::error("[GIFDecoder] Dimensions out of range: {}x{} (max {}x{})",
                   result.width, result.height, kMaxDimension, kMaxDimension);
        return result;
    }

    if (ptr >= end) return result;
    uint8_t flags = *ptr++;
    bool hasGlobalColorTable = (flags & 0x80) != 0;
    int globalColorTableSize = 1 << ((flags & 0x07) + 1);

    if (ptr + 2 > end) return result;
    ptr += 2;

    std::vector<uint8_t> globalPalette;
    if (hasGlobalColorTable) {
        if (!parseColorTable(ptr, end, globalPalette, globalColorTableSize)) {
            log::error("[GIFDecoder] Failed to parse global color table");
            return result;
        }
    }

    int frameCount = 0;
    size_t decodedBytes = 0;
#if defined(GEODE_IS_MOBILE)
    constexpr size_t kMaxDecodedBytes = 64ull * 1024ull * 1024ull;
    constexpr int kMaxGifFrames = 120;
#else
    constexpr size_t kMaxDecodedBytes = 256ull * 1024ull * 1024ull;
    constexpr int kMaxGifFrames = 500;
#endif
    int currentDelay = 100; // ms
    int transparentIndex = -1;
    bool hasTransparency = false;
    int disposalMethod = 0; // 0 none, 1 keep, 2 clear, 3 restore previous

    std::vector<uint8_t> canvas(static_cast<size_t>(result.width) * static_cast<size_t>(result.height) * 4u, 0);
    std::vector<uint8_t> backupCanvas = canvas;

    int prevDisposal = 0;
    RawFrame prevRawFrame = {std::vector<uint8_t>(), 0, 0, 0, 0};

    int const frameLimit = (maxFrames > 0) ? std::min(maxFrames, kMaxGifFrames) : kMaxGifFrames;
    while (ptr < end && frameCount < frameLimit) {
        if (*ptr == 0x21) {
            ptr++;
            if (ptr >= end) break;
            uint8_t label = *ptr++;

            if (label == 0xF9) {
                if (ptr + 1 >= end) break;
                uint8_t blockSize = *ptr++;
                if (blockSize == 4 && ptr + 4 <= end) {
                    uint8_t packed = *ptr++;
                    uint16_t delay = ptr[0] | (ptr[1] << 8);
                    uint8_t transIdx = ptr[2];
                    ptr += 3;

                    currentDelay = (delay == 0) ? 100 : delay * 10; // 10 ms units
                    hasTransparency = (packed & 1) != 0;
                    transparentIndex = transIdx;
                    disposalMethod = (packed >> 2) & 0x07;
                } else {
                    if (ptr + blockSize > end) break;
                    ptr += blockSize;
                }
                if (ptr < end && *ptr == 0) ptr++;
            } else {
                while (ptr < end) {
                    uint8_t blockSize = *ptr++;
                    if (blockSize == 0) break;
                    if (ptr + blockSize > end) break;
                    ptr += blockSize;
                }
            }
        } else if (*ptr == 0x2C) {
            RawFrame rawFrame;
            if (parseFrame(ptr, end, rawFrame, globalPalette, transparentIndex, hasTransparency)) {
                // apply the previous frame's disposal.
                if (prevDisposal == 2) {
                    int x0 = std::max(0, prevRawFrame.left);
                    int y0 = std::max(0, prevRawFrame.top);
                    int x1 = std::min(result.width, prevRawFrame.left + prevRawFrame.width);
                    int y1 = std::min(result.height, prevRawFrame.top + prevRawFrame.height);
                    if (x1 > x0) {
                        size_t rowBytes = static_cast<size_t>(x1 - x0) * 4;
                        for (int cy = y0; cy < y1; ++cy) {
                            std::memset(&canvas[(static_cast<size_t>(cy) * result.width + x0) * 4], 0, rowBytes);
                        }
                    }
                } else if (prevDisposal == 3) {
                    canvas = backupCanvas;
                }

                // save the canvas when this frame requests disposal 3.
                if (disposalMethod == 3) {
                    backupCanvas = canvas;
                }

                if (!hasTransparency) {
                    // opaque frames copy rows without an alpha test.
                    int x0 = std::max(0, rawFrame.left);
                    int y0 = std::max(0, rawFrame.top);
                    int x1 = std::min(result.width, rawFrame.left + rawFrame.width);
                    int y1 = std::min(result.height, rawFrame.top + rawFrame.height);
                    if (x1 > x0) {
                        size_t rowBytes = static_cast<size_t>(x1 - x0) * 4;
                        for (int cy = y0; cy < y1; ++cy) {
                            size_t srcIdx = (static_cast<size_t>(cy - rawFrame.top) * rawFrame.width
                                             + (x0 - rawFrame.left)) * 4;
                            size_t dstIdx = (static_cast<size_t>(cy) * result.width + x0) * 4;
                            std::memcpy(&canvas[dstIdx], &rawFrame.pixels[srcIdx], rowBytes);
                        }
                    }
                } else {
                    for (int y = 0; y < rawFrame.height; y++) {
                        for (int x = 0; x < rawFrame.width; x++) {
                            int cy = rawFrame.top + y;
                            int cx = rawFrame.left + x;
                            if (cx >= 0 && cx < result.width && cy >= 0 && cy < result.height) {
                                int rawIdx = (y * rawFrame.width + x) * 4;
                                int canvasIdx = (cy * result.width + cx) * 4;

                                if (rawFrame.pixels[rawIdx + 3] > 0) {
                                    canvas[canvasIdx] = rawFrame.pixels[rawIdx];
                                    canvas[canvasIdx+1] = rawFrame.pixels[rawIdx+1];
                                    canvas[canvasIdx+2] = rawFrame.pixels[rawIdx+2];
                                    canvas[canvasIdx+3] = rawFrame.pixels[rawIdx+3];
                                }
                            }
                        }
                    }
                }

                Frame frame;
                frame.left = 0;
                frame.top = 0;
                frame.width = result.width;
                frame.height = result.height;
                frame.delayMs = currentDelay;

                if (canvas.size() > kMaxDecodedBytes - decodedBytes) {
                    log::error("[GIFDecoder] Decoded GIF exceeds memory budget");
                    break;
                }
                frame.pixels = canvas;
                decodedBytes += canvas.size();

                result.frames.push_back(std::move(frame));
                frameCount++;

                prevDisposal = disposalMethod;
                prevRawFrame = std::move(rawFrame);
                // a graphic control extension belongs only to the next image.
                currentDelay = 100;
                transparentIndex = -1;
                hasTransparency = false;
                disposalMethod = 0;

            } else {
                break;
            }
        } else if (*ptr == 0x3B) {
            break;
        } else {
            ptr++;
        }
    }

    result.isAnimated = result.frames.size() > 1;

    return result;
}

bool GIFDecoder::parseHeader(uint8_t const*& ptr, uint8_t const* end, int& width, int& height) {
    if (ptr + 13 > end) return false;

    ptr += 6;
    width = ptr[0] | (ptr[1] << 8);
    height = ptr[2] | (ptr[3] << 8);
    ptr += 4;

    return width > 0 && height > 0 && width <= 4096 && height <= 4096;
}

bool GIFDecoder::parseColorTable(uint8_t const*& ptr, uint8_t const* end, std::vector<uint8_t>& palette, int size) {
    if (ptr + size * 3 > end) return false;

    palette.resize(size * 3);
    memcpy(palette.data(), ptr, size * 3);
    ptr += size * 3;

    return true;
}

static bool lzwDecode(std::vector<uint8_t> const& compressed, std::vector<uint8_t>& output, int minCodeSize, int pixelCount) {
    int clearCode = 1 << minCodeSize;
    int eoiCode = clearCode + 1;
    int currentCodeSize = minCodeSize + 1;
    int codeMask = (1 << currentCodeSize) - 1;

    struct DictEntry {
        int prefix = -1;
        uint8_t suffix = 0;
        int length = 0;
    };
    std::vector<DictEntry> dictionary(4096);

    for (int i = 0; i < clearCode; ++i) {
        dictionary[i] = { -1, (uint8_t)i, 1 };
    }

    int dictSize = eoiCode + 1;
    int oldCode = -1;

    // read lzw codes from an lsb-first accumulator.
    uint32_t bitBuffer = 0;
    int bitCount = 0;
    size_t bytePos = 0;
    size_t const compressedSize = compressed.size();

    output.reserve(pixelCount);

    // reused across codes; avoids per-code allocations.
    std::vector<uint8_t> sequence;
    sequence.reserve(4096);

    while (output.size() < static_cast<size_t>(pixelCount)) {
        while (bitCount < currentCodeSize) {
            if (bytePos >= compressedSize) break;
            bitBuffer |= static_cast<uint32_t>(compressed[bytePos++]) << bitCount;
            bitCount += 8;
        }
        if (bitCount < currentCodeSize) break;

        int code = static_cast<int>(bitBuffer & codeMask);
        bitBuffer >>= currentCodeSize;
        bitCount -= currentCodeSize;

        if (code == clearCode) {
            currentCodeSize = minCodeSize + 1;
            codeMask = (1 << currentCodeSize) - 1;
            dictSize = eoiCode + 1;
            oldCode = -1;
            continue;
        }

        if (code == eoiCode) break;

        if (oldCode == -1) {
            if (code < dictSize) {
                output.push_back(dictionary[code].suffix);
                oldCode = code;
            }
            continue;
        }

        int inCode = code;
        sequence.clear();

        if (code >= dictSize) {
            if (code == dictSize) {
                int temp = oldCode;
                while (temp != -1) {
                    sequence.push_back(dictionary[temp].suffix);
                    temp = dictionary[temp].prefix;
                }
                std::reverse(sequence.begin(), sequence.end());
                if (sequence.empty()) return false;
                sequence.push_back(sequence[0]);
            } else {
                return false;
            }
        } else {
            int temp = code;
            while (temp != -1) {
                sequence.push_back(dictionary[temp].suffix);
                temp = dictionary[temp].prefix;
            }
            std::reverse(sequence.begin(), sequence.end());
        }

        if (sequence.empty()) return false;
        if (sequence.size() > static_cast<size_t>(pixelCount) - output.size()) return false;
        output.insert(output.end(), sequence.begin(), sequence.end());

        if (dictSize < 4096) {
            uint8_t firstChar = sequence[0];
            dictionary[dictSize] = { oldCode, firstChar, dictionary[oldCode].length + 1 };
            dictSize++;

            if (dictSize >= (1 << currentCodeSize) && currentCodeSize < 12) {
                currentCodeSize++;
                codeMask = (1 << currentCodeSize) - 1;
            }
        }

        oldCode = inCode;
    }

    return true;
}

bool GIFDecoder::parseFrame(uint8_t const*& ptr, uint8_t const* end, RawFrame& frame, std::vector<uint8_t> const& globalPalette, int transparentIndex, bool hasTransparency) {
    if (ptr + 10 > end) return false;

    ptr++;

    frame.left = ptr[0] | (ptr[1] << 8);
    frame.top = ptr[2] | (ptr[3] << 8);
    frame.width = ptr[4] | (ptr[5] << 8);
    frame.height = ptr[6] | (ptr[7] << 8);
    uint8_t flags = ptr[8];
    ptr += 9;

    // reject absurd frame sizes before allocating.
    constexpr int kMaxFrameDim = 4096;
    if (frame.width <= 0 || frame.height <= 0 ||
        frame.width > kMaxFrameDim || frame.height > kMaxFrameDim) {
        return false;
    }
    // also reject width*height*4 overflow.
    if (static_cast<int64_t>(frame.width) * frame.height >
        static_cast<int64_t>(kMaxFrameDim) * kMaxFrameDim) {
        return false;
    }

    bool hasLocalColorTable = (flags & 0x80) != 0;
    int localColorTableSize = hasLocalColorTable ? (1 << ((flags & 0x07) + 1)) : 0;
    bool interlaced = (flags & 0x40) != 0;

    std::vector<uint8_t> localPalette;
    if (hasLocalColorTable) {
        if (!parseColorTable(ptr, end, localPalette, localColorTableSize)) {
            return false;
        }
    }

    std::vector<uint8_t> const& palette = hasLocalColorTable ? localPalette : globalPalette;

    if (ptr >= end) return false;
    uint8_t lzwMinCodeSize = *ptr++;
    if (lzwMinCodeSize < 2 || lzwMinCodeSize > 11) return false;

    std::vector<uint8_t> compressedData;
    while (ptr < end) {
        uint8_t blockSize = *ptr++;
        if (blockSize == 0) break;
        if (ptr + blockSize > end) return false;
        compressedData.insert(compressedData.end(), ptr, ptr + blockSize);
        ptr += blockSize;
    }

    std::vector<uint8_t> indices;
    if (!lzwDecode(compressedData, indices, lzwMinCodeSize, frame.width * frame.height)) {
        log::error("[GIFDecoder] LZW decompression failed");
        return false;
    }

    frame.pixels.resize(frame.width * frame.height * 4);

    std::vector<uint8_t> deinterlacedStorage;
    const std::vector<uint8_t>* finalIndices = &indices;
    if (interlaced) {
        deinterlacedStorage.resize(frame.width * frame.height);
        int passOffsets[] = {0, 4, 2, 1};
        int passInc[] = {8, 8, 4, 2};

        int currentPass = 0;
        int currentY = 0;
        int currentX = 0;

        for (uint8_t idx : indices) {
            if (currentY >= frame.height) break;

            deinterlacedStorage[currentY * frame.width + currentX] = idx;

            currentX++;
            if (currentX == frame.width) {
                currentX = 0;
                currentY += passInc[currentPass];
                while (currentY >= frame.height && currentPass < 4) {
                    currentPass++;
                    if (currentPass < 4) {
                        currentY = passOffsets[currentPass];
                    }
                }
            }
        }
        finalIndices = &deinterlacedStorage;
    }

    for (int i = 0; i < frame.width * frame.height; i++) {
        if (i >= static_cast<int>(finalIndices->size())) break;

        uint8_t colorIndex = (*finalIndices)[i];

        if (hasTransparency && colorIndex == transparentIndex) {
            frame.pixels[i * 4 + 0] = 0;
            frame.pixels[i * 4 + 1] = 0;
            frame.pixels[i * 4 + 2] = 0;
            frame.pixels[i * 4 + 3] = 0;
        } else {
            if (colorIndex * 3 + 2 < palette.size()) {
                frame.pixels[i * 4 + 0] = palette[colorIndex * 3 + 0];
                frame.pixels[i * 4 + 1] = palette[colorIndex * 3 + 1];
                frame.pixels[i * 4 + 2] = palette[colorIndex * 3 + 2];
                frame.pixels[i * 4 + 3] = 255;
            } else {
                // out-of-range indices remain opaque black.
                frame.pixels[i * 4 + 0] = 0;
                frame.pixels[i * 4 + 1] = 0;
                frame.pixels[i * 4 + 2] = 0;
                frame.pixels[i * 4 + 3] = 255;
            }
        }
    }

    return true;
}
