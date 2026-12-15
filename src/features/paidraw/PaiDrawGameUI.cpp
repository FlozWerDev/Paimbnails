#include "PaiDrawUI.hpp"
#include "PaiDrawManager.hpp"
#include "PaiDrawSharedUI.hpp"

#include "../../framework/EventBus.hpp"
#include "../../utils/DynamicPopupRegistry.hpp"
#include "../../utils/FilesystemPath.hpp"
#include "../../utils/GeodeTextInputSafe.hpp"
#include "../../utils/Localization.hpp"
#include "../../utils/PaimonNotification.hpp"
#include "../achievements/services/AchievementService.hpp"
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/loader/Loader.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/utils/string.hpp>
#include <algorithm>
#include <ctime>

using namespace geode::prelude;

namespace paidraw {

namespace {

namespace ui = paimon::ui;
using paimon::loc::tx;
using namespace paidraw::ui_shared;

constexpr ccColor3B kPalette24[] = {
    {20, 22, 30},    {255, 255, 255}, {148, 163, 184}, {71, 85, 105},
    {239, 68, 68},   {249, 115, 22},  {250, 204, 21},  {132, 204, 22},
    {34, 197, 94},   {20, 184, 166},  {56, 189, 248},  {59, 130, 246},
    {99, 102, 241},  {168, 85, 247},  {236, 72, 153},  {244, 63, 94},
    {127, 29, 29},   {154, 52, 18},   {113, 63, 18},   {20, 83, 45},
    {17, 94, 89},    {30, 58, 138},   {88, 28, 135},   {254, 215, 170},
};

struct ToolEntry {
    DrawTool tool;
    char const* sprite;
    char const* labelEs;
    char const* labelEn;
};

constexpr ToolEntry kTools[] = {
    {DrawTool::Pencil,     "paim_draw_pencil.png"_spr,     "Lapiz",     "Pencil"},
    {DrawTool::Brush,      "paim_draw_brush.png"_spr,      "Pincel",    "Brush"},
    {DrawTool::Marker,     "paim_draw_marker.png"_spr,     "Marcador",  "Marker"},
    {DrawTool::Spray,      "paim_draw_spray.png"_spr,      "Spray",     "Spray"},
    {DrawTool::Eraser,     "paim_draw_eraser.png"_spr,     "Borrador",  "Eraser"},
    {DrawTool::Fill,       "paim_draw_fill.png"_spr,       "Cubeta",    "Fill"},
    {DrawTool::Line,       "paim_draw_line.png"_spr,       "Linea",     "Line"},
    {DrawTool::Rect,       "paim_draw_rect.png"_spr,       "Rect",      "Rect"},
    {DrawTool::Circle,     "paim_draw_circle.png"_spr,     "Circulo",   "Circle"},
    {DrawTool::Eyedropper, "paim_draw_eyedropper.png"_spr, "Gotero",    "Picker"},
    {DrawTool::Stamp,      "paim_draw_stamp.png"_spr,      "Sello",     "Stamp"},
};

void updateButtonLabel(CCMenuItemSpriteExtra* item, char const* text, ui::Btn skin, float innerW) {
    if (!item) return;
    float const baseScale = item->m_baseScale > 0.f ? item->m_baseScale : 0.65f;
    ui::setButtonSkin(item, skin);
    if (auto* btnSpr = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        btnSpr->setString(text);
        if (btnSpr->m_label) {
            btnSpr->m_label->limitLabelWidth(innerW, btnSpr->m_scale, 0.1f);
        }
        btnSpr->updateBGImage(ui::buttonTexture(skin));
    }
    item->updateSprite();
    item->setScale(baseScale);
    item->m_baseScale = baseScale;
}

CCNode* makeColorSwatchNode(ccColor3B c, float w, float h, float pad = 2.f) {
    auto* box = CCNode::create();
    box->setContentSize({w, h});
    box->setAnchorPoint({0.5f, 0.5f});
    auto* bd = CCLayerColor::create({0, 0, 0, 225}, w, h);
    bd->setPosition({0.f, 0.f});
    box->addChild(bd, 0);
    auto* sw = CCLayerColor::create({c.r, c.g, c.b, 255}, w - pad * 2.f, h - pad * 2.f);
    sw->setPosition({pad, pad});
    box->addChild(sw, 1);
    return box;
}

CCNode* makeSelectionFrameNode(float w, float h) {
    auto* box = CCNode::create();
    box->setContentSize({w, h});
    box->setAnchorPoint({0.5f, 0.5f});
    auto* fill = CCLayerColor::create({255, 225, 80, 255}, w, h);
    fill->setPosition({0.f, 0.f});
    box->addChild(fill, 0);
    return box;
}

class PaiDrawPalettePopup : public PaimonPopup {
public:
    static PaiDrawPalettePopup* create(PaiDrawCanvasNode* canvas, std::function<void()> onPicked) {
        auto* ret = new PaiDrawPalettePopup();
        if (ret && ret->init(canvas, std::move(onPicked))) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

protected:
    bool init(PaiDrawCanvasNode* canvas, std::function<void()> onPicked) {
        if (!PaimonPopup::init(360.f, 250.f)) return false;
        paimon::markDynamicPopup(this);
        m_canvas = canvas;
        m_onPicked = std::move(onPicked);

        this->setTitle(tx("Colores, Sellos y Fondo", "Colors, Stamps & BG"), "goldFont.fnt", 0.62f, 18.f);

        auto* menu = ui::makeZeroMenu("palette-popup-menu");
        m_mainLayer->addChild(menu, 4);

        auto* colHdr = CCLabelBMFont::create(tx("Paleta 24 Colores", "24-Color Palette"), "goldFont.fnt");
        colHdr->setScale(0.38f);
        colHdr->setPosition({180.f, 206.f});
        m_mainLayer->addChild(colHdr, 3);

        WeakRef<PaiDrawPalettePopup> selfRef = this;
        for (int i = 0; i < 24; ++i) {
            int row = i / 8;
            int col = i % 8;
            float x = 54.f + static_cast<float>(col) * 36.f;
            float y = 184.f - static_cast<float>(row) * 28.f;

            auto* swatchNode = makeColorSwatchNode(kPalette24[i], 28.f, 24.f, 2.f);
            auto c = kPalette24[i];
            auto* btn = CCMenuItemExt::createSpriteExtra(swatchNode, [selfRef, c](CCMenuItemSpriteExtra*) {
                if (auto ref = selfRef.lock()) {
                    auto* p = static_cast<PaiDrawPalettePopup*>(ref.data());
                    if (p->m_canvas) {
                        p->m_canvas->setDrawColor(c);
                        if (p->m_canvas->getTool() == DrawTool::Eraser) {
                            p->m_canvas->setTool(DrawTool::Pencil);
                        }
                    }
                    if (p->m_onPicked) p->m_onPicked();
                    p->onClose(nullptr);
                }
            });
            btn->setPosition({x, y});
            menu->addChild(btn);
        }

        // GD Stamp Selector
        auto* stampHdr = CCLabelBMFont::create(tx("Sellos GD", "GD Stamps"), "goldFont.fnt");
        stampHdr->setScale(0.38f);
        stampHdr->setPosition({180.f, 102.f});
        m_mainLayer->addChild(stampHdr, 3);

        struct StampItem { StampKind kind; char const* name; };
        constexpr StampItem kStamps[] = {
            {StampKind::Cube, "Cube"},
            {StampKind::Spike, "Spike"},
            {StampKind::Portal, "Portal"},
            {StampKind::Star, "Star"},
            {StampKind::Heart, "Heart"},
            {StampKind::Arrow, "Arrow"},
        };
        for (int i = 0; i < 6; ++i) {
            auto st = kStamps[i];
            bool active = m_canvas && m_canvas->getStampKind() == st.kind;
            auto* b = ui::makeButton(st.name, [selfRef, st]() {
                if (auto ref = selfRef.lock()) {
                    auto* p = static_cast<PaiDrawPalettePopup*>(ref.data());
                    if (p->m_canvas) {
                        p->m_canvas->setStampKind(st.kind);
                        p->m_canvas->setTool(DrawTool::Stamp);
                    }
                    if (p->m_onPicked) p->m_onPicked();
                    p->onClose(nullptr);
                }
            }, active ? ui::Btn::Cyan : ui::Btn::Gray, 52.f, 0.56f);
            b->setPosition({45.f + static_cast<float>(i) * 54.f, 80.f});
            menu->addChild(b);
        }

        // Canvas Background Presets
        auto* bgHdr = CCLabelBMFont::create(tx("Fondo del Lienzo", "Canvas Background"), "goldFont.fnt");
        bgHdr->setScale(0.38f);
        bgHdr->setPosition({180.f, 54.f});
        m_mainLayer->addChild(bgHdr, 3);

        struct BgPreset { ccColor3B color; char const* name; };
        constexpr BgPreset kBgs[] = {
            {{255, 255, 255}, "White"},
            {{245, 236, 214}, "Paper"},
            {{22, 26, 40},    "Night"},
            {{16, 46, 86},    "GD Blue"},
        };
        for (int i = 0; i < 4; ++i) {
            auto bg = kBgs[i];
            auto* b = ui::makeButton(bg.name, [selfRef, bg]() {
                if (auto ref = selfRef.lock()) {
                    auto* p = static_cast<PaiDrawPalettePopup*>(ref.data());
                    if (p->m_canvas) {
                        p->m_canvas->setBackgroundColor(bg.color);
                        DrawOp op;
                        op.kind = DrawOpKind::Background;
                        op.color = bg.color;
                        op.points = {{0.f, 0.f}};
                        PaiDrawManager::get().sendDrawOp(op);
                    }
                    p->onClose(nullptr);
                }
            }, ui::Btn::Blue, 72.f, 0.56f);
            b->setPosition({64.f + static_cast<float>(i) * 77.f, 30.f});
            menu->addChild(b);
        }

        return true;
    }

    PaiDrawCanvasNode* m_canvas = nullptr;
    std::function<void()> m_onPicked;
};

} // namespace

PaiDrawGameLayer* PaiDrawGameLayer::create() {
    auto* ret = new PaiDrawGameLayer();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CCScene* PaiDrawGameLayer::scene() {
    auto* sc = CCScene::create();
    if (auto* l = PaiDrawGameLayer::create()) sc->addChild(l);
    return sc;
}

bool PaiDrawGameLayer::init() {
    if (!CCLayer::init()) return false;
    this->setID("paidraw-game-layer"_spr);
    this->setKeypadEnabled(true);
    this->setKeyboardEnabled(true);

    buildLayout();

    WeakRef<PaiDrawGameLayer> selfRef = this;
    auto& bus = paimon::EventBus::get();

    m_roomSub = bus.subscribe<RoomUpdatedEvent>([selfRef](RoomUpdatedEvent const&) {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->scheduleRefresh();
    });
    m_chatSub = bus.subscribe<ChatUpdatedEvent>([selfRef](ChatUpdatedEvent const&) {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->scheduleRefresh();
    });
    m_roundSub = bus.subscribe<RoundUpdatedEvent>([selfRef](RoundUpdatedEvent const&) {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->scheduleRefresh();
    });
    m_resetSub = bus.subscribe<CanvasResetEvent>([selfRef](CanvasResetEvent const& ev) {
        Loader::get()->queueInMainThread([selfRef, ops = ev.ops]() {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) l->m_canvas->setOps(ops);
            }
        });
    });
    m_opsAddedSub = bus.subscribe<CanvasOpsAddedEvent>([selfRef](CanvasOpsAddedEvent const& ev) {
        Loader::get()->queueInMainThread([selfRef, ops = ev.ops]() {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) {
                    for (auto const& op : ops) l->m_canvas->applyOp(op);
                }
            }
        });
    });
    m_opsRemovedSub = bus.subscribe<CanvasOpsRemovedEvent>([selfRef](CanvasOpsRemovedEvent const& ev) {
        Loader::get()->queueInMainThread([selfRef, ids = ev.opIds]() {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) l->m_canvas->removeOpsByIds(ids);
            }
        });
    });
    m_liveSub = bus.subscribe<LiveStrokesEvent>([selfRef](LiveStrokesEvent const& ev) {
        Loader::get()->queueInMainThread([selfRef, live = ev.liveStrokes]() {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) l->m_canvas->setLiveStrokes(live);
            }
        });
    });
    m_reactSub = bus.subscribe<ReactionsEvent>([selfRef](ReactionsEvent const& ev) {
        Loader::get()->queueInMainThread([selfRef, reacts = ev.reactions]() {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) {
                    for (auto const& r : reacts) {
                        l->m_canvas->spawnReaction(r.kind, r.senderName);
                    }
                }
            }
        });
    });

    this->schedule(schedule_selector(PaiDrawGameLayer::tickLocalTimer), 0.25f);
    refreshNow();
    return true;
}

