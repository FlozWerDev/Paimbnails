#pragma once

#include <Geode/cocos/platform/CCGL.h>
#include <Geode/cocos/draw_nodes/CCDrawNode.h>
#include <Geode/cocos/textures/CCTexture2D.h>
#include <Geode/cocos/textures/CCTextureCache.h>
#include <Geode/cocos/CCDirector.h>
#include <Geode/utils/cocos.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

using cocos2d::CCDrawNode;
using cocos2d::CCTexture2D;
using cocos2d::CCTextureCache;
using cocos2d::ccGLBlendFunc;
using cocos2d::ccGLBindTexture2D;
using cocos2d::ccGLEnableVertexAttribs;
using cocos2d::kCCVertexAttrib_Position;
using cocos2d::kCCVertexAttrib_TexCoords;
using cocos2d::kCCVertexAttrib_Color;
using cocos2d::kCCVertexAttribFlag_PosColorTex;

/* client arrays: other mods corrupt vbo state, so gl_array_buffer stays
 * unbound and the draw buffer is revalidated each draw. */
class PaimonDrawNode : public CCDrawNode {
public:
    // retained 1x1 white texture; reset after gl context reloads.
    static inline CCTexture2D* s_cached = nullptr;

    static CCTexture2D* getWhiteTexture() {
        // fast path reuses the last lookup; context loss clears the cache.
        if (s_cached) return s_cached;

        auto* cache = CCTextureCache::sharedTextureCache();
        if (!cache) return nullptr;
        constexpr char const* kKey = "paimon-draw-node-white";
        // extra retain: removeunusedtextures() must not dangle the cached pointer.
        if (auto* existing = cache->textureForKey(kKey)) {
            existing->retain();
            s_cached = existing;
            return s_cached;
        }
        unsigned char pixel[4] = {255, 255, 255, 255};
        auto* image = new cocos2d::CCImage();
        bool ok = image->initWithImageData(
            pixel,
            sizeof(pixel),
            cocos2d::CCImage::kFmtRawData,
            1, 1, 8
        );
        if (!ok) {
            image->release();
            return nullptr;
        }
        s_cached = cache->addUIImage(image, kKey);
        image->release();
        CC_SAFE_RETAIN(s_cached);
        return s_cached;
    }

    static void invalidateWhiteTextureCache() {
        if (auto* cache = CCTextureCache::sharedTextureCache()) {
            cache->removeTextureForKey("paimon-draw-node-white");
        }
        CC_SAFE_RELEASE(s_cached);
        s_cached = nullptr;
    }

    static PaimonDrawNode* create() {
        auto node = new PaimonDrawNode();
        if (node && node->init()) {
            node->autorelease();
            return node;
        }
        CC_SAFE_DELETE(node);
        return nullptr;
    }

    void drawSolidCircle(cocos2d::CCPoint center, float radius, cocos2d::ccColor4F const& fillColor, unsigned int segments = 48) {
        if (segments < 3 || radius <= 0.f) return;

        constexpr float kPi = 3.14159265358979323846f;
        std::vector<cocos2d::CCPoint> verts;
        verts.reserve(segments);

        for (unsigned int i = 0; i < segments; ++i) {
            float angle = 2.f * kPi * static_cast<float>(i) / static_cast<float>(segments);
            verts.emplace_back(center.x + radius * cosf(angle), center.y + radius * sinf(angle));
        }

        this->drawPolygon(verts.data(), static_cast<unsigned int>(verts.size()), fillColor, 0.f, cocos2d::ccc4f(0.f, 0.f, 0.f, 0.f));
    }

