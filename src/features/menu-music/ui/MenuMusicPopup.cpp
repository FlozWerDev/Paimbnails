#include "../../../framework/compat/NativeUI.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "MenuMusicPopup.hpp"

#include "components/VinylDisc.hpp"
#include "components/CoverBlurBackground.hpp"
#include "components/CoverHero.hpp"
#include "components/NowPlayingToast.hpp"
#include "MenuMusicLibraryPopup.hpp"
#include "MenuMusicAddPopup.hpp"
#include "MenuMusicPlaylistsPopup.hpp"
#include "ExternalSongsPopup.hpp"
#include "MusicTagsPopup.hpp"
#include "MenuMusicSettingsPopup.hpp"
#include "MashupStudioLayer.hpp"

#include "../services/MenuMusicCopy.hpp"
#include "../services/MenuMusicLibrary.hpp"
#include "../services/MenuMusicPlayer.hpp"
#include "../services/SongCoverCache.hpp"
#include "../services/MenuMusicCoverLog.hpp"

#include "../../menu-loop/services/MenuLoopManager.hpp"
#include "../../menu-loop/services/MenuLoopControl.hpp"
#include "../../menu-loop/ui/NowPlayingCard.hpp"

#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include <cmath>
#include "../../../utils/TextureBudget.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../blur/BlurSystem.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>
#include <Geode/binding/InfoAlertButton.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/MusicDownloadManager.hpp>
#include <Geode/binding/SongInfoObject.hpp>
#include <Geode/binding/Slider.hpp>
#include <Geode/binding/SliderThumb.hpp>
#include <Geode/binding/SliderTouchLogic.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/utils/string.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <system_error>

using namespace geode::prelude;

