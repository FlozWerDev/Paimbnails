#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace paidraw::engine {

constexpr int kPixelW = 512;
constexpr int kPixelH = 384;
constexpr int kMaxFrames = 12;
constexpr int kLayerCount = 2;

enum class ToolKind : uint8_t {
    Pencil = 0,
    Brush,
    Marker,
    Spray,
    Eraser,
    Fill,
    Line,
    Rect,
    Circle,
    Eyedropper,
    Stamp,
};

enum class OpKind : uint8_t {
    Stroke = 0,
    Fill,
    Line,
    Rect,
    Circle,
    Stamp,
    Background,
};

enum class Symmetry : uint8_t {
    None = 0,
    MirrorX,
    MirrorY,
    Quad,
};

enum class Stamp : uint8_t {
    Cube = 0,
    Spike,
    Portal,
    Star,
    Heart,
    Arrow,
};

struct ColorRGB {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

struct Point2f {
    float x = 0.f;
    float y = 0.f;
};

struct RasterOp {
    uint64_t opId = 0;
    int64_t authorId = 0;
    int frame = 0;
    int layer = 0;
    OpKind kind = OpKind::Stroke;
    ToolKind tool = ToolKind::Pencil;
    Symmetry symmetry = Symmetry::None;
    Stamp stamp = Stamp::Cube;
    ColorRGB color{0, 0, 0};
    float size = 6.f;
    float opacity = 1.f;
    bool filled = false;
    uint32_t seed = 1;
    std::vector<Point2f> points;
};

struct DirtyRect {
    int minX = kPixelW;
    int minY = kPixelH;
    int maxX = -1;
    int maxY = -1;

    bool empty() const { return maxX < minX || maxY < minY; }
    void reset() {
        minX = kPixelW;
        minY = kPixelH;
        maxX = -1;
        maxY = -1;
    }
    void expand(int x0, int y0, int x1, int y1) {
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 >= kPixelW) x1 = kPixelW - 1;
        if (y1 >= kPixelH) y1 = kPixelH - 1;
        if (x0 > x1 || y0 > y1) return;
        if (x0 < minX) minX = x0;
        if (y0 < minY) minY = y0;
        if (x1 > maxX) maxX = x1;
        if (y1 > maxY) maxY = y1;
    }
};

class PaiDrawEngine {
public:
    PaiDrawEngine();

    void resetAll();
    void clearFrame(int frame);
    void setBackgroundColor(ColorRGB color);
    ColorRGB backgroundColor() const { return m_bgColor; }

    void setActiveFrame(int frame);
    int activeFrame() const { return m_activeFrame; }

    void setOnionSkin(bool enabled);
    bool onionSkin() const { return m_onionSkin; }

    void setLayerVisible(int layer, bool visible);
    bool layerVisible(int layer) const;

    // Applies an operation and records it in the op log.
    void applyOp(RasterOp const& op);
    // Replaces the entire op log (e.g., on room join / canvas reset).
    // Returns true when the op list actually changed.
    bool setOps(std::vector<RasterOp> const& ops);
    // Removes an op by ID and rebuilds the affected frame deterministically.
    bool removeOpById(uint64_t opId);
    // Batch removal: rebuilds each affected frame only once.
    bool removeOpsByIds(std::vector<uint64_t> const& opIds);

    // Local studio undo/redo helpers (operates on active frame).
    bool canUndo(int64_t authorId = 0) const;
    bool canRedo() const;
    uint64_t undoLast(int64_t authorId = 0);
    bool redoLast(RasterOp* outRestored = nullptr);

    std::vector<RasterOp> const& ops() const { return m_ops; }
    std::vector<RasterOp> opsForFrame(int frame) const;

    ColorRGB samplePixel(int x, int y) const;

    // Updates m_composite for any dirty pixels and returns the RGBA8888 buffer (row 0 = top).
    uint8_t const* compositeToRGBA();
    DirtyRect consumeDirtyRect();
    void markAllDirty();

private:
    struct FrameBuffers {
        std::array<std::vector<uint8_t>, kLayerCount> layers;
    };

    std::vector<uint8_t>& ensureLayer(int frame, int layer);
    std::vector<uint8_t> const* getLayer(int frame, int layer) const;
    void clearLayerBuffers(int frame);
    void rebuildFrame(int frame);
    void rasterizeOp(RasterOp const& op);
    void rasterizeSingleSymmetry(RasterOp const& op, int symPass);

    void drawDisc(std::vector<uint8_t>& buf, float cx, float cy, float radius, ColorRGB c, float alpha, bool soft, bool erase, DirtyRect& dirty);
    void stampStrokeMask(float cx, float cy, float radius, bool soft, DirtyRect& maskRect);
    void flushStrokeMask(std::vector<uint8_t>& buf, ColorRGB c, float opacity, bool erase, DirtyRect const& maskRect, DirtyRect& outDirty);

    void drawCapsule(std::vector<uint8_t>& buf, Point2f a, Point2f b, float radius, ColorRGB c, float opacity, bool soft, bool erase, bool useMask, DirtyRect& maskRect, DirtyRect& dirty);
    void drawRectOp(std::vector<uint8_t>& buf, Point2f a, Point2f b, float strokeSize, ColorRGB c, float opacity, bool filled, DirtyRect& dirty);
    void drawCircleOp(std::vector<uint8_t>& buf, Point2f center, Point2f edge, float strokeSize, ColorRGB c, float opacity, bool filled, DirtyRect& dirty);
    void drawStampOp(std::vector<uint8_t>& buf, Point2f center, Stamp stamp, float size, ColorRGB c, float opacity, DirtyRect& dirty);
    void floodFillOp(std::vector<uint8_t>& buf, int startX, int startY, ColorRGB c, float opacity, DirtyRect& dirty);
    void recompositeRect(DirtyRect const& rect);

    std::array<FrameBuffers, kMaxFrames> m_frames;
    std::vector<uint8_t> m_composite;
    std::vector<uint8_t> m_strokeMask;
    std::vector<uint8_t> m_floodVisited;
    std::vector<int> m_floodStack;
    std::vector<RasterOp> m_ops;
    std::vector<RasterOp> m_redoStack;
    ColorRGB m_bgColor{255, 255, 255};
    std::array<bool, kLayerCount> m_layerVisible{true, true};
    int m_activeFrame = 0;
    bool m_onionSkin = false;
    DirtyRect m_pendingRecomposite;
    DirtyRect m_pendingUpload;
};

} // namespace paidraw::engine
