#include "FeedbackPopup.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../emotes/ui/EmoteAutocomplete.hpp"
#include "../../emotes/ui/EmoteButton.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/cocos/extensions/GUI/CCControlExtension/CCScale9Sprite.h>
#include <Geode/cocos/misc_nodes/CCRenderTexture.h>
#include <Geode/ui/BasedButtonSprite.hpp>

#include <algorithm>
#include <cmath>
#include <fmt/format.h>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::feedback {

namespace {

// on-screen radius presets (pt), scaled into screenshot pixel space per stroke.
constexpr float kBrushScreenRadius[] = { 1.6f, 3.0f, 5.2f, 8.5f };
constexpr char const* kBrushLabels[] = { "XS", "S", "M", "L" };
constexpr int kSizeCount = 4;
constexpr float kHighlighterWidthMult = 2.3f;
constexpr float kHighlighterAlpha = 0.40f;
constexpr float kEraserScale = 2.0f;
constexpr size_t kMaxChars = 600;
constexpr size_t kMaxHistory = 50;
constexpr int kMaxExportDim = 1280;

// 10 curated high-contrast colors arranged in 2 rows of 5.
ccColor4F const kPalette[] = {
    { 1.00f, 0.28f, 0.28f, 1.f }, // Red
    { 1.00f, 0.58f, 0.20f, 1.f }, // Orange
    { 1.00f, 0.85f, 0.24f, 1.f }, // Yellow
    { 0.30f, 0.88f, 0.38f, 1.f }, // Green
    { 0.22f, 0.84f, 1.00f, 1.f }, // Cyan
    { 0.32f, 0.50f, 1.00f, 1.f }, // Blue
    { 0.72f, 0.42f, 1.00f, 1.f }, // Purple
    { 1.00f, 0.38f, 0.76f, 1.f }, // Pink
    { 0.97f, 0.97f, 0.99f, 1.f }, // White
    { 0.11f, 0.12f, 0.15f, 1.f }, // Ink Dark
};
constexpr int kPaletteCount = static_cast<int>(sizeof(kPalette) / sizeof(kPalette[0]));

struct CategorySpec {
    char const* id;
    char const* locKey;
    paimon::ui::Btn activeSkin;
};

constexpr CategorySpec kCategories[] = {
    { "bug",   "feedback.cat_bug",   paimon::ui::Btn::Red  },
    { "idea",  "feedback.cat_idea",  paimon::ui::Btn::Cyan },
    { "ui",    "feedback.cat_ui",    paimon::ui::Btn::Pink },
    { "other", "feedback.cat_other", paimon::ui::Btn::Blue },
};
constexpr int kCategoryCount = 4;

struct ToolSpec {
    char const* locKey;
    char const* hintKey;
    paimon::ui::Btn activeSkin;
};

constexpr ToolSpec kTools[] = {
    { "feedback.tool_pencil",      "feedback.hint_pencil",      paimon::ui::Btn::Green },
    { "feedback.tool_highlighter", "feedback.hint_highlighter", paimon::ui::Btn::Cyan  },
    { "feedback.tool_arrow",       "feedback.hint_arrow",       paimon::ui::Btn::Blue  },
    { "feedback.tool_box",         "feedback.hint_box",         paimon::ui::Btn::Blue  },
    { "feedback.tool_circle",      "feedback.hint_circle",      paimon::ui::Btn::Pink  },
    { "feedback.tool_censor",      "feedback.hint_censor",      paimon::ui::Btn::Pink  },
    { "feedback.tool_eraser",      "feedback.hint_eraser",      paimon::ui::Btn::Red   },
};
constexpr int kToolCount = 7;

ccColor3B toColor3B(ccColor4F const& c) {
    return {
        static_cast<GLubyte>(std::clamp(c.r, 0.f, 1.f) * 255.f),
        static_cast<GLubyte>(std::clamp(c.g, 0.f, 1.f) * 255.f),
        static_cast<GLubyte>(std::clamp(c.b, 0.f, 1.f) * 255.f),
    };
}

std::string loc(char const* key) {
    return Localization::get().getString(key);
}

float spriteMaxDim(CCSprite* sprite) {
    if (!sprite) return 1.f;
    auto size = sprite->getContentSize();
    return std::max(1.f, std::max(size.width, size.height));
}

// Quadratic midpoint Chaikin smoothing for freehand polylines: turns sharp fast
// pointer samples into silky organic curves while keeping endpoints exact.
std::vector<CCPoint> smoothPolyline(std::vector<CCPoint> const& pts) {
    if (pts.size() <= 2) return pts;
    std::vector<CCPoint> out;
    out.reserve(pts.size() * 3);
    out.push_back(pts.front());

    for (size_t i = 1; i + 1 < pts.size(); ++i) {
        CCPoint const& p0 = (i == 1)
            ? pts[0]
            : CCPoint{ (pts[i - 1].x + pts[i].x) * 0.5f, (pts[i - 1].y + pts[i].y) * 0.5f };
        CCPoint const& ctrl = pts[i];
        CCPoint const& p2 = (i + 2 == pts.size())
            ? pts[i + 1]
            : CCPoint{ (pts[i].x + pts[i + 1].x) * 0.5f, (pts[i].y + pts[i + 1].y) * 0.5f };

        // Adaptive subdivisions based on chord length so curves stay round without excess verts.
        float const dx = p2.x - p0.x;
        float const dy = p2.y - p0.y;
        float const chord = std::sqrt(dx * dx + dy * dy);
        int const steps = std::clamp(static_cast<int>(chord / 10.f) + 2, 2, 6);
        for (int s = 1; s <= steps; ++s) {
            float const t = static_cast<float>(s) / static_cast<float>(steps);
            float const u = 1.f - t;
            float const x = u * u * p0.x + 2.f * u * t * ctrl.x + t * t * p2.x;
            float const y = u * u * p0.y + 2.f * u * t * ctrl.y + t * t * p2.y;
            out.emplace_back(x, y);
        }
    }
    if (out.back().x != pts.back().x || out.back().y != pts.back().y) {
        out.push_back(pts.back());
    }
    return out;
}

float pointToSegmentDistSq(CCPoint const& p, CCPoint const& a, CCPoint const& b) {
    float const abx = b.x - a.x;
    float const aby = b.y - a.y;
    float const lenSq = abx * abx + aby * aby;
    if (lenSq < 1e-6f) {
        float const dx = p.x - a.x;
        float const dy = p.y - a.y;
        return dx * dx + dy * dy;
    }
    float t = ((p.x - a.x) * abx + (p.y - a.y) * aby) / lenSq;
    t = std::clamp(t, 0.f, 1.f);
    float const projX = a.x + t * abx;
    float const projY = a.y + t * aby;
    float const dx = p.x - projX;
    float const dy = p.y - projY;
    return dx * dx + dy * dy;
}

bool hitTestShape(FeedbackStroke const& stroke, CCPoint const& center, float eraseRadius) {
    if (stroke.points.size() < 2) return false;
    CCPoint const& p0 = stroke.points.front();
    CCPoint const& p1 = stroke.points.back();
    float const tol = eraseRadius + std::max(stroke.radius, 2.f);
    float const tolSq = tol * tol;

    switch (stroke.kind) {
        case StrokeKind::Arrow: {
            if (pointToSegmentDistSq(center, p0, p1) <= tolSq) return true;
            // Also hit arrowhead area around tip.
            float const dx = center.x - p1.x;
            float const dy = center.y - p1.y;
            float const headTol = eraseRadius + stroke.radius * 3.5f;
            return (dx * dx + dy * dy) <= headTol * headTol;
        }
        case StrokeKind::Rect: {
            float const x0 = std::min(p0.x, p1.x), x1 = std::max(p0.x, p1.x);
            float const y0 = std::min(p0.y, p1.y), y1 = std::max(p0.y, p1.y);
            CCPoint bl{ x0, y0 }, br{ x1, y0 }, tr{ x1, y1 }, tl{ x0, y1 };
            return pointToSegmentDistSq(center, bl, br) <= tolSq
                || pointToSegmentDistSq(center, br, tr) <= tolSq
                || pointToSegmentDistSq(center, tr, tl) <= tolSq
                || pointToSegmentDistSq(center, tl, bl) <= tolSq;
        }
        case StrokeKind::Circle: {
            float const cx = (p0.x + p1.x) * 0.5f;
            float const cy = (p0.y + p1.y) * 0.5f;
            float const rx = std::max(1.f, std::fabs(p1.x - p0.x) * 0.5f);
            float const ry = std::max(1.f, std::fabs(p1.y - p0.y) * 0.5f);
            // Sample 24 chord segments around the ellipse for exact perimeter hit-test.
            constexpr int kSegs = 24;
            constexpr float kPi = 3.14159265358979323846f;
            CCPoint prev{ cx + rx, cy };
            for (int i = 1; i <= kSegs; ++i) {
                float const a = 2.f * kPi * static_cast<float>(i) / static_cast<float>(kSegs);
                CCPoint curr{ cx + std::cos(a) * rx, cy + std::sin(a) * ry };
                if (pointToSegmentDistSq(center, prev, curr) <= tolSq) return true;
                prev = curr;
            }
            return false;
        }
        case StrokeKind::Censor: {
            float const x0 = std::min(p0.x, p1.x) - eraseRadius;
            float const x1 = std::max(p0.x, p1.x) + eraseRadius;
            float const y0 = std::min(p0.y, p1.y) - eraseRadius;
            float const y1 = std::max(p0.y, p1.y) + eraseRadius;
            return center.x >= x0 && center.x <= x1 && center.y >= y0 && center.y <= y1;
        }
        default:
            return false;
    }
}

} // namespace