void PaiDrawGameLayer::onExit() {
    auto& bus = paimon::EventBus::get();
    bus.unsubscribe(m_roomSub);
    bus.unsubscribe(m_chatSub);
    bus.unsubscribe(m_roundSub);
    bus.unsubscribe(m_resetSub);
    bus.unsubscribe(m_opsAddedSub);
    bus.unsubscribe(m_opsRemovedSub);
    bus.unsubscribe(m_liveSub);
    bus.unsubscribe(m_reactSub);
    m_roomSub = m_chatSub = m_roundSub = m_resetSub = m_opsAddedSub = m_opsRemovedSub = m_liveSub = m_reactSub = 0;

    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_guessInput = nullptr;
    m_chainInput = nullptr;
    CCLayer::onExit();
}

void PaiDrawGameLayer::keyBackClicked() {
    onBack(nullptr);
}

bool PaiDrawGameLayer::anyTextInputFocused() const {
    auto focused = [](TextInput* inp) {
        return inp && inp->isVisible() && inp->isFocused();
    };
    return focused(m_guessInput) || focused(m_chainInput);
}

void PaiDrawGameLayer::keyDown(enumKeyCodes key, double timestamp) {
    if (anyTextInputFocused() || !localCanDraw() || !m_canvas) {
        CCLayer::keyDown(key, timestamp);
        return;
    }
    switch (key) {
        case KEY_P: m_canvas->setTool(DrawTool::Pencil); refreshToolDockState(); return;
        case KEY_B: m_canvas->setTool(DrawTool::Brush); refreshToolDockState(); return;
        case KEY_M: m_canvas->setTool(DrawTool::Marker); refreshToolDockState(); return;
        case KEY_E: m_canvas->setTool(DrawTool::Eraser); refreshToolDockState(); return;
        case KEY_G: m_canvas->setTool(DrawTool::Fill); refreshToolDockState(); return;
        case KEY_L: m_canvas->setTool(DrawTool::Line); refreshToolDockState(); return;
        case KEY_I: m_canvas->setTool(DrawTool::Eyedropper); refreshToolDockState(); return;
        case KEY_LeftBracket:
            m_canvas->setBrushSize(std::max(1.f, m_canvas->getBrushSize() - 3.f));
            refreshToolDockState();
            return;
        case KEY_RightBracket:
            m_canvas->setBrushSize(std::min(48.f, m_canvas->getBrushSize() + 3.f));
            refreshToolDockState();
            return;
        case KEY_Z:
            onUndo(nullptr);
            return;
        case KEY_Y:
            onRedo(nullptr);
            return;
        default:
            CCLayer::keyDown(key, timestamp);
    }
}

