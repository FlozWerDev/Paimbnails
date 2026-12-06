#pragma once

#include "LoggerModeService.hpp"
#include "../../utils/ScissorClipNode.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/NineSlice.hpp>

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace paimon::logger {

class LoggerOverlay final : public cocos2d::CCLayer {
public:
    static void show();
    static void hide();
    static LoggerOverlay* get();

private:
    struct WrappedLine {
        uint64_t lineId = 0;
        std::string text;
        cocos2d::ccColor3B color{};
    };

    struct PoolSlot {
        cocos2d::CCLabelBMFont* label = nullptr;
        uint64_t boundLineId = 0;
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
    void tick(float dt);
    void refreshLogs(bool fullRebuild = false);
    void appendEntryLines(LogEntry const& entry, size_t maxChars);
    void layoutVisiblePool();
    void scrollBy(float deltaFromBottom);
    void updateStatusLabels();
    void clampPosition();
    void savePosition();
    void loadPosition();
    bool pointInsideViewport(cocos2d::CCPoint const& worldPos) const;

    static LoggerOverlay* s_instance;

    cocos2d::CCNode* m_panel = nullptr;
    geode::NineSlice* m_bg = nullptr;
    geode::NineSlice* m_headerBg = nullptr;
    geode::NineSlice* m_viewportBg = nullptr;
    paimon::ScissorClipNode* m_clip = nullptr;

    cocos2d::CCMenu* m_headerMenu = nullptr;
    cocos2d::CCDrawNode* m_liveDot = nullptr;
    cocos2d::CCLabelBMFont* m_titleLabel = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;

    CCMenuItemSpriteExtra* m_filterBtn = nullptr;
    cocos2d::CCLabelBMFont* m_filterLabel = nullptr;
    CCMenuItemSpriteExtra* m_autoBtn = nullptr;
    cocos2d::CCLabelBMFont* m_autoLabel = nullptr;
    CCMenuItemSpriteExtra* m_copyBtn = nullptr;
    CCMenuItemSpriteExtra* m_clearBtn = nullptr;
    CCMenuItemSpriteExtra* m_sizeBtn = nullptr;
    cocos2d::CCLabelBMFont* m_sizeLabel = nullptr;
    CCMenuItemSpriteExtra* m_minBtn = nullptr;
    cocos2d::CCLabelBMFont* m_minLabel = nullptr;
    CCMenuItemSpriteExtra* m_closeBtn = nullptr;

    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;

    std::vector<PoolSlot> m_pool;
    std::deque<WrappedLine> m_lines;
    uint64_t m_nextLineId = 1;
    uint64_t m_lastSeq = 0;

    float m_avgCharW = 4.6f;
    float m_lineH = 10.f;
    float m_scrollFromBottom = 0.f;

    bool m_minimized = false;
    bool m_expanded = false;
    bool m_autoScroll = true;
    LogFilter m_filter = LogFilter::All;

    float m_refreshAccum = 0.f;
    float m_pulseClock = 0.f;
    float m_copyFlashTimer = 0.f;
    bool m_priorityScheduled = false;

    geode::ListenerHandle m_wheelListener;

    DragMode m_dragMode = DragMode::None;
    cocos2d::CCPoint m_dragTouchStart{};
    cocos2d::CCPoint m_dragPanelStart{};
    float m_dragScrollStart = 0.f;
};

} // namespace paimon::logger