FeedbackPopup* FeedbackPopup::s_active = nullptr;

FeedbackPopup* FeedbackPopup::getActive() {
    return s_active;
}

void FeedbackPopup::open() {
    if (s_active) {
        s_active->onClose(nullptr);
        return;
    }

    auto shot = captureScreen();
    if (!shot.valid) {
        PaimonNotify::show(loc("feedback.capture_failed").c_str(), NotificationIcon::Error);
        return;
    }

    auto* ret = new FeedbackPopup();
    if (ret->init(std::move(shot))) {
        ret->autorelease();
        s_active = ret;
        ret->show();
    } else {
        delete ret;
    }
}

FeedbackPopup::~FeedbackPopup() {
    if (s_active == this) s_active = nullptr;
}

bool FeedbackPopup::init(FeedbackShot shot) {
    if (!shot.valid || !shot.texture) return false;

    auto const win = CCDirector::get()->getWinSize();
    float const width = std::clamp(win.width - 24.f, 470.f, 544.f);
    float const height = std::clamp(win.height - 20.f, 286.f, 304.f);
    // Native dark GD slate panel makes screenshot + vibrant brush colors stand out cleanly.
    if (!PaimonPopup::init(width, height, "GJ_square05.png")) return false;

    m_shot = std::move(shot);
    m_meta = collectCurrentMeta();

    this->setTitle(loc("feedback.title").c_str(), "goldFont.fnt", 0.58f, 14.f);
    this->addInfoButton(loc("feedback.info.title"), loc("feedback.info.body"), Anchor::TopRight, { -16.f, -15.f });
    this->addCorners(SideArtStyle::PopupGold, 0.72f, false);

    computeLayout();
    buildTopStrip();
    buildDock();
    buildViewer();
    buildComposer();
    buildFooter();

    updateCategoryVisuals();
    updateToolVisuals();
    updateColorVisuals();
    updateSizeVisuals();
    updateHistoryVisuals();
    updateCharCounter("");
    setIncludeImage(true);

    return true;
}

void FeedbackPopup::computeLayout() {
    auto const size = m_mainLayer->getContentSize();
    m_pad = 12.f;
    m_dockWidth = size.width >= 510.f ? 124.f : 114.f;
    m_footerY = 16.f;
    m_composerY = 30.f;
    m_composerH = 40.f;
    m_studioY = m_composerY + m_composerH + 5.f;
    m_topStripH = 22.f;
    float const topHeaderH = 27.f;
    m_topStripY = size.height - topHeaderH - m_topStripH;
    m_studioH = std::max(120.f, m_topStripY - 4.f - m_studioY);
}

float FeedbackPopup::panelWidth() const {
    return m_mainLayer->getContentSize().width - m_pad * 2.f;
}

float FeedbackPopup::brushScale() const {
    return std::max(0.01f, m_shotScale * m_mainLayer->getScale());
}

float FeedbackPopup::currentBrushRadiusPx() const {
    float base = kBrushScreenRadius[std::clamp(m_sizeIndex, 0, kSizeCount - 1)];
    if (m_tool == Tool::Highlighter) base *= kHighlighterWidthMult;
    return base / brushScale();
}

float FeedbackPopup::currentEraserRadiusPx() const {
    float const base = kBrushScreenRadius[std::clamp(m_sizeIndex, 0, kSizeCount - 1)] * kEraserScale;
    return base / brushScale();
}

void FeedbackPopup::buildTopStrip() {
    float const pW = panelWidth();
    float const cy = m_topStripY + m_topStripH * 0.5f;

    if (auto* bg = paimon::ui::makeInset({ pW, m_topStripH }, 115)) {
        bg->setPosition({ m_pad, m_topStripY });
        bg->setID("feedback-top-strip"_spr);
        m_mainLayer->addChild(bg, -1);
    }

    auto* menu = paimon::ui::makeZeroMenu("feedback-category-menu");
    menu->setContentSize(m_mainLayer->getContentSize());
    m_mainLayer->addChild(menu, 5);

    float const catW = pW >= 500.f ? 50.f : 44.f;
    float const catGap = 4.f;
    float x = m_pad + 6.f + catW * 0.5f;

    m_categoryBtns.clear();
    for (int i = 0; i < kCategoryCount; ++i) {
        auto cat = static_cast<Category>(i);
        auto* btn = paimon::ui::makeButton(
            loc(kCategories[i].locKey).c_str(),
            [this, cat]() { this->setCategory(cat); },
            paimon::ui::Btn::Gray, catW, 0.50f, "bigFont.fnt"
        );
        btn->setPosition({ x, cy });
        btn->setID(std::string("feedback-cat-") + kCategories[i].id);
        menu->addChild(btn);
        m_categoryBtns.push_back(btn);
        x += catW + catGap;
    }
    paimon::ui::matchButtonLabels(m_categoryBtns);

    float const catsRight = x - catW * 0.5f;

    // Right side: Attach Screenshot toggle.
    float const toggleX = m_pad + pW - 14.f;
    m_includeShotToggle = paimon::ui::makeToggle(
        m_includeImage,
        [this](bool on) { this->setIncludeImage(on); },
        0.52f
    );
    m_includeShotToggle->setPosition({ toggleX, cy });
    m_includeShotToggle->setID("feedback-include-shot-toggle"_spr);
    menu->addChild(m_includeShotToggle);

    auto* shotLbl = CCLabelBMFont::create(loc("feedback.attach_shot").c_str(), "chatFont.fnt");
    shotLbl->setScale(0.48f);
    shotLbl->setAnchorPoint({ 1.f, 0.5f });
    shotLbl->setPosition({ toggleX - 14.f, cy });
    shotLbl->setColor(paimon::ui::palette::muted);
    shotLbl->limitLabelWidth(82.f, 0.48f, 0.34f);
    shotLbl->setID("feedback-attach-label"_spr);
    m_mainLayer->addChild(shotLbl, 5);

    // Middle: Context chip (scene / level).
    float const ctxLeft = catsRight + 6.f;
    float const ctxRight = toggleX - 18.f - shotLbl->getScaledContentSize().width;
    float const ctxMaxW = std::max(30.f, ctxRight - ctxLeft - 8.f);

    std::string ctxText;
    if (m_meta.levelID > 0 && !m_meta.levelName.empty()) {
        ctxText = fmt::format("{} (#{})", m_meta.levelName, m_meta.levelID);
    } else if (!m_meta.scene.empty()) {
        ctxText = fmt::format("{}: {}", loc("feedback.context_scene"), m_meta.scene);
    }
    if (!ctxText.empty() && ctxMaxW >= 40.f) {
        auto* ctxLabel = CCLabelBMFont::create(ctxText.c_str(), "chatFont.fnt");
        ctxLabel->setScale(0.46f);
        ctxLabel->setAnchorPoint({ 0.5f, 0.5f });
        ctxLabel->setPosition({ (ctxLeft + ctxRight) * 0.5f, cy });
        ctxLabel->setColor(paimon::ui::palette::info);
        ctxLabel->limitLabelWidth(ctxMaxW, 0.46f, 0.30f);
        ctxLabel->setID("feedback-context-label"_spr);
        m_mainLayer->addChild(ctxLabel, 5);
    }
}

