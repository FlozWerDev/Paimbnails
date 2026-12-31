#include "../../../utils/FilesystemPath.hpp"
#include "CapturePreviewPopup.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/BetaUploadWarning.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include <asp/time.hpp>
#include "CaptureLayerEditorPopup.hpp"
#include "CaptureAssetBrowserPopup.hpp"
#include "CaptureUIConstants.hpp"
#include "../../smooth-scroll/services/SmoothScrollController.hpp"
#include "../../thumbnails/services/ThumbnailLoader.hpp"
#include "../../../utils/Localization.hpp"
#include "../services/FramebufferCapture.hpp"
#include <Geode/utils/file.hpp>
#include <Geode/utils/string.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/SimplePlayer.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include "../../../utils/ActivePauseLayer.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include <Geode/binding/FMODAudioEngine.hpp>
#include <filesystem>
#include <fstream>
#include <new>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <algorithm>
#include <cmath>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
CCSize getSpriteLogicalSize(CCSprite* sprite) {
    if (!sprite) return {0.f, 0.f};
    auto size = sprite->getContentSize();
    if (size.width > 0.f && size.height > 0.f) {
        return size;
    }
    if (auto* tex = sprite->getTexture()) {
        return {
            static_cast<float>(tex->getPixelsWide()),
            static_cast<float>(tex->getPixelsHigh())
        };
    }
    return {0.f, 0.f};
}

float computePreviewScale(CCSprite* sprite, float viewWidth, float viewHeight, bool fillMode) {
    auto size = getSpriteLogicalSize(sprite);
    if (viewWidth <= 0.f || viewHeight <= 0.f || size.width <= 0.f || size.height <= 0.f) {
        return 1.f;
    }
    float scaleX = viewWidth / size.width;
    float scaleY = viewHeight / size.height;
    float scale = fillMode ? std::max(scaleX, scaleY) : std::min(scaleX, scaleY);
    if (scale <= 0.f) return 1.f;
    return std::clamp(scale, 0.01f, 64.0f);
}

std::filesystem::path downloadedThumbnailsDir() {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "downloaded_thumbnails";
}
}

float CapturePreviewPopup::clampF(float value, float mn, float mx) {
    return std::max(mn, std::min(mx, value));
}

