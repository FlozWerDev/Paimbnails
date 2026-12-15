#include "PaiDrawCanvasNode.hpp"

#include "../../utils/FilesystemPath.hpp"
#include "../../utils/SpriteHelper.hpp"
#include <Geode/cocos/platform/CCGL.h>
#include <algorithm>
#include <array>
#include <cmath>

using namespace geode::prelude;

namespace paidraw {

namespace {

engine::ToolKind mapTool(DrawTool t) {
    switch (t) {
        case DrawTool::Brush: return engine::ToolKind::Brush;
        case DrawTool::Marker: return engine::ToolKind::Marker;
        case DrawTool::Spray: return engine::ToolKind::Spray;
        case DrawTool::Eraser: return engine::ToolKind::Eraser;
        case DrawTool::Fill: return engine::ToolKind::Fill;
        case DrawTool::Line: return engine::ToolKind::Line;
        case DrawTool::Rect: return engine::ToolKind::Rect;
        case DrawTool::Circle: return engine::ToolKind::Circle;
        case DrawTool::Eyedropper: return engine::ToolKind::Eyedropper;
        case DrawTool::Stamp: return engine::ToolKind::Stamp;
        default: return engine::ToolKind::Pencil;
    }
}

DrawTool unmapTool(engine::ToolKind t) {
    switch (t) {
        case engine::ToolKind::Brush: return DrawTool::Brush;
        case engine::ToolKind::Marker: return DrawTool::Marker;
        case engine::ToolKind::Spray: return DrawTool::Spray;
        case engine::ToolKind::Eraser: return DrawTool::Eraser;
        case engine::ToolKind::Fill: return DrawTool::Fill;
        case engine::ToolKind::Line: return DrawTool::Line;
        case engine::ToolKind::Rect: return DrawTool::Rect;
        case engine::ToolKind::Circle: return DrawTool::Circle;
        case engine::ToolKind::Eyedropper: return DrawTool::Eyedropper;
        case engine::ToolKind::Stamp: return DrawTool::Stamp;
        default: return DrawTool::Pencil;
    }
}

engine::OpKind mapKind(DrawOpKind k) {
    switch (k) {
        case DrawOpKind::Fill: return engine::OpKind::Fill;
        case DrawOpKind::Line: return engine::OpKind::Line;
        case DrawOpKind::Rect: return engine::OpKind::Rect;
        case DrawOpKind::Circle: return engine::OpKind::Circle;
        case DrawOpKind::Stamp: return engine::OpKind::Stamp;
        case DrawOpKind::Background: return engine::OpKind::Background;
        default: return engine::OpKind::Stroke;
    }
}

DrawOpKind unmapKind(engine::OpKind k) {
    switch (k) {
        case engine::OpKind::Fill: return DrawOpKind::Fill;
        case engine::OpKind::Line: return DrawOpKind::Line;
        case engine::OpKind::Rect: return DrawOpKind::Rect;
        case engine::OpKind::Circle: return DrawOpKind::Circle;
        case engine::OpKind::Stamp: return DrawOpKind::Stamp;
        case engine::OpKind::Background: return DrawOpKind::Background;
        default: return DrawOpKind::Stroke;
    }
}

engine::Symmetry mapSym(SymmetryMode s) {
    switch (s) {
        case SymmetryMode::MirrorX: return engine::Symmetry::MirrorX;
        case SymmetryMode::MirrorY: return engine::Symmetry::MirrorY;
        case SymmetryMode::Quad: return engine::Symmetry::Quad;
        default: return engine::Symmetry::None;
    }
}

SymmetryMode unmapSym(engine::Symmetry s) {
    switch (s) {
        case engine::Symmetry::MirrorX: return SymmetryMode::MirrorX;
        case engine::Symmetry::MirrorY: return SymmetryMode::MirrorY;
        case engine::Symmetry::Quad: return SymmetryMode::Quad;
        default: return SymmetryMode::None;
    }
}

engine::Stamp mapStamp(StampKind st) {
    switch (st) {
        case StampKind::Spike: return engine::Stamp::Spike;
        case StampKind::Portal: return engine::Stamp::Portal;
        case StampKind::Star: return engine::Stamp::Star;
        case StampKind::Heart: return engine::Stamp::Heart;
        case StampKind::Arrow: return engine::Stamp::Arrow;
        default: return engine::Stamp::Cube;
    }
}

StampKind unmapStamp(engine::Stamp st) {
    switch (st) {
        case engine::Stamp::Spike: return StampKind::Spike;
        case engine::Stamp::Portal: return StampKind::Portal;
        case engine::Stamp::Star: return StampKind::Star;
        case engine::Stamp::Heart: return StampKind::Heart;
        case engine::Stamp::Arrow: return StampKind::Arrow;
        default: return StampKind::Cube;
    }
}

} // namespace

PaiDrawCanvasNode* PaiDrawCanvasNode::create() {
    auto* ret = new PaiDrawCanvasNode();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

PaiDrawCanvasNode::~PaiDrawCanvasNode() {
    CC_SAFE_RELEASE(m_texture);
}

bool PaiDrawCanvasNode::init() {
    if (!CCLayer::init()) return false;

    this->setContentSize({kCanvasWidth, kCanvasHeight});
    this->setAnchorPoint({0.5f, 0.5f});
    this->ignoreAnchorPointForPosition(false);
    this->setTouchMode(kCCTouchesOneByOne);
    this->setTouchEnabled(true);
    this->setTouchPriority(-10);

    if (auto* stencil = paimon::SpriteHelper::createRectStencil(kCanvasWidth, kCanvasHeight)) {
        m_clipper = CCClippingNode::create(stencil);
        if (m_clipper) {
            m_clipper->setContentSize({kCanvasWidth, kCanvasHeight});
            m_clipper->setAnchorPoint({0.f, 0.f});
            m_clipper->setPosition({0.f, 0.f});
            this->addChild(m_clipper, 1);
        }
    }
    CCNode* stage = m_clipper ? static_cast<CCNode*>(m_clipper) : static_cast<CCNode*>(this);

    ensureTexture();

    m_blindVeilNode = CCLayerColor::create({232, 224, 206, 255}, kCanvasWidth, kCanvasHeight);
    m_blindVeilNode->setPosition({0.f, 0.f});
    m_blindVeilNode->setVisible(false);
    stage->addChild(m_blindVeilNode, 2);

    auto* veilText = CCLabelBMFont::create("BLIND MODE - TRUST YOUR HAND!", "goldFont.fnt");
    veilText->setScale(0.45f);
    veilText->setOpacity(110);
    veilText->setPosition({kCanvasWidth * 0.5f, kCanvasHeight * 0.5f});
    m_blindVeilNode->addChild(veilText);

    m_guideNode = PaimonDrawNode::create();
    stage->addChild(m_guideNode, 3);

    m_previewNode = PaimonDrawNode::create();
    stage->addChild(m_previewNode, 4);

    m_remoteNode = PaimonDrawNode::create();
    stage->addChild(m_remoteNode, 5);

    m_remoteLabelLayer = CCNode::create();
    m_remoteLabelLayer->setContentSize({kCanvasWidth, kCanvasHeight});
    stage->addChild(m_remoteLabelLayer, 6);

    m_reactionLayer = CCNode::create();
    m_reactionLayer->setContentSize({kCanvasWidth, kCanvasHeight});
    stage->addChild(m_reactionLayer, 7);

    syncTexture();
    this->scheduleUpdate();
    return true;
}

void PaiDrawCanvasNode::ensureTexture() {
    if (m_texture && m_texture->getName() != 0) return;
    CC_SAFE_RELEASE(m_texture);
    m_texture = new CCTexture2D();
    uint8_t const* rgba = m_engine.compositeToRGBA();
    if (!m_texture->initWithData(
            rgba,
            kCCTexture2DPixelFormat_RGBA8888,
            engine::kPixelW,
            engine::kPixelH,
            {static_cast<float>(engine::kPixelW), static_cast<float>(engine::kPixelH)})) {
        CC_SAFE_RELEASE(m_texture);
        return;
    }
    ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    m_texture->setTexParameters(&params);

    CCNode* stage = m_clipper ? static_cast<CCNode*>(m_clipper) : static_cast<CCNode*>(this);
    if (!m_sprite) {
        m_sprite = CCSprite::createWithTexture(m_texture);
        m_sprite->setAnchorPoint({0.f, 0.f});
        m_sprite->setPosition({0.f, 0.f});
        stage->addChild(m_sprite, 1);
    } else {
        m_sprite->setTexture(m_texture);
    }
    // Compensate for CC_CONTENT_SCALE_FACTOR() on Medium/High GD graphics settings
    auto const sprSz = m_sprite->getContentSize();
    if (sprSz.width > 0.f && sprSz.height > 0.f) {
        m_sprite->setScaleX(kCanvasWidth / sprSz.width);
        m_sprite->setScaleY(kCanvasHeight / sprSz.height);
    }
    m_engine.markAllDirty();
}

void PaiDrawCanvasNode::syncTexture() {
    ensureTexture();
    if (!m_texture || m_texture->getName() == 0) return;
    uint8_t const* rgba = m_engine.compositeToRGBA();
    auto dirty = m_engine.consumeDirtyRect();
    if (dirty.empty()) return;

    int minY = std::clamp(dirty.minY, 0, engine::kPixelH - 1);
    int maxY = std::clamp(dirty.maxY, minY, engine::kPixelH - 1);
    int stripH = (maxY - minY) + 1;
    uint8_t const* stripPtr = rgba + static_cast<size_t>(minY) * engine::kPixelW * 4;

    // Upload full-width horizontal strip only (GLES2 & desktop GL compatible, no GL_UNPACK_ROW_LENGTH).
    ccGLBindTexture2D(m_texture->getName());
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, minY, engine::kPixelW, stripH, GL_RGBA, GL_UNSIGNED_BYTE, stripPtr);
}

void PaiDrawCanvasNode::update(float dt) {
    if (m_animPlaying) {
        m_animAccum += dt;
        float step = 1.f / static_cast<float>(std::max(1, m_animFps));
        if (m_animAccum >= step) {
            m_animAccum = std::fmod(m_animAccum, step);
            int nextF = (m_engine.activeFrame() + 1) % engine::kMaxFrames;
            m_engine.setActiveFrame(nextF);
            if (m_onFrameChanged) m_onFrameChanged(nextF);
        }
    }

    if (m_drawing && m_onLiveStroke && !m_activePoints.empty()) {
        m_liveEmitAccum += dt;
        if (m_liveEmitAccum >= 0.055f) {
            m_liveEmitAccum = 0.f;
            m_onLiveStroke(m_activePoints, m_activePoints.back());
        }
    }

    if (m_blindVeil && !m_blindTrail.empty()) {
        for (auto& pt : m_blindTrail) pt.life -= dt;
        m_blindTrail.erase(
            std::remove_if(m_blindTrail.begin(), m_blindTrail.end(), [](BlindTrailPt const& b) { return b.life <= 0.f; }),
            m_blindTrail.end()
        );
        rebuildPreviewOverlay();
    }

    syncTexture();
}

engine::RasterOp PaiDrawCanvasNode::toEngineOp(DrawOp const& op) {
    engine::RasterOp out;
    out.opId = op.opId;
    out.authorId = op.authorId;
    out.frame = op.frame;
    out.layer = op.layer;
    out.kind = mapKind(op.kind);
    out.tool = mapTool(op.tool);
    out.symmetry = mapSym(op.symmetry);
    out.stamp = mapStamp(op.stampId);
    out.color = {op.color.r, op.color.g, op.color.b};
    out.size = op.size;
    out.opacity = op.opacity;
    out.filled = op.filled;
    out.seed = op.seed;
    out.points.reserve(op.points.size());
    for (auto const& p : op.points) {
        out.points.push_back({p.x, p.y});
    }
    return out;
}

DrawOp PaiDrawCanvasNode::fromEngineOp(engine::RasterOp const& op) {
    DrawOp out;
    out.opId = op.opId;
    out.authorId = op.authorId;
    out.frame = op.frame;
    out.layer = op.layer;
    out.kind = unmapKind(op.kind);
    out.tool = unmapTool(op.tool);
    out.symmetry = unmapSym(op.symmetry);
    out.stampId = unmapStamp(op.stamp);
    out.color = {op.color.r, op.color.g, op.color.b};
    out.size = op.size;
    out.opacity = op.opacity;
    out.filled = op.filled;
    out.seed = op.seed;
    out.points.reserve(op.points.size());
    for (auto const& p : op.points) {
        out.points.push_back({p.x, p.y});
    }
    return out;
}

void PaiDrawCanvasNode::clearAll() {
    m_engine.resetAll();
    syncTexture();
}

void PaiDrawCanvasNode::clearFrame(int frame) {
    m_engine.clearFrame(frame);
    syncTexture();
}

void PaiDrawCanvasNode::setOps(std::vector<DrawOp> const& ops) {
    std::vector<engine::RasterOp> rOps;
    rOps.reserve(ops.size());
    for (auto const& op : ops) rOps.push_back(toEngineOp(op));
    if (m_engine.setOps(rOps)) {
        syncTexture();
    }
}

void PaiDrawCanvasNode::applyOp(DrawOp const& op) {
    m_engine.applyOp(toEngineOp(op));
    syncTexture();
}

void PaiDrawCanvasNode::removeOpById(uint64_t opId) {
    if (m_engine.removeOpById(opId)) {
        syncTexture();
    }
}

void PaiDrawCanvasNode::removeOpsByIds(std::vector<uint64_t> const& opIds) {
    if (m_engine.removeOpsByIds(opIds)) {
        syncTexture();
    }
}

std::vector<DrawOp> PaiDrawCanvasNode::exportOps() const {
    std::vector<DrawOp> out;
    for (auto const& rop : m_engine.ops()) out.push_back(fromEngineOp(rop));
    return out;
}

std::vector<DrawOp> PaiDrawCanvasNode::exportFrameOps(int frame) const {
    std::vector<DrawOp> out;
    for (auto const& rop : m_engine.opsForFrame(frame)) out.push_back(fromEngineOp(rop));
    return out;
}

bool PaiDrawCanvasNode::canUndo() const { return m_engine.canUndo(); }
bool PaiDrawCanvasNode::canRedo() const { return m_engine.canRedo(); }

void PaiDrawCanvasNode::undoLocal() {
    if (m_engine.undoLast() != 0) syncTexture();
}

void PaiDrawCanvasNode::redoLocal() {
    if (m_engine.redoLast()) syncTexture();
}

void PaiDrawCanvasNode::setTool(DrawTool tool) {
    m_tool = tool;
}

void PaiDrawCanvasNode::setSymmetry(SymmetryMode sym) {
    m_symmetry = sym;
    rebuildGuideOverlay();
}

void PaiDrawCanvasNode::setLayerVisible(int layer, bool visible) {
    m_engine.setLayerVisible(layer, visible);
    syncTexture();
}

bool PaiDrawCanvasNode::getLayerVisible(int layer) const {
    return m_engine.layerVisible(layer);
}

void PaiDrawCanvasNode::setActiveFrame(int frame) {
    m_engine.setActiveFrame(frame);
    syncTexture();
}

void PaiDrawCanvasNode::setOnionSkin(bool enabled) {
    m_engine.setOnionSkin(enabled);
    syncTexture();
}

void PaiDrawCanvasNode::setShowGrid(bool show) {
    m_showGrid = show;
    rebuildGuideOverlay();
}

void PaiDrawCanvasNode::setBlindVeil(bool blind) {
    m_blindVeil = blind;
    if (m_blindVeilNode) m_blindVeilNode->setVisible(blind);
    if (!blind) m_blindTrail.clear();
    rebuildPreviewOverlay();
}

void PaiDrawCanvasNode::setBackgroundColor(cocos2d::ccColor3B bg) {
    m_engine.setBackgroundColor({bg.r, bg.g, bg.b});
    syncTexture();
}

void PaiDrawCanvasNode::setPlayingAnimation(bool playing, int fps) {
    m_animPlaying = playing;
    m_animFps = std::clamp(fps, 1, 24);
    m_animAccum = 0.f;
}

void PaiDrawCanvasNode::setCallbacks(
    std::function<void(DrawOp const&)> onCommitOp,
    std::function<void(std::vector<Vec2f> const&, Vec2f)> onLiveStroke,
    std::function<void(cocos2d::ccColor3B)> onColorPicked,
    std::function<void(int)> onFrameChanged
) {
    m_onCommitOp = std::move(onCommitOp);
    m_onLiveStroke = std::move(onLiveStroke);
    m_onColorPicked = std::move(onColorPicked);
    m_onFrameChanged = std::move(onFrameChanged);
}

CCPoint PaiDrawCanvasNode::toCanvasCCPoint(Vec2f p) const {
    return {p.x, kCanvasHeight - p.y};
}

Vec2f PaiDrawCanvasNode::touchToEnginePoint(CCTouch* touch) {
    CCPoint local = this->convertToNodeSpace(touch->getLocation());
    float ex = std::clamp(local.x * (static_cast<float>(engine::kPixelW) / kCanvasWidth), 0.f, static_cast<float>(engine::kPixelW));
    float ey = std::clamp((kCanvasHeight - local.y) * (static_cast<float>(engine::kPixelH) / kCanvasHeight), 0.f, static_cast<float>(engine::kPixelH));
    return {ex, ey};
}

bool PaiDrawCanvasNode::isPointInside(CCTouch* touch) {
    if (!touch) return false;
    CCPoint local = this->convertToNodeSpace(touch->getLocation());
    return local.x >= 0.f && local.x <= kCanvasWidth && local.y >= 0.f && local.y <= kCanvasHeight;
}

void PaiDrawCanvasNode::rebuildGuideOverlay() {
    if (!m_guideNode) return;
    m_guideNode->clear();

    if (m_showGrid) {
        ccColor4F const gridCol{0.35f, 0.55f, 0.85f, 0.22f};
        for (float x = 32.f; x < kCanvasWidth; x += 32.f) {
            m_guideNode->drawSegment({x, 0.f}, {x, kCanvasHeight}, 0.6f, gridCol);
        }
        for (float y = 32.f; y < kCanvasHeight; y += 32.f) {
            m_guideNode->drawSegment({0.f, y}, {kCanvasWidth, y}, 0.6f, gridCol);
        }
    }

    if (m_symmetry == SymmetryMode::MirrorX || m_symmetry == SymmetryMode::Quad) {
        m_guideNode->drawSegment({kCanvasWidth * 0.5f, 0.f}, {kCanvasWidth * 0.5f, kCanvasHeight}, 1.f, {0.95f, 0.45f, 0.2f, 0.45f});
    }
    if (m_symmetry == SymmetryMode::MirrorY || m_symmetry == SymmetryMode::Quad) {
        m_guideNode->drawSegment({0.f, kCanvasHeight * 0.5f}, {kCanvasWidth, kCanvasHeight * 0.5f}, 1.f, {0.2f, 0.7f, 0.95f, 0.45f});
    }
}

void PaiDrawCanvasNode::rebuildPreviewOverlay() {
    if (!m_previewNode) return;
    m_previewNode->clear();

    if (m_blindVeil && !m_blindTrail.empty()) {
        for (size_t i = 0; i + 1 < m_blindTrail.size(); ++i) {
            float alpha = std::clamp(m_blindTrail[i].life / 0.35f, 0.f, 1.f) * 0.55f;
            m_previewNode->drawFilledCapsule(
                toCanvasCCPoint(m_blindTrail[i].p),
                toCanvasCCPoint(m_blindTrail[i + 1].p),
                std::max(1.5f, m_size * 0.4f),
                {0.25f, 0.25f, 0.3f, alpha}
            );
        }
        return;
    }

    if (!m_drawing || m_activePoints.empty()) return;

    ccColor4F col{
        static_cast<float>(m_color.r) / 255.f,
        static_cast<float>(m_color.g) / 255.f,
        static_cast<float>(m_color.b) / 255.f,
        std::clamp(m_opacity, 0.15f, 0.9f)
    };
    if (m_tool == DrawTool::Eraser) {
        col = {0.88f, 0.9f, 0.95f, 0.75f};
    }

    auto mirrorVec = [](Vec2f p, int pass) -> Vec2f {
        switch (pass) {
            case 1: return {kCanvasWidth - p.x, p.y};
            case 2: return {p.x, kCanvasHeight - p.y};
            case 3: return {kCanvasWidth - p.x, kCanvasHeight - p.y};
            default: return p;
        }
    };

    std::array<int, 4> passes{0, -1, -1, -1};
    int passCount = 1;
    if (m_symmetry == SymmetryMode::MirrorX) { passes[1] = 1; passCount = 2; }
    else if (m_symmetry == SymmetryMode::MirrorY) { passes[1] = 2; passCount = 2; }
    else if (m_symmetry == SymmetryMode::Quad) { passes[1] = 1; passes[2] = 2; passes[3] = 3; passCount = 4; }

    for (int pi = 0; pi < passCount; ++pi) {
        int pass = passes[pi];
        if (m_tool == DrawTool::Line && m_activePoints.size() >= 2) {
            m_previewNode->drawFilledCapsule(
                toCanvasCCPoint(mirrorVec(m_activePoints.front(), pass)),
                toCanvasCCPoint(mirrorVec(m_activePoints.back(), pass)),
                std::max(1.f, m_size * 0.5f),
                col
            );
        } else if (m_tool == DrawTool::Rect && m_activePoints.size() >= 2) {
            CCPoint a = toCanvasCCPoint(mirrorVec(m_activePoints.front(), pass));
            CCPoint b = toCanvasCCPoint(mirrorVec(m_activePoints.back(), pass));
            float x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x);
            float y0 = std::min(a.y, b.y), y1 = std::max(a.y, b.y);
            if (m_filled) {
                std::vector<CCPoint> poly{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
                m_previewNode->drawSolidPolygon(poly, col);
            } else {
                float half = std::max(1.f, m_size * 0.5f);
                m_previewNode->drawFilledCapsule({x0, y0}, {x1, y0}, half, col);
                m_previewNode->drawFilledCapsule({x1, y0}, {x1, y1}, half, col);
                m_previewNode->drawFilledCapsule({x1, y1}, {x0, y1}, half, col);
                m_previewNode->drawFilledCapsule({x0, y1}, {x0, y0}, half, col);
            }
        } else if (m_tool == DrawTool::Circle && m_activePoints.size() >= 2) {
            CCPoint c = toCanvasCCPoint(mirrorVec(m_activePoints.front(), pass));
            CCPoint e = toCanvasCCPoint(mirrorVec(m_activePoints.back(), pass));
            float r = std::max(1.f, std::hypot(e.x - c.x, e.y - c.y));
            if (m_filled) {
                m_previewNode->drawFilledCircle(c, r, col, 36);
            } else {
                float half = std::max(1.f, m_size * 0.5f);
                constexpr int kSegs = 36;
                for (int i = 0; i < kSegs; ++i) {
                    float a0 = (2.f * 3.14159265f * i) / kSegs;
                    float a1 = (2.f * 3.14159265f * (i + 1)) / kSegs;
                    m_previewNode->drawFilledCapsule(
                        {c.x + std::cos(a0) * r, c.y + std::sin(a0) * r},
                        {c.x + std::cos(a1) * r, c.y + std::sin(a1) * r},
                        half, col
                    );
                }
            }
        } else if (m_tool == DrawTool::Spray) {
            uint32_t rng = m_strokeSeed ^ static_cast<uint32_t>(pass * 2654435761u);
            float radius = std::max(4.f, m_size * 1.5f);
            ccColor4F dotCol = col;
            dotCol.a *= 0.65f;
            for (auto const& rawPt : m_activePoints) {
                Vec2f mp = mirrorVec(rawPt, pass);
                for (int d = 0; d < 8; ++d) {
                    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                    float ang = static_cast<float>(rng & 0xFFFFu) / 65535.f * 6.2831853f;
                    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                    float dist = std::sqrt(static_cast<float>(rng & 0xFFFFu) / 65535.f) * radius;
                    CCPoint dp = toCanvasCCPoint({mp.x + std::cos(ang) * dist, mp.y + std::sin(ang) * dist});
                    m_previewNode->drawFilledCircle(dp, 1.3f, dotCol, 6);
                }
            }
        } else if (m_tool == DrawTool::Pencil || m_tool == DrawTool::Brush || m_tool == DrawTool::Marker || m_tool == DrawTool::Eraser) {
            std::vector<CCPoint> ccPts;
            ccPts.reserve(m_activePoints.size());
            for (auto const& p : m_activePoints) ccPts.push_back(toCanvasCCPoint(mirrorVec(p, pass)));
            m_previewNode->drawRibbonPolyline(ccPts, std::max(0.8f, m_size * 0.5f), col);
        }
    }
}

void PaiDrawCanvasNode::setLiveStrokes(std::vector<LiveStrokeCursor> const& live) {
    m_liveStrokes = live;
    rebuildRemoteOverlay();
}

void PaiDrawCanvasNode::rebuildRemoteOverlay() {
    if (!m_remoteNode || !m_remoteLabelLayer) return;
    m_remoteNode->clear();
    m_remoteLabelLayer->removeAllChildrenWithCleanup(true);

    if (m_blindVeil) return;

    for (auto const& ls : m_liveStrokes) {
        ccColor4F col{
            static_cast<float>(ls.color.r) / 255.f,
            static_cast<float>(ls.color.g) / 255.f,
            static_cast<float>(ls.color.b) / 255.f,
            0.7f
        };
        if (ls.points.size() >= 2) {
            std::vector<CCPoint> pts;
            pts.reserve(ls.points.size());
            for (auto const& p : ls.points) pts.push_back(toCanvasCCPoint(p));
            m_remoteNode->drawRibbonPolyline(pts, std::max(1.f, ls.size * 0.45f), col);
        }
        CCPoint cur = toCanvasCCPoint({ls.x, ls.y});
        m_remoteNode->drawFilledCircle(cur, 4.f, {1.f, 0.85f, 0.2f, 0.9f});

        if (!ls.authorName.empty()) {
            auto* tag = CCLabelBMFont::create(ls.authorName.c_str(), "goldFont.fnt");
            tag->setScale(0.28f);
            tag->setPosition({std::clamp(cur.x + 12.f, 20.f, kCanvasWidth - 20.f), std::clamp(cur.y + 12.f, 12.f, kCanvasHeight - 12.f)});
            m_remoteLabelLayer->addChild(tag);
        }
    }
}

void PaiDrawCanvasNode::spawnReaction(std::string const& kind, std::string const& senderName) {
    if (!m_reactionLayer) return;
    char const* spriteName = "paim_draw_react_fire.png"_spr;
    if (kind == "star") spriteName = "paim_draw_react_star.png"_spr;
    else if (kind == "laugh") spriteName = "paim_draw_react_laugh.png"_spr;

    auto* holder = CCNode::create();
    float startX = 70.f + static_cast<float>((std::rand() % 370));
    holder->setPosition({startX, 34.f});
    holder->setScale(0.1f);

    if (auto* spr = paimon::SpriteHelper::safeCreateWithFrameName(spriteName)) {
        float maxDim = std::max(spr->getContentSize().width, spr->getContentSize().height);
        if (maxDim > 0.f) spr->setScale(32.f / maxDim);
        holder->addChild(spr);
    } else if (auto* spr2 = CCSprite::create(spriteName)) {
        float maxDim = std::max(spr2->getContentSize().width, spr2->getContentSize().height);
        if (maxDim > 0.f) spr2->setScale(32.f / maxDim);
        holder->addChild(spr2);
    }

    if (!senderName.empty()) {
        auto* lbl = CCLabelBMFont::create(senderName.c_str(), "goldFont.fnt");
        lbl->setScale(0.28f);
        lbl->setPosition({0.f, -20.f});
        holder->addChild(lbl);
    }

    m_reactionLayer->addChild(holder);
    float driftX = static_cast<float>((std::rand() % 60) - 30);
    holder->runAction(CCSequence::create(
        CCEaseBackOut::create(CCScaleTo::create(0.22f, 1.0f)),
        CCSpawn::create(
            CCMoveBy::create(1.5f, {driftX, 165.f}),
            CCFadeOut::create(1.5f),
            nullptr
        ),
        CCRemoveSelf::create(),
        nullptr
    ));
}

bool PaiDrawCanvasNode::exportToPng(std::filesystem::path const& outPath) {
    std::error_code ec;
    if (!outPath.parent_path().empty()) {
        std::filesystem::create_directories(outPath.parent_path(), ec);
        if (ec) return false;
    }
    // Temporarily disable onion skin during export so ghost frames aren't baked into PNG
    bool prevOnion = m_engine.onionSkin();
    if (prevOnion) m_engine.setOnionSkin(false);
    uint8_t const* rgba = m_engine.compositeToRGBA();
    auto* img = new CCImage();
    bool ok = img->initWithImageData(
        const_cast<uint8_t*>(rgba),
        engine::kPixelW * engine::kPixelH * 4,
        CCImage::kFmtRawData,
        engine::kPixelW,
        engine::kPixelH,
        8
    );
    bool saved = false;
    if (ok) {
        saved = img->saveToFile(paimon::paths::toUtf8(outPath).c_str(), false);
    }
    img->release();
    if (prevOnion) {
        m_engine.setOnionSkin(true);
        syncTexture();
    }
    return saved;
}

bool PaiDrawCanvasNode::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (m_readOnly || m_animPlaying || !this->isVisible() || !isPointInside(touch)) return false;