void FeedbackPopup::buildDock() {
    float const dockX = m_pad;
    float const dockW = m_dockWidth;
    float const dockY = m_studioY;
    float const dockH = m_studioH;
    float const innerPad = 5.f;
    float const innerW = dockW - innerPad * 2.f;

    if (auto* bg = paimon::ui::makeInset({ dockW, dockH }, 130)) {
        bg->setPosition({ dockX, dockY });
        bg->setID("feedback-dock-bg"_spr);
        m_mainLayer->addChild(bg, -1);
    }

    auto* menu = paimon::ui::makeZeroMenu("feedback-dock-menu");
    menu->setContentSize(m_mainLayer->getContentSize());
    m_mainLayer->addChild(menu, 5);

    // Distribute vertical dock rows cleanly from top to bottom.
    float const topY = dockY + dockH - 12.f;
    float const rowStep = 19.f;
    float const colGap = 4.f;
    float const halfW = (innerW - colGap) * 0.5f;
    float const leftColX = dockX + innerPad + halfW * 0.5f;
    float const rightColX = dockX + innerPad + halfW + colGap + halfW * 0.5f;
    float const centerX = dockX + dockW * 0.5f;

    m_toolBtns.clear();
    m_toolBtns.reserve(kToolCount);

    // 6 drawing tools in 2x3 grid + full-width Eraser on row 4.
    for (int i = 0; i < 6; ++i) {
        auto tool = static_cast<Tool>(i);
        int const r = i / 2;
        int const c = i % 2;
        auto* btn = paimon::ui::makeButton(
            loc(kTools[i].locKey).c_str(),
            [this, tool]() { this->setTool(tool); },
            paimon::ui::Btn::Gray, halfW, 0.48f, "bigFont.fnt"
        );
        btn->setPosition({ c == 0 ? leftColX : rightColX, topY - r * rowStep });
        btn->setID(fmt::format("feedback-tool-{}-btn", i));
        menu->addChild(btn);
        m_toolBtns.push_back(btn);
    }
    paimon::ui::matchButtonLabels(m_toolBtns);

    // Row 4: Full-width Eraser button.
    float const eraserY = topY - 3.f * rowStep;
    {
        auto* eraserBtn = paimon::ui::makeButton(
            loc(kTools[static_cast<int>(Tool::Eraser)].locKey).c_str(),
            [this]() { this->setTool(Tool::Eraser); },
            paimon::ui::Btn::Gray, innerW, 0.48f, "bigFont.fnt"
        );
        eraserBtn->setPosition({ centerX, eraserY });
        eraserBtn->setID("feedback-tool-eraser-btn"_spr);
        menu->addChild(eraserBtn);
        m_toolBtns.push_back(eraserBtn);
    }

    // Row 5: Undo / Redo / Clear circle buttons + live Brush Preview dot.
    float const historyY = eraserY - 21.f;
    float const histLeft = dockX + innerPad + 11.f;
    float const histStep = 23.f;

    m_undoBtn = paimon::ui::makeCircleButton(
        "GJ_undoBtn_001.png",
        [this]() { this->undo(); },
        CircleBaseColor::Gray, CircleBaseSize::Tiny, 0.92f
    );
    m_undoBtn->setPosition({ histLeft, historyY });
    m_undoBtn->setID("feedback-undo-btn"_spr);
    menu->addChild(m_undoBtn);

    m_redoBtn = paimon::ui::makeCircleButton(
        "GJ_redoBtn_001.png",
        [this]() { this->redo(); },
        CircleBaseColor::Gray, CircleBaseSize::Tiny, 0.92f
    );
    m_redoBtn->setPosition({ histLeft + histStep, historyY });
    m_redoBtn->setID("feedback-redo-btn"_spr);
    menu->addChild(m_redoBtn);

    m_clearBtn = paimon::ui::makeCircleButton(
        "GJ_deleteIcon_001.png",
        [this]() { this->clearStrokes(); },
        CircleBaseColor::Red, CircleBaseSize::Tiny, 0.88f
    );
    m_clearBtn->setPosition({ histLeft + histStep * 2.f, historyY });
    m_clearBtn->setID("feedback-clear-btn"_spr);
    menu->addChild(m_clearBtn);

    // Subtle dark pill behind live brush preview so even dark ink is clearly visible.
    float const previewX = dockX + dockW - innerPad - 13.f;
    if (auto* previewBg = paimon::ui::makeInset({ 22.f, 20.f }, 120, { 30, 34, 44 })) {
        previewBg->setAnchorPoint({ 0.5f, 0.5f });
        previewBg->setPosition({ previewX, historyY });
        m_mainLayer->addChild(previewBg, 4);
    }
    m_brushPreview = PaimonDrawNode::create();
    if (m_brushPreview) {
        m_brushPreview->setBlendFunc({ GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA });
        m_brushPreview->setPosition({ previewX, historyY });
        m_brushPreview->setID("feedback-brush-preview"_spr);
        m_mainLayer->addChild(m_brushPreview, 6);
    }

    // Divider 1
    float const div1Y = historyY - 13.f;
    if (auto* div = paimon::ui::makeDivider(innerW - 6.f, paimon::ui::palette::gold, 85)) {
        div->setPosition({ centerX, div1Y });
        m_mainLayer->addChild(div, 4);
    }

    // Row 6: 4 brush size presets (XS / S / M / L).
    float const sizeY = div1Y - 12.f;
    float const sizeGap = 3.f;
    float const sizeW = (innerW - sizeGap * (kSizeCount - 1)) / static_cast<float>(kSizeCount);
    m_sizeBtns.clear();
    for (int i = 0; i < kSizeCount; ++i) {
        auto* btn = paimon::ui::makeButton(
            kBrushLabels[i],
            [this, i]() {
                m_sizeIndex = i;
                updateSizeVisuals();
            },
            paimon::ui::Btn::Gray, sizeW, 0.44f, "bigFont.fnt"
        );
        float const sx = dockX + innerPad + sizeW * 0.5f + i * (sizeW + sizeGap);
        btn->setPosition({ sx, sizeY });
        btn->setID(fmt::format("feedback-size-{}-btn", i));
        menu->addChild(btn);
        m_sizeBtns.push_back(btn);
    }
    paimon::ui::matchButtonLabels(m_sizeBtns);

    // Divider 2
    float const div2Y = sizeY - 12.f;
    if (auto* div = paimon::ui::makeDivider(innerW - 6.f, paimon::ui::palette::gold, 85)) {
        div->setPosition({ centerX, div2Y });
        m_mainLayer->addChild(div, 4);
    }

    // Rows 7 & 8: 10 curated colors (2 rows x 5 columns).
    float const availBottom = div2Y - dockY - 5.f;
    float const chipSize = std::clamp(availBottom * 0.44f, 14.f, 17.5f);
    float const chipStepX = (innerW - chipSize) / 4.f;
    float const row1Y = dockY + 6.f + availBottom * 0.72f;
    float const row2Y = dockY + 6.f + availBottom * 0.25f;

    m_colorBtns.clear();
    m_colorRings.clear();
    m_colorChips.clear();
    for (int i = 0; i < kPaletteCount; ++i) {
        auto* holder = CCNode::create();
        holder->setContentSize({ chipSize, chipSize });

        auto* ring = CCSprite::createWithSpriteFrameName("GJ_colorBtn_001.png");
        if (!ring) break;
        ring->setScale(chipSize / spriteMaxDim(ring));
        ring->setPosition({ chipSize * 0.5f, chipSize * 0.5f });
        holder->addChild(ring);

        auto* chip = CCSprite::createWithSpriteFrameName("GJ_colorBtn_001.png");
        if (!chip) break;
        chip->setColor(toColor3B(kPalette[i]));
        chip->setScale((chipSize - 4.f) / spriteMaxDim(chip));
        chip->setPosition({ chipSize * 0.5f, chipSize * 0.5f });
        holder->addChild(chip);

        auto* btn = CCMenuItemExt::createSpriteExtra(
            holder,
            [this, i](CCMenuItemSpriteExtra*) {
                m_colorIndex = i;
                // Picking a color while using Eraser or Censor switches cleanly back to Pencil.
                if (m_tool == Tool::Eraser || m_tool == Tool::Censor) {
                    setTool(Tool::Pencil);
                }
                updateColorVisuals();
            }
        );
        int const r = i / 5;
        int const c = i % 5;
        btn->setPosition({
            dockX + innerPad + chipSize * 0.5f + c * chipStepX,
            r == 0 ? row1Y : row2Y
        });
        btn->setID(fmt::format("feedback-color-{}-btn", i));
        menu->addChild(btn);

        m_colorBtns.push_back(btn);
        m_colorRings.push_back(ring);
        m_colorChips.push_back(chip);
    }
}

