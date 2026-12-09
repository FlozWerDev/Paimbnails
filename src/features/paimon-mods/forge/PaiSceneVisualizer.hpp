#pragma once

#include "../kernel/PaiAst.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <functional>
#include <string>
#include <vector>

namespace paimon::mods {

struct StudioAssetItem {
    std::string id;
    std::string group = "default";
    std::string sprite = "GJ_starsIcon_001.png";
    std::string layer = "MenuLayer";
    float x = 284.f;
    float y = 160.f;
    float scale = 1.f;
    float rotation = 0.f;
    float opacity = 1.f;
    std::string colorHex = "#FFFFFF";
    int zOrder = 50;
    bool asButton = false;
    std::string buttonAction = "notify"; // notify | goto_garage | goto_creator | open_mods | sfx | signal
    std::string condition = "always";    // always | only_practice | pct_50 | var_active | hidden
    std::string loopAnim = "none";       // none | float | pulse | spin | wobble | rainbow
    float loopSpeed = 1.f;
};

struct StudioVanillaEdit {
    std::string layer = "MenuLayer";
    std::string nodeId;
    float dx = 0.f;
    float dy = 0.f;
    float scale = 1.f;
    float opacity = 1.f;
    bool visible = true;
    std::string colorHex = "#FFFFFF";
};

class PaiSceneVisualizer final : public cocos2d::CCLayer {
public:
    static PaiSceneVisualizer* create(
        PmodDocument doc,
        std::function<void(PmodDocument const&)> onApplied
    );

    static void open(
        PmodDocument doc,
        std::function<void(PmodDocument const&)> onApplied
    );

    void update(float dt) override;
    void keyBackClicked() override;
    bool scrollWheel(float vertical, float horizontal) override;
    void onEnter() override;
    void onExit() override;

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchCancelled(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;

private:
    struct LiveAssetNode {
        size_t itemIndex = 0;
        cocos2d::CCSprite* sprite = nullptr;
        cocos2d::CCNode* frameBox = nullptr;
        float animPhase = 0.f;
    };

    struct OrigNodeSnapshot {
        cocos2d::CCPoint pos{0.f, 0.f};
        float scaleX = 1.f;
        float scaleY = 1.f;
        bool visible = true;
        bool hasRgba = false;
        GLubyte opacity = 255;
        cocos2d::ccColor3B color{255, 255, 255};
    };

    PmodDocument m_doc;
    std::function<void(PmodDocument const&)> m_onApplied;

    std::string m_activeLayerName = "MenuLayer";
    std::vector<StudioAssetItem> m_assets;
    std::vector<StudioVanillaEdit> m_vanillaEdits;

    int m_selectedAssetIdx = -1;
    int m_selectedVanillaIdx = -1;
    int m_lastInspAssetIdx = -99;
    int m_lastInspVanillaIdx = -99;
    float m_inspectorScrollFromTop = 0.f;
    bool m_groupMode = false;
    bool m_previewClean = false;
    bool m_inspectorOpen = true;
    bool m_dragging = false;
    bool m_dirty = false;
    cocos2d::CCPoint m_lastTouchPos{0.f, 0.f};

    cocos2d::CCNode* m_stageRoot = nullptr;
    cocos2d::CCNode* m_liveLayer = nullptr;
    cocos2d::CCNode* m_overlayAssetsRoot = nullptr;
    cocos2d::CCNode* m_topBar = nullptr;
    cocos2d::CCNode* m_inspectorRoot = nullptr;
    geode::ScrollLayer* m_inspectorScroll = nullptr;
    cocos2d::CCMenu* m_collapseBtnMenu = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;

    std::vector<LiveAssetNode> m_liveAssets;
    std::map<std::string, OrigNodeSnapshot> m_vanillaOrigCache;

    using cocos2d::CCLayer::init;
    bool init(PmodDocument doc, std::function<void(PmodDocument const&)> onApplied);
    void loadFromDoc();
    void applyToDoc();

    void rebuildTopBar();
    void rebuildLiveStage();
    void rebuildOverlayAssets();
    void applyVanillaEditsToStage();
    void rebuildInspector();
    void deferRefresh(bool topBar, bool stage, bool overlay, bool inspector);

    void onPickNewAsset();
    void onPickVanillaNode();
    void onCycleLayer();
    void onSaveAndApply();
    void onBack();

    int hitTestAsset(cocos2d::CCPoint const& pt) const;
    std::vector<std::string> collectLiveNodeIds() const;
    std::string nextUniqueAssetId() const;

    static void disableInteractionRecursive(cocos2d::CCNode* node);
    static cocos2d::CCNode* makeSelectionFrame(cocos2d::CCSize size, cocos2d::ccColor3B color);
    static cocos2d::ccColor3B parseHex(std::string const& hex);
};

} // namespace paimon::mods
