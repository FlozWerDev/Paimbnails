#pragma once

#include "PaiDrawEngine.hpp"
#include "PaiDrawModels.hpp"
#include "../../utils/PaimonDrawNode.hpp"
#include <Geode/Geode.hpp>
#include <filesystem>
#include <functional>
#include <vector>

namespace paidraw {

class PaiDrawCanvasNode : public cocos2d::CCLayer {
public:
    static PaiDrawCanvasNode* create();
    ~PaiDrawCanvasNode() override;

    bool init() override;
    void update(float dt) override;

    // Op synchronization
    void clearAll();
    void clearFrame(int frame);
    void setOps(std::vector<DrawOp> const& ops);
    void applyOp(DrawOp const& op);
    void removeOpById(uint64_t opId);
    void removeOpsByIds(std::vector<uint64_t> const& opIds);
    std::vector<DrawOp> exportOps() const;
    std::vector<DrawOp> exportFrameOps(int frame) const;

    // Local undo/redo (Solo Studio)
    bool canUndo() const;
    bool canRedo() const;
    void undoLocal();
    void redoLocal();

    // Live previews & reactions
    void setLiveStrokes(std::vector<LiveStrokeCursor> const& live);
    void spawnReaction(std::string const& kind, std::string const& senderName);

    // Animation playback
    void setPlayingAnimation(bool playing, int fps = 6);
    bool isPlayingAnimation() const { return m_animPlaying; }

    // Export
    bool exportToPng(std::filesystem::path const& outPath);

    // Tool & canvas settings
    void setTool(DrawTool tool);
    DrawTool getTool() const { return m_tool; }
    void setDrawColor(cocos2d::ccColor3B color) { m_color = color; }
    cocos2d::ccColor3B getDrawColor() const { return m_color; }
    void setBrushSize(float size) { m_size = std::clamp(size, 1.f, 48.f); }
    float getBrushSize() const { return m_size; }
    void setBrushOpacity(float opacity) { m_opacity = std::clamp(opacity, 0.05f, 1.f); }
    float getBrushOpacity() const { return m_opacity; }
    void setFilled(bool filled) { m_filled = filled; }
    bool isFilled() const { return m_filled; }
    void setSymmetry(SymmetryMode sym);
    SymmetryMode getSymmetry() const { return m_symmetry; }
    void setStampKind(StampKind stamp) { m_stamp = stamp; }
    StampKind getStampKind() const { return m_stamp; }
    void setActiveLayer(int layer) { m_activeLayer = std::clamp(layer, 0, engine::kLayerCount - 1); }
    int getActiveLayer() const { return m_activeLayer; }
    void setLayerVisible(int layer, bool visible);
    bool getLayerVisible(int layer) const;
    void setActiveFrame(int frame);
    int getActiveFrame() const { return m_engine.activeFrame(); }
    void setOnionSkin(bool enabled);
    bool getOnionSkin() const { return m_engine.onionSkin(); }
    void setShowGrid(bool show);
    bool getShowGrid() const { return m_showGrid; }
    void setBlindVeil(bool blind);
    bool getBlindVeil() const { return m_blindVeil; }
    void setReadOnly(bool ro) { m_readOnly = ro; }
    bool isReadOnly() const { return m_readOnly; }
    void setBackgroundColor(cocos2d::ccColor3B bg);

    void setCallbacks(
        std::function<void(DrawOp const&)> onCommitOp,
        std::function<void(std::vector<Vec2f> const&, Vec2f)> onLiveStroke,
        std::function<void(cocos2d::ccColor3B)> onColorPicked,
        std::function<void(int)> onFrameChanged = {}
    );

protected:
    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchCancelled(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;

private:
    void ensureTexture();
    void syncTexture();
    void rebuildGuideOverlay();
    void rebuildPreviewOverlay();
    void rebuildRemoteOverlay();

    cocos2d::CCPoint toCanvasCCPoint(Vec2f p) const;
    Vec2f touchToEnginePoint(cocos2d::CCTouch* touch);
    bool isPointInside(cocos2d::CCTouch* touch);

    static engine::RasterOp toEngineOp(DrawOp const& op);
    static DrawOp fromEngineOp(engine::RasterOp const& op);

    engine::PaiDrawEngine m_engine;
    cocos2d::CCClippingNode* m_clipper = nullptr;
    cocos2d::CCTexture2D* m_texture = nullptr;
    cocos2d::CCSprite* m_sprite = nullptr;
    cocos2d::CCLayerColor* m_blindVeilNode = nullptr;
    PaimonDrawNode* m_guideNode = nullptr;
    PaimonDrawNode* m_previewNode = nullptr;
    PaimonDrawNode* m_remoteNode = nullptr;
    cocos2d::CCNode* m_remoteLabelLayer = nullptr;
    cocos2d::CCNode* m_reactionLayer = nullptr;

    DrawTool m_tool = DrawTool::Pencil;
    SymmetryMode m_symmetry = SymmetryMode::None;
    StampKind m_stamp = StampKind::Cube;
    cocos2d::ccColor3B m_color{20, 22, 30};
    float m_size = 6.f;
    float m_opacity = 1.f;
    bool m_filled = false;
    int m_activeLayer = 0;
    bool m_showGrid = false;
    bool m_blindVeil = false;
    bool m_readOnly = false;

    bool m_drawing = false;
    uint32_t m_strokeSeed = 1;
    uint64_t m_nextLocalOpId = 1;
    std::vector<Vec2f> m_activePoints;
    std::vector<LiveStrokeCursor> m_liveStrokes;

    struct BlindTrailPt {
        Vec2f p;
        float life = 0.35f;
    };
    std::vector<BlindTrailPt> m_blindTrail;

    bool m_animPlaying = false;
    int m_animFps = 6;
    float m_animAccum = 0.f;
    float m_liveEmitAccum = 0.f;

    std::function<void(DrawOp const&)> m_onCommitOp;
    std::function<void(std::vector<Vec2f> const&, Vec2f)> m_onLiveStroke;
    std::function<void(cocos2d::ccColor3B)> m_onColorPicked;
    std::function<void(int)> m_onFrameChanged;
};

} // namespace paidraw