void PaiDrawGameLayer::buildLayout() {
    auto win = CCDirector::get()->getWinSize();
    ui::decorateScene(this, {14, 52, 128}, false);

    // ── Top HUD Bar ─────────────────────────────────────────────────────────
    float const topY = win.height - 19.f;
    auto* topBg = ui::makeInset({win.width - 14.f, 32.f}, 115);
    topBg->setAnchorPoint({0.5f, 0.5f});
    topBg->setPosition({win.width * 0.5f, topY});
    this->addChild(topBg, 5);

    auto* topMenu = ui::makeZeroMenu("game-top-menu");
    this->addChild(topMenu, 10);

    auto* backBtn = ui::makeBackButton([this]() { onBack(nullptr); });
    backBtn->setScale(0.75f);
    backBtn->m_baseScale = 0.75f;
    backBtn->setPosition({22.f, topY});
    topMenu->addChild(backBtn);

    m_modeRoundLabel = CCLabelBMFont::create("CLASSIC R1/4", "goldFont.fnt");
    m_modeRoundLabel->setAnchorPoint({0.f, 0.5f});
    m_modeRoundLabel->setScale(0.38f);
    m_modeRoundLabel->setPosition({44.f, topY});
    topMenu->addChild(m_modeRoundLabel);

    m_wordLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_wordLabel->setScale(0.48f);
    m_wordLabel->setPosition({win.width * 0.5f, topY});
    this->addChild(m_wordLabel, 10);

    m_timerLabel = CCLabelBMFont::create("00:00", "goldFont.fnt");
    m_timerLabel->setAnchorPoint({1.f, 0.5f});
    m_timerLabel->setScale(0.52f);
    m_timerLabel->setPosition({win.width - 66.f, topY});
    this->addChild(m_timerLabel, 10);

    auto* saveSpr = makeModSprite("paim_draw_save.png"_spr, 20.f);
    if (!saveSpr) saveSpr = makeNativeSprite("GJ_downloadBtn_001.png", 20.f);
    auto* saveBtn = CCMenuItemExt::createSpriteExtra(saveSpr, [this](CCMenuItemSpriteExtra*) { onSavePng(nullptr); });
    saveBtn->setPosition({win.width - 46.f, topY});
    topMenu->addChild(saveBtn);

    auto* infoBtn = ui::makeInfoButton(
        "PaiDraw Controls",
        tx(
            "Atajos: <cy>P</c> Lapiz, <cy>B</c> Pincel, <cy>M</c> Marcador, <cy>E</c> Borrador, "
            "<cy>G</c> Cubeta, <cy>L</c> Linea, <cy>I</c> Gotero, <cy>[ / ]</c> Tamano, <cy>Z / Y</c> Deshacer/Rehacer.",
            "Shortcuts: <cy>P</c> Pencil, <cy>B</c> Brush, <cy>M</c> Marker, <cy>E</c> Eraser, "
            "<cy>G</c> Fill, <cy>L</c> Line, <cy>I</c> Eyedropper, <cy>[ / ]</c> Size, <cy>Z / Y</c> Undo/Redo."
        ),
        0.58f
    );
    infoBtn->setPosition({win.width - 22.f, topY});
    topMenu->addChild(infoBtn);

    // ── Geometry Budget for Side Panels, Canvas & Bottom Dock ───────────────
    float const leftW = 116.f;
    float const rightW = 116.f;
    float const sideMargin = 8.f;
    float const dockH = 56.f;
    float const topBarH = 38.f;
    float const bodyTop = win.height - topBarH - 4.f;
    float const bodyBot = dockH + 6.f;
    float const bodyH = std::max(148.f, bodyTop - bodyBot);
    float const bodyCenterY = bodyBot + bodyH * 0.5f;

    float const availCanvasW = std::max(180.f, win.width - leftW - rightW - sideMargin * 4.f - 16.f);
    float const availCanvasH = std::max(128.f, bodyH - 36.f);
    float const canvasScale = std::min(availCanvasW / kCanvasWidth, availCanvasH / kCanvasHeight);
    float const scaledW = kCanvasWidth * canvasScale;
    float const scaledH = kCanvasHeight * canvasScale;
    float const canvasCenterX = win.width * 0.5f;
    float const canvasCenterY = bodyCenterY + 12.f;

    // Wood-framed native GD canvas border
    auto* canvasFrame = makeBrownPanel({scaledW + 12.f, scaledH + 12.f});
    canvasFrame->setPosition({canvasCenterX, canvasCenterY});
    this->addChild(canvasFrame, 2);

    m_canvas = PaiDrawCanvasNode::create();
    m_canvas->setScale(canvasScale);
    m_canvas->setPosition({canvasCenterX, canvasCenterY});
    this->addChild(m_canvas, 4);

    // Wire canvas callbacks
    WeakRef<PaiDrawGameLayer> selfRef = this;
    m_canvas->setCallbacks(
        [selfRef](DrawOp const& op) {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                auto st = PaiDrawManager::get().snapshot();
                DrawOp netOp = op;
                netOp.authorId = st.localAccountID;
                PaiDrawManager::get().sendDrawOp(netOp);
                l->refreshToolDockState();
            }
        },
        [selfRef](std::vector<Vec2f> const& pts, Vec2f cur) {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) {
                    PaiDrawManager::get().sendLiveStroke(
                        l->m_canvas->getTool(),
                        l->m_canvas->getDrawColor(),
                        l->m_canvas->getBrushSize(),
                        pts,
                        cur
                    );
                }
            }
        },
        [selfRef](ccColor3B picked) {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) l->m_canvas->setTool(DrawTool::Pencil);
                l->refreshToolDockState();
                PaimonNotify::show(fmt::format("RGB({}, {}, {})", picked.r, picked.g, picked.b), geode::NotificationIcon::Info);
            }
        },
        [selfRef](int) {
            if (auto ref = selfRef.lock()) {
                static_cast<PaiDrawGameLayer*>(ref.data())->rebuildFrameStrip();
            }
        }
    );

    // Compact Animation Frame Strip flush with canvas frame width
    float const frameBottom = canvasCenterY - scaledH * 0.5f - 6.f;
    float const stripY = (frameBottom + (dockH + 2.f)) * 0.5f;
    m_frameStrip = CCNode::create();
    m_frameStrip->setContentSize({scaledW + 12.f, 22.f});
    m_frameStrip->setAnchorPoint({0.5f, 0.5f});
    m_frameStrip->setPosition({canvasCenterX, stripY});
    this->addChild(m_frameStrip, 8);

    // Dynamic Phase Overlay container centered over canvas
    m_phaseOverlay = CCNode::create();
    m_phaseOverlay->setContentSize({scaledW, scaledH});
    m_phaseOverlay->setAnchorPoint({0.5f, 0.5f});
    m_phaseOverlay->setPosition({canvasCenterX, canvasCenterY});
    this->addChild(m_phaseOverlay, 12);

    // Left & Right Side Panels (keep NineSlice frames intact; children live in m_leftContent / m_rightContent)
    m_leftPanel = makeBrownPanel({leftW, bodyH});
    m_leftPanel->setPosition({sideMargin + leftW * 0.5f, bodyCenterY});
    this->addChild(m_leftPanel, 3);

    m_leftContent = CCNode::create();
    m_leftContent->setContentSize({leftW, bodyH});
    m_leftContent->setAnchorPoint({0.f, 0.f});
    m_leftContent->setPosition({0.f, 0.f});
    m_leftPanel->addChild(m_leftContent, 2);

    m_rightPanel = makeBrownPanel({rightW, bodyH});
    m_rightPanel->setPosition({win.width - sideMargin - rightW * 0.5f, bodyCenterY});
    this->addChild(m_rightPanel, 3);

    m_rightContent = CCNode::create();
    m_rightContent->setContentSize({rightW, bodyH});
    m_rightContent->setAnchorPoint({0.f, 0.f});
    m_rightContent->setPosition({0.f, 0.f});
    m_rightPanel->addChild(m_rightContent, 2);

    buildSidePanels();
    buildBottomToolbar();

    // Load initial ops if joining mid-round
    auto st = PaiDrawManager::get().snapshot();
    if (!st.canvasOps.empty()) {
        m_canvas->setOps(st.canvasOps);
    }
}

