#include "PaiDrawEngine.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace paidraw::engine {

namespace {

constexpr size_t kBufferBytes = static_cast<size_t>(kPixelW) * static_cast<size_t>(kPixelH) * 4;
constexpr float kPi = 3.14159265358979323846f;

inline uint8_t clampU8(int v) {
    return static_cast<uint8_t>(std::clamp(v, 0, 255));
}

inline int clampX(int x) { return std::clamp(x, 0, kPixelW - 1); }
inline int clampY(int y) { return std::clamp(y, 0, kPixelH - 1); }

bool samePoint(Point2f a, Point2f b) {
    return a.x == b.x && a.y == b.y;
}

bool sameRasterOp(RasterOp const& a, RasterOp const& b) {
    return a.opId == b.opId && a.authorId == b.authorId && a.frame == b.frame &&
           a.layer == b.layer && a.kind == b.kind && a.tool == b.tool &&
           a.symmetry == b.symmetry && a.stamp == b.stamp &&
           a.color.r == b.color.r && a.color.g == b.color.g && a.color.b == b.color.b &&
           a.size == b.size && a.opacity == b.opacity && a.filled == b.filled &&
           a.seed == b.seed && a.points.size() == b.points.size() &&
           std::equal(a.points.begin(), a.points.end(), b.points.begin(), samePoint);
}

bool sameRasterOps(std::vector<RasterOp> const& a, std::vector<RasterOp> const& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), sameRasterOp);
}

inline void blendOverPixel(uint8_t* dst, uint8_t sr, uint8_t sg, uint8_t sb, float sa) {
    if (sa <= 0.001f) return;
    if (sa >= 0.999f) {
        dst[0] = sr;
        dst[1] = sg;
        dst[2] = sb;
        dst[3] = 255;
        return;
    }
    float da = static_cast<float>(dst[3]) / 255.f;
    float outA = sa + da * (1.f - sa);
    if (outA <= 0.001f) {
        dst[0] = dst[1] = dst[2] = dst[3] = 0;
        return;
    }
    float invOut = 1.f / outA;
    float r = (static_cast<float>(sr) * sa + static_cast<float>(dst[0]) * da * (1.f - sa)) * invOut;
    float g = (static_cast<float>(sg) * sa + static_cast<float>(dst[1]) * da * (1.f - sa)) * invOut;
    float b = (static_cast<float>(sb) * sa + static_cast<float>(dst[2]) * da * (1.f - sa)) * invOut;
    dst[0] = clampU8(static_cast<int>(r + 0.5f));
    dst[1] = clampU8(static_cast<int>(g + 0.5f));
    dst[2] = clampU8(static_cast<int>(b + 0.5f));
    dst[3] = clampU8(static_cast<int>(outA * 255.f + 0.5f));
}

inline void erasePixel(uint8_t* dst, float ea) {
    if (ea <= 0.001f || dst[3] == 0) return;
    if (ea >= 0.999f) {
        dst[0] = dst[1] = dst[2] = dst[3] = 0;
        return;
    }
    float da = static_cast<float>(dst[3]) / 255.f;
    float outA = da * (1.f - ea);
    dst[3] = clampU8(static_cast<int>(outA * 255.f + 0.5f));
    if (dst[3] == 0) dst[0] = dst[1] = dst[2] = 0;
}

inline void compositeLayerOver(uint8_t* dst, uint8_t const* src, float tintMul = 1.f, ColorRGB tint = {255, 255, 255}, bool useTint = false) {
    float sa = (static_cast<float>(src[3]) / 255.f) * tintMul;
    if (sa <= 0.001f) return;
    uint8_t sr = useTint ? static_cast<uint8_t>((static_cast<int>(src[0]) * 2 + static_cast<int>(tint.r) * 3) / 5) : src[0];
    uint8_t sg = useTint ? static_cast<uint8_t>((static_cast<int>(src[1]) * 2 + static_cast<int>(tint.g) * 3) / 5) : src[1];
    uint8_t sb = useTint ? static_cast<uint8_t>((static_cast<int>(src[2]) * 2 + static_cast<int>(tint.b) * 3) / 5) : src[2];
    if (sa >= 0.999f) {
        dst[0] = sr;
        dst[1] = sg;
        dst[2] = sb;
        dst[3] = 255;
        return;
    }
    float inv = 1.f - sa;
    dst[0] = clampU8(static_cast<int>(sr * sa + dst[0] * inv + 0.5f));
    dst[1] = clampU8(static_cast<int>(sg * sa + dst[1] * inv + 0.5f));
    dst[2] = clampU8(static_cast<int>(sb * sa + dst[2] * inv + 0.5f));
    dst[3] = 255;
}

inline uint32_t xorshift32(uint32_t& state) {
    uint32_t x = state ? state : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

inline Point2f mirrorPoint(Point2f p, int symPass) {
    switch (symPass) {
        case 1: return {static_cast<float>(kPixelW) - p.x, p.y};
        case 2: return {p.x, static_cast<float>(kPixelH) - p.y};
        case 3: return {static_cast<float>(kPixelW) - p.x, static_cast<float>(kPixelH) - p.y};
        default: return p;
    }
}

inline Point2f catmullRom(Point2f p0, Point2f p1, Point2f p2, Point2f p3, float t) {
    float t2 = t * t;
    float t3 = t2 * t;
    float x = 0.5f * ((2.f * p1.x) +
                      (-p0.x + p2.x) * t +
                      (2.f * p0.x - 5.f * p1.x + 4.f * p2.x - p3.x) * t2 +
                      (-p0.x + 3.f * p1.x - 3.f * p2.x + p3.x) * t3);
    float y = 0.5f * ((2.f * p1.y) +
                      (-p0.y + p2.y) * t +
                      (2.f * p0.y - 5.f * p1.y + 4.f * p2.y - p3.y) * t2 +
                      (-p0.y + 3.f * p1.y - 3.f * p2.y + p3.y) * t3);
    return {x, y};
}

inline float distPointToSeg(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax;
    float dy = by - ay;
    float len2 = dx * dx + dy * dy;
    if (len2 < 0.0001f) {
        return std::hypot(px - ax, py - ay);
    }
    float t = std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.f, 1.f);
    return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
}

