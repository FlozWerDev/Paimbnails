#pragma once

#include "../TwitchChatParser.hpp"
#include "../../../utils/ScissorClipNode.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/Label.hpp>
#include <Geode/ui/NineSlice.hpp>

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace paimon::twitch_chat {

class TwitchChatOverlay final : public cocos2d::CCLayer {
public:
    static void show();
    static void hide();
    static void toggle();
    static void reattachIfNeeded();
    static void resetToRightSide();
    static void refreshAppearance();
    static TwitchChatOverlay* get();

private:
    struct WrappedRow {
        uint64_t rowId = 0;
        std::string prefix;
        cocos2d::ccColor3B prefixColor{255, 255, 255};
        std::string body;
        cocos2d::ccColor3B bodyColor{240, 242, 248};
        bool isFirstLine = true;
    };

    struct PoolSlot {
        geode::Label* prefixLabel = nullptr;
        geode::Label* bodyLabel = nullptr;
        uint64_t boundRowId = 0;
        float prefixWidth = 0.f;
    };

    enum class DragMode {
        None,
        Window,
        Scroll,
    };

    bool init() override;
    void onEnter() override;
    void onExit() override;
    void registerWithTouchDispatcher() override;

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchCancelled(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;

    void buildUI();
    void rebuildLayout();
    void applyOpacity();
    void tick(float dt);
    void refreshMessages(bool fullRebuild = false);
    void appendEventRows(TwitchChatEvent const& event, size_t maxChars);
    void layoutVisiblePool();
    void scrollBy(float deltaFromBottom);
    void updateHeaderLabels();
    void updateEmptyState();
    void clampPosition();
    void applyDefaultRightPosition();
    void loadPosition();
    void savePosition();
    bool pointInsideViewport(cocos2d::CCPoint const& worldPos) const;

    static TwitchChatOverlay* s_instance;

    cocos2d::CCNode* m_panel = nullptr;
    geode::NineSlice* m_bg = nullptr;
    geode::NineSlice* m_headerBg = nullptr;
    cocos2d::CCLayerColor* m_accentBar = nullptr;
    geode::NineSlice* m_viewportBg = nullptr;
    paimon::ScissorClipNode* m_clip = nullptr;

    cocos2d::CCMenu* m_headerMenu = nullptr;
    cocos2d::CCDrawNode* m_liveDot = nullptr;
    geode::Label* m_titleLabel = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;

    CCMenuItemSpriteExtra* m_cfgBtn = nullptr;
    CCMenuItemSpriteExtra* m_lockBtn = nullptr;
    cocos2d::CCLabelBMFont* m_lockLabel = nullptr;
    CCMenuItemSpriteExtra* m_sizeBtn = nullptr;
    cocos2d::CCLabelBMFont* m_sizeLabel = nullptr;
    CCMenuItemSpriteExtra* m_minBtn = nullptr;
    cocos2d::CCLabelBMFont* m_minLabel = nullptr;
    CCMenuItemSpriteExtra* m_closeBtn = nullptr;

    geode::Label* m_emptyLabel = nullptr;
    cocos2d::CCMenu* m_emptyMenu = nullptr;
    CCMenuItemSpriteExtra* m_emptySetChannelBtn = nullptr;

    std::vector<PoolSlot> m_pool;
    std::deque<WrappedRow> m_rows;
    uint64_t m_nextRowId = 1;
    uint64_t m_lastSeq = 0;
    uint64_t m_lastRevision = 0;
    std::string m_lastChannel;

    float m_avgCharW = 4.6f;
    float m_lineH = 11.f;
    float m_scrollFromBottom = 0.f;

    bool m_minimized = false;
    bool m_expanded = false;
    bool m_locked = false;
    bool m_autoScroll = true;
    float m_opacity = 0.85f;

    float m_refreshAccum = 0.f;
    float m_pulseClock = 0.f;
    bool m_priorityScheduled = false;

    geode::ListenerHandle m_wheelListener;

    DragMode m_dragMode = DragMode::None;
    cocos2d::CCPoint m_dragTouchStart{};
    cocos2d::CCPoint m_dragPanelStart{};
    float m_dragScrollStart = 0.f;
};

} // namespace paimon::twitch_chat
