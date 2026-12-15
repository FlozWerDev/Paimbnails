// PaiForge node editor: canvas, nodes, wires and touch handling.
// Palette, inspector and actions live in PaiForgeInspector.cpp.

#include "PaiForgeLayer.hpp"
#include "PaiForgeShared.hpp"

#include "../kernel/PaiBlockCatalog.hpp"
#include "../kernel/PaimonKernel.hpp"

#include "../../smooth-scroll/services/SmoothScrollController.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/cocos/text_input_node/CCIMEDispatcher.h>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace paimon::mods {

using namespace forge;
using namespace forge_ui;

namespace {

constexpr float kPaletteW = 126.f;
constexpr float kInspectorW = 158.f;
constexpr float kMargin = 4.f;
constexpr float kCanvasBarH = 22.f;
constexpr float kPaletteItemH = 16.f;
constexpr float kMinZoom = 0.3f;
constexpr float kMaxZoom = 2.2f;
constexpr float kGrid = 10.f;

bool isTyping() {
    auto* ime = CCIMEDispatcher::sharedDispatcher();
    return ime && ime->hasDelegate();
}

float headerOf(GNode const& n) {
    return n.role == NodeRole::Hat ? Layout::kHatHeader : Layout::kHeader;
}

} // namespace

// ─────────────────────────────── lifecycle ───────────────────────────────