void FeedbackPopup::buildViewer() {
    float const stageX = m_pad + m_dockWidth + 6.f;
    float const stageW = panelWidth() - m_dockWidth - 6.f;
    float const stageY = m_studioY;
    float const stageH = m_studioH;

    if (auto* stageBg = paimon::ui::makeInset({ stageW, stageH }, 165)) {
        stageBg->setPosition({ stageX, stageY });
        stageBg->setID("feedback-stage-bg"_spr);
        m_mainLayer->addChild(stageBg, -1);
    }

    // Reserve a crisp 16pt status strip at the bottom of the stage.
    float const statusH = 16.f;
    float const fitPadX = 8.f;
    float const fitPadTop = 7.f;
    float const fitPadBot = statusH + 4.f;

    CCSize const inner{ stageW - fitPadX * 2.f, stageH - fitPadTop - fitPadBot };
    CCPoint const center{
        stageX + stageW * 0.5f,
        stageY + fitPadBot + inner.height * 0.5f
    };

    m_shotSprite = CCSprite::createWithTexture(m_shot.texture.data());
    if (!m_shotSprite) return;
    m_shotSprite->setAnchorPoint({ 0.5f, 0.5f });
    m_shotSprite->setFlipY(false);

    float const shotW = std::max(1.f, static_cast<float>(m_shot.width));
    float const shotH = std::max(1.f, static_cast<float>(m_shot.height));
    float const fit = std::min(inner.width / shotW, inner.height / shotH);
    float const drawW = shotW * fit;
    float const drawH = shotH * fit;

    m_shotScale = fit;
    m_shotDrawSize = CCSize{ drawW, drawH };
    m_shotOrigin = CCPoint{ center.x - drawW * 0.5f, center.y - drawH * 0.5f };

    auto const texSize = m_shotSprite->getContentSize();
    m_shotSprite->setScaleX(drawW / std::max(1.f, texSize.width));
    m_shotSprite->setScaleY(drawH / std::max(1.f, texSize.height));
    m_shotSprite->setPosition(center);
    m_mainLayer->addChild(m_shotSprite, 0);

    m_drawNode = PaimonDrawNode::create();
    if (m_drawNode) {
        m_drawNode->setBlendFunc({ GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA });
        m_drawNode->setAnchorPoint({ 0.f, 0.f });
        m_drawNode->setScale(fit);
        m_drawNode->setPosition(m_shotOrigin);
        m_mainLayer->addChild(m_drawNode, 2);
    }

    m_cursorNode = PaimonDrawNode::create();
    if (m_cursorNode) {
        m_cursorNode->setBlendFunc({ GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA });
        m_cursorNode->setAnchorPoint({ 0.f, 0.f });
        m_cursorNode->setScale(fit);
        m_cursorNode->setPosition(m_shotOrigin);
        m_mainLayer->addChild(m_cursorNode, 3);
    }

    // Native GD frame hugging the screenshot capture cleanly.
    if (auto* frame = extension::CCScale9Sprite::create("GJ_square07.png")) {
        frame->setContentSize({ drawW + 6.f, drawH + 6.f });
        frame->setPosition(center);
        frame->setID("feedback-shot-frame"_spr);
        m_mainLayer->addChild(frame, 4);
    }

    // Overlay shown when user disables attaching the screenshot.
    m_excludedOverlay = CCNode::create();
    m_excludedOverlay->setContentSize({ drawW, drawH });
    m_excludedOverlay->setAnchorPoint({ 0.5f, 0.5f });
    m_excludedOverlay->setPosition(center);
    m_excludedOverlay->setVisible(false);
    if (auto* veil = paimon::ui::makeInset({ drawW, drawH }, 205)) {
        m_excludedOverlay->addChild(veil, 0);
    }
    auto* exclLbl = CCLabelBMFont::create(loc("feedback.shot_excluded").c_str(), "bigFont.fnt");
    exclLbl->setScale(0.40f);
    exclLbl->setPosition({ drawW * 0.5f, drawH * 0.5f });
    exclLbl->setColor(paimon::ui::palette::warning);
    exclLbl->limitLabelWidth(std::max(60.f, drawW - 24.f), 0.40f, 0.22f);
    m_excludedOverlay->addChild(exclLbl, 1);
    m_mainLayer->addChild(m_excludedOverlay, 5);

    // Bottom status strip inside stage: readable tool hint + stroke/resolution stats.
    float const statusY = stageY + statusH * 0.5f + 1.f;
    m_hintLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_hintLabel->setScale(0.48f);
    m_hintLabel->setAnchorPoint({ 0.f, 0.5f });
    m_hintLabel->setPosition({ stageX + 8.f, statusY });
    m_hintLabel->setColor(paimon::ui::palette::muted);
    m_hintLabel->setID("feedback-hint-label"_spr);
    m_mainLayer->addChild(m_hintLabel, 6);

    m_statsLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_statsLabel->setScale(0.44f);
    m_statsLabel->setAnchorPoint({ 1.f, 0.5f });
    m_statsLabel->setPosition({ stageX + stageW - 8.f, statusY });
    m_statsLabel->setColor(paimon::ui::palette::dim);
    m_statsLabel->setID("feedback-stats-label"_spr);
    m_mainLayer->addChild(m_statsLabel, 6);
}

void FeedbackPopup::buildComposer() {
    float const pW = panelWidth();
    float const rowY = m_composerY;
    float const rowH = m_composerH;

    auto* panel = paimon::ui::makeInset({ pW, rowH }, 130);
    panel->setPosition({ m_pad, rowY });
    panel->setID("feedback-composer"_spr);
    m_mainLayer->addChild(panel, 2);

    auto* heading = CCLabelBMFont::create(loc("feedback.question").c_str(), "goldFont.fnt");
    heading->setScale(0.36f);
    heading->setAnchorPoint({ 0.f, 0.5f });
    heading->setPosition({ 9.f, rowH - 7.f });
    heading->limitLabelWidth(pW - 80.f, 0.36f, 0.22f);
    panel->addChild(heading, 3);

    m_charCounter = CCLabelBMFont::create("0 / 600", "chatFont.fnt");
    m_charCounter->setScale(0.44f);
    m_charCounter->setAnchorPoint({ 1.f, 0.5f });
    m_charCounter->setPosition({ pW - 9.f, rowH - 7.f });
    m_charCounter->setColor(paimon::ui::palette::dim);
    m_charCounter->setID("feedback-char-counter"_spr);
    panel->addChild(m_charCounter, 3);

    float const emoteSpace = 34.f;
    float const inputW = (pW - 14.f - emoteSpace) / 0.84f;
    m_textInput = geode::TextInput::create(
        inputW, loc("feedback.input_placeholder").c_str(), "chatFont.fnt"
    );
    m_textInput->setScale(0.84f);
    m_textInput->setCommonFilter(geode::CommonFilter::TextEmojis);
    m_textInput->setMaxCharCount(static_cast<unsigned int>(kMaxChars));
    m_textInput->setPosition({ 8.f + (pW - 14.f - emoteSpace) * 0.5f, 14.f });
    m_textInput->setCallback(
        paimon::ui::safeTextInputCallback<FeedbackPopup>(this, &FeedbackPopup::onTextChanged)
    );
    panel->addChild(m_textInput, 3);

    {
        paimon::emotes::EmoteInputContext ctx;
        ctx.getText = [this]() -> std::string {
            return m_textInput ? std::string(m_textInput->getString()) : std::string();
        };
        ctx.setText = [this](std::string const& text) {
            if (m_textInput) m_textInput->setString(text);
            updateCharCounter(text);
        };
        ctx.charLimit = kMaxChars;
        ctx.centerPicker = true;
        auto* emoteBtn = paimon::emotes::EmoteButton::create(std::move(ctx));
        auto* emoteMenu = CCMenu::create();
        emoteMenu->setID("feedback-emote-menu"_spr);
        emoteMenu->setPosition({ 0.f, 0.f });
        emoteBtn->setScale(0.38f);
        emoteBtn->setPosition({ pW - 18.f, 14.f });
        emoteMenu->addChild(emoteBtn);
        panel->addChild(emoteMenu, 5);
    }

    {
        auto* ac = paimon::emotes::EmoteAutocomplete::create(
            m_textInput,
            [this](std::string const& newText) {
                if (m_textInput) m_textInput->setString(newText);
                updateCharCounter(newText);
            }
        );
        ac->setPosition({ m_pad + 18.f, rowY + rowH - 2.f });
        m_mainLayer->addChild(ac, 100);
    }
}