    Vec2f pt = touchToEnginePoint(touch);

    if (m_tool == DrawTool::Eyedropper) {
        auto picked = m_engine.samplePixel(static_cast<int>(pt.x), static_cast<int>(pt.y));
        m_color = {picked.r, picked.g, picked.b};
        if (m_onColorPicked) m_onColorPicked(m_color);
        return true;
    }

    if (m_tool == DrawTool::Fill) {
        DrawOp op;
        op.opId = m_nextLocalOpId++;
        op.frame = m_engine.activeFrame();
        op.layer = m_activeLayer;
        op.kind = DrawOpKind::Fill;
        op.tool = DrawTool::Fill;
        op.symmetry = m_symmetry;
        op.color = m_color;
        op.opacity = m_opacity;
        op.points = {pt};
        m_engine.applyOp(toEngineOp(op));
        syncTexture();
        if (m_onCommitOp) m_onCommitOp(op);
        return true;
    }

    if (m_tool == DrawTool::Stamp) {
        DrawOp op;
        op.opId = m_nextLocalOpId++;
        op.frame = m_engine.activeFrame();
        op.layer = m_activeLayer;
        op.kind = DrawOpKind::Stamp;
        op.tool = DrawTool::Stamp;
        op.symmetry = m_symmetry;
        op.stampId = m_stamp;
        op.color = m_color;
        op.size = m_size;
        op.opacity = m_opacity;
        op.points = {pt};
        m_engine.applyOp(toEngineOp(op));
        syncTexture();
        if (m_onCommitOp) m_onCommitOp(op);
        return true;
    }