inline bool pointInPolygon(float x, float y, std::vector<Point2f> const& poly) {
    bool inside = false;
    size_t n = poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        float xi = poly[i].x, yi = poly[i].y;
        float xj = poly[j].x, yj = poly[j].y;
        bool intersect = ((yi > y) != (yj > y)) &&
                         (x < (xj - xi) * (y - yi) / ((yj - yi) + 1e-6f) + xi);
        if (intersect) inside = !inside;
    }
    return inside;
}

} // namespace

PaiDrawEngine::PaiDrawEngine() {
    m_composite.assign(kBufferBytes, 255);
    m_strokeMask.assign(static_cast<size_t>(kPixelW) * static_cast<size_t>(kPixelH), 0);
    markAllDirty();
}

void PaiDrawEngine::resetAll() {
    for (int f = 0; f < kMaxFrames; ++f) {
        clearLayerBuffers(f);
    }
    m_ops.clear();
    m_redoStack.clear();
    m_bgColor = {255, 255, 255};
    m_activeFrame = 0;
    markAllDirty();
}

void PaiDrawEngine::clearLayerBuffers(int frame) {
    if (frame < 0 || frame >= kMaxFrames) return;
    for (int l = 0; l < kLayerCount; ++l) {
        m_frames[frame].layers[l].clear();
    }
}

std::vector<uint8_t>& PaiDrawEngine::ensureLayer(int frame, int layer) {
    int f = std::clamp(frame, 0, kMaxFrames - 1);
    int l = std::clamp(layer, 0, kLayerCount - 1);
    auto& buf = m_frames[f].layers[l];
    if (buf.empty()) {
        buf.assign(kBufferBytes, 0);
    }
    return buf;
}

std::vector<uint8_t> const* PaiDrawEngine::getLayer(int frame, int layer) const {
    if (frame < 0 || frame >= kMaxFrames || layer < 0 || layer >= kLayerCount) return nullptr;
    auto const& buf = m_frames[frame].layers[layer];
    return buf.empty() ? nullptr : &buf;
}

void PaiDrawEngine::clearFrame(int frame) {
    if (frame < 0 || frame >= kMaxFrames) return;
    clearLayerBuffers(frame);
    m_ops.erase(
        std::remove_if(m_ops.begin(), m_ops.end(), [frame](RasterOp const& op) {
            return op.frame == frame;
        }),
        m_ops.end()
    );
    m_redoStack.clear();
    if (frame == m_activeFrame || (m_onionSkin && std::abs(frame - m_activeFrame) <= 1)) {
        markAllDirty();
    }
}

void PaiDrawEngine::setBackgroundColor(ColorRGB color) {
    m_bgColor = color;
    markAllDirty();
}

void PaiDrawEngine::setActiveFrame(int frame) {
    int f = std::clamp(frame, 0, kMaxFrames - 1);
    if (f == m_activeFrame) return;
    m_activeFrame = f;
    markAllDirty();
}

void PaiDrawEngine::setOnionSkin(bool enabled) {
    if (m_onionSkin == enabled) return;
    m_onionSkin = enabled;
    markAllDirty();
}

void PaiDrawEngine::setLayerVisible(int layer, bool visible) {
    if (layer < 0 || layer >= kLayerCount) return;
    if (m_layerVisible[layer] == visible) return;
    m_layerVisible[layer] = visible;
    markAllDirty();
}

bool PaiDrawEngine::layerVisible(int layer) const {
    if (layer < 0 || layer >= kLayerCount) return true;
    return m_layerVisible[layer];
}

void PaiDrawEngine::markAllDirty() {
    m_pendingRecomposite = {0, 0, kPixelW - 1, kPixelH - 1};
    m_pendingUpload = {0, 0, kPixelW - 1, kPixelH - 1};
}

void PaiDrawEngine::applyOp(RasterOp const& op) {
    m_ops.push_back(op);
    m_redoStack.clear();
    rasterizeOp(op);
}

bool PaiDrawEngine::setOps(std::vector<RasterOp> const& ops) {
    if (sameRasterOps(m_ops, ops)) return false;
    for (int f = 0; f < kMaxFrames; ++f) {
        clearLayerBuffers(f);
    }
    m_bgColor = {255, 255, 255};
    m_ops = ops;
    m_redoStack.clear();
    for (auto const& op : m_ops) {
        rasterizeOp(op);
    }
    markAllDirty();
    return true;
}

bool PaiDrawEngine::removeOpById(uint64_t opId) {
    int targetFrame = -1;
    for (auto it = m_ops.begin(); it != m_ops.end(); ++it) {
        if (it->opId == opId) {
            targetFrame = it->frame;
            m_ops.erase(it);
            break;
        }
    }
    if (targetFrame < 0) return false;
    rebuildFrame(targetFrame);
    return true;
}