CapturePreviewPopup* CapturePreviewPopup::create(
    CCTexture2D* texture, int levelID,
    std::shared_ptr<uint8_t> buffer, int width, int height,
    geode::CopyableFunction<void(bool, int, std::shared_ptr<uint8_t>, int, int, std::string, std::string)> callback,
    geode::CopyableFunction<void(bool, bool, CapturePreviewPopup*)> recaptureCallback,
    bool isPlayer1Hidden, bool isPlayer2Hidden, bool isModerator
) {
    if (!texture) return nullptr;
    log::info("[CapturePreview] create: levelID={} size={}x{}", levelID, width, height);

    auto ret = new CapturePreviewPopup();
    ret->m_texture = texture;
    ret->m_levelID = levelID;
    ret->m_buffer  = buffer;
    ret->m_width   = width;
    ret->m_height  = height;
    ret->m_callback          = std::move(callback);
    ret->m_recaptureCallback = std::move(recaptureCallback);
    ret->m_isPlayer1Hidden   = isPlayer1Hidden;
    ret->m_isPlayer2Hidden   = isPlayer2Hidden;
    ret->m_isModerator       = isModerator;

    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CapturePreviewPopup::~CapturePreviewPopup() {
    if (auto* director = CCDirector::get(); director && director->getScheduler()) {
        director->getScheduler()->unscheduleSelector(
            schedule_selector(CapturePreviewPopup::delayedRecapture), this
        );
    }
    m_activeTouches.clear();
}

void CapturePreviewPopup::registerWithTouchDispatcher() {
    // use gettargetprio() so other mod popups stack correctly.
    auto* dispatcher = CCDirector::get()->getTouchDispatcher();
    dispatcher->addTargetedDelegate(this, dispatcher->getTargetPrio() - 1, true);
}

void CapturePreviewPopup::onExit() {
    cancelRecapture();
    notifyCaptureCanceled();
    Popup::onExit();
}

void CapturePreviewPopup::updateContent(CCTexture2D* texture,
    std::shared_ptr<uint8_t> buffer, int width, int height)
{
    if (!texture) return;
    log::debug("[CapturePreview] updateContent: {}x{}", width, height);

    m_texture  = texture;
    m_buffer   = buffer;
    m_width    = width;
    m_height   = height;
    m_isCropped = false;

    if (m_previewSprite) {
        m_previewSprite->removeFromParent();
        m_previewSprite = nullptr;
    }

    m_previewSprite = CCSprite::createWithTexture(m_texture);
    if (!m_previewSprite) return;

    m_previewSprite->setAnchorPoint({0.5f, 0.5f});
    m_previewSprite->setFlipY(false);

    ccTexParams params{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    m_texture->setTexParameters(&params);

    m_previewSprite->setID("preview-sprite"_spr);

    if (m_clippingNode) {
        m_previewSprite->setPosition(
            ccp(m_clippingNode->getContentSize().width / 2,
                m_clippingNode->getContentSize().height / 2));
        m_clippingNode->addChild(m_previewSprite, 10);
        m_wasZooming = false;
        m_activeTouches.clear();
        updatePreviewScale();
    }

    updateResBadge();
}

bool CapturePreviewPopup::init() {
    namespace C = paimon::capture::preview;

    if (!PaimonPopup::init(C::POPUP_WIDTH, C::POPUP_HEIGHT)) return false;

    this->setTitle(Localization::get().getString("preview.title").c_str());
    this->addInfoButton(Localization::get().getString("preview.title"),
        paimon::loc::tx(
            "Revisa la captura antes de subirla. Arrastra para mover y usa la rueda o "
            "pellizco para hacer <cy>zoom</c>.\n"
            "Los botones de la izquierda ocultan jugadores, recortan, activan <co>HDR</c> "
            "y abren el editor de capas o el explorador de assets.\n"
            "A la derecha: <cr>cancelar</c>, descargar, abrir carpeta, recentrar y "
            "<cg>aceptar</c>.",
            "Review the screenshot before uploading. Drag to pan and scroll or "
            "pinch to <cy>zoom</c>.\n"
            "Left buttons toggle players, crop, enable <co>HDR</c>, "
            "and open the layer editor or asset browser.\n"
            "Right buttons: <cr>cancel</c>, download, open folder, recenter, and "
            "<cg>accept</c>."
        ));

    if (m_bgSprite) m_bgSprite->setVisible(false);

    auto content = m_mainLayer->getContentSize();

    if (!m_texture) return false;

    float maxWidth  = content.width  - C::PREVIEW_PAD_X * 2;
    float maxHeight = content.height - C::PREVIEW_PAD_TOP - C::PREVIEW_PAD_BOT;
    m_viewWidth  = maxWidth;
    m_viewHeight = maxHeight;

// use a geometric stencil to avoid conflicts with happytextures/textureldr.
    auto stencil = PaimonDrawNode::create();
    if (!stencil) return false;
    CCPoint rect[4] = { ccp(0,0), ccp(maxWidth,0), ccp(maxWidth,maxHeight), ccp(0,maxHeight) };
    ccColor4F white = {1,1,1,1};
    stencil->drawPolygon(rect, 4, white, 0, white);

    m_clippingNode = CCClippingNode::create(stencil);
    if (!m_clippingNode) return false;
    m_clippingNode->setContentSize({maxWidth, maxHeight});
    m_clippingNode->setAnchorPoint({0.5f, 0.5f});
    m_clippingNode->setPosition(ccp(content.width / 2, content.height / 2 + C::PREVIEW_OFFSET_Y));
    m_clippingNode->setID("preview-clip"_spr);
    m_mainLayer->addChild(m_clippingNode, 1);

    auto clippingBg = CCLayerColor::create(ccc4(0, 0, 0, C::CLIP_BG_ALPHA));
    clippingBg->setContentSize({maxWidth, maxHeight});
    clippingBg->ignoreAnchorPointForPosition(false);
    clippingBg->setAnchorPoint({0.5f, 0.5f});
    clippingBg->setPosition(ccp(maxWidth / 2, maxHeight / 2));
    m_clippingNode->addChild(clippingBg, -1);

    auto border = CCScale9Sprite::create("GJ_square07.png");
    if (border) {
        border->setContentSize({maxWidth + C::BORDER_MARGIN, maxHeight + C::BORDER_MARGIN});
        border->setPosition(ccp(content.width / 2, content.height / 2 + C::PREVIEW_OFFSET_Y));
        border->setID("preview-border"_spr);
        m_mainLayer->addChild(border, 2);
    }

    m_previewSprite = CCSprite::createWithTexture(m_texture);
    if (!m_previewSprite) return false;

    m_previewSprite->setAnchorPoint({0.5f, 0.5f});
    m_previewSprite->setFlipY(false);
    m_previewSprite->setID("preview-sprite"_spr);

    ccTexParams texParams{GL_LINEAR, GL_LINEAR, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE};
    m_texture->setTexParameters(&texParams);

    m_previewSprite->setPosition(ccp(maxWidth / 2, maxHeight / 2));
    m_clippingNode->addChild(m_previewSprite, 10);
    updatePreviewScale();

    {
        float badgeX = content.width / 2 + maxWidth / 2 - 4.f;
        float badgeY = content.height / 2 + C::PREVIEW_OFFSET_Y + maxHeight / 2 - 4.f;

        m_resBadgeLabel = CCLabelBMFont::create("1080p", "bigFont.fnt");
        m_resBadgeLabel->setScale(0.2f);
        m_resBadgeLabel->setAnchorPoint({1.f, 1.f});
        m_resBadgeLabel->setPosition(ccp(badgeX - 2.f, badgeY - 2.f));
        m_resBadgeLabel->setID("res-badge-label"_spr);
        m_mainLayer->addChild(m_resBadgeLabel, 16);

        m_resBadge = nullptr;
        updateResBadge();

        auto badgeMenu = CCMenu::create();
        badgeMenu->setPosition(CCPointZero);
        badgeMenu->setID("res-badge-menu"_spr);

        auto clickArea = CCSprite::create();
        clickArea->setContentSize({50.f, 16.f});
        clickArea->setOpacity(0);
        auto badgeBtn = CCMenuItemSpriteExtra::create(
            clickArea, this, menu_selector(CapturePreviewPopup::onCycleResolution));
        badgeBtn->setContentSize({50.f, 16.f});
        badgeBtn->setAnchorPoint({1.f, 1.f});
        badgeBtn->setPosition(ccp(badgeX, badgeY));
        badgeBtn->setID("res-cycle-btn"_spr);
        badgeMenu->addChild(badgeBtn);
        m_mainLayer->addChild(badgeMenu, 17);
    }

    if (m_closeBtn) {
        float topY  = (content.height / 2 + C::PREVIEW_OFFSET_Y) + (maxHeight / 2);
        float leftX = (content.width - maxWidth) / 2;
        m_closeBtn->setPosition(ccp(leftX - 3.f, topY + 3.f));
    }

    auto normalizeSprite = [](CCSprite* spr, float targetSize) {
        if (!spr) return;
        auto cs = spr->getContentSize();
        float maxDim = std::max(cs.width, cs.height);
        if (maxDim > 0.f) spr->setScale(targetSize / maxDim);
    };

    const float toolbarW = content.width - C::PREVIEW_PAD_X * 2;
    const float toolbarY = C::TOOLBAR_Y + 33.f;

    m_editMenu = CCMenu::create();
    m_editMenu->setID("edit-menu"_spr);

    auto createPlayerSpr = [&](bool isP2) -> CCNode* {
        auto* gm = GameManager::sharedState();
        if (!gm) return nullptr;

        int iconID = gm->m_playerFrame;
        IconType iconType = IconType::Cube;

        if (auto* pl = paimon::getLivePlayLayer()) {
            auto* playerObj = isP2 ? pl->m_player2 : pl->m_player1;
            if (playerObj) {
                if (playerObj->m_isShip) {
                    iconID = gm->m_playerShip;
                    iconType = IconType::Ship;
                } else if (playerObj->m_isBall) {
                    iconID = gm->m_playerBall;
                    iconType = IconType::Ball;
                } else if (playerObj->m_isBird) {
                    iconID = gm->m_playerBird;
                    iconType = IconType::Ufo;
                } else if (playerObj->m_isDart) {
                    iconID = gm->m_playerDart;
                    iconType = IconType::Wave;
                } else if (playerObj->m_isRobot) {
                    iconID = gm->m_playerRobot;
                    iconType = IconType::Robot;
                } else if (playerObj->m_isSpider) {
                    iconID = gm->m_playerSpider;
                    iconType = IconType::Spider;
                } else if (playerObj->m_isSwing) {
                    iconID = gm->m_playerSwing;
                    iconType = IconType::Swing;
                }
            }
        }

        auto* player = SimplePlayer::create(iconID);
        if (!player) return nullptr;
        if (iconType != IconType::Cube) {
            player->updatePlayerFrame(iconID, iconType);
        }
        auto col1 = gm->colorForIdx(isP2 ? gm->m_playerColor2 : gm->m_playerColor);
        auto col2 = gm->colorForIdx(isP2 ? gm->m_playerColor : gm->m_playerColor2);
        player->setColor(col1);
        player->setSecondColor(col2);
        if (gm->m_playerGlow) {
            player->setGlowOutline(gm->colorForIdx(gm->m_playerGlowColor));
        } else {
            player->disableGlowOutline();
        }
        float maxDim = std::max(player->getContentSize().width, player->getContentSize().height);
        if (maxDim > 0) player->setScale(13.5f / maxDim);
        return player;
    };

    auto wrapInCircle = [&](CCSprite* inner, float innerScale = 1.0f) -> CCSprite* {
        auto bg = CCSprite::createWithSpriteFrameName("GJ_plainBtn_001.png");
        if (!bg) return inner;
        float maxDim = std::max(bg->getContentSize().width, bg->getContentSize().height);
        if (maxDim > 0) bg->setScale(C::BTN_TARGET_SIZE / maxDim);
        if (inner) {
            inner->setScale(innerScale);
            inner->setPosition(bg->getContentSize() / 2);
            inner->setAnchorPoint({0.5f, 0.5f});
            bg->addChild(inner, 1);
        }
        return bg;
    };

    {
        auto* p1Player = createPlayerSpr(false);
        auto bg = CCSprite::createWithSpriteFrameName("GJ_plainBtn_001.png");
        if (bg && p1Player) {
            float maxDim = std::max(bg->getContentSize().width, bg->getContentSize().height);
            if (maxDim > 0) bg->setScale(C::BTN_TARGET_SIZE / maxDim);
            p1Player->setPosition(bg->getContentSize() / 2);
            p1Player->setAnchorPoint({0.5f, 0.5f});
            bg->addChild(p1Player, 1);
        }
        auto spr = bg ? static_cast<CCNode*>(bg) : static_cast<CCNode*>(CCSprite::createWithSpriteFrameName("GJ_plainBtn_001.png"));
        m_p1Btn = CCMenuItemSpriteExtra::create(
            spr, this, menu_selector(CapturePreviewPopup::onTogglePlayer1Btn));
        m_p1Btn->setID("p1-toggle"_spr);
        updatePlayerBtnVisual(m_p1Btn, m_isPlayer1Hidden);
        m_editMenu->addChild(m_p1Btn);
    }

    {
        auto* p2Player = createPlayerSpr(true);
        auto bg = CCSprite::createWithSpriteFrameName("GJ_plainBtn_001.png");
        if (bg && p2Player) {
            float maxDim = std::max(bg->getContentSize().width, bg->getContentSize().height);
            if (maxDim > 0) bg->setScale(C::BTN_TARGET_SIZE / maxDim);
            p2Player->setPosition(bg->getContentSize() / 2);
            p2Player->setAnchorPoint({0.5f, 0.5f});
            bg->addChild(p2Player, 1);
        }
        auto spr = bg ? static_cast<CCNode*>(bg) : static_cast<CCNode*>(CCSprite::createWithSpriteFrameName("GJ_plainBtn_001.png"));
        m_p2Btn = CCMenuItemSpriteExtra::create(
            spr, this, menu_selector(CapturePreviewPopup::onTogglePlayer2Btn));
        m_p2Btn->setID("p2-toggle"_spr);
        updatePlayerBtnVisual(m_p2Btn, m_isPlayer2Hidden);
        m_editMenu->addChild(m_p2Btn);
    }

    {
        auto cropSpr = CCSprite::createWithSpriteFrameName("GJ_backBtn_001.png");
        if (!cropSpr) cropSpr = paimon::SpriteHelper::safeCreateWithFrameName("edit_addCBtn_001.png");
        normalizeSprite(cropSpr, C::BTN_TARGET_SIZE);
        auto cropBtn = CCMenuItemSpriteExtra::create(
            cropSpr, this, menu_selector(CapturePreviewPopup::onCropBtn));
        cropBtn->setID("crop-button"_spr);
        m_editMenu->addChild(cropBtn);
    }

// hdr supersamples internally, then downsamples to the same output size.
    {
        m_hdrMode = FramebufferCapture::isHDRMode();
        auto bg = CCSprite::createWithSpriteFrameName("GJ_plainBtn_001.png");
        auto hdrLabel = CCLabelBMFont::create("HDR", "bigFont.fnt");
        if (bg) {
            float maxDim = std::max(bg->getContentSize().width, bg->getContentSize().height);
            if (maxDim > 0) bg->setScale(C::BTN_TARGET_SIZE / maxDim);
            if (hdrLabel && hdrLabel->getContentSize().width > 0) {
                hdrLabel->setScale((bg->getContentSize().width * 0.62f) / hdrLabel->getContentSize().width);
                hdrLabel->setPosition(bg->getContentSize() / 2);
                hdrLabel->setAnchorPoint({0.5f, 0.5f});
                bg->addChild(hdrLabel, 1);
            }
        }
        auto spr = bg ? static_cast<CCNode*>(bg)
                      : static_cast<CCNode*>(CCLabelBMFont::create("HDR", "bigFont.fnt"));
        m_hdrBtn = CCMenuItemSpriteExtra::create(
            spr, this, menu_selector(CapturePreviewPopup::onToggleHDRBtn));
        m_hdrBtn->setID("hdr-button"_spr);
        updateHDRBtnVisual(m_hdrBtn, m_hdrMode);
        m_editMenu->addChild(m_hdrBtn);
    }

    {
        auto innerLayer = paimon::SpriteHelper::safeCreateWithFrameName("GJ_editBtn_001.png");
        auto layerSpr = wrapInCircle(innerLayer, 0.55f);
        auto layerBtn = CCMenuItemSpriteExtra::create(
            layerSpr, this, menu_selector(CapturePreviewPopup::onLayerEditorBtn));
        layerBtn->setID("layers-button"_spr);
        m_editMenu->addChild(layerBtn);
    }

    {
        auto assetBg = paimon::SpriteHelper::safeCreateWithFrameName("GJ_longBtn06_001.png");
        if (!assetBg) assetBg = paimon::SpriteHelper::safeCreateWithFrameName("GJ_plainBtn_001.png");
        if (assetBg) {
            normalizeSprite(assetBg, C::BTN_TARGET_SIZE);
            auto assetBtn = CCMenuItemSpriteExtra::create(
                assetBg, this, menu_selector(CapturePreviewPopup::onAssetBrowserBtn));
            assetBtn->setID("assets-button"_spr);
            m_editMenu->addChild(assetBtn);
        }
    }

    m_editMenu->ignoreAnchorPointForPosition(false);
    m_editMenu->setAnchorPoint({0.f, 0.5f});
    m_editMenu->setContentSize({toolbarW * 0.55f, C::TOOLBAR_HEIGHT});
    m_editMenu->setPosition(ccp(C::PREVIEW_PAD_X, toolbarY));
    m_editMenu->setLayout(
        RowLayout::create()
            ->setGap(C::TOOLBAR_EDIT_GAP)
            ->setAxisAlignment(AxisAlignment::Start)
            ->setCrossAxisAlignment(AxisAlignment::Center)
    );
    m_editMenu->updateLayout();
    m_mainLayer->addChild(m_editMenu, 10);

    m_actionMenu = CCMenu::create();
    m_actionMenu->setID("action-menu"_spr);

    auto cancelSpr = CCSprite::createWithSpriteFrameName("GJ_deleteBtn_001.png");
    if (!cancelSpr) cancelSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_deleteIcon_001.png");
    normalizeSprite(cancelSpr, C::BTN_TARGET_SIZE);
    auto cancelBtn = CCMenuItemSpriteExtra::create(
        cancelSpr, this, menu_selector(CapturePreviewPopup::onCancelBtn));
    cancelBtn->setID("cancel-button"_spr);
    m_actionMenu->addChild(cancelBtn);

    auto downloadSpr = CCSprite::createWithSpriteFrameName("GJ_downloadBtn_001.png");
    if (!downloadSpr) downloadSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_arrow_03_001.png");
    normalizeSprite(downloadSpr, C::BTN_TARGET_SIZE);
    auto downloadBtn = CCMenuItemSpriteExtra::create(
        downloadSpr, this, menu_selector(CapturePreviewPopup::onDownloadBtn));
    downloadBtn->setID("download-button"_spr);
    m_actionMenu->addChild(downloadBtn);

    auto folderInner = paimon::SpriteHelper::safeCreateWithFrameName("gj_folderBtn_001.png");
    auto folderSpr = wrapInCircle(folderInner, 0.55f);
    auto folderBtn = CCMenuItemSpriteExtra::create(
        folderSpr, this, menu_selector(CapturePreviewPopup::onOpenDownloadsFolder));
    folderBtn->setID("downloads-folder-button"_spr);
    m_actionMenu->addChild(folderBtn);

    auto recenterSpr = CCSprite::createWithSpriteFrameName("GJ_zoomInBtn_001.png");
    if (!recenterSpr) recenterSpr = paimon::SpriteHelper::safeCreateWithFrameName("gj_findBtnOff_001.png");
    normalizeSprite(recenterSpr, C::BTN_TARGET_SIZE);
    auto recenterBtn = CCMenuItemSpriteExtra::create(
        recenterSpr, this, menu_selector(CapturePreviewPopup::onRecenterBtn));
    recenterBtn->setID("recenter-button"_spr);
    m_actionMenu->addChild(recenterBtn);

    {
        constexpr float acceptSize = C::BTN_TARGET_SIZE * 1.3f;
        auto okBg = CCSprite::createWithSpriteFrameName("GJ_plainBtn_001.png");
        auto okCheck = paimon::SpriteHelper::safeCreateWithFrameName("GJ_completesIcon_001.png");
        if (!okCheck) okCheck = paimon::SpriteHelper::safeCreateWithFrameName("GJ_checkOn_001.png");
        if (okBg) {
            float maxDim = std::max(okBg->getContentSize().width, okBg->getContentSize().height);
            if (maxDim > 0) okBg->setScale(acceptSize / maxDim);
            if (okCheck) {
                okCheck->setScale(0.65f);
                okCheck->setPosition(okBg->getContentSize() / 2);
                okCheck->setAnchorPoint({0.5f, 0.5f});
                okBg->addChild(okCheck, 1);
            }
        }
        auto okSpr = okBg ? static_cast<CCSprite*>(okBg) : okCheck;
        auto okBtn = CCMenuItemSpriteExtra::create(
            okSpr, this, menu_selector(CapturePreviewPopup::onAcceptBtn));
        okBtn->setID("ok-button"_spr);
        m_actionMenu->addChild(okBtn);
    }

    m_actionMenu->ignoreAnchorPointForPosition(false);
    m_actionMenu->setAnchorPoint({1.f, 0.5f});
    m_actionMenu->setContentSize({toolbarW * 0.45f, C::TOOLBAR_HEIGHT});
    m_actionMenu->setPosition(ccp(content.width - C::PREVIEW_PAD_X, toolbarY));
    m_actionMenu->setLayout(
        RowLayout::create()
            ->setGap(C::TOOLBAR_GAP)
            ->setAxisAlignment(AxisAlignment::End)
            ->setCrossAxisAlignment(AxisAlignment::Center)
    );
    m_actionMenu->updateLayout();
    m_mainLayer->addChild(m_actionMenu, 10);

    this->setTouchEnabled(true);
#if defined(GEODE_IS_WINDOWS)
    this->setMouseEnabled(true);
    this->setKeypadEnabled(true);
#endif

    paimon::markDynamicPopup(this);
    return true;
}

void CapturePreviewPopup::updatePreviewScale() {
    namespace C = paimon::capture::preview;
    if (!m_previewSprite || m_viewWidth < 1.f || m_viewHeight < 1.f) return;

    float scale = computePreviewScale(m_previewSprite, m_viewWidth, m_viewHeight, true);

    m_previewSprite->setScale(scale);
    m_previewSprite->setAnchorPoint({0.5f, 0.5f});

    m_initialScale = scale;
    m_minScale     = scale;
    m_maxScale     = std::max(C::ZOOM_MAX_BASE, scale * C::ZOOM_MAX_MULT);

    if (m_clippingNode) {
        m_previewSprite->setPosition(
            ccp(m_clippingNode->getContentSize().width / 2,
                m_clippingNode->getContentSize().height / 2));
    }
}

void CapturePreviewPopup::updatePlayerBtnVisual(CCMenuItemSpriteExtra* btn, bool isHidden) {
    if (!btn) return;
    auto* node = btn->getNormalImage();
    if (!node) return;
    if (isHidden) {
    node->setVisible(true);
        if (auto* spr = typeinfo_cast<CCSprite*>(node)) {
            spr->setColor({200, 70, 70});
            spr->setOpacity(160);
        }
        auto* children = node->getChildren();
        if (children) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(child)) {
                    rgba->setOpacity(100);
                }
            }
        }
    } else {
        node->setVisible(true);
        if (auto* spr = typeinfo_cast<CCSprite*>(node)) {
            spr->setColor({255, 255, 255});
            spr->setOpacity(255);
        }
        auto* children = node->getChildren();
        if (children) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(child)) {
                    rgba->setOpacity(255);
                }
            }
        }
    }
}