void PaiDrawGameLayer::buildSidePanels() {
    auto st = PaiDrawManager::get().snapshot();
    if (!m_leftContent || !m_rightContent) return;

    // Detach TextInputs safely BEFORE clearing only our child containers (never the NineSlice!).
    paimon::ui::detachGeodeTextInputsRecursive(m_rightContent);
    m_leftContent->removeAllChildrenWithCleanup(true);
    m_rightContent->removeAllChildrenWithCleanup(true);

    m_guessInput = nullptr;
    m_guessBtn = nullptr;
    m_scoreScroll = nullptr;
    m_chatScroll = nullptr;
    m_studioSymLabel = nullptr;
    m_studioPaletteBorders.clear();

    float const lw = m_leftContent->getContentSize().width;
    float const lh = m_leftContent->getContentSize().height;
    float const rw = m_rightContent->getContentSize().width;
    float const rh = m_rightContent->getContentSize().height;

    WeakRef<PaiDrawGameLayer> selfRef = this;

    if (st.soloStudio) {
        // ── SOLO STUDIO LEFT: Layers, Onion Skin, Animation, Export ─────────
        auto* hdr = CCLabelBMFont::create("STUDIO", "goldFont.fnt");
        hdr->setScale(0.46f);
        hdr->setPosition({lw * 0.5f, lh - 15.f});
        m_leftContent->addChild(hdr);

        auto* lMenu = ui::makeZeroMenu("studio-left-menu");
        m_leftContent->addChild(lMenu, 3);

        auto makeLayerRow = [&](int layerIdx, float y) {
            bool active = m_canvas && m_canvas->getActiveLayer() == layerIdx;
            bool vis = m_canvas ? m_canvas->getLayerVisible(layerIdx) : true;
            auto* selBtn = ui::makeButton(
                fmt::format("L{}", layerIdx + 1).c_str(),
                [selfRef, layerIdx]() {
                    Loader::get()->queueInMainThread([selfRef, layerIdx]() {
                        if (auto ref = selfRef.lock()) {
                            auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                            if (l->m_canvas) l->m_canvas->setActiveLayer(layerIdx);
                            l->rebuildScoreboardOrStudioPanel();
                        }
                    });
                },
                active ? ui::Btn::Cyan : ui::Btn::Gray, 46.f, 0.54f
            );
            selBtn->setPosition({36.f, y});
            lMenu->addChild(selBtn);

            auto* visBtn = ui::makeButton(
                vis ? "ON" : "OFF",
                [selfRef, layerIdx, vis]() {
                    Loader::get()->queueInMainThread([selfRef, layerIdx, vis]() {
                        if (auto ref = selfRef.lock()) {
                            auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                            if (l->m_canvas) l->m_canvas->setLayerVisible(layerIdx, !vis);
                            l->rebuildScoreboardOrStudioPanel();
                        }
                    });
                },
                vis ? ui::Btn::Green : ui::Btn::Red, 36.f, 0.48f
            );
            visBtn->setPosition({84.f, y});
            lMenu->addChild(visBtn);
        };
        makeLayerRow(1, lh - 40.f);
        makeLayerRow(0, lh - 68.f);

        bool onion = m_canvas && m_canvas->getOnionSkin();
        auto* onionBtn = ui::makeButton(
            onion ? "Onion: ON" : "Onion: OFF",
            [selfRef]() {
                Loader::get()->queueInMainThread([selfRef]() {
                    if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onToggleOnionSkin(nullptr);
                });
            },
            onion ? ui::Btn::Cyan : ui::Btn::Gray, 92.f, 0.52f
        );
        onionBtn->setPosition({lw * 0.5f, lh - 98.f});
        lMenu->addChild(onionBtn);

        bool playing = m_canvas && m_canvas->isPlayingAnimation();
        auto* playBtn = ui::makeButton(
            playing ? tx("Pausar", "Pause") : tx("Reproducir", "Play Anim"),
            [selfRef]() {
                Loader::get()->queueInMainThread([selfRef]() {
                    if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onToggleAnimPlay(nullptr);
                });
            },
            playing ? ui::Btn::Pink : ui::Btn::Green, 92.f, 0.52f
        );
        playBtn->setPosition({lw * 0.5f, lh - 126.f});
        lMenu->addChild(playBtn);

        m_studioSymLabel = CCLabelBMFont::create("Mirror: OFF", "bigFont.fnt");
        m_studioSymLabel->setScale(0.28f);
        m_studioSymLabel->setColor({210, 235, 255});
        m_studioSymLabel->setPosition({lw * 0.5f, lh - 148.f});
        m_leftContent->addChild(m_studioSymLabel);

        auto* exportBtn = ui::makeButton(
            tx("Exportar PNG", "Export PNG"),
            [selfRef]() {
                if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onSavePng(nullptr);
            },
            ui::Btn::Blue, 92.f, 0.52f
        );
        exportBtn->setPosition({lw * 0.5f, 24.f});
        lMenu->addChild(exportBtn);

        // ── SOLO STUDIO RIGHT: 24-Color Palette & Stamp Picker ──────────────
        auto* rHdr = CCLabelBMFont::create(tx("PALETA", "PALETTE"), "goldFont.fnt");
        rHdr->setScale(0.46f);
        rHdr->setPosition({rw * 0.5f, rh - 15.f});
        m_rightContent->addChild(rHdr);

        auto* rMenu = ui::makeZeroMenu("studio-right-menu");
        m_rightContent->addChild(rMenu, 3);

        float const colStep = 24.f;
        float const startX = (rw - 3.f * colStep) * 0.5f;
        for (int i = 0; i < 24; ++i) {
            int row = i / 4;
            int col = i % 4;
            float x = startX + static_cast<float>(col) * colStep;
            float y = rh - 42.f - static_cast<float>(row) * 22.f;

            auto* selFrame = makeSelectionFrameNode(23.f, 19.f);
            selFrame->setPosition({x, y});
            selFrame->setVisible(false);
            m_rightContent->addChild(selFrame, 2);
            m_studioPaletteBorders.push_back(selFrame);

            auto* swatchNode = makeColorSwatchNode(kPalette24[i], 20.f, 16.f, 1.5f);
            auto c = kPalette24[i];
            auto* b = CCMenuItemExt::createSpriteExtra(swatchNode, [selfRef, c](CCMenuItemSpriteExtra*) {
                if (auto ref = selfRef.lock()) {
                    auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                    if (l->m_canvas) {
                        l->m_canvas->setDrawColor(c);
                        if (l->m_canvas->getTool() == DrawTool::Eraser) l->m_canvas->setTool(DrawTool::Pencil);
                    }
                    l->refreshToolDockState();
                }
            });
            b->setPosition({x, y});
            rMenu->addChild(b);
        }

        auto* moreBtn = ui::makeButton(tx("Sellos / Fondo", "Stamps / BG"), [selfRef]() {
            if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onOpenPalettePopup(nullptr);
        }, ui::Btn::Cyan, 96.f, 0.50f);
        moreBtn->setPosition({rw * 0.5f, 24.f});
        rMenu->addChild(moreBtn);
        return;
    }

    // ── MULTIPLAYER LEFT: Scoreboard ────────────────────────────────────────
    auto* scoreHdr = CCLabelBMFont::create(tx("PUNTOS", "SCORES"), "goldFont.fnt");
    scoreHdr->setScale(0.44f);
    scoreHdr->setPosition({lw * 0.5f, lh - 14.f});
    m_leftContent->addChild(scoreHdr);

    auto* sWell = makeBrownListWell({lw - 14.f, lh - 32.f}, m_scoreScroll);
    sWell->setPosition({lw * 0.5f, (lh - 20.f) * 0.5f + 4.f});
    m_leftContent->addChild(sWell, 2);

    // ── MULTIPLAYER RIGHT: Chat / Guesses + Reactions ───────────────────────
    auto* chatHdr = CCLabelBMFont::create(tx("ADIVINA / CHAT", "GUESS / CHAT"), "goldFont.fnt");
    chatHdr->setScale(0.38f);
    chatHdr->setPosition({rw * 0.5f, rh - 14.f});
    m_rightContent->addChild(chatHdr);

    auto* cWell = makeBrownListWell({rw - 14.f, rh - 86.f}, m_chatScroll);
    cWell->setPosition({rw * 0.5f, rh * 0.5f + 16.f});
    m_rightContent->addChild(cWell, 2);

    auto* rMenu = ui::makeZeroMenu("game-right-menu");
    m_rightContent->addChild(rMenu, 4);

    // Reaction buttons row
    char const* reactSprites[3] = {"paim_draw_react_fire.png"_spr, "paim_draw_react_star.png"_spr, "paim_draw_react_laugh.png"_spr};
    char const* reactKinds[3] = {"fire", "star", "laugh"};
    for (int i = 0; i < 3; ++i) {
        auto* spr = makeModSprite(reactSprites[i], 20.f);
        if (!spr) spr = makeNativeSprite("GJ_starsIcon_001.png", 18.f);
        std::string kind = reactKinds[i];
        auto* rb = CCMenuItemExt::createSpriteExtra(spr, [kind](CCMenuItemSpriteExtra*) {
            PaiDrawManager::get().sendReaction(kind);
        });
        rb->setPosition({26.f + static_cast<float>(i) * 38.f, 44.f});
        rMenu->addChild(rb);
    }

    m_guessInput = TextInput::create((rw - 48.f) / 0.58f, tx("Tu respuesta...", "Guess..."), "bigFont.fnt");
    m_guessInput->setScale(0.58f);
    m_guessInput->setMaxCharCount(120);
    m_guessInput->setPosition({(rw - 36.f) * 0.5f + 6.f, 20.f});
    m_guessInput->setEnterCallback([selfRef](std::string const&) {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onSendGuess(nullptr);
    });
    m_rightContent->addChild(m_guessInput, 4);

    m_guessBtn = ui::makeButton(">", [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onSendGuess(nullptr);
    }, ui::Btn::Green, 28.f, 0.54f);
    m_guessBtn->setPosition({rw - 20.f, 20.f});
    rMenu->addChild(m_guessBtn);
}

void PaiDrawGameLayer::buildBottomToolbar() {
    auto win = CCDirector::get()->getWinSize();
    float const dockW = win.width - 16.f;
    float const dockH = 56.f;
    float const topRowY = 40.f;
    float const botRowY = 16.f;

    m_bottomDock = makeBrownPanel({dockW, dockH});
    m_bottomDock->setPosition({win.width * 0.5f, 30.f});
    this->addChild(m_bottomDock, 8);

    auto* menu = ui::makeZeroMenu("bottom-dock-menu");
    m_bottomDock->addChild(menu, 3);

    WeakRef<PaiDrawGameLayer> selfRef = this;

    // 11 custom tool buttons on top row of dock
    m_toolBtns.clear();
    m_toolRings.clear();
    float const toolStartX = 22.f;
    float const toolStepX = 24.f;
    for (int i = 0; i < 11; ++i) {
        auto entry = kTools[i];
        float x = toolStartX + static_cast<float>(i) * toolStepX;
        auto* spr = makeModSprite(entry.sprite, 20.f);
        if (!spr) spr = makeNativeSprite("GJ_paintBtn_001.png", 19.f);

        auto* btn = CCMenuItemExt::createSpriteExtra(spr, [selfRef, entry](CCMenuItemSpriteExtra*) {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) l->m_canvas->setTool(entry.tool);
                l->refreshToolDockState();
            }
        });
        btn->setPosition({x, topRowY});
        menu->addChild(btn);
        m_toolBtns.push_back(btn);

        auto* ring = makeNativeSprite("GJ_select_001.png", 24.f);
        if (ring) {
            ring->setPosition({x, topRowY});
            m_bottomDock->addChild(ring, 2);
        }
        m_toolRings.push_back(ring);
    }

    // Quick 10-color swatch bar + '+' aligned directly under the 11 tool columns
    m_swatchBtns.clear();
    m_swatchBorders.clear();
    for (int i = 0; i < 10; ++i) {
        float x = toolStartX + static_cast<float>(i) * toolStepX;
        ccColor3B c = kPalette24[i < 2 ? i : i + 2];

        auto* selBorder = makeSelectionFrameNode(21.f, 17.f);
        selBorder->setPosition({x, botRowY});
        selBorder->setVisible(false);
        m_bottomDock->addChild(selBorder, 2);
        m_swatchBorders.push_back(selBorder);

        auto* swatchNode = makeColorSwatchNode(c, 18.f, 14.f, 1.5f);
        auto* btn = CCMenuItemExt::createSpriteExtra(swatchNode, [selfRef, c](CCMenuItemSpriteExtra*) {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) {
                    l->m_canvas->setDrawColor(c);
                    if (l->m_canvas->getTool() == DrawTool::Eraser) l->m_canvas->setTool(DrawTool::Pencil);
                }
                l->refreshToolDockState();
            }
        });
        btn->setPosition({x, botRowY});
        menu->addChild(btn);
        m_swatchBtns.push_back(btn);
    }

    auto* morePalBtn = ui::makeButton("+", [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onOpenPalettePopup(nullptr);
    }, ui::Btn::Cyan, 20.f, 0.42f);
    morePalBtn->setPosition({toolStartX + 10.f * toolStepX, botRowY});
    menu->addChild(morePalBtn);

    // Center block: Brush sizes + Out/Fill + Opacity centered cleanly between left tools & right actions
    float const rightEdge = dockW - 20.f;
    float const midLeft = 286.f;
    float const midRight = rightEdge - 78.f;
    float const midCenter = (midLeft + midRight) * 0.5f;

    static constexpr float kSizes[4] = {3.f, 7.f, 14.f, 26.f};
    m_sizeBtns.clear();
    for (int i = 0; i < 4; ++i) {
        float x = midCenter - 36.f + static_cast<float>(i) * 24.f;
        float sz = kSizes[i];
        auto* btn = ui::makeButton(fmt::format("{}", static_cast<int>(sz)).c_str(), [selfRef, sz]() {
            if (auto ref = selfRef.lock()) {
                auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                if (l->m_canvas) l->m_canvas->setBrushSize(sz);
                l->refreshToolDockState();
            }
        }, ui::Btn::Gray, 21.f, 0.44f);
        btn->setPosition({x, topRowY});
        menu->addChild(btn);
        m_sizeBtns.push_back(btn);
    }

    m_fillModeBtn = ui::makeButton("Out", [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onToggleFilled(nullptr);
    }, ui::Btn::Gray, 40.f, 0.44f);
    m_fillModeBtn->setPosition({midCenter - 24.f, botRowY});
    menu->addChild(m_fillModeBtn);

    m_opacityBtn = ui::makeButton("100%", [selfRef]() {
        if (auto ref = selfRef.lock()) {
            auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
            if (!l->m_canvas) return;
            float cur = l->m_canvas->getBrushOpacity();
            float next = cur > 0.8f ? 0.6f : (cur > 0.45f ? 0.3f : 1.0f);
            l->m_canvas->setBrushOpacity(next);
            l->refreshToolDockState();
        }
    }, ui::Btn::Blue, 42.f, 0.44f);
    m_opacityBtn->setPosition({midCenter + 22.f, botRowY});
    menu->addChild(m_opacityBtn);

    // Modifiers & Actions on far right of dock
    auto addActionIcon = [&](char const* sprName, char const* fallback, float x, float y, std::function<void()> cb) {
        auto* spr = makeModSprite(sprName, 20.f);
        if (!spr) spr = makeNativeSprite(fallback, 19.f);
        auto* btn = CCMenuItemExt::createSpriteExtra(spr, [cb](CCMenuItemSpriteExtra*) { cb(); });
        btn->setPosition({x, y});
        menu->addChild(btn);
        return btn;
    };

    addActionIcon("paim_draw_clear.png"_spr, "GJ_trashBtn_001.png", rightEdge, topRowY, [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onClearCanvas(nullptr);
    });
    addActionIcon("paim_draw_redo.png"_spr, "GJ_redoBtn_001.png", rightEdge - 26.f, topRowY, [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onRedo(nullptr);
    });
    addActionIcon("paim_draw_undo.png"_spr, "GJ_undoBtn_001.png", rightEdge - 52.f, topRowY, [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onUndo(nullptr);
    });

    m_gridBtn = addActionIcon("paim_draw_grid.png"_spr, "GJ_editBtn_001.png", rightEdge, botRowY, [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onToggleGrid(nullptr);
    });
    m_gridRing = makeNativeSprite("GJ_select_001.png", 24.f);
    if (m_gridRing) {
        m_gridRing->setPosition({rightEdge, botRowY});
        m_gridRing->setVisible(false);
        m_bottomDock->addChild(m_gridRing, 2);
    }

    m_symBtn = addActionIcon("paim_draw_symmetry.png"_spr, "GJ_rotateBtn_001.png", rightEdge - 26.f, botRowY, [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onCycleSymmetry(nullptr);
    });
    m_symRing = makeNativeSprite("GJ_select_001.png", 24.f);
    if (m_symRing) {
        m_symRing->setPosition({rightEdge - 26.f, botRowY});
        m_symRing->setVisible(false);
        m_bottomDock->addChild(m_symRing, 2);
    }

    m_promptBtn = ui::makeButton(tx("Tema", "Theme"), [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onNewPrompt(nullptr);
    }, ui::Btn::Cyan, 46.f, 0.42f);
    m_promptBtn->setPosition({rightEdge - 66.f, botRowY});
    menu->addChild(m_promptBtn);
}