PaiForgeLayer* PaiForgeLayer::create(PmodDocument doc, std::function<void()> onSaved) {
    auto ret = new PaiForgeLayer();
    if (ret && ret->init(std::move(doc), std::move(onSaved))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void PaiForgeLayer::open(PmodDocument doc, std::function<void()> onSaved) {
    if (auto* layer = create(std::move(doc), std::move(onSaved))) {
        auto* scene = CCScene::create();
        scene->addChild(layer);
        CCDirector::get()->pushScene(CCTransitionFade::create(0.25f, scene));
    }
}

bool PaiForgeLayer::init(PmodDocument doc, std::function<void()> onSaved) {
    if (!CCLayer::init()) return false;
    m_es = Localization::get().getLanguage() == Localization::Language::SPANISH;
    m_onSaved = std::move(onSaved);
    m_doc = std::move(doc);
    m_graph = graphFromDoc(m_doc);
    m_zoom = std::clamp(m_graph.zoom, kMinZoom, kMaxZoom);
    m_pan = CCPoint(m_graph.viewX, m_graph.viewY);

    setKeypadEnabled(true);
    setKeyboardEnabled(true);
    setMouseEnabled(true);
    setTouchEnabled(true);
    setTouchMode(kCCTouchesOneByOne);
    setTouchPriority(0);

    buildChrome();
    layoutPanels();
    rebuildChips();
    rebuildPalette();
    rebuildAllViews();
    if (m_pan.x == 0.f && m_pan.y == 0.f) fitView();
    rebuildInspector();
    compileNow();
    scheduleUpdate();
    showStatus(m_es ? "Arrastra bloques, une sus puntos y manten pulsado para ver que hace cada uno."
                    : "Drag blocks, connect their dots and hold one to see what it does.", paimon::ui::palette::info, 6.f);
    return true;
}

void PaiForgeLayer::onExit() {
    m_graph.viewX = m_pan.x;
    m_graph.viewY = m_pan.y;
    m_graph.zoom = m_zoom;
    CCLayer::onExit();
}

PmodDocument PaiForgeLayer::currentDocument() const {
    Graph g = m_graph;
    g.viewX = m_pan.x;
    g.viewY = m_pan.y;
    g.zoom = m_zoom;
    return docFromGraph(g, m_doc);
}

void PaiForgeLayer::applyDocument(PmodDocument const& doc, char const* reason) {
    pushUndo();
    m_doc.manifest = doc.manifest;
    m_doc.assets = doc.assets;
    m_doc.format = doc.format;
    m_graph = graphFromDoc(doc);
    m_selected = 0;
    m_pendingLink.reset();
    m_needsViews = true;
    m_needsInspector = true;
    m_needsCompile = true;
    m_dirty = true;
    if (m_titleLabel) m_titleLabel->setString(("PaiForge: " + m_doc.manifest.name).c_str());
    showStatus(fmt::format("{} {}", m_es ? "Aplicado:" : "Applied:", reason ? reason : ""), paimon::ui::palette::success);
}

// ──────────────────────────────── chrome ────────────────────────────────

void PaiForgeLayer::buildChrome() {
    paimon::ui::decorateScene(this, {20, 42, 92}, true);

    m_topBarBg = makeGdFrame("GJ_square05.png", {100.f, m_topH}, {235, 240, 255}, 245, 0.42f);
    addChild(m_topBarBg, 15);
    m_topDivider = paimon::ui::makeDivider(100.f, paimon::ui::palette::gold, 130);
    if (m_topDivider) addChild(m_topDivider, 16);
    m_titleIcon = makeGdIcon("GJ_hammerIcon_001.png", 13.f);
    if (m_titleIcon) addChild(m_titleIcon, 20);

    m_paletteBg = makeGdFrame("GJ_square05.png", {kPaletteW, 100.f}, {235, 240, 255}, 245, 0.46f);
    addChild(m_paletteBg, 1);
    m_paletteListBg = paimon::ui::makeInset({kPaletteW - 8.f, 60.f}, 145, {8, 12, 24});
    addChild(m_paletteListBg, 2);
    m_paletteDivider = paimon::ui::makeDivider(kPaletteW - 14.f, paimon::ui::palette::gold, 110);
    if (m_paletteDivider) addChild(m_paletteDivider, 5);

    m_inspectorBg = makeGdFrame("GJ_square05.png", {kInspectorW, 100.f}, {235, 240, 255}, 245, 0.46f);
    addChild(m_inspectorBg, 1);
    m_inspectorWell = paimon::ui::makeInset({kInspectorW - 10.f, 80.f}, 135, {8, 12, 24});
    addChild(m_inspectorWell, 2);

    m_canvasBg = makeGdFrame("GJ_square05.png", {100.f, 100.f}, {220, 232, 255}, 255, 0.46f);
    addChild(m_canvasBg, 1);

    m_canvasStencil = CCDrawNode::create();
    m_canvasClip = CCClippingNode::create(m_canvasStencil);
    addChild(m_canvasClip, 2);

    m_canvasGridBg = paimon::SpriteHelper::safeCreate("game_bg_01_001.png");
    if (!m_canvasGridBg) m_canvasGridBg = paimon::SpriteHelper::safeCreate("GJ_gradientBG.png");
    if (m_canvasGridBg) {
        if (auto* tex = m_canvasGridBg->getTexture()) {
            unsigned int pw = tex->getPixelsWide();
            unsigned int ph = tex->getPixelsHigh();
            if (pw > 0 && ph > 0 && (pw & (pw - 1)) == 0 && (ph & (ph - 1)) == 0) {
                ccTexParams params{GL_LINEAR, GL_LINEAR, GL_REPEAT, GL_CLAMP_TO_EDGE};
                tex->setTexParameters(&params);
                m_canvasGridRepeats = true;
            }
        }
        m_canvasGridBg->setAnchorPoint({0.f, 0.f});
        m_canvasGridBg->setColor({28, 56, 108});
        m_canvasGridBg->setOpacity(255);
        m_canvasClip->addChild(m_canvasGridBg, 0);
    }

    m_originLayer = CCNode::create();
    m_canvasClip->addChild(m_originLayer, 1);
    m_originH = paimon::SpriteHelper::safeCreateWithFrameName("floorLine_001.png");
    if (m_originH) {
        m_originH->setColor({120, 205, 255});
        m_originH->setOpacity(55);
        m_originLayer->addChild(m_originH);
    }
    m_originV = paimon::SpriteHelper::safeCreateWithFrameName("floorLine_001.png");
    if (m_originV) {
        m_originV->setRotation(90.f);
        m_originV->setColor({120, 205, 255});
        m_originV->setOpacity(55);
        m_originLayer->addChild(m_originV);
    }
    m_originDot = makeGdIcon("d_circle_01_001.png", 6.f, {160, 230, 255}, 120);
    if (m_originDot) m_originLayer->addChild(m_originDot);

    m_world = CCNode::create();
    m_canvasClip->addChild(m_world, 2);
    m_wires = PaimonDrawNode::create();
    m_wires->setBlendFunc({GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
    m_world->addChild(m_wires, 0);
    m_nodesLayer = CCNode::create();
    m_world->addChild(m_nodesLayer, 1);
    m_portsLayer = CCNode::create();
    m_world->addChild(m_portsLayer, 2);
    m_highlightLayer = CCNode::create();
    m_world->addChild(m_highlightLayer, 3);
    m_overlay = PaimonDrawNode::create();
    m_overlay->setBlendFunc({GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
    m_world->addChild(m_overlay, 4);

    m_canvasBarBg = makeGdFrame("GJ_square05.png", {100.f, kCanvasBarH}, {225, 235, 255}, 248, 0.34f);
    addChild(m_canvasBarBg, 6);
    m_canvasHintBg = makeGdFrame("GJ_square05.png", {110.f, 16.f}, {220, 230, 250}, 230, 0.30f);
    addChild(m_canvasHintBg, 6);
    m_hintIcon = makeGdIcon("GJ_completesIcon_001.png", 10.f);
    if (m_hintIcon) addChild(m_hintIcon, 7);
    m_canvasSelBg = makeGdFrame("GJ_square05.png", {100.f, 18.f}, {220, 230, 250}, 235, 0.30f);
    m_canvasSelBg->setVisible(false);
    addChild(m_canvasSelBg, 6);
    m_canvasStatusBg = paimon::ui::makeInset({100.f, 14.f}, 205, {10, 14, 26});
    m_canvasStatusBg->setVisible(false);
    addChild(m_canvasStatusBg, 8);

    m_hintLabel = paimon::ui::makeLabel("", 300.f, 0.25f, paimon::ui::palette::muted);
    m_hintLabel->setAnchorPoint({0.f, 0.5f});
    addChild(m_hintLabel, 7);

    m_canvasTools = paimon::ui::makeZeroMenu("paiforge-canvas-tools"_spr);
    addChild(m_canvasTools, 8);
    m_canvasHud = CCNode::create();
    addChild(m_canvasHud, 9);

    m_paletteStencil = CCDrawNode::create();
    m_paletteClip = CCClippingNode::create(m_paletteStencil);
    addChild(m_paletteClip, 4);
    m_paletteContent = CCNode::create();
    m_paletteClip->addChild(m_paletteContent);

    m_search = TextInput::create((kPaletteW - 10.f) / 0.7f, m_es ? "Buscar bloque..." : "Search block...", "chatFont.fnt");
    m_search->setScale(0.7f);
    m_search->setMaxCharCount(32);
    m_search->setCallback([this](std::string const& q) {
        m_query = q;
        m_paletteScroll = 0.f;
        m_needsPalette = true;
    });
    addChild(m_search, 6);

    m_chipMenu = paimon::ui::makeZeroMenu("paiforge-chips"_spr);
    addChild(m_chipMenu, 6);

    m_inspectorNode = CCNode::create();
    addChild(m_inspectorNode, 6);

    m_topMenu = paimon::ui::makeZeroMenu("paiforge-top-menu"_spr);
    addChild(m_topMenu, 20);

    m_titleLabel = paimon::ui::makeTitle(("PaiForge: " + m_doc.manifest.name).c_str(), 120.f, 0.4f);
    m_titleLabel->setAnchorPoint({0.f, 0.5f});
    addChild(m_titleLabel, 20);

    m_statusLabel = paimon::ui::makeLabel("", 300.f, 0.25f, paimon::ui::palette::muted);
    m_statusLabel->setAnchorPoint({0.5f, 0.5f});
    addChild(m_statusLabel, 9);
}

CCRect PaiForgeLayer::canvasViewRect() const {
    return CCRect(
        m_canvasRect.getMinX() + 3.f,
        m_canvasRect.getMinY() + kCanvasBarH + 3.f,
        std::max(40.f, m_canvasRect.size.width - 6.f),
        std::max(40.f, m_canvasRect.size.height - kCanvasBarH - 6.f)
    );
}

void PaiForgeLayer::layoutPanels() {
    auto win = CCDirector::get()->getWinSize();
    float top = win.height - m_topH;
    float h = top - kMargin - 2.f;

    m_topBarBg->setPosition({0.f, top});
    m_topBarBg->setContentSize({win.width, m_topH});
    if (m_topDivider) {
        m_topDivider->setPosition({win.width * 0.5f, top + 0.5f});
        m_topDivider->setScaleX(win.width / std::max(1.f, m_topDivider->getContentSize().width));
    }

    m_paletteRect = CCRect(kMargin, kMargin, kPaletteW, h);
    float rightEdge = win.width - kMargin;
    if (m_inspectorOpen) {
        m_inspectorRect = CCRect(win.width - kMargin - kInspectorW, kMargin, kInspectorW, h);
        rightEdge = m_inspectorRect.getMinX() - kMargin;
    } else {
        m_inspectorRect = CCRect(win.width + 10.f, kMargin, 0.f, 0.f);
    }
    float cx = m_paletteRect.getMaxX() + kMargin;
    m_canvasRect = CCRect(cx, kMargin, std::max(120.f, rightEdge - cx), h);

    m_paletteBg->setPosition(m_paletteRect.origin);
    m_paletteBg->setContentSize(m_paletteRect.size);

    m_inspectorBg->setVisible(m_inspectorOpen);
    m_inspectorWell->setVisible(m_inspectorOpen);
    m_inspectorNode->setVisible(m_inspectorOpen);
    m_inspectorBg->setPosition(m_inspectorRect.origin);
    m_inspectorBg->setContentSize({kInspectorW, h});
    m_inspectorWell->setPosition({m_inspectorRect.origin.x + 5.f, m_inspectorRect.origin.y + 5.f});
    m_inspectorWell->setContentSize({kInspectorW - 10.f, std::max(20.f, h - 10.f)});

    m_canvasBg->setPosition(m_canvasRect.origin);
    m_canvasBg->setContentSize(m_canvasRect.size);
    m_canvasBarBg->setPosition({m_canvasRect.getMinX() + 2.f, m_canvasRect.getMinY() + 2.f});
    m_canvasBarBg->setContentSize({std::max(40.f, m_canvasRect.size.width - 4.f), kCanvasBarH});

    auto view = canvasViewRect();
    m_canvasStencil->clear();
    drawFilledRect(m_canvasStencil, view, {1.f, 1.f, 1.f, 1.f});

    m_search->setPosition({m_paletteRect.getMidX(), m_paletteRect.getMaxY() - 12.f});
    m_canvasHintBg->setPosition({view.getMinX() + 4.f, view.getMaxY() - 19.f});
    if (m_hintIcon) m_hintIcon->setPosition({view.getMinX() + 12.f, view.getMaxY() - 11.f});
    m_hintLabel->setPosition({view.getMinX() + 20.f, view.getMaxY() - 11.f});
    m_statusLabel->setPosition({view.getMidX(), view.getMinY() + 9.f});
    if (!m_statusText.empty() && m_canvasStatusBg) {
        float sw = std::min(view.size.width - 10.f, m_statusLabel->getScaledContentSize().width + 14.f);
        m_canvasStatusBg->setContentSize({std::max(40.f, sw), 14.f});
        m_canvasStatusBg->setPosition({view.getMidX() - std::max(40.f, sw) * 0.5f, view.getMinY() + 2.f});
    }
    m_inspectorNode->setPosition({m_inspectorRect.origin.x + 4.f, m_inspectorRect.origin.y + 4.f});
    m_inspectorNode->setContentSize({kInspectorW - 8.f, std::max(20.f, h - 8.f)});

    rebuildTopBar();
    rebuildCanvasTools();
    applyView();
    m_needsInspector = true;
    m_needsPalette = true;
}

void PaiForgeLayer::rebuildTopBar() {
    m_topMenu->removeAllChildren();
    auto win = CCDirector::get()->getWinSize();
    float y = win.height - m_topH * 0.5f;

    auto* backBtn = paimon::ui::makeBackButton([this] { keyBackClicked(); });
    backBtn->setPosition({16.f, y});
    backBtn->setScale(0.56f);
    backBtn->m_baseScale = 0.56f;
    m_topMenu->addChild(backBtn);
    if (m_titleIcon) m_titleIcon->setPosition({34.f, y});
    m_titleLabel->setPosition({45.f, y});

    struct B { char const* es; char const* en; paimon::ui::Btn skin; std::function<void()> fn; };
    std::vector<B> buttons = {
        {"Probar", "Test", paimon::ui::Btn::Green, [this] { onHotTest(); }},
        {"Guardar", "Save", paimon::ui::Btn::Cyan, [this] { onSaveLocal(); }},
        {"Escena", "Scene", paimon::ui::Btn::Pink, [this] { onOpenVisualizer(); }},
        {"Codigo", "Code", paimon::ui::Btn::Gray, [this] { onOpenCode(); }},
        {".pmod", ".pmod", paimon::ui::Btn::Gray, [this] { onExportFile(); }},
        {"Publicar", "Publish", paimon::ui::Btn::Blue, [this] { onPublish(); }},
        {m_inspectorOpen ? "Panel >" : "< Panel", m_inspectorOpen ? "Panel >" : "< Panel", paimon::ui::Btn::Gray, [this] { onToggleInspector(); }},
    };
    float x = win.width - 6.f;
    for (auto it = buttons.rbegin(); it != buttons.rend(); ++it) {
        auto* btn = paimon::ui::makeButton(m_es ? it->es : it->en, it->fn, it->skin, 0.f, 0.32f);
        float w = btn->getScaledContentSize().width;
        btn->setPosition({x - w * 0.5f, y});
        x -= w + 3.f;
        m_topMenu->addChild(btn);
    }

    auto* redoBtn = paimon::ui::makeFrameButton("GJ_redoBtn_001.png", 0.48f, [this] { redo(); });
    float rw = redoBtn->getScaledContentSize().width;
    redoBtn->setPosition({x - rw * 0.5f, y});
    x -= rw + 3.f;
    m_topMenu->addChild(redoBtn);

    auto* undoBtn = paimon::ui::makeFrameButton("GJ_undoBtn_001.png", 0.48f, [this] { undo(); });
    float uw = undoBtn->getScaledContentSize().width;
    undoBtn->setPosition({x - uw * 0.5f, y});
    x -= uw + 5.f;
    m_topMenu->addChild(undoBtn);

    float titleMax = std::max(40.f, x - 50.f);
    m_titleLabel->limitLabelWidth(titleMax, 0.4f, 0.15f);
}

void PaiForgeLayer::rebuildCanvasTools() {
    m_canvasTools->removeAllChildren();
    m_canvasHud->removeAllChildren();
    m_zoomLabel = nullptr;

    float x = m_canvasRect.getMinX() + 7.f;
    float y = m_canvasRect.getMinY() + 2.f + kCanvasBarH * 0.5f;

    auto* zoomOutBtn = paimon::ui::makeFrameButton("GJ_zoomOutBtn_001.png", 0.40f, [this] {
        auto view = canvasViewRect();
        auto c = CCPoint{view.getMidX(), view.getMidY()};
        auto wpt = toWorld(c);
        m_zoom = std::clamp(m_zoom / 1.2f, kMinZoom, kMaxZoom);
        m_pan = c - CCPoint{view.getMidX(), view.getMidY()} - wpt * m_zoom;
        applyView();
    });
    float zow = zoomOutBtn->getScaledContentSize().width;
    zoomOutBtn->setPosition({x + zow * 0.5f, y});
    m_canvasTools->addChild(zoomOutBtn);
    x += zow + 2.f;

    auto* zoomPill = paimon::ui::makeInset({28.f, 13.f}, 185, {10, 14, 28});
    zoomPill->setPosition({x, y - 6.5f});
    m_canvasHud->addChild(zoomPill, 0);
    m_zoomLabel = paimon::ui::makeLabel(fmt::format("{}%", static_cast<int>(std::round(m_zoom * 100.f))).c_str(), 26.f, 0.24f, paimon::ui::palette::text);
    m_zoomLabel->setPosition({x + 14.f, y});
    m_canvasHud->addChild(m_zoomLabel, 1);
    x += 30.f;

    auto* zoomInBtn = paimon::ui::makeFrameButton("GJ_zoomInBtn_001.png", 0.40f, [this] {
        auto view = canvasViewRect();
        auto c = CCPoint{view.getMidX(), view.getMidY()};
        auto wpt = toWorld(c);
        m_zoom = std::clamp(m_zoom * 1.2f, kMinZoom, kMaxZoom);
        m_pan = c - CCPoint{view.getMidX(), view.getMidY()} - wpt * m_zoom;
        applyView();
    });
    float ziw = zoomInBtn->getScaledContentSize().width;
    zoomInBtn->setPosition({x + ziw * 0.5f, y});
    m_canvasTools->addChild(zoomInBtn);
    x += ziw + 4.f;

    std::vector<CCMenuItem*> rowItems;
    auto add = [&](char const* text, std::function<void()> fn, paimon::ui::Btn skin = paimon::ui::Btn::Gray) {
        auto* btn = paimon::ui::makeButton(text, std::move(fn), skin, 0.f, 0.28f);
        m_canvasTools->addChild(btn);
        rowItems.push_back(btn);
        return btn;
    };
    add(m_es ? "Ver todo" : "Fit", [this] { fitView(); });
    add(m_es ? "Ordenar" : "Arrange", [this] { autoArrange(); });
    add(m_snap ? (m_es ? "Iman: si" : "Snap: on") : (m_es ? "Iman: no" : "Snap: off"), [this] {
        m_snap = !m_snap;
        Ref<PaiForgeLayer> self = this;
        queueInMainThread([self] { if (self->getParent()) self->rebuildCanvasTools(); });
    }, m_snap ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
    add(m_autoJoin ? (m_es ? "Auto-unir: si" : "Auto-join: on") : (m_es ? "Auto-unir: no" : "Auto-join: off"), [this] {
        m_autoJoin = !m_autoJoin;
        showStatus(m_autoJoin
            ? (m_es ? "Al tocar un bloque de la paleta se unira debajo del seleccionado." : "Tapping a palette block joins it under the selection.")
            : (m_es ? "Los bloques nuevos apareceran sueltos para que los unas a mano." : "New blocks appear loose so you can wire them by hand."));
        Ref<PaiForgeLayer> self = this;
        queueInMainThread([self] { if (self->getParent()) self->rebuildCanvasTools(); });
    }, m_autoJoin ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
    add(m_es ? "+ Nota" : "+ Note", [this] { addNoteAtCenter(); }, paimon::ui::Btn::Cyan);
    add(m_es ? "Consola" : "Console", [this] { onToggleConsole(); }, m_consoleOpen ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);

    paimon::ui::layoutButtonRow(rowItems, x, m_canvasRect.getMaxX() - 6.f, y, 2.5f, paimon::ui::RowAlign::Left);

    if (m_selected) {
        auto view = canvasViewRect();
        float rightEdge = view.getMaxX() - 6.f;
        float rx = rightEdge;
        float sy = view.getMaxY() - 11.f;
        auto addRight = [&](char const* text, std::function<void()> fn, paimon::ui::Btn skin) {
            auto* btn = paimon::ui::makeButton(text, std::move(fn), skin, 0.f, 0.27f);
            float w = btn->getScaledContentSize().width;
            btn->setPosition({rx - w * 0.5f, sy});
            rx -= w + 2.f;
            m_canvasTools->addChild(btn);
        };
        addRight(m_es ? "Borrar" : "Delete", [this] { deleteSelected(); }, paimon::ui::Btn::Red);
        addRight(m_es ? "Duplicar" : "Duplicate", [this] { duplicateSelected(); }, paimon::ui::Btn::Cyan);
        if (auto const* n = m_graph.find(m_selected); n && (n->role == NodeRole::Stmt || n->role == NodeRole::Expr)) {
            addRight(m_es ? "Soltar" : "Detach", [this] { detachSelected(); }, paimon::ui::Btn::Gray);
        }
        if (auto const* n = m_graph.find(m_selected); n && n->role != NodeRole::Note && n->role != NodeRole::Setting) {
            addRight(n->collapsed ? (m_es ? "Desplegar" : "Expand") : (m_es ? "Plegar" : "Fold"),
                [this] { toggleCollapseSelected(); }, paimon::ui::Btn::Gray);
        }
        float selW = std::max(24.f, rightEdge - (rx + 2.f) + 6.f);
        m_canvasSelBg->setPosition({rx - 1.f, sy - 9.f});
        m_canvasSelBg->setContentSize({selW, 18.f});
        m_canvasSelBg->setVisible(true);
    } else if (m_canvasSelBg) {
        m_canvasSelBg->setVisible(false);
    }
}

void PaiForgeLayer::showStatus(std::string const& text, ccColor3B color, float seconds) {
    m_statusText = text;
    m_statusTimer = seconds;
    auto view = canvasViewRect();
    if (m_statusLabel) {
        m_statusLabel->stopAllActions();
        m_statusLabel->setString(text.c_str());
        m_statusLabel->limitLabelWidth(std::max(60.f, view.size.width - 20.f), 0.25f, 0.12f);
        m_statusLabel->setColor(color);
        m_statusLabel->setOpacity(255);
        m_statusLabel->setPosition({view.getMidX(), view.getMinY() + 9.f});
    }
    if (m_canvasStatusBg && m_statusLabel) {
        m_canvasStatusBg->stopAllActions();
        if (text.empty()) {
            m_canvasStatusBg->setVisible(false);
        } else {
            float w = std::max(40.f, std::min(view.size.width - 10.f, m_statusLabel->getScaledContentSize().width + 14.f));
            m_canvasStatusBg->setContentSize({w, 14.f});
            m_canvasStatusBg->setPosition({view.getMidX() - w * 0.5f, view.getMinY() + 2.f});
            m_canvasStatusBg->setOpacity(205);
            m_canvasStatusBg->setVisible(true);
        }
    }
}

// ──────────────────────────────── view ────────────────────────────────

CCPoint PaiForgeLayer::toWorld(CCPoint p) const {
    auto view = canvasViewRect();
    CCPoint c{view.getMidX() + m_pan.x, view.getMidY() + m_pan.y};
    return {(p.x - c.x) / m_zoom, (p.y - c.y) / m_zoom};
}

CCPoint PaiForgeLayer::toLayer(CCPoint w) const {
    auto view = canvasViewRect();
    return {w.x * m_zoom + view.getMidX() + m_pan.x, w.y * m_zoom + view.getMidY() + m_pan.y};
}

void PaiForgeLayer::applyView() {
    auto view = canvasViewRect();
    m_world->setScale(m_zoom);
    m_world->setPosition({view.getMidX() + m_pan.x, view.getMidY() + m_pan.y});
    if (m_zoomLabel) m_zoomLabel->setString(fmt::format("{}%", static_cast<int>(std::round(m_zoom * 100.f))).c_str());
    bool showRows = m_zoom >= 0.28f;
    for (auto& [_, v] : m_views) {
        for (auto* r : v.rows) if (r) r->setVisible(showRows);
        for (auto* d : v.rowDecor) if (d) d->setVisible(showRows);
    }
    redrawGrid();
    redrawWires();
    redrawOverlay();
}

void PaiForgeLayer::redrawGrid() {
    auto view = canvasViewRect();
    if (m_canvasGridBg) {
        auto texSz = m_canvasGridBg->getTexture() ? m_canvasGridBg->getTexture()->getContentSize() : m_canvasGridBg->getContentSize();
        float cropY = texSz.height * 0.34f;
        float cropH = texSz.height * 0.64f;
        if (m_canvasGridRepeats && cropH > 1.f) {
            float scale = view.size.height / cropH;
            float rectW = view.size.width / scale;
            float scrollX = -m_pan.x * 0.25f / scale;
            m_canvasGridBg->setPosition(view.origin);
            m_canvasGridBg->setScale(scale);
            m_canvasGridBg->setTextureRect(CCRect(scrollX, cropY, rectW, cropH));
        } else {
            if (texSz.width > 0.f && cropH > 1.f) {
                m_canvasGridBg->setTextureRect(CCRect(0.f, cropY, texSz.width, cropH));
                m_canvasGridBg->setPosition(view.origin);
                m_canvasGridBg->setScaleX(view.size.width / texSz.width);
                m_canvasGridBg->setScaleY(view.size.height / cropH);
            }
        }
    }

    auto origin = toLayer({0.f, 0.f});
    if (m_originH) {
        bool vis = origin.y >= view.getMinY() && origin.y <= view.getMaxY();
        m_originH->setVisible(vis);
        if (vis) {
            m_originH->setPosition({view.getMidX(), origin.y});
            m_originH->setScaleX(view.size.width / std::max(1.f, m_originH->getContentSize().width));
            m_originH->setScaleY(0.5f);
        }
    }
    if (m_originV) {
        bool vis = origin.x >= view.getMinX() && origin.x <= view.getMaxX();
        m_originV->setVisible(vis);
        if (vis) {
            m_originV->setPosition({origin.x, view.getMidY()});
            m_originV->setScaleX(view.size.height / std::max(1.f, m_originV->getContentSize().width));
            m_originV->setScaleY(0.5f);
        }
    }
    if (m_originDot) {
        m_originDot->setVisible(view.containsPoint(origin));
        m_originDot->setPosition(origin);
    }
}

ccColor3B PaiForgeLayer::groupColor(int uid) const {
    if (!m_colorCacheValid) {
        m_colorCache.clear();
        m_colorCacheValid = true;
    }
    if (auto it = m_colorCache.find(uid); it != m_colorCache.end()) return it->second;
    ccColor3B result{118, 122, 138};
    auto const* n = m_graph.find(uid);
    if (n && n->role == NodeRole::Setting) {
        result = {255, 196, 72};
    } else if (n && n->role == NodeRole::Note) {
        result = hexColor(n->color, {255, 226, 122});
    } else if (int hat = m_graph.groupOf(uid)) {
        size_t index = 0;
        std::string hatId;
        for (auto const& o : m_graph.nodes) {
            if (o.uid == hat) { hatId = o.blockId; break; }
            if (o.role == NodeRole::Hat) ++index;
        }
        auto it = m_graph.groupColors.find(hatId);
        result = hexColor(it != m_graph.groupColors.end() ? it->second : defaultGroupColor(index));
    }
    m_colorCache[uid] = result;
    return result;
}

ccColor3B PaiForgeLayer::nodeColor(GNode const& n) const {
    return groupColor(n.uid);
}

std::string PaiForgeLayer::rowText(GNode const& n, RowInfo const& row) const {
    switch (row.kind) {
        case RowInfo::Kind::Body: return m_es ? "hacer >" : "do >";
        case RowInfo::Kind::Else: return m_es ? "si no >" : "else >";
        case RowInfo::Kind::SettingInfo: {
            auto const& s = n.setting;
            if (row.param == "type") {
                if (s.type == "number" || s.type == "slider") {
                    return fmt::format("{} {}..{}{}", s.type, s.minVal, s.maxVal, s.step > 0 ? fmt::format(" /{}", s.step) : "");
                }
                if (s.type == "choice") {
                    std::string o;
                    for (auto const& opt : s.options) o += (o.empty() ? "" : ",") + opt;
                    return "choice: " + o;
                }
                return s.type;
            }
            return fmt::format("= {}  {}", s.defaultValue,
                s.userEditable ? (m_es ? "[el usuario puede cambiarlo]" : "[user can change]")
                               : (m_es ? "[bloqueado]" : "[locked]"));
        }
        case RowInfo::Kind::NoteText: return {};
        case RowInfo::Kind::Param: break;
    }
    auto const* def = findBlockDef(n.kind);
    BlockParamSpec const* spec = nullptr;
    if (def) for (auto const& p : def->params) if (p.name == row.param) spec = &p;
    std::string label = spec ? stripRange(m_es ? spec->labelEs : spec->labelEn) : row.param;
    if (auto it = n.links.find(row.param); it != n.links.end()) {
        auto const* src = m_graph.find(it->second);
        return label + ": <- " + (src ? nodeTitle(*src, m_es) : std::string("?"));
    }
    std::string value;
    if (auto it = n.literals.find(row.param); it != n.literals.end()) value = it->second.literal;
    else if (spec) value = spec->defaultValue;
    if (value == "true") value = m_es ? "si" : "yes";
    else if (value == "false") value = "no";
    if (value.size() > 40) value = value.substr(0, 38) + "..";
    if (value.empty()) value = m_es ? "(vacio)" : "(empty)";
    return label + ": " + value;
}

void PaiForgeLayer::rebuildAllViews() {
    m_nodesLayer->removeAllChildren();
    m_views.clear();
    m_colorCacheValid = false;
    for (auto const& n : m_graph.nodes) rebuildNodeView(n.uid);
    applyView();
}

void PaiForgeLayer::rebuildNodeView(int uid) {
    if (auto it = m_views.find(uid); it != m_views.end()) {
        if (it->second.root) it->second.root->removeFromParent();
        m_views.erase(it);
    }
    auto const* n = m_graph.find(uid);
    if (!n) return;
    auto sz = nodeSize(*n);
    float header = headerOf(*n);
    NodeView v;
    v.root = CCNode::create();
    v.root->setContentSize({sz.w, sz.h});
    v.root->setPosition({n->x, n->y - sz.h});
    int z = 0;
    if (auto zi = m_nodeZ.find(uid); zi != m_nodeZ.end()) z = zi->second;
    m_nodesLayer->addChild(v.root, z);

    auto color = nodeColor(*n);
    bool loose = (n->role == NodeRole::Stmt || n->role == NodeRole::Expr) && !m_graph.groupOf(uid);

    if (n->role == NodeRole::Note) {
        v.body = makeGdFrame("GJ_square06.png", {sz.w, sz.h}, color, 248, 0.40f);
        v.root->addChild(v.body, 0);
        v.icon = makeGdIcon("GJ_infoIcon_001.png", 9.f, {90, 72, 20});
        if (v.icon) {
            v.icon->setPosition({9.f, sz.h - header * 0.5f});
            v.root->addChild(v.icon, 2);
        }
        v.title = paimon::ui::makeLabel(m_es ? "Nota" : "Note", sz.w - 22.f, 0.24f, {60, 50, 20});
        v.title->setAnchorPoint({0.f, 0.5f});
        v.title->setPosition({17.f, sz.h - header * 0.5f});
        v.root->addChild(v.title, 2);
        if (auto* div = paimon::ui::makeDivider(sz.w - 10.f, {120, 96, 30}, 130)) {
            div->setPosition({sz.w * 0.5f, sz.h - header});
            v.root->addChild(div, 1);
            v.rowDecor.push_back(div);
        }
        auto* txt = CCLabelBMFont::create(n->text.empty() ? "..." : n->text.c_str(), "chatFont.fnt", (sz.w - 12.f) / 0.42f, kCCTextAlignmentLeft);
        txt->setScale(0.42f);
        txt->setColor({40, 32, 10});
        txt->setAnchorPoint({0.f, 1.f});
        txt->setPosition({6.f, sz.h - header - 2.f});
        v.root->addChild(txt, 2);
        v.rows.push_back(txt);
        m_views[uid] = v;
        return;
    }

    auto bodyColor = mix(color, {170, 185, 220}, loose ? 0.85f : 0.72f);
    v.body = makeGdFrame("GJ_square05.png", {sz.w, sz.h}, bodyColor, 248, 0.36f);
    v.root->addChild(v.body, 0);
    v.header = makeGdFrame("GJ_button_04.png", {sz.w - 2.f, header}, loose ? ccColor3B{115, 120, 136} : color, 255, 0.30f);
    v.header->setPosition({1.f, sz.h - header});
    v.root->addChild(v.header, 1);
    v.border = makeGdFrame("GJ_square07.png", {sz.w, sz.h}, loose ? ccColor3B{135, 142, 160} : color, 175, 0.36f);
    v.root->addChild(v.border, 2);

    auto const* def = findBlockDef(n->kind);
    char const* iconFrame = n->role == NodeRole::Setting
        ? "GJ_optionsBtn02_001.png"
        : (def ? shapeIconFrame(def->shape) : "d_circle_01_001.png");
    std::string_view iconKind;
    if (n->role == NodeRole::Setting) {
        auto const& t = n->setting.type;
        iconKind = t == "slider" ? "special.slider" : t == "number" ? "special.number"
            : t == "bool" ? "special.toggle" : t == "text" ? "special.text"
            : t == "color" ? "special.color" : t == "choice" ? "special.choice" : std::string_view{};
    } else if (def) {
        iconKind = def->kind;
    }
    v.icon = makeKindIcon(iconKind, iconFrame, 8.5f, {255, 255, 255}, 245);
    if (v.icon) {
        v.icon->setPosition({9.f, sz.h - header * 0.5f});
        v.root->addChild(v.icon, 3);
    }

    std::string title = nodeTitle(*n, m_es);
    if (n->collapsed) title += " ...";
    v.title = paimon::ui::makeLabel(title.c_str(), sz.w - 22.f, n->role == NodeRole::Hat ? 0.28f : 0.25f, paimon::ui::palette::text);
    v.title->setAnchorPoint({0.f, 0.5f});
    v.title->setPosition({17.f, sz.h - header * 0.5f});
    v.root->addChild(v.title, 3);

    bool showRows = m_zoom >= 0.28f;
    auto rows = nodeRows(*n);
    for (size_t i = 0; i < rows.size(); ++i) {
        auto const& row = rows[i];
        std::string text = rowText(*n, row);
        bool linked = row.kind == RowInfo::Kind::Param && n->links.count(row.param);
        float ry = sz.h - header - (static_cast<float>(i) + 0.5f) * Layout::kRow - 1.f;
        if (i > 0) {
            if (auto* div = paimon::ui::makeDivider(sz.w - 10.f, {140, 170, 220}, 55)) {
                div->setPosition({sz.w * 0.5f, sz.h - header - static_cast<float>(i) * Layout::kRow - 1.f});
                div->setVisible(showRows);
                v.root->addChild(div, 1);
                v.rowDecor.push_back(div);
            }
        }
        if (linked || row.kind == RowInfo::Kind::Body || row.kind == RowInfo::Kind::Else) {
            auto* well = paimon::ui::makeInset({sz.w - 10.f, Layout::kRow - 1.5f}, 75,
                linked ? ccColor3B{20, 45, 70} : ccColor3B{45, 36, 16});
            well->setPosition({5.f, ry - (Layout::kRow - 1.5f) * 0.5f});
            well->setVisible(showRows);
            v.root->addChild(well, 1);
            v.rowDecor.push_back(well);
        }
        auto* lbl = CCLabelBMFont::create(text.c_str(), "chatFont.fnt");
        lbl->limitLabelWidth(sz.w - 18.f, 0.42f, 0.2f);
        if (row.kind == RowInfo::Kind::Body || row.kind == RowInfo::Kind::Else) {
            lbl->setAnchorPoint({1.f, 0.5f});
            lbl->setPosition({sz.w - 8.f, ry});
            lbl->setColor({255, 220, 140});
        } else {
            lbl->setAnchorPoint({0.f, 0.5f});
            lbl->setPosition({8.f, ry});
            lbl->setColor(linked ? ccColor3B{140, 230, 255} : ccColor3B{225, 228, 238});
        }
        lbl->setVisible(showRows);
        v.root->addChild(lbl, 2);
        v.rows.push_back(lbl);
    }
    m_views[uid] = v;
}

void PaiForgeLayer::refreshColors() {
    m_colorCacheValid = false;
    for (auto const& n : m_graph.nodes) rebuildNodeView(n.uid);
    redrawWires();
    redrawOverlay();
}

// ──────────────────────────────── ports ────────────────────────────────

CCPoint PaiForgeLayer::portPos(GNode const& n, PortType type, std::string const& param) const {
    auto sz = nodeSize(n);
    float header = headerOf(n);
    switch (type) {
        case PortType::In: return {n.x + 12.f, n.y};
        case PortType::Next: return {n.x + 12.f, n.y - sz.h};
        case PortType::Out: return {n.x + sz.w, n.y - header * 0.5f};
        default: break;
    }
    auto rows = nodeRows(n);
    for (size_t i = 0; i < rows.size(); ++i) {
        float ry = n.y - header - (static_cast<float>(i) + 0.5f) * Layout::kRow - 1.f;
        if (type == PortType::Param && rows[i].kind == RowInfo::Kind::Param && rows[i].param == param) return {n.x, ry};
        if (type == PortType::Body && rows[i].kind == RowInfo::Kind::Body) return {n.x + sz.w, ry};
        if (type == PortType::Else && rows[i].kind == RowInfo::Kind::Else) return {n.x + sz.w, ry};
    }
    return {n.x, n.y - header};
}

std::vector<PaiForgeLayer::PortRef> PaiForgeLayer::portsOf(GNode const& n) const {
    std::vector<PortRef> out;
    if (n.role == NodeRole::Note) return out;
    if (n.role == NodeRole::Stmt) out.push_back({n.uid, PortType::In, {}});
    if (n.role == NodeRole::Hat || n.role == NodeRole::Stmt) out.push_back({n.uid, PortType::Next, {}});
    if (n.role == NodeRole::Expr || n.role == NodeRole::Setting) out.push_back({n.uid, PortType::Out, {}});
    for (auto const& row : nodeRows(n)) {
        if (row.kind == RowInfo::Kind::Param && n.role != NodeRole::Hat) out.push_back({n.uid, PortType::Param, row.param});
        if (row.kind == RowInfo::Kind::Body) out.push_back({n.uid, PortType::Body, {}});
        if (row.kind == RowInfo::Kind::Else) out.push_back({n.uid, PortType::Else, {}});
    }
    return out;
}

PaiForgeLayer::PortRef PaiForgeLayer::hitPort(CCPoint w, float radius) const {
    PortRef best;
    float bestD = radius;
    for (auto it = m_graph.nodes.rbegin(); it != m_graph.nodes.rend(); ++it) {
        for (auto const& p : portsOf(*it)) {
            auto pos = portPos(*it, p.type, p.param);
            float d = std::hypot(pos.x - w.x, pos.y - w.y);
            if (d < bestD) {
                bestD = d;
                best = p;
            }
        }
    }
    return best;
}

int PaiForgeLayer::hitNode(CCPoint w) const {
    int best = 0;
    int bestZ = -1;
    for (auto const& n : m_graph.nodes) {
        auto sz = nodeSize(n);
        if (w.x >= n.x && w.x <= n.x + sz.w && w.y <= n.y && w.y >= n.y - sz.h) {
            auto it = m_nodeZ.find(n.uid);
            int z = it == m_nodeZ.end() ? 0 : it->second;
            if (z >= bestZ) { bestZ = z; best = n.uid; }
        }
    }
    return best;
}

void PaiForgeLayer::redrawWires(bool updatePorts) {
    m_wires->clear();
    float lineW = std::clamp(1.4f / std::sqrt(m_zoom), 0.9f, 2.4f);
    ccColor4F outlineCol{0.03f, 0.05f, 0.10f, 0.82f};
    for (auto const& n : m_graph.nodes) {
        auto drawStmt = [&](int child, PortType from) {
            auto const* c = m_graph.find(child);
            if (!c) return;
            auto a = portPos(n, from, {});
            auto b = portPos(*c, PortType::In, {});
            auto col = col4(groupColor(child), 0.96f);
            if (from == PortType::Next) {
                float dy = std::max(18.f, std::fabs(a.y - b.y) * 0.45f);
                drawBezierRibbon(m_wires, a, {a.x, a.y - dy}, {b.x, b.y + dy}, b, lineW * 1.3f + 1.0f, outlineCol);
                drawBezierRibbon(m_wires, a, {a.x, a.y - dy}, {b.x, b.y + dy}, b, lineW * 1.3f, col);
            } else {
                float dx = std::max(24.f, std::fabs(b.x - a.x) * 0.4f);
                drawBezierRibbon(m_wires, a, {a.x + dx, a.y}, {b.x, b.y + 30.f}, b, lineW * 1.3f + 1.0f, outlineCol);
                drawBezierRibbon(m_wires, a, {a.x + dx, a.y}, {b.x, b.y + 30.f}, b, lineW * 1.3f, col);
            }
        };
        if (n.next) drawStmt(n.next, PortType::Next);
        if (n.body) drawStmt(n.body, PortType::Body);
        if (n.elseBody) drawStmt(n.elseBody, PortType::Else);
        for (auto const& [param, src] : n.links) {
            auto const* s = m_graph.find(src);
            if (!s) continue;
            auto a = portPos(*s, PortType::Out, {});
            auto b = portPos(n, PortType::Param, param);
            float dx = std::max(26.f, std::fabs(b.x - a.x) * 0.5f);
            auto base = s->role == NodeRole::Setting ? ccColor3B{255, 196, 72} : mix(groupColor(n.uid), {255, 255, 255}, 0.35f);
            drawBezierRibbon(m_wires, a, {a.x + dx, a.y}, {b.x - dx, b.y}, b, lineW + 0.9f, outlineCol);
            drawBezierRibbon(m_wires, a, {a.x + dx, a.y}, {b.x - dx, b.y}, b, lineW, col4(base, 0.96f));
        }
    }
    if (updatePorts) redrawPorts();
}

void PaiForgeLayer::redrawPorts() {
    if (!m_portsLayer) return;
    m_portsLayer->removeAllChildren();
    if (m_zoom < 0.32f) return;
    for (auto const& n : m_graph.nodes) {
        auto const* def = findBlockDef(n.kind);
        for (auto const& p : portsOf(n)) {
            auto pos = portPos(n, p.type, p.param);
            bool connected = false;
            CircleBaseColor baseColor = CircleBaseColor::Gray;
            char const* innerFrame = nullptr;
            switch (p.type) {
                case PortType::In:
                    connected = m_graph.parentOf(n.uid).uid != 0;
                    baseColor = connected ? circleColorForRgb(groupColor(n.uid)) : CircleBaseColor::Gray;
                    break;
                case PortType::Next:
                    connected = n.next != 0;
                    baseColor = connected ? circleColorForRgb(groupColor(n.uid)) : CircleBaseColor::Gray;
                    break;
                case PortType::Body:
                    connected = n.body != 0;
                    baseColor = connected ? CircleBaseColor::Green : CircleBaseColor::DarkAqua;
                    innerFrame = "edit_rightBtn_001.png";
                    break;
                case PortType::Else:
                    connected = n.elseBody != 0;
                    baseColor = connected ? CircleBaseColor::Red : CircleBaseColor::DarkPurple;
                    innerFrame = "edit_rightBtn_001.png";
                    break;
                case PortType::Out:
                    connected = !m_graph.consumersOf(n.uid).empty();
                    baseColor = (n.role == NodeRole::Setting)
                        ? (connected ? CircleBaseColor::Pink : CircleBaseColor::DarkPurple)
                        : (connected ? CircleBaseColor::Cyan : CircleBaseColor::DarkAqua);
                    break;
                case PortType::Param: {
                    connected = n.links.count(p.param) > 0;
                    ValueKind kind = ValueKind::Any;
                    if (def) {
                        for (auto const& ps : def->params) {
                            if (ps.name == p.param) { kind = ps.kind; break; }
                        }
                    }
                    baseColor = circleColorForValueKind(kind, connected);
                    break;
                }
                default: break;
            }
            if (auto* spr = makePortCircle(baseColor, connected ? 8.4f : 7.0f, innerFrame, connected ? 255 : 225)) {
                spr->setPosition(pos);
                m_portsLayer->addChild(spr, 1);
            }
        }
    }
}

void PaiForgeLayer::redrawOverlay() {
    m_overlay->clear();
    if (m_highlightLayer) m_highlightLayer->removeAllChildren();
    float pulse = 0.55f + 0.45f * std::sin(static_cast<float>(m_time) * 6.f);
    auto addHighlight = [&](GNode const& n, ccColor3B c, GLubyte opacity, float pad = 2.f) {
        if (!m_highlightLayer) return;
        auto sz = nodeSize(n);
        auto* frame = makeGdFrame("GJ_square07.png", {sz.w + pad * 2.f, sz.h + pad * 2.f}, c, opacity, 0.36f);
        frame->setPosition({n.x - pad, n.y - sz.h - pad});
        m_highlightLayer->addChild(frame, 0);
    };
    for (auto const& n : m_graph.nodes) {
        if (!m_errorBlockId.empty() && n.blockId == m_errorBlockId) addHighlight(n, {255, 70, 70}, 240, 2.5f);
        if (!m_liveBlockId.empty() && n.blockId == m_liveBlockId) {
            addHighlight(n, {255, 230, 80}, static_cast<GLubyte>(std::round(pulse * 255.f)), 2.f);
        }
    }
    if (auto const* sel = m_graph.find(m_selected)) addHighlight(*sel, {255, 255, 255}, 245, 2.f);

    if (m_drag == Drag::Wire && m_wireFrom.valid()) {
        if (auto const* n = m_graph.find(m_wireFrom.uid)) {
            auto a = portPos(*n, m_wireFrom.type, m_wireFrom.param);
            auto b = m_wireEnd;
            bool reverse = m_wireFrom.type == PortType::In || m_wireFrom.type == PortType::Param;
            if (reverse) std::swap(a, b);
            float dx = std::max(26.f, std::fabs(b.x - a.x) * 0.45f);
            bool valueWire = m_wireFrom.type == PortType::Out || m_wireFrom.type == PortType::Param;
            ccColor4F c = valueWire ? ccColor4F{0.55f, 0.9f, 1.f, 0.95f} : ccColor4F{1.f, 1.f, 1.f, 0.95f};
            ccColor4F outline{0.03f, 0.05f, 0.10f, 0.85f};
            if (valueWire) {
                drawBezierRibbon(m_overlay, a, {a.x + dx, a.y}, {b.x - dx, b.y}, b, 2.4f, outline);
                drawBezierRibbon(m_overlay, a, {a.x + dx, a.y}, {b.x - dx, b.y}, b, 1.4f, c);
            } else {
                drawBezierRibbon(m_overlay, a, {a.x, a.y - 30.f}, {b.x, b.y + 30.f}, b, 2.5f, outline);
                drawBezierRibbon(m_overlay, a, {a.x, a.y - 30.f}, {b.x, b.y + 30.f}, b, 1.5f, c);
            }
            if (m_highlightLayer) {
                if (auto* endDot = makePortCircle(valueWire ? CircleBaseColor::Cyan : CircleBaseColor::Green, 8.2f, nullptr, 245)) {
                    endDot->setPosition(m_wireEnd);
                    m_highlightLayer->addChild(endDot, 2);
                }
            }
            // highlight a compatible target under the finger
            auto target = hitPort(m_wireEnd, 10.f / m_zoom);
            if (target.valid() && target.uid != m_wireFrom.uid) {
                if (auto const* tn = m_graph.find(target.uid); tn && m_highlightLayer) {
                    if (auto* snapRing = makeGdIcon("GJ_select_001.png", 14.f, {100, 255, 130}, 235)) {
                        snapRing->setPosition(portPos(*tn, target.type, target.param));
                        m_highlightLayer->addChild(snapRing, 3);
                    }
                }
            }
        }
    }
    if (m_pendingLink) {
        if (auto const* n = m_graph.find(m_pendingLink->uid)) {
            auto a = portPos(*n, m_pendingLink->type, m_pendingLink->param);
            float dx = std::max(20.f, std::fabs(m_pendingPos.x - a.x) * 0.45f);
            drawBezierRibbon(m_overlay, a, {a.x + dx, a.y}, {m_pendingPos.x - dx, m_pendingPos.y}, m_pendingPos, 1.1f, {0.4f, 1.f, 0.6f, 0.65f});
        }
        if (m_highlightLayer) {
            if (auto* dot = makePortCircle(CircleBaseColor::Green, 8.f + 2.5f * pulse, nullptr, 235)) {
                dot->setPosition(m_pendingPos);
                m_highlightLayer->addChild(dot, 2);
            }
        }
    }
}

// ─────────────────────────────── tooltip ───────────────────────────────

void PaiForgeLayer::showTooltip(std::string const& title, std::string const& body, CCPoint at) {
    hideTooltip();
    auto win = CCDirector::get()->getWinSize();
    float w = 190.f;
    auto* text = paimon::ui::makeText(body.c_str(), w - 14.f, 0.36f, paimon::ui::palette::muted);
    float th = text->getScaledContentSize().height;
    float h = th + 28.f;
    auto* root = CCNode::create();
    auto* bg = makeGdFrame("GJ_square05.png", {w, h}, {235, 240, 255}, 250, 0.42f);
    root->addChild(bg, 0);
    auto* border = makeGdFrame("GJ_square07.png", {w, h}, paimon::ui::palette::gold, 210, 0.42f);
    root->addChild(border, 1);
    if (auto* div = paimon::ui::makeDivider(w - 14.f, paimon::ui::palette::gold, 150)) {
        div->setPosition({w * 0.5f, h - 19.f});
        root->addChild(div, 2);
    }
    auto* t = paimon::ui::makeLabel(title.c_str(), w - 14.f, 0.32f, paimon::ui::palette::gold);
    t->setAnchorPoint({0.f, 0.5f});
    t->setPosition({7.f, h - 11.f});
    root->addChild(t, 3);
    text->setAnchorPoint({0.f, 1.f});
    text->setPosition({7.f, h - 22.f});
    root->addChild(text, 3);
    float x = std::clamp(at.x + 14.f, 4.f, win.width - w - 4.f);
    float y = std::clamp(at.y + 10.f, 4.f, win.height - h - 4.f);
    root->setPosition({x, y});
    root->setScale(0.9f);
    root->runAction(CCEaseBackOut::create(CCScaleTo::create(0.12f, 1.f)));
    addChild(root, 100);
    m_tooltip = root;
}

void PaiForgeLayer::hideTooltip() {
    if (m_tooltip) {
        m_tooltip->removeFromParent();
        m_tooltip = nullptr;
    }
}

// ─────────────────────────────── touches ───────────────────────────────

bool PaiForgeLayer::ccTouchBegan(CCTouch* touch, CCEvent*) {
    auto p = touch->getLocation();
    hideTooltip();

    if (m_drag != Drag::None) {
        // Second finger on the canvas: pinch zoom.
        if (m_secondTouchId < 0 && canvasViewRect().containsPoint(p) && (m_drag == Drag::Pan || m_drag == Drag::MoveNode)) {
            m_secondTouchId = touch->getID();
            m_secondTouchPos = p;
            m_pinchStartDist = std::max(10.f, std::hypot(p.x - m_touchLast.x, p.y - m_touchLast.y));
            m_pinchStartZoom = m_zoom;
            m_drag = Drag::Pinch;
            return true;
        }
        return false;
    }

    m_touchId = touch->getID();
    m_touchStart = p;
    m_touchLast = p;
    m_touchStartTime = m_time;
    m_touchMoved = false;
    m_longPressFired = false;
    m_moveUndoPushed = false;
    m_pressedPalette = -1;

    if (canvasViewRect().containsPoint(p)) {
        auto w = toWorld(p);
        auto port = hitPort(w, std::clamp(9.f / m_zoom, 6.f, 18.f));
        if (port.valid()) {
            PortRef from = port;
            auto* n = m_graph.find(port.uid);
            switch (port.type) {
                case PortType::Next:
                case PortType::Body:
                case PortType::Else: {
                    int& slot = port.type == PortType::Next ? n->next : (port.type == PortType::Body ? n->body : n->elseBody);
                    if (slot) { pushUndo(); n = m_graph.find(port.uid); (port.type == PortType::Next ? n->next : (port.type == PortType::Body ? n->body : n->elseBody)) = 0; markChanged(); }
                    (void)slot;
                    break;
                }
                case PortType::In: {
                    auto parent = m_graph.parentOf(port.uid);
                    if (parent.uid) {
                        pushUndo();
                        m_graph.detachStmt(port.uid);
                        from = {parent.uid, parent.slot == Slot::Next ? PortType::Next : (parent.slot == Slot::Body ? PortType::Body : PortType::Else), {}};
                        markChanged();
                    }
                    break;
                }
                case PortType::Param: {
                    if (auto it = n->links.find(port.param); it != n->links.end()) {
                        int src = it->second;
                        pushUndo();
                        m_graph.disconnectValue(port.uid, port.param);
                        from = {src, PortType::Out, {}};
                        markChanged();
                    }
                    break;
                }
                default: break;
            }
            m_wireFrom = from;
            m_wireEnd = w;
            m_drag = Drag::Wire;
            m_pendingLink.reset();
            redrawOverlay();
            return true;
        }
        int uid = hitNode(w);
        if (uid) {
            m_dragNode = uid;
            m_drag = Drag::MoveNode;
            if (m_selected != uid) select(uid);
            // bring to front (visual only: graph order decides script order and colors)
            if (auto v = m_views.find(uid); v != m_views.end() && v->second.root) {
                v->second.root->setZOrder(++m_zCounter);
                m_nodeZ[uid] = m_zCounter;
            }
            return true;
        }
        m_drag = Drag::Pan;
        return true;
    }

    if (m_paletteRect.containsPoint(p) && p.y < m_paletteListTop) {
        m_pressedPalette = hitPalette(p);
        m_drag = Drag::PaletteScroll;
        return true;
    }
    return false;
}

void PaiForgeLayer::ccTouchMoved(CCTouch* touch, CCEvent*) {
    auto p = touch->getLocation();
    if (m_drag == Drag::Pinch) {
        if (touch->getID() == m_secondTouchId) m_secondTouchPos = p;
        else m_touchLast = p;
        float d = std::max(10.f, std::hypot(m_secondTouchPos.x - m_touchLast.x, m_secondTouchPos.y - m_touchLast.y));
        CCPoint mid{(m_secondTouchPos.x + m_touchLast.x) * 0.5f, (m_secondTouchPos.y + m_touchLast.y) * 0.5f};
        auto before = toWorld(mid);
        auto view = canvasViewRect();
        m_zoom = std::clamp(m_pinchStartZoom * d / m_pinchStartDist, kMinZoom, kMaxZoom);
        m_pan = mid - CCPoint{view.getMidX(), view.getMidY()} - before * m_zoom;
        applyView();
        return;
    }
    if (touch->getID() != m_touchId) return;
    CCPoint delta = p - m_touchLast;
    m_touchLast = p;
    if (!m_touchMoved && std::hypot(p.x - m_touchStart.x, p.y - m_touchStart.y) > 4.f) {
        m_touchMoved = true;
        hideTooltip();
    }
    if (!m_touchMoved) return;

    switch (m_drag) {
        case Drag::Pan:
            m_pan = m_pan + delta;
            applyView();
            break;
        case Drag::MoveNode: {
            auto* n = m_graph.find(m_dragNode);
            if (!n) break;
            if (!m_moveUndoPushed) {
                pushUndo();
                m_moveUndoPushed = true;
                n = m_graph.find(m_dragNode);
            }
            n->x += delta.x / m_zoom;
            n->y += delta.y / m_zoom;
            if (auto v = m_views.find(m_dragNode); v != m_views.end() && v->second.root) {
                v->second.root->setPosition({n->x, n->y - nodeSize(*n).h});
            }
            if (m_portsLayer) m_portsLayer->setVisible(false);
            redrawWires(false);
            redrawOverlay();
            break;
        }
        case Drag::Wire:
            m_wireEnd = toWorld(p);
            redrawOverlay();
            break;
        case Drag::PaletteScroll: {
            bool towardCanvas = p.x > m_paletteRect.getMaxX() - 6.f &&
                m_pressedPalette >= 0 &&
                m_pressedPalette < static_cast<int>(m_paletteItems.size());
            if (towardCanvas) {
                m_drag = Drag::PaletteDrag;
                auto const& item = m_paletteItems[static_cast<size_t>(m_pressedPalette)];
                m_ghost = CCNode::create();
                auto* bg = makeGdFrame("GJ_button_04.png", {116.f, 17.f}, item.color, 240, 0.30f);
                bg->setPosition({-58.f, -8.5f});
                m_ghost->addChild(bg, 0);
                auto* border = makeGdFrame("GJ_square07.png", {116.f, 17.f}, {255, 255, 255}, 200, 0.30f);
                border->setPosition({-58.f, -8.5f});
                m_ghost->addChild(border, 1);
                char const* ghostIcon = item.def ? shapeIconFrame(item.def->shape) : specialIconFrame(item.special);
                auto ghostKind = item.def ? std::string_view(item.def->kind) : specialIconKind(item.special);
                if (auto* ic = makeKindIcon(ghostKind, ghostIcon, 9.f, {255, 255, 255}, 245)) {
                    ic->setPosition({-48.f, 0.f});
                    m_ghost->addChild(ic, 2);
                }
                auto* lbl = paimon::ui::makeLabel(item.label.c_str(), 94.f, 0.25f, paimon::ui::palette::text);
                lbl->setAnchorPoint({0.f, 0.5f});
                lbl->setPosition({-40.f, 0.f});
                m_ghost->addChild(lbl, 2);
                m_ghost->setPosition(p);
                addChild(m_ghost, 90);
            } else {
                m_paletteScroll += delta.y;
                float maxScroll = std::max(0.f, static_cast<float>(m_paletteItems.size()) * kPaletteItemH - (m_paletteListTop - m_paletteRect.getMinY()) + 8.f);
                m_paletteScroll = std::clamp(m_paletteScroll, 0.f, maxScroll);
                m_paletteContent->setPositionY(m_paletteListTop + m_paletteScroll);
            }
            break;
        }
        case Drag::PaletteDrag:
            if (m_ghost) m_ghost->setPosition(p);
            break;
        default: break;
    }
}

void PaiForgeLayer::ccTouchEnded(CCTouch* touch, CCEvent*) {
    auto p = touch->getLocation();
    if (m_drag == Drag::Pinch) {
        if (touch->getID() == m_secondTouchId) {
            m_secondTouchId = -1;
            m_drag = Drag::Pan;
            m_touchMoved = true;
        } else {
            m_secondTouchId = -1;
            m_drag = Drag::None;
            m_touchId = -1;
        }
        return;
    }
    if (touch->getID() != m_touchId) return;
    Drag drag = m_drag;
    m_drag = Drag::None;
    m_touchId = -1;

    switch (drag) {
        case Drag::Wire: {
            PortRef from = m_wireFrom;
            m_wireFrom = {};
            if (!finishWire(from, toWorld(p))) redrawOverlay();
            break;
        }
        case Drag::MoveNode: {
            if (m_touchMoved) {
                if (auto* n = m_graph.find(m_dragNode)) {
                    if (m_snap) {
                        n->x = std::round(n->x / kGrid) * kGrid;
                        n->y = std::round(n->y / kGrid) * kGrid;
                        if (auto v = m_views.find(m_dragNode); v != m_views.end() && v->second.root) {
                            v->second.root->setPosition({n->x, n->y - nodeSize(*n).h});
                        }
                    }
                }
                m_dirty = true;
                if (m_portsLayer) m_portsLayer->setVisible(true);
                redrawWires();
                redrawOverlay();
            } else if (!m_longPressFired) {
                if (m_portsLayer) m_portsLayer->setVisible(true);
                if (m_lastTapUid == m_dragNode && m_time - m_lastTapTime < 0.35) {
                    m_lastTapUid = 0;
                    toggleCollapseSelected();
                } else {
                    m_lastTapUid = m_dragNode;
                    m_lastTapTime = m_time;
                    if (m_pendingLink) m_pendingLink.reset();
                }
            }
            break;
        }
        case Drag::Pan:
            if (!m_touchMoved) {
                if (m_pendingLink) {
                    m_pendingLink.reset();
                    m_needsPalette = true;
                    showStatus(m_es ? "Conexion cancelada." : "Connection cancelled.");
                }
                if (m_selected) select(0);
            }
            break;
        case Drag::PaletteScroll:
            if (!m_touchMoved && !m_longPressFired && m_pressedPalette >= 0 && m_pressedPalette < static_cast<int>(m_paletteItems.size())) {
                auto item = m_paletteItems[static_cast<size_t>(m_pressedPalette)];
                CCPoint world;
                if (m_pendingLink) {
                    world = m_pendingPos;
                } else {
                    auto view = canvasViewRect();
                    auto c = toWorld({view.getMidX(), view.getMidY() + 20.f});
                    float off = static_cast<float>(m_spawnCascade++ % 6) * 14.f;
                    world = CCPoint(c.x + off, c.y - off);
                }
                addFromPalette(item, world, true);
            }
            break;
        case Drag::PaletteDrag:
            if (m_ghost) {
                m_ghost->removeFromParent();
                m_ghost = nullptr;
            }
            if (canvasViewRect().containsPoint(p) && m_pressedPalette >= 0 && m_pressedPalette < static_cast<int>(m_paletteItems.size())) {
                auto item = m_paletteItems[static_cast<size_t>(m_pressedPalette)];
                int uid = addFromPalette(item, toWorld(p), false);
                // Dropped on top of a free port? Connect right away.
                if (auto const* n = m_graph.find(uid)) {
                    auto w = toWorld(p);
                    for (auto const& port : portsOf(*n)) {
                        auto pos = portPos(*n, port.type, port.param);
                        auto other = hitPort(pos, 14.f / m_zoom);
                        if (other.valid() && other.uid != uid) {
                            std::string err;
                            if (connectPorts(port, other, &err)) break;
                        }
                    }
                    (void)w;
                }
            }
            break;
        default: break;
    }
    m_pressedPalette = -1;
    m_dragNode = 0;
}

void PaiForgeLayer::ccTouchCancelled(CCTouch* touch, CCEvent* event) {
    ccTouchEnded(touch, event);
}

// ─────────────────────────────── wiring ───────────────────────────────

bool PaiForgeLayer::connectPorts(PortRef const& a, PortRef const& b, std::string* err) {
    auto isSlot = [](PortType t) { return t == PortType::Next || t == PortType::Body || t == PortType::Else; };
    auto slotFor = [](PortType t) { return t == PortType::Next ? Slot::Next : (t == PortType::Body ? Slot::Body : Slot::Else); };
    PortRef from = a;
    PortRef to = b;
    if ((to.type == PortType::Out && from.type == PortType::Param) || (isSlot(to.type) && from.type == PortType::In)) std::swap(from, to);

    if (isSlot(from.type) && to.type == PortType::In) {
        Graph probe = m_graph;
        if (!probe.connectStmt(from.uid, slotFor(from.type), to.uid, err, m_es)) return false;
        pushUndo();
        m_graph = std::move(probe);
        markChanged();
        return true;
    }
    if (from.type == PortType::Out && to.type == PortType::Param) {
        Graph probe = m_graph;
        if (!probe.connectValue(from.uid, to.uid, to.param, err, m_es)) return false;
        pushUndo();
        m_graph = std::move(probe);
        markChanged();
        return true;
    }
    if (err) *err = m_es ? "Esos puntos no encajan (acciones con acciones, valores con parametros)."
                         : "Those ports do not match (actions to actions, values to parameters).";
    return false;
}

bool PaiForgeLayer::finishWire(PortRef const& from, CCPoint world) {
    if (!from.valid()) return false;
    PortRef target = hitPort(world, std::clamp(12.f / m_zoom, 8.f, 22.f));
    if (target.valid() && target.uid == from.uid) target = {};
    if (!target.valid()) {
        int uid = hitNode(world);
        if (uid && uid != from.uid) {
            auto const* n = m_graph.find(uid);
            switch (from.type) {
                case PortType::Next:
                case PortType::Body:
                case PortType::Else:
                    if (n->role == NodeRole::Stmt) target = {uid, PortType::In, {}};
                    break;
                case PortType::In:
                    if (n->role == NodeRole::Stmt || n->role == NodeRole::Hat) target = {uid, PortType::Next, {}};
                    break;
                case PortType::Out: {
                    auto rows = nodeRows(*n);
                    float header = headerOf(*n);
                    int idx = static_cast<int>((n->y - header - world.y) / Layout::kRow);
                    if (idx >= 0 && idx < static_cast<int>(rows.size()) && rows[static_cast<size_t>(idx)].kind == RowInfo::Kind::Param) {
                        target = {uid, PortType::Param, rows[static_cast<size_t>(idx)].param};
                    } else {
                        for (auto const& r : rows) {
                            if (r.kind == RowInfo::Kind::Param && !n->links.count(r.param)) { target = {uid, PortType::Param, r.param}; break; }
                        }
                    }
                    if (n->role == NodeRole::Hat) target = {};
                    break;
                }
                case PortType::Param:
                    if (n->role == NodeRole::Expr || n->role == NodeRole::Setting) target = {uid, PortType::Out, {}};
                    break;
                default: break;
            }
        }
    }
    if (target.valid()) {
        std::string err;
        if (connectPorts(from, target, &err)) {
            showStatus(m_es ? "Conectado." : "Connected.", paimon::ui::palette::success, 1.5f);
            return true;
        }
        showStatus(err, paimon::ui::palette::danger);
        return false;
    }
    // Dropped on empty canvas: the next palette tap creates a block here and connects it.
    m_pendingLink = from;
    m_pendingPos = world;
    m_query.clear();
    if (m_search) m_search->setString("");
    m_needsPalette = true;
    bool wantsValue = from.type == PortType::Param;
    bool wantsAction = from.type == PortType::Next || from.type == PortType::Body || from.type == PortType::Else;
    showStatus(wantsValue ? (m_es ? "Elige un VALOR en la paleta para conectarlo a este parametro (toca el lienzo para cancelar)."
                                  : "Pick a VALUE in the palette to wire into this parameter (tap the canvas to cancel).")
               : wantsAction ? (m_es ? "Elige una ACCION en la paleta para unirla aqui (toca el lienzo para cancelar)."
                                     : "Pick an ACTION in the palette to join here (tap the canvas to cancel).")
                             : (m_es ? "Elige un bloque en la paleta para conectarlo." : "Pick a block in the palette to connect it."),
               paimon::ui::palette::info, 8.f);
    redrawOverlay();
    return true;
}

// ─────────────────────────────── editing ───────────────────────────────

void PaiForgeLayer::pushUndo() {
    auto snapshot = currentDocument();
    snapshot.assets.clear();
    m_undo.push_back(serializePmodJson(snapshot, false));
    if (m_undo.size() > 80) m_undo.erase(m_undo.begin());
    m_redo.clear();
    m_dirty = true;
}

void PaiForgeLayer::undo() {
    if (m_undo.empty()) {
        showStatus(m_es ? "Nada que deshacer." : "Nothing to undo.");
        return;
    }
    auto redoSnapshot = currentDocument();
    redoSnapshot.assets.clear();
    m_redo.push_back(serializePmodJson(redoSnapshot, false));
    auto parsed = parsePmodJson(m_undo.back());
    m_undo.pop_back();
    if (!parsed.ok) return;
    auto currentAssets = std::move(m_doc.assets);
    m_doc.manifest = parsed.doc.manifest;
    m_doc.assets = std::move(currentAssets);
    m_graph = graphFromDoc(parsed.doc);
    if (!m_graph.find(m_selected)) m_selected = 0;
    m_selected = 0;
    m_armedEdit.clear();
    m_needsViews = true;
    m_needsInspector = true;
    m_needsCompile = true;
    m_dirty = true;
    showStatus(m_es ? "Deshecho." : "Undone.");
}

void PaiForgeLayer::redo() {
    if (m_redo.empty()) {
        showStatus(m_es ? "Nada que rehacer." : "Nothing to redo.");
        return;
    }
    auto undoSnapshot = currentDocument();
    undoSnapshot.assets.clear();
    m_undo.push_back(serializePmodJson(undoSnapshot, false));
    auto parsed = parsePmodJson(m_redo.back());
    m_redo.pop_back();
    if (!parsed.ok) return;
    auto currentAssets = std::move(m_doc.assets);
    m_doc.manifest = parsed.doc.manifest;
    m_doc.assets = std::move(currentAssets);
    m_graph = graphFromDoc(parsed.doc);
    m_selected = 0;
    m_armedEdit.clear();
    m_needsViews = true;
    m_needsInspector = true;
    m_needsCompile = true;
    m_dirty = true;
    showStatus(m_es ? "Rehecho." : "Redone.");
}

void PaiForgeLayer::markChanged(bool views) {
    m_dirty = true;
    m_needsCompile = true;
    m_colorCacheValid = false;
    if (views) m_needsViews = true;
    m_needsInspector = true;
    redrawWires();
    redrawOverlay();
}

void PaiForgeLayer::select(int uid) {
    if (m_selected == uid) return;
    m_selected = uid;
    m_armedEdit.clear();
    m_needsInspector = true;
    redrawOverlay();
    Ref<PaiForgeLayer> self = this;
    queueInMainThread([self] { if (self->getParent()) self->rebuildCanvasTools(); });
}

int PaiForgeLayer::addFromPalette(PaletteItem const& item, CCPoint world, bool allowAutoJoin) {
    if (m_graph.blockCount() >= AstLimits::kMaxBlocks + AstLimits::kMaxLooseBlocks) {
        showStatus(m_es ? "Limite de bloques alcanzado." : "Block limit reached.", paimon::ui::palette::danger);
        return 0;
    }
    pushUndo();
    GNode n;
    if (item.def) {
        auto const& def = *item.def;
        n.role = def.shape == BlockShape::Hat ? NodeRole::Hat : (isExpressionShape(def.shape) ? NodeRole::Expr : NodeRole::Stmt);
        n.kind = def.kind;
        for (auto const& p : def.params) n.literals[p.name] = ExprNode::makeLiteral(p.defaultValue, p.kind);
        auto& recent = m_recent;
        recent.erase(std::remove(recent.begin(), recent.end(), def.kind), recent.end());
        recent.insert(recent.begin(), def.kind);
        if (recent.size() > 16) recent.resize(16);
    } else if (item.special >= 1 && item.special <= 6) {
        int count = 0;
        for (auto const& o : m_graph.nodes) if (o.role == NodeRole::Setting) ++count;
        if (count >= static_cast<int>(AstLimits::kMaxSettings)) {
            m_undo.pop_back();
            showStatus(m_es ? "Maximo de 32 ajustes." : "Max 32 settings.", paimon::ui::palette::danger);
            return 0;
        }
        n.role = NodeRole::Setting;
        n.kind = "setting";
        int idx = count + 1;
        auto exists = [&](std::string const& k) {
            for (auto const& o : m_graph.nodes) if (o.role == NodeRole::Setting && o.setting.key == k) return true;
            return false;
        };
        while (exists("ajuste_" + std::to_string(idx))) ++idx;
        auto& s = n.setting;
        s.key = "ajuste_" + std::to_string(idx);
        s.label = (m_es ? "Ajuste " : "Setting ") + std::to_string(idx);
        static char const* const kTypes[] = {"", "slider", "number", "bool", "text", "color", "choice"};
        s.type = kTypes[item.special];
        s.defaultValue = s.type == "bool" ? "false" : (s.type == "color" ? "#FF66CC" : (s.type == "text" ? (m_es ? "Hola" : "Hello") : (s.type == "choice" ? "a" : "50")));
        s.minVal = 0.0;
        s.maxVal = 100.0;
        s.step = s.type == "slider" ? 1.0 : 0.0;
        if (s.type == "choice") s.options = {"a", "b", "c"};
        n.blockId = s.key;
    } else {
        n.role = NodeRole::Note;
        n.kind = "note";
        n.text = m_es ? "Escribe aqui tu nota" : "Write your note here";
    }

    auto sz = nodeSize(n);
    n.x = std::round(world.x - sz.w * 0.5f);
    n.y = std::round(world.y + 8.f);
    if (n.x == 0.f && n.y == 0.f) n.x = 1.f;
    int uid = m_graph.add(std::move(n));
    auto* created = m_graph.find(uid);

    bool connected = false;
    if (m_pendingLink) {
        PortRef from = *m_pendingLink;
        m_pendingLink.reset();
        PortRef target;
        switch (from.type) {
            case PortType::Next: case PortType::Body: case PortType::Else:
                if (created->role == NodeRole::Stmt) target = {uid, PortType::In, {}};
                break;
            case PortType::In:
                if (created->role == NodeRole::Stmt || created->role == NodeRole::Hat) target = {uid, PortType::Next, {}};
                break;
            case PortType::Param:
                if (created->role == NodeRole::Expr || created->role == NodeRole::Setting) target = {uid, PortType::Out, {}};
                break;
            case PortType::Out:
                for (auto const& r : nodeRows(*created)) {
                    if (r.kind == RowInfo::Kind::Param) { target = {uid, PortType::Param, r.param}; break; }
                }
                break;
            default: break;
        }
        if (target.valid()) {
            std::string err;
            Graph probe = m_graph;
            bool ok = false;
            if ((from.type == PortType::Next || from.type == PortType::Body || from.type == PortType::Else) && target.type == PortType::In) {
                ok = probe.connectStmt(from.uid, from.type == PortType::Next ? Slot::Next : (from.type == PortType::Body ? Slot::Body : Slot::Else), uid, &err, m_es);
            } else if (from.type == PortType::In) {
                ok = probe.connectStmt(uid, Slot::Next, from.uid, &err, m_es);
            } else if (from.type == PortType::Param) {
                ok = probe.connectValue(uid, from.uid, from.param, &err, m_es);
                if (ok) {
                    // place the value to the left of the parameter it feeds
                    if (auto const* dst = probe.find(from.uid)) {
                        auto pos = portPos(*dst, PortType::Param, from.param);
                        if (auto* v = probe.find(uid)) {
                            v->x = std::round(pos.x - nodeSize(*v).w - 26.f);
                            v->y = std::round(pos.y + 8.f);
                        }
                    }
                }
            } else if (from.type == PortType::Out) {
                ok = probe.connectValue(from.uid, uid, target.param, &err, m_es);
            }
            if (ok) {
                m_graph = std::move(probe);
                connected = true;
            } else if (!err.empty()) {
                showStatus(err, paimon::ui::palette::danger);
            }
        }
        m_needsPalette = true;
    } else if (allowAutoJoin && m_autoJoin && created->role == NodeRole::Stmt) {
        auto const* sel = m_graph.find(m_selected);
        if (sel && (sel->role == NodeRole::Stmt || sel->role == NodeRole::Hat)) {
            int selUid = sel->uid;
            auto selSz = nodeSize(*sel);
            float selX = sel->x;
            float selY = sel->y;
            int oldNext = sel->next;
            Graph probe = m_graph;
            if (probe.connectStmt(selUid, Slot::Next, uid)) {
                m_graph = std::move(probe);
                connected = true;
                auto* c = m_graph.find(uid);
                c->x = selX;
                c->y = selY - selSz.h - 16.f;
                float shift = nodeSize(*c).h + 16.f;
                // push the rest of the chain down so nothing overlaps
                for (int cur = oldNext, guard = 0; cur && guard < 512; ++guard) {
                    auto* nn = m_graph.find(cur);
                    if (!nn) break;
                    nn->y -= shift;
                    cur = nn->next;
                }
            }
        }
    }

    m_selected = uid;
    markChanged();
    if (connected) showStatus(m_es ? "Bloque anadido y conectado." : "Block added and connected.", paimon::ui::palette::success, 1.5f);
    else if (item.def && !isExpressionShape(item.def->shape) && item.def->shape != BlockShape::Hat) {
        showStatus(m_es ? "Bloque suelto: arrastra desde el punto de abajo de otro bloque hasta su punto de arriba para unirlos."
                        : "Loose block: drag from another block's bottom dot to this block's top dot to join them.", paimon::ui::palette::info, 5.f);
    } else if (item.def && isExpressionShape(item.def->shape)) {
        showStatus(m_es ? "Valor creado: arrastra su punto derecho hasta el parametro que quieras controlar."
                        : "Value created: drag its right dot onto the parameter it should control.", paimon::ui::palette::info, 5.f);
    }
    Ref<PaiForgeLayer> self = this;
    queueInMainThread([self] { if (self->getParent()) self->rebuildCanvasTools(); });
    return uid;
}

void PaiForgeLayer::deleteSelected() {
    if (!m_graph.find(m_selected)) return;
    pushUndo();
    m_graph.remove(m_selected);
    m_selected = 0;
    markChanged();
    Ref<PaiForgeLayer> self = this;
    queueInMainThread([self] { if (self->getParent()) self->rebuildCanvasTools(); });
}

void PaiForgeLayer::duplicateSelected() {
    if (!m_graph.find(m_selected)) return;
    pushUndo();
    int uid = m_graph.duplicate(m_selected, 24.f, -24.f);
    if (uid) m_selected = uid;
    markChanged();
}

void PaiForgeLayer::toggleCollapseSelected() {
    auto* n = m_graph.find(m_selected);
    if (!n || n->role == NodeRole::Note || n->role == NodeRole::Setting) return;
    pushUndo();
    n = m_graph.find(m_selected);
    n->collapsed = !n->collapsed;
    markChanged();
    Ref<PaiForgeLayer> self = this;
    queueInMainThread([self] { if (self->getParent()) self->rebuildCanvasTools(); });
}

void PaiForgeLayer::detachSelected() {
    auto* n = m_graph.find(m_selected);
    if (!n) return;
    pushUndo();
    if (n->role == NodeRole::Stmt) {
        m_graph.detachStmt(m_selected);
        n = m_graph.find(m_selected);
        n->x += 30.f;
    } else if (n->role == NodeRole::Expr || n->role == NodeRole::Setting) {
        for (int c : m_graph.consumersOf(m_selected)) {
            if (auto* cn = m_graph.find(c)) {
                for (auto it = cn->links.begin(); it != cn->links.end();) {
                    if (it->second == m_selected) it = cn->links.erase(it);
                    else ++it;
                }
            }
        }
    }
    markChanged();
}

void PaiForgeLayer::addNoteAtCenter() {
    PaletteItem note;
    note.special = 7;
    note.label = m_es ? "Nota" : "Note";
    auto view = canvasViewRect();
    addFromPalette(note, toWorld({view.getMidX(), view.getMidY() + 30.f}), false);
}

void PaiForgeLayer::setLiteral(int uid, std::string const& param, std::string const& value, ValueKind kind) {
    auto* n = m_graph.find(uid);
    if (!n) return;
    std::string key = std::to_string(uid) + ":" + param;
    if (m_armedEdit != key) {
        pushUndo();
        m_armedEdit = key;
        n = m_graph.find(uid);
    }
    n->literals[param] = ExprNode::makeLiteral(value, kind);
    m_dirty = true;
    m_needsCompile = true;
    rebuildNodeView(uid);
    redrawWires();
    redrawOverlay();
}

void PaiForgeLayer::makeSettingFromParam(int uid, std::string const& param) {
    auto const* n = m_graph.find(uid);
    if (!n) return;
    auto const* def = findBlockDef(n->kind);
    BlockParamSpec const* spec = nullptr;
    if (def) for (auto const& p : def->params) if (p.name == param) spec = &p;
    if (!spec) return;
    int count = 0;
    for (auto const& o : m_graph.nodes) if (o.role == NodeRole::Setting) ++count;
    if (count >= static_cast<int>(AstLimits::kMaxSettings)) {
        showStatus(m_es ? "Maximo de 32 ajustes." : "Max 32 settings.", paimon::ui::palette::danger);
        return;
    }
    pushUndo();
    n = m_graph.find(uid);
    std::string current = spec->defaultValue;
    if (auto it = n->literals.find(param); it != n->literals.end()) current = it->second.literal;

    GNode s;
    s.role = NodeRole::Setting;
    s.kind = "setting";
    auto& st = s.setting;
    std::string baseKey = param;
    std::string key = baseKey;
    int suffix = 2;
    auto exists = [&](std::string const& k) {
        for (auto const& o : m_graph.nodes) if (o.role == NodeRole::Setting && o.setting.key == k) return true;
        return false;
    };
    while (exists(key)) key = baseKey + "_" + std::to_string(suffix++);
    st.key = key;
    st.label = stripRange(m_es ? spec->labelEs : spec->labelEn);
    st.defaultValue = current;
    bool boolChoice = spec->kind == ValueKind::Bool
        || (spec->kind == ValueKind::Choice && spec->choices.size() == 2
            && ((spec->choices[0] == "true" && spec->choices[1] == "false") || (spec->choices[0] == "false" && spec->choices[1] == "true")));
    if (boolChoice) {
        st.type = "bool";
    } else if (spec->kind == ValueKind::Choice) {
        st.type = "choice";
        st.options = spec->choices;
    } else if (spec->kind == ValueKind::Color) {
        st.type = "color";
    } else if (spec->kind == ValueKind::Number) {
        st.type = "slider";
        double lo = 0.0, hi = 100.0;
        if (!rangeFromLabel(spec->labelEs, lo, hi)) {
            double v = std::strtod(current.c_str(), nullptr);
            hi = std::max(1.0, std::fabs(v) * 2.0);
            lo = v < 0 ? -hi : 0.0;
        }
        st.minVal = lo;
        st.maxVal = hi;
        st.step = (hi - lo) <= 2.0 ? 0.05 : ((hi - lo) <= 20.0 ? 0.5 : 1.0);
    } else {
        st.type = "text";
    }
    st.description = m_es ? ("Controla '" + st.label + "' de " + nodeTitle(*n, true)) : ("Controls '" + st.label + "' of " + nodeTitle(*n, false));
    s.blockId = st.key;
    auto pos = portPos(*n, PortType::Param, param);
    s.x = std::round(pos.x - Layout::kSettingW - 30.f);
    s.y = std::round(pos.y + 10.f);
    int sid = m_graph.add(std::move(s));
    m_graph.connectValue(sid, uid, param);
    m_selected = sid;
    markChanged();
    showStatus(m_es ? "Ajuste creado: el usuario podra cambiar este valor desde los ajustes del mod (puedes bloquearlo)."
                    : "Setting created: users can change this value from the mod settings (you can lock it).", paimon::ui::palette::success, 5.f);
}

void PaiForgeLayer::fitView() {
    if (m_graph.nodes.empty()) {
        m_pan = CCPoint(0.f, 0.f);
        m_zoom = 1.f;
        applyView();
        return;
    }
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    for (auto const& n : m_graph.nodes) {
        auto sz = nodeSize(n);
        minX = std::min(minX, n.x);
        maxX = std::max(maxX, n.x + sz.w);
        maxY = std::max(maxY, n.y);
        minY = std::min(minY, n.y - sz.h);
    }
    float w = std::max(40.f, maxX - minX) + 40.f;
    float h = std::max(40.f, maxY - minY) + 50.f;
    auto view = canvasViewRect();
    m_zoom = std::clamp(std::min(view.size.width / w, view.size.height / h), kMinZoom, 1.3f);
    CCPoint center{(minX + maxX) * 0.5f, (minY + maxY) * 0.5f};
    m_pan = CCPoint{-center.x * m_zoom, -center.y * m_zoom - 4.f};
    applyView();
}

void PaiForgeLayer::centerOn(int uid) {
    auto const* n = m_graph.find(uid);
    if (!n) return;
    auto sz = nodeSize(*n);
    m_pan = CCPoint{-(n->x + sz.w * 0.5f) * m_zoom, -(n->y - sz.h * 0.5f) * m_zoom};
    applyView();
}

void PaiForgeLayer::autoArrange() {
    pushUndo();
    for (auto& n : m_graph.nodes) {
        if (n.role != NodeRole::Note) { n.x = 0.f; n.y = 0.f; }
    }
    autoLayout(m_graph, false);
    markChanged();
    fitView();
    showStatus(m_es ? "Bloques ordenados (puedes deshacerlo)." : "Blocks arranged (undo available).");
}

// ─────────────────────────────── input ───────────────────────────────

void PaiForgeLayer::keyDown(enumKeyCodes key, double timestamp) {
    if (isTyping()) {
        CCLayer::keyDown(key, timestamp);
        return;
    }
    auto* kb = CCKeyboardDispatcher::get();
    bool ctrl = kb && (kb->getControlKeyPressed() || kb->getCommandKeyPressed());
    bool shift = kb && kb->getShiftKeyPressed();
    switch (key) {
        case KEY_Delete:
        case KEY_Backspace: deleteSelected(); return;
        case KEY_Z: if (ctrl) { shift ? redo() : undo(); return; } break;
        case KEY_Y: if (ctrl) { redo(); return; } break;
        case KEY_D: if (ctrl) { duplicateSelected(); return; } break;
        case KEY_S: if (ctrl) { onSaveLocal(); return; } break;
        case KEY_F5: onHotTest(); return;
        case KEY_F: if (!ctrl) { fitView(); return; } break;
        case KEY_Left: m_pan.x += 40.f; applyView(); return;
        case KEY_Right: m_pan.x -= 40.f; applyView(); return;
        case KEY_Up: m_pan.y -= 40.f; applyView(); return;
        case KEY_Down: m_pan.y += 40.f; applyView(); return;
        default: break;
    }
    CCLayer::keyDown(key, timestamp);
}

bool PaiForgeLayer::scrollWheel(float y, float x) {
    auto p = geode::cocos::getMousePos();
    auto view = canvasViewRect();
    if (view.containsPoint(p)) {
        float const rawSteps = paimon::smoothscroll::SmoothScrollController::get()
            .filteredZoomSteps(y, x);
        float const steps = std::clamp(rawSteps, -2.f, 2.f);
        if (std::fabs(steps) < 0.000001f) return true;
        auto before = toWorld(p);
        float const factor = steps > 0.f
            ? std::pow(1.12f, steps)
            : std::pow(1.f / 1.12f, -steps);
        m_zoom = std::clamp(m_zoom * factor, kMinZoom, kMaxZoom);
        m_pan = p - CCPoint{view.getMidX(), view.getMidY()} - before * m_zoom;
        applyView();
        return true;
    }
    if (m_paletteRect.containsPoint(p)) {
        float maxScroll = std::max(0.f, static_cast<float>(m_paletteItems.size()) * kPaletteItemH - (m_paletteListTop - m_paletteRect.getMinY()) + 8.f);
        m_paletteScroll = std::clamp(m_paletteScroll + y * 0.6f, 0.f, maxScroll);
        m_paletteContent->setPositionY(m_paletteListTop + m_paletteScroll);
        return true;
    }
    if (m_inspectorScroll && m_inspectorScroll->getParent()) {
        auto local = m_inspectorScroll->convertToNodeSpace(p);
        CCRect r{{0.f, 0.f}, m_inspectorScroll->getContentSize()};
        if (r.containsPoint(local)) {
            m_inspectorScroll->enableScrollWheel(false);
            auto* content = m_inspectorScroll->m_contentLayer;
            float minY = std::min(0.f, m_inspectorScroll->getContentSize().height - content->getContentSize().height);
            content->setPositionY(std::clamp(content->getPositionY() + y, minY, 0.f));
            return true;
        }
    }
    return CCLayer::scrollWheel(y, x);
}

void PaiForgeLayer::update(float dt) {
    m_time += dt;
    if (m_needsViews) {
        m_needsViews = false;
        rebuildAllViews();
    }
    if (m_needsPalette) {
        m_needsPalette = false;
        rebuildPalette();
    }
    if (m_needsInspector) {
        m_needsInspector = false;
        rebuildInspector();
    }
    if (m_needsCompile) {
        m_needsCompile = false;
        compileNow();
    }

    // long press -> description tooltip
    if (m_touchId >= 0 && !m_touchMoved && !m_longPressFired && m_time - m_touchStartTime > 0.45) {
        if (m_drag == Drag::MoveNode) {
            if (auto const* n = m_graph.find(m_dragNode)) {
                m_longPressFired = true;
                std::string body;
                if (n->role == NodeRole::Setting) {
                    body = (m_es ? "Bloque de control. Conecta su punto derecho a cualquier parametro: ese valor se podra ajustar desde los ajustes del mod"
                                 : "Control block. Wire its right dot into any parameter: that value becomes adjustable from the mod settings")
                        + std::string(n->setting.userEditable ? (m_es ? " por el usuario." : " by the user.")
                                                              : (m_es ? ". Ahora esta BLOQUEADO: solo tu decides el valor." : ". It is LOCKED now: only you decide the value."));
                    if (!n->setting.description.empty()) body += "\n" + n->setting.description;
                } else if (n->role == NodeRole::Note) {
                    body = m_es ? "Nota libre. No se ejecuta; sirve para explicar tu mod." : "Free note. It never runs; use it to explain your mod.";
                } else if (auto const* def = findBlockDef(n->kind)) {
                    body = (m_es ? def->descEs : def->descEn) + "\n\n" + shapeName(def->shape, m_es);
                    if (def->capabilities) body += "\n" + std::string(m_es ? "Permisos: " : "Permissions: ") + capsText(def->capabilities);
                    if (!m_graph.groupOf(n->uid) && n->role != NodeRole::Hat) {
                        body += m_es ? "\n(Suelto: no se ejecutara hasta que lo unas a un evento)" : "\n(Loose: it will not run until joined to an event)";
                    }
                }
                showTooltip(nodeTitle(*n, m_es), body, m_touchStart);
            }
        } else if (m_drag == Drag::PaletteScroll && m_pressedPalette >= 0 && m_pressedPalette < static_cast<int>(m_paletteItems.size())) {
            m_longPressFired = true;
            auto const& item = m_paletteItems[static_cast<size_t>(m_pressedPalette)];
            std::string body = item.desc;
            if (item.def) {
                body += "\n\n" + std::string(shapeName(item.def->shape, m_es));
                if (!item.def->params.empty()) {
                    body += "\n" + std::string(m_es ? "Parametros: " : "Parameters: ");
                    for (size_t i = 0; i < item.def->params.size(); ++i) {
                        body += (i ? ", " : "") + stripRange(m_es ? item.def->params[i].labelEs : item.def->params[i].labelEn);
                    }
                }
                if (item.def->capabilities) body += "\n" + std::string(m_es ? "Permisos: " : "Permissions: ") + capsText(item.def->capabilities);
            }
            showTooltip(item.label, body, m_touchStart);
        }
    }

    // live execution highlight & console
    m_liveTimer += dt;
    if (m_liveTimer >= 0.25f) {
        m_liveTimer = 0.f;
        std::string live;
        if (auto const* mod = PaimonKernel::get().findMod(sanitizeModId(m_doc.manifest.id)); mod && mod->vm && mod->enabled) {
            live = mod->vm->stats().lastExecutedBlockId;
            if (mod->vm->isFaulted() && m_errorBlockId.empty()) m_errorBlockId = mod->vm->stats().faultBlockId;
        }
        if (live != m_liveBlockId) m_liveBlockId = live;
        if (m_consoleOpen) rebuildConsole();
    }
    if (!m_liveBlockId.empty() || !m_errorBlockId.empty() || m_pendingLink) redrawOverlay();

    if (m_statusTimer > 0.f) {
        m_statusTimer -= dt;
        if (m_statusTimer <= 0.f) {
            if (m_statusLabel) m_statusLabel->runAction(CCFadeTo::create(0.4f, 85));
            if (m_canvasStatusBg) m_canvasStatusBg->runAction(CCFadeTo::create(0.4f, 70));
        }
    }
    pollLiveCode(dt);
}

} // namespace paimon::mods
