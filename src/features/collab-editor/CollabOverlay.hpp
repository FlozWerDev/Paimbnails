#pragma once

#include "CollabTypes.hpp"

#include <Geode/Geode.hpp>
#include <Geode/loader/Event.hpp>
#include <deque>
#include <unordered_map>
#include <vector>

class LevelEditorLayer;

namespace paimon::collab {

// Top-center floating collab dock, edge indicators, voice chips, chat toasts,
// and in-world peer presence; hides automatically with EditorUI and playtest.
class CollabEditorOverlay : public cocos2d::CCNode {
public:
    using cocos2d::CCNode::init;
    static CollabEditorOverlay* create(LevelEditorLayer* editor);

    void toggleDock();
    bool isDockVisible() const { return m_showDock; }
    void triggerRoom();
    void triggerChat();
    void triggerMic();
    void triggerDeafen();
    void triggerPing(bool atCursor = true);
    void triggerFollow();
    void triggerPresence();

    void onRemoteEdit(int clientId, std::string const& name, cocos2d::CCPoint worldPos, bool isDelete);
    void onChat(ChatMessage const& msg);

    void onPeerSelection(int clientId, std::string const& name, std::vector<cocos2d::CCRect> const& rects);
    void onPeerSelectionCleared(int clientId);

    void onPeerCamera(int clientId, std::string const& name, float x, float y,
                      bool visible, PeerAppearance const& appearance);
    void onPeerCameraCleared(int clientId);

    void onPeerWorkZone(int clientId, std::string const& name, float x, float y, float w, float h);
    void onPeerWorkZoneCleared(int clientId);

    void onPeerPing(int clientId, std::string const& name, float x, float y);

private:
    bool init(LevelEditorLayer* editor);
    ~CollabEditorOverlay() override;

    void refresh(float dt);
    void updatePresence(float dt);
    float overlayZoom() const;

    void rebuildDock();
    void updateDockState();
    void layoutHudBar();
    void applyVisibility();

    void onRoomButton(cocos2d::CCObject*);
    void onChatButton(cocos2d::CCObject*);
    void onMicButton(cocos2d::CCObject*);
    void onDeafenButton(cocos2d::CCObject*);
    void onPingButton(cocos2d::CCObject*);
    void onFollowButton(cocos2d::CCObject*);
    void onEyeButton(cocos2d::CCObject*);
    void onCollapseButton(cocos2d::CCObject*);
    void onEdgeJump(cocos2d::CCObject* sender);

    cocos2d::CCNode* buildToast(ChatMessage const& msg);
    void showToast(ChatMessage const& msg);
    void layoutToasts();
    void dismissToast(cocos2d::CCNode* toast);
    void onToastExpired(cocos2d::CCObject* sender);

    struct VoiceChip {
        geode::Ref<cocos2d::CCNode> root;
        cocos2d::CCLayerColor* barFill = nullptr;
        float shown = 0.f;
        float target = 0.f;
        float silent = 0.f;
        float width = 0.f;
        bool placed = false;
    };
    void buildVoiceChip(int clientId, std::string const& name, VoiceChip& chip);
    void updateVoice(float dt);
    void layoutVoiceChips();

    struct SelectionOverlay {
        geode::Ref<cocos2d::CCDrawNode> draw;
        geode::Ref<cocos2d::CCLabelBMFont> label;
        std::string lastText;
    };
    void clearSelectionNode(int clientId);

    struct CameraOverlay {
        geode::Ref<cocos2d::CCNode> ghostRoot;
        geode::Ref<cocos2d::CCDrawNode> trail;
        geode::Ref<cocos2d::CCLabelBMFont> label;
        geode::Ref<cocos2d::CCLabelBMFont> playBadge;
        std::string lastText;
        std::deque<cocos2d::CCPoint> trailPts;
        float x = 0.f;
        float y = 0.f;
        float targetX = 0.f;
        float targetY = 0.f;
        float sinceMove = 0.f;
        bool visible = false;
        bool customCursor = false;
        bool customCursorRequested = false;
    };
    void clearCameraNode(int clientId);
    void rebuildTrail(CameraOverlay& slot, int clientId);
    void drainTrails(float dt);