void PaiDrawGameLayer::scheduleRefresh() {
    if (m_refreshScheduled) return;
    m_refreshScheduled = true;
    this->scheduleOnce(schedule_selector(PaiDrawGameLayer::refreshTick), 0.f);
}

void PaiDrawGameLayer::refreshTick(float) {
    m_refreshScheduled = false;
    refreshNow();
}

void PaiDrawGameLayer::refreshNow() {
    if (m_leaving) return;
    auto st = PaiDrawManager::get().snapshot();

    if (!st.soloStudio && st.currentRoomId == 0) {
        m_leaving = true;
        CCDirector::get()->replaceScene(CCTransitionFade::create(0.2f, PaiDrawLobbyLayer::scene()));
        return;
    }

    if (!st.soloStudio && st.currentRound.phase == RoundPhase::Results && !m_showingResults) {
        m_showingResults = true;
        CCDirector::get()->replaceScene(CCTransitionFade::create(0.25f, PaiDrawResultsLayer::scene()));
        return;
    }

    if (!st.soloStudio && st.currentRound.phase == RoundPhase::Lobby && st.currentRoom.state == RoomState::Waiting) {
        m_leaving = true;
        CCDirector::get()->replaceScene(CCTransitionFade::create(0.2f, PaiDrawRoomLayer::scene()));
        return;
    }

    if (m_canvas) {
        bool canDraw = localCanDrawWith(st);
        m_canvas->setReadOnly(!canDraw);
        bool blindDrawer = (!st.soloStudio && st.currentRoom.config.mode == GameMode::Blind &&
                            st.currentRound.phase == RoundPhase::Drawing && canDraw);
        m_canvas->setBlindVeil(blindDrawer);
        if (!st.soloStudio && st.currentRoom.config.mode == GameMode::Animation &&
            !m_canvas->isPlayingAnimation()) {
            m_canvas->setActiveFrame(st.currentRound.activeFrame);
        }
        if (!st.soloStudio && st.currentRoom.config.mode == GameMode::Chain &&
            st.currentRound.phase == RoundPhase::ChainGuess) {
            m_canvas->setOps(st.currentRound.chain.prevOps);
        }
    }

    refreshHeaderWith(st);
    refreshPhaseOverlayWith(st);
    rebuildScoreboardOrStudioPanelWith(st);
    rebuildChatOrStudioPaletteWith(st);
    rebuildFrameStripWith(st);
    refreshToolDockStateWith(st);
}

bool PaiDrawGameLayer::localCanDraw() const {
    auto st = PaiDrawManager::get().snapshot();
    return localCanDrawWith(st);
}

bool PaiDrawGameLayer::localCanDrawWith(SessionState const& st) const {
    if (st.soloStudio) return true;
    auto const& r = st.currentRound;
    if (st.currentRoom.config.mode == GameMode::FreeDraw || st.currentRoom.config.mode == GameMode::Animation) {
        return r.phase == RoundPhase::Drawing;
    }
    if (st.currentRoom.config.mode == GameMode::Chain) {
        return r.phase == RoundPhase::ChainDraw && !r.chain.submitted;
    }
    return r.phase == RoundPhase::Drawing && r.localPlayerIsDrawer;
}

void PaiDrawGameLayer::refreshHeader() {
    auto st = PaiDrawManager::get().snapshot();
    refreshHeaderWith(st);
}

void PaiDrawGameLayer::refreshHeaderWith(SessionState const& st) {
    if (m_modeRoundLabel) {
        if (st.soloStudio) {
            m_modeRoundLabel->setString("SOLO STUDIO");
        } else {
            m_modeRoundLabel->setString(fmt::format(
                "{} R{}/{}",
                modeLabel(st.currentRoom.config.mode),
                st.currentRound.currentRound,
                st.currentRound.totalRounds
            ).c_str());
        }
    }

    if (m_wordLabel) {
        std::string txt;
        ccColor3B col{255, 255, 255};
        if (st.soloStudio) {
            txt = tx("Lienzo Libre", "Free Art Canvas");
            col = {130, 240, 255};
        } else if (st.currentRoom.config.mode == GameMode::FreeDraw || st.currentRoom.config.mode == GameMode::Animation) {
            txt = st.currentRound.prompt;
            col = {255, 225, 110};
        } else if (st.currentRoom.config.mode == GameMode::Chain) {
            txt = fmt::format(fmt::runtime(tx("Cadena {}/{}", "Chain {}/{}")), st.currentRound.chain.step + 1, std::max(1, st.currentRound.chain.totalSteps));
            col = {215, 165, 255};
        } else if (st.currentRound.phase == RoundPhase::Intermission) {
            txt = fmt::format(fmt::runtime(tx("Era: {}", "Word: {}")), st.currentRound.correctWord);
            col = {120, 255, 140};
        } else if (!st.currentRound.drawerWord.empty()) {
            txt = st.currentRound.drawerWord;
            col = {255, 225, 95};
        } else {
            txt = st.currentRound.maskedWord;
            col = {255, 255, 255};
        }
        m_wordLabel->setString(txt.c_str());
        m_wordLabel->setColor(col);
        ui::shrinkLabelToFit(m_wordLabel, 210.f);
    }

    tickLocalTimerWith(st);
}

void PaiDrawGameLayer::tickLocalTimer(float) {
    auto st = PaiDrawManager::get().snapshot();
    tickLocalTimerWith(st);
}

void PaiDrawGameLayer::tickLocalTimerWith(SessionState const& st) {
    if (!m_timerLabel) return;
    if (st.soloStudio) {
        if (m_canvas) {
            DrawTool cur = m_canvas->getTool();
            char const* tName = "Pencil";
            for (auto const& e : kTools) {
                if (e.tool == cur) {
                    tName = Localization::get().getLanguage() == Localization::Language::SPANISH ? e.labelEs : e.labelEn;
                    break;
                }
            }
            m_timerLabel->setString(fmt::format("{} {}px", tName, static_cast<int>(std::round(m_canvas->getBrushSize()))).c_str());
            m_timerLabel->setScale(0.40f);
            m_timerLabel->setColor({140, 235, 255});
        } else {
            m_timerLabel->setString("STUDIO");
            m_timerLabel->setColor({140, 235, 255});
        }
        return;
    }
    if (st.currentRound.endsAtLocalMs == 0) {
        m_timerLabel->setString("--:--");
        m_timerLabel->setScale(0.52f);
        m_timerLabel->setColor({220, 220, 230});
        return;
    }
    uint64_t now = nowMs();
    int secs = st.currentRound.endsAtLocalMs > now
        ? static_cast<int>((st.currentRound.endsAtLocalMs - now + 999) / 1000)
        : 0;
    int m = secs / 60;
    int s = secs % 60;
    m_timerLabel->setString(fmt::format("{:02d}:{:02d}", m, s).c_str());
    m_timerLabel->setScale(0.52f);
    if (secs <= 10 && secs > 0) {
        m_timerLabel->setColor({255, 95, 95});
    } else {
        m_timerLabel->setColor({255, 225, 100});
    }
}