    // uniform capsule between two points, no gaps or alpha buildup.
    void drawCapsuleSegment(cocos2d::CCPoint p1, cocos2d::CCPoint p2,
                            float thickness, cocos2d::ccColor4F const& color,
                            unsigned int capSegs = 24) {
        const float radius = std::max(thickness * 0.5f, 0.5f);
        if (capSegs < 6) capSegs = 6;

        constexpr float kPi = 3.14159265358979323846f;

        float dx = p2.x - p1.x;
        float dy = p2.y - p1.y;
        float len = std::sqrt(dx * dx + dy * dy);

        // coincident points draw a single dot.
        if (len < 0.0001f) {
            std::vector<cocos2d::CCPoint> verts;
            verts.reserve(capSegs * 2);
            for (unsigned int i = 0; i < capSegs * 2; ++i) {
                float a = 2.f * kPi * static_cast<float>(i) / static_cast<float>(capSegs * 2);
                verts.emplace_back(p1.x + cosf(a) * radius, p1.y + sinf(a) * radius);
            }
            this->drawPolygon(verts.data(), static_cast<unsigned int>(verts.size()),
                              color, 0.f, cocos2d::ccc4f(0.f, 0.f, 0.f, 0.f));
            return;
        }

        float ux = dx / len;
        float uy = dy / len;
        float nx = -uy;
        float ny = ux;

        std::vector<cocos2d::CCPoint> outline;
        outline.reserve(capSegs * 2 + 2);

        const float baseAngle = std::atan2(ny, nx);

        for (unsigned int i = 0; i < capSegs; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(capSegs);
            float a = baseAngle - kPi * t;
            outline.emplace_back(p2.x + cosf(a) * radius,
                                 p2.y + sinf(a) * radius);
        }

        const float baseAngleP1 = baseAngle + kPi;
        for (unsigned int i = 0; i < capSegs; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(capSegs);
            float a = baseAngleP1 - kPi * t;
            outline.emplace_back(p1.x + cosf(a) * radius,
                                 p1.y + sinf(a) * radius);
        }

        this->drawPolygon(outline.data(), static_cast<unsigned int>(outline.size()),
                          color, 0.f, cocos2d::ccc4f(0.f, 0.f, 0.f, 0.f));
    }

    // Direct triangle append without CCDrawNode::drawPolygon miter extrusion.
    void drawTriangle(cocos2d::CCPoint p1, cocos2d::CCPoint p2, cocos2d::CCPoint p3,
                      cocos2d::ccColor4F const& color) {
        if (m_nBufferCount + 3 > static_cast<int>(m_uBufferCapacity)) {
            unsigned int newCapacity = std::max(
                m_uBufferCapacity * 2u,
                static_cast<unsigned int>(m_nBufferCount + 3));
            auto* resized = static_cast<cocos2d::ccV2F_C4B_T2F*>(
                std::realloc(m_pBuffer, newCapacity * sizeof(cocos2d::ccV2F_C4B_T2F)));
            if (!resized) return;
            m_pBuffer = resized;
            m_uBufferCapacity = newCapacity;
        }
        cocos2d::ccColor4B c4b = cocos2d::ccc4BFromccc4F(color);
        auto* v = m_pBuffer + m_nBufferCount;
        v[0] = {{p1.x, p1.y}, c4b, {0.5f, 0.5f}};
        v[1] = {{p2.x, p2.y}, c4b, {0.5f, 0.5f}};
        v[2] = {{p3.x, p3.y}, c4b, {0.5f, 0.5f}};
        m_nBufferCount += 3;
        m_bDirty = true;
    }