    struct EdgeIndicator {
        geode::Ref<CCMenuItemSpriteExtra> item;
        cocos2d::CCLabelBMFont* label = nullptr;
        std::string lastText;
    };
    void updateEdgeIndicators();
    void clearEdgeIndicators();

    struct WorkZoneOverlay {
        geode::Ref<cocos2d::CCDrawNode> draw;
        geode::Ref<cocos2d::CCLabelBMFont> label;
        std::string lastText;
    };
    void clearWorkZoneNode(int clientId);

    void redrawHeatmap();
    void updateStatusBanner();

    struct EditFlash {
        geode::Ref<cocos2d::CCNode> node;
        float age = 0.f;
    };
    void sweepFlashes(float dt);

    LevelEditorLayer* m_editor = nullptr;

    // Top-center floating collab dock
    cocos2d::CCNode* m_dockRoot = nullptr;
    cocos2d::extension::CCScale9Sprite* m_dockBg = nullptr;
    cocos2d::CCMenu* m_controls = nullptr;
    cocos2d::CCDrawNode* m_rttDot = nullptr;
    cocos2d::CCLabelBMFont* m_roomPillLabel = nullptr;
    ButtonSprite* m_roomSpr = nullptr;
    ButtonSprite* m_chatSpr = nullptr;
    cocos2d::CCNode* m_unreadBadge = nullptr;
    cocos2d::CCLabelBMFont* m_unreadLabel = nullptr;
    ButtonSprite* m_micSpr = nullptr;
    ButtonSprite* m_deafenSpr = nullptr;
    ButtonSprite* m_followSpr = nullptr;
    ButtonSprite* m_eyeSpr = nullptr;

    // Sub-HUD status pill (sync progress / follow / view-only / strict layer)
    cocos2d::extension::CCScale9Sprite* m_statusBg = nullptr;
    cocos2d::CCLabelBMFont* m_statusBanner = nullptr;

    // Edge indicators for off-screen peers
    cocos2d::CCMenu* m_edgeMenu = nullptr;
    std::unordered_map<int, EdgeIndicator> m_edges;

    geode::ListenerHandle m_uiShowListener;
    bool m_builtConnected = false;
    bool m_builtCollapsed = false;
    bool m_collapsed = false;
    int m_lastPeerCount = -1;
    int m_lastRttBucket = -2;
    int m_lastUnread = -1;
    bool m_lastMic = false;
    bool m_lastDeafen = false;
    bool m_lastFollow = false;
    bool m_lastEye = true;

    int m_lastConnState = -1;
    bool m_lastRecovering = false;
    std::string m_lastStatus;
    bool m_editorUiHidden = false;
    bool m_showDock = false;
    bool m_hudVisible = true;
    bool m_presenceVisible = true;
    cocos2d::CCSize m_hudWin{};

    std::unordered_map<int, geode::Ref<cocos2d::CCLabelBMFont>> m_tags;
    std::unordered_map<int, std::string> m_tagTexts;

    cocos2d::CCNode* m_toastLayer = nullptr;
    std::vector<geode::Ref<cocos2d::CCNode>> m_toasts;

    cocos2d::CCNode* m_voiceLayer = nullptr;
    std::unordered_map<int, VoiceChip> m_voiceChips;

    std::unordered_map<int, SelectionOverlay> m_selections;
    std::unordered_map<int, CameraOverlay> m_cameras;
    std::unordered_map<int, WorkZoneOverlay> m_workZones;
    geode::Ref<cocos2d::CCDrawNode> m_heatDraw;
    float m_heatRedrawAge = 0.f;
    bool m_heatDrawnEmpty = true;
    float m_lastOverlayZoom = -1.f;
    float m_lastGeometryZoom = -1.f;

    std::vector<EditFlash> m_flashes;
};

} // namespace paimon::collab