void FeedbackPopup::buildFooter() {
    auto const content = m_mainLayer->getContentSize();
    float const right = content.width - m_pad;

    m_submitBtn = paimon::ui::makeButton(
        loc("feedback.submit").c_str(),
        [this]() { this->onSubmit(nullptr); },
        paimon::ui::Btn::Green, 86.f, 0.58f
    );
    m_submitBtn->setPosition({ right - 43.f, m_footerY });
    m_submitBtn->setID("feedback-submit-btn"_spr);
    m_buttonMenu->addChild(m_submitBtn);

    auto* cancel = paimon::ui::makeButton(
        loc("feedback.cancel").c_str(),
        [this]() { this->onCancel(nullptr); },
        paimon::ui::Btn::Red, 76.f, 0.58f
    );
    cancel->setPosition({ right - 86.f - 8.f - 38.f, m_footerY });
    cancel->setID("feedback-cancel-btn"_spr);
    m_buttonMenu->addChild(cancel);

    paimon::ui::matchButtonLabels({ m_submitBtn, cancel });

    float const noteMaxW = std::max(60.f, (right - 178.f) - (m_pad + 2.f));
    auto* note = CCLabelBMFont::create(loc("feedback.offline_note").c_str(), "chatFont.fnt");
    note->setScale(0.45f);
    note->setAnchorPoint({ 0.f, 0.5f });
    note->setPosition({ m_pad + 2.f, m_footerY });
    note->setColor(paimon::ui::palette::dim);
    note->limitLabelWidth(noteMaxW, 0.45f, 0.28f);
    note->setID("feedback-offline-note"_spr);
    m_mainLayer->addChild(note, 4);
}

void FeedbackPopup::drawSingleStroke(PaimonDrawNode* node, FeedbackStroke const& stroke) const {
    if (!node || stroke.points.empty()) return;

    switch (stroke.kind) {
        case StrokeKind::Freehand: {
            if (stroke.points.size() == 1) {
                node->drawFilledCircle(stroke.points.front(), stroke.radius, stroke.color, 24);
                return;
            }
            auto const smooth = smoothPolyline(stroke.points);
            for (size_t i = 1; i < smooth.size(); ++i) {
                node->drawFilledCapsule(smooth[i - 1], smooth[i], stroke.radius, stroke.color, 10);
            }
            break;
        }
        case StrokeKind::Highlighter: {
            auto const smooth = smoothPolyline(stroke.points);
            node->drawRibbonPolyline(smooth, stroke.radius, stroke.color, 10);
            break;
        }
        case StrokeKind::Arrow: {
            if (stroke.points.size() < 2) return;
            node->drawArrow(stroke.points.front(), stroke.points.back(), stroke.radius * 2.f, stroke.color);
            break;
        }
        case StrokeKind::Rect: {
            if (stroke.points.size() < 2) return;
            node->drawRectOutline(stroke.points.front(), stroke.points.back(), stroke.radius * 2.f, stroke.color);
            break;
        }
        case StrokeKind::Circle: {
            if (stroke.points.size() < 2) return;
            node->drawEllipseOutline(stroke.points.front(), stroke.points.back(), stroke.radius * 2.f, stroke.color, 44);
            break;
        }
        case StrokeKind::Censor: {
            if (stroke.points.size() < 2) return;
            float const tileSize = std::max(8.f, stroke.radius * 2.6f);
            node->drawCensorBlock(stroke.points.front(), stroke.points.back(), tileSize);
            break;
        }
    }
}

void FeedbackPopup::drawStrokes(PaimonDrawNode* node) const {
    if (!node) return;
    node->clear();
    for (auto const& stroke : m_strokes) {
        drawSingleStroke(node, stroke);
    }
}

void FeedbackPopup::redrawAnnotations() {
    drawStrokes(m_drawNode);
    updateHintAndStats();
}

void FeedbackPopup::drawCursorAt(CCPoint const& pixel, bool visible) {
    if (!m_cursorNode) return;
    m_cursorNode->clear();
    if (!visible) return;

    float const border = 1.1f / brushScale();
    if (m_tool == Tool::Eraser) {
        float const r = currentEraserRadiusPx();
        CCPoint const a{ pixel.x - r, pixel.y - r };
        CCPoint const b{ pixel.x + r, pixel.y + r };
        m_cursorNode->drawEllipseOutline(a, b, border * 2.4f, { 0.f, 0.f, 0.f, 0.65f }, 36);
        m_cursorNode->drawEllipseOutline(a, b, border * 1.3f, { 1.f, 0.36f, 0.36f, 0.95f }, 36);
        return;
    }

    if (m_tool == Tool::Pencil || m_tool == Tool::Highlighter) {
        float const r = currentBrushRadiusPx();
        ccColor4F c = kPalette[m_colorIndex % kPaletteCount];
        c.a = 0.95f;
        CCPoint const a{ pixel.x - r, pixel.y - r };
        CCPoint const b{ pixel.x + r, pixel.y + r };
        m_cursorNode->drawEllipseOutline(a, b, border * 2.2f, { 0.f, 0.f, 0.f, 0.55f }, 32);
        m_cursorNode->drawEllipseOutline(a, b, border * 1.1f, c, 32);
        return;
    }

    // For shapes (Arrow/Box/Circle/Censor), show a crisp crosshair dot at the active handle.
    float const r = 3.2f / brushScale();
    m_cursorNode->drawFilledCircle(pixel, r + border, { 0.f, 0.f, 0.f, 0.7f }, 16);
    m_cursorNode->drawFilledCircle(pixel, r, { 1.f, 0.9f, 0.35f, 0.95f }, 16);
}

void FeedbackPopup::setTool(Tool tool) {
    if (m_tool == tool) return;
    if (m_drawing) {
        m_drawing = false;
        m_activeTouch = nullptr;
        drawCursorAt({ 0.f, 0.f }, false);
        commitTouchHistory();
    }
    m_tool = tool;
    updateToolVisuals();
}

void FeedbackPopup::setCategory(Category category) {
    if (m_category == category) return;
    m_category = category;
    updateCategoryVisuals();
}

void FeedbackPopup::setIncludeImage(bool include) {
    m_includeImage = include;
    if (m_excludedOverlay) m_excludedOverlay->setVisible(!include);
    if (m_drawNode) m_drawNode->setVisible(include);
    if (!include && m_drawing) {
        m_drawing = false;
        m_activeTouch = nullptr;
        drawCursorAt({ 0.f, 0.f }, false);
        commitTouchHistory();
    }
    updateHintAndStats();
}