    // Triangulates a simple (convex or concave) polygon via ear-clipping without
    // Cocos2d-x border/AA miter extrusion, avoiding spikes on duplicate or sharp vertices.
    void drawSolidPolygon(std::vector<cocos2d::CCPoint> const& inputVerts,
                          cocos2d::ccColor4F const& color) {
        std::vector<cocos2d::CCPoint> pts;
        pts.reserve(inputVerts.size());
        constexpr float kEpsSq = 1e-6f;
        for (auto const& p : inputVerts) {
            if (!pts.empty()) {
                float dx = p.x - pts.back().x;
                float dy = p.y - pts.back().y;
                if (dx * dx + dy * dy < kEpsSq) continue;
            }
            pts.push_back(p);
        }
        while (pts.size() > 1) {
            float dx = pts.front().x - pts.back().x;
            float dy = pts.front().y - pts.back().y;
            if (dx * dx + dy * dy < kEpsSq) pts.pop_back();
            else break;
        }
        if (pts.size() < 3) return;

        // Ensure counter-clockwise winding.
        double area2 = 0.0;
        for (size_t i = 0; i < pts.size(); ++i) {
            size_t j = (i + 1) % pts.size();
            area2 += static_cast<double>(pts[i].x) * pts[j].y
                   - static_cast<double>(pts[j].x) * pts[i].y;
        }
        if (std::fabs(area2) < 1e-6) return;
        if (area2 < 0.0) std::reverse(pts.begin(), pts.end());

        auto cross2 = [](cocos2d::CCPoint a, cocos2d::CCPoint b, cocos2d::CCPoint c) {
            return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        };
        auto pointInTri = [&](cocos2d::CCPoint p, cocos2d::CCPoint a,
                              cocos2d::CCPoint b, cocos2d::CCPoint c) {
            float c1 = cross2(a, b, p);
            float c2 = cross2(b, c, p);
            float c3 = cross2(c, a, p);
            return (c1 >= -1e-5f && c2 >= -1e-5f && c3 >= -1e-5f);
        };

        std::vector<int> idx(pts.size());
        for (size_t i = 0; i < pts.size(); ++i) idx[i] = static_cast<int>(i);

        float minCross = 1e-6f;
        while (idx.size() > 3) {
            bool clipped = false;
            size_t m = idx.size();
            for (size_t i = 0; i < m; ++i) {
                int iPrev = idx[(i + m - 1) % m];
                int iCurr = idx[i];
                int iNext = idx[(i + 1) % m];
                auto a = pts[iPrev], b = pts[iCurr], c = pts[iNext];
                if (cross2(a, b, c) <= minCross) continue;

                bool containsOther = false;
                for (size_t j = 0; j < m; ++j) {
                    int k = idx[j];
                    if (k == iPrev || k == iCurr || k == iNext) continue;
                    if (pointInTri(pts[k], a, b, c)) {
                        containsOther = true;
                        break;
                    }
                }
                if (containsOther) continue;

                drawTriangle(a, b, c, color);
                idx.erase(idx.begin() + static_cast<ptrdiff_t>(i));
                clipped = true;
                minCross = 1e-6f;
                break;
            }
            if (!clipped) {
                if (minCross > -1e-4f) {
                    minCross = -1e-4f;
                } else {
                    break;
                }
            }
        }
        if (idx.size() == 3) {
            drawTriangle(pts[idx[0]], pts[idx[1]], pts[idx[2]], color);
        }
    }

    // Fast spike-free filled circle using direct triangle fan (no CCDrawNode miter extrusion).
    void drawFilledCircle(cocos2d::CCPoint center, float radius,
                          cocos2d::ccColor4F const& color, unsigned int segments = 32) {
        if (radius <= 0.f || segments < 6) return;
        constexpr float kPi = 3.14159265358979323846f;
        float const step = 2.f * kPi / static_cast<float>(segments);
        cocos2d::CCPoint prev{ center.x + radius, center.y };
        for (unsigned int i = 1; i <= segments; ++i) {
            float const a = step * static_cast<float>(i);
            cocos2d::CCPoint curr{ center.x + std::cos(a) * radius, center.y + std::sin(a) * radius };
            drawTriangle(center, prev, curr, color);
            prev = curr;
        }
    }

    // Fast spike-free convex capsule between two points using direct triangle fan.
    void drawFilledCapsule(cocos2d::CCPoint p1, cocos2d::CCPoint p2, float radius,
                           cocos2d::ccColor4F const& color, unsigned int capSegs = 12) {
        radius = std::max(radius, 0.5f);
        if (capSegs < 6) capSegs = 6;
        float const dx = p2.x - p1.x;
        float const dy = p2.y - p1.y;
        float const len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.001f) {
            drawFilledCircle(p1, radius, color, capSegs * 2);
            return;
        }

        constexpr float kPi = 3.14159265358979323846f;
        float const ux = dx / len;
        float const uy = dy / len;
        float const nx = -uy;
        float const ny = ux;
        float const baseAngle = std::atan2(ny, nx);

        cocos2d::CCPoint const center{ (p1.x + p2.x) * 0.5f, (p1.y + p2.y) * 0.5f };
        std::vector<cocos2d::CCPoint> outline;
        outline.reserve(capSegs * 2 + 2);

        for (unsigned int i = 0; i <= capSegs; ++i) {
            float const a = baseAngle - kPi * (static_cast<float>(i) / static_cast<float>(capSegs));
            outline.emplace_back(p2.x + std::cos(a) * radius, p2.y + std::sin(a) * radius);
        }
        float const baseAngleP1 = baseAngle + kPi;
        for (unsigned int i = 0; i <= capSegs; ++i) {
            float const a = baseAngleP1 - kPi * (static_cast<float>(i) / static_cast<float>(capSegs));
            outline.emplace_back(p1.x + std::cos(a) * radius, p1.y + std::sin(a) * radius);
        }

