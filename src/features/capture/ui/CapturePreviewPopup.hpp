#pragma once
#include "../../../ui/PaimonPopup.hpp"
#include <Geode/DefaultInclude.hpp>
#include <Geode/utils/function.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <memory>
#include <unordered_set>
#include "../services/CaptureOperationState.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

class PauseLayer;
class PlayLayer;

class CapturePreviewPopup : public PaimonPopup {
public:
    static CapturePreviewPopup* create(
        cocos2d::CCTexture2D* texture, 
        int levelID,
        std::shared_ptr<uint8_t> buffer,
        int width,
        int height,
        geode::CopyableFunction<void(bool accepted, int levelID, std::shared_ptr<uint8_t> buffer, int width, int height, std::string mode, std::string replaceId)> callback,
        geode::CopyableFunction<void(bool hideP1, bool hideP2, CapturePreviewPopup* popup)> recaptureCallback = nullptr,
        bool isPlayer1Hidden = false,
        bool isPlayer2Hidden = false,
        bool isModerator = false
    );
    
    virtual ~CapturePreviewPopup();

    void updateContent(cocos2d::CCTexture2D* texture, std::shared_ptr<uint8_t> buffer, int width, int height);

    void recapture();
    void liveRecapture();

    void onCropBtn(cocos2d::CCObject*);
    void onToggleHDRBtn(cocos2d::CCObject*);
    void onTogglePlayer1Btn(cocos2d::CCObject*);
    void onTogglePlayer2Btn(cocos2d::CCObject*);
    void onDownloadBtn(cocos2d::CCObject*);

    bool isPlayer1Hidden() const { return m_isPlayer1Hidden; }
    bool isPlayer2Hidden() const { return m_isPlayer2Hidden; }

    void setPausedMusic(bool v);

    // adds "Upload file" to the header; pressing it cancels this capture and runs action.
    void setLocalFileAction(geode::CopyableFunction<void()> action);

protected:
    bool init() override;

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void ccTouchCancelled(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
    void registerWithTouchDispatcher() override;
    void onExit() override;
    bool scrollWheel(float x, float y) override;

private:
    geode::Ref<cocos2d::CCTexture2D> m_texture;
    geode::CopyableFunction<void(bool, int, std::shared_ptr<uint8_t>, int, int, std::string, std::string)> m_callback;
    geode::CopyableFunction<void(bool, bool, CapturePreviewPopup*)> m_recaptureCallback;
    geode::CopyableFunction<void()> m_localFileAction;
    CCMenuItemSpriteExtra* m_localFileBtn = nullptr;
    std::shared_ptr<uint8_t> m_buffer;
    int m_levelID = 0;
    int m_width = 0;
    int m_height = 0;
    bool m_isPlayer1Hidden = false;
    bool m_isPlayer2Hidden = false;
    bool m_isModerator = false;
    bool m_pausedMusic = false;
    paimon::SafeNodeHandle<PlayLayer> m_musicPlayLayer;
    bool m_closed = false;

    cocos2d::CCSprite* m_previewSprite = nullptr;
    cocos2d::CCClippingNode* m_clippingNode = nullptr;

    cocos2d::CCMenu* m_editMenu = nullptr;    // left: edit controls
    cocos2d::CCMenu* m_actionMenu = nullptr;  // right: accept/cancel/download

    CCMenuItemSpriteExtra* m_p1Btn = nullptr;
    CCMenuItemSpriteExtra* m_p2Btn = nullptr;
    CCMenuItemSpriteExtra* m_hdrBtn = nullptr;

    bool m_isCropped = false;
    bool m_hdrMode = false;
    bool m_callbackExecuted = false;
    paimon::capture::CaptureOperationState m_recapture;
    paimon::SafeNodeHandle<PlayLayer> m_recapturePlayLayer;
    geode::Ref<PauseLayer> m_recapturePauseLayer;
    bool m_recapturePauseWasVisible = false;
    bool m_recapturePauseTouchEnabled = false;
    bool m_recaptureZoomWasHidden = false;
    bool m_recaptureHidPause = false;

    float m_viewWidth = 0.f;
    float m_viewHeight = 0.f;
    float m_initialScale = 1.f;
    float m_minScale = 0.5f;
    float m_maxScale = 4.f;
    std::unordered_set<cocos2d::CCTouch*> m_activeTouches;
    float m_initialDistance = 0.f;
    float m_savedScale = 1.f;
    cocos2d::CCPoint m_touchMidPoint{0, 0};
    bool m_wasZooming = false;
    cocos2d::CCMenuItem* m_activatedItem = nullptr;

    void updatePreviewScale();
    void updatePlayerBtnVisual(CCMenuItemSpriteExtra* btn, bool isHidden);
    void updateHDRBtnVisual(CCMenuItemSpriteExtra* btn, bool on);
    void onRecaptureTimeout(float dt);
    void delayedRecapture(float dt);
    void restoreRecapturePauseState();
    void cancelRecapture();
    void notifyCaptureCanceled();
    void onClose(cocos2d::CCObject*) override;

    void onAcceptBtn(cocos2d::CCObject*);
    void onCancelBtn(cocos2d::CCObject*);
    void onLocalFileBtn(cocos2d::CCObject*);
    void onOpenDownloadsFolder(cocos2d::CCObject*);
    void onLayerEditorBtn(cocos2d::CCObject*);
    void onAssetBrowserBtn(cocos2d::CCObject*);
    void onRecenterBtn(cocos2d::CCObject*);
    void onCycleResolution(cocos2d::CCObject*);
    void updateResBadge();

    cocos2d::CCLabelBMFont* m_resBadgeLabel = nullptr;
    cocos2d::CCNode* m_resBadge = nullptr;

    struct CropRect { int x, y, width, height; };
    CropRect detectBlackBorders();
    void applyCrop(const CropRect& rect);

    static float clampF(float value, float mn, float mx);
    void clampSpritePosition();
    void clampSpritePositionAnimated();
};