void PaiDrawGameLayer::refreshPhaseOverlay() {
    auto st = PaiDrawManager::get().snapshot();
    refreshPhaseOverlayWith(st);
}

void PaiDrawGameLayer::refreshPhaseOverlayWith(SessionState const& st) {
    if (!m_phaseOverlay) return;
    if (st.soloStudio) {
        m_phaseOverlay->removeAllChildrenWithCleanup(true);
        return;
    }

    auto const& r = st.currentRound;
    bool unchanged =
        (r.phase == m_lastOverlayPhase) &&
        (r.chain.step == m_lastChainStep) &&
        (r.chain.revealBookIndex == m_lastRevealBook) &&
        (r.chain.revealStepIndex == m_lastRevealStep) &&
        (r.chain.submitted == m_lastChainSubmitted) &&
        (r.wordChoices.size() == m_lastWordChoiceCount);

    if (unchanged) return;

    m_lastOverlayPhase = r.phase;
    m_lastChainStep = r.chain.step;
    m_lastRevealBook = r.chain.revealBookIndex;
    m_lastRevealStep = r.chain.revealStepIndex;
    m_lastChainSubmitted = r.chain.submitted;
    m_lastWordChoiceCount = r.wordChoices.size();

    paimon::ui::detachGeodeTextInputsRecursive(m_phaseOverlay);
    m_chainInput = nullptr;
    m_phaseOverlay->removeAllChildrenWithCleanup(true);

    float const ow = m_phaseOverlay->getContentSize().width;
    float const oh = m_phaseOverlay->getContentSize().height;
    WeakRef<PaiDrawGameLayer> selfRef = this;

    // ── Word Pick ───────────────────────────────────────────────────────────
    if (r.phase == RoundPhase::WordPick) {
        auto* card = makeBrownPanel({ow * 0.86f, 118.f});
        card->setPosition({ow * 0.5f, oh * 0.5f});
        m_phaseOverlay->addChild(card);

        if (r.localPlayerIsDrawer && !r.wordChoices.empty()) {
            auto* hdr = CCLabelBMFont::create(tx("ELIGE UNA PALABRA!", "PICK A WORD!"), "goldFont.fnt");
            hdr->setScale(0.55f);
            hdr->setPosition({card->getContentSize().width * 0.5f, 94.f});
            card->addChild(hdr);

            auto* cMenu = ui::makeZeroMenu("word-pick-menu");
            card->addChild(cMenu, 3);

            float cw = card->getContentSize().width;
            float btnW = std::min(90.f, (cw - 36.f) / static_cast<float>(r.wordChoices.size()));
            float startX = cw * 0.5f - (static_cast<float>(r.wordChoices.size() - 1) * (btnW + 8.f)) * 0.5f;
            for (size_t i = 0; i < r.wordChoices.size(); ++i) {
                auto const& wc = r.wordChoices[i];
                int idx = wc.index;
                ui::Btn skin = wc.difficulty == "hard" ? ui::Btn::Pink : wc.difficulty == "medium" ? ui::Btn::Cyan : ui::Btn::Green;
                auto* btn = ui::makeButton(wc.word.c_str(), [idx]() {
                    PaiDrawManager::get().pickWord(idx);
                }, skin, btnW, 0.58f);
                btn->setPosition({startX + static_cast<float>(i) * (btnW + 8.f), 46.f});
                cMenu->addChild(btn);
            }
        } else {
            auto* hdr = CCLabelBMFont::create(
                fmt::format(fmt::runtime(tx("{} esta eligiendo palabra...", "{} is picking a word...")), r.drawingPlayerName).c_str(),
                "goldFont.fnt"
            );
            hdr->setScale(0.48f);
            hdr->setPosition({card->getContentSize().width * 0.5f, 59.f});
            ui::shrinkLabelToFit(hdr, card->getContentSize().width - 20.f);
            card->addChild(hdr);
        }
        return;
    }

    // ── Intermission ────────────────────────────────────────────────────────
    if (r.phase == RoundPhase::Intermission) {
        auto* banner = ui::makeInset({ow * 0.8f, 44.f}, 190);
        banner->setAnchorPoint({0.5f, 0.5f});
        banner->setPosition({ow * 0.5f, oh - 28.f});
        m_phaseOverlay->addChild(banner);

        auto* lbl = CCLabelBMFont::create(
            fmt::format(fmt::runtime(tx("La palabra era: {}", "The word was: {}")), r.correctWord).c_str(),
            "goldFont.fnt"
        );
        lbl->setScale(0.52f);
        lbl->setPosition({ow * 0.5f, oh - 28.f});
        ui::shrinkLabelToFit(lbl, ow * 0.74f);
        m_phaseOverlay->addChild(lbl, 2);
        return;
    }

    // ── Telephone Chain: Prompt & Guess ─────────────────────────────────────
    if (r.phase == RoundPhase::ChainPrompt || r.phase == RoundPhase::ChainGuess) {
        float boxY = r.phase == RoundPhase::ChainGuess ? 30.f : oh * 0.5f;
        auto* card = makeBrownPanel({ow * 0.88f, r.phase == RoundPhase::ChainGuess ? 52.f : 112.f});
        card->setPosition({ow * 0.5f, boxY});
        m_phaseOverlay->addChild(card);

        float cw = card->getContentSize().width;
        float ch = card->getContentSize().height;

        if (r.chain.submitted) {
            auto* waitLbl = CCLabelBMFont::create(
                fmt::format(fmt::runtime(tx("Enviado! Esperando ({}/{})...", "Submitted! Waiting ({}/{})...")), r.chain.submittedCount, r.chain.totalPlayers).c_str(),
                "goldFont.fnt"
            );
            waitLbl->setScale(0.45f);
            waitLbl->setPosition({cw * 0.5f, ch * 0.5f});
            card->addChild(waitLbl);
        } else {
            if (r.phase == RoundPhase::ChainPrompt) {
                auto* hdr = CCLabelBMFont::create(tx("ESCRIBE UNA FRASE PARA DIBUJAR!", "WRITE A PROMPT TO DRAW!"), "goldFont.fnt");
                hdr->setScale(0.44f);
                hdr->setPosition({cw * 0.5f, ch - 20.f});
                ui::shrinkLabelToFit(hdr, cw - 16.f);
                card->addChild(hdr);
            }

            m_chainInput = TextInput::create((cw - 92.f) / 0.65f, tx("Escribe aqui...", "Type here..."), "bigFont.fnt");
            m_chainInput->setScale(0.65f);
            m_chainInput->setMaxCharCount(60);
            m_chainInput->setPosition({(cw - 76.f) * 0.5f + 8.f, ch * 0.42f});
            m_chainInput->setEnterCallback([selfRef](std::string const&) {
                if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onSubmitChain(nullptr);
            });
            card->addChild(m_chainInput, 3);

            auto* cMenu = ui::makeZeroMenu("chain-submit-menu");
            card->addChild(cMenu, 4);
            auto* subBtn = ui::makeButton(tx("Enviar", "Submit"), [selfRef]() {
                if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onSubmitChain(nullptr);
            }, ui::Btn::Green, 64.f, 0.58f);
            subBtn->setPosition({cw - 40.f, ch * 0.42f});
            cMenu->addChild(subBtn);
        }
        return;
    }

    // ── Telephone Chain: Draw Banner ────────────────────────────────────────
    if (r.phase == RoundPhase::ChainDraw) {
        auto* top = ui::makeInset({ow * 0.92f, 28.f}, 185);
        top->setAnchorPoint({0.5f, 0.5f});
        top->setPosition({ow * 0.5f, oh - 18.f});
        m_phaseOverlay->addChild(top);

        auto* pLbl = CCLabelBMFont::create(
            fmt::format(fmt::runtime(tx("Dibuja: {}", "Draw: {}")), r.chain.prevText).c_str(),
            "goldFont.fnt"
        );
        pLbl->setScale(0.42f);
        pLbl->setPosition({ow * 0.5f - 36.f, oh - 18.f});
        ui::shrinkLabelToFit(pLbl, ow * 0.64f);
        m_phaseOverlay->addChild(pLbl, 2);

        auto* cMenu = ui::makeZeroMenu("chain-draw-menu");
        m_phaseOverlay->addChild(cMenu, 3);
        auto* doneBtn = ui::makeButton(
            r.chain.submitted ? tx("Listo!", "Sent!") : tx("Enviar Dibujo", "Submit Art"),
            [selfRef]() {
                if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onSubmitChain(nullptr);
            },
            r.chain.submitted ? ui::Btn::Gray : ui::Btn::Green, 78.f, 0.48f
        );
        doneBtn->setEnabled(!r.chain.submitted);
        doneBtn->setPosition({ow * 0.96f - 42.f, oh - 18.f});
        cMenu->addChild(doneBtn);
        return;
    }

    // ── Telephone Chain: Reveal Album ───────────────────────────────────────
    if (r.phase == RoundPhase::ChainReveal && !r.chain.revealBooks.empty()) {
        int bi = std::clamp(r.chain.revealBookIndex, 0, static_cast<int>(r.chain.revealBooks.size()) - 1);
        auto const& book = r.chain.revealBooks[bi];
        if (!book.entries.empty()) {
            int si = std::clamp(r.chain.revealStepIndex, 0, static_cast<int>(book.entries.size()) - 1);
            auto const& ent = book.entries[si];

            if (ent.kind == "drawing" && m_canvas) {
                m_canvas->setOps(ent.ops);
            } else if (m_canvas) {
                m_canvas->clearAll();
            }

            auto* banner = makeBrownPanel({ow * 0.90f, 64.f});
            banner->setPosition({ow * 0.5f, ent.kind == "text" ? oh * 0.55f : oh - 36.f});
            m_phaseOverlay->addChild(banner);

            float bw = banner->getContentSize().width;
            auto* who = CCLabelBMFont::create(
                fmt::format("{} ({} - #{}/{})", ent.authorName, book.ownerName, si + 1, book.entries.size()).c_str(),
                "goldFont.fnt"
            );
            who->setScale(0.34f);
            who->setPosition({bw * 0.5f, 48.f});
            banner->addChild(who);

            auto* contentLbl = CCLabelBMFont::create(
                ent.kind == "text" ? ent.text.c_str() : tx("[Dibujo en el lienzo]", "[Drawing on canvas]"),
                "bigFont.fnt"
            );
            contentLbl->setScale(0.46f);
            contentLbl->setPosition({bw * 0.5f, 22.f});
            ui::shrinkLabelToFit(contentLbl, bw - 20.f);
            banner->addChild(contentLbl);
        }

        if (st.currentRoom.hostId == st.localAccountID) {
            auto* navMenu = ui::makeZeroMenu("chain-reveal-nav");
            m_phaseOverlay->addChild(navMenu, 4);
            auto* prev = ui::makeButton("<", []() { PaiDrawManager::get().navigateChainReveal("prev"); }, ui::Btn::Blue, 36.f, 0.54f);
            auto* next = ui::makeButton(">", []() { PaiDrawManager::get().navigateChainReveal("next"); }, ui::Btn::Green, 36.f, 0.54f);
            auto* fin = ui::makeButton(tx("Fin", "Finish"), []() { PaiDrawManager::get().navigateChainReveal("finish"); }, ui::Btn::Pink, 58.f, 0.54f);
            prev->setPosition({ow * 0.5f - 54.f, 20.f});
            next->setPosition({ow * 0.5f, 20.f});
            fin->setPosition({ow * 0.5f + 56.f, 20.f});
            navMenu->addChild(prev);
            navMenu->addChild(next);
            navMenu->addChild(fin);
        }
    }
}