        for (size_t i = 0; i < outline.size(); ++i) {
            drawTriangle(center, outline[i], outline[(i + 1) % outline.size()], color);
        }
    }

    // Continuous non-overlapping ribbon for semi-transparent strokes (e.g. highlighter).
    void drawRibbonPolyline(std::vector<cocos2d::CCPoint> const& pts, float radius,
                            cocos2d::ccColor4F const& color, unsigned int capSegs = 10) {
        if (pts.empty()) return;
        radius = std::max(radius, 0.5f);
        if (pts.size() == 1) {
            drawFilledCircle(pts.front(), radius, color, capSegs * 2);
            return;
        }

        // Deduplicate near-coincident points.
        std::vector<cocos2d::CCPoint> clean;
        clean.reserve(pts.size());
        clean.push_back(pts.front());
        for (size_t i = 1; i < pts.size(); ++i) {
            float const dx = pts[i].x - clean.back().x;
            float const dy = pts[i].y - clean.back().y;
            if (dx * dx + dy * dy > 0.25f) clean.push_back(pts[i]);
        }
        if (clean.size() == 1) {
            drawFilledCircle(clean.front(), radius, color, capSegs * 2);
            return;
        }

        size_t const n = clean.size();
        std::vector<cocos2d::CCPoint> left(n), right(n);
        for (size_t i = 0; i < n; ++i) {
            float tx = 0.f, ty = 0.f;
            if (i == 0) {
                tx = clean[1].x - clean[0].x;
                ty = clean[1].y - clean[0].y;
            } else if (i == n - 1) {
                tx = clean[n - 1].x - clean[n - 2].x;
                ty = clean[n - 1].y - clean[n - 2].y;
            } else {
                float dx1 = clean[i].x - clean[i - 1].x;
                float dy1 = clean[i].y - clean[i - 1].y;
                float l1 = std::sqrt(dx1 * dx1 + dy1 * dy1);
                float dx2 = clean[i + 1].x - clean[i].x;
                float dy2 = clean[i + 1].y - clean[i].y;
                float l2 = std::sqrt(dx2 * dx2 + dy2 * dy2);
                if (l1 > 1e-4f) { dx1 /= l1; dy1 /= l1; }
                if (l2 > 1e-4f) { dx2 /= l2; dy2 /= l2; }
                tx = dx1 + dx2;
                ty = dy1 + dy2;
                if (tx * tx + ty * ty < 1e-4f) { tx = dx2; ty = dy2; }
            }
            float const tl = std::max(1e-4f, std::sqrt(tx * tx + ty * ty));
            float const nx = -ty / tl;
            float const ny = tx / tl;
            left[i]  = cocos2d::CCPoint{ clean[i].x + nx * radius, clean[i].y + ny * radius };
            right[i] = cocos2d::CCPoint{ clean[i].x - nx * radius, clean[i].y - ny * radius };
        }

        for (size_t i = 0; i + 1 < n; ++i) {
            drawTriangle(left[i], right[i], right[i + 1], color);
            drawTriangle(left[i], right[i + 1], left[i + 1], color);
        }

        // Non-overlapping semicircular end caps.
        constexpr float kPi = 3.14159265358979323846f;
        auto drawSemiCap = [&](cocos2d::CCPoint center, cocos2d::CCPoint edgeA, float dirSign) {
            float const base = std::atan2(edgeA.y - center.y, edgeA.x - center.x);
            cocos2d::CCPoint prev = edgeA;
            for (unsigned int i = 1; i <= capSegs; ++i) {
                float const a = base + dirSign * kPi * (static_cast<float>(i) / static_cast<float>(capSegs));
                cocos2d::CCPoint curr{ center.x + std::cos(a) * radius, center.y + std::sin(a) * radius };
                drawTriangle(center, prev, curr, color);
                prev = curr;
            }
        };
        drawSemiCap(clean.front(), left.front(), +1.f);
        drawSemiCap(clean.back(), right.back(), +1.f);
    }

    void drawFilledRect(cocos2d::CCPoint p1, cocos2d::CCPoint p2,
                        cocos2d::ccColor4F const& color) {
        float const x0 = std::min(p1.x, p2.x);
        float const y0 = std::min(p1.y, p2.y);
        float const x1 = std::max(p1.x, p2.x);
        float const y1 = std::max(p1.y, p2.y);
        if (x1 - x0 < 0.1f || y1 - y0 < 0.1f) return;
        drawTriangle({ x0, y0 }, { x1, y0 }, { x1, y1 }, color);
        drawTriangle({ x0, y0 }, { x1, y1 }, { x0, y1 }, color);
    }

    // Non-overlapping 4-bar rectangle outline.
    void drawRectOutline(cocos2d::CCPoint p1, cocos2d::CCPoint p2, float thickness,
                         cocos2d::ccColor4F const& color) {
        float const x0 = std::min(p1.x, p2.x);
        float const y0 = std::min(p1.y, p2.y);
        float const x1 = std::max(p1.x, p2.x);
        float const y1 = std::max(p1.y, p2.y);
        float const t = std::max(1.f, thickness);
        float const w = x1 - x0;
        float const h = y1 - y0;
        if (w <= t * 2.f || h <= t * 2.f) {
            drawFilledRect({ x0, y0 }, { x1, y1 }, color);
            return;
        }
        drawFilledRect({ x0, y1 - t }, { x1, y1 }, color);         // top
        drawFilledRect({ x0, y0 }, { x1, y0 + t }, color);         // bottom
        drawFilledRect({ x0, y0 + t }, { x0 + t, y1 - t }, color); // left
        drawFilledRect({ x1 - t, y0 + t }, { x1, y1 - t }, color); // right
    }

    // Hollow ellipse ring (also used for circles and on-canvas brush cursors).
    void drawEllipseOutline(cocos2d::CCPoint p1, cocos2d::CCPoint p2, float thickness,
                            cocos2d::ccColor4F const& color, unsigned int segments = 48) {
        float const cx = (p1.x + p2.x) * 0.5f;
        float const cy = (p1.y + p2.y) * 0.5f;
        float const rx = std::fabs(p2.x - p1.x) * 0.5f;
        float const ry = std::fabs(p2.y - p1.y) * 0.5f;
        if (rx < 0.5f && ry < 0.5f) return;
        float const t = std::max(1.f, thickness);
        float const outRx = rx + t * 0.5f;
        float const outRy = ry + t * 0.5f;
        float const inRx = std::max(0.f, rx - t * 0.5f);
        float const inRy = std::max(0.f, ry - t * 0.5f);
        if (segments < 12) segments = 12;

        constexpr float kPi = 3.14159265358979323846f;
        float const step = 2.f * kPi / static_cast<float>(segments);
        for (unsigned int i = 0; i < segments; ++i) {
            float const a0 = step * static_cast<float>(i);
            float const a1 = step * static_cast<float>(i + 1);
            float const c0 = std::cos(a0), s0 = std::sin(a0);
            float const c1 = std::cos(a1), s1 = std::sin(a1);
            cocos2d::CCPoint o0{ cx + c0 * outRx, cy + s0 * outRy };
            cocos2d::CCPoint o1{ cx + c1 * outRx, cy + s1 * outRy };
            cocos2d::CCPoint i0{ cx + c0 * inRx,  cy + s0 * inRy };
            cocos2d::CCPoint i1{ cx + c1 * inRx,  cy + s1 * inRy };
            drawTriangle(i0, o0, o1, color);
            drawTriangle(i0, o1, i1, color);
        }
    }

    // Crisp arrow with rounded tail and triangular arrowhead.
    void drawArrow(cocos2d::CCPoint from, cocos2d::CCPoint to, float thickness,
                   cocos2d::ccColor4F const& color) {
        float const dx = to.x - from.x;
        float const dy = to.y - from.y;
        float const len = std::sqrt(dx * dx + dy * dy);
        float const half = std::max(1.f, thickness * 0.5f);
        if (len < 1.f) {
            drawFilledCircle(from, half, color, 16);
            return;
        }
        float const ux = dx / len;
        float const uy = dy / len;
        float const nx = -uy;
        float const ny = ux;

        float const headLen = std::clamp(thickness * 3.4f, 8.f, len * 0.55f);
        float const headHalfW = std::max(half * 2.5f, headLen * 0.52f);
        cocos2d::CCPoint const base{ to.x - ux * headLen, to.y - uy * headLen };

        if (len > headLen + 0.5f) {
            // Shaft quad + rounded tail cap (stops cleanly at arrowhead base).
            cocos2d::CCPoint const sL{ from.x + nx * half, from.y + ny * half };
            cocos2d::CCPoint const sR{ from.x - nx * half, from.y - ny * half };
            cocos2d::CCPoint const eL{ base.x + nx * half, base.y + ny * half };
            cocos2d::CCPoint const eR{ base.x - nx * half, base.y - ny * half };
            drawTriangle(sL, sR, eR, color);
            drawTriangle(sL, eR, eL, color);
            drawFilledCircle(from, half, color, 14);
        }

        cocos2d::CCPoint const hL{ base.x + nx * headHalfW, base.y + ny * headHalfW };
        cocos2d::CCPoint const hR{ base.x - nx * headHalfW, base.y - ny * headHalfW };
        drawTriangle(to, hL, hR, color);
    }

    // Stylized opaque mosaic/redaction block for censoring private details.
    void drawCensorBlock(cocos2d::CCPoint p1, cocos2d::CCPoint p2, float tileSize) {
        float const x0 = std::min(p1.x, p2.x);
        float const y0 = std::min(p1.y, p2.y);
        float const x1 = std::max(p1.x, p2.x);
        float const y1 = std::max(p1.y, p2.y);
        if (x1 - x0 < 1.f || y1 - y0 < 1.f) return;

        float const step = std::max(6.f, tileSize);
        int const cols = std::clamp(static_cast<int>(std::ceil((x1 - x0) / step)), 1, 28);
        int const rows = std::clamp(static_cast<int>(std::ceil((y1 - y0) / step)), 1, 28);
        float const cw = (x1 - x0) / static_cast<float>(cols);
        float const ch = (y1 - y0) / static_cast<float>(rows);

        static constexpr cocos2d::ccColor4F kPalette[4] = {
            { 0.10f, 0.11f, 0.15f, 1.f },
            { 0.16f, 0.18f, 0.23f, 1.f },
            { 0.12f, 0.14f, 0.19f, 1.f },
            { 0.08f, 0.09f, 0.12f, 1.f },
        };

        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                int const hash = ((r * 7 + c * 13) ^ (r + c * 3)) & 3;
                cocos2d::CCPoint const a{ x0 + c * cw, y0 + r * ch };
                cocos2d::CCPoint const b{ x0 + (c + 1) * cw, y0 + (r + 1) * ch };
                drawFilledRect(a, b, kPalette[hash]);
            }
        }
    }

    void draw() override {
        if (m_nBufferCount == 0 || !m_pBuffer) return;
        m_bDirty = false;

        CC_NODE_DRAW_SETUP();

        // unbind VAO and VBO before client-side arrays to isolate other draw hooks.
#if CC_TEXTURE_ATLAS_USE_VAO
        cocos2d::ccGLBindVAO(0);
#endif
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        if (auto* texture = getWhiteTexture()) {
            ccGLBindTexture2D(texture->getName());
        } else {
            ccGLBindTexture2D(0);
        }

        ccGLBlendFunc(m_sBlendFunc.src, m_sBlendFunc.dst);

        ccGLEnableVertexAttribs(kCCVertexAttribFlag_PosColorTex);

        #define kPaimonDrawNodeStride sizeof(cocos2d::ccV2F_C4B_T2F)

        glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE,
            kPaimonDrawNodeStride, &m_pBuffer[0].vertices);

        glVertexAttribPointer(kCCVertexAttrib_Color, 4, GL_UNSIGNED_BYTE, GL_TRUE,
            kPaimonDrawNodeStride, &m_pBuffer[0].colors);

        glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE,
            kPaimonDrawNodeStride, &m_pBuffer[0].texCoords);

        glDrawArrays(GL_TRIANGLES, 0, m_nBufferCount);

        CHECK_GL_ERROR_DEBUG();
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
        CC_INCREMENT_GL_DRAWS(1);
#endif

// leave the vbo unbound; later nodes bind their own. reading the previous
// binding with glgetintegerv stalls dense uis.
    }
};
