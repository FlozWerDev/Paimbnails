#pragma once

#include "../kernel/PaiAst.hpp"
#include "PaiGraph.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

class PaimonDrawNode;

namespace paimon::mods {

// PaiForge: free-form node editor for Paimon Mods.
//  - Blocks are compact nodes that can be dragged anywhere on an infinite canvas.
//  - Connections are made by hand by dragging wires between ports:
//      bottom port (next)   -> top port of the following action
//      right "do"/"else"    -> first action inside a container (if, repeat...)
//      value port (right)   -> parameter port (left) of any block
//  - Every connected group (one event + everything it runs) gets its own color.
//  - Settings are "control blocks": wire them into any parameter so the end user can
//    tune it from the mod settings, or lock them so only the creator decides.
class PaiForgeLayer : public cocos2d::CCLayer {
public:
    static PaiForgeLayer* create(PmodDocument doc, std::function<void()> onSaved = nullptr);
    static void open(PmodDocument doc, std::function<void()> onSaved = nullptr);

    // Replaces the scripts with a parsed document (code -> blocks).
    void applyDocument(PmodDocument const& doc, char const* reason);
    PmodDocument currentDocument() const;
    // Writes the mod as a .pai file, opens its folder and re-imports it on every save.
    void startLiveCode();

protected:
    using cocos2d::CCLayer::init;
    bool init(PmodDocument doc, std::function<void()> onSaved);
    void keyBackClicked() override;
    void keyDown(cocos2d::enumKeyCodes key, double timestamp) override;
    bool scrollWheel(float y, float x) override;
    void update(float dt) override;
    void onExit() override;

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchCancelled(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;

private:
    enum class PortType : uint8_t { None, In, Next, Body, Else, Out, Param };

    struct PortRef {
        int uid = 0;
        PortType type = PortType::None;
        std::string param;
        bool valid() const { return uid != 0 && type != PortType::None; }
    };

    struct NodeView {
        cocos2d::CCNode* root = nullptr;
        geode::NineSlice* body = nullptr;
        geode::NineSlice* header = nullptr;
        geode::NineSlice* border = nullptr;
        cocos2d::CCSprite* icon = nullptr;
        cocos2d::CCLabelBMFont* title = nullptr;
        std::vector<cocos2d::CCLabelBMFont*> rows;
        std::vector<cocos2d::CCNode*> rowDecor;
    };

    struct PaletteItem {
        BlockDef const* def = nullptr;
        int special = 0; // 1..6 setting types, 7 note
        std::string label;
        std::string desc;
        cocos2d::ccColor3B color{200, 200, 200};
    };

    enum class Drag : uint8_t { None, Pan, MoveNode, Wire, PaletteScroll, PaletteDrag, Pinch };

    PmodDocument m_doc;            // manifest + assets (scripts/settings live in m_graph)
    forge::Graph m_graph;
    std::function<void()> m_onSaved;
    bool m_es = true;

    // layout (layer space)
    cocos2d::CCRect m_paletteRect;
    cocos2d::CCRect m_canvasRect;
    cocos2d::CCRect m_inspectorRect;
    bool m_inspectorOpen = true;
    float m_topH = 30.f;

    // canvas
    cocos2d::CCClippingNode* m_canvasClip = nullptr;
    cocos2d::CCDrawNode* m_canvasStencil = nullptr;
    geode::NineSlice* m_canvasBg = nullptr;
    cocos2d::CCSprite* m_canvasGridBg = nullptr;
    bool m_canvasGridRepeats = false;
    cocos2d::CCNode* m_originLayer = nullptr;
    cocos2d::CCSprite* m_originH = nullptr;
    cocos2d::CCSprite* m_originV = nullptr;
    cocos2d::CCSprite* m_originDot = nullptr;
    cocos2d::CCNode* m_world = nullptr;
    PaimonDrawNode* m_wires = nullptr;
    cocos2d::CCNode* m_nodesLayer = nullptr;
    cocos2d::CCNode* m_portsLayer = nullptr;
    cocos2d::CCNode* m_highlightLayer = nullptr;
    PaimonDrawNode* m_overlay = nullptr;
    std::map<int, NodeView> m_views;
    geode::NineSlice* m_canvasBarBg = nullptr;
    geode::NineSlice* m_canvasHintBg = nullptr;
    cocos2d::CCSprite* m_hintIcon = nullptr;
    geode::NineSlice* m_canvasSelBg = nullptr;
    geode::NineSlice* m_canvasStatusBg = nullptr;
    cocos2d::CCNode* m_canvasHud = nullptr;
    cocos2d::CCMenu* m_canvasTools = nullptr;
    cocos2d::CCLabelBMFont* m_zoomLabel = nullptr;
    cocos2d::CCLabelBMFont* m_hintLabel = nullptr;

    // palette
    geode::NineSlice* m_paletteBg = nullptr;
    geode::NineSlice* m_paletteListBg = nullptr;
    cocos2d::CCSprite* m_paletteDivider = nullptr;
    geode::TextInput* m_search = nullptr;
    cocos2d::CCMenu* m_chipMenu = nullptr;
    cocos2d::CCClippingNode* m_paletteClip = nullptr;
    cocos2d::CCDrawNode* m_paletteStencil = nullptr;
    cocos2d::CCNode* m_paletteContent = nullptr;
    std::vector<PaletteItem> m_paletteItems;
    float m_paletteScroll = 0.f;
    float m_paletteListTop = 0.f;
    int m_category = 0;            // index into paletteCategories(), 100 = settings, 101 = recent
    std::string m_query;
    std::vector<std::string> m_recent;

    // inspector
    geode::NineSlice* m_inspectorBg = nullptr;
    geode::NineSlice* m_inspectorWell = nullptr;
    cocos2d::CCNode* m_inspectorNode = nullptr;
    geode::ScrollLayer* m_inspectorScroll = nullptr;
    float m_inspectorScrollFromTop = 0.f;
    int m_inspectorFor = -1;

    // top bar
    geode::NineSlice* m_topBarBg = nullptr;
    cocos2d::CCSprite* m_topDivider = nullptr;
    cocos2d::CCSprite* m_titleIcon = nullptr;
    cocos2d::CCMenu* m_topMenu = nullptr;
    cocos2d::CCLabelBMFont* m_titleLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    cocos2d::CCNode* m_console = nullptr;
    bool m_consoleOpen = false;

    // interaction
    int m_selected = 0;
    Drag m_drag = Drag::None;
    int m_touchId = -1;
    int m_secondTouchId = -1;
    cocos2d::CCPoint m_touchStart;
    cocos2d::CCPoint m_touchLast;
    cocos2d::CCPoint m_secondTouchPos;
    float m_pinchStartDist = 0.f;
    float m_pinchStartZoom = 1.f;
    double m_touchStartTime = 0.0;
    double m_lastTapTime = 0.0;
    int m_lastTapUid = 0;
    bool m_touchMoved = false;
    bool m_longPressFired = false;
    int m_dragNode = 0;
    bool m_moveUndoPushed = false;
    PortRef m_wireFrom;           // where the wire was grabbed
    cocos2d::CCPoint m_wireEnd;   // world position of the loose end
    int m_pressedPalette = -1;
    cocos2d::CCNode* m_ghost = nullptr;
    std::optional<PortRef> m_pendingLink;
    cocos2d::CCPoint m_pendingPos;
    cocos2d::CCNode* m_tooltip = nullptr;

    // view
    float m_zoom = 1.f;
    cocos2d::CCPoint m_pan{0.f, 0.f};
    bool m_snap = true;
    bool m_autoJoin = true;
    int m_spawnCascade = 0;
    int m_zCounter = 0;
    std::map<int, int> m_nodeZ;
    mutable std::map<int, cocos2d::ccColor3B> m_colorCache;
    mutable bool m_colorCacheValid = false;

    // state
    std::vector<std::string> m_undo;
    std::vector<std::string> m_redo;
    std::string m_armedEdit;
    bool m_dirty = false;
    bool m_needsViews = false;
    bool m_needsInspector = false;
    bool m_needsPalette = false;
    bool m_needsCompile = true;
    double m_time = 0.0;
    float m_liveTimer = 0.f;
    std::string m_liveBlockId;
    std::string m_errorBlockId;
    std::string m_compileError;
    std::string m_capsText;
    bool m_fairPlay = true;
    std::string m_statusText;
    float m_statusTimer = 0.f;

    // live code file ("edit in your own editor")
    std::filesystem::path m_liveCodePath;
    std::filesystem::file_time_type m_liveCodeStamp{};
    bool m_liveCodeWatch = false;
    float m_liveCodeTimer = 0.f;

    // ── build ──
    void buildChrome();
    void layoutPanels();
    void rebuildTopBar();
    void rebuildCanvasTools();
    void rebuildChips();
    void rebuildPalette();
    void rebuildAllViews();
    void rebuildNodeView(int uid);
    void refreshColors();
    void redrawGrid();
    void redrawWires(bool updatePorts = true);
    void redrawPorts();
    void redrawOverlay();
    void rebuildInspector();
    void rebuildConsole();
    void applyView();
    void showStatus(std::string const& text, cocos2d::ccColor3B color = {205, 205, 215}, float seconds = 3.f);
    void showTooltip(std::string const& title, std::string const& body, cocos2d::CCPoint at);
    void hideTooltip();

    // ── geometry ──
    cocos2d::CCRect canvasViewRect() const;
    cocos2d::CCPoint toWorld(cocos2d::CCPoint layerPt) const;
    cocos2d::CCPoint toLayer(cocos2d::CCPoint worldPt) const;
    cocos2d::CCPoint portPos(forge::GNode const& n, PortType type, std::string const& param) const;
    std::vector<PortRef> portsOf(forge::GNode const& n) const;
    PortRef hitPort(cocos2d::CCPoint world, float radius) const;
    int hitNode(cocos2d::CCPoint world) const;
    int hitPalette(cocos2d::CCPoint layerPt) const;
    cocos2d::ccColor3B groupColor(int uid) const;
    cocos2d::ccColor3B nodeColor(forge::GNode const& n) const;
    std::string rowText(forge::GNode const& n, forge::RowInfo const& row) const;

    // ── model ops ──
    void pushUndo();
    void undo();
    void redo();
    void markChanged(bool views = true);
    int addFromPalette(PaletteItem const& item, cocos2d::CCPoint world, bool allowAutoJoin);
    bool finishWire(PortRef const& from, cocos2d::CCPoint world);
    bool connectPorts(PortRef const& a, PortRef const& b, std::string* err);
    void deleteSelected();
    void duplicateSelected();
    void toggleCollapseSelected();
    void detachSelected();
    void addNoteAtCenter();
    void makeSettingFromParam(int uid, std::string const& param);
    void setLiteral(int uid, std::string const& param, std::string const& value, ValueKind kind);
    void select(int uid);
    void fitView();
    void autoArrange();
    void centerOn(int uid);

    // ── actions ──
    void onHotTest();
    bool onSaveLocal();
    void onExportFile();
    void onOpenCode();
    void onOpenVisualizer();
    void onPublish();
    void onToggleInspector();
    void onToggleConsole();
    void pollLiveCode(float dt);
    void compileNow();
};

} // namespace paimon::mods