    m_drawing = true;
    m_strokeSeed = static_cast<uint32_t>(nowMs() & 0x7FFFFFFFu) | 1u;
    m_liveEmitAccum = 0.f;
    m_activePoints.clear();
    m_activePoints.push_back(pt);
    if (m_blindVeil) m_blindTrail.push_back({pt, 0.35f});
    rebuildPreviewOverlay();
    return true;
}

void PaiDrawCanvasNode::ccTouchMoved(CCTouch* touch, CCEvent*) {
    if (!m_drawing || m_readOnly) return;
    Vec2f pt = touchToEnginePoint(touch);
    if (!m_activePoints.empty()) {
        float dist = std::hypot(pt.x - m_activePoints.back().x, pt.y - m_activePoints.back().y);
        if (dist < 1.5f) return;
    }

    if (m_tool == DrawTool::Line || m_tool == DrawTool::Rect || m_tool == DrawTool::Circle) {
        if (m_activePoints.size() >= 2) m_activePoints.back() = pt;
        else m_activePoints.push_back(pt);
    } else {
        m_activePoints.push_back(pt);
        if (m_blindVeil) m_blindTrail.push_back({pt, 0.35f});
        // Flush long freehand strokes in chunks of 100 points so nothing ever overflows limits.
        if (m_activePoints.size() >= 100) {
            DrawOp chunk;
            chunk.opId = m_nextLocalOpId++;
            chunk.frame = m_engine.activeFrame();
            chunk.layer = m_activeLayer;
            chunk.kind = DrawOpKind::Stroke;
            chunk.tool = m_tool;
            chunk.symmetry = m_symmetry;
            chunk.color = m_color;
            chunk.size = m_size;
            chunk.opacity = m_opacity;
            chunk.seed = m_strokeSeed++;
            chunk.points = m_activePoints;
            m_engine.applyOp(toEngineOp(chunk));
            syncTexture();
            if (m_onCommitOp) m_onCommitOp(chunk);
            Vec2f last = m_activePoints.back();
            m_activePoints.clear();
            m_activePoints.push_back(last);
        }
    }
    rebuildPreviewOverlay();
}