void CapturePreviewPopup::onTogglePlayer1Btn(CCObject* sender) {
    if (!sender) return;
    m_isPlayer1Hidden = !m_isPlayer1Hidden;
    updatePlayerBtnVisual(m_p1Btn, m_isPlayer1Hidden);
    if (paimon::getLivePlayLayer()) {
        recapture();
    } else if (m_recaptureCallback) {
        m_recaptureCallback(m_isPlayer1Hidden, m_isPlayer2Hidden, this);
    } else {
        liveRecapture();
    }
}

void CapturePreviewPopup::onTogglePlayer2Btn(CCObject* sender) {
    if (!sender) return;
    m_isPlayer2Hidden = !m_isPlayer2Hidden;
    updatePlayerBtnVisual(m_p2Btn, m_isPlayer2Hidden);
    if (paimon::getLivePlayLayer()) {
        recapture();
    } else if (m_recaptureCallback) {
        m_recaptureCallback(m_isPlayer1Hidden, m_isPlayer2Hidden, this);
    } else {
        liveRecapture();
    }
}

void CapturePreviewPopup::updateHDRBtnVisual(CCMenuItemSpriteExtra* btn, bool on) {
    if (!btn) return;
    auto* node = btn->getNormalImage();
    auto* spr = typeinfo_cast<CCSprite*>(node);
    if (!spr) return;
    if (on) {
        spr->setColor({120, 255, 140});
        spr->setOpacity(255);
    } else {
        spr->setColor({255, 255, 255});
        spr->setOpacity(150);
    }
}

