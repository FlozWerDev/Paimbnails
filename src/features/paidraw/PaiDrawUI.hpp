#pragma once

#include "PaiDrawModels.hpp"
#include "PaiDrawCanvasNode.hpp"
#include "../../framework/EventBus.hpp"
#include "../../ui/PaimonPopup.hpp"
#include "../../ui/PaimonUI.hpp"
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/Slider.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <vector>

namespace paidraw {

class PaiDrawLobbyLayer : public cocos2d::CCLayer {
public:
    static PaiDrawLobbyLayer* create();
    static cocos2d::CCScene* scene();

    bool init() override;
    void onExit() override;
    void keyBackClicked() override;

    void onBack(cocos2d::CCObject*);
    void onRefresh(cocos2d::CCObject*);
    void onCreateRoom(cocos2d::CCObject*);
    void onQuickPlay(cocos2d::CCObject*);
    void onSoloStudio(cocos2d::CCObject*);
    void onJoinCode(cocos2d::CCObject*);
    void onTabRooms(cocos2d::CCObject*);
    void onTabPlayers(cocos2d::CCObject*);
    void onJoinRoomItem(uint32_t roomId, bool hasPassword);

private:
    void buildLayout();
    void updateStatusBanner();
    void rebuildList();
    void checkAutoEnterRoom();

    geode::ScrollLayer* m_listScroll = nullptr;
    cocos2d::CCNode* m_viewportRef = nullptr;
    geode::TextInput* m_codeInput = nullptr;
    CCMenuItemSpriteExtra* m_tabRoomsBtn = nullptr;
    CCMenuItemSpriteExtra* m_tabPlayersBtn = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    cocos2d::CCLabelBMFont* m_pingLabel = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;

    bool m_showPlayersTab = false;
    bool m_navigatingToRoom = false;
    paimon::SubscriptionHandle m_connSub = 0;
    paimon::SubscriptionHandle m_lobbySub = 0;
    paimon::SubscriptionHandle m_roomSub = 0;
};

// Compatibility wrapper kept for any callers referencing PaiDrawRoomsLayer.
class PaiDrawRoomsLayer : public cocos2d::CCLayer {
public:
    static PaiDrawRoomsLayer* create();
    static cocos2d::CCScene* scene();
    bool init() override;
};

class PaiDrawCreateRoomPopup : public PaimonPopup {
public:
    static PaiDrawCreateRoomPopup* create(bool editMode = false);

    void onClose(cocos2d::CCObject* sender) override;

protected:
    bool init(bool editMode);

private:
    void loadInitialValues();
    void refreshSelectionVisuals();
    void onConfirm(cocos2d::CCObject*);
    void onPlayersSlider(cocos2d::CCObject*);

    geode::TextInput* m_nameInput = nullptr;
    geode::TextInput* m_passwordInput = nullptr;
    Slider* m_playerSlider = nullptr;
    cocos2d::CCLabelBMFont* m_playerValueLabel = nullptr;
    cocos2d::CCLabelBMFont* m_modeDescLabel = nullptr;
    CCMenuItemToggler* m_privateToggle = nullptr;
    CCMenuItemSpriteExtra* m_roundsBtn = nullptr;
    CCMenuItemSpriteExtra* m_timeBtn = nullptr;
    CCMenuItemSpriteExtra* m_langBtn = nullptr;
    CCMenuItemSpriteExtra* m_catBtn = nullptr;
    std::vector<CCMenuItemSpriteExtra*> m_modeBtns;
    std::vector<cocos2d::CCSprite*> m_modeRings;

    bool m_editMode = false;
    GameMode m_mode = GameMode::Classic;
    int m_rounds = 4;
    int m_timeSeconds = 80;
    WordLanguage m_language = WordLanguage::Spanish;
    WordCategory m_category = WordCategory::All;
    int m_maxPlayers = 8;
    bool m_isPrivate = false;
};

class PaiDrawRoomLayer : public cocos2d::CCLayer {
public:
    static PaiDrawRoomLayer* create();
    static cocos2d::CCScene* scene();

    bool init() override;
    void onExit() override;
    void keyBackClicked() override;

    void onBack(cocos2d::CCObject*);
    void onReady(cocos2d::CCObject*);
    void onStart(cocos2d::CCObject*);
    void onSettings(cocos2d::CCObject*);
    void onCopyCode(cocos2d::CCObject*);
    void onSendChat(cocos2d::CCObject*);

private:
    void buildLayout();
    void refreshAll();
    void rebuildPlayers();
    void rebuildChat();

    geode::ScrollLayer* m_playerScroll = nullptr;
    geode::ScrollLayer* m_chatScroll = nullptr;
    cocos2d::CCNode* m_playerViewportRef = nullptr;
    geode::TextInput* m_chatInput = nullptr;
    cocos2d::CCLabelBMFont* m_roomTitleLabel = nullptr;
    cocos2d::CCLabelBMFont* m_codeLabel = nullptr;
    cocos2d::CCLabelBMFont* m_metaLabel = nullptr;
    CCMenuItemSpriteExtra* m_readyBtn = nullptr;
    CCMenuItemSpriteExtra* m_startBtn = nullptr;
    CCMenuItemSpriteExtra* m_settingsBtn = nullptr;

    bool m_enteringGame = false;
    bool m_leaving = false;
    paimon::SubscriptionHandle m_roomSub = 0;
    paimon::SubscriptionHandle m_chatSub = 0;
};

class PaiDrawGameLayer : public cocos2d::CCLayer {
public:
    static PaiDrawGameLayer* create();
    static cocos2d::CCScene* scene();

    bool init() override;
    void onExit() override;
    void keyBackClicked() override;
    void keyDown(cocos2d::enumKeyCodes key, double timestamp) override;
    void tickLocalTimer(float dt);