void PaiDrawGameLayer::rebuildScoreboardOrStudioPanel() {
    auto st = PaiDrawManager::get().snapshot();
    rebuildScoreboardOrStudioPanelWith(st);
}

void PaiDrawGameLayer::rebuildScoreboardOrStudioPanelWith(SessionState const& st) {
    if (st.soloStudio) {
        buildSidePanels();
        return;
    }
    if (!m_scoreScroll) return;

    auto* content = m_scoreScroll->m_contentLayer;
    content->removeAllChildrenWithCleanup(true);

    float w = m_scoreScroll->getContentSize().width;
    float viewH = m_scoreScroll->getContentSize().height;
    float rowH = 34.f;

    auto players = st.currentRoom.players;
    std::sort(players.begin(), players.end(), [](PlayerInfo const& a, PlayerInfo const& b) {
        return a.score > b.score;
    });

    float totalH = std::max(viewH, static_cast<float>(players.size()) * rowH);
    content->setContentSize({w, totalH});

    for (size_t i = 0; i < players.size(); ++i) {
        auto const& p = players[i];
        float y = totalH - (static_cast<float>(i) + 1.f) * rowH;

        auto* row = makeAlternatingRowBg(w, rowH, i);
        row->setPosition({0.f, y});
        content->addChild(row);

        auto* av = makePlayerAvatar(p, 20.f);
        av->setPosition({14.f, rowH * 0.5f});
        row->addChild(av);

        auto* nameLbl = CCLabelBMFont::create(p.name.c_str(), "bigFont.fnt");
        nameLbl->setAnchorPoint({0.f, 0.5f});
        nameLbl->setScale(0.30f);
        nameLbl->setPosition({27.f, 22.f});
        ui::shrinkLabelToFit(nameLbl, w - 34.f);
        if (p.accountID == st.currentRound.drawingPlayerId) nameLbl->setColor({255, 215, 90});
        else if (p.guessed) nameLbl->setColor({120, 255, 140});
        row->addChild(nameLbl);

        auto* scLbl = CCLabelBMFont::create(fmt::format("{} pts", p.score).c_str(), "goldFont.fnt");
        scLbl->setAnchorPoint({0.f, 0.5f});
        scLbl->setScale(0.30f);
        scLbl->setPosition({27.f, 9.f});
        row->addChild(scLbl);
    }
    m_scoreScroll->moveToTop();
}

void PaiDrawGameLayer::rebuildChatOrStudioPalette() {
    auto st = PaiDrawManager::get().snapshot();
    rebuildChatOrStudioPaletteWith(st);
}

void PaiDrawGameLayer::rebuildChatOrStudioPaletteWith(SessionState const& st) {
    if (st.soloStudio || !m_chatScroll) return;

    auto* content = m_chatScroll->m_contentLayer;
    content->removeAllChildrenWithCleanup(true);

    float w = m_chatScroll->getContentSize().width;
    float viewH = m_chatScroll->getContentSize().height;

    std::vector<CCLabelBMFont*> labels;
    float totalTextH = 6.f;
    for (auto const& m : st.roomChat) {
        std::string line = m.system ? m.text : fmt::format("{}: {}", m.senderName, m.text);
        auto* lbl = CCLabelBMFont::create(line.c_str(), "chatFont.fnt", w - 10.f, kCCTextAlignmentLeft);
        lbl->setScale(0.56f);
        lbl->setAnchorPoint({0.f, 0.f});
        if (m.correct) lbl->setColor({120, 255, 140});
        else if (m.nearGuess) lbl->setColor({255, 220, 90});
        else if (m.system) lbl->setColor({170, 225, 255});
        else lbl->setColor({255, 255, 255});
        totalTextH += lbl->getScaledContentSize().height + 3.f;
        labels.push_back(lbl);
    }

    float totalH = std::max(viewH, totalTextH);
    content->setContentSize({w, totalH});

    float curY = totalH - 4.f;
    for (auto* lbl : labels) {
        float h = lbl->getScaledContentSize().height;
        curY -= h;
        lbl->setPosition({5.f, curY});
        content->addChild(lbl);
        curY -= 3.f;
    }
    m_chatScroll->m_contentLayer->setPositionY(0.f);

    bool hideGuessBox = st.currentRound.localPlayerIsDrawer &&
                        (st.currentRoom.config.mode == GameMode::Classic ||
                         st.currentRoom.config.mode == GameMode::Speed ||
                         st.currentRoom.config.mode == GameMode::Blind);
    if (m_guessInput) {
        m_guessInput->setEnabled(!hideGuessBox);
        m_guessInput->setVisible(!hideGuessBox);
        if (hideGuessBox) m_guessInput->unfocus();
    }
    if (m_guessBtn) m_guessBtn->setVisible(!hideGuessBox);
}

void PaiDrawGameLayer::rebuildFrameStrip() {
    auto st = PaiDrawManager::get().snapshot();
    rebuildFrameStripWith(st);
}

void PaiDrawGameLayer::rebuildFrameStripWith(SessionState const& st) {
    if (!m_frameStrip) return;
    m_frameStrip->removeAllChildrenWithCleanup(true);

    bool showAnim = st.soloStudio || st.currentRoom.config.mode == GameMode::Animation;
    m_frameStrip->setVisible(showAnim);
    if (!showAnim || !m_canvas) return;

    float w = m_frameStrip->getContentSize().width;
    auto* bg = ui::makeInset({w, 20.f}, 110);
    bg->setAnchorPoint({0.5f, 0.5f});
    bg->setPosition({w * 0.5f, 11.f});
    m_frameStrip->addChild(bg);

    auto* menu = ui::makeZeroMenu("frame-strip-menu");
    m_frameStrip->addChild(menu, 2);

    int activeF = m_canvas->getActiveFrame();
    WeakRef<PaiDrawGameLayer> selfRef = this;
    float const leftPad = 14.f;
    float const playX = w - 16.f;
    float const framesSpan = std::max(140.f, (playX - 18.f) - leftPad);
    float const step = framesSpan / static_cast<float>(kMaxAnimFrames - 1);
    for (int f = 0; f < kMaxAnimFrames; ++f) {
        auto* btn = ui::makeButton(
            fmt::format("{}", f + 1).c_str(),
            [selfRef, f]() {
                Loader::get()->queueInMainThread([selfRef, f]() {
                    if (auto ref = selfRef.lock()) {
                        auto* l = static_cast<PaiDrawGameLayer*>(ref.data());
                        if (l->m_canvas) l->m_canvas->setActiveFrame(f);
                        if (!PaiDrawManager::get().snapshot().soloStudio) {
                            PaiDrawManager::get().setAnimationFrame(f);
                        }
                        l->rebuildFrameStrip();
                    }
                });
            },
            f == activeF ? ui::Btn::Cyan : ui::Btn::Gray,
            std::max(15.f, step - 3.f), 0.42f
        );
        btn->setPosition({leftPad + static_cast<float>(f) * step, 11.f});
        menu->addChild(btn);
    }

    auto* playBtn = ui::makeButton(
        m_canvas->isPlayingAnimation() ? "||" : ">",
        [selfRef]() {
            Loader::get()->queueInMainThread([selfRef]() {
                if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->onToggleAnimPlay(nullptr);
            });
        },
        m_canvas->isPlayingAnimation() ? ui::Btn::Pink : ui::Btn::Green,
        22.f, 0.46f
    );
    playBtn->setPosition({playX, 11.f});
    menu->addChild(playBtn);
}