bool PaiDrawEngine::removeOpsByIds(std::vector<uint64_t> const& opIds) {
    if (opIds.empty()) return false;
    std::unordered_set<uint64_t> ids(opIds.begin(), opIds.end());
    std::array<bool, kMaxFrames> touched{};
    size_t removed = 0;
    for (auto it = m_ops.begin(); it != m_ops.end();) {
        if (ids.contains(it->opId)) {
            if (it->frame >= 0 && it->frame < kMaxFrames) touched[static_cast<size_t>(it->frame)] = true;
            it = m_ops.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    if (removed == 0) return false;
    for (int f = 0; f < kMaxFrames; ++f) {
        if (touched[static_cast<size_t>(f)]) rebuildFrame(f);
    }
    return true;
}

bool PaiDrawEngine::canUndo(int64_t authorId) const {
    for (auto it = m_ops.rbegin(); it != m_ops.rend(); ++it) {
        if (it->frame == m_activeFrame && (authorId == 0 || it->authorId == authorId)) {
            return true;
        }
    }
    return false;
}

bool PaiDrawEngine::canRedo() const {
    return !m_redoStack.empty();
}

uint64_t PaiDrawEngine::undoLast(int64_t authorId) {
    for (size_t i = m_ops.size(); i-- > 0;) {
        if (m_ops[i].frame == m_activeFrame && (authorId == 0 || m_ops[i].authorId == authorId)) {
            uint64_t removedId = m_ops[i].opId;
            m_redoStack.push_back(std::move(m_ops[i]));
            m_ops.erase(m_ops.begin() + static_cast<ptrdiff_t>(i));
            rebuildFrame(m_activeFrame);
            return removedId;
        }
    }
    return 0;
}

bool PaiDrawEngine::redoLast(RasterOp* outRestored) {
    if (m_redoStack.empty()) return false;
    RasterOp op = std::move(m_redoStack.back());
    m_redoStack.pop_back();
    if (outRestored) *outRestored = op;
    m_ops.push_back(op);
    rasterizeOp(op);
    return true;
}

std::vector<RasterOp> PaiDrawEngine::opsForFrame(int frame) const {
    std::vector<RasterOp> out;
    for (auto const& op : m_ops) {
        if (op.frame == frame) out.push_back(op);
    }
    return out;
}

void PaiDrawEngine::rebuildFrame(int frame) {
    if (frame < 0 || frame >= kMaxFrames) return;
    clearLayerBuffers(frame);
    for (auto const& op : m_ops) {
        if (op.frame == frame) {
            rasterizeOp(op);
        }
    }
    if (frame == m_activeFrame || (m_onionSkin && std::abs(frame - m_activeFrame) <= 1)) {
        markAllDirty();
    }
}

void PaiDrawEngine::rasterizeOp(RasterOp const& op) {
    if (op.kind == OpKind::Background) {
        setBackgroundColor(op.color);
        return;
    }
    std::array<int, 4> passes{0, -1, -1, -1};
    int passCount = 1;
    if (op.symmetry == Symmetry::MirrorX) {
        passes[1] = 1;
        passCount = 2;
    } else if (op.symmetry == Symmetry::MirrorY) {
        passes[1] = 2;
        passCount = 2;
    } else if (op.symmetry == Symmetry::Quad) {
        passes[1] = 1;
        passes[2] = 2;
        passes[3] = 3;
        passCount = 4;
    }

    for (int i = 0; i < passCount; ++i) {
        rasterizeSingleSymmetry(op, passes[i]);
    }
}

void PaiDrawEngine::rasterizeSingleSymmetry(RasterOp const& op, int symPass) {
    int frame = std::clamp(op.frame, 0, kMaxFrames - 1);
    int layer = std::clamp(op.layer, 0, kLayerCount - 1);
    auto& buf = ensureLayer(frame, layer);

    DirtyRect opDirty;

    if (op.kind == OpKind::Fill) {
        if (!op.points.empty()) {
            Point2f p = mirrorPoint(op.points[0], symPass);
            floodFillOp(buf, static_cast<int>(std::round(p.x)), static_cast<int>(std::round(p.y)), op.color, op.opacity, opDirty);
        }
    } else if (op.kind == OpKind::Line) {
        if (op.points.size() >= 2) {
            Point2f a = mirrorPoint(op.points.front(), symPass);
            Point2f b = mirrorPoint(op.points.back(), symPass);
            DirtyRect dummyMask;
            drawCapsule(buf, a, b, std::max(0.75f, op.size * 0.5f), op.color, op.opacity, false, false, false, dummyMask, opDirty);
        }
    } else if (op.kind == OpKind::Rect) {
        if (op.points.size() >= 2) {
            Point2f a = mirrorPoint(op.points.front(), symPass);
            Point2f b = mirrorPoint(op.points.back(), symPass);
            drawRectOp(buf, a, b, op.size, op.color, op.opacity, op.filled, opDirty);
        }
    } else if (op.kind == OpKind::Circle) {
        if (op.points.size() >= 2) {
            Point2f a = mirrorPoint(op.points.front(), symPass);
            Point2f b = mirrorPoint(op.points.back(), symPass);
            drawCircleOp(buf, a, b, op.size, op.color, op.opacity, op.filled, opDirty);
        }
    } else if (op.kind == OpKind::Stamp) {
        if (!op.points.empty()) {
            Point2f c = mirrorPoint(op.points[0], symPass);
            drawStampOp(buf, c, op.stamp, op.size, op.color, op.opacity, opDirty);
        }
    } else if (op.kind == OpKind::Stroke) {
        if (op.points.empty()) return;
        std::vector<Point2f> pts;
        pts.reserve(op.points.size());
        for (auto const& raw : op.points) {
            pts.push_back(mirrorPoint(raw, symPass));
        }

        if (op.tool == ToolKind::Spray) {
            uint32_t rng = op.seed ^ static_cast<uint32_t>(symPass * 2654435761u);
            float radius = std::max(4.f, op.size * 1.5f);
            int dotsPerPt = std::clamp(static_cast<int>(op.size * 1.4f), 6, 36);
            for (size_t i = 0; i < pts.size(); ++i) {
                Point2f p = pts[i];
                for (int d = 0; d < dotsPerPt; ++d) {
                    float a = (static_cast<float>(xorshift32(rng) & 0xFFFF) / 65535.f) * (2.f * kPi);
                    float rDist = std::sqrt(static_cast<float>(xorshift32(rng) & 0xFFFF) / 65535.f) * radius;
                    float dx = p.x + std::cos(a) * rDist;
                    float dy = p.y + std::sin(a) * rDist;
                    float dotR = 0.7f + (static_cast<float>(xorshift32(rng) & 0xFF) / 255.f) * 1.1f;
                    drawDisc(buf, dx, dy, dotR, op.color, op.opacity * 0.65f, true, false, opDirty);
                }
            }
        } else {
            bool const soft = (op.tool == ToolKind::Brush);
            bool const erase = (op.tool == ToolKind::Eraser);
            bool const useMask = (op.tool == ToolKind::Marker) || (!erase && op.opacity < 0.99f);
            float const radius = std::max(0.6f, op.size * 0.5f);
            float const effOpacity = (op.tool == ToolKind::Marker) ? std::min(op.opacity, 0.72f) : op.opacity;

            DirtyRect maskRect;
            if (pts.size() == 1) {
                drawCapsule(buf, pts[0], pts[0], radius, op.color, effOpacity, soft, erase, useMask, maskRect, opDirty);
            } else if (pts.size() == 2) {
                drawCapsule(buf, pts[0], pts[1], radius, op.color, effOpacity, soft, erase, useMask, maskRect, opDirty);
            } else {
                // Smooth Catmull-Rom interpolation along polyline
                Point2f prev = pts[0];
                for (size_t i = 0; i + 1 < pts.size(); ++i) {
                    Point2f p0 = i == 0 ? pts[0] : pts[i - 1];
                    Point2f p1 = pts[i];
                    Point2f p2 = pts[i + 1];
                    Point2f p3 = (i + 2 < pts.size()) ? pts[i + 2] : pts.back();
                    float segLen = std::hypot(p2.x - p1.x, p2.y - p1.y);
                    int steps = std::clamp(static_cast<int>(std::ceil(segLen / 2.f)), 1, 20);
                    for (int s = 1; s <= steps; ++s) {
                        Point2f next = catmullRom(p0, p1, p2, p3, static_cast<float>(s) / static_cast<float>(steps));
                        drawCapsule(buf, prev, next, radius, op.color, effOpacity, soft, erase, useMask, maskRect, opDirty);
                        prev = next;
                    }
                }
            }
            if (useMask && !maskRect.empty()) {
                flushStrokeMask(buf, op.color, effOpacity, erase, maskRect, opDirty);
            }
        }
    }

    if (!opDirty.empty() && (frame == m_activeFrame || (m_onionSkin && std::abs(frame - m_activeFrame) <= 1))) {
        m_pendingRecomposite.expand(opDirty.minX, opDirty.minY, opDirty.maxX, opDirty.maxY);
        m_pendingUpload.expand(opDirty.minX, opDirty.minY, opDirty.maxX, opDirty.maxY);
    }
}

void PaiDrawEngine::drawDisc(std::vector<uint8_t>& buf, float cx, float cy, float radius, ColorRGB c, float alpha, bool soft, bool erase, DirtyRect& dirty) {
    int x0 = clampX(static_cast<int>(std::floor(cx - radius - 1.5f)));
    int y0 = clampY(static_cast<int>(std::floor(cy - radius - 1.5f)));
    int x1 = clampX(static_cast<int>(std::ceil(cx + radius + 1.5f)));
    int y1 = clampY(static_cast<int>(std::ceil(cy + radius + 1.5f)));

    for (int y = y0; y <= y1; ++y) {
        float dy = (static_cast<float>(y) + 0.5f) - cy;
        for (int x = x0; x <= x1; ++x) {
            float dx = (static_cast<float>(x) + 0.5f) - cx;
            float dist = std::sqrt(dx * dx + dy * dy);
            float cov = 0.f;
            if (soft) {
                if (dist < radius + 1.f) {
                    float t = std::clamp(dist / std::max(radius, 0.5f), 0.f, 1.f);
                    cov = std::exp(-t * t * 2.4f) * (1.f - t * 0.5f);
                    if (dist > radius - 0.5f) cov *= std::clamp((radius + 1.f - dist) / 1.5f, 0.f, 1.f);
                }
            } else {
                cov = std::clamp(radius + 0.5f - dist, 0.f, 1.f);
            }
            if (cov <= 0.002f) continue;
            size_t idx = (static_cast<size_t>(y) * kPixelW + x) * 4;
            if (erase) erasePixel(&buf[idx], cov * alpha);
            else blendOverPixel(&buf[idx], c.r, c.g, c.b, cov * alpha);
        }
    }
    dirty.expand(x0, y0, x1, y1);
}

void PaiDrawEngine::stampStrokeMask(float cx, float cy, float radius, bool soft, DirtyRect& maskRect) {
    int x0 = clampX(static_cast<int>(std::floor(cx - radius - 1.5f)));
    int y0 = clampY(static_cast<int>(std::floor(cy - radius - 1.5f)));
    int x1 = clampX(static_cast<int>(std::ceil(cx + radius + 1.5f)));
    int y1 = clampY(static_cast<int>(std::ceil(cy + radius + 1.5f)));

    for (int y = y0; y <= y1; ++y) {
        float dy = (static_cast<float>(y) + 0.5f) - cy;
        for (int x = x0; x <= x1; ++x) {
            float dx = (static_cast<float>(x) + 0.5f) - cx;
            float dist = std::sqrt(dx * dx + dy * dy);
            float cov = 0.f;
            if (soft) {
                if (dist < radius + 1.f) {
                    float t = std::clamp(dist / std::max(radius, 0.5f), 0.f, 1.f);
                    cov = std::exp(-t * t * 2.2f) * (1.f - t * 0.4f);
                }
            } else {
                cov = std::clamp(radius + 0.5f - dist, 0.f, 1.f);
            }
            uint8_t val = clampU8(static_cast<int>(cov * 255.f + 0.5f));
            if (val == 0) continue;
            size_t idx = static_cast<size_t>(y) * kPixelW + x;
            if (val > m_strokeMask[idx]) m_strokeMask[idx] = val;
        }
    }
    maskRect.expand(x0, y0, x1, y1);
}

void PaiDrawEngine::flushStrokeMask(std::vector<uint8_t>& buf, ColorRGB c, float opacity, bool erase, DirtyRect const& maskRect, DirtyRect& outDirty) {
    for (int y = maskRect.minY; y <= maskRect.maxY; ++y) {
        for (int x = maskRect.minX; x <= maskRect.maxX; ++x) {
            size_t pIdx = static_cast<size_t>(y) * kPixelW + x;
            uint8_t m = m_strokeMask[pIdx];
            if (m == 0) continue;
            m_strokeMask[pIdx] = 0;
            float sa = (static_cast<float>(m) / 255.f) * opacity;
            size_t idx = pIdx * 4;
            if (erase) erasePixel(&buf[idx], sa);
            else blendOverPixel(&buf[idx], c.r, c.g, c.b, sa);
        }
    }
    outDirty.expand(maskRect.minX, maskRect.minY, maskRect.maxX, maskRect.maxY);
}

void PaiDrawEngine::drawCapsule(std::vector<uint8_t>& buf, Point2f a, Point2f b, float radius, ColorRGB c, float opacity, bool soft, bool erase, bool useMask, DirtyRect& maskRect, DirtyRect& dirty) {
    float minX = std::min(a.x, b.x) - radius - 1.5f;
    float minY = std::min(a.y, b.y) - radius - 1.5f;
    float maxX = std::max(a.x, b.x) + radius + 1.5f;
    float maxY = std::max(a.y, b.y) + radius + 1.5f;

    int x0 = clampX(static_cast<int>(std::floor(minX)));
    int y0 = clampY(static_cast<int>(std::floor(minY)));
    int x1 = clampX(static_cast<int>(std::ceil(maxX)));
    int y1 = clampY(static_cast<int>(std::ceil(maxY)));

    if (useMask) {
        for (int y = y0; y <= y1; ++y) {
            float py = static_cast<float>(y) + 0.5f;
            for (int x = x0; x <= x1; ++x) {
                float px = static_cast<float>(x) + 0.5f;
                float dist = distPointToSeg(px, py, a.x, a.y, b.x, b.y);
                float cov = 0.f;
                if (soft) {
                    if (dist < radius + 1.f) {
                        float t = std::clamp(dist / std::max(radius, 0.5f), 0.f, 1.f);
                        cov = std::exp(-t * t * 2.2f) * (1.f - t * 0.4f);
                    }
                } else {
                    cov = std::clamp(radius + 0.5f - dist, 0.f, 1.f);
                }
                uint8_t val = clampU8(static_cast<int>(cov * 255.f + 0.5f));
                if (val == 0) continue;
                size_t pIdx = static_cast<size_t>(y) * kPixelW + x;
                if (val > m_strokeMask[pIdx]) m_strokeMask[pIdx] = val;
            }
        }
        maskRect.expand(x0, y0, x1, y1);
    } else {
        for (int y = y0; y <= y1; ++y) {
            float py = static_cast<float>(y) + 0.5f;
            for (int x = x0; x <= x1; ++x) {
                float px = static_cast<float>(x) + 0.5f;
                float dist = distPointToSeg(px, py, a.x, a.y, b.x, b.y);
                float cov = 0.f;
                if (soft) {
                    if (dist < radius + 1.f) {
                        float t = std::clamp(dist / std::max(radius, 0.5f), 0.f, 1.f);
                        cov = std::exp(-t * t * 2.2f) * (1.f - t * 0.4f);
                    }
                } else {
                    cov = std::clamp(radius + 0.5f - dist, 0.f, 1.f);
                }
                if (cov <= 0.002f) continue;
                size_t idx = (static_cast<size_t>(y) * kPixelW + x) * 4;
                if (erase) erasePixel(&buf[idx], cov * opacity);
                else blendOverPixel(&buf[idx], c.r, c.g, c.b, cov * opacity);
            }
        }
        dirty.expand(x0, y0, x1, y1);
    }
}

void PaiDrawEngine::drawRectOp(std::vector<uint8_t>& buf, Point2f a, Point2f b, float strokeSize, ColorRGB c, float opacity, bool filled, DirtyRect& dirty) {
    float left = std::min(a.x, b.x);
    float right = std::max(a.x, b.x);
    float top = std::min(a.y, b.y);
    float bottom = std::max(a.y, b.y);
    float half = std::max(0.75f, strokeSize * 0.5f);

    if (filled) {
        int x0 = clampX(static_cast<int>(std::floor(left)));
        int y0 = clampY(static_cast<int>(std::floor(top)));
        int x1 = clampX(static_cast<int>(std::ceil(right)));
        int y1 = clampY(static_cast<int>(std::ceil(bottom)));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                size_t idx = (static_cast<size_t>(y) * kPixelW + x) * 4;
                blendOverPixel(&buf[idx], c.r, c.g, c.b, opacity);
            }
        }
        dirty.expand(x0, y0, x1, y1);
        return;
    }

    DirtyRect maskRect;
    Point2f tl{left, top}, tr{right, top}, br{right, bottom}, bl{left, bottom};
    drawCapsule(buf, tl, tr, half, c, opacity, false, false, true, maskRect, dirty);
    drawCapsule(buf, tr, br, half, c, opacity, false, false, true, maskRect, dirty);
    drawCapsule(buf, br, bl, half, c, opacity, false, false, true, maskRect, dirty);
    drawCapsule(buf, bl, tl, half, c, opacity, false, false, true, maskRect, dirty);
    if (!maskRect.empty()) flushStrokeMask(buf, c, opacity, false, maskRect, dirty);
}