namespace paimon::menumusic {

static constexpr float kPopupW = 476.f;
static constexpr float kPopupH = 286.f;
static constexpr float kClipInset = 4.f;
static constexpr float kOuterPad = 12.f;
static constexpr float kColGap = 10.f;

static constexpr float kDockY = 29.f;
static constexpr float kDockH = 34.f;
static constexpr float kStageBottom = 54.f;
static constexpr float kStageTop = 250.f;
static constexpr float kStageH = kStageTop - kStageBottom; // 196

static constexpr float kHeroW = 188.f;
static constexpr float kRightColX = kOuterPad + kHeroW + kColGap; // 210
static constexpr float kRightColW = kPopupW - kRightColX - kOuterPad; // 254
static constexpr float kRightColCenterX = kRightColX + kRightColW * 0.5f; // 337

// Right-column stacked cards (64 + 6 + 76 + 6 + 44 = 196 == kStageH).
static constexpr float kInfoCardH = 64.f;
static constexpr float kInfoCardCenterY = kStageTop - kInfoCardH * 0.5f; // 218
static constexpr float kCardGap = 6.f;
static constexpr float kTransportCardH = 76.f;
static constexpr float kTransportCardCenterY = (kStageTop - kInfoCardH - kCardGap) - kTransportCardH * 0.5f; // 142
static constexpr float kActionsCardH = 44.f;
static constexpr float kActionsCardCenterY = kStageBottom + kActionsCardH * 0.5f; // 76

static float fitSpriteToExtent(CCSprite* spr, float targetExtent) {
    if (!spr) return 1.f;
    CCSize const sz = spr->getContentSize();
    float const longest = std::max({sz.width, sz.height, 1.f});
    return targetExtent / longest;
}

static void updateButtonBgIfChanged(ButtonSprite* spr, char const* targetBg) {
    if (!spr || !targetBg) return;
    auto* prevBg = typeinfo_cast<CCString*>(spr->getUserObject("paimon-mm-bg"_spr));
    if (!prevBg || prevBg->m_sString != targetBg) {
        spr->updateBGImage(targetBg);
        spr->setUserObject("paimon-mm-bg"_spr, CCString::create(targetBg));
    }
}

// Add a clean recessed classic GD dark card (square02b_001.png) for layout grouping.
static void addDeckPanel(CCNode* parent, CCPoint center, CCSize sz, GLubyte opacity = 105, int zOrder = 4) {
    if (!parent) return;
    if (auto* card = paimon::SpriteHelper::safeCreateNineSliceFromFile("square02b_001.png")) {
        card->setScaleMultiplier(0.38f);
        card->setContentSize(sz);
        card->setAnchorPoint({0.5f, 0.5f});
        card->setPosition(center);
        card->setColor({0, 0, 0});
        card->setOpacity(opacity);
        parent->addChild(card, zOrder);
    }
}

// use a geometric fallback so the button never has a 0x0 size.
static CCSprite* createIconSpriteWithFallback(
    std::initializer_list<const char*> frames,
    float fallbackSize,
    ccColor4F fallbackColor,
    bool fallbackTriangle = false,
    bool flipX = false
) {
    for (auto* name : frames) {
        if (auto spr = paimon::SpriteHelper::safeCreateWithFrameName(name)) {
            if (flipX) spr->setFlipX(true);
            return spr;
        }
    }
    auto node = CCSprite::create();
    if (!node) return nullptr;
    node->setContentSize({fallbackSize, fallbackSize});

    auto draw = PaimonDrawNode::create();
    if (fallbackTriangle) {
        float x = flipX ? fallbackSize : 0.f;
        float w = flipX ? -fallbackSize : fallbackSize;
        CCPoint verts[3] = {
            ccp(x, 0.f),
            ccp(x, fallbackSize),
            ccp(x + w, fallbackSize / 2.f)
        };
        draw->drawPolygon(verts, 3, fallbackColor, 0, ccc4f(0, 0, 0, 0));
    } else {
        CCPoint r[4] = {
            ccp(0, 0), ccp(fallbackSize, 0),
            ccp(fallbackSize, fallbackSize), ccp(0, fallbackSize)
        };
        draw->drawPolygon(r, 4, fallbackColor, 0, ccc4f(0, 0, 0, 0));
    }
    node->addChild(draw);
    return node;
}

MenuMusicPopup* MenuMusicPopup::create() {
    auto ret = new MenuMusicPopup();
    if (ret && ret->init(kPopupW, kPopupH)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool MenuMusicPopup::init(float width, float height) {
    if (!PaimonPopup::init(width, height)) return false;
    paimon::markDynamicPopup(this);

    MenuMusicLibrary::get().load();
    MenuMusicLibrary::get().syncDownloadedSongsAsync();

    // buildFullscreenBackdrop(); - removed: only keep the popup's internal background

    buildContentClipper();
    buildBlurBackground();
    buildTopBar();
    buildVinyl();
    buildInfoColumn();
    buildModeSelector();
    buildTransport();
    buildSeekBar();
    buildActions();
    buildBottomBar();

    coverlog::info("[MenuMusicCover] popup opened");
    refreshFromState();

    return true;
}

void MenuMusicPopup::onEnterTransitionDidFinish() {
    Popup::onEnterTransitionDidFinish();

    if (coverlog::isEnabled()) {
        static bool s_shownLogHint = false;
        if (!s_shownLogHint) {
            s_shownLogHint = true;
            auto const logPath = paimon::paths::toUtf8(coverlog::logFilePath());
            PaimonNotify::show(
                fmt::format("Cover debug log:\n{}", logPath),
                NotificationIcon::Info,
                4.f
            );
        }
    }

    m_libListenerToken = MenuMusicLibrary::get().addListener([this]() {
        this->onLibraryChanged();
    });
    m_playerListenerToken = MenuMusicPlayer::get().addListener(
        [this](const std::string& trackId) {
            this->onTrackChanged(trackId);
        });

    if (m_needsRefreshOnEnter) {
        m_needsRefreshOnEnter = false;
        refreshFromState();
    }

    auto& player = MenuMusicPlayer::get();
    if (!player.isPaused() && player.currentTrack()) {
        if (m_hero) m_hero->startSpinning();
        if (m_disc) m_disc->startSpinning();
    }

    this->schedule(
        schedule_selector(MenuMusicPopup::pollExternalSong), 0.5f);

    this->schedule(
        schedule_selector(MenuMusicPopup::tickSeekUpdate), 0.06f);

    this->schedule(
        schedule_selector(MenuMusicPopup::pressAndHoldSeek), 0.125f);

    this->schedule(
        schedule_selector(MenuMusicPopup::syncCoverChrome), 1.f);
}

void MenuMusicPopup::onExit() {
    m_playAfterSync = false;
    ++m_fullscreenBlurGen;
    m_fullscreenBlurPending = false;
    ++m_cachedCoverGeneration;
    ++m_coverValidationGeneration;
    m_cachedCoverPending = false;
    m_coverValidationPending = false;
    m_needsRefreshOnEnter = true;
    m_cachedCoverSongID = 0;
    m_cachedCoverPaths.clear();
    m_coverValidationTrack.clear();
    m_coverValidationInput.clear();
    m_validatedCoverPaths.clear();
    SongCoverCache::get().cancelAllPending();
    m_pendingSongCoverID = 0;
    m_failedSongCoverID = 0;
    this->unschedule(schedule_selector(MenuMusicPopup::pollExternalSong));
    this->unschedule(schedule_selector(MenuMusicPopup::tickSeekUpdate));
    this->unschedule(schedule_selector(MenuMusicPopup::pressAndHoldSeek));
    this->unschedule(schedule_selector(MenuMusicPopup::syncCoverChrome));
    if (m_libListenerToken) {
        MenuMusicLibrary::get().removeListener(m_libListenerToken);
        m_libListenerToken = 0;
    }
    if (m_playerListenerToken) {
        MenuMusicPlayer::get().removeListener(m_playerListenerToken);
        m_playerListenerToken = 0;
    }
    Popup::onExit();
}

void MenuMusicPopup::buildContentClipper() {
    auto size = m_mainLayer->getContentSize();

    const float inset = kClipInset;
    const float cornerRadius = 6.f;

    CCSize clipSize{size.width - inset * 2.f, size.height - inset * 2.f};

    auto stencil = paimon::SpriteHelper::createRoundedRectStencil(
        clipSize.width, clipSize.height, cornerRadius);
    m_contentClip = CCClippingNode::create();
    if (!m_contentClip) return;
    m_contentClip->setStencil(stencil);
    m_contentClip->setAlphaThreshold(0.05f);
    m_contentClip->setContentSize(clipSize);
    m_contentClip->setAnchorPoint({0.5f, 0.5f});
    m_contentClip->setPosition({size.width / 2.f, size.height / 2.f});
    m_contentClip->setID("mm-content-clip"_spr);
    m_mainLayer->addChild(m_contentClip, 1);
}

void MenuMusicPopup::buildBlurBackground() {
    if (!m_contentClip) return;
    auto size = m_contentClip->getContentSize();
    m_bg = CoverBlurBackground::create(size);
    if (!m_bg) return;
    m_bg->setAnchorPoint({0.5f, 0.5f});
    m_bg->setPosition(size / 2);
    m_contentClip->addChild(m_bg, 0);
}

void MenuMusicPopup::buildFullscreenBackdrop() {
    // disabled: fullscreen backdrop behind the popup removed per user request.
}

void MenuMusicPopup::applyFullscreenCover(const std::string& coverPath) {
    // disabled: fullscreen backdrop behind the popup removed per user request.
    (void)coverPath;
}

void MenuMusicPopup::buildFullscreenBlur(CCTexture2D* texture, std::uint64_t generation) {
    // disabled: fullscreen backdrop behind the popup removed per user request.
    (void)texture;
    (void)generation;
}

void MenuMusicPopup::buildTopBar() {
    auto size = m_mainLayer->getContentSize();
    float const headerY = size.height - 18.f;

    this->setTitle("Menu Music");
    if (m_title) {
        m_title->setScale(0.74f);
        m_title->setPosition({size.width * 0.5f, headerY});
    }

    // Subtle dark header strip behind title & utility buttons for crisp contrast over blurred covers.
    addDeckPanel(m_mainLayer, {size.width * 0.5f, headerY}, {size.width - kOuterPad * 2.f, 24.f}, 85, 3);

    auto topMenu = CCMenu::create();
    if (!topMenu) return;
    topMenu->setID("top-right-menu"_spr);
    topMenu->setContentSize({84.f, 24.f});
    topMenu->setAnchorPoint({1.f, 0.5f});
    topMenu->ignoreAnchorPointForPosition(false);
    topMenu->setPosition({size.width - kOuterPad - 6.f, headerY});

    constexpr float kUtilIconExtent = 18.f;

    {
        auto infoBtn = InfoAlertButton::create(
            "How Menu Music works",
            "<cj>1.</c> <cg>Add Music</c>: link (YouTube...) or file.\n"
            "<cj>2.</c> <cy>Mode</c>: <cl>Off</c>=vanilla | <cl>All Songs</c>=all | <cl>Playlist</c>=active\n"
            "<cj>3.</c> <cg>My Songs</c> > play any. <cg>Folders</c>=bulk import, <cg>GD</c>=sync GD songs.\n\n"
            "<co>Mashup</co>: top-left button - layer clips and export to GD (custom ID) or any folder.\n"
            "<cy>Actions:</c> hold, fav, block, copy, +List, replay toast.\n"
            "<cy>Hotkeys:</c> <cj>0-9</c> jump | <cj>Ctrl+Left/Right</c> prev/next | <cj>J/L</c> seek | <cj>Ctrl+K</c> songs | <cj>Ctrl+H</c> hold",
            0.56f);
        if (infoBtn) {
            infoBtn->setID("mm-info-btn"_spr);
            topMenu->addChild(infoBtn);
        }
    }

    {
        auto spr = createIconSpriteWithFallback(
            {"GJ_updateBtn_001.png"},
            20.f, ccc4f(1.f, 1.f, 1.f, 1.f));
        if (spr) {
            spr->setScale(fitSpriteToExtent(spr, kUtilIconExtent));
            if (auto btn = CCMenuItemSpriteExtra::create(
                    spr, this, menu_selector(MenuMusicPopup::onReplayToast))) {
                btn->setID("mm-replay-toast-btn"_spr);
                topMenu->addChild(btn);
            }
        }
    }

    {
        auto spr = createIconSpriteWithFallback(
            {"GJ_optionsBtn02_001.png", "GJ_optionsBtn_001.png"},
            20.f, ccc4f(1.f, 1.f, 1.f, 1.f));
        if (spr) {
            spr->setScale(fitSpriteToExtent(spr, kUtilIconExtent));
            if (auto btn = CCMenuItemSpriteExtra::create(
                    spr, this, menu_selector(MenuMusicPopup::onOpenSettings))) {
                btn->setID("mm-settings-btn"_spr);
                topMenu->addChild(btn);
            }
        }
    }

    topMenu->setLayout(RowLayout::create()
        ->setGap(5.f)
        ->setAxisAlignment(AxisAlignment::End)
        ->setCrossAxisAlignment(AxisAlignment::Center)
        ->setDefaultScaleLimits(0.4f, 1.0f));
    topMenu->updateLayout();
    m_mainLayer->addChild(topMenu, 20);

    // Top-left button opening the mashup studio (layered mix editor + export).
    if (auto* mashMenu = CCMenu::create()) {
        mashMenu->setPosition({0.f, 0.f});
        if (auto* mashBtn = paimon::ui::makeButton(
                paimon::loc::tx("Mashup", "Mashup"),
                [this] { this->onOpenMashup(nullptr); },
                paimon::ui::Btn::Pink, 62.f, 0.42f, "bigFont.fnt")) {
            mashBtn->setID("mm-mashup-btn"_spr);
            mashBtn->setPosition({kOuterPad + 2.f + 31.f, headerY});
            mashMenu->addChild(mashBtn);
        }
        m_mainLayer->addChild(mashMenu, 20);
    }
}

void MenuMusicPopup::onOpenSettings(cocos2d::CCObject*) {
    if (auto* popup = MenuMusicSettingsPopup::create()) {
        popup->show();
    }
}

void MenuMusicPopup::buildVinyl() {
    if (!m_contentClip) return;

    // Clean framed turntable showcase card on the left, fully clear of the bottom dock.
    m_hero = CoverHero::create({kHeroW, kStageH}, 0.f);
    if (!m_hero) return;
    m_hero->setAnchorPoint({0.f, 0.f});
    m_hero->setPosition({kOuterPad - kClipInset, kStageBottom - kClipInset});
    m_hero->setID("music-hero"_spr);
    m_contentClip->addChild(m_hero, 5);

    // Keep the play/pause menu outside CCClippingNode so it receives touches cleanly.
    if (auto* disc = m_hero->getDisc()) {
        auto dummy = cocos2d::CCSprite::create();
        if (dummy) {
            dummy->setContentSize(disc->getContentSize());
            auto btn = CCMenuItemSpriteExtra::create(
                dummy, this, menu_selector(MenuMusicPopup::onPlayPause));
            if (btn) {
                btn->setContentSize(disc->getContentSize());
                btn->setAnchorPoint({0.5f, 0.5f});
                CCPoint clipperBL =
                    m_contentClip->getPosition()
                    - CCPoint(m_contentClip->getContentSize().width / 2.f,
                              m_contentClip->getContentSize().height / 2.f);
                btn->setPosition(clipperBL + m_hero->getPosition() + disc->getPosition());

                auto menu = CCMenu::create();
                menu->setContentSize(m_mainLayer->getContentSize());
                menu->setPosition({0.f, 0.f});
                menu->setAnchorPoint({0.f, 0.f});
                menu->ignoreAnchorPointForPosition(false);
                menu->addChild(btn);
                menu->setID("hero-disc-menu"_spr);
                m_mainLayer->addChild(menu, 9);
            }
        }
    }

    m_disc = m_hero ? m_hero->getDisc() : nullptr;

    // Caption sits cleanly along the bottom of the turntable showcase, well above the dock.
    m_coverCaption = CCLabelBMFont::create("", "chatFont.fnt");
    if (m_coverCaption) {
        m_coverCaption->setScale(0.40f);
        m_coverCaption->setAnchorPoint({0.f, 0.f});
        m_coverCaption->setColor({235, 240, 250});
        m_coverCaption->setOpacity(235);
        m_coverCaption->setID("mm-cover-caption"_spr);
        m_coverCaption->setVisible(false);

        auto* btn = CCMenuItemSpriteExtra::create(
            m_coverCaption, this, menu_selector(MenuMusicPopup::onOpenCoverLevel));
        if (btn) {
            btn->setAnchorPoint({0.f, 0.f});
            m_coverCaptionBtn = btn;
            btn->setPosition({kOuterPad + 7.f, kStageBottom + 5.f});

            m_coverCaptionMenu = CCMenu::create();
            m_coverCaptionMenu->setContentSize(m_mainLayer->getContentSize());
            m_coverCaptionMenu->setPosition({0.f, 0.f});
            m_coverCaptionMenu->setAnchorPoint({0.f, 0.f});
            m_coverCaptionMenu->ignoreAnchorPointForPosition(false);
            m_coverCaptionMenu->addChild(btn);
            m_coverCaptionMenu->setID("mm-cover-caption-menu"_spr);
            m_mainLayer->addChild(m_coverCaptionMenu, 10);
        }
    }
}

void MenuMusicPopup::buildInfoColumn() {
    // Card 1: Now Playing track info + Mode Selector (y = 186..250, h = 64).
    addDeckPanel(m_mainLayer, {kRightColCenterX, kInfoCardCenterY}, {kRightColW, kInfoCardH}, 115, 4);

    const float padX = 10.f;
    const float titleBoxW = kRightColW - padX * 2.f;
    const float titleBoxH = 20.f;

    auto titleStencil = paimon::SpriteHelper::createRoundedRectStencil(
        titleBoxW, titleBoxH, 3.f);
    m_trackClip = cocos2d::CCClippingNode::create();
    m_trackClipWidth = titleBoxW;
    if (m_trackClip && titleStencil) {
        m_trackClip->setStencil(titleStencil);
        m_trackClip->setAlphaThreshold(0.05f);
        m_trackClip->setContentSize({titleBoxW, titleBoxH});
        m_trackClip->setAnchorPoint({0.f, 0.5f});
        m_trackClip->setPosition({kRightColX + padX, 236.f});
        m_trackClip->setID("track-clip"_spr);
        m_mainLayer->addChild(m_trackClip, 6);
    }

    m_trackLabel = CCLabelBMFont::create("No track selected", "bigFont.fnt");
    if (m_trackLabel) {
        m_trackLabel->setAnchorPoint({0.f, 0.5f});
        m_trackLabel->setPosition({1.f, titleBoxH / 2.f});
        m_trackLabel->setColor({255, 255, 255});
        m_trackLabel->setID("track-label"_spr);
        m_trackLabel->setScale(0.52f);
        if (m_trackClip) {
            m_trackClip->addChild(m_trackLabel, 1);
        } else {
            m_trackLabel->limitLabelWidth(titleBoxW, 0.52f, 0.30f);
            m_trackLabel->setPosition({kRightColX + padX, 236.f});
            m_mainLayer->addChild(m_trackLabel, 6);
        }
    }

    m_subtitleLabel = CCLabelBMFont::create("", "chatFont.fnt");
    if (m_subtitleLabel) {
        m_subtitleLabel->setScale(0.46f);
        m_subtitleLabel->setColor({185, 212, 242});
        m_subtitleLabel->setAnchorPoint({0.f, 0.5f});
        m_subtitleLabel->setPosition({kRightColX + padX + 1.f, 221.f});
        m_subtitleLabel->setID("subtitle-label"_spr);
        m_mainLayer->addChild(m_subtitleLabel, 6);
    }

    // Subtle hairline separator between track metadata and playback mode selector.
    if (auto* div = PaimonDrawNode::create()) {
        div->drawSegment(
            {kRightColX + padX, 212.f},
            {kRightColX + kRightColW - padX, 212.f},
            0.6f,
            {1.f, 1.f, 1.f, 0.14f}
        );
        m_mainLayer->addChild(div, 5);
    }
}

void MenuMusicPopup::buildTransport() {
    // Card 2: Symmetric Playback Transport + Full-Width Seek Timeline (y = 104..180, h = 76).
    addDeckPanel(m_mainLayer, {kRightColCenterX, kTransportCardCenterY}, {kRightColW, kTransportCardH}, 115, 4);

    auto menu = CCMenu::create();
    menu->setContentSize({kRightColW - 14.f, 40.f});

    const int seekMs = std::clamp<int>(
        static_cast<int>(Mod::get()->getSettingValue<int64_t>("menuLoopSeekAmountMs")),
        100, 30000);
    const int seekSec = std::max(1, (seekMs + 500) / 1000);
    const std::string bkwdLbl = fmt::format("-{}s", seekSec);
    const std::string fwrdLbl = fmt::format("+{}s", seekSec);

    auto makeSkipBtn = [&](const std::string& label, SEL_MenuHandler selector)
        -> CCMenuItemSpriteExtra* {
        auto spr = ButtonSprite::create(
            label.c_str(), 26, true, "bigFont.fnt",
            "GJ_button_04.png", 18.f, 0.38f);
        if (!spr) return nullptr;
        return CCMenuItemSpriteExtra::create(spr, this, selector);
    };

    // 1. Seek backward (-5s)
    m_seekBkwdBtn = makeSkipBtn(bkwdLbl, menu_selector(MenuMusicPopup::onSeekBackward));
    if (m_seekBkwdBtn) {
        m_seekBkwdBtn->setID("seek-bkwd-btn"_spr);
        menu->addChild(m_seekBkwdBtn);
    }

    // 2. Previous track (<)
    {
        auto spr = createIconSpriteWithFallback(
            {"GJ_arrow_02_001.png"},
            20.f, ccc4f(1.f, 1.f, 1.f, 1.f), /*triangle*/true, /*flipx*/false);
        if (spr) {
            spr->setScale(0.62f);
            auto btn = CCMenuItemSpriteExtra::create(
                spr, this, menu_selector(MenuMusicPopup::onPrev));
            if (btn) {
                btn->setID("prev-btn"_spr);
                menu->addChild(btn);
            }
        }
    }

    // 3. Centerpiece Play / Pause
    {
        m_playSprite = createIconSpriteWithFallback(
            {"GJ_playBtn2_001.png", "GJ_playBtn_001.png"},
            30.f, ccc4f(1.f, 1.f, 1.f, 1.f), /*triangle*/true);
        if (!m_playSprite) m_playSprite = CCSprite::create();
        const float playBaseScale = m_playSprite->getContentSize().width > 10.f ? 0.64f : 1.f;
        m_playSprite->setScale(playBaseScale);

        const cocos2d::CCSize playVisual = {
            m_playSprite->getContentSize().width * playBaseScale,
            m_playSprite->getContentSize().height * playBaseScale
        };

        m_playBtn = CCMenuItemSpriteExtra::create(
            m_playSprite, this, menu_selector(MenuMusicPopup::onPlayPause));
        if (m_playBtn) {
            m_playBtn->setID("play-pause-btn"_spr);
            menu->addChild(m_playBtn);

            m_pauseSprite = createIconSpriteWithFallback(
                {"GJ_pauseBtn_001.png", "GJ_pauseEditorBtn_001.png"},
                22.f, ccc4f(1.f, 1.f, 1.f, 1.f), /*triangle*/false);
            if (m_pauseSprite) {
                const auto pauseCS = m_pauseSprite->getContentSize();
                const float pauseRef = std::max(pauseCS.width, pauseCS.height);
                const float playRef = std::max(playVisual.width, playVisual.height);
                if (pauseRef > 0.f) {
                    m_pauseSprite->setScale(playRef / pauseRef * 0.92f);
                }
                const auto btnCS = m_playBtn->getContentSize();
                m_pauseSprite->setAnchorPoint({0.5f, 0.5f});
                m_pauseSprite->setPosition({btnCS.width / 2.f, btnCS.height / 2.f});
                m_pauseSprite->setVisible(false);
                m_playBtn->addChild(m_pauseSprite, 1);
            }
        }
    }

    // 4. Next track (>)
    {
        auto spr = createIconSpriteWithFallback(
            {"GJ_arrow_02_001.png"},
            20.f, ccc4f(1.f, 1.f, 1.f, 1.f), /*triangle*/true, /*flipx*/true);
        if (spr) {
            spr->setScale(0.62f);
            auto btn = CCMenuItemSpriteExtra::create(
                spr, this, menu_selector(MenuMusicPopup::onNext));
            if (btn) {
                btn->setID("next-btn"_spr);
                menu->addChild(btn);
            }
        }
    }

    // 5. Seek forward (+5s)
    m_seekFwrdBtn = makeSkipBtn(fwrdLbl, menu_selector(MenuMusicPopup::onSeekForward));
    if (m_seekFwrdBtn) {
        m_seekFwrdBtn->setID("seek-fwrd-btn"_spr);
        menu->addChild(m_seekFwrdBtn);
    }

    menu->setLayout(RowLayout::create()
        ->setGap(12.f)
        ->setAxisAlignment(AxisAlignment::Center)
        ->setCrossAxisAlignment(AxisAlignment::Center));
    menu->setID("transport-menu"_spr);
    menu->setPosition({kRightColCenterX, 155.f});
    menu->updateLayout();
    m_mainLayer->addChild(menu, 6);
}

void MenuMusicPopup::buildSeekBar() {
    const float padX = 10.f;
    const float colX = kRightColX + padX;
    const float colW = kRightColW - padX * 2.f; // 234
    const float rowY = 120.f;

    m_seekRow = CCNode::create();
    if (!m_seekRow) return;
    m_seekRow->setContentSize({colW, 24.f});
    m_seekRow->setAnchorPoint({0.f, 0.5f});
    m_seekRow->setPosition({colX, rowY});
    m_seekRow->setID("seek-row"_spr);
    m_mainLayer->addChild(m_seekRow, 6);

    const float leftLabelZone = 26.f;
    const float rightLabelZone = 26.f;
    const float labelGap = 6.f;
    const float sliderZoneX = leftLabelZone + labelGap;
    const float sliderZoneW = colW - leftLabelZone - rightLabelZone - labelGap * 2.f; // 170
    const float barY = 12.f;

    static constexpr float kSliderBaseWidth = 215.f;
    const float sliderScale = std::clamp(sliderZoneW / kSliderBaseWidth, 0.35f, 1.2f);

    m_seekSlider = Slider::create(this,
        menu_selector(MenuMusicPopup::onSeekSliderChanged),
        sliderScale);
    if (m_seekSlider) {
        m_seekSlider->setAnchorPoint({0.5f, 0.5f});
        m_seekSlider->setPosition({sliderZoneX + sliderZoneW / 2.f, barY});
        m_seekSlider->setValue(0.f);
        m_seekSlider->setID("seek-slider"_spr);
        // Give the slider priority over the close button and main menu.
        m_seekSlider->setTouchEnabled(true);
        if (m_seekSlider->m_touchLogic) {
            m_seekSlider->m_touchLogic->setTouchPriority(-600);
        }
        m_seekRow->addChild(m_seekSlider, 1);
    }

    m_seekCurLabel = CCLabelBMFont::create("0:00", "chatFont.fnt");
    if (m_seekCurLabel) {
        m_seekCurLabel->setScale(0.45f);
        m_seekCurLabel->setAnchorPoint({1.f, 0.5f});
        m_seekCurLabel->setPosition({leftLabelZone, barY});
        m_seekCurLabel->setColor(paimon::ui::palette::text);
        m_seekRow->addChild(m_seekCurLabel, 2);
    }
    m_seekTotalLabel = CCLabelBMFont::create("0:00", "chatFont.fnt");
    if (m_seekTotalLabel) {
        m_seekTotalLabel->setScale(0.45f);
        m_seekTotalLabel->setAnchorPoint({0.f, 0.5f});
        m_seekTotalLabel->setPosition({sliderZoneX + sliderZoneW + labelGap, barY});
        m_seekTotalLabel->setColor(paimon::ui::palette::muted);
        m_seekRow->addChild(m_seekTotalLabel, 2);
    }
}

void MenuMusicPopup::buildActions() {
    // Card 3: Current Track Quick Actions (y = 54..98, h = 44).
    addDeckPanel(m_mainLayer, {kRightColCenterX, kActionsCardCenterY}, {kRightColW, kActionsCardH}, 115, 4);

    if (auto* lbl = CCLabelBMFont::create("TRACK ACTIONS", "goldFont.fnt")) {
        lbl->setScale(0.32f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({kRightColX + 10.f, 90.f});
        lbl->setColor({245, 220, 145});
        lbl->setOpacity(225);
        lbl->setID("quick-actions-label"_spr);
        m_mainLayer->addChild(lbl, 6);
    }

    auto menu = CCMenu::create();
    if (!menu) return;
    menu->setContentSize({kRightColW - 14.f, 24.f});
    menu->setPosition({kRightColCenterX, 70.f});
    menu->setID("quick-actions-menu"_spr);

    auto addAction = [&](const char* text, int width, const char* bg, SEL_MenuHandler handler,
                         const char* id, ButtonSprite** out = nullptr) {
        auto* spr = ButtonSprite::create(text, width, true, "bigFont.fnt", bg, 18.f, 0.38f);
        if (!spr) return;
        auto* btn = CCMenuItemSpriteExtra::create(spr, this, handler);
        if (!btn) return;
        btn->setID(id);
        menu->addChild(btn);
        if (out) *out = spr;
    };

    addAction("Hold", 38, "GJ_button_04.png", menu_selector(MenuMusicPopup::onHold),
        "hold-action-btn"_spr, &m_holdActionSpr);
    addAction("Fav", 34, "GJ_button_04.png", menu_selector(MenuMusicPopup::onFavorite),
        "favorite-action-btn"_spr, &m_favoriteActionSpr);
    addAction("Block", 42, "GJ_button_04.png", menu_selector(MenuMusicPopup::onBlacklist),
        "blacklist-action-btn"_spr, &m_blacklistActionSpr);
    addAction("Copy", 38, "GJ_button_05.png", menu_selector(MenuMusicPopup::onCopy),
        "copy-action-btn"_spr);
    addAction("+ List", 46, "GJ_button_01.png", menu_selector(MenuMusicPopup::onAddCurrentToPlaylist),
        "playlist-add-action-btn"_spr);

    menu->setLayout(RowLayout::create()
        ->setGap(4.f)
        ->setAxisAlignment(AxisAlignment::Center)
        ->setCrossAxisAlignment(AxisAlignment::Center)
        ->setDefaultScaleLimits(0.45f, 1.f));
    menu->updateLayout();
    m_mainLayer->addChild(menu, 6);
}

void MenuMusicPopup::buildModeSelector() {
    float const modeY = 198.f;

    if (auto* modeLbl = CCLabelBMFont::create("MODE", "goldFont.fnt")) {
        modeLbl->setScale(0.34f);
        modeLbl->setAnchorPoint({0.f, 0.5f});
        modeLbl->setPosition({kRightColX + 10.f, modeY});
        modeLbl->setColor({245, 220, 145});
        modeLbl->setOpacity(225);
        modeLbl->setID("mode-selector-label"_spr);
        m_mainLayer->addChild(modeLbl, 6);
    }

    auto menu = CCMenu::create();
    if (!menu) return;
    float const menuW = kRightColW - 52.f;
    menu->setContentSize({menuW, 22.f});
    menu->setAnchorPoint({1.f, 0.5f});
    menu->ignoreAnchorPointForPosition(false);
    menu->setPosition({kRightColX + kRightColW - 8.f, modeY});
    menu->setID("mode-selector-menu"_spr);

    auto makeModeBtn = [&](const char* text, int width, SEL_MenuHandler handler,
                           const char* id, ButtonSprite** sprOut) {
        auto spr = ButtonSprite::create(text, width, true, "bigFont.fnt",
            "GJ_button_04.png", 17.f, 0.40f);
        if (!spr) return;
        auto btn = CCMenuItemSpriteExtra::create(spr, this, handler);
        if (!btn) return;
        btn->setID(id);
        menu->addChild(btn);
        *sprOut = spr;
    };

    makeModeBtn("Off", 38, menu_selector(MenuMusicPopup::onModeDisabled),
        "mode-off-btn"_spr, &m_modeOffSpr);
    makeModeBtn("All Songs", 68, menu_selector(MenuMusicPopup::onModeLibrary),
        "mode-all-btn"_spr, &m_modeAllSpr);
    makeModeBtn("Playlist", 60, menu_selector(MenuMusicPopup::onModePlaylist),
        "mode-playlist-btn"_spr, &m_modePlaylistSpr);

    menu->setLayout(RowLayout::create()
        ->setGap(5.f)
        ->setAxisAlignment(AxisAlignment::End)
        ->setCrossAxisAlignment(AxisAlignment::Center)
        ->setDefaultScaleLimits(0.4f, 1.0f));
    menu->updateLayout();
    m_mainLayer->addChild(menu, 6);

    updateModeSelector();
}

void MenuMusicPopup::updateModeSelector() {
    const auto mode = MenuMusicLibrary::get().mode();

    auto styleModeBtn = [](ButtonSprite* spr, bool active, char const* activeBg) {
        if (!spr) return;
        updateButtonBgIfChanged(spr, active ? activeBg : "GJ_button_04.png");
        if (spr->m_BGSprite) {
            spr->m_BGSprite->setColor({255, 255, 255});
            spr->m_BGSprite->setOpacity(active ? 255 : 205);
        }
        if (spr->m_label) {
            spr->m_label->setColor(active ? paimon::ui::palette::text : paimon::ui::palette::muted);
            spr->m_label->setOpacity(active ? 255 : 215);
        }
    };

    // A manual queue counts as active custom music and displays as "All Songs".
    styleModeBtn(m_modeOffSpr, mode == PlaybackMode::Disabled, "GJ_button_06.png");
    styleModeBtn(m_modeAllSpr, mode == PlaybackMode::Library || mode == PlaybackMode::Queue, "GJ_button_01.png");
    styleModeBtn(m_modePlaylistSpr, mode == PlaybackMode::Playlist, "GJ_button_02.png");
}

void MenuMusicPopup::buildBottomBar() {
    auto size = m_mainLayer->getContentSize();
    const float dockW = size.width - kOuterPad * 2.f;

    // Dedicated full-width bottom navigation dock, cleanly separated from vinyl & right deck.
    addDeckPanel(m_mainLayer, {size.width * 0.5f, kDockY}, {dockW, kDockH}, 135, 4);

    auto menu = CCMenu::create();
    menu->setContentSize({dockW - 14.f, 28.f});
    menu->setPosition({size.width * 0.5f, kDockY});

    auto makeBtn = [&](const char* text, const char* bg, SEL_MenuHandler handler) -> CCMenuItemSpriteExtra* {
        auto spr = ButtonSprite::create(text, 72, true, "bigFont.fnt", bg, 20.f, 0.44f);
        if (!spr) return nullptr;
        return CCMenuItemSpriteExtra::create(spr, this, handler);
    };

    if (auto b = makeBtn("My Songs", "GJ_button_01.png", menu_selector(MenuMusicPopup::onOpenLibrary))) {
        b->setID("lib-btn"_spr); menu->addChild(b);
    }
    if (auto b = makeBtn("Playlists", "GJ_button_05.png", menu_selector(MenuMusicPopup::onOpenPlaylists))) {
        b->setID("pl-btn"_spr); menu->addChild(b);
    }
    if (auto b = makeBtn("Folders", "GJ_button_05.png", menu_selector(MenuMusicPopup::onOpenExternalSongs))) {
        b->setID("external-btn"_spr); menu->addChild(b);
    }
    if (auto b = makeBtn("Tags", "GJ_button_05.png", menu_selector(MenuMusicPopup::onOpenTags))) {
        b->setID("tags-btn"_spr); menu->addChild(b);
    }
    if (auto b = makeBtn("Add Music", "GJ_button_02.png", menu_selector(MenuMusicPopup::onOpenAdd))) {
        b->setID("add-btn"_spr); menu->addChild(b);
    }

    menu->setLayout(RowLayout::create()
        ->setGap(7.f)
        ->setAxisAlignment(AxisAlignment::Center)
        ->setDefaultScaleLimits(0.5f, 1.0f));
    menu->setID("bottom-menu"_spr);
    menu->updateLayout();
    m_mainLayer->addChild(menu, 6);
}

MenuMusicPopup::DetectedSong MenuMusicPopup::detectActiveSong(bool logResult) const {
    DetectedSong out;

    auto& player = MenuMusicPlayer::get();
    if (auto* t = player.currentTrack()) {
        out.displayName = t->displayName.empty()
            ? paimon::paths::toUtf8(std::filesystem::path(t->audioPath).stem())
            : t->displayName;
        out.artist = t->artist.empty()
            ? (t->source == TrackSource::Downloaded ? "Downloaded track" : "Local track")
            : t->artist;
        out.coverPath = t->coverPath;
        if (!t->coverPath.empty()) out.coverPaths.push_back(t->coverPath);
        out.audioPath = t->audioPath;
        out.isPaimonTrack = true;
        out.hasAnything = true;
        if (out.songID <= 0) {
            if (auto songId = resolveGDSongId(t->audioPath, t->sourceUrl)) {
                out.songID = *songId;
            } else if (logResult) {
                coverlog::warn("[MenuMusicCover] could not resolve songID from paimon track path='{}' sourceUrl='{}'",
                    t->audioPath, t->sourceUrl);
            }
        }
        if (logResult) {
            coverlog::info("[MenuMusicCover] detectActiveSong (paimon) songID={} covers={} path='{}'",
                out.songID, out.coverPaths.size(), out.audioPath);
        }
        if (out.songID > 0) {
            if (auto* mdm = MusicDownloadManager::sharedState()) {
                if (auto* info = mdm->getSongInfoObject(out.songID)) {
                    if (out.displayName.empty() && !info->m_songName.empty()) {
                        out.displayName = info->m_songName;
                    }
                    if (out.artist.empty() && !info->m_artistName.empty()) {
                        out.artist = info->m_artistName;
                    }
                }
            }
        }
        return out;
    }

    auto& loop = paimon::menuloop::MenuLoopManager::get();
    std::string current = resolveActiveMenuMusicPath();
    out.audioPath = current;

    if (current.empty() || isVanillaMenuLoopPath(current)) {
        if (!loop.isOverride()) {
            out.displayName = "Menu Loop (vanilla)";
            out.artist = "by RobTop";
            out.hasAnything = false;
            if (logResult) {
                coverlog::info("[MenuMusicCover] detectActiveSong: vanilla menu loop");
            }
            return out;
        }
        current = loop.getCurrentSong();
        out.audioPath = current;
    }

    std::string resolvedName = loop.getCurrentSongDisplayName();
    auto p = paimon::paths::fromUtf8(current);

    if (out.songID <= 0) {
        if (auto songId = resolveGDSongId(current)) {
            out.songID = *songId;
        } else if (logResult) {
            coverlog::warn("[MenuMusicCover] could not resolve songID from menu path='{}'", current);
        }
    }
    if (logResult) {
        coverlog::info("[MenuMusicCover] detectActiveSong (external) songID={} covers={} path='{}'",
            out.songID, out.coverPaths.size(), out.audioPath);
    }
    if (out.songID > 0) {
        if (auto* mdm = MusicDownloadManager::sharedState()) {
            if (auto* info = mdm->getSongInfoObject(out.songID)) {
                if (out.displayName.empty() && !info->m_songName.empty()) {
                    out.displayName = info->m_songName;
                }
                if (out.artist.empty() && !info->m_artistName.empty()) {
                    out.artist = info->m_artistName;
                }
            }
        }
    }

    if (out.displayName.empty()) {
        out.displayName = !resolvedName.empty()
            ? resolvedName
            : paimon::paths::toUtf8(p.filename());
    }
    if (out.artist.empty()) {
        out.artist = loop.isOverride() ? "Override" : "External track";
    }

    out.hasAnything = !current.empty() && !isVanillaMenuLoopPath(current);
    return out;
}

std::vector<std::string> MenuMusicPopup::resolveCoverPaths(DetectedSong const& detected) {
    auto& cache = SongCoverCache::get();
    if (m_cachedCoverSongID != detected.songID) {
        if (m_cachedCoverSongID > 0) cache.cancelPending(m_cachedCoverSongID);
        m_cachedCoverSongID = detected.songID;
        // show the same song's remembered artwork immediately while the
        // worker revalidates it. Missing files are removed on completion.
        m_cachedCoverPaths = cache.peekCachedCoverPaths(detected.songID);
        m_cachedCoverPending = detected.songID > 0;
        m_pendingSongCoverID = 0;
        m_failedSongCoverID = 0;
        auto generation = ++m_cachedCoverGeneration;
        if (m_cachedCoverPending) {
            WeakRef<MenuMusicPopup> weak = this;
            cache.requestCachedCoversAsync(detected.songID,
                [weak, generation](std::vector<std::string> const& paths, bool) {
                    auto self = weak.lock();
                    if (!self || self->m_cachedCoverGeneration != generation) return;
                    self->m_cachedCoverPending = false;
                    self->m_cachedCoverPaths = paths;
                    self->refreshFromState();
                });
        }
    }
    if (m_coverValidationTrack != detected.audioPath) {
        m_coverValidationTrack = detected.audioPath;
        m_coverValidationInput.clear();
        m_validatedCoverPaths.clear();
        m_coverValidationPending = false;
        ++m_coverValidationGeneration;
    }
    auto candidates = detected.coverPaths;
    if (candidates.empty() && !detected.coverPath.empty()) candidates.push_back(detected.coverPath);
    if (candidates != m_coverValidationInput) {
        m_coverValidationInput = candidates;
        m_validatedCoverPaths.clear();
        m_coverValidationPending = !candidates.empty();
        auto generation = ++m_coverValidationGeneration;
        if (m_coverValidationPending) {
            WeakRef<MenuMusicPopup> weak = this;
            SongCoverCache::validateCoverPathsAsync(std::move(candidates),
                [weak, generation](std::vector<std::string> const& paths, bool) {
                    auto self = weak.lock();
                    if (!self || self->m_coverValidationGeneration != generation) return;
                    self->m_coverValidationPending = false;
                    self->m_validatedCoverPaths = paths;
                    self->refreshFromState();
                });
        }
    }
    if (!m_validatedCoverPaths.empty()) return m_validatedCoverPaths;
    if (m_coverValidationPending) return {};
    if (!m_cachedCoverPaths.empty()) return m_cachedCoverPaths;
    if (m_cachedCoverPending) return {};
    if (detected.songID <= 0 || !Mod::get()->getSavedValue<bool>("menuMusicThumbnailCovers", true)) return {};
    if (m_pendingSongCoverID == detected.songID || m_failedSongCoverID == detected.songID) return {};

    m_pendingSongCoverID = detected.songID;
    auto generation = m_cachedCoverGeneration;
    int requestedSongID = detected.songID;
    WeakRef<MenuMusicPopup> weak = this;
    cache.requestCovers(requestedSongID,
        [weak, generation, requestedSongID](std::vector<std::string> const& paths, bool success) {
            auto self = weak.lock();
            if (!self || self->m_cachedCoverGeneration != generation || self->m_cachedCoverSongID != requestedSongID) return;
            self->m_pendingSongCoverID = 0;
            self->m_failedSongCoverID = success && !paths.empty() ? 0 : requestedSongID;
            if (success) self->m_cachedCoverPaths = paths;
            self->refreshFromState();
        });
    return {};
}

void MenuMusicPopup::updateDetectedTrack(DetectedSong const& detected) {
    if (detected.audioPath != m_lastDetectedPath) {
        m_failedSongCoverID = 0;
    }
    // a negative-cache callback can return immediately and reenter refresh.
    // publish the identity first so that it does not clear the failure again.
    m_lastDetectedPath = detected.audioPath;
}

void MenuMusicPopup::refreshFromState() {
    auto& player = MenuMusicPlayer::get();

    updateModeSelector();

    auto detected = detectActiveSong();
    updateDetectedTrack(detected);

    const std::string displayTitle = detected.displayName.empty()
        ? "No track selected" : detected.displayName;
    const std::string subtitle = detected.hasAnything
        ? detected.artist : "GD's normal music is playing";

    if (m_trackLabel) {
        m_trackLabel->setString(displayTitle.c_str());
        if (m_trackClip && m_trackClipWidth > 0.f) {
            m_trackLabel->setScale(1.f);
            const float available = m_trackClipWidth - 12.f;
            const float rawW = m_trackLabel->getContentSize().width;
            if (rawW > 0.f) {
                const float s = std::clamp(available / rawW, 0.34f, 0.54f);
                m_trackLabel->setScale(s);
            } else {
                m_trackLabel->setScale(0.54f);
            }
        } else {
            m_trackLabel->limitLabelWidth(
                m_mainLayer->getContentSize().width * 0.48f, 0.7f, 0.3f);
        }
    }
    if (m_subtitleLabel) {
        m_subtitleLabel->setString(subtitle.c_str());
        m_subtitleLabel->limitLabelWidth(kRightColW - 20.f, 0.48f, 0.30f);
    }

    applyCovers(resolveCoverPaths(detected));

    const bool isActivePlaying = detected.hasAnything && !player.isPaused() &&
        (!detected.isPaimonTrack || player.isActuallyPlaying());

    if (m_hero) {
        m_hero->setPausedAppearance(!isActivePlaying);
    }
    if (m_disc) {
        if (isActivePlaying) {
            m_disc->startSpinning();
        } else {
            m_disc->stopSpinning();
        }
    }

    const bool showPause = isActivePlaying;
    if (m_playSprite) m_playSprite->setVisible(!showPause);
    if (m_pauseSprite) m_pauseSprite->setVisible(showPause);

    auto styleToggleAction = [](ButtonSprite* spr, bool active, char const* activeBg, ccColor3B activeLabelColor) {
        if (!spr) return;
        updateButtonBgIfChanged(spr, active ? activeBg : "GJ_button_04.png");
        if (spr->m_BGSprite) {
            spr->m_BGSprite->setColor({255, 255, 255});
            spr->m_BGSprite->setOpacity(active ? 255 : 205);
        }
        if (spr->m_label) {
            spr->m_label->setColor(active ? activeLabelColor : paimon::ui::palette::muted);
            spr->m_label->setOpacity(active ? 255 : 220);
        }
    };
    auto* track = player.currentTrack();
    styleToggleAction(m_holdActionSpr, !player.heldTrackId().empty(), "GJ_button_02.png", paimon::ui::palette::text);
    styleToggleAction(m_favoriteActionSpr, track && track->favorite, "GJ_button_03.png", paimon::ui::palette::gold);
    styleToggleAction(m_blacklistActionSpr, track && track->blacklisted, "GJ_button_06.png", paimon::ui::palette::text);
}

void MenuMusicPopup::applyCovers(std::vector<std::string> const& coverPaths) {
    if (coverPaths == m_activeCoverPaths) {
        updateCoverCaption();
        return;
    }
    m_activeCoverPaths = coverPaths;

    if (m_hero) {
        m_hero->setCoversFromPaths(coverPaths);
    }

    std::string chromePath = coverPaths.empty()
        ? std::string{}
        : (m_hero ? m_hero->getCurrentCoverPath() : coverPaths.front());

    if (m_bg) m_bg->setCoverFromPath(chromePath);
    if (m_disc) m_disc->setCoverFromPath(chromePath);
    applyFullscreenCover(chromePath);
    m_lastChromeCoverPath = chromePath;

    updateCoverCaption();
}

void MenuMusicPopup::updateCoverCaption() {
    if (!m_coverCaption) return;

    m_coverLevelID = 0;
    m_coverLevelName.clear();

    std::string current = m_hero ? m_hero->getCurrentCoverPath() : std::string{};
    auto detected = detectActiveSong(false);
    if (current.empty() || detected.songID <= 0) {
        m_coverCaption->setVisible(false);
        return;
    }

    for (auto const& entry : SongCoverCache::get().peekCachedCoverEntries(detected.songID)) {
        if (entry.path == current) {
            m_coverLevelID = entry.levelID;
            m_coverLevelName = entry.name;
            break;
        }
    }

    if (m_coverLevelID <= 0) {
        m_coverCaption->setVisible(false);
        return;
    }

    std::string label = m_coverLevelName.empty()
        ? fmt::format(fmt::runtime(paimon::loc::tx("Miniatura de nivel #{}", "Level #{} thumbnail")), m_coverLevelID)
        : fmt::format(fmt::runtime(paimon::loc::tx("Miniatura de: {}", "Thumbnail: {}")), m_coverLevelName);
    m_coverCaption->setString(label.c_str());
    m_coverCaption->limitLabelWidth(kHeroW - 14.f, 0.40f, 0.26f);

    // only clickable when the level is already in memory; keeps the caption cheap.
    bool clickable = false;
    if (auto* glm = GameLevelManager::get()) {
        clickable = glm->getSavedLevel(m_coverLevelID) != nullptr;
    }
    m_coverCaption->setColor(clickable ? ccColor3B{150, 220, 255} : ccColor3B{235, 235, 245});
    if (m_coverCaptionBtn) m_coverCaptionBtn->setEnabled(clickable);
    m_coverCaption->setVisible(true);
}

void MenuMusicPopup::onOpenCoverLevel(CCObject*) {
    if (m_coverLevelID <= 0) return;
    auto* glm = GameLevelManager::get();
    if (!glm) return;
    auto* level = glm->getSavedLevel(m_coverLevelID);
    if (!level) return;

    auto* scene = CCScene::create();
    if (!scene) return;
    auto* layer = paimon::compat::createLevelInfoLayer(level, false);
    if (!layer) return;
    scene->addChild(layer);
    CCDirector::get()->pushScene(CCTransitionFade::create(0.4f, scene));
}

void MenuMusicPopup::syncCoverChrome(float) {
    if (!m_hero || m_activeCoverPaths.size() <= 1) return;

    std::string current = m_hero->getCurrentCoverPath();
    if (current.empty() || current == m_lastChromeCoverPath) return;

    m_lastChromeCoverPath = current;
    if (m_bg) m_bg->setCoverFromPath(current);
    if (m_disc) m_disc->setCoverFromPath(current);
    applyFullscreenCover(current);
    updateCoverCaption();
}

void MenuMusicPopup::onTrackChanged(const std::string&) { refreshFromState(); }
void MenuMusicPopup::onLibraryChanged() {
    finishPendingPlayback();
    refreshFromState();
}

void MenuMusicPopup::finishPendingPlayback() {
    if (!m_playAfterSync || MenuMusicLibrary::get().isSyncingDownloadedSongs()) return;
    m_playAfterSync = false;
    onModeLibrary(nullptr);
}

void MenuMusicPopup::pollExternalSong(float) {
    finishPendingPlayback();
    auto detected = detectActiveSong(false);
    if (detected.audioPath == m_lastDetectedPath) {
        if (m_coverValidationPending || m_cachedCoverPending) return;
        if (!detected.coverPaths.empty() || detected.songID <= 0) return;
        if (m_pendingSongCoverID == detected.songID) return;
        if (m_failedSongCoverID == detected.songID) return;
    }

    refreshFromState();
}

void MenuMusicPopup::onPlayPause(CCObject*) {
    if (m_playAfterSync) { m_playAfterSync = false; return; }
    auto& player = MenuMusicPlayer::get();
    if (auto* current = player.currentTrack()) {
        if (player.isPaused()) {
            player.ensureAudible(true);
            player.resume();
            if (!player.isActuallyPlaying()) {
                player.playSpecific(current->id, true);
            }
        } else if (!player.isActuallyPlaying()) {
            player.ensureAudible(true);
            player.playSpecific(current->id, true);
        } else {
            player.pause();
        }
        refreshFromState();
        return;
    }

    auto detected = detectActiveSong();
    if (detected.hasAnything) {
        if (player.isPaused()) {
            player.ensureAudible(true);
            player.resume();
        } else {
            player.pause();
        }
        refreshFromState();
        return;
    }
    auto& lib = MenuMusicLibrary::get();
    if (!lib.hasTracks()) {
        if (lib.isSyncingDownloadedSongs()) { m_playAfterSync = true; return; }
        Notification::create("Your music library is empty - use 'Add Music' first.",
            NotificationIcon::Info)->show();
        return;
    }
    player.ensureAudible(true);
    if (lib.mode() == PlaybackMode::Disabled) lib.setMode(PlaybackMode::Library);
    if (!player.playNext()) {
        Notification::create("No available playable songs in your library.", NotificationIcon::Warning)->show();
    }
    refreshFromState();
}

void MenuMusicPopup::onPrev(CCObject*) {
    auto& player = MenuMusicPlayer::get();
    player.ensureAudible(true);
    if (player.isManagingPlayback()) {
        if (player.playPrevious()) return;
        Notification::create("No previous track in history.", NotificationIcon::Info)->show();
        return;
    }
    paimon::menuloop::MenuLoopControl::previousSong();
    refreshFromState();
}

void MenuMusicPopup::onNext(CCObject*) {
    auto& lib = MenuMusicLibrary::get();
    auto& player = MenuMusicPlayer::get();
    player.ensureAudible(true);
    if (lib.mode() == PlaybackMode::Disabled) {
        paimon::menuloop::MenuLoopControl::shuffleSong();
        refreshFromState();
        return;
    }
    if (!player.playNext()) {
        Notification::create("No available songs in this mode.", NotificationIcon::Warning)->show();
    }
}

void MenuMusicPopup::onShuffle(CCObject*) {
    onNext(nullptr);
}

void MenuMusicPopup::onModeLibrary(CCObject*) {
    auto& lib = MenuMusicLibrary::get();
    if (!lib.hasTracks()) {
        if (lib.isSyncingDownloadedSongs()) { m_playAfterSync = true; return; }
        Notification::create("Your library is empty - press 'Add Music' first.",
            NotificationIcon::Info)->show();
        return;
    }
    auto& player = MenuMusicPlayer::get();
    player.ensureAudible(true);
    player.setMode(PlaybackMode::Library, true);
    if (!player.currentTrack()) {
        Notification::create("No available playable songs in your library.", NotificationIcon::Warning)->show();
    }
    refreshFromState();
}
void MenuMusicPopup::onModePlaylist(CCObject*) {
    m_playAfterSync = false;
    auto& lib = MenuMusicLibrary::get();
    if (lib.playlists().empty()) {
        Notification::create("Create a playlist first (Playlists button).",
            NotificationIcon::Warning)->show();
        return;
    }
    if (lib.activePlaylistId().empty()) {
        lib.setActivePlaylistId(lib.playlists().front().id);
    }
    auto& player = MenuMusicPlayer::get();
    player.ensureAudible(true);
    player.setMode(PlaybackMode::Playlist, true);
    if (!player.currentTrack()) {
        Notification::create("No available playable songs in this playlist.", NotificationIcon::Warning)->show();
    }
    refreshFromState();
}
void MenuMusicPopup::onModeDisabled(CCObject*) {
    m_playAfterSync = false;
    MenuMusicPlayer::get().setMode(PlaybackMode::Disabled, false);
    refreshFromState();
}

void MenuMusicPopup::onOpenLibrary(CCObject*) {
    if (auto p = MenuMusicLibraryPopup::create()) p->show();
}
void MenuMusicPopup::onOpenPlaylists(CCObject*) {
    if (auto p = MenuMusicPlaylistsPopup::create()) p->show();
}
void MenuMusicPopup::onOpenExternalSongs(CCObject*) {
    if (auto* popup = ExternalSongsPopup::create()) popup->show();
}
void MenuMusicPopup::onOpenTags(CCObject*) {
    if (auto* popup = MusicTagsPopup::create()) popup->show();
}
void MenuMusicPopup::onOpenAdd(CCObject*) {
    if (auto p = MenuMusicAddPopup::create()) p->show();
}
void MenuMusicPopup::onOpenMashup(CCObject*) {
    MashupStudioLayer::open();
}

void MenuMusicPopup::onHold(CCObject*) {
    auto& player = MenuMusicPlayer::get();
    if (player.isManagingPlayback()) {
        const bool hadHeldTrack = !player.heldTrackId().empty();
        if (!player.swapHeldTrack()) {
            Notification::create("Hold needs another available song.", NotificationIcon::Info)->show();
        } else {
            Notification::create(
                hadHeldTrack ? "Song swapped with the held track."
                             : "Song held. Playing another one.",
                NotificationIcon::Success)->show();
        }
    } else {
        paimon::menuloop::MenuLoopControl::holdSong();
    }
    refreshFromState();
}

void MenuMusicPopup::onFavorite(CCObject*) {
    auto& player = MenuMusicPlayer::get();
    if (auto* track = player.currentTrack()) {
        const bool favorite = !track->favorite;
        const std::string name = track->displayName;
        MenuMusicLibrary::get().setFavorite(track->id, favorite);
        Notification::create(
            fmt::format("{} {}", favorite ? "Favorited" : "Unfavorited", name),
            favorite ? NotificationIcon::Success : NotificationIcon::Info)->show();
    } else {
        paimon::menuloop::MenuLoopControl::favoriteSong();
    }
    refreshFromState();
}

void MenuMusicPopup::onBlacklist(CCObject*) {
    auto& player = MenuMusicPlayer::get();
    if (auto* track = player.currentTrack()) {
        const std::string id = track->id;
        const std::string name = track->displayName;
        MenuMusicLibrary::get().setBlacklisted(id, true);
        if (!player.playNext()) player.setMode(PlaybackMode::Disabled, false);
        Notification::create(fmt::format("Blocked {}", name), NotificationIcon::Success)->show();
    } else {
        paimon::menuloop::MenuLoopControl::blacklistSong();
    }
    refreshFromState();
}

void MenuMusicPopup::onCopy(CCObject*) {
    paimon::menuloop::MenuLoopControl::copySong();
}

void MenuMusicPopup::onAddCurrentToPlaylist(CCObject*) {
    auto& lib = MenuMusicLibrary::get();
    if (lib.playlists().empty()) {
        Notification::create("Create a playlist first.", NotificationIcon::Info)->show();
        if (auto* popup = MenuMusicPlaylistsPopup::create()) popup->show();
        return;
    }

    std::string trackId;
    if (auto* track = MenuMusicPlayer::get().currentTrack()) {
        trackId = track->id;
    } else {
        auto path = resolveActiveMenuMusicPath();
        if (path.empty()) {
            Notification::create("No custom song is playing.", NotificationIcon::Info)->show();
            return;
        }
        if (auto* existing = lib.findTrackByAudioPath(path)) {
            trackId = existing->id;
        } else {
            MusicTrack track;
            track.id = lib.generateId("active");
            track.audioPath = path;
            track.displayName = fallbackPathLabel(
                path, paimon::menuloop::MenuLoopManager::get().getCurrentSongDisplayName());
            track.source = TrackSource::Local;
            track.addedUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            trackId = track.id;
            lib.addTrack(track);
        }
    }

    const std::string playlistId = lib.activePlaylistId().empty()
        ? lib.playlists().front().id
        : lib.activePlaylistId();
    lib.addTrackToPlaylist(playlistId, trackId);
    auto* playlist = lib.findPlaylist(playlistId);
    Notification::create(
        fmt::format("Added to {}", playlist ? playlist->name : "playlist"),
        NotificationIcon::Success)->show();
}

void MenuMusicPopup::onReplayToast(CCObject*) {
    auto* scene = CCDirector::get()->getRunningScene();
    if (!scene) return;
    if (MenuMusicPlayer::get().currentTrack()) {
        NowPlayingToast::showForCurrent(scene);
    } else {
        paimon::menuloop::NowPlayingCard::showForCurrentSong(scene);
    }
}

void MenuMusicPopup::onSeekBackward(CCObject*) {
    if (!Mod::get()->getSettingValue<bool>("menuLoopShowPlaybackProgress")) return;
    paimon::menuloop::MenuLoopControl::skipBackward();
}

void MenuMusicPopup::onSeekForward(CCObject*) {
    if (!Mod::get()->getSettingValue<bool>("menuLoopShowPlaybackProgress")) return;
    paimon::menuloop::MenuLoopControl::skipForward();
}

void MenuMusicPopup::onSeekSliderChanged(CCObject*) {
    if (!m_seekSlider) return;
    if (!Mod::get()->getSettingValue<bool>("menuLoopShowPlaybackProgress")) return;

    m_seekSliderDragging = true;

    auto* thumb = m_seekSlider->getThumb();
    const float v = thumb ? thumb->getValue() : m_seekSlider->getValue();
    const int pct = static_cast<int>(std::round(std::clamp(v, 0.f, 1.f) * 100.f));
    paimon::menuloop::MenuLoopControl::setSongPercentage(pct);
}

 // hold -/+ to repeat seek after 0.5 s, then every 0.125 s.
void MenuMusicPopup::pressAndHoldSeek(float dt) {
    m_seekHoldTime += dt;
    if (!m_seekFwrdBtn || !m_seekBkwdBtn) {
        m_seekHoldTime = 0.f;
        return;
    }
    if (m_seekHoldTime < 0.5f) return;

    if (m_seekFwrdBtn->isSelected() && m_seekFwrdBtn->isVisible()
        && m_seekFwrdBtn->isEnabled()) {
        this->onSeekForward(m_seekFwrdBtn);
    } else if (m_seekBkwdBtn->isSelected() && m_seekBkwdBtn->isVisible()
               && m_seekBkwdBtn->isEnabled()) {
        this->onSeekBackward(m_seekBkwdBtn);
    } else {
        m_seekHoldTime = 0.f;
    }
}

void MenuMusicPopup::tickSeekUpdate(float) {
    const bool show = Mod::get()->getSettingValue<bool>("menuLoopShowPlaybackProgress");
    if (m_seekRow) m_seekRow->setVisible(show);
    if (m_seekBkwdBtn) {
        m_seekBkwdBtn->setEnabled(show);
        m_seekBkwdBtn->setOpacity(show ? 255 : 110);
    }
    if (m_seekFwrdBtn) {
        m_seekFwrdBtn->setEnabled(show);
        m_seekFwrdBtn->setOpacity(show ? 255 : 110);
    }
    if (!show) return;

    auto* fmod = FMODAudioEngine::sharedEngine();
    if (!fmod || !fmod->m_backgroundMusicChannel) return;

    auto& loop = paimon::menuloop::MenuLoopManager::get();
    const std::string& current = loop.getCurrentSong();

    auto resetVisuals = [&]() {
        if (m_seekCurLabel) m_seekCurLabel->setString("--:--");
        if (m_seekTotalLabel) m_seekTotalLabel->setString("--:--");
        if (m_seekSlider && !m_seekSliderDragging) m_seekSlider->setValue(0.f);
    };

    if (fmod->getActiveMusic(0) != current) { resetVisuals(); return; }

    const int pos = static_cast<int>(fmod->getMusicTimeMS(0));
    const int total = fmod->getMusicLengthMS(0);
    if (total <= 0) { resetVisuals(); return; }

    const float ratio = std::clamp(
        static_cast<float>(pos) / static_cast<float>(total), 0.f, 1.f);

    if (m_seekSlider) {
        if (m_seekSliderDragging) {
            auto* thumb = m_seekSlider->getThumb();
            const float thumbVal = thumb ? thumb->getValue() : m_seekSlider->getValue();
            if (std::abs(thumbVal - ratio) < 0.02f) {
                m_seekSliderDragging = false;
            }
        } else {
            m_seekSlider->setValue(ratio);
        }
    }

    auto fmtTime = [](int ms) {
        int secs = ms / 1000;
        return fmt::format("{}:{:02}", secs / 60, secs % 60);
    };
    if (m_seekCurLabel) m_seekCurLabel->setString(fmtTime(pos).c_str());
    if (m_seekTotalLabel) m_seekTotalLabel->setString(fmtTime(total).c_str());

    if (auto* track = MenuMusicPlayer::get().currentTrack();
        track && total > 0 && track->durationMs != total) {
        auto updated = *track;
        updated.durationMs = total;
        MenuMusicLibrary::get().updateTrack(updated);
    }
}

void MenuMusicPopup::keyDown(cocos2d::enumKeyCodes key, double p1) {
    using cocos2d::enumKeyCodes;
    if (key == enumKeyCodes::KEY_Escape) { this->onClose(nullptr); return; }
    if (key == enumKeyCodes::KEY_Space) return;

    const bool shortcutsEnabled =
        Mod::get()->getSettingValue<bool>("menuLoopEnableKeyboardShortcuts");
    if (!shortcutsEnabled) { Popup::keyDown(key, p1); return; }

#ifdef GEODE_IS_DESKTOP
    auto* kd = cocos2d::CCKeyboardDispatcher::get();
    if (!kd) { Popup::keyDown(key, p1); return; }
    const bool isShift = kd->getShiftKeyPressed();
#ifdef GEODE_IS_MACOS
    const bool ctrlOrCmd = kd->getCommandKeyPressed();
#else
    const bool ctrlOrCmd = kd->getControlKeyPressed();
#endif

    if (key >= enumKeyCodes::KEY_Zero && key <= enumKeyCodes::KEY_Nine) {
        int pct = 10 * (static_cast<int>(key) - static_cast<int>(enumKeyCodes::KEY_Zero));
        paimon::menuloop::MenuLoopControl::setSongPercentage(pct);
        return;
    }
    if (key >= enumKeyCodes::KEY_NumPad0 && key <= enumKeyCodes::KEY_NumPad9) {
        int pct = 10 * (static_cast<int>(key) - static_cast<int>(enumKeyCodes::KEY_NumPad0));
        paimon::menuloop::MenuLoopControl::setSongPercentage(pct);
        return;
    }
    if (ctrlOrCmd && key == enumKeyCodes::KEY_R) {
        paimon::menuloop::MenuLoopControl::setSongPercentage(0);
        return;
    }
    if ((ctrlOrCmd && key == enumKeyCodes::KEY_S) ||
        (isShift && key == enumKeyCodes::KEY_N) ||
        (ctrlOrCmd && (key == enumKeyCodes::KEY_ArrowRight || key == enumKeyCodes::KEY_Right))) {
        onShuffle(nullptr);
        refreshFromState();
        return;
    }
    if ((isShift && key == enumKeyCodes::KEY_P) ||
        (ctrlOrCmd && (key == enumKeyCodes::KEY_ArrowLeft || key == enumKeyCodes::KEY_Left))) {
        onPrev(nullptr);
        refreshFromState();
        return;
    }
    if (ctrlOrCmd && key == enumKeyCodes::KEY_K) {
        this->onOpenLibrary(nullptr);
        return;
    }
    if (ctrlOrCmd && key == enumKeyCodes::KEY_H) {
        onHold(nullptr);
        return;
    }
    if (ctrlOrCmd && key == enumKeyCodes::KEY_C) {
        onCopy(nullptr);
        return;
    }
    if (isShift && key == enumKeyCodes::KEY_B) {
        onFavorite(nullptr);
        return;
    }
#else
    (void)key;
#endif
    if (Mod::get()->getSettingValue<bool>("menuLoopShowPlaybackProgress")) {
        if (key == enumKeyCodes::KEY_Right || key == enumKeyCodes::KEY_ArrowRight ||
            key == enumKeyCodes::KEY_L) {
            paimon::menuloop::MenuLoopControl::skipForward();
            return;
        }
        if (key == enumKeyCodes::KEY_Left || key == enumKeyCodes::KEY_ArrowLeft ||
            key == enumKeyCodes::KEY_J) {
            paimon::menuloop::MenuLoopControl::skipBackward();
            return;
        }
    }
    Popup::keyDown(key, p1);
}

}