void CapturePreviewPopup::onToggleHDRBtn(CCObject* sender) {
    if (!sender) return;
    m_hdrMode = !m_hdrMode;
    FramebufferCapture::setHDRMode(m_hdrMode);
    updateHDRBtnVisual(m_hdrBtn, m_hdrMode);


    if (paimon::getLivePlayLayer()) {
        recapture();
    } else if (m_recaptureCallback) {
        m_recaptureCallback(m_isPlayer1Hidden, m_isPlayer2Hidden, this);
    }
}

void CapturePreviewPopup::onRecenterBtn(CCObject*) {
    if (!m_previewSprite) return;
    m_previewSprite->stopAllActions();
    m_previewSprite->setAnchorPoint({0.5f, 0.5f});
    updatePreviewScale();
}

void CapturePreviewPopup::onClose(CCObject* sender) {
    if (m_closed) return;
    Ref<CapturePreviewPopup> keepAlive = this;
    m_closed = true;
    cancelRecapture();
    CaptureLayerEditorPopup::restoreAllLayers();
    CaptureAssetBrowserPopup::restoreAllAssets();

    // resume music only if keybind capture paused it.
    auto* musicPlay = m_musicPlayLayer.get();
    if (m_pausedMusic && musicPlay && musicPlay == paimon::getLivePlayLayer() && !musicPlay->m_isPaused) {
        if (auto* engine = FMODAudioEngine::sharedEngine()) {
            if (engine->m_backgroundMusicChannel) {
                engine->m_backgroundMusicChannel->setPaused(false);
            }
        }
    }

    m_activeTouches.clear();
    m_activatedItem = nullptr;
    m_wasZooming = false;

    // popup::onclose removes the touch delegate.

    notifyCaptureCanceled();
    Popup::onClose(sender);
}

void CapturePreviewPopup::setPausedMusic(bool paused) {
    m_pausedMusic = paused;
    m_musicPlayLayer = paused ? paimon::getLivePlayLayer() : nullptr;
}

void CapturePreviewPopup::notifyCaptureCanceled() {
    if (m_callbackExecuted) return;
    m_callbackExecuted = true;
    if (m_callback) m_callback(false, m_levelID, m_buffer, m_width, m_height, "", "");
}

void CapturePreviewPopup::cancelRecapture() {
    bool const owned = m_recapture.cancel();
    unschedule(schedule_selector(CapturePreviewPopup::delayedRecapture));
    unschedule(schedule_selector(CapturePreviewPopup::onRecaptureTimeout));
    if (!owned) return;
    FramebufferCapture::cancelPending();
    restoreRecapturePauseState();
}

void CapturePreviewPopup::restoreRecapturePauseState() {
    paimon::setCaptureInProgress(false);
    if (paimon::isRuntimeShuttingDown()) {
        m_recaptureHidPause = false;
        m_recapturePauseLayer = nullptr;
        return;
    }
    if (!m_recaptureHidPause) return;

    if (auto* pause = m_recapturePauseLayer.data()) {
        if (auto* play = paimon::getLivePlayLayer(); play && play->m_isPaused && paimon::isPauseLayerOpen(pause)) {
            pause->setVisible(m_recapturePauseWasVisible);
            pause->setTouchEnabled(m_recapturePauseTouchEnabled);
        }
    }
    if (!m_recaptureZoomWasHidden && paimon::isPauseLayerOpen(m_recapturePauseLayer.data())) {
        paimon::setPauseZoomHidden(false);
    }

    m_recaptureHidPause = false;
    m_recapturePauseLayer = nullptr;
}