void PaiDrawEngine::drawCircleOp(std::vector<uint8_t>& buf, Point2f center, Point2f edge, float strokeSize, ColorRGB c, float opacity, bool filled, DirtyRect& dirty) {
    float radius = std::hypot(edge.x - center.x, edge.y - center.y);
    if (radius < 1.f) radius = 1.f;
    float half = std::max(0.75f, strokeSize * 0.5f);
    float outer = filled ? radius : radius + half;

    int x0 = clampX(static_cast<int>(std::floor(center.x - outer - 1.5f)));
    int y0 = clampY(static_cast<int>(std::floor(center.y - outer - 1.5f)));
    int x1 = clampX(static_cast<int>(std::ceil(center.x + outer + 1.5f)));
    int y1 = clampY(static_cast<int>(std::ceil(center.y + outer + 1.5f)));

    for (int y = y0; y <= y1; ++y) {
        float dy = (static_cast<float>(y) + 0.5f) - center.y;
        for (int x = x0; x <= x1; ++x) {
            float dx = (static_cast<float>(x) + 0.5f) - center.x;
            float dist = std::sqrt(dx * dx + dy * dy);
            float cov = 0.f;
            if (filled) {
                cov = std::clamp(radius + 0.5f - dist, 0.f, 1.f);
            } else {
                float ringDist = std::abs(dist - radius);
                cov = std::clamp(half + 0.5f - ringDist, 0.f, 1.f);
            }
            if (cov <= 0.002f) continue;
            size_t idx = (static_cast<size_t>(y) * kPixelW + x) * 4;
            blendOverPixel(&buf[idx], c.r, c.g, c.b, cov * opacity);
        }
    }
    dirty.expand(x0, y0, x1, y1);
}