void FeedbackPopup::updateCategoryVisuals() {
    for (size_t i = 0; i < m_categoryBtns.size() && i < kCategoryCount; ++i) {
        bool const active = static_cast<int>(m_category) == static_cast<int>(i);
        paimon::ui::setButtonSkin(
            m_categoryBtns[i],
            active ? kCategories[i].activeSkin : paimon::ui::Btn::Gray
        );
    }
}

void FeedbackPopup::updateToolVisuals() {
    for (size_t i = 0; i < m_toolBtns.size() && i < kToolCount; ++i) {
        bool const active = static_cast<int>(m_tool) == static_cast<int>(i);
        paimon::ui::setButtonSkin(
            m_toolBtns[i],
            active ? kTools[i].activeSkin : paimon::ui::Btn::Gray
        );
    }
    updateHintAndStats();
    updateBrushPreview();
}

void FeedbackPopup::updateColorVisuals() {
    for (size_t i = 0; i < m_colorBtns.size(); ++i) {
        bool const selected = static_cast<int>(i) == m_colorIndex;
        if (i < m_colorRings.size() && m_colorRings[i]) {
            m_colorRings[i]->setColor(selected
                ? paimon::ui::palette::gold
                : ccColor3B{ 44, 46, 56 });
            m_colorRings[i]->setOpacity(selected ? 255 : 190);
        }
        if (i < m_colorChips.size() && m_colorChips[i]) {
            m_colorChips[i]->setOpacity(selected ? 255 : 220);
        }
        float const s = selected ? 1.12f : 0.94f;
        m_colorBtns[i]->setScale(s);
        m_colorBtns[i]->m_baseScale = s;
    }
    updateBrushPreview();
}

void FeedbackPopup::updateSizeVisuals() {
    for (size_t i = 0; i < m_sizeBtns.size(); ++i) {
        bool const selected = static_cast<int>(i) == m_sizeIndex;
        paimon::ui::setButtonSkin(
            m_sizeBtns[i],
            selected ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray
        );
    }
    updateBrushPreview();
}

void FeedbackPopup::updateHistoryVisuals() {
    auto styleButton = [](CCMenuItemSpriteExtra* button, bool enabled) {
        if (!button) return;
        button->setEnabled(enabled);
        if (auto* image = button->getNormalImage()) {
            if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(image)) {
                rgba->setOpacity(enabled ? 255 : 90);
            }
        }
    };
    styleButton(m_undoBtn, !m_undoStack.empty());
    styleButton(m_redoBtn, !m_redoStack.empty());
    styleButton(m_clearBtn, !m_strokes.empty());
}

void FeedbackPopup::updateHintAndStats() {
    float const stageW = panelWidth() - m_dockWidth - 6.f;

    if (m_statsLabel) {
        std::string stats;
        if (!m_includeImage) {
            stats = loc("feedback.text_only_tag");
        } else {
            stats = fmt::format("{} {} | {}x{}",
                m_strokes.size(),
                loc("feedback.marks_count"),
                m_shot.width,
                m_shot.height
            );
        }
        m_statsLabel->setString(stats.c_str());
        m_statsLabel->limitLabelWidth(stageW * 0.42f, 0.44f, 0.28f);
    }

    if (m_hintLabel) {
        int const idx = std::clamp(static_cast<int>(m_tool), 0, kToolCount - 1);
        std::string const text = m_includeImage
            ? loc(kTools[idx].hintKey)
            : loc("feedback.shot_excluded_hint");
        m_hintLabel->setString(text.c_str());
        float const statsW = m_statsLabel ? m_statsLabel->getScaledContentSize().width : 80.f;
        float const avail = std::max(60.f, stageW - statsW - 24.f);
        m_hintLabel->limitLabelWidth(avail, 0.48f, 0.28f);
    }
}

void FeedbackPopup::updateBrushPreview() {
    if (!m_brushPreview) return;
    m_brushPreview->clear();

    float radius = kBrushScreenRadius[std::clamp(m_sizeIndex, 0, kSizeCount - 1)];
    ccColor4F color = kPalette[m_colorIndex % kPaletteCount];

    if (m_tool == Tool::Censor) {
        m_brushPreview->drawCensorBlock({ -7.f, -6.f }, { 7.f, 6.f }, 4.5f);
        m_brushPreview->drawRectOutline({ -7.5f, -6.5f }, { 7.5f, 6.5f }, 1.f, { 1.f, 1.f, 1.f, 0.55f });
        return;
    }

    if (m_tool == Tool::Eraser) {
        float const r = std::clamp(radius * 1.25f, 3.0f, 7.2f);
        m_brushPreview->drawEllipseOutline({ -r, -r }, { r, r }, 1.6f, { 1.f, 0.38f, 0.38f, 0.95f }, 28);
        return;
    }

    if (m_tool == Tool::Highlighter) {
        color.a = 0.55f;
        radius = std::clamp(radius * 1.35f, 3.2f, 7.5f);
    } else {
        radius = std::clamp(radius, 1.8f, 7.2f);
    }

    m_brushPreview->drawFilledCircle({ 0.f, 0.f }, radius + 1.3f, { 1.f, 1.f, 1.f, 0.55f }, 24);
    m_brushPreview->drawFilledCircle({ 0.f, 0.f }, radius + 0.6f, { 0.f, 0.f, 0.f, 0.55f }, 24);
    m_brushPreview->drawFilledCircle({ 0.f, 0.f }, radius, color, 24);
}

void FeedbackPopup::updateCharCounter(std::string const& text) {
    if (!m_charCounter) return;
    size_t const len = text.size();
    m_charCounter->setString(fmt::format("{} / {}", len, kMaxChars).c_str());
    if (len >= kMaxChars - 20) {
        m_charCounter->setColor(paimon::ui::palette::danger);
    } else if (len >= kMaxChars - 90) {
        m_charCounter->setColor(paimon::ui::palette::warning);
    } else {
        m_charCounter->setColor(paimon::ui::palette::dim);
    }
}

void FeedbackPopup::onTextChanged(std::string const& text) {
    updateCharCounter(text);
}

void FeedbackPopup::beginTouchHistory() {
    m_touchSnapshot = m_strokes;
    m_touchChanged = false;
}

void FeedbackPopup::commitTouchHistory() {
    if (m_touchChanged) {
        pushUndo(std::move(m_touchSnapshot));
    } else {
        m_touchSnapshot.clear();
    }
    m_touchChanged = false;
    updateHistoryVisuals();
}

void FeedbackPopup::pushUndo(std::vector<FeedbackStroke> snapshot) {
    m_undoStack.push_back(std::move(snapshot));
    if (m_undoStack.size() > kMaxHistory) m_undoStack.erase(m_undoStack.begin());
    m_redoStack.clear();
    updateHistoryVisuals();
}

void FeedbackPopup::undo() {
    if (m_undoStack.empty()) return;
    m_redoStack.push_back(m_strokes);
    if (m_redoStack.size() > kMaxHistory) m_redoStack.erase(m_redoStack.begin());
    m_strokes = std::move(m_undoStack.back());
    m_undoStack.pop_back();
    redrawAnnotations();
    updateHistoryVisuals();
}

void FeedbackPopup::redo() {
    if (m_redoStack.empty()) return;
    m_undoStack.push_back(m_strokes);
    if (m_undoStack.size() > kMaxHistory) m_undoStack.erase(m_undoStack.begin());
    m_strokes = std::move(m_redoStack.back());
    m_redoStack.pop_back();
    redrawAnnotations();
    updateHistoryVisuals();
}

void FeedbackPopup::clearStrokes() {
    if (m_strokes.empty()) return;
    pushUndo(m_strokes);
    m_strokes.clear();
    redrawAnnotations();
    updateHistoryVisuals();
}

