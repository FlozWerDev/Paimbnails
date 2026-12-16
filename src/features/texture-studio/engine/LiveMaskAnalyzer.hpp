#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace paimon::texture_studio {

// Tone code stored in the live role mask. Keep the order in sync with
// toneForCode() in resources/shaders/live_slot.glsl.
enum class LiveTone : std::uint8_t {
    Primary = 0,  // GD green UI (main buttons, arrows)
    Secondary,    // cyan & gold UI
    Blue,         // blue / blue-gray UI
    Pink,         // pink and purple UI
    Red,          // red UI (delete, cancel)
    Surface,      // brown & warm dark UI (popups, lists, frames)
    Neutral,      // gray and white UI
    Background,   // scene backgrounds (painted without analysis)
    Count
};

// Vanilla color family of an HSV color (h in degrees, s/v in 0..1).
LiveTone liveToneFamily(float hueDeg, float sat, float val);

struct LiveMaskOptions {
    float softness = .35f;
    int clusterPrecision = 5;
    int edgeCleanup = 1;
    int alphaCutoff = 16;
};

// Frame slot in atlas pixels (rotated frames use their transposed slot).
struct LiveFrameRect {
    int x = 0, y = 0, w = 0, h = 0;
};

// True 8-bit RGBA8888 live role mask ready for direct GPU upload:
// R = body weight (0..255), G = detail weight (0..255), B = glow weight (0..255),
// A = LiveTone code * 17. Sub-rected and/or 2x downscaled masks carry UV
// scale/offset transform so the shader maps atlas texCoords accurately.
struct LiveMaskOutput {
    std::vector<std::uint8_t> rgba;
    int width = 0;
    int height = 0;
    int atlasWidth = 0;
    int atlasHeight = 0;
    float scaleX = 1.f;
    float scaleY = 1.f;
    float offsetX = 0.f;
    float offsetY = 0.f;
};

// Fast single-pass perceptual role mask analyzer for live UI painting.
class LiveMaskAnalyzer final {
public:
    // Analyzes one frame into an RGBA8888 mask buffer at (outOffX, outOffY).
    void analyzeFrame(std::uint8_t const* atlas, int atlasW, int atlasH,
                      LiveFrameRect rect, LiveMaskOptions const& options,
                      std::uint8_t* outRgba, int outW, int outH,
                      int outOffX, int outOffY, int downscaleShift);

    // Analyzes every rect on up to `threads` workers, producing a compact
    // RGBA8888 mask (with automatic 2x downscale on >=2048px atlases and tight
    // sub-rect crop with 1-texel zero border on sparse atlases).
    static bool buildMask(std::uint8_t const* atlas, int atlasW, int atlasH,
                          std::vector<LiveFrameRect> rects,
                          LiveMaskOptions const& options, unsigned threads,
                          std::function<bool()> const& cancelled,
                          LiveMaskOutput& out,
                          std::atomic<int>* framesDone = nullptr,
                          std::atomic<int>* framesTotal = nullptr);

private:
    std::vector<std::uint8_t> m_cls;
    std::vector<std::uint8_t> m_fam;
    std::vector<std::uint8_t> m_bodyW;
    std::vector<std::uint8_t> m_whiteW;
    std::vector<std::uint8_t> m_extReach;
    std::vector<std::uint8_t> m_darkDist;
    std::vector<std::uint8_t> m_toneMap;
    std::vector<std::uint8_t> m_edgeScratch;
    std::vector<int> m_queue;
    std::vector<int> m_glowSeeds;
};

}  // namespace paimon::texture_studio