void PaiDrawEngine::drawStampOp(std::vector<uint8_t>& buf, Point2f center, Stamp stamp, float size, ColorRGB c, float opacity, DirtyRect& dirty) {
    float half = std::clamp(size * 1.6f, 10.f, 72.f);
    float border = std::max(1.8f, half * 0.12f);

    if (stamp == Stamp::Cube) {
        // GD Cube: filled square + black outline + GD icon eyes & mouth
        Point2f a{center.x - half, center.y - half};
        Point2f b{center.x + half, center.y + half};
        drawRectOp(buf, a, b, 1.f, c, opacity, true, dirty);
        drawRectOp(buf, a, b, border, {18, 18, 24}, opacity, false, dirty);

        float eyeW = half * 0.24f;
        float eyeY = center.y - half * 0.22f;
        drawRectOp(buf, {center.x - half * 0.45f - eyeW, eyeY - eyeW}, {center.x - half * 0.45f + eyeW, eyeY + eyeW}, 1.f, {255, 255, 255}, opacity, true, dirty);
        drawRectOp(buf, {center.x + half * 0.45f - eyeW, eyeY - eyeW}, {center.x + half * 0.45f + eyeW, eyeY + eyeW}, 1.f, {255, 255, 255}, opacity, true, dirty);
        drawRectOp(buf, {center.x - half * 0.55f, center.y + half * 0.24f}, {center.x + half * 0.55f, center.y + half * 0.46f}, 1.f, {18, 18, 24}, opacity, true, dirty);
        return;
    }

    if (stamp == Stamp::Portal) {
        float rx = half * 0.58f;
        float ry = half * 1.05f;
        int x0 = clampX(static_cast<int>(std::floor(center.x - rx - border - 2.f)));
        int y0 = clampY(static_cast<int>(std::floor(center.y - ry - border - 2.f)));
        int x1 = clampX(static_cast<int>(std::ceil(center.x + rx + border + 2.f)));
        int y1 = clampY(static_cast<int>(std::ceil(center.y + ry + border + 2.f)));
        for (int y = y0; y <= y1; ++y) {
            float ny = ((static_cast<float>(y) + 0.5f) - center.y) / ry;
            for (int x = x0; x <= x1; ++x) {
                float nx = ((static_cast<float>(x) + 0.5f) - center.x) / rx;
                float d = std::sqrt(nx * nx + ny * ny);
                float ring = std::abs(d - 0.82f);
                if (ring < 0.24f) {
                    float cov = std::clamp((0.24f - ring) * 6.f, 0.f, 1.f);
                    ColorRGB col = ring < 0.08f ? ColorRGB{255, 255, 255} : c;
                    blendOverPixel(&buf[(static_cast<size_t>(y) * kPixelW + x) * 4], col.r, col.g, col.b, cov * opacity);
                }
            }
        }
        dirty.expand(x0, y0, x1, y1);
        return;
    }

    // Polygon-based stamps: Spike, Star, Heart, Arrow
    std::vector<Point2f> poly;
    if (stamp == Stamp::Spike) {
        poly = {
            {center.x, center.y - half},
            {center.x + half * 0.92f, center.y + half * 0.88f},
            {center.x - half * 0.92f, center.y + half * 0.88f},
        };
    } else if (stamp == Stamp::Star) {
        for (int i = 0; i < 10; ++i) {
            float a = -kPi * 0.5f + static_cast<float>(i) * (kPi / 5.f);
            float r = (i % 2 == 0) ? half : half * 0.44f;
            poly.push_back({center.x + std::cos(a) * r, center.y + std::sin(a) * r});
        }
    } else if (stamp == Stamp::Heart) {
        for (int i = 0; i < 24; ++i) {
            float t = (static_cast<float>(i) / 24.f) * 2.f * kPi;
            float hx = 16.f * std::pow(std::sin(t), 3.f);
            float hy = -(13.f * std::cos(t) - 5.f * std::cos(2.f * t) - 2.f * std::cos(3.f * t) - std::cos(4.f * t));
            poly.push_back({center.x + (hx / 17.f) * half, center.y + (hy / 17.f) * half});
        }
    } else { // Arrow
        poly = {
            {center.x + half, center.y},
            {center.x + half * 0.1f, center.y - half * 0.78f},
            {center.x + half * 0.1f, center.y - half * 0.34f},
            {center.x - half, center.y - half * 0.34f},
            {center.x - half, center.y + half * 0.34f},
            {center.x + half * 0.1f, center.y + half * 0.34f},
            {center.x + half * 0.1f, center.y + half * 0.78f},
        };
    }

    int x0 = clampX(static_cast<int>(std::floor(center.x - half - border - 2.f)));
    int y0 = clampY(static_cast<int>(std::floor(center.y - half - border - 2.f)));
    int x1 = clampX(static_cast<int>(std::ceil(center.x + half + border + 2.f)));
    int y1 = clampY(static_cast<int>(std::ceil(center.y + half + border + 2.f)));

    for (int y = y0; y <= y1; ++y) {
        float py = static_cast<float>(y) + 0.5f;
        for (int x = x0; x <= x1; ++x) {
            float px = static_cast<float>(x) + 0.5f;
            if (pointInPolygon(px, py, poly)) {
                blendOverPixel(&buf[(static_cast<size_t>(y) * kPixelW + x) * 4], c.r, c.g, c.b, opacity);
            }
        }
    }
    DirtyRect maskRect;
    for (size_t i = 0; i < poly.size(); ++i) {
        drawCapsule(buf, poly[i], poly[(i + 1) % poly.size()], border * 0.5f, {18, 18, 24}, opacity, false, false, true, maskRect, dirty);
    }
    if (!maskRect.empty()) flushStrokeMask(buf, {18, 18, 24}, opacity, false, maskRect, dirty);
    dirty.expand(x0, y0, x1, y1);
}