bool FeedbackPopup::eraseAt(CCPoint const& center, float radius) {
    bool changed = false;
    std::vector<FeedbackStroke> next;
    next.reserve(m_strokes.size() + 4);

    for (auto const& stroke : m_strokes) {
        // Shapes (Arrow, Rect, Circle, Censor) erase as whole annotations on hit.
        if (stroke.kind != StrokeKind::Freehand && stroke.kind != StrokeKind::Highlighter) {
            if (hitTestShape(stroke, center, radius)) {
                changed = true;
            } else {
                next.push_back(stroke);
            }
            continue;
        }

        if (stroke.points.empty()) continue;

        float const hitR = radius + stroke.radius * 0.65f;
        float const hitR2 = hitR * hitR;

        if (stroke.points.size() == 1) {
            float const dx = stroke.points.front().x - center.x;
            float const dy = stroke.points.front().y - center.y;
            if (dx * dx + dy * dy <= hitR2) {
                changed = true;
            } else {
                next.push_back(stroke);
            }
            continue;
        }

        // Segment-accurate hit test: fast strokes with sparse points still erase cleanly!
        bool anyHit = false;
        for (size_t i = 1; i < stroke.points.size(); ++i) {
            if (pointToSegmentDistSq(center, stroke.points[i - 1], stroke.points[i]) <= hitR2) {
                anyHit = true;
                break;
            }
        }
        if (!anyHit) {
            next.push_back(stroke);
            continue;
        }

        changed = true;
        FeedbackStroke piece = stroke;
        piece.points.clear();

        auto flushPiece = [&]() {
            if (!piece.points.empty()) {
                next.push_back(piece);
                piece.points.clear();
            }
        };

        for (size_t i = 0; i < stroke.points.size(); ++i) {
            CCPoint const& pt = stroke.points[i];
            float const dx = pt.x - center.x;
            float const dy = pt.y - center.y;
            bool const ptHit = (dx * dx + dy * dy) <= hitR2;

            if (i > 0 && !ptHit && !piece.points.empty()) {
                // Check if the segment connecting previous kept point to this point crossed the eraser.
                if (pointToSegmentDistSq(center, piece.points.back(), pt) <= hitR2) {
                    flushPiece();
                }
            }

            if (ptHit) {
                flushPiece();
            } else {
                piece.points.push_back(pt);
            }
        }
        flushPiece();
    }

    if (changed) m_strokes = std::move(next);
    return changed;
}

bool FeedbackPopup::eraseAlong(CCPoint const& from, CCPoint const& to, float radius) {
    float const dx = to.x - from.x;
    float const dy = to.y - from.y;
    float const distance = std::sqrt(dx * dx + dy * dy);
    int steps = static_cast<int>(std::ceil(distance / std::max(1.f, radius * 0.4f)));
    steps = std::clamp(steps, 1, 80);

    bool changed = false;
    for (int i = 1; i <= steps; ++i) {
        float const t = static_cast<float>(i) / static_cast<float>(steps);
        CCPoint const point{ from.x + dx * t, from.y + dy * t };
        if (eraseAt(point, radius)) changed = true;
    }
    return changed;
}

void FeedbackPopup::registerWithTouchDispatcher() {
    auto* dispatcher = CCDirector::get()->getTouchDispatcher();
    dispatcher->addTargetedDelegate(this, dispatcher->getTargetPrio() - 1, true);
}

CCPoint FeedbackPopup::clampToViewer(CCPoint const& pixel) const {
    return {
        std::clamp(pixel.x, 0.f, static_cast<float>(m_shot.width)),
        std::clamp(pixel.y, 0.f, static_cast<float>(m_shot.height)),
    };
}

bool FeedbackPopup::touchOnViewer(CCTouch* touch, CCPoint& outPixel, bool clampInside) const {
    if (!m_shotSprite || !touch || m_shotScale <= 0.f) return false;
    CCPoint const local = m_mainLayer->convertToNodeSpace(touch->getLocation());
    CCPoint const pixel{
        (local.x - m_shotOrigin.x) / m_shotScale,
        (local.y - m_shotOrigin.y) / m_shotScale,
    };
    bool const inside = pixel.x >= 0.f && pixel.y >= 0.f
        && pixel.x <= static_cast<float>(m_shot.width)
        && pixel.y <= static_cast<float>(m_shot.height);
    if (inside) {
        outPixel = pixel;
        return true;
    }
    if (clampInside) {
        outPixel = clampToViewer(pixel);
        return true;
    }
    return false;
}

bool FeedbackPopup::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (m_drawing || !touch || !m_includeImage) return true;

    CCPoint pixel;
    if (!touchOnViewer(touch, pixel)) return true;

    m_drawing = true;
    m_activeTouch = touch;
    beginTouchHistory();

    if (m_tool == Tool::Eraser) {
        float const radius = currentEraserRadiusPx();
        m_lastErasePoint = pixel;
        if (eraseAt(pixel, radius)) {
            m_touchChanged = true;
            redrawAnnotations();
        }
        drawCursorAt(pixel, true);
        return true;
    }

    FeedbackStroke stroke;
    stroke.color = kPalette[m_colorIndex % kPaletteCount];
    stroke.radius = currentBrushRadiusPx();

    switch (m_tool) {
        case Tool::Pencil:
            stroke.kind = StrokeKind::Freehand;
            stroke.points.push_back(pixel);
            break;
        case Tool::Highlighter:
            stroke.kind = StrokeKind::Highlighter;
            stroke.color.a = kHighlighterAlpha;
            stroke.points.push_back(pixel);
            break;
        case Tool::Arrow:
            stroke.kind = StrokeKind::Arrow;
            stroke.points = { pixel, pixel };
            break;
        case Tool::Rect:
            stroke.kind = StrokeKind::Rect;
            stroke.points = { pixel, pixel };
            break;
        case Tool::Circle:
            stroke.kind = StrokeKind::Circle;
            stroke.points = { pixel, pixel };
            break;
        case Tool::Censor:
            stroke.kind = StrokeKind::Censor;
            stroke.points = { pixel, pixel };
            break;
        case Tool::Eraser:
            break;
    }

    m_strokes.push_back(std::move(stroke));
    m_lastStrokePoint = pixel;
    m_smoothedPoint = pixel;
    m_touchChanged = true;
    redrawAnnotations();
    drawCursorAt(pixel, true);
    return true;
}

void FeedbackPopup::ccTouchMoved(CCTouch* touch, CCEvent*) {
    if (!m_drawing || !touch || touch != m_activeTouch) return;

    CCPoint pixel;
    if (!touchOnViewer(touch, pixel, true)) return;

    if (m_tool == Tool::Eraser) {
        float const radius = currentEraserRadiusPx();
        if (eraseAlong(m_lastErasePoint, pixel, radius)) {
            m_touchChanged = true;
            redrawAnnotations();
        }
        m_lastErasePoint = pixel;
        drawCursorAt(pixel, true);
        return;
    }

    if (m_strokes.empty()) return;

    if (m_tool == Tool::Pencil || m_tool == Tool::Highlighter) {
        // Light exponential filter removes mouse jitter while staying snappy.
        m_smoothedPoint = CCPoint{
            m_smoothedPoint.x * 0.28f + pixel.x * 0.72f,
            m_smoothedPoint.y * 0.28f + pixel.y * 0.72f,
        };
        float const minDist = 1.4f / brushScale();
        float const dx = m_smoothedPoint.x - m_lastStrokePoint.x;
        float const dy = m_smoothedPoint.y - m_lastStrokePoint.y;
        if (dx * dx + dy * dy >= minDist * minDist) {
            m_strokes.back().points.push_back(m_smoothedPoint);
            m_lastStrokePoint = m_smoothedPoint;
            redrawAnnotations();
        }
        drawCursorAt(m_smoothedPoint, true);
    } else {
        // Live rubber-band shape update (Arrow / Rect / Circle / Censor).
        auto& pts = m_strokes.back().points;
        if (pts.size() >= 2) {
            pts.back() = pixel;
        } else {
            pts.push_back(pixel);
        }
        redrawAnnotations();
        drawCursorAt(pixel, true);
    }
}