void PaiDrawCanvasNode::ccTouchEnded(CCTouch* touch, CCEvent*) {
    if (!m_drawing) return;
    Vec2f pt = touchToEnginePoint(touch);
    if (m_tool == DrawTool::Line || m_tool == DrawTool::Rect || m_tool == DrawTool::Circle) {
        if (m_activePoints.size() >= 2) m_activePoints.back() = pt;
        else m_activePoints.push_back(pt);
    } else if (!m_activePoints.empty()) {
        float dist = std::hypot(pt.x - m_activePoints.back().x, pt.y - m_activePoints.back().y);
        if (dist >= 1.f) m_activePoints.push_back(pt);
    }

    m_drawing = false;

    if (!m_activePoints.empty()) {
        DrawOp op;
        op.opId = m_nextLocalOpId++;
        op.frame = m_engine.activeFrame();
        op.layer = m_activeLayer;
        op.tool = m_tool;
        op.symmetry = m_symmetry;
        op.color = m_color;
        op.size = m_size;
        op.opacity = m_opacity;
        op.filled = m_filled;
        op.seed = m_strokeSeed;
        op.points = m_activePoints;

        if (m_tool == DrawTool::Line) op.kind = DrawOpKind::Line;
        else if (m_tool == DrawTool::Rect) op.kind = DrawOpKind::Rect;
        else if (m_tool == DrawTool::Circle) op.kind = DrawOpKind::Circle;
        else op.kind = DrawOpKind::Stroke;

        m_engine.applyOp(toEngineOp(op));
        syncTexture();
        if (m_onCommitOp) m_onCommitOp(op);
    }

    m_activePoints.clear();
    rebuildPreviewOverlay();
}

void PaiDrawCanvasNode::ccTouchCancelled(CCTouch* touch, CCEvent* event) {
    ccTouchEnded(touch, event);
}

} // namespace paidraw