void PaiDrawGameLayer::refreshToolDockState() {
    auto st = PaiDrawManager::get().snapshot();
    refreshToolDockStateWith(st);
}

void PaiDrawGameLayer::refreshToolDockStateWith(SessionState const& st) {
    if (!m_bottomDock || !m_canvas) return;
    bool canDraw = localCanDrawWith(st);
    m_bottomDock->setVisible(canDraw);
    if (!canDraw) return;

    DrawTool curTool = m_canvas->getTool();
    for (size_t i = 0; i < m_toolRings.size() && i < 11; ++i) {
        if (m_toolRings[i]) m_toolRings[i]->setVisible(kTools[i].tool == curTool);
    }

    ccColor3B curCol = m_canvas->getDrawColor();
    for (size_t i = 0; i < m_swatchBorders.size() && i < 10; ++i) {
        ccColor3B c = kPalette24[i < 2 ? i : i + 2];
        bool match = (c.r == curCol.r && c.g == curCol.g && c.b == curCol.b);
        if (m_swatchBorders[i]) m_swatchBorders[i]->setVisible(match);
    }
    for (size_t i = 0; i < m_studioPaletteBorders.size() && i < 24; ++i) {
        ccColor3B c = kPalette24[i];
        bool match = (c.r == curCol.r && c.g == curCol.g && c.b == curCol.b);
        if (m_studioPaletteBorders[i]) m_studioPaletteBorders[i]->setVisible(match);
    }

    if (m_symRing) m_symRing->setVisible(m_canvas->getSymmetry() != SymmetryMode::None);
    if (m_gridRing) m_gridRing->setVisible(m_canvas->getShowGrid());

    if (m_studioSymLabel) {
        auto sym = m_canvas->getSymmetry();
        char const* symStr = sym == SymmetryMode::MirrorX ? "Mirror: X" :
                             sym == SymmetryMode::MirrorY ? "Mirror: Y" :
                             sym == SymmetryMode::Quad ? "Mirror: 4x" : "Mirror: OFF";
        m_studioSymLabel->setString(symStr);
        m_studioSymLabel->setColor(sym == SymmetryMode::None ? ccColor3B{185, 195, 210} : ccColor3B{130, 255, 160});
    }

    static constexpr float kSizes[4] = {3.f, 7.f, 14.f, 26.f};
    float curSize = m_canvas->getBrushSize();
    for (size_t i = 0; i < m_sizeBtns.size() && i < 4; ++i) {
        bool active = std::abs(curSize - kSizes[i]) < 1.5f;
        ui::setButtonSkin(m_sizeBtns[i], active ? ui::Btn::Cyan : ui::Btn::Gray);
    }

    if (m_fillModeBtn) {
        updateButtonLabel(m_fillModeBtn, m_canvas->isFilled() ? "Fill" : "Out", m_canvas->isFilled() ? ui::Btn::Green : ui::Btn::Gray, 34.f);
    }
    if (m_opacityBtn) {
        int pct = static_cast<int>(std::round(m_canvas->getBrushOpacity() * 100.f));
        updateButtonLabel(m_opacityBtn, fmt::format("{}%", pct).c_str(), ui::Btn::Blue, 36.f);
    }
    if (m_promptBtn) {
        m_promptBtn->setVisible(!st.soloStudio && st.currentRoom.config.mode == GameMode::FreeDraw && st.currentRoom.hostId == st.localAccountID);
    }
    if (st.soloStudio) tickLocalTimerWith(st);
}

void PaiDrawGameLayer::onUndo(CCObject*) {
    if (!m_canvas || !localCanDraw()) return;
    auto st = PaiDrawManager::get().snapshot();
    m_canvas->undoLocal();
    if (!st.soloStudio) {
        PaiDrawManager::get().undoLastOp(m_canvas->getActiveFrame());
    }
}

void PaiDrawGameLayer::onRedo(CCObject*) {
    if (!m_canvas || !localCanDraw()) return;
    auto st = PaiDrawManager::get().snapshot();
    if (st.soloStudio) {
        m_canvas->redoLocal();
    }
}

void PaiDrawGameLayer::onClearCanvas(CCObject*) {
    if (!m_canvas || !localCanDraw()) return;
    auto st = PaiDrawManager::get().snapshot();
    if (st.soloStudio) {
        m_canvas->clearFrame(m_canvas->getActiveFrame());
    } else {
        m_canvas->clearAll();
        PaiDrawManager::get().clearCanvas();
    }
}

void PaiDrawGameLayer::onCycleSymmetry(CCObject*) {
    if (!m_canvas) return;
    int cur = static_cast<int>(m_canvas->getSymmetry());
    auto next = static_cast<SymmetryMode>((cur + 1) % 4);
    m_canvas->setSymmetry(next);
    char const* label = next == SymmetryMode::MirrorX ? "Mirror X" :
                        next == SymmetryMode::MirrorY ? "Mirror Y" :
                        next == SymmetryMode::Quad ? "Quad Symmetry" : "Symmetry OFF";
    PaimonNotify::show(label, geode::NotificationIcon::Info);
    refreshToolDockState();
}

void PaiDrawGameLayer::onToggleGrid(CCObject*) {
    if (!m_canvas) return;
    m_canvas->setShowGrid(!m_canvas->getShowGrid());
    refreshToolDockState();
}

void PaiDrawGameLayer::onToggleFilled(CCObject*) {
    if (!m_canvas) return;
    m_canvas->setFilled(!m_canvas->isFilled());
    refreshToolDockState();
}

void PaiDrawGameLayer::onOpenPalettePopup(CCObject*) {
    if (!m_canvas) return;
    WeakRef<PaiDrawGameLayer> selfRef = this;
    if (auto* pop = PaiDrawPalettePopup::create(m_canvas, [selfRef]() {
        if (auto ref = selfRef.lock()) static_cast<PaiDrawGameLayer*>(ref.data())->refreshToolDockState();
    })) {
        pop->show();
    }
}

void PaiDrawGameLayer::onToggleAnimPlay(CCObject*) {
    if (!m_canvas) return;
    m_canvas->setPlayingAnimation(!m_canvas->isPlayingAnimation(), 6);
    rebuildFrameStrip();
    auto st = PaiDrawManager::get().snapshot();
    if (st.soloStudio) rebuildScoreboardOrStudioPanel();
}

void PaiDrawGameLayer::onToggleOnionSkin(CCObject*) {
    if (!m_canvas) return;
    m_canvas->setOnionSkin(!m_canvas->getOnionSkin());
    auto st = PaiDrawManager::get().snapshot();
    if (st.soloStudio) rebuildScoreboardOrStudioPanel();
}

void PaiDrawGameLayer::onNewPrompt(CCObject*) {
    PaiDrawManager::get().rollFreeDrawPrompt();
}

void PaiDrawGameLayer::onSubmitChain(CCObject*) {
    auto st = PaiDrawManager::get().snapshot();
    if (st.currentRound.phase == RoundPhase::ChainDraw && m_canvas) {
        PaiDrawManager::get().submitChainDrawing(m_canvas->exportFrameOps(0));
    } else if (m_chainInput) {
        std::string txt = m_chainInput->getString();
        geode::utils::string::trimIP(txt);
        if (txt.empty()) {
            PaimonNotify::show(tx("Escribe algo primero!", "Write something first!"), geode::NotificationIcon::Info);
            return;
        }
        PaiDrawManager::get().submitChainText(txt);
    }
}

void PaiDrawGameLayer::onSendGuess(CCObject*) {
    if (!m_guessInput) return;
    std::string text = m_guessInput->getString();
    m_guessInput->setString("");
    PaiDrawManager::get().sendGuess(text);
}

void PaiDrawGameLayer::onSavePng(CCObject*) {
    if (!m_canvas) return;
    auto saveDir = paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "paidraw";
    auto fname = fmt::format("paidraw_{}.png", static_cast<uint64_t>(std::time(nullptr)));
    auto outPath = saveDir / fname;
    if (m_canvas->exportToPng(outPath)) {
        PaimonNotify::show(fmt::format(fmt::runtime(tx("Guardado en {}", "Saved to {}")), paimon::paths::toUtf8(outPath)), geode::NotificationIcon::Success);
        paimon::achievements::AchievementService::get().claimEventAchievement("paidraw_artist", "export_png", fname, false);
    } else {
        PaimonNotify::show(tx("No se pudo guardar el PNG", "Failed to save PNG"), geode::NotificationIcon::Error);
    }
}

void PaiDrawGameLayer::onBack(CCObject*) {
    m_leaving = true;
    auto st = PaiDrawManager::get().snapshot();
    if (st.soloStudio) {
        PaiDrawManager::get().exitSoloStudio();
    } else {
        PaiDrawManager::get().leaveRoom();
    }
    CCDirector::get()->replaceScene(CCTransitionFade::create(0.2f, PaiDrawLobbyLayer::scene()));
}

} // namespace paidraw
