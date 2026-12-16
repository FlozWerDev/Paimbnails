#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../services/FeedbackService.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/TextInput.hpp>

#include <string>
#include <vector>

class PaimonDrawNode;

namespace paimon::feedback {

enum class StrokeKind {
    Freehand,
    Highlighter,
    Arrow,
    Rect,
    Circle,
    Censor,
};

// one drawn annotation; points live in screenshot pixel space.
struct FeedbackStroke {
    StrokeKind kind = StrokeKind::Freehand;
    std::vector<cocos2d::CCPoint> points;
    cocos2d::ccColor4F color{ 1.f, 0.27f, 0.27f, 1.f };
    float radius = 6.f;
};

class FeedbackPopup : public PaimonPopup {
public:
    // captures the live screen and opens the panel on top of it.
    static void open();
    static FeedbackPopup* getActive();

protected:
    enum class Tool {
        Pencil,
        Highlighter,
        Arrow,
        Rect,
        Circle,
        Censor,
        Eraser,
    };

    enum class Category {
        Bug,
        Idea,
        UI,
        Other,
    };

    FeedbackShot m_shot;
    FeedbackMeta m_meta;

    cocos2d::CCSprite* m_shotSprite = nullptr;
    PaimonDrawNode* m_drawNode = nullptr;
    PaimonDrawNode* m_cursorNode = nullptr;
    PaimonDrawNode* m_brushPreview = nullptr;
    cocos2d::CCNode* m_excludedOverlay = nullptr;
    cocos2d::CCPoint m_shotOrigin;          // bottom-left of the fitted capture
    cocos2d::CCSize m_shotDrawSize;
    float m_shotScale = 1.f;

    geode::TextInput* m_textInput = nullptr;
    cocos2d::CCLabelBMFont* m_charCounter = nullptr;
    cocos2d::CCLabelBMFont* m_hintLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statsLabel = nullptr;

    std::vector<CCMenuItemSpriteExtra*> m_categoryBtns;
    std::vector<CCMenuItemSpriteExtra*> m_toolBtns;
    std::vector<CCMenuItemSpriteExtra*> m_sizeBtns;
    CCMenuItemSpriteExtra* m_undoBtn = nullptr;
    CCMenuItemSpriteExtra* m_redoBtn = nullptr;
    CCMenuItemSpriteExtra* m_clearBtn = nullptr;
    CCMenuItemSpriteExtra* m_submitBtn = nullptr;
    CCMenuItemToggler* m_includeShotToggle = nullptr;
    std::vector<CCMenuItemSpriteExtra*> m_colorBtns;
    std::vector<cocos2d::CCSprite*> m_colorRings;
    std::vector<cocos2d::CCSprite*> m_colorChips;

    std::vector<FeedbackStroke> m_strokes;
    std::vector<std::vector<FeedbackStroke>> m_undoStack;
    std::vector<std::vector<FeedbackStroke>> m_redoStack;
    std::vector<FeedbackStroke> m_touchSnapshot;

    Tool m_tool = Tool::Pencil;
    Category m_category = Category::Bug;
    bool m_includeImage = true;
    bool m_drawing = false;
    bool m_submitting = false;
    bool m_touchChanged = false;
    int m_colorIndex = 0;
    int m_sizeIndex = 1;
    cocos2d::CCPoint m_lastStrokePoint;
    cocos2d::CCPoint m_smoothedPoint;
    cocos2d::CCPoint m_lastErasePoint;
    cocos2d::CCTouch* m_activeTouch = nullptr;

    // computed layout metrics (in m_mainLayer local space)
    float m_pad = 12.f;
    float m_dockWidth = 124.f;
    float m_footerY = 16.f;
    float m_composerY = 30.f;
    float m_composerH = 40.f;
    float m_studioY = 75.f;
    float m_studioH = 168.f;
    float m_topStripY = 247.f;
    float m_topStripH = 22.f;

    static FeedbackPopup* s_active;

    bool init(FeedbackShot shot);
    void computeLayout();
    void buildTopStrip();
    void buildDock();
    void buildViewer();
    void buildComposer();
    void buildFooter();

    float panelWidth() const;
    float brushScale() const;
    float currentBrushRadiusPx() const;
    float currentEraserRadiusPx() const;

    void drawSingleStroke(PaimonDrawNode* node, FeedbackStroke const& stroke) const;
    void drawStrokes(PaimonDrawNode* node) const;
    void redrawAnnotations();
    void drawCursorAt(cocos2d::CCPoint const& pixel, bool visible);

    void setTool(Tool tool);
    void setCategory(Category category);
    void setIncludeImage(bool include);
    void updateCategoryVisuals();
    void updateToolVisuals();
    void updateColorVisuals();
    void updateSizeVisuals();
    void updateHistoryVisuals();
    void updateHintAndStats();
    void updateBrushPreview();
    void updateCharCounter(std::string const& text);
    void onTextChanged(std::string const& text);

    void beginTouchHistory();
    void commitTouchHistory();
    void pushUndo(std::vector<FeedbackStroke> snapshot);
    void undo();
    void redo();
    void clearStrokes();

    bool eraseAt(cocos2d::CCPoint const& center, float radius);
    bool eraseAlong(cocos2d::CCPoint const& from, cocos2d::CCPoint const& to, float radius);

    void onSubmit(cocos2d::CCObject*);
    void onCancel(cocos2d::CCObject*);

    bool touchOnViewer(cocos2d::CCTouch* touch, cocos2d::CCPoint& outPixel,
        bool clampInside = false) const;
    cocos2d::CCPoint clampToViewer(cocos2d::CCPoint const& pixel) const;

    void registerWithTouchDispatcher() override;
    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchCancelled(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;

    void onExit() override;
    void cleanup() override;
    void onClose(cocos2d::CCObject* sender) override;

    struct EncodedImage {
        std::vector<uint8_t> bytes;
        std::string mime;
        std::string ext;
    };
    EncodedImage renderAnnotatedImage() const;

public:
    ~FeedbackPopup() override;
};

} // namespace paimon::feedback