    void onBack(cocos2d::CCObject*);
    void onSavePng(cocos2d::CCObject*);
    void onSendGuess(cocos2d::CCObject*);
    void onUndo(cocos2d::CCObject*);
    void onRedo(cocos2d::CCObject*);
    void onClearCanvas(cocos2d::CCObject*);
    void onCycleSymmetry(cocos2d::CCObject*);
    void onToggleGrid(cocos2d::CCObject*);
    void onToggleFilled(cocos2d::CCObject*);
    void onOpenPalettePopup(cocos2d::CCObject*);
    void onToggleAnimPlay(cocos2d::CCObject*);
    void onToggleOnionSkin(cocos2d::CCObject*);
    void onNewPrompt(cocos2d::CCObject*);
    void onSubmitChain(cocos2d::CCObject*);

private:
    void buildLayout();
    void buildSidePanels();
    void buildBottomToolbar();
    void buildOverlayContainer();
    void scheduleRefresh();
    void refreshTick(float);
    void refreshNow();
    void refreshHeader();
    void refreshPhaseOverlay();
    void rebuildScoreboardOrStudioPanel();
    void rebuildChatOrStudioPalette();
    void rebuildFrameStrip();
    void refreshToolDockState();
    bool localCanDraw() const;
    void refreshHeaderWith(SessionState const& st);
    void refreshPhaseOverlayWith(SessionState const& st);
    void rebuildScoreboardOrStudioPanelWith(SessionState const& st);
    void rebuildChatOrStudioPaletteWith(SessionState const& st);
    void rebuildFrameStripWith(SessionState const& st);
    void refreshToolDockStateWith(SessionState const& st);
    bool localCanDrawWith(SessionState const& st) const;
    void tickLocalTimerWith(SessionState const& st);
    bool anyTextInputFocused() const;

    PaiDrawCanvasNode* m_canvas = nullptr;
    cocos2d::CCNode* m_leftPanel = nullptr;
    cocos2d::CCNode* m_rightPanel = nullptr;
    cocos2d::CCNode* m_leftContent = nullptr;
    cocos2d::CCNode* m_rightContent = nullptr;
    cocos2d::CCNode* m_bottomDock = nullptr;
    cocos2d::CCNode* m_frameStrip = nullptr;
    cocos2d::CCNode* m_phaseOverlay = nullptr;

    geode::ScrollLayer* m_scoreScroll = nullptr;
    geode::ScrollLayer* m_chatScroll = nullptr;
    geode::TextInput* m_guessInput = nullptr;
    geode::TextInput* m_chainInput = nullptr;
    CCMenuItemSpriteExtra* m_guessBtn = nullptr;

    cocos2d::CCLabelBMFont* m_modeRoundLabel = nullptr;
    cocos2d::CCLabelBMFont* m_wordLabel = nullptr;
    cocos2d::CCLabelBMFont* m_timerLabel = nullptr;
    cocos2d::CCLabelBMFont* m_studioSymLabel = nullptr;

    std::vector<CCMenuItemSpriteExtra*> m_toolBtns;
    std::vector<cocos2d::CCSprite*> m_toolRings;
    std::vector<CCMenuItemSpriteExtra*> m_swatchBtns;
    std::vector<cocos2d::CCNode*> m_swatchBorders;
    std::vector<cocos2d::CCNode*> m_studioPaletteBorders;
    std::vector<CCMenuItemSpriteExtra*> m_sizeBtns;
    CCMenuItemSpriteExtra* m_symBtn = nullptr;
    CCMenuItemSpriteExtra* m_gridBtn = nullptr;
    cocos2d::CCSprite* m_symRing = nullptr;
    cocos2d::CCSprite* m_gridRing = nullptr;
    CCMenuItemSpriteExtra* m_fillModeBtn = nullptr;
    CCMenuItemSpriteExtra* m_opacityBtn = nullptr;
    CCMenuItemSpriteExtra* m_promptBtn = nullptr;

    bool m_refreshScheduled = false;
    bool m_showingResults = false;
    bool m_leaving = false;
    RoundPhase m_lastOverlayPhase = RoundPhase::Lobby;
    int m_lastChainStep = -1;
    int m_lastRevealBook = -1;
    int m_lastRevealStep = -1;
    bool m_lastChainSubmitted = false;
    size_t m_lastWordChoiceCount = 0;

    paimon::SubscriptionHandle m_roomSub = 0;
    paimon::SubscriptionHandle m_chatSub = 0;
    paimon::SubscriptionHandle m_roundSub = 0;
    paimon::SubscriptionHandle m_resetSub = 0;
    paimon::SubscriptionHandle m_opsAddedSub = 0;
    paimon::SubscriptionHandle m_opsRemovedSub = 0;
    paimon::SubscriptionHandle m_liveSub = 0;
    paimon::SubscriptionHandle m_reactSub = 0;
};

class PaiDrawResultsLayer : public cocos2d::CCLayer {
public:
    static PaiDrawResultsLayer* create();
    static cocos2d::CCScene* scene();

    bool init() override;
    void onExit() override;
    void keyBackClicked() override;

    void onPlayAgain(cocos2d::CCObject*);
    void onBackLobby(cocos2d::CCObject*);

private:
    void buildLayout();
    void refreshResults();

    cocos2d::CCNode* m_podiumLayer = nullptr;
    geode::ScrollLayer* m_tableScroll = nullptr;
    cocos2d::CCLabelBMFont* m_awardsLabel = nullptr;
    CCMenuItemSpriteExtra* m_playAgainBtn = nullptr;
    bool m_leaving = false;
    paimon::SubscriptionHandle m_roomSub = 0;
    paimon::SubscriptionHandle m_resultsSub = 0;
};

} // namespace paidraw