void CapturePreviewPopup::recapture() {
    if (m_closed || !getParent() || !isRunning()) return;
    if (m_recapture.active() || paimon::isCaptureInProgress() || FramebufferCapture::hasPendingCapture()) {
        PaimonNotify::show(
            Localization::get().getString("layers.recapturing").c_str(),
            NotificationIcon::Warning);
        return;
    }

    auto validation = FramebufferCapture::validateCaptureConditions();
    if (!validation.canCapture) {
        PaimonNotify::show(validation.reason.c_str(), NotificationIcon::Warning);
        return;
    }

    auto* play = paimon::getLivePlayLayer();
    if (!play || !play->m_level || play->m_level->m_levelID != m_levelID) return;
    m_recapturePlayLayer = play;

    this->setVisible(false);
    m_recapture.begin();
    this->scheduleOnce(schedule_selector(CapturePreviewPopup::onRecaptureTimeout),
        paimon::capture::preview::RECAPTURE_TIMEOUT_SEC);

    PauseLayer* pauseLayer = paimon::findOpenPauseLayerInScene();

    if (pauseLayer && !m_recaptureHidPause) {
        m_recapturePauseLayer = pauseLayer;
        m_recapturePauseWasVisible = pauseLayer->isVisible();
        m_recapturePauseTouchEnabled = pauseLayer->isTouchEnabled();
        m_recaptureZoomWasHidden = paimon::isPauseZoomHidden();
        pauseLayer->setVisible(false);
        pauseLayer->setTouchEnabled(false);
        paimon::setPauseZoomHidden(true);
        m_recaptureHidPause = true;
    }

    paimon::setCaptureInProgress(true);

    if (auto* director = CCDirector::get(); director && director->getScheduler()) {
        director->getScheduler()->scheduleSelector(
            schedule_selector(CapturePreviewPopup::delayedRecapture),
            this,
            0.05f,
            0,
            0.0f,
            false
        );
    } else {
        delayedRecapture(0.f);
    }
}

void CapturePreviewPopup::delayedRecapture(float) {
    if (auto* director = CCDirector::get(); director && director->getScheduler()) {
        director->getScheduler()->unscheduleSelector(
            schedule_selector(CapturePreviewPopup::delayedRecapture), this
        );
    }
    if (!m_recapture.active()) return;
    auto* play = m_recapturePlayLayer.get();
    if (m_closed || !getParent() || !isRunning() || !play || play != paimon::getLivePlayLayer()) {
        cancelRecapture();
        return;
    }

    Ref<CapturePreviewPopup> safeRef = this;
    auto const token = m_recapture.token();
    int const levelID = m_levelID;
    bool const hideP1 = m_isPlayer1Hidden;
    bool const hideP2 = m_isPlayer2Hidden;

    FramebufferCapture::requestCapture(levelID,
        [safeRef, token](bool success, CCTexture2D* texture,
               std::shared_ptr<uint8_t> rgbaData, int width, int height) {
            Ref<CCTexture2D> texRef = texture;
            Loader::get()->queueInMainThread(
                [safeRef, token, success, texRef, rgbaData, width, height]() {
                    // A timeout/close may already have handed ownership to a newer request.
                    if (!safeRef->m_recapture.finish(token)) return;
                    if (paimon::isRuntimeShuttingDown()) {
                        safeRef->restoreRecapturePauseState();
                        return;
                    }
                    CCTexture2D* texture = texRef.data();
                    safeRef->unschedule(schedule_selector(CapturePreviewPopup::onRecaptureTimeout));
                    safeRef->restoreRecapturePauseState();
                    auto* play = safeRef->m_recapturePlayLayer.get();
                    if (safeRef->m_closed || !safeRef->getParent() || !safeRef->isRunning()
                        || !play || play != paimon::getLivePlayLayer()) return;
                    if (success && texture && rgbaData) {
                        safeRef->updateContent(texture, rgbaData, width, height);
                    } else {
                        PaimonNotify::show(
                            Localization::get().getString("layers.recapture_error").c_str(),
                            NotificationIcon::Error);
                    }
                    safeRef->setVisible(true);
                });
        },
        nullptr,
        hideP1,
        hideP2
    );
}

void CapturePreviewPopup::onRecaptureTimeout(float) {
    if (!m_recapture.active()) return;
    cancelRecapture();
    if (m_closed || !getParent() || !isRunning()) return;
    this->setVisible(true);
    PaimonNotify::show(Localization::get().getString("layers.recapture_error").c_str(), NotificationIcon::Warning);
}

void CapturePreviewPopup::liveRecapture() {
    auto* pl = paimon::getLivePlayLayer();
    if (pl) {
        recapture();
        return;
    }
}

void CapturePreviewPopup::onAcceptBtn(CCObject* sender) {
    if (!sender || m_closed) return;
    m_callbackExecuted = true;
    ThumbnailLoader::get().invalidateLevel(m_levelID);

    // cache the accepted thumbnail so levelinfolayer shows it pre-upload.
    if (m_buffer && m_width > 0 && m_height > 0) {
        auto loaded = ImageLoadHelper::createFromRGBA(m_buffer.get(), m_width, m_height, false);
        if (loaded.success && loaded.texture) {
            loaded.texture->autorelease();
            ThumbnailLoader::get().updateSessionCache(m_levelID, loaded.texture);
        }
    }

    auto cb = std::move(m_callback);
    auto lid = m_levelID;
    auto buf = m_buffer;
    auto w = m_width;
    auto h = m_height;
    this->onClose(nullptr);

    paimon::showBetaUploadWarningIfNeeded([cb, lid, buf, w, h]() {
        if (cb) cb(true, lid, buf, w, h, "", "");
    });
}

void CapturePreviewPopup::onLayerEditorBtn(CCObject* sender) {
    if (!sender) return;
    auto* editor = CaptureLayerEditorPopup::create(this);
    if (editor) {
        editor->show();
    }
}

void CapturePreviewPopup::onAssetBrowserBtn(CCObject* sender) {
    if (!sender) return;
    auto* browser = CaptureAssetBrowserPopup::create(this);
    if (browser) {
        browser->show();
    }
}

void CapturePreviewPopup::updateResBadge() {
    if (!m_resBadgeLabel) return;

    std::string res = geode::Mod::get()->getSettingValue<std::string>("capture-resolution");
    std::string label;
    ccColor3B color;

    if (res == "4k") {
        label = "4K";
        color = {255, 200, 80};
    } else if (res == "1440p") {
        label = "1440p";
        color = {120, 220, 255};
    } else {
        label = "1080p";
        color = {200, 255, 200};
    }

    if (m_width > 0 && m_height > 0) {
        label += "  " + std::to_string(m_width) + "x" + std::to_string(m_height);
    }

    m_resBadgeLabel->setString(label.c_str());
    m_resBadgeLabel->setColor(color);

    auto labelSize = m_resBadgeLabel->getContentSize() * m_resBadgeLabel->getScale();
    float bgW = labelSize.width + 8.f;
    float bgH = labelSize.height + 5.f;

    auto content = m_mainLayer->getContentSize();
    namespace C = paimon::capture::preview;
    float maxWidth  = content.width  - C::PREVIEW_PAD_X * 2;
    float maxHeight = content.height - C::PREVIEW_PAD_TOP - C::PREVIEW_PAD_BOT;
    float badgeX = content.width / 2 + maxWidth / 2 - 4.f;
    float badgeY = content.height / 2 + C::PREVIEW_OFFSET_Y + maxHeight / 2 - 4.f;

    if (m_resBadge) {
        m_resBadge->removeFromParent();
        m_resBadge = nullptr;
    }

    auto badgeBg = paimon::ui::makeInset({bgW, bgH}, 190, {20, 20, 20});
    if (badgeBg) {
        badgeBg->setAnchorPoint({1.f, 1.f});
        badgeBg->setPosition(ccp(badgeX, badgeY));
        badgeBg->setID("res-badge-bg"_spr);
        m_mainLayer->addChild(badgeBg, 15);
        m_resBadge = badgeBg;
    }

    if (auto* menu = m_mainLayer->getChildByID("res-badge-menu"_spr)) {
        if (auto* btn = menu->getChildByID("res-cycle-btn"_spr)) {
            btn->setContentSize({bgW, bgH});
            btn->setPosition(ccp(badgeX, badgeY));
        }
    }
}