void PaiDrawEngine::floodFillOp(std::vector<uint8_t>& buf, int startX, int startY, ColorRGB c, float opacity, DirtyRect& dirty) {
    if (startX < 0 || startX >= kPixelW || startY < 0 || startY >= kPixelH) return;
    size_t startIdx = (static_cast<size_t>(startY) * kPixelW + startX) * 4;
    uint8_t tr = buf[startIdx];
    uint8_t tg = buf[startIdx + 1];
    uint8_t tb = buf[startIdx + 2];
    uint8_t ta = buf[startIdx + 3];
    uint8_t fa = clampU8(static_cast<int>(opacity * 255.f + 0.5f));

    if (ta == fa && std::abs(tr - c.r) <= 3 && std::abs(tg - c.g) <= 3 && std::abs(tb - c.b) <= 3) {
        return;
    }

    constexpr int kTol = 22;
    auto matches = [&](int x, int y) -> bool {
        size_t idx = (static_cast<size_t>(y) * kPixelW + x) * 4;
        if (ta == 0) {
            return buf[idx + 3] <= 24;
        }
        if (buf[idx + 3] <= 24) return false;
        return std::abs(static_cast<int>(buf[idx]) - tr) <= kTol &&
               std::abs(static_cast<int>(buf[idx + 1]) - tg) <= kTol &&
               std::abs(static_cast<int>(buf[idx + 2]) - tb) <= kTol &&
               std::abs(static_cast<int>(buf[idx + 3]) - ta) <= kTol * 2;
    };

    size_t const pixelCount = static_cast<size_t>(kPixelW) * static_cast<size_t>(kPixelH);
    if (m_floodVisited.size() != pixelCount) m_floodVisited.assign(pixelCount, 0);
    else std::fill(m_floodVisited.begin(), m_floodVisited.end(), 0);
    auto& visited = m_floodVisited;
    m_floodStack.clear();
    if (m_floodStack.capacity() < 4096) m_floodStack.reserve(4096);
    auto& stack = m_floodStack;
    stack.push_back(startY * kPixelW + startX);

    int minX = startX, maxX = startX, minY = startY, maxY = startY;

    while (!stack.empty()) {
        int cur = stack.back();
        stack.pop_back();
        int y = cur / kPixelW;
        int x = cur % kPixelW;
        if (visited[cur] || !matches(x, y)) continue;

        int lx = x;
        while (lx > 0 && !visited[y * kPixelW + (lx - 1)] && matches(lx - 1, y)) lx--;
        int rx = x;
        while (rx < kPixelW - 1 && !visited[y * kPixelW + (rx + 1)] && matches(rx + 1, y)) rx++;

        minX = std::min(minX, lx);
        maxX = std::max(maxX, rx);
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);

        bool spanAbove = false;
        bool spanBelow = false;
        for (int xi = lx; xi <= rx; ++xi) {
            int p = y * kPixelW + xi;
            visited[p] = 1;
            size_t idx = static_cast<size_t>(p) * 4;
            buf[idx] = c.r;
            buf[idx + 1] = c.g;
            buf[idx + 2] = c.b;
            buf[idx + 3] = fa;

            if (y > 0) {
                bool upMatch = !visited[(y - 1) * kPixelW + xi] && matches(xi, y - 1);
                if (!spanAbove && upMatch) {
                    stack.push_back((y - 1) * kPixelW + xi);
                    spanAbove = true;
                } else if (spanAbove && !upMatch) {
                    spanAbove = false;
                }
            }
            if (y < kPixelH - 1) {
                bool downMatch = !visited[(y + 1) * kPixelW + xi] && matches(xi, y + 1);
                if (!spanBelow && downMatch) {
                    stack.push_back((y + 1) * kPixelW + xi);
                    spanBelow = true;
                } else if (spanBelow && !downMatch) {
                    spanBelow = false;
                }
            }
        }
    }

    // 1px anti-alias fringe along filled edge to remove halo against strokes
    int fx0 = std::max(0, minX - 1);
    int fx1 = std::min(kPixelW - 1, maxX + 1);
    int fy0 = std::max(0, minY - 1);
    int fy1 = std::min(kPixelH - 1, maxY + 1);
    for (int y = fy0; y <= fy1; ++y) {
        for (int x = fx0; x <= fx1; ++x) {
            int p = y * kPixelW + x;
            if (visited[p]) continue;
            bool touches = (x > 0 && visited[p - 1]) ||
                           (x + 1 < kPixelW && visited[p + 1]) ||
                           (y > 0 && visited[p - kPixelW]) ||
                           (y + 1 < kPixelH && visited[p + kPixelW]);
            if (touches) {
                blendOverPixel(&buf[static_cast<size_t>(p) * 4], c.r, c.g, c.b, opacity * 0.45f);
            }
        }
    }
    dirty.expand(fx0, fy0, fx1, fy1);
}