void FeedbackPopup::ccTouchEnded(CCTouch* touch, CCEvent*) {
    if (!m_drawing) return;
    if (touch && touch != m_activeTouch) return;

    CCPoint pixel;
    bool const hasPos = touch && touchOnViewer(touch, pixel, true);

    if (m_tool == Tool::Eraser) {
        if (hasPos) {
            float const radius = currentEraserRadiusPx();
            if (eraseAlong(m_lastErasePoint, pixel, radius)) {
                m_touchChanged = true;
                redrawAnnotations();
            }
        }
    } else if (!m_strokes.empty()) {
        if (m_tool == Tool::Pencil || m_tool == Tool::Highlighter) {
            if (hasPos) {
                float const minDist = 1.2f / brushScale();
                float const dx = pixel.x - m_lastStrokePoint.x;
                float const dy = pixel.y - m_lastStrokePoint.y;
                if (dx * dx + dy * dy >= minDist * minDist) {
                    m_strokes.back().points.push_back(pixel);
                    redrawAnnotations();
                }
            }
        } else {
            // Shape tools: drop degenerate zero-size accidental clicks.
            auto& pts = m_strokes.back().points;
            if (hasPos && pts.size() >= 2) pts.back() = pixel;
            if (pts.size() >= 2) {
                float const dx = pts.back().x - pts.front().x;
                float const dy = pts.back().y - pts.front().y;
                float const minShape = 4.f / brushScale();
                if (dx * dx + dy * dy < minShape * minShape) {
                    m_strokes.pop_back();
                    m_touchChanged = false;
                    redrawAnnotations();
                } else {
                    redrawAnnotations();
                }
            }
        }
    }

    drawCursorAt({ 0.f, 0.f }, false);
    m_drawing = false;
    m_activeTouch = nullptr;
    commitTouchHistory();
}

void FeedbackPopup::ccTouchCancelled(CCTouch* touch, CCEvent*) {
    if (!m_drawing) return;
    if (touch && touch != m_activeTouch) return;
    drawCursorAt({ 0.f, 0.f }, false);
    m_drawing = false;
    m_activeTouch = nullptr;
    commitTouchHistory();
}

FeedbackPopup::EncodedImage FeedbackPopup::renderAnnotatedImage() const {
    EncodedImage result;
    if (!m_shot.texture || m_shot.width <= 0 || m_shot.height <= 0) return result;

    float contentScale = CCDirector::get() ? CCDirector::get()->getContentScaleFactor() : 1.f;
    if (!(contentScale > 0.f)) contentScale = 1.f;

    int targetPxW = m_shot.width;
    int targetPxH = m_shot.height;
    int const longest = std::max(targetPxW, targetPxH);
    if (longest > kMaxExportDim) {
        float const s = static_cast<float>(kMaxExportDim) / static_cast<float>(longest);
        targetPxW = std::max(1, static_cast<int>(std::lround(targetPxW * s)));
        targetPxH = std::max(1, static_cast<int>(std::lround(targetPxH * s)));
    }

    // Divide by contentScale so CCRenderTexture allocates targetPxW x targetPxH pixels,
    // avoiding 4x GPU blowup on High graphics.
    int const ptW = std::max(1, static_cast<int>(std::lround(static_cast<float>(targetPxW) / contentScale)));
    int const ptH = std::max(1, static_cast<int>(std::lround(static_cast<float>(targetPxH) / contentScale)));

    auto* container = CCNode::create();
    container->setContentSize({ static_cast<float>(ptW), static_cast<float>(ptH) });

    auto* sprite = CCSprite::createWithTexture(m_shot.texture.data());
    if (!sprite) return result;
    auto const texSize = sprite->getContentSize();
    sprite->setAnchorPoint({ 0.f, 0.f });
    sprite->setPosition({ 0.f, 0.f });
    sprite->setFlipY(false);
    sprite->setScaleX(static_cast<float>(ptW) / std::max(1.f, texSize.width));
    sprite->setScaleY(static_cast<float>(ptH) / std::max(1.f, texSize.height));
    container->addChild(sprite, 0);

    auto* exportDraw = PaimonDrawNode::create();
    if (!exportDraw) return result;
    exportDraw->setBlendFunc({ GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA });
    exportDraw->setAnchorPoint({ 0.f, 0.f });
    exportDraw->setPosition({ 0.f, 0.f });
    exportDraw->setScaleX(static_cast<float>(ptW) / std::max(1.f, static_cast<float>(m_shot.width)));
    exportDraw->setScaleY(static_cast<float>(ptH) / std::max(1.f, static_cast<float>(m_shot.height)));
    drawStrokes(exportDraw);
    container->addChild(exportDraw, 1);

    auto* rt = CCRenderTexture::create(ptW, ptH, kCCTexture2DPixelFormat_RGBA8888, 0);
    if (!rt) return result;
    rt->beginWithClear(0.f, 0.f, 0.f, 1.f);
    container->visit();
    rt->end();

    CCImage* img = rt->newCCImage(true);
    if (!img) return result;

    int const ow = img->getWidth();
    int const oh = img->getHeight();
    auto const* pixels = img->getData();
    if (!pixels || ow <= 0 || oh <= 0) {
        img->release();
        return result;
    }

    // Prefer WebP (quality 85): crisp annotations & text in ~100-250 KB. Fallback to PNG.
    if (ImageConverter::rgbaToWebpBuffer(pixels, static_cast<uint32_t>(ow), static_cast<uint32_t>(oh), result.bytes, 85.f)
        && !result.bytes.empty()) {
        result.mime = "image/webp";
        result.ext = "webp";
    } else if (ImageConverter::rgbaToPngBuffer(pixels, static_cast<uint32_t>(ow), static_cast<uint32_t>(oh), result.bytes)
        && !result.bytes.empty()) {
        result.mime = "image/png";
        result.ext = "png";
    }

    img->release();
    return result;
}

void FeedbackPopup::onSubmit(CCObject*) {
    if (m_submitting) return;

    std::string message = m_textInput ? std::string(m_textInput->getString()) : std::string();
    geode::utils::string::trimIP(message);
    if (message.empty()) {
        PaimonNotify::show(loc("feedback.need_text").c_str(), NotificationIcon::Warning);
        return;
    }

    m_submitting = true;
    if (m_submitBtn) {
        m_submitBtn->setEnabled(false);
        if (auto* img = m_submitBtn->getNormalImage()) {
            if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(img)) rgba->setOpacity(130);
        }
    }
    if (m_textInput) paimon::ui::detachGeodeTextInput(m_textInput);
    PaimonNotify::show(loc("feedback.sending").c_str(), NotificationIcon::Loading);

    FeedbackSubmission submission;
    int const catIdx = std::clamp(static_cast<int>(m_category), 0, kCategoryCount - 1);
    submission.category = kCategories[catIdx].id;
    submission.message = std::move(message);
    submission.includeImage = m_includeImage;
    submission.annotationsCount = static_cast<int>(m_strokes.size());
    submission.meta = m_meta;

    if (m_includeImage) {
        auto encoded = renderAnnotatedImage();
        if (!encoded.bytes.empty()) {
            submission.imageBytes = std::move(encoded.bytes);
            submission.imageMime = std::move(encoded.mime);
            submission.imageExt = std::move(encoded.ext);
        } else {
            submission.includeImage = false;
            log::warn("[Feedback] annotated export failed; sending text only");
        }
    }

    WeakRef<FeedbackPopup> self = this;
    submit(submission, [self](bool ok, std::string const&) {
        Loader::get()->queueInMainThread([self, ok]() {
            if (paimon::isRuntimeShuttingDown()) return;
            auto popup = self.lock();
            if (!popup || !popup->getParent()) return;
            if (ok) {
                PaimonNotify::show(
                    Localization::get().getString("feedback.sent").c_str(),
                    NotificationIcon::Success);
            } else {
                PaimonNotify::show(
                    Localization::get().getString("feedback.saved_local").c_str(),
                    NotificationIcon::Warning);
            }
            popup->onClose(nullptr);
        });
    });
}

void FeedbackPopup::onCancel(CCObject*) {
    this->onClose(nullptr);
}

void FeedbackPopup::onExit() {
    if (s_active == this) s_active = nullptr;
    Popup::onExit();
}

void FeedbackPopup::onClose(CCObject* sender) {
    if (m_textInput) paimon::ui::detachGeodeTextInput(m_textInput);
    if (s_active == this) s_active = nullptr;
    Popup::onClose(sender);
}

void FeedbackPopup::cleanup() {
    if (s_active == this) s_active = nullptr;
    Popup::cleanup();
}

} // namespace paimon::feedback