void CapturePreviewPopup::onCycleResolution(CCObject*) {
    std::string current = geode::Mod::get()->getSettingValue<std::string>("capture-resolution");

    std::string next;
    if (current == "1080p")      next = "1440p";
    else if (current == "1440p") next = "4k";
    else                         next = "1080p";

    geode::Mod::get()->setSettingValue<std::string>("capture-resolution", next);

    updateResBadge();

    auto& loc = Localization::get();
    std::string msg = loc.getString("preview.res_changed");
    auto pos = msg.find("{}");
    if (pos != std::string::npos) msg.replace(pos, 2, next);
    PaimonNotify::show(msg.c_str(), NotificationIcon::Info);

// same routing as player/hdr toggles: recapture in-level, owner re-renders outside, else local.
    if (paimon::getLivePlayLayer()) {
        recapture();
    } else if (m_recaptureCallback) {
        m_recaptureCallback(m_isPlayer1Hidden, m_isPlayer2Hidden, this);
    } else {
        liveRecapture();
    }
}

void CapturePreviewPopup::onCancelBtn(CCObject* sender) {
    if (!sender) return;
// onclose fires cancel exactly once after restore/resume; cleanup precedes the caller.
    this->onClose(nullptr);
}

void CapturePreviewPopup::setLocalFileAction(geode::CopyableFunction<void()> action) {
    m_localFileAction = std::move(action);
    if (m_localFileBtn || !m_localFileAction || !m_buttonMenu) return;

    WeakRef<CapturePreviewPopup> self = this;
    m_localFileBtn = paimon::ui::makeButton(
        Localization::get().getString("preview.local_file").c_str(),
        [self] {
            if (auto popup = self.lock()) popup->onLocalFileBtn(popup->m_localFileBtn);
        },
        // fixed width keeps it clear of the centered title in every language.
        paimon::ui::Btn::Cyan, 104.f, 0.55f, "bigFont.fnt");
    if (!m_localFileBtn) return;
    m_localFileBtn->setID("local-file-button"_spr);
    // header row, right side: clear of the centered title and of the info button.
    // m_buttonMenu is already routed by ccTouchBegan.
    m_localFileBtn->setAnchorPoint({1.f, 0.5f});
    m_buttonMenu->addChildAtPosition(m_localFileBtn, Anchor::TopRight, {-40.f, -20.f});
}

void CapturePreviewPopup::onLocalFileBtn(CCObject* sender) {
    if (!sender || m_closed || m_recapture.active() || !m_localFileAction) return;
    auto action = m_localFileAction;
    // closing reports the capture as cancelled, exactly like the X button.
    this->onClose(nullptr);
    // run after this frame so the picker never opens over the closing preview.
    Loader::get()->queueInMainThread([action = std::move(action)]() mutable {
        if (paimon::isRuntimeShuttingDown()) return;
        if (action) action();
    });
}

void CapturePreviewPopup::onCropBtn(CCObject* sender) {
    if (!sender) return;
    if (!m_buffer || m_width <= 0 || m_height <= 0) return;

    if (m_isCropped) {
        PaimonNotify::show(Localization::get().getString("preview.borders_removed").c_str(),
            NotificationIcon::Info);
        return;
    }

    auto cropRect = detectBlackBorders();
    if (cropRect.width == m_width && cropRect.height == m_height) {
        PaimonNotify::show(Localization::get().getString("preview.no_borders").c_str(),
            NotificationIcon::Info);
        return;
    }

    applyCrop(cropRect);
    m_isCropped = true;
    PaimonNotify::show(Localization::get().getString("preview.borders_deleted").c_str(),
        NotificationIcon::Success);
}

CapturePreviewPopup::CropRect CapturePreviewPopup::detectBlackBorders() {
    namespace C = paimon::capture::preview;
    if (!m_buffer || m_width <= 0 || m_height <= 0)
        return {0, 0, m_width, m_height};

    const uint8_t* data = m_buffer.get();

    auto isBlackPixel = [&](int x, int y) -> bool {
        int idx = (y * m_width + x) * 4;
        return data[idx] <= C::CROP_BLACK_THRESHOLD && data[idx+1] <= C::CROP_BLACK_THRESHOLD && data[idx+2] <= C::CROP_BLACK_THRESHOLD;
    };
    auto isBlackLine = [&](int linePos, bool isHorizontal) -> bool {
        int blackCount = 0, totalSamples = 0;
        if (isHorizontal) {
            for (int x = 0; x < m_width; x += C::CROP_SAMPLE_STEP) {
                if (isBlackPixel(x, linePos)) blackCount++;
                totalSamples++;
            }
        } else {
            for (int y = 0; y < m_height; y += C::CROP_SAMPLE_STEP) {
                if (isBlackPixel(linePos, y)) blackCount++;
                totalSamples++;
            }
        }
        return static_cast<float>(blackCount) / totalSamples >= C::CROP_BLACK_PERCENTAGE;
    };

    int top = 0, bottom = m_height - 1, left = 0, right = m_width - 1;
    for (int y = 0; y < m_height / 2; ++y) { if (!isBlackLine(y, true)) { top = y; break; } }
    for (int y = m_height - 1; y >= m_height / 2; --y) { if (!isBlackLine(y, true)) { bottom = y; break; } }
    for (int x = 0; x < m_width / 2; ++x) { if (!isBlackLine(x, false)) { left = x; break; } }
    for (int x = m_width - 1; x >= m_width / 2; --x) { if (!isBlackLine(x, false)) { right = x; break; } }

    int cropW = right - left + 1;
    int cropH = bottom - top + 1;
    float cropRatio = static_cast<float>(cropW * cropH) / (m_width * m_height);
    if (cropRatio < C::CROP_MIN_RATIO || cropRatio > C::CROP_MAX_RATIO) return {0, 0, m_width, m_height};
    return {left, top, cropW, cropH};
}

void CapturePreviewPopup::applyCrop(const CropRect& rect) {
    if (!m_buffer || m_width <= 0 || m_height <= 0) return;
    if (rect.width <= 0 || rect.height <= 0 || rect.x < 0 || rect.y < 0 ||
        rect.x + rect.width > m_width || rect.y + rect.height > m_height) return;
    size_t newSize = static_cast<size_t>(rect.width) * rect.height * 4;
    auto* rawCropped = new (std::nothrow) uint8_t[newSize];
    if (!rawCropped) {
        log::warn("[CapturePreviewPopup] Out of memory cropping {}x{}", rect.width, rect.height);
        return;
    }
    std::shared_ptr<uint8_t> croppedBuffer(rawCropped, std::default_delete<uint8_t[]>());
    const uint8_t* srcData = m_buffer.get();
    uint8_t* dstData = croppedBuffer.get();

    for (int y = 0; y < rect.height; ++y) {
        int srcY = rect.y + y;
        const uint8_t* srcRow = srcData + (srcY * m_width + rect.x) * 4;
        uint8_t* dstRow = dstData + y * rect.width * 4;
        memcpy(dstRow, srcRow, rect.width * 4);
    }

    auto loaded = ImageLoadHelper::createFromRGBA(croppedBuffer.get(), rect.width, rect.height, false);
    if (loaded.success && loaded.texture) {
        loaded.texture->setAntiAliasTexParameters();
        loaded.texture->autorelease();
        updateContent(loaded.texture, croppedBuffer, rect.width, rect.height);
    }
}