void PaiDrawEngine::recompositeRect(DirtyRect const& rect) {
    if (rect.empty()) return;
    int x0 = clampX(rect.minX);
    int y0 = clampY(rect.minY);
    int x1 = clampX(rect.maxX);
    int y1 = clampY(rect.maxY);

    auto const* prevL0 = m_onionSkin && m_activeFrame > 0 ? getLayer(m_activeFrame - 1, 0) : nullptr;
    auto const* prevL1 = m_onionSkin && m_activeFrame > 0 ? getLayer(m_activeFrame - 1, 1) : nullptr;
    auto const* nextL0 = m_onionSkin && m_activeFrame + 1 < kMaxFrames ? getLayer(m_activeFrame + 1, 0) : nullptr;
    auto const* nextL1 = m_onionSkin && m_activeFrame + 1 < kMaxFrames ? getLayer(m_activeFrame + 1, 1) : nullptr;
    auto const* curL0 = m_layerVisible[0] ? getLayer(m_activeFrame, 0) : nullptr;
    auto const* curL1 = m_layerVisible[1] ? getLayer(m_activeFrame, 1) : nullptr;

    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            size_t idx = (static_cast<size_t>(y) * kPixelW + x) * 4;
            uint8_t* dst = &m_composite[idx];
            dst[0] = m_bgColor.r;
            dst[1] = m_bgColor.g;
            dst[2] = m_bgColor.b;
            dst[3] = 255;

            if (prevL0) compositeLayerOver(dst, &(*prevL0)[idx], 0.24f, {235, 85, 95}, true);
            if (prevL1) compositeLayerOver(dst, &(*prevL1)[idx], 0.24f, {235, 85, 95}, true);
            if (nextL0) compositeLayerOver(dst, &(*nextL0)[idx], 0.18f, {75, 155, 245}, true);
            if (nextL1) compositeLayerOver(dst, &(*nextL1)[idx], 0.18f, {75, 155, 245}, true);
            if (curL0) compositeLayerOver(dst, &(*curL0)[idx]);
            if (curL1) compositeLayerOver(dst, &(*curL1)[idx]);
        }
    }
}

uint8_t const* PaiDrawEngine::compositeToRGBA() {
    if (!m_pendingRecomposite.empty()) {
        recompositeRect(m_pendingRecomposite);
        m_pendingRecomposite.reset();
    }
    return m_composite.data();
}

DirtyRect PaiDrawEngine::consumeDirtyRect() {
    DirtyRect out = m_pendingUpload;
    m_pendingUpload.reset();
    return out;
}

ColorRGB PaiDrawEngine::samplePixel(int x, int y) const {
    int cx = clampX(x);
    int cy = clampY(y);
    size_t idx = (static_cast<size_t>(cy) * kPixelW + cx) * 4;
    uint8_t px[4] = {m_bgColor.r, m_bgColor.g, m_bgColor.b, 255};
    if (auto const* l0 = m_layerVisible[0] ? getLayer(m_activeFrame, 0) : nullptr) {
        compositeLayerOver(px, &(*l0)[idx]);
    }
    if (auto const* l1 = m_layerVisible[1] ? getLayer(m_activeFrame, 1) : nullptr) {
        compositeLayerOver(px, &(*l1)[idx]);
    }
    return {px[0], px[1], px[2]};
}

} // namespace paidraw::engine
