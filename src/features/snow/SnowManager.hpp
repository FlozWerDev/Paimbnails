#pragma once

#include "SnowConfig.hpp"
#include "SnowSimulation.hpp"
#include "../../utils/SafeNodeHandle.hpp"

#include <Geode/Geode.hpp>
#include <filesystem>
#include <vector>

namespace paimon::snow {

class SnowManager final {
public:
    static SnowManager& get();

    void init();
    void shutdown();

    SnowConfig const& config() const { return m_config; }
    void setConfig(SnowConfig const& cfg, bool persist = true);
    void setEnabled(bool enabled, bool persist = true);
    void syncFromModSetting();
    void saveConfig();
    void loadConfig();

    void update(float dt);
    void requestRescan();
    void attachToOverlay();
    void detachFromOverlay();
    bool isAttached() const;

    void onGLContextReload(bool oldContextStillAlive);

    // Interactive input hooks (desktop mouse + Android multi-touch)
    void onMouseButton(bool down);
    void onTouchBegan(int touchId, cocos2d::CCPoint const& pos);
    void onTouchMoved(int touchId, cocos2d::CCPoint const& pos);
    void onTouchEnded(int touchId);

    void blowAllSnowAway();
    void resetDefaults();

    int activeFlakeCount() const { return m_sim.activeFlakeCount(); }
    int snowyButtonCount() const { return m_sim.snowyButtonCount(); }
    int trackedButtonCount() const { return static_cast<int>(m_trackedTargets.size()); }

    // Called by SnowOverlayNode::draw() on an active GL context
    void resolvePendingContoursOnGL();
    std::vector<cocos2d::ccV2F_C4B_T2F> const& glVertices() const { return m_glVerts; }

private:
    SnowManager();
    ~SnowManager() = default;

    enum class TargetKind : uint8_t {
        Sprite = 0,
        CircleButton = 1,
        RoundedRect = 2,
        AvatarFrame = 3,
    };

    struct TrackedTarget {
        uint64_t id = 0;
        paimon::SafeNodeHandle<cocos2d::CCNode> item;
        paimon::SafeNodeHandle<cocos2d::CCNode> visual;
        paimon::SafeNodeHandle<cocos2d::CCNode> clipNode;
        TargetKind kind = TargetKind::RoundedRect;
        bool isAsset = false;
        bool isWideAsset = false;
    };

    struct PendingSpriteSample {
        paimon::SafeNodeHandle<cocos2d::CCSprite> sprite;
        bool isWideAsset = false;
    };

    struct TouchTrack {
        int id = 0;
        Vec2 lastPos{};
    };

    // A foreground popup/panel drawn above the tracked menu buttons. Snow caps
    // whose surface points fall inside the rect are masked out for as long as
    // the covering node is in front (its own descendants stay exempt).
    struct ForegroundOccluder {
        Rect rect{};
        cocos2d::CCNode* root = nullptr;
    };

    SnowConfig m_config{};
    bool m_loaded = false;
    bool m_rescanNeeded = true;
    float m_scanCooldown = 0.f;
    float m_ledgeCooldown = 0.f;
    cocos2d::CCScene* m_lastScene = nullptr;

    SnowSimulation m_sim;
    std::vector<TrackedTarget> m_trackedTargets;
    std::vector<PendingSpriteSample> m_pendingSamples;
    std::vector<ButtonLedge> m_ledges;
    std::vector<Rect> m_occluders;
    std::vector<ForegroundOccluder> m_foregroundOccluders;
    paimon::SafeNodeHandle<cocos2d::CCNode> m_statusDock;
    paimon::SafeNodeHandle<cocos2d::CCNode> m_statusDockPanel;
    std::vector<BrushStroke> m_pendingStrokes;
    std::vector<Vertex> m_simVerts;
    std::vector<cocos2d::ccV2F_C4B_T2F> m_glVerts;

    bool m_mouseDown = false;
    bool m_hasLastMouse = false;
    Vec2 m_lastMouse{};
    std::vector<TouchTrack> m_touches;

    paimon::SafeNodeHandle<cocos2d::CCNode> m_overlayNode;

    std::filesystem::path configPath() const;
    bool shouldShowInCurrentScene(cocos2d::CCScene* scene, bool& outScanTargets) const;
    void scanSceneTargets(cocos2d::CCScene* scene);
    void collectLiveLedges(cocos2d::CCSize const& winSize);
    void collectForegroundOccluders(cocos2d::CCSize const& winSize);
    void collectDesktopMouseStroke(float dt);
    void rebuildGLVertices();
};

} // namespace paimon::snow