void CapturePreviewPopup::onDownloadBtn(CCObject* sender) {
    if (!sender) return;
    if (!m_buffer || m_width <= 0 || m_height <= 0) {
        PaimonNotify::show(Localization::get().getString("preview.no_image").c_str(),
            NotificationIcon::Error);
        return;
    }

    auto downloadDir = downloadedThumbnailsDir();
    std::error_code ec;
    std::filesystem::create_directories(downloadDir, ec);
    if (!std::filesystem::is_directory(downloadDir, ec)) {
        PaimonNotify::show(Localization::get().getString("preview.folder_error").c_str(),
            NotificationIcon::Error);
        return;
    }

    auto now = asp::time::SystemTime::now();
    auto tmBuf = asp::localtime(now.to_time_t());
    std::stringstream ss;
    ss << "thumbnail_" << m_levelID << "_" << std::put_time(&tmBuf, "%Y%m%d_%H%M%S") << ".png";
    auto filePath = downloadDir / ss.str();

    // buffer is never mutated in place, so the worker shares ownership
    // instead of copying 8-33mb on main.
    std::shared_ptr<uint8_t> bufCopy = m_buffer;
    int w = m_width, h = m_height;
    int levelID = m_levelID;

    // imageconverter and std::ofstream keep windows paths unicode-safe.
    paimon::ThreadTracker::get().spawn([bufCopy, w, h, filePath, levelID]() {
        if (ImageConverter::saveRGBAToPNG(bufCopy.get(), w, h, filePath)) {
            geode::Loader::get()->queueInMainThread([filePath, levelID]() {
                if (paimon::isRuntimeShuttingDown()) return;
                PaimonNotify::show(Localization::get().getString("preview.downloaded").c_str(),
                    geode::NotificationIcon::Success);
                ThumbnailLoader::get().invalidateLevel(levelID);
            });
        } else {
            geode::Loader::get()->queueInMainThread([]() {
                if (paimon::isRuntimeShuttingDown()) return;
                PaimonNotify::show(Localization::get().getString("preview.save_error").c_str(),
                    geode::NotificationIcon::Error);
            });
        }
    });
}

void CapturePreviewPopup::onOpenDownloadsFolder(CCObject*) {
    auto downloadDir = downloadedThumbnailsDir();
    std::error_code ec;
    std::filesystem::create_directories(downloadDir, ec);
    if (!std::filesystem::is_directory(downloadDir, ec)) {
        PaimonNotify::show(Localization::get().getString("preview.folder_error").c_str(),
            NotificationIcon::Error);
        return;
    }

#if defined(GEODE_IS_MOBILE)
    geode::utils::clipboard::write(paimon::paths::toUtf8(downloadDir));
    PaimonNotify::show(
        fmt::format(fmt::runtime(paimon::loc::tx("Descargas (ruta copiada): {}", "Downloads (path copied): {}")), paimon::paths::toUtf8(downloadDir)),
        NotificationIcon::Info, 3.0f);
#else
    // openfolder may report false on success, so never show an error here.
    if (!geode::utils::file::openFolder(paimon::paths::toSdkPath(downloadDir))) {
        log::warn("[CapturePreview] openFolder devolvio false para {}",
            paimon::paths::toUtf8(downloadDir));
    }
#endif
}

void CapturePreviewPopup::clampSpritePosition() {
    if (!m_previewSprite || m_viewWidth <= 0 || m_viewHeight <= 0) return;

    float scale   = m_previewSprite->getScale();
    float spriteW = m_previewSprite->getContentSize().width  * scale;
    float spriteH = m_previewSprite->getContentSize().height * scale;

    CCPoint pos    = m_previewSprite->getPosition();
    CCPoint anchor = m_previewSprite->getAnchorPoint();

    float spriteLeft   = pos.x - spriteW * anchor.x;
    float spriteRight  = pos.x + spriteW * (1.f - anchor.x);
    float spriteBottom = pos.y - spriteH * anchor.y;
    float spriteTop    = pos.y + spriteH * (1.f - anchor.y);

    float newX = pos.x, newY = pos.y;

    if (spriteW <= m_viewWidth) {
        newX = m_viewWidth / 2;
    } else {
        if (spriteLeft  > 0)           newX = spriteW * anchor.x;
        if (spriteRight < m_viewWidth) newX = m_viewWidth - spriteW * (1.f - anchor.x);
    }
    if (spriteH <= m_viewHeight) {
        newY = m_viewHeight / 2;
    } else {
        if (spriteBottom > 0)            newY = spriteH * anchor.y;
        if (spriteTop    < m_viewHeight) newY = m_viewHeight - spriteH * (1.f - anchor.y);
    }

    m_previewSprite->setPosition(ccp(newX, newY));
}

void CapturePreviewPopup::clampSpritePositionAnimated() {
    if (!m_previewSprite || m_viewWidth <= 0 || m_viewHeight <= 0) return;

    float scale   = m_previewSprite->getScale();
    float spriteW = m_previewSprite->getContentSize().width  * scale;
    float spriteH = m_previewSprite->getContentSize().height * scale;

    CCPoint pos    = m_previewSprite->getPosition();
    CCPoint anchor = m_previewSprite->getAnchorPoint();

    float spriteLeft   = pos.x - spriteW * anchor.x;
    float spriteRight  = pos.x + spriteW * (1.f - anchor.x);
    float spriteBottom = pos.y - spriteH * anchor.y;
    float spriteTop    = pos.y + spriteH * (1.f - anchor.y);

    float newX = pos.x, newY = pos.y;
    bool needsAnim = false;

    if (spriteW <= m_viewWidth) {
        if (std::abs(newX - m_viewWidth / 2) > 0.5f) { newX = m_viewWidth / 2; needsAnim = true; }
    } else {
        if (spriteLeft  > 0)           { newX = spriteW * anchor.x;                      needsAnim = true; }
        if (spriteRight < m_viewWidth) { newX = m_viewWidth - spriteW * (1.f - anchor.x); needsAnim = true; }
    }
    if (spriteH <= m_viewHeight) {
        if (std::abs(newY - m_viewHeight / 2) > 0.5f) { newY = m_viewHeight / 2; needsAnim = true; }
    } else {
        if (spriteBottom > 0)            { newY = spriteH * anchor.y;                        needsAnim = true; }
        if (spriteTop    < m_viewHeight) { newY = m_viewHeight - spriteH * (1.f - anchor.y); needsAnim = true; }
    }

    if (needsAnim) {
        m_previewSprite->stopAllActions();
        m_previewSprite->runAction(CCEaseBackOut::create(CCMoveTo::create(0.15f, ccp(newX, newY))));
    }
}

bool CapturePreviewPopup::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (m_closed) return false;
    // hidden only during recapture: swallow the touch so it never falls through mid-capture.
    if (!this->isVisible()) return m_recapture.active();

    auto findTouchedItem = [](CCMenu* menu, CCTouch* t) -> CCMenuItem* {
        if (!menu || !menu->isVisible()) return nullptr;
        auto point = menu->convertTouchToNodeSpace(t);
        for (auto* obj : CCArrayExt<CCObject*>(menu->getChildren())) {
            auto item = typeinfo_cast<CCMenuItem*>(obj);
            if (item && item->isVisible() && item->isEnabled() &&
                item->boundingBox().containsPoint(point))
                return item;
        }
        return nullptr;
    };

    if (auto* item = findTouchedItem(m_editMenu, touch)) {
        m_activatedItem = item;
        item->selected();
        return true;
    }
    if (auto* item = findTouchedItem(m_actionMenu, touch)) {
        m_activatedItem = item;
        item->selected();
        return true;
    }

// the resolution badge menu lives on m_mainlayer, not in the toolbars.
    if (auto* badgeMenu = typeinfo_cast<CCMenu*>(m_mainLayer->getChildByID("res-badge-menu"_spr))) {
        if (auto* item = findTouchedItem(badgeMenu, touch)) {
            m_activatedItem = item;
            item->selected();
            return true;
        }
    }

    if (m_buttonMenu && m_buttonMenu->isVisible()) {
        auto point = m_buttonMenu->convertTouchToNodeSpace(touch);
        for (auto* obj : CCArrayExt<CCObject*>(m_buttonMenu->getChildren())) {
            auto item = typeinfo_cast<CCMenuItem*>(obj);
            if (item && item->isVisible() && item->isEnabled() &&
                item->boundingBox().containsPoint(point)) {
                m_activatedItem = item;
                item->selected();
                return true;
            }
        }
    }

    auto nodePos = m_mainLayer->convertToNodeSpace(touch->getLocation());
    auto size    = m_mainLayer->getContentSize();
    if (!CCRect(0, 0, size.width, size.height).containsPoint(nodePos)) return true;

    if (m_activeTouches.size() == 1) {
        auto firstTouch = *m_activeTouches.begin();
        if (firstTouch == touch) return true;

        auto firstLoc  = firstTouch->getLocation();
        auto secondLoc = touch->getLocation();
        m_touchMidPoint   = (firstLoc + secondLoc) / 2.0f;
        m_savedScale      = m_previewSprite ? m_previewSprite->getScale() : m_initialScale;
        m_initialDistance  = firstLoc.getDistance(secondLoc);

        if (m_previewSprite) {
            auto oldAnchor  = m_previewSprite->getAnchorPoint();
            auto worldPos   = m_previewSprite->convertToWorldSpace(ccp(0, 0));
            float newAX = clampF((m_touchMidPoint.x - worldPos.x) / m_previewSprite->getScaledContentSize().width,  0, 1);
            float newAY = clampF((m_touchMidPoint.y - worldPos.y) / m_previewSprite->getScaledContentSize().height, 0, 1);
            m_previewSprite->setAnchorPoint(ccp(newAX, newAY));
            m_previewSprite->setPosition(ccp(
                m_previewSprite->getPositionX() + m_previewSprite->getScaledContentSize().width  * -(oldAnchor.x - newAX),
                m_previewSprite->getPositionY() + m_previewSprite->getScaledContentSize().height * -(oldAnchor.y - newAY)
            ));
        }
    }

    m_activeTouches.insert(touch);
    return true;
}

void CapturePreviewPopup::ccTouchMoved(CCTouch* touch, CCEvent*) {
    if (m_activatedItem) {
        auto* parent = m_activatedItem->getParent();
        if (auto* menu = typeinfo_cast<CCMenu*>(parent)) {
            auto point = menu->convertTouchToNodeSpace(touch);
            if (!m_activatedItem->boundingBox().containsPoint(point)) {
                m_activatedItem->unselected();
                m_activatedItem = nullptr;
            }
        }
        return;
    }

    if (!m_previewSprite) return;

    if (m_activeTouches.size() == 1) {
        auto delta = touch->getDelta();
        m_previewSprite->setPosition(ccp(
            m_previewSprite->getPositionX() + delta.x,
            m_previewSprite->getPositionY() + delta.y));
        clampSpritePosition();
    } else if (m_activeTouches.size() == 2) {
        m_wasZooming = true;
        auto it = m_activeTouches.begin();
        auto firstTouch  = *it; ++it;
        auto secondTouch = *it;

        auto firstLoc  = firstTouch->getLocation();
        auto secondLoc = secondTouch->getLocation();
        auto center    = (firstLoc + secondLoc) / 2.0f;
        float distNow  = std::max(0.1f, firstLoc.getDistance(secondLoc));

        float mult = std::max(0.0001f, m_initialDistance / distNow);
        float zoom = clampF(m_savedScale / mult, m_minScale, m_maxScale);
        m_previewSprite->setScale(zoom);

        auto centerDiff = m_touchMidPoint - center;
        m_previewSprite->setPosition(m_previewSprite->getPosition() - centerDiff);
        m_touchMidPoint = center;
        clampSpritePosition();
    }
}

void CapturePreviewPopup::ccTouchEnded(CCTouch* touch, CCEvent*) {
    if (m_activatedItem) {
        m_activatedItem->unselected();
        m_activatedItem->activate();
        m_activatedItem = nullptr;
        return;
    }

    m_activeTouches.erase(touch);
    if (!m_previewSprite) return;

    if (m_wasZooming && m_activeTouches.size() == 1) {
        float scale = m_previewSprite->getScale();
        if (scale < m_minScale)
            m_previewSprite->runAction(CCEaseSineInOut::create(CCScaleTo::create(0.3f, m_minScale)));
        else if (scale > m_maxScale)
            m_previewSprite->runAction(CCEaseSineInOut::create(CCScaleTo::create(0.3f, m_maxScale)));
        m_wasZooming = false;
    }
    if (m_activeTouches.empty()) clampSpritePositionAnimated();
}

void CapturePreviewPopup::ccTouchCancelled(CCTouch* touch, CCEvent*) {
    if (m_activatedItem) {
        m_activatedItem->unselected();
        m_activatedItem = nullptr;
    }
    m_activeTouches.erase(touch);
    m_wasZooming = false;
    if (m_activeTouches.empty()) clampSpritePosition();
}

bool CapturePreviewPopup::scrollWheel(float x, float y) {
    namespace C = paimon::capture::preview;
    if (!m_previewSprite || !m_previewSprite->getParent()) return true;

    float const steps = paimon::smoothscroll::SmoothScrollController::get()
        .filteredZoomSteps(x, y);
    if (std::abs(steps) < 0.000001f) return true;

    float const baseFactor = steps > 0.f ? C::SCROLL_ZOOM_IN : C::SCROLL_ZOOM_OUT;
    float const zoomFactor = std::pow(baseFactor, std::abs(steps));
    float curScale    = m_previewSprite->getScale();
    float newScale    = clampF(curScale * zoomFactor, m_minScale, m_maxScale);
    if (std::abs(newScale - curScale) < 0.001f) return true;

    auto* parent = m_previewSprite->getParent();
    auto const mousePos = geode::cocos::getMousePos();
    CCPoint focusInParent = parent->convertToNodeSpace(mousePos);
    if (m_viewWidth > 0.f && m_viewHeight > 0.f) {
        focusInParent.x = clampF(focusInParent.x, 0.f, m_viewWidth);
        focusInParent.y = clampF(focusInParent.y, 0.f, m_viewHeight);
    }

    CCPoint position = m_previewSprite->getPosition();
    CCPoint anchor = m_previewSprite->getAnchorPoint();
    CCSize contentSize = m_previewSprite->getContentSize();
    CCPoint anchorOffset = {
        contentSize.width * anchor.x,
        contentSize.height * anchor.y,
    };

    CCPoint localFocus = {
        ((focusInParent.x - position.x) / curScale) + anchorOffset.x,
        ((focusInParent.y - position.y) / curScale) + anchorOffset.y,
    };

    m_previewSprite->setScale(newScale);
    m_previewSprite->setPosition(ccp(
        focusInParent.x - (localFocus.x - anchorOffset.x) * newScale,
        focusInParent.y - (localFocus.y - anchorOffset.y) * newScale
    ));
    clampSpritePosition();
    return true;
}
