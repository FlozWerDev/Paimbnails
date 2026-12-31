#include "../../../framework/compat/NativeUI.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/MusicChannel.hpp"
#include "LeaderboardLayer.hpp"
#include "../../audio/services/CaveAudio.hpp"
#include "LeaderboardHistoryLayer.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/PaimonLoadingOverlay.hpp"
#include "../../../utils/PaimonDrawNode.hpp"
#include "../../transitions/services/TransitionManager.hpp"
#include <Geode/binding/CreatorLayer.hpp>
#include <Geode/binding/LevelSearchLayer.hpp>
#include <Geode/binding/MusicDownloadManager.hpp>
#include <Geode/binding/LevelTools.hpp>
#include "../../thumbnails/services/LocalThumbs.hpp"
#include "../../thumbnails/services/ThumbnailLoader.hpp"
#include "../../../managers/ThumbnailAPI.hpp"
#include "../../thumbnails/services/LevelColors.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include <Geode/utils/web.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <matjson.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/GJDifficultySprite.hpp>
#include "../../../utils/Shaders.hpp"
#include "../../../utils/GLSLLoader.hpp"
#include "../../../blur/BlurSystem.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/ScissorClipNode.hpp"
#include "../../../utils/PaimonButtonHighlighter.hpp"
#include "../../foryou/services/TasteProfile.hpp"
#include "../../foryou/services/RecommendationEngine.hpp"
#include "../../foryou/services/LevelTagsClient.hpp"
#include "../../foryou/ui/ForYouPreferencesPopup.hpp"
#include "../../foryou/ui/LevelTagsGatePopup.hpp"
#include "../../dynamic-songs/services/DynamicSongManager.hpp"
#include "../../../framework/compat/ModCompat.hpp"
#include <random>
#include <cmath>

using namespace geode::prelude;
using namespace Shaders;

namespace {
    class LeaderboardViewportMenu : public CCMenu {
    public:
        static LeaderboardViewportMenu* create(CCNode* viewport) {
            auto* ret = new LeaderboardViewportMenu();
            if (ret && ret->init()) {
                ret->m_viewport = viewport;
                ret->setPosition({0.f, 0.f});
                ret->autorelease();
                return ret;
            }
            CC_SAFE_DELETE(ret);
            return nullptr;
        }

        bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
            if (!touch) return false;
            if (auto vp = m_viewport.lock()) {
                for (CCNode* node = vp.data(); node != nullptr; node = node->getParent()) {
                    if (!node->isVisible()) return false;
                }
                auto const pt = touch->getLocation();
                auto const sz = vp->getContentSize();
                auto const bl = vp->convertToWorldSpace({0.f, 0.f});
                auto const tr = vp->convertToWorldSpace({sz.width, sz.height});
                float const minX = std::min(bl.x, tr.x);
                float const maxX = std::max(bl.x, tr.x);
                float const minY = std::min(bl.y, tr.y);
                float const maxY = std::max(bl.y, tr.y);
                if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
                    return false;
                }
            }
            return CCMenu::ccTouchBegan(touch, event);
        }

    private:
        WeakRef<CCNode> m_viewport;
    };

    class LeaderboardPaimonSprite : public CCSprite {
    public:
        float m_intensity = 1.0f;
        float m_brightness = 1.0f;
        CCSize m_texSize = {0, 0};
        
        static LeaderboardPaimonSprite* create() {
            auto sprite = new LeaderboardPaimonSprite();
            if (sprite && sprite->init()) {
                sprite->autorelease();
                return sprite;
            }
            CC_SAFE_DELETE(sprite);
            return nullptr;
        }

        static LeaderboardPaimonSprite* createWithTexture(CCTexture2D* texture) {
            auto sprite = new LeaderboardPaimonSprite();
            if (sprite && sprite->initWithTexture(texture)) {
                sprite->autorelease();
                return sprite;
            }
            CC_SAFE_DELETE(sprite);
            return nullptr;
        }

        void draw() override {
            if (getShaderProgram()) {
                getShaderProgram()->use();
                getShaderProgram()->setUniformsForBuiltins();
                
                GLint intensityLoc = getShaderProgram()->getUniformLocationForName("u_intensity");
                if (intensityLoc != -1) {
                    getShaderProgram()->setUniformLocationWith1f(intensityLoc, m_intensity);
                }
                
                GLint brightLoc = getShaderProgram()->getUniformLocationForName("u_brightness");
                if (brightLoc != -1) {
                    getShaderProgram()->setUniformLocationWith1f(brightLoc, m_brightness);
                }

                GLint sizeLoc = getShaderProgram()->getUniformLocationForName("u_texSize");
                if (sizeLoc != -1) {
                    if (m_texSize.width == 0 && getTexture()) {
                        m_texSize = getTexture()->getContentSizeInPixels();
                    }
                    float w = m_texSize.width > 0 ? m_texSize.width : 1.0f;
                    float h = m_texSize.height > 0 ? m_texSize.height : 1.0f;
                    getShaderProgram()->setUniformLocationWith2f(sizeLoc, w, h);
                }
            }
            CCSprite::draw();
        }
    };
}

static LeaderboardPaimonSprite* createLeaderboardBlurredSprite(CCTexture2D* texture, CCSize const& targetSize, float blurRadius = 0.04f) {
    auto blurResult = BlurSystem::getInstance()->createBlurredSprite(texture, targetSize, blurRadius);
    if (!blurResult) return nullptr;
    auto finalSprite = LeaderboardPaimonSprite::createWithTexture(blurResult->getTexture());
    if (finalSprite) finalSprite->setFlipY(true);
    return finalSprite;
}

// return the active background channel, or nullptr when silent.
static FMOD::Channel* lbGetMainBgChannel(FMODAudioEngine* engine) {
    return paimon::audio::mainMusicChannel(engine);
}

LeaderboardLayer* LeaderboardLayer::create(BackTarget backTarget) {
    auto ret = new LeaderboardLayer();
    if (ret && ret->init()) {
        ret->m_backTarget = backTarget;
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

CCScene* LeaderboardLayer::scene(BackTarget backTarget) {
    auto scene = CCScene::create();
    auto layer = LeaderboardLayer::create(backTarget);
    scene->addChild(layer);
    return scene;
}

bool LeaderboardLayer::init() {
    if (!CCLayer::init()) return false;
    log::info("[PaimonLeaderboard] init");
    
    auto winSize = CCDirector::get()->getWinSize();

    m_bgGradient = paimon::ui::decorateScene(this, {135, 92, 34}, true);

    m_bgSprite = LeaderboardPaimonSprite::create(); 
    m_bgSprite->setPosition(winSize / 2);
    m_bgSprite->setVisible(false);
    m_bgSprite->setZOrder(-5);
    this->addChild(m_bgSprite);

    m_bgOverlay = CCLayerColor::create({0, 0, 0, 0});
    m_bgOverlay->setContentSize(winSize);
    m_bgOverlay->setZOrder(-4);
    this->addChild(m_bgOverlay);

    m_particleContainer = CCNode::create();
    m_particleContainer->setPosition({0, 0});
    m_particleContainer->setZOrder(-3);
    this->addChild(m_particleContainer);

    auto vignette = CCLayerColor::create({0, 0, 0, 75});
    vignette->setContentSize(winSize);
    vignette->setZOrder(-2);
    this->addChild(vignette);

    auto headerBar = CCLayerColor::create({10, 12, 22, 130});
    headerBar->setContentSize({winSize.width, 48.f});
    headerBar->setPosition({0.f, winSize.height - 48.f});
    headerBar->setZOrder(5);
    this->addChild(headerBar);

    m_glowOverlay = CCLayerColor::create({255, 180, 50, 0});
    m_glowOverlay->setContentSize(winSize);
    m_glowOverlay->setZOrder(-1);
    this->addChild(m_glowOverlay);

    m_beatFlash = CCLayerColor::create({255, 255, 255, 0});
    m_beatFlash->setContentSize(winSize);
    m_beatFlash->setZOrder(-1);
    this->addChild(m_beatFlash);

    this->scheduleUpdate();

    auto menu = CCMenu::create();
    menu->setPosition(0, 0);
    menu->setZOrder(20);
    this->addChild(menu);

    float topY = winSize.height - 24.f;
    auto backBtn = paimon::ui::makeBackButton([this] { onBack(nullptr); });
    backBtn->setPosition({26.f, topY});
    menu->addChild(backBtn);

    auto tabMenu = CCMenu::create();
    tabMenu->setPosition(0, 0);
    tabMenu->setZOrder(10);
    this->addChild(tabMenu);
    m_tabsMenu = tabMenu;

    // tab pill from gd assets; active tab accented cleanly without oversized outer halos.
    auto createTab = [&](char const* text, char const* id, char const* iconFrame,
                         char const* fallbackIconFrame,
                         ccColor3B accent, CCPoint pos) -> CCMenuItemToggler* {
        float pillW = 112.f;
        float pillH = 28.f;

        auto buildPill = [&](bool active) -> CCNode* {
            auto node = CCNode::create();
            node->setContentSize({pillW, pillH});

            ccColor3B bgCol = active
                ? ccColor3B{static_cast<GLubyte>(16 + accent.r * 0.24f),
                            static_cast<GLubyte>(18 + accent.g * 0.24f),
                            static_cast<GLubyte>(28 + accent.b * 0.24f)}
                : ccColor3B{16, 18, 28};
            if (auto* bg = paimon::ui::makeInset({pillW, pillH}, active ? 245 : 210, bgCol)) {
                node->addChild(bg, -1);
            }
            if (auto* border = geode::NineSlice::create("GJ_square07.png")) {
                border->setScaleMultiplier(0.5f);
                border->setContentSize({pillW, pillH});
                border->setAnchorPoint({0.f, 0.f});
                border->setColor(accent);
                border->setOpacity(active ? 240 : 85);
                node->addChild(border, 0);
            }
            if (active) {
                auto* bar = CCLayerColor::create({accent.r, accent.g, accent.b, 255}, pillW - 14.f, 2.5f);
                bar->setPosition({7.f, 2.f});
                node->addChild(bar, 1);
            }

            float textLeft = 14.f;
            auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(iconFrame);
            if (!icon && fallbackIconFrame) {
                icon = paimon::SpriteHelper::safeCreateWithFrameName(fallbackIconFrame);
            }
            if (!icon) {
                icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");
            }
            if (icon) {
                float maxSide = std::max(icon->getContentSize().width, icon->getContentSize().height);
                if (maxSide > 0.f) icon->setScale(16.f / maxSide);
                icon->setPosition({16.f, pillH / 2.f + (active ? 0.5f : 0.f)});
                if (!active) {
                    icon->setColor({145, 150, 170});
                    icon->setOpacity(185);
                }
                node->addChild(icon, 2);
                textLeft = 30.f;
            }

            auto label = CCLabelBMFont::create(text, "bigFont.fnt");
            label->setScale(0.36f);
            float maxLabelW = pillW - textLeft - 8.f;
            if (label->getScaledContentSize().width > maxLabelW) {
                label->setScale(label->getScale() * (maxLabelW / label->getScaledContentSize().width));
            }
            label->setAnchorPoint({0.f, 0.5f});
            label->setPosition({textLeft, pillH / 2.f + (active ? 1.f : 0.5f)});
            label->setColor(active ? accent : ccColor3B{160, 166, 185});
            node->addChild(label, 2);

            return node;
        };

        auto onSprite = buildPill(true);
        auto offSprite = buildPill(false);

        auto tab = CCMenuItemToggler::create(offSprite, onSprite, this, menu_selector(LeaderboardLayer::onTab));
        tab->setUserObject(CCString::create(id));
        tab->setPosition(pos);
        m_tabs.push_back(tab);

        return tab;
    };

    float centerX = winSize.width / 2;
    float btnSpacing = 120.f;
    auto dailyBtn = createTab(Localization::get().getString("leaderboard.daily").c_str(), "daily",
        "GJ_dailyBtn_001.png", nullptr, {255, 195, 65}, {centerX - btnSpacing, topY});
    dailyBtn->toggle(true);
    tabMenu->addChild(dailyBtn);

    auto weeklyBtn = createTab(Localization::get().getString("leaderboard.weekly").c_str(), "weekly",
        "GJ_weeklyBtn_001.png", nullptr, {160, 125, 255}, {centerX, topY});
    tabMenu->addChild(weeklyBtn);

    auto forYouBtn = createTab(Localization::get().getString("foryou.tab").c_str(), "foryou",
        "GJ_likesIcon_001.png", "GJ_starsIcon_001.png", {255, 115, 160}, {centerX + btnSpacing, topY});
    tabMenu->addChild(forYouBtn);

    auto* historyBtn = paimon::ui::makeCircleButton(
        "GJ_timeIcon_001.png",
        [this] { onHistory(nullptr); },
        CircleBaseColor::Green, CircleBaseSize::Small, 0.9f
    );
    if (historyBtn) {
        historyBtn->setPosition({winSize.width - 26.f, topY});
        m_historyButton = historyBtn;
        menu->addChild(historyBtn);
    }

    showLoading();

    this->setKeypadEnabled(true);

    // stop the old channel; gd may restore its volume during slider changes.
    {
        auto* dsm = DynamicSongManager::get();
        if (dsm && dsm->isActive()) {
            dsm->suspendPlaybackForExternalAudio();
            m_didSuspendDynSong = true;
        } else {
            auto engine = FMODAudioEngine::sharedEngine();
            if (engine && engine->m_backgroundMusicChannel) {
                engine->m_backgroundMusicChannel->stop();
            }
        }
    }

    m_dataLoaded = false;
    m_thumbLoaded = false;
    m_listCreated = false;

    loadLeaderboard("daily");

    return true;
}

void LeaderboardLayer::onEnterTransitionDidFinish() {
    CCLayer::onEnterTransitionDidFinish();

    if (m_caveMusicShouldRestore && !m_musicPlaying && !m_leavingForGood) {
        startCaveMusic();
    }
}

void LeaderboardLayer::onExit() {
    ++m_lifecycleToken;
    ++m_requestGeneration;
    m_isFadingCaveIn = false;
    m_isFadingCaveOut = false;

    this->unscheduleUpdate();
    this->unschedule(schedule_selector(LeaderboardLayer::spawnThemeParticle));
    clearParticles();

    if (GameLevelManager::get()->m_levelManagerDelegate == this) {
        GameLevelManager::get()->m_levelManagerDelegate = nullptr;
    }

    // keep cave audio alive while pushing a child scene.
    if (m_leavingForGood) {
        killCaveMusic();
    }

    CCLayer::onExit();
}

void LeaderboardLayer::onExitTransitionDidStart() {
    CCLayer::onExitTransitionDidStart();

    // save playback position for a pushed scene; leave the channel for gd to replace.
    if (!m_leavingForGood && m_musicPlaying) {
        auto engine = FMODAudioEngine::sharedEngine();
        if (engine) {
            if (auto* bgCh = lbGetMainBgChannel(engine)) {
                unsigned int posMs = 0;
                if (bgCh->getPosition(&posMs, FMOD_TIMEUNIT_MS) == FMOD_OK) {
                    m_savedCaveMusicPosMs = posMs;
                }
            }
        }
        m_isFadingCaveIn = false;
        m_isFadingCaveOut = false;
        m_musicPlaying = false;
    }
}

void LeaderboardLayer::onBack(CCObject*) {
    m_leavingForGood = true;
    killCaveMusic();

    if (m_didSuspendDynSong) {
        auto* dsm = DynamicSongManager::get();
        if (dsm && dsm->hasSuspendedPlayback()) {
            dsm->resumeSuspendedPlayback();
        }
        m_didSuspendDynSong = false;
    } else {
        auto engine = FMODAudioEngine::sharedEngine();
        auto gm = GameManager::get();
        if (engine && gm && !gm->getGameVariable("0122") && engine->m_musicVolume > 0.f) {
            engine->playMusic(gm->getMenuMusicFile(), true, 0.0f, 0);
            if (engine->m_backgroundMusicChannel) {
                engine->m_backgroundMusicChannel->setVolume(engine->m_musicVolume);
            }
        }
    }

    if (GameLevelManager::get()->m_levelManagerDelegate == this) {
        GameLevelManager::get()->m_levelManagerDelegate = nullptr;
    }
    CCScene* backScene = nullptr;
    if (m_backTarget == BackTarget::LevelSearchLayer) {
        backScene = LevelSearchLayer::scene(0);
    } else {
        backScene = CreatorLayer::scene();
    }
    TransitionManager::get().replaceScene(backScene);
}

void LeaderboardLayer::keyBackClicked() {
    onBack(nullptr);
}

void LeaderboardLayer::showLoading() {
    dismissLoading();
    auto* spinner = PaimonLoadingOverlay::create("Loading...", 50.f);
    m_loadingSpinner = spinner;
    if (spinner) spinner->show(this, 100);
}

void LeaderboardLayer::dismissLoading() {
    auto spinner = m_loadingSpinner.lock();
    m_loadingSpinner.reset();
    if (spinner) spinner->dismiss();
}

void LeaderboardLayer::onTab(CCObject* sender) {
    auto toggler = typeinfo_cast<CCMenuItemToggler*>(sender);
    if (!toggler) return;
    auto typeObj = typeinfo_cast<CCString*>(toggler->getUserObject());
    if (!typeObj) return;
    auto type = std::string(typeObj->getCString());

    if (m_currentType == type) {
        toggler->toggle(true);
        return;
    }

    m_currentType = type;
    updateTabBackgroundTint(type);

    for (auto tab : m_tabs) {
        tab->toggle(tab == toggler);
        tab->setEnabled(false);
    }
    m_isLoadingTab = true;

    if (m_historyButton) {
        m_historyButton->setVisible(type != "foryou");
    }

    if (auto* oldList = this->getChildByID("paimon-leaderboard-list"_spr)) {
        oldList->removeFromParent();
    }
    m_scroll = nullptr;
    m_listMenu = nullptr;

    m_dataLoaded = false;
    m_thumbLoaded = false;
    m_listCreated = false;

    showLoading();

    clearParticles();
    killCaveMusic();

    if (type == "foryou") {
        loadForYou();
    } else {
        m_forYouActive = false;
        loadLeaderboard(type);
    }
}

void LeaderboardLayer::loadLeaderboard(std::string type) {
    m_featuredLevel = nullptr;
    m_featuredExpiresAt = 0;

    auto requestToken = ++m_requestGeneration;
    m_pendingLevelGeneration = requestToken;
    WeakRef<LeaderboardLayer> self = this;
    HttpClient::get().get("/api/" + type + "/current", [self, type, requestToken](bool success, std::string const& json) {
        auto layer = self.lock();
        if (!layer) return;
        if (layer->m_requestGeneration != requestToken) return;
        if (layer->m_currentType != type) return;
        if (layer->m_forYouActive) return;

        if (success) {
            auto dataRes = matjson::parse(json);
            if (dataRes.isOk()) {
                auto data = dataRes.unwrap();
                if (data["success"].asBool().unwrapOr(false)) {
                    auto levelData = data["data"];
                    int levelID = levelData["levelID"].asInt().unwrapOr(0);
                    layer->m_featuredExpiresAt = (long long)levelData["expiresAt"].asDouble().unwrapOr(0);

                    if (levelID > 0) {
                        auto level = GJGameLevel::create();
                        level->m_levelID = levelID;
                        level->m_levelName = Localization::get().getString("leaderboard.loading");
                        level->m_creatorName = "";

                        auto saved = GameLevelManager::get()->getSavedLevel(levelID);
                        if (saved) {
                            level->m_levelName = saved->m_levelName;
                            level->m_creatorName = saved->m_creatorName;
                            level->m_stars = saved->m_stars;
                            level->m_difficulty = saved->m_difficulty;
                            level->m_demon = saved->m_demon;
                            level->m_demonDifficulty = saved->m_demonDifficulty;
                            level->m_songID = saved->m_songID;
                            level->m_audioTrack = saved->m_audioTrack;
                            level->m_levelString = saved->m_levelString;
                        }

                        layer->m_featuredLevel = level;

                        auto searchObj = GJSearchObject::create(SearchType::MapPackOnClick, std::to_string(levelID));
                        auto glm = GameLevelManager::get();
                        glm->m_levelManagerDelegate = layer.data();
                        glm->getOnlineLevels(searchObj);
                    }
                }
            }
        }

        if (layer->m_requestGeneration != requestToken) return;
        if (layer->m_currentType != type) return;
        if (layer->m_forYouActive) return;

        layer->m_dataLoaded = true;

        if (layer->m_featuredLevel) {
            layer->updateBackground(layer->m_featuredLevel->m_levelID);
        } else {
            layer->updateBackground(0);
            layer->m_thumbLoaded = true;
        }

        if (!layer->m_listCreated) {
            layer->m_listCreated = true;
            layer->createList(type);
        }

        layer->checkLoadingComplete();
    });
}

// difficulty value understood by gjdifficultysprite (7-10 = demon tiers, -1 = auto).
static int lbDifficultySpriteValue(GJGameLevel* level) {
    if (!level) return 0;
    if (level->m_autoLevel) return -1;
    if (level->m_demon) {
        switch (static_cast<int>(level->m_demonDifficulty)) {
            case 3: return 7;
            case 4: return 8;
            case 5: return 9;
            case 6: return 10;
            default: return 6;
        }
    }
    int diff = paimon::compat::averageDifficulty(level);
    if (level->m_levelType == GJLevelType::Main) {
        diff = static_cast<int>(level->m_difficulty);
    }
    return diff;
}

// face-only difficulty sprite (no name label underneath) with native feature ring.
static CCNode* lbMakeFaceOnlyDifficulty(GJGameLevel* level, float faceHeight) {
    if (!level) return nullptr;
    int const difficulty = lbDifficultySpriteValue(level);
    auto* face = GJDifficultySprite::create(difficulty, GJDifficultyName::Short);
    if (!face) return nullptr;

    auto const frameName = difficulty < 0
        ? std::string("diffIcon_auto_btn_001.png")
        : fmt::format("diffIcon_{:02d}_btn_001.png", std::clamp(difficulty, 0, 10));
    auto* frame = CCSpriteFrameCache::sharedSpriteFrameCache()->spriteFrameByName(frameName.c_str());
    bool const faceOnly = frame && !frame->isUsingFallback();
    if (faceOnly) face->setDisplayFrame(frame);

    GJFeatureState feat = GJFeatureState::None;
    if (level->m_isEpic == 3) feat = GJFeatureState::Mythic;
    else if (level->m_isEpic == 2) feat = GJFeatureState::Legendary;
    else if (level->m_isEpic == 1) feat = GJFeatureState::Epic;
    else if (level->m_featured > 0) feat = GJFeatureState::Featured;
    face->updateFeatureState(feat);

    if (faceOnly) {
        constexpr float kCoinLabelOffsetY = -5.5f;
        if (auto* children = face->getChildren()) {
            for (auto* effect : CCArrayExt<CCNode*>(children)) {
                effect->setPositionY(effect->getPositionY() + kCoinLabelOffsetY);
            }
        }
    }
    face->setScale(faceHeight / std::max(1.f, face->getContentHeight()));
    return face;
}

// runs when server data arrives.
static void lbFillDiffChip(CCNode* chip, GJGameLevel* level) {
    if (!chip || !level) return;
    chip->removeAllChildren();

    CCSize cs = chip->getContentSize();
    if (auto* bg = paimon::ui::makeInset(cs, 215, {10, 11, 18})) {
        chip->addChild(bg, 0);
    }
    if (auto* border = geode::NineSlice::create("GJ_square07.png")) {
        border->setScaleMultiplier(0.4f);
        border->setContentSize(cs);
        border->setAnchorPoint({0.f, 0.f});
        border->setColor({255, 255, 255});
        border->setOpacity(75);
        chip->addChild(border, 1);
    }

    if (auto* diffSpr = lbMakeFaceOnlyDifficulty(level, cs.height - 10.f)) {
        diffSpr->setPosition({22.f, cs.height / 2.f});
        chip->addChild(diffSpr, 2);
    }

    int stars = level->m_stars.value();
    if (stars > 0) {
        auto starLbl = CCLabelBMFont::create(fmt::format("{}", stars).c_str(), "bigFont.fnt");
        starLbl->setScale(0.42f);
        starLbl->setAnchorPoint({0.f, 0.5f});
        starLbl->setPosition({42.f, cs.height / 2.f});
        chip->addChild(starLbl, 2);

        if (auto* starIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png")) {
            starIcon->setScale(0.55f);
            starIcon->setAnchorPoint({0.f, 0.5f});
            starIcon->setPosition({45.f + starLbl->getScaledContentSize().width, cs.height / 2.f});
            chip->addChild(starIcon, 2);
        }
    }
}

// keeps very dark thumbnail-derived accents visible against the dark card.
static ccColor3B lbBrightenAccent(ccColor3B c) {
    int maxC = std::max({static_cast<int>(c.r), static_cast<int>(c.g), static_cast<int>(c.b)});
    if (maxC == 0) return {255, 195, 60};
    if (maxC < 110) {
        float f = 110.f / static_cast<float>(maxC);
        return {
            static_cast<GLubyte>(std::min(255.f, c.r * f)),
            static_cast<GLubyte>(std::min(255.f, c.g * f)),
            static_cast<GLubyte>(std::min(255.f, c.b * f)),
        };
    }
    return c;
}

void LeaderboardLayer::createList(std::string type) {
    this->removeChildByID("paimon-leaderboard-list"_spr);

    auto winSize = CCDirector::get()->getWinSize();

    auto container = CCNode::create();
    container->setID("paimon-leaderboard-list"_spr);
    this->addChild(container);

    if (!m_featuredLevel) {
        bool const isDaily = (type == "daily");
        ccColor3B const accent = isDaily ? ccColor3B{255, 195, 65} : ccColor3B{160, 125, 255};
        float const emptyW = std::min(350.f, winSize.width - 48.f);
        float const emptyH = 146.f;

        auto* emptyCard = CCNode::create();
        emptyCard->setContentSize({emptyW, emptyH});
        emptyCard->setAnchorPoint({0.5f, 0.5f});
        emptyCard->setPosition({winSize.width * 0.5f, winSize.height * 0.5f - 10.f});
        container->addChild(emptyCard, 5);

        if (auto* bg = paimon::ui::makeInset({emptyW, emptyH}, 215, {18, 20, 32})) {
            emptyCard->addChild(bg, 0);
        }
        if (auto* border = geode::NineSlice::create("GJ_square07.png")) {
            border->setScaleMultiplier(0.5f);
            border->setContentSize({emptyW, emptyH});
            border->setAnchorPoint({0.f, 0.f});
            border->setColor(accent);
            border->setOpacity(160);
            emptyCard->addChild(border, 1);
        }

        if (auto* emblem = paimon::SpriteHelper::safeCreateWithFrameName(
                isDaily ? "GJ_dailyBtn_001.png" : "GJ_weeklyBtn_001.png")) {
            float const maxSide = std::max(emblem->getContentSize().width, emblem->getContentSize().height);
            if (maxSide > 0.f) emblem->setScale(34.f / maxSide);
            emblem->setPosition({emptyW * 0.5f, 114.f});
            emptyCard->addChild(emblem, 2);
        }

        auto* heading = CCLabelBMFont::create("No Featured Level", "goldFont.fnt");
        heading->setScale(0.58f);
        paimon::ui::shrinkLabelToFit(heading, emptyW - 28.f);
        heading->setPosition({emptyW * 0.5f, 82.f});
        emptyCard->addChild(heading, 2);

        auto* hint = CCLabelBMFont::create(
            "Check back later or explore past levels in History.",
            "chatFont.fnt", (emptyW - 40.f) / 0.54f, kCCTextAlignmentCenter
        );
        hint->setScale(0.54f);
        hint->setColor({215, 220, 235});
        hint->setPosition({emptyW * 0.5f, 58.f});
        emptyCard->addChild(hint, 2);

        auto* actionMenu = CCMenu::create();
        actionMenu->setPosition({0.f, 0.f});
        emptyCard->addChild(actionMenu, 5);

        WeakRef<LeaderboardLayer> self = this;
        auto* historyAction = paimon::ui::makeButton(
            "History",
            [self] {
                if (auto layer = self.lock()) layer->onHistory(nullptr);
            },
            paimon::ui::Btn::Cyan, 108.f, 0.56f, "goldFont.fnt"
        );
        historyAction->setPosition({emptyW * 0.5f - 60.f, 26.f});
        actionMenu->addChild(historyAction);

        auto* retryAction = paimon::ui::makeButton(
            "Retry",
            [self, type] {
                if (auto layer = self.lock()) {
                    layer->m_dataLoaded = false;
                    layer->m_thumbLoaded = false;
                    layer->m_listCreated = false;
                    layer->showLoading();
                    layer->loadLeaderboard(type);
                }
            },
            paimon::ui::Btn::Green, 108.f, 0.56f, "goldFont.fnt"
        );
        retryAction->setPosition({emptyW * 0.5f + 60.f, 26.f});
        actionMenu->addChild(retryAction);

        m_thumbLoaded = true;
        checkLoadingComplete();
        return;
    }

    GJGameLevel* level = m_featuredLevel;
    int levelID = level->m_levelID;
    bool isDaily = (type == "daily");

// use cached level colors, with daily/weekly fallbacks.
    ccColor3B accA, accB;
    if (auto colors = LevelColors::get().getPair(levelID); colors.has_value()) {
        accA = lbBrightenAccent(colors->a);
        accB = lbBrightenAccent(colors->b);
    } else if (isDaily) {
        accA = {255, 195, 60};
        accB = {255, 120, 40};
    } else {
        accA = {150, 110, 255};
        accB = {90, 70, 220};
    }

    float cardW = std::min(510.f, winSize.width - 56.f);
    float cardH = 234.f;
    float cardR = 14.f;
    float cardY = winSize.height / 2 - 14.f;

    auto card = CCNode::create();
    card->setContentSize({cardW, cardH});
    card->setAnchorPoint({0.5f, 0.5f});
    card->setPosition({winSize.width / 2, cardY});
    container->addChild(card, 5);

    card->setScale(0.85f);
    card->runAction(CCEaseBackOut::create(CCScaleTo::create(0.5f, 1.0f)));

    if (auto* glowOuter = paimon::SpriteHelper::createColorPanel(cardW + 44.f, cardH + 44.f, accB, 45, 22.f)) {
        glowOuter->setPosition({-22.f, -22.f});
        card->addChild(glowOuter, -3);
        glowOuter->runAction(CCRepeatForever::create(CCSequence::create(
            CCFadeTo::create(1.6f, 20), CCFadeTo::create(1.6f, 55), nullptr)));
    }
    if (auto* glowInner = paimon::SpriteHelper::createColorPanel(cardW + 18.f, cardH + 18.f, accA, 80, 16.f)) {
        glowInner->setPosition({-9.f, -9.f});
        card->addChild(glowInner, -2);
        glowInner->runAction(CCRepeatForever::create(CCSequence::create(
            CCFadeTo::create(1.1f, 45), CCFadeTo::create(1.1f, 95), nullptr)));
    }

    if (auto* base = paimon::SpriteHelper::createColorPanel(cardW, cardH, {10, 11, 18}, 255, cardR)) {
        card->addChild(base, -1);
    }

    if (auto* border = paimon::SpriteHelper::safeCreateScale9("GJ_square07.png")) {
        border->setContentSize({cardW, cardH});
        border->setAnchorPoint({0.f, 0.f});
        border->setColor(accA);
        border->setOpacity(200);
        card->addChild(border, 6);
    }

    float thumbW = cardW;
    float thumbH = cardH;

    auto clipper = CCClippingNode::create();
    clipper->setContentSize({thumbW, thumbH});
    clipper->setAnchorPoint({0, 0});
    clipper->setPosition({0.f, 0.f});
    clipper->setStencil(paimon::SpriteHelper::createRoundedRectStencil(thumbW, thumbH, cardR));
    card->addChild(clipper, 1);

    auto thumbPlaceholder = CCLayerColor::create({14, 15, 24, 255});
    thumbPlaceholder->setContentSize({thumbW, thumbH});
    thumbPlaceholder->setTag(101);
    clipper->addChild(thumbPlaceholder, 0);

    auto bottomGrad = CCLayerGradient::create({5, 6, 11, 245}, {0, 0, 0, 0}, {0, 1});
    bottomGrad->setContentSize({thumbW, 128.f});
    bottomGrad->setPosition({0.f, 0.f});
    clipper->addChild(bottomGrad, 10);

    auto topGrad = CCLayerGradient::create({0, 0, 0, 0}, {8, 8, 14, 170}, {0, 1});
    topGrad->setContentSize({thumbW, 64.f});
    topGrad->setPosition({0.f, thumbH - 64.f});
    clipper->addChild(topGrad, 10);

    if (auto shine = CCSprite::create()) {
        shine->setTextureRect(CCRect(0, 0, 1, 1));
        shine->setScaleX(46.f);
        shine->setScaleY(cardH * 1.7f);
        shine->setRotation(18.f);
        shine->setOpacity(0);
        ccBlendFunc additive = {GL_SRC_ALPHA, GL_ONE};
        shine->setBlendFunc(additive);
        shine->setPosition({-70.f, cardH / 2.f});
        clipper->addChild(shine, 12);
        shine->runAction(CCRepeatForever::create(CCSequence::create(
            CCDelayTime::create(1.0f),
            // ccmoveto with 0s instead of ccplace: ccplace has no ios binding.
            CCMoveTo::create(0.f, {-70.f, cardH / 2.f}),
            CCFadeTo::create(0.f, 55),
            CCEaseSineInOut::create(CCMoveTo::create(1.3f, {cardW + 70.f, cardH / 2.f})),
            CCFadeTo::create(0.f, 0),
            CCDelayTime::create(3.2f),
            nullptr)));
    }

    Ref<LeaderboardLayer> self = this;
    auto createThumbSprite = [clipper](CCTexture2D* tex) {
        if (!tex || !clipper) return;
        clipper->removeChildByTag(101);

        auto sprite = CCSprite::createWithTexture(tex);
        if (!sprite) return;
        CCSize cs = clipper->getContentSize();
        float sx = cs.width / sprite->getContentSize().width;
        float sy = cs.height / sprite->getContentSize().height;
        sprite->setScale(std::max(sx, sy));
        sprite->setPosition(cs / 2);
        sprite->setOpacity(0);
        sprite->runAction(CCFadeIn::create(0.4f));
        clipper->addChild(sprite, 1);
    };

    auto localTex = LocalThumbs::get().loadTexture(levelID);
    if (localTex) {
        createThumbSprite(localTex);
        m_thumbLoaded = true;
        checkLoadingComplete();
    } else if (levelID > 0) {
        std::string fileName = fmt::format("{}.png", levelID);
        Ref<CCClippingNode> safeClipper = clipper;

        auto requestToken = m_requestGeneration;
        ThumbnailLoader::get().requestLoad(levelID, fileName, [self, safeClipper, createThumbSprite, requestToken](CCTexture2D* tex, bool) {
            Ref<CCTexture2D> textureRef = tex;
            geode::Loader::get()->queueInMainThread([self, safeClipper, textureRef, createThumbSprite, requestToken] {
                if (paimon::isRuntimeShuttingDown()) return;
                if (!self->getParent()) return;
                if (self->m_requestGeneration != requestToken) return;
                if (self->m_forYouActive || self->m_currentType == "foryou") return;
                if (safeClipper->getParent() && textureRef) {
                    createThumbSprite(textureRef.data());
                }
                self->m_thumbLoaded = true;
                self->checkLoadingComplete();
            });
        });
    } else {
        m_thumbLoaded = true;
        checkLoadingComplete();
    }

    {
        float bW = 128.f;
        float bH = 32.f;
        float badgeX = 18.f;
        float badgeY = cardH - 18.f - bH;

        auto badge = CCNode::create();
        badge->setContentSize({bW, bH});
        badge->setRotation(-2.f);
        card->addChild(badge, 8);

        if (auto* glow = paimon::SpriteHelper::safeCreateScale9("square02b_001.png")) {
            glow->setContentSize({bW + 12.f, bH + 12.f});
            glow->setAnchorPoint({0.f, 0.f});
            glow->setPosition({-6.f, -6.f});
            glow->setColor(accA);
            glow->setOpacity(85);
            badge->addChild(glow, -1);
        }
        if (auto* bg = paimon::SpriteHelper::safeCreateScale9("square02b_001.png")) {
            bg->setContentSize({bW, bH});
            bg->setAnchorPoint({0.f, 0.f});
            bg->setColor({static_cast<GLubyte>(accA.r * 0.28f),
                          static_cast<GLubyte>(accA.g * 0.28f),
                          static_cast<GLubyte>(accA.b * 0.28f)});
            bg->setOpacity(245);
            badge->addChild(bg, 0);
        }
        if (auto* bgBorder = paimon::SpriteHelper::safeCreateScale9("GJ_square07.png")) {
            bgBorder->setContentSize({bW, bH});
            bgBorder->setAnchorPoint({0.f, 0.f});
            bgBorder->setColor(accA);
            bgBorder->setOpacity(255);
            badge->addChild(bgBorder, 1);
        }

        float labelLeft = 14.f;
        auto badgeIcon = paimon::SpriteHelper::safeCreateWithFrameName(
            isDaily ? "GJ_dailyBtn_001.png" : "GJ_weeklyBtn_001.png");
        if (badgeIcon) {
            float maxSide = std::max(badgeIcon->getContentSize().width, badgeIcon->getContentSize().height);
            if (maxSide > 0.f) badgeIcon->setScale(34.f / maxSide);
            badgeIcon->setPosition({16.f, bH / 2.f + 2.f});
            badge->addChild(badgeIcon, 2);
            labelLeft = 34.f;
        }

        auto badgeLbl = CCLabelBMFont::create(isDaily ? "DAILY" : "WEEKLY", "bigFont.fnt");
        badgeLbl->setScale(0.48f);
        float maxLblW = bW - labelLeft - 10.f;
        if (badgeLbl->getScaledContentSize().width > maxLblW) {
            badgeLbl->setScale(badgeLbl->getScale() * (maxLblW / badgeLbl->getScaledContentSize().width));
        }
        badgeLbl->setAnchorPoint({0.f, 0.5f});
        badgeLbl->setPosition({labelLeft, bH / 2.f});
        badgeLbl->setColor(accA);
        badge->addChild(badgeLbl, 2);
        badgeLbl->setTag(TAG_BADGE_LABEL);

        badge->setPosition({badgeX, badgeY + 46.f});
        badge->runAction(CCSequence::create(
            CCDelayTime::create(0.15f),
            CCEaseBounceOut::create(CCMoveTo::create(0.55f, {badgeX, badgeY})),
            nullptr));
    }

    {
        float chipW = 96.f;
        float chipH = 34.f;
        float chipX = cardW - chipW - 16.f;
        float chipY = cardH - chipH - 17.f;

        auto chip = CCNode::create();
        chip->setContentSize({chipW, chipH});
        chip->setTag(TAG_DIFF_SPRITE);
        card->addChild(chip, 8);
        lbFillDiffChip(chip, level);

        chip->setPosition({chipX + 40.f, chipY});
        chip->runAction(CCSequence::create(
            CCDelayTime::create(0.20f),
            CCEaseBackOut::create(CCMoveTo::create(0.45f, {chipX, chipY})),
            nullptr));
    }

    auto cellMenu = CCMenu::create();
    cellMenu->setPosition({0.f, 0.f});
    cellMenu->setContentSize({cardW, cardH});
    card->addChild(cellMenu, 50);

    {
        auto hitArea = CCSprite::create();
        if (hitArea) {
            hitArea->setTextureRect(CCRect(0, 0, 1, 1));
            hitArea->setScaleX(cardW);
            hitArea->setScaleY(cardH);
            hitArea->setOpacity(0);

            auto playBtn = CCMenuItemSpriteExtra::create(hitArea, self, menu_selector(LeaderboardLayer::onViewLevel));
            playBtn->setUserObject(level);
            playBtn->setPosition({cardW / 2.f, cardH / 2.f});
            PaimonButtonHighlighter::registerButton(playBtn);
            cellMenu->addChild(playBtn, 100);
        }
    }

    float textX = 22.f;
    float nameY = 96.f;
    float nameMaxW = cardW - 44.f;

    auto nameLbl = CCLabelBMFont::create(level->m_levelName.c_str(), "bigFont.fnt");
    nameLbl->setScale(0.82f);
    nameLbl->setColor({255, 255, 255});
    nameLbl->setAnchorPoint({0.f, 0.5f});
    nameLbl->setTag(TAG_NAME_LABEL);
    if (nameLbl->getScaledContentSize().width > nameMaxW) {
        nameLbl->setScale(nameLbl->getScale() * (nameMaxW / nameLbl->getScaledContentSize().width));
    }
    card->addChild(nameLbl, 8);
    nameLbl->setOpacity(0);
    nameLbl->setPosition({textX - 26.f, nameY});
    nameLbl->runAction(CCSequence::create(
        CCDelayTime::create(0.10f),
        CCSpawn::create(
            CCFadeIn::create(0.35f),
            CCEaseSineOut::create(CCMoveTo::create(0.35f, {textX, nameY})),
            nullptr),
        nullptr));

    if (auto line = CCSprite::create()) {
        line->setTextureRect(CCRect(0, 0, 1, 1));
        line->setColor(accA);
        line->setAnchorPoint({0.f, 0.5f});
        line->setPosition({textX + 1.f, 80.f});
        line->setScaleY(3.5f);
        line->setScaleX(0.f);
        card->addChild(line, 8);
        line->runAction(CCSequence::create(
            CCDelayTime::create(0.25f),
            CCEaseSineOut::create(CCScaleTo::create(0.4f, 56.f, 3.5f)),
            nullptr));
    }

    std::string creatorStr = level->m_creatorName.size() > 0
        ? "by " + std::string(level->m_creatorName) : "";
    auto creatorLbl = CCLabelBMFont::create(creatorStr.c_str(), "goldFont.fnt");
    creatorLbl->setScale(0.50f);
    creatorLbl->setAnchorPoint({0.f, 0.5f});
    creatorLbl->setTag(TAG_CREATOR_LABEL);
    if (creatorLbl->getScaledContentSize().width > nameMaxW) {
        creatorLbl->setScale(creatorLbl->getScale() * (nameMaxW / creatorLbl->getScaledContentSize().width));
    }
    card->addChild(creatorLbl, 8);
    creatorLbl->setOpacity(0);
    creatorLbl->setPosition({textX - 25.f, 66.f});
    creatorLbl->runAction(CCSequence::create(
        CCDelayTime::create(0.18f),
        CCSpawn::create(
            CCFadeIn::create(0.35f),
            CCEaseSineOut::create(CCMoveTo::create(0.35f, {textX + 1.f, 66.f})),
            nullptr),
        nullptr));

    if (m_featuredExpiresAt > 0) {
        long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        long long diff = m_featuredExpiresAt - now;

        if (diff > 0) {
            int hours = (int)(diff / (1000LL * 60 * 60));
            int mins = (int)((diff % (1000LL * 60 * 60)) / (1000LL * 60));

            long long totalMs = (isDaily ? 24LL : 24LL * 7) * 60LL * 60LL * 1000LL;
            float frac = static_cast<float>((double)diff / (double)totalMs);
            frac = std::max(0.02f, std::min(1.f, frac));
            bool urgent = diff < 3LL * 60 * 60 * 1000;
            ccColor3B barCol = urgent ? ccColor3B{255, 90, 90} : accA;

            float barX = 22.f;
            float barY = 24.f;
            float barW = cardW - 44.f - 168.f;
            float barH = 8.f;

            float labelY = barY + 20.f;
            float labelX = barX;
            if (auto timeIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_timeIcon_001.png")) {
                timeIcon->setScale(0.45f);
                timeIcon->setColor({215, 220, 232});
                timeIcon->setAnchorPoint({0.f, 0.5f});
                timeIcon->setPosition({labelX, labelY});
                card->addChild(timeIcon, 8);
                labelX += 15.f;
            }
            auto timeLbl = CCLabelBMFont::create(
                fmt::format("Ends in {}h {}m", hours, mins).c_str(), "chatFont.fnt");
            timeLbl->setScale(0.55f);
            timeLbl->setColor(urgent ? ccColor3B{255, 130, 130} : ccColor3B{222, 226, 240});
            timeLbl->setAnchorPoint({0.f, 0.5f});
            timeLbl->setPosition({labelX, labelY});
            timeLbl->setTag(TAG_TIME_LABEL);
            card->addChild(timeLbl, 8);
            if (urgent) {
                timeLbl->runAction(CCRepeatForever::create(CCSequence::create(
                    CCFadeTo::create(0.5f, 140), CCFadeTo::create(0.5f, 255), nullptr)));
            }

            if (auto* track = paimon::SpriteHelper::safeCreateScale9("square02b_001.png")) {
                track->setContentSize({barW, barH});
                track->setAnchorPoint({0.f, 0.f});
                track->setColor({35, 38, 52});
                track->setOpacity(220);
                track->setPosition({barX, barY});
                card->addChild(track, 8);
            }
            float fillW = std::max(barH, barW * frac);
            if (auto* fill = paimon::SpriteHelper::safeCreateScale9("square02b_001.png")) {
                fill->setContentSize({fillW, barH});
                fill->setAnchorPoint({0.f, 0.f});
                fill->setColor(barCol);
                fill->setPosition({barX, barY});
                card->addChild(fill, 9);
                fill->setScaleX(0.f);
                fill->runAction(CCSequence::create(
                    CCDelayTime::create(0.35f),
                    CCEaseSineOut::create(CCScaleTo::create(0.7f, 1.f, 1.f)),
                    nullptr));
            }
        }
    }

    auto playMenu = CCMenu::create();
    playMenu->setPosition({0.f, 0.f});
    card->addChild(playMenu, 15);

    {
        CCPoint playPos = {cardW - 92.f, 46.f};

        auto playSpr = ButtonSprite::create("PLAY", 130, true, "bigFont.fnt", "GJ_button_01.png", 42.f, 0.9f);
        if (playSpr) {
            auto playBtnVis = CCMenuItemSpriteExtra::create(playSpr, self, menu_selector(LeaderboardLayer::onViewLevel));
            playBtnVis->setUserObject(level);
            playBtnVis->setPosition(playPos);
            playBtnVis->m_scaleMultiplier = 1.12f;
            PaimonButtonHighlighter::registerButton(playBtnVis);
            playMenu->addChild(playBtnVis);

            playBtnVis->setScale(0.f);
            playBtnVis->runAction(CCSequence::create(
                CCDelayTime::create(0.30f),
                CCEaseElasticOut::create(CCScaleTo::create(0.6f, 1.f), 0.7f),
                nullptr));

            // pulse without interfering with the click-scale animation.
            playSpr->runAction(CCRepeatForever::create(CCSequence::create(
                CCEaseSineInOut::create(CCScaleTo::create(0.9f, playSpr->getScale() * 1.05f)),
                CCEaseSineInOut::create(CCScaleTo::create(0.9f, playSpr->getScale())),
                nullptr)));
        }
    }
}

void LeaderboardLayer::loadForYou() {
    m_forYouActive = true;
    ++m_requestGeneration;
    m_pendingLevelGeneration = m_requestGeneration;
    m_forYouCandidates.clear();
    m_forYouFeed.clear();
    m_forYouQueryQueue.clear();
    m_forYouQueryIndex = 0;
    m_forYouBusy = false;
    m_featuredLevel = nullptr;

    Ref<LeaderboardLayer> self = this;

    auto settle = [this]() {
        m_forYouFeed.clear();
        createForYouList();
        m_dataLoaded = true;
        m_thumbLoaded = true;
        dismissLoading();
        if (m_isLoadingTab) {
            m_isLoadingTab = false;
            for (auto tab : m_tabs) {
                tab->setEnabled(true);
            }
        }
    };

    auto& tagsClient = paimon::foryou::LevelTagsClient::get();
    tagsClient.loadDiskCache();
    tagsClient.loadCatalog();

    if (!paimon::foryou::LevelTagsClient::isAvailable() &&
        !Mod::get()->getSavedValue<bool>("foryou-tags-prompt-shown", false)) {
        Mod::get()->setSavedValue("foryou-tags-prompt-shown", true);

        auto gate = paimon::foryou::LevelTagsGatePopup::create([self]() {
            if (self->getParent() && self->m_currentType == "foryou") {
                self->showLoading();
                self->loadForYou();
            }
        });
        if (gate) {
            settle();
            gate->show();
            return;
        }
    }

    paimon::foryou::TasteProfile::get().syncFromGameHistory();

    if (!paimon::foryou::TasteProfile::get().isWarm()) {
        settle();

        auto popup = paimon::foryou::ForYouPreferencesPopup::create([self]() {
            if (self->getParent() && self->m_currentType == "foryou") {
                self->showLoading();
                self->loadForYou();
            }
        });
        if (popup) popup->show();
        return;
    }

    m_forYouBusy = true;
    auto requestToken = m_requestGeneration;

    paimon::foryou::RecommendationEngine::get().planQueries(
        [self, requestToken](std::vector<paimon::foryou::FeedQuery> queries) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (!self->getParent()) return;
            if (self->m_requestGeneration != requestToken) return;
            if (self->m_currentType != "foryou") return;

            self->m_forYouBusy = false;
            self->m_forYouQueryQueue = std::move(queries);
            self->startForYouQueries();
        });
}

void LeaderboardLayer::startForYouQueries() {
    if (m_forYouQueryQueue.empty()) {
        finishForYouQueries();
        return;
    }
    GameLevelManager::get()->m_levelManagerDelegate = this;
    fireNextForYouQuery();
}

void LeaderboardLayer::fireNextForYouQuery() {
    if (!m_forYouActive || m_currentType != "foryou") return;

    while (m_forYouQueryIndex < static_cast<int>(m_forYouQueryQueue.size()) &&
           !m_forYouQueryQueue[m_forYouQueryIndex].searchObj) {
        m_forYouQueryIndex++;
    }
    if (m_forYouQueryIndex >= static_cast<int>(m_forYouQueryQueue.size())) {
        finishForYouQueries();
        return;
    }

    GameLevelManager::get()->m_levelManagerDelegate = this;
    GameLevelManager::get()->getOnlineLevels(m_forYouQueryQueue[m_forYouQueryIndex].searchObj);
}

void LeaderboardLayer::finishForYouQueries() {
    if (m_currentType != "foryou") return;

    int feedSize = static_cast<int>(std::clamp<int64_t>(
        Mod::get()->getSavedValue<int64_t>("for-you-feed-size", 12), 3, 40));

    Ref<LeaderboardLayer> self = this;
    auto requestToken = m_requestGeneration;
    m_forYouBusy = true;

    paimon::foryou::RecommendationEngine::get().rank(m_forYouCandidates, feedSize,
        [self, requestToken](std::vector<paimon::foryou::Recommendation> feed) {
            if (paimon::isRuntimeShuttingDown()) return;
            if (!self->getParent()) return;
            if (self->m_requestGeneration != requestToken) return;
            if (self->m_currentType != "foryou") return;

            self->m_forYouBusy = false;
            self->m_forYouFeed = std::move(feed);
            self->m_dataLoaded = true;
            self->m_thumbLoaded = true;
            self->createForYouList();
            self->checkLoadingComplete();
        });
}

static CCNode* lbStatChip(char const* frameName, std::string const& value, float iconScale = 0.5f) {
    auto node = CCNode::create();
    node->setAnchorPoint({0.f, 0.5f});

    float x = 0.f;
    if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(frameName)) {
        icon->setScale(iconScale);
        icon->setAnchorPoint({0.f, 0.5f});
        icon->setPosition({0.f, 7.f});
        node->addChild(icon);
        x = icon->getScaledContentSize().width + 3.f;
    }

    auto label = CCLabelBMFont::create(value.c_str(), "bigFont.fnt");
    label->setScale(0.34f);
    label->setAnchorPoint({0.f, 0.5f});
    label->setPosition({x, 7.f});
    label->setColor({205, 210, 230});
    node->addChild(label);

    node->setContentSize({x + label->getScaledContentSize().width, 14.f});
    return node;
}

// keep large counts from widening the row.
static std::string lbShortCount(int value) {
    if (value >= 1000000) return fmt::format("{:.1f}M", value / 1000000.f);
    if (value >= 10000) return fmt::format("{}K", value / 1000);
    return fmt::format("{}", value);
}

void LeaderboardLayer::createForYouList() {
    this->removeChildByID("paimon-leaderboard-list"_spr);
    m_scroll = nullptr;

    auto winSize = CCDirector::get()->getWinSize();
    auto& loc = Localization::get();

    auto container = CCNode::create();
    container->setID("paimon-leaderboard-list"_spr);
    this->addChild(container);

    auto topMenu = CCMenu::create();
    topMenu->setPosition({0, 0});
    container->addChild(topMenu, 20);

    float const topY = winSize.height - 24.f;
    if (auto* refreshSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_updateBtn_001.png")) {
        float const maxSide = std::max(refreshSpr->getContentSize().width, refreshSpr->getContentSize().height);
        float const scale = maxSide > 0.f ? (28.f / maxSide) : 0.65f;
        auto* refreshBtn = CCMenuItemSpriteExtra::create(refreshSpr, this,
            menu_selector(LeaderboardLayer::onForYouRefresh));
        refreshBtn->setScale(scale);
        refreshBtn->m_baseScale = scale;
        refreshBtn->setPosition({winSize.width - 26.f, topY});
        PaimonButtonHighlighter::registerButton(refreshBtn);
        topMenu->addChild(refreshBtn);
    }

    if (auto* prefsSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn_001.png")) {
        float const maxSide = std::max(prefsSpr->getContentSize().width, prefsSpr->getContentSize().height);
        float const scale = maxSide > 0.f ? (28.f / maxSide) : 0.45f;
        auto* prefsBtn = CCMenuItemSpriteExtra::create(prefsSpr, this,
            menu_selector(LeaderboardLayer::onForYouPreferences));
        prefsBtn->setScale(scale);
        prefsBtn->m_baseScale = scale;
        prefsBtn->setPosition({winSize.width - 60.f, topY});
        PaimonButtonHighlighter::registerButton(prefsBtn);
        topMenu->addChild(prefsBtn);
    }

    // shared frame geometry for empty and populated states.
    float const listW = std::min(456.f, winSize.width - 48.f);
    float const listH = winSize.height - 74.f;
    float const listCX = winSize.width / 2.f;
    float const listCY = 16.f + listH / 2.f;

    if (auto* listBg = paimon::ui::makeInset({listW, listH}, 215, {14, 16, 26})) {
        listBg->setAnchorPoint({0.5f, 0.5f});
        listBg->setPosition({listCX, listCY});
        container->addChild(listBg, 0);
    }

    if (auto* borders = geode::ListBorders::create()) {
        borders->setContentSize({listW, listH});
        borders->setPosition({listCX, listCY});
        container->addChild(borders, 30);
    }

    if (m_forYouFeed.empty()) {
        auto emptyIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_likesIcon_001.png");
        if (!emptyIcon) emptyIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");
        if (emptyIcon) {
            emptyIcon->setScale(0.9f);
            emptyIcon->setOpacity(110);
            emptyIcon->setPosition({listCX, listCY + 22.f});
            container->addChild(emptyIcon, 5);
        }

        auto lbl = CCLabelBMFont::create(loc.getString("foryou.no_results").c_str(), "chatFont.fnt");
        lbl->setScale(0.58f);
        lbl->setColor({220, 224, 240});
        lbl->setPosition({listCX, listCY - 14.f});
        paimon::ui::shrinkLabelToFit(lbl, listW - 40.f);
        container->addChild(lbl, 5);
        return;
    }

    float const scrollW = listW - 8.f;
    float const scrollH = listH - 10.f;
    auto scroll = ScrollLayer::create({scrollW, scrollH});
    if (scroll) scroll->setAnchorPoint({0.f, 0.f});
    scroll->setPosition({listCX - scrollW / 2.f, listCY - scrollH / 2.f});
    container->addChild(scroll, 10);
    m_scroll = scroll;

    if (auto* scrollbar = geode::Scrollbar::create(scroll)) {
        scrollbar->setPosition({listCX + listW * 0.5f + 10.f, listCY});
        container->addChild(scrollbar, 31);
    }

    float const cardW = listW - 16.f;
    float const cardH = 96.f;
    float const cardSpacing = 6.f;

    float totalH = m_forYouFeed.size() * (cardH + cardSpacing) + cardSpacing;
    if (totalH < scrollH) totalH = scrollH;

    auto content = scroll->m_contentLayer;
    content->setContentSize({scrollW, totalH});

    Ref<LeaderboardLayer> self = this;
    bool showTags = Mod::get()->getSavedValue<bool>("for-you-use-tags", true) &&
                    paimon::foryou::LevelTagsClient::isAvailable();

    for (size_t i = 0; i < m_forYouFeed.size(); i++) {
        auto const& pick = m_forYouFeed[i];
        GJGameLevel* level = pick.level;
        if (!level) continue;
        int levelID = level->m_levelID;

        float cardY = totalH - (i + 1) * (cardH + cardSpacing);

        auto card = CCNode::create();
        card->setContentSize({cardW, cardH});
        card->setAnchorPoint({0.5f, 0.f});
        card->setPosition({scrollW / 2.f, cardY});
        content->addChild(card, 5);

        ccColor3B rowTint = (i % 2 == 0) ? ccColor3B{24, 28, 44} : ccColor3B{19, 22, 36};
        if (auto* cardBg = paimon::ui::makeInset({cardW, cardH}, 240, rowTint)) {
            card->addChild(cardBg, 0);
        }
        if (auto* cardBorder = geode::NineSlice::create("GJ_square07.png")) {
            cardBorder->setScaleMultiplier(0.5f);
            cardBorder->setContentSize({cardW, cardH});
            cardBorder->setAnchorPoint({0.f, 0.f});
            cardBorder->setOpacity(55);
            card->addChild(cardBorder, 1);
        }

        float const thumbW = 108.f;
        float const thumbPad = 5.f;
        float const thumbH = cardH - thumbPad * 2.f;

        auto clipper = paimon::ScissorClipNode::create();
        clipper->setContentSize({thumbW, thumbH});
        clipper->setAnchorPoint({0, 0});
        clipper->setPosition({thumbPad, thumbPad});

        auto stencil = PaimonDrawNode::create();
        {
            auto cs = clipper->getContentSize();
            CCPoint rect[4] = { ccp(0,0), ccp(cs.width,0), ccp(cs.width,cs.height), ccp(0,cs.height) };
            ccColor4F white = {1,1,1,1};
            stencil->drawPolygon(rect, 4, white, 0, white);
        }
        clipper->setStencil(stencil);
        card->addChild(clipper, 2);

        auto thumbPlaceholder = CCLayerColor::create({12, 13, 22, 255});
        thumbPlaceholder->setContentSize(clipper->getContentSize());
        thumbPlaceholder->setTag(101);
        clipper->addChild(thumbPlaceholder, 0);

        if (auto* fallbackDiff = lbMakeFaceOnlyDifficulty(level, 34.f)) {
            if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(fallbackDiff)) {
                rgba->setOpacity(145);
            }
            fallbackDiff->setPosition(clipper->getContentSize() / 2);
            fallbackDiff->setTag(102);
            clipper->addChild(fallbackDiff, 1);
        }

        auto createThumbSprite = [clipper](CCTexture2D* tex) {
            if (!tex || !clipper) return;
            clipper->removeChildByTag(101);
            clipper->removeChildByTag(102);

            auto sprite = CCSprite::createWithTexture(tex);
            if (!sprite) return;
            CCSize cs = clipper->getContentSize();
            float sx = cs.width / sprite->getContentSize().width;
            float sy = cs.height / sprite->getContentSize().height;
            sprite->setScale(std::max(sx, sy));
            sprite->setPosition(cs / 2);
            sprite->setOpacity(0);
            sprite->runAction(CCFadeIn::create(0.4f));
            clipper->addChild(sprite, 2);
        };

        auto localTex = LocalThumbs::get().loadTexture(levelID);
        if (localTex) {
            createThumbSprite(localTex);
        } else if (levelID > 0) {
            std::string fileName = fmt::format("{}.png", levelID);
            Ref<CCClippingNode> safeClipper = clipper;
            auto requestToken = self->m_requestGeneration;
            ThumbnailLoader::get().requestLoad(levelID, fileName, [self, safeClipper, createThumbSprite, requestToken](CCTexture2D* tex, bool) {
                Ref<CCTexture2D> textureRef = tex;
                geode::Loader::get()->queueInMainThread([self, safeClipper, textureRef, createThumbSprite, requestToken] {
                    if (paimon::isRuntimeShuttingDown()) return;
                    if (!self->getParent()) return;
                    if (self->m_requestGeneration != requestToken) return;
                    if (safeClipper->getParent() && textureRef) createThumbSprite(textureRef.data());
                });
            });
        }

        auto thumbGrad = CCLayerGradient::create({0, 0, 0, 0}, {rowTint.r, rowTint.g, rowTint.b, 220}, {1, 0});
        thumbGrad->setContentSize({20.f, thumbH});
        thumbGrad->setPosition({thumbW - 20.f, 0});
        clipper->addChild(thumbGrad, 10);

        if (auto* cellMenu = LeaderboardViewportMenu::create(scroll)) {
            cellMenu->setContentSize({cardW, cardH});
            card->addChild(cellMenu, 50);

            auto hitArea = CCSprite::create();
            if (hitArea) {
                hitArea->setTextureRect(CCRect(0, 0, 1, 1));
                hitArea->setScaleX(cardW);
                hitArea->setScaleY(cardH);
                hitArea->setOpacity(0);

                auto playBtn = CCMenuItemSpriteExtra::create(hitArea, self, menu_selector(LeaderboardLayer::onForYouPlayLevel));
                playBtn->setUserObject(level);
                playBtn->setPosition({cardW / 2.f, cardH / 2.f});
                PaimonButtonHighlighter::registerButton(playBtn);
                cellMenu->addChild(playBtn, 100);
            }
        }

        // Center Info Column: 5 strict non-overlapping horizontal bands inside cardH = 96pt
        float const textX = thumbPad + thumbW + 9.f; // 122.f
        float const textMaxW = std::max(80.f, cardW - textX - 50.f);

        // Band 1 (y = 81): Level title
        auto nameLbl = CCLabelBMFont::create(level->m_levelName.c_str(), "bigFont.fnt");
        nameLbl->setScale(0.44f);
        nameLbl->setAnchorPoint({0.f, 0.5f});
        nameLbl->setPosition({textX, 81.f});
        paimon::ui::shrinkLabelToFit(nameLbl, textMaxW);
        card->addChild(nameLbl, 10);

        // Band 2 (y = 65): Creator
        if (level->m_creatorName.size() > 0) {
            auto creatorLbl = CCLabelBMFont::create(
                ("by " + std::string(level->m_creatorName)).c_str(), "goldFont.fnt");
            creatorLbl->setScale(0.38f);
            creatorLbl->setAnchorPoint({0.f, 0.5f});
            creatorLbl->setPosition({textX, 65.f});
            paimon::ui::shrinkLabelToFit(creatorLbl, textMaxW);
            card->addChild(creatorLbl, 10);
        }

        // Band 3 (y = 46): Single horizontal stats strip (face + stars + length + likes + downloads)
        {
            float statX = textX;
            float const statLimitX = cardW - 50.f;

            if (auto* diffSpr = lbMakeFaceOnlyDifficulty(level, 17.f)) {
                diffSpr->setPosition({statX + 9.f, 46.f});
                card->addChild(diffSpr, 10);
                statX += 22.f;
            }

            auto addStat = [&](char const* frame, std::string const& value, float scale) {
                auto chip = lbStatChip(frame, value, scale);
                float const chipW = chip->getContentSize().width;
                if (statX + chipW > statLimitX) return;
                chip->setPosition({statX, 46.f});
                card->addChild(chip, 10);
                statX += chipW + 8.f;
            };

            int const stars = level->m_stars.value();
            if (stars > 0) {
                addStat("GJ_starsIcon_001.png", fmt::format("{}", stars), 0.48f);
            }

            static char const* const kLengthNames[] = {"Tiny", "Short", "Medium", "Long", "XL"};
            std::string lengthName = level->isPlatformer()
                ? "Plat."
                : kLengthNames[std::clamp(level->m_levelLength, 0, 4)];
            addStat("GJ_timeIcon_001.png", lengthName, 0.46f);
            addStat("GJ_likesIcon_001.png", lbShortCount(level->m_likes), 0.38f);
            addStat("GJ_downloadsIcon_001.png", lbShortCount(level->m_downloads), 0.38f);
        }

        // Band 4 (y = 28): Recommendation reason
        if (!pick.reasonKey.empty()) {
            std::string reason = loc.getString(pick.reasonKey);
            if (!pick.reasonArg.empty() && reason.find("{}") != std::string::npos) {
                reason = fmt::format(fmt::runtime(reason), pick.reasonArg);
            }
            auto reasonLbl = CCLabelBMFont::create(reason.c_str(), "chatFont.fnt");
            reasonLbl->setScale(0.42f);
            reasonLbl->setColor({255, 202, 128});
            reasonLbl->setOpacity(235);
            reasonLbl->setAnchorPoint({0.f, 0.5f});
            reasonLbl->setPosition({textX, 28.f});
            paimon::ui::shrinkLabelToFit(reasonLbl, textMaxW);
            card->addChild(reasonLbl, 10);
        }

        // Band 5 (y = 12, height 14pt -> spans [5..19]): Compact tag pills
        if (showTags && !pick.tags.empty()) {
            float tagX = textX;
            float const tagRowLimit = cardW - 50.f;
            for (size_t t = 0; t < pick.tags.size() && t < 4; t++) {
                auto const& tagName = pick.tags[t];

                auto* tagLbl = CCLabelBMFont::create(tagName.c_str(), "bigFont.fnt");
                tagLbl->setScale(0.26f);
                float const pillW = std::clamp(tagLbl->getScaledContentSize().width + 12.f, 28.f, 92.f);
                constexpr float kTagH = 14.f;
                if (tagX + pillW > tagRowLimit) break;

                ccColor3B tagCol{80, 95, 130};
                if (auto info = paimon::foryou::LevelTagsClient::get().infoFor(tagName)) {
                    tagCol = info->color;
                }
                ccColor3B const fillCol{
                    static_cast<GLubyte>(tagCol.r * 0.42f),
                    static_cast<GLubyte>(tagCol.g * 0.42f),
                    static_cast<GLubyte>(tagCol.b * 0.42f)
                };

                auto* pill = CCNode::create();
                pill->setContentSize({pillW, kTagH});
                pill->setAnchorPoint({0.f, 0.5f});
                pill->setPosition({tagX, 12.f});

                if (auto* pBg = paimon::ui::makeInset({pillW, kTagH}, 215, fillCol)) {
                    pill->addChild(pBg, 0);
                }
                if (auto* pBorder = geode::NineSlice::create("GJ_square07.png")) {
                    pBorder->setScaleMultiplier(0.35f);
                    pBorder->setContentSize({pillW, kTagH});
                    pBorder->setAnchorPoint({0.f, 0.f});
                    pBorder->setColor(tagCol);
                    pBorder->setOpacity(200);
                    pill->addChild(pBorder, 1);
                }
                paimon::ui::shrinkLabelToFit(tagLbl, pillW - 8.f);
                tagLbl->setPosition({pillW * 0.5f, kTagH * 0.5f + 0.5f});
                tagLbl->setColor({255, 255, 255});
                pill->addChild(tagLbl, 2);

                card->addChild(pill, 10);
                tagX += pillW + 4.f;
            }
        }

        if (auto* actionMenu = LeaderboardViewportMenu::create(scroll)) {
            card->addChild(actionMenu, 60);

            auto playSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_playBtn2_001.png");
            if (!playSpr) playSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_playBtn_001.png");
            if (playSpr) {
                auto playBtnVis = CCMenuItemSpriteExtra::create(playSpr, self,
                    menu_selector(LeaderboardLayer::onForYouPlayLevel));
                playBtnVis->setUserObject(level);
                playBtnVis->setScale(0.44f);
                playBtnVis->m_baseScale = 0.44f;
                playBtnVis->setPosition({cardW - 24.f, cardH / 2.f - 6.f});
                playBtnVis->m_scaleMultiplier = 1.06f;
                PaimonButtonHighlighter::registerButton(playBtnVis);
                actionMenu->addChild(playBtnVis);
            }

            if (auto dismissSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_deleteIcon_001.png")) {
                dismissSpr->setOpacity(170);
                auto dismissBtn = CCMenuItemSpriteExtra::create(dismissSpr, self,
                    menu_selector(LeaderboardLayer::onForYouDismiss));
                dismissBtn->setUserObject(level);
                dismissBtn->setScale(0.34f);
                dismissBtn->m_baseScale = 0.34f;
                dismissBtn->setPosition({cardW - 14.f, cardH - 13.f});
                dismissBtn->m_scaleMultiplier = 1.1f;
                PaimonButtonHighlighter::registerButton(dismissBtn);
                actionMenu->addChild(dismissBtn);
            }
        }
    }

    scroll->moveToTop();
}

void LeaderboardLayer::onForYouRefresh(CCObject*) {
    if (m_forYouBusy) return;
    showLoading();
    loadForYou();
}

void LeaderboardLayer::onForYouPreferences(CCObject*) {
    Ref<LeaderboardLayer> self = this;
    auto popup = paimon::foryou::ForYouPreferencesPopup::create([self]() {
        if (self->getParent() && self->m_currentType == "foryou") {
            self->showLoading();
            self->loadForYou();
        }
    });
    if (popup) popup->show();
}

void LeaderboardLayer::onForYouDismiss(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto level = typeinfo_cast<GJGameLevel*>(btn->getUserObject());
    if (!level) return;

    int levelID = level->m_levelID;
    auto& profile = paimon::foryou::TasteProfile::get();

    std::vector<std::string> dismissedTags;
    for (auto const& pick : m_forYouFeed) {
        if (pick.level && static_cast<int>(pick.level->m_levelID) == levelID) {
            dismissedTags = pick.tags;
            break;
        }
    }
    profile.onLevelDismissed(level, dismissedTags);
    profile.save();

    std::erase_if(m_forYouFeed, [levelID](paimon::foryou::Recommendation const& pick) {
        return pick.level && static_cast<int>(pick.level->m_levelID) == levelID;
    });

    PaimonNotify::show(
        Localization::get().getString("foryou.dismissed").c_str(),
        NotificationIcon::Info);

    createForYouList();
}

void LeaderboardLayer::onForYouPlayLevel(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto level = typeinfo_cast<GJGameLevel*>(btn->getUserObject());
    if (!level) return;

    auto savedLevel = GameLevelManager::get()->getSavedLevel(level->m_levelID);
    GJGameLevel* levelToUse = savedLevel ? savedLevel : level;

    auto layer = paimon::compat::createLevelInfoLayer(levelToUse, false);
    auto infoScene = CCScene::create();
    infoScene->addChild(layer);
    TransitionManager::get().pushScene(infoScene);
}

void LeaderboardLayer::onViewLevel(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto level = typeinfo_cast<GJGameLevel*>(btn->getUserObject());
    if (level) {
        auto savedLevel = GameLevelManager::get()->getSavedLevel(level->m_levelID);
        GJGameLevel* levelToUse = level;

        if (savedLevel) {
            levelToUse = savedLevel;
        }

        auto layer = paimon::compat::createLevelInfoLayer(levelToUse, false);
        auto infoScene = CCScene::create();
        infoScene->addChild(layer);
        TransitionManager::get().pushScene(infoScene);
    }
}

float LeaderboardLayer::getAudioBassLevel() {
    if (!m_fftDSP || !m_musicPlaying) return 0.f;

    FMOD_DSP_PARAMETER_FFT* fftData = nullptr;
    FMOD_RESULT result = m_fftDSP->getParameterData(
        FMOD_DSP_FFT_SPECTRUMDATA, (void**)&fftData, nullptr, nullptr, 0);
    
    if (result != FMOD_OK || !fftData || fftData->numchannels < 1) return 0.f;

    float bassSum = 0.f;
    int bassBins = std::min(8, fftData->length);
    for (int i = 0; i < bassBins; i++) {
        bassSum += fftData->spectrum[0][i];
    }
    float bassAvg = (bassBins > 0) ? bassSum / bassBins : 0.f;

    float midSum = 0.f;
    int midStart = std::min(8, fftData->length);
    int midEnd = std::min(32, fftData->length);
    for (int i = midStart; i < midEnd; i++) {
        midSum += fftData->spectrum[0][i];
    }
    float midAvg = (midEnd > midStart) ? midSum / (midEnd - midStart) : 0.f;

    return bassAvg * 0.7f + midAvg * 0.3f;
}

void LeaderboardLayer::updateAudioReactive(float dt) {
    m_audioReactTime += dt;

    float rawBass = getAudioBassLevel();
    
    float normalizedBass = std::min(1.f, rawBass * 12.f);
    
    float delta = normalizedBass - m_prevBassLevel;
    m_prevBassLevel = normalizedBass;
    
    float beatThreshold = 0.15f;
    if (delta > beatThreshold) {
        m_beatPulse = std::min(1.f, m_beatPulse + delta * 2.5f);
    }
    
    m_beatPulse = std::max(0.f, m_beatPulse - dt * 3.5f);
    
    float targetGlow = normalizedBass * 0.6f;
    m_glowPulse += (targetGlow - m_glowPulse) * std::min(1.f, dt * 8.f);
    
    m_bgPulse += (normalizedBass * 0.4f - m_bgPulse) * std::min(1.f, dt * 6.f);
    
    m_particleBoost = std::max(0.f, m_particleBoost - dt * 2.f);
    if (delta > beatThreshold * 1.2f) {
        m_particleBoost = std::min(1.f, m_particleBoost + 0.5f);
    }
    
    if (m_glowOverlay) {
        float t = (std::sin(m_audioReactTime * 0.5f) + 1.f) * 0.5f;
        GLubyte r = (GLubyte)(m_themeColorA.r + (m_themeColorB.r - m_themeColorA.r) * t);
        GLubyte g = (GLubyte)(m_themeColorA.g + (m_themeColorB.g - m_themeColorA.g) * t);
        GLubyte b = (GLubyte)(m_themeColorA.b + (m_themeColorB.b - m_themeColorA.b) * t);
        m_glowOverlay->setColor({r, g, b});
        
        float glowAlpha = m_glowPulse * 18.f + m_beatPulse * 25.f;
        m_glowOverlay->setOpacity((GLubyte)std::min(45.f, glowAlpha));
    }
    
    if (m_beatFlash) {
        float flashAlpha = m_beatPulse * 35.f;
        m_beatFlash->setOpacity((GLubyte)std::min(30.f, flashAlpha));
    }
    
    if (m_bgSprite) {
        if (auto paimonSprite = typeinfo_cast<LeaderboardPaimonSprite*>(m_bgSprite)) {
            float baseBrightness = 1.0f + m_bgPulse * 0.3f + m_beatPulse * 0.15f;
            paimonSprite->m_brightness = baseBrightness;
        }
    }
    
    if (m_bgOverlay) {
        float baseOverlay = 100.f;
        float overlayReduction = m_beatPulse * 30.f + m_glowPulse * 15.f;
        m_bgOverlay->setOpacity((GLubyte)std::max(40.f, baseOverlay - overlayReduction));
    }
    
    if (m_particleBoost > 0.3f && m_particleContainer) {
        spawnThemeParticle(0.f);
    }
}

void LeaderboardLayer::update(float dt) {
    m_blurTime += dt;
    
    if (m_bgSprite) {
        if (!m_bgSpriteCastCached) {
            m_bgSpriteCastCached = true;
            m_cachedPaimonSprite = typeinfo_cast<LeaderboardPaimonSprite*>(m_bgSprite);
        }
        if (m_cachedPaimonSprite) {
             float intensity = 0.75f + std::sin(m_blurTime * 1.0f) * 0.75f;
             static_cast<LeaderboardPaimonSprite*>(m_cachedPaimonSprite)->m_intensity = intensity;
        }
    }
    
    if (m_musicPlaying && m_fftDSP) {
        updateAudioReactive(dt);
    } else {
        if (m_glowOverlay) m_glowOverlay->setOpacity(0);
        if (m_beatFlash) m_beatFlash->setOpacity(0);
        m_beatPulse = 0.f;
        m_glowPulse = 0.f;
        m_bgPulse = 0.f;
        m_particleBoost = 0.f;
    }
}

void LeaderboardLayer::applyBackground(CCTexture2D* texture) {
    if (!texture) return;

    log::info("[LeaderboardLayer] Applying background texture: {}", texture);

    auto winSize = CCDirector::get()->getWinSize();
    
    auto newSprite = createLeaderboardBlurredSprite(texture, winSize, 0.095f);
    
    if (newSprite) {
        newSprite->setPosition(winSize / 2);
        newSprite->setZOrder(-5);
        newSprite->setOpacity(0);
        
        auto shader = BlurSystem::getInstance()->getRealtimeBlurShader();
        if (!shader) shader = paimon::shaders::getBlurSinglePassShader();
        if (shader) {
            newSprite->setShaderProgram(shader);
            newSprite->m_intensity = 0.0f;
            newSprite->m_texSize = newSprite->getTexture()->getContentSizeInPixels();
        }
        
        this->addChild(newSprite);
        
        float duration = 0.5f;
        newSprite->runAction(CCFadeIn::create(duration));
        
        auto breathe = CCRepeatForever::create(CCSequence::create(
            CCScaleTo::create(6.0f, 1.05f),
            CCScaleTo::create(6.0f, 1.0f),
            nullptr
        ));
        newSprite->runAction(breathe);
        
        if (m_bgSprite) {
            m_bgSprite->stopAllActions();
            m_bgSprite->runAction(CCSequence::create(
                CCFadeOut::create(duration),
                CCCallFunc::create(m_bgSprite, callfunc_selector(CCNode::removeFromParent)),
                nullptr
            ));
        }
        
        m_bgSprite = newSprite;
    }
    
    if (m_bgOverlay) {
        m_bgOverlay->stopAllActions();
        m_bgOverlay->runAction(CCFadeTo::create(0.5f, 100));
    }
}

void LeaderboardLayer::updateTabBackgroundTint(std::string const& type) {
    if (!m_bgGradient) return;
    ccColor3B target = {135, 92, 34};
    if (type == "weekly") {
        target = {72, 48, 148};
    } else if (type == "foryou") {
        target = {118, 42, 82};
    }
    m_bgGradient->stopAllActions();
    m_bgGradient->runAction(CCTintTo::create(0.35f, target.r, target.g, target.b));
}

void LeaderboardLayer::updateBackground(int levelID) {
    log::info("[LeaderboardLayer] Updating background for levelID: {}", levelID);
    int requestToken = static_cast<int>(m_requestGeneration);

    if (levelID <= 0) {
        if (m_bgSprite) {
            m_bgSprite->stopAllActions();
            m_bgSprite->runAction(CCSequence::create(
                CCFadeOut::create(0.5f),
                CCCallFunc::create(m_bgSprite, callfunc_selector(CCNode::removeFromParent)),
                nullptr
            ));
            m_bgSprite = nullptr;
        }
        if (m_bgOverlay) {
            m_bgOverlay->stopAllActions();
            m_bgOverlay->runAction(CCFadeTo::create(0.5f, 0));
        }
        return;
    }

    auto texture = LocalThumbs::get().loadTexture(levelID);
    if (texture) {
        if (static_cast<int>(m_requestGeneration) != requestToken) return;
        applyBackground(texture);
    } else {
        std::string fileName = fmt::format("{}.png", levelID);
        Ref<LeaderboardLayer> self = this;
        ThumbnailLoader::get().requestLoad(levelID, fileName, [self, requestToken](CCTexture2D* tex, bool) {
            if (!(self->getParent() || self->isRunning())) return;
            if (static_cast<int>(self->m_requestGeneration) != requestToken) return;
            if (self->m_forYouActive || self->m_currentType == "foryou") return;
            if (tex) {
                self->applyBackground(tex);
            }
        });
    }
}

void LeaderboardLayer::loadLevelsFinished(CCArray* levels, char const* key, int) {
    loadLevelsFinished(levels, key);
}

void LeaderboardLayer::loadLevelsFinished(CCArray* levels, char const*) {
    if (!levels) return;

    if (m_forYouActive) {
        if (m_currentType != "foryou") return;
        if (m_pendingLevelGeneration != m_requestGeneration) return;
        for (auto* level : CCArrayExt<GJGameLevel*>(levels)) {
            if (level) m_forYouCandidates.push_back(level);
        }
        m_forYouQueryIndex++;
        if (m_forYouQueryIndex < static_cast<int>(m_forYouQueryQueue.size())) {
            fireNextForYouQuery();
        } else {
            finishForYouQueries();
        }
        return;
    }

    if (m_currentType != "daily" && m_currentType != "weekly") return;
    if (m_pendingLevelGeneration != m_requestGeneration) return;

    for (auto* downloadedLevel : CCArrayExt<GJGameLevel*>(levels)) {
        if (!downloadedLevel) continue;
        
        if (m_featuredLevel && m_featuredLevel->m_levelID == downloadedLevel->m_levelID) {
            m_featuredLevel->m_levelName = downloadedLevel->m_levelName;
            m_featuredLevel->m_creatorName = downloadedLevel->m_creatorName;
            m_featuredLevel->m_stars = downloadedLevel->m_stars;
            m_featuredLevel->m_difficulty = downloadedLevel->m_difficulty;
            m_featuredLevel->m_demon = downloadedLevel->m_demon;
            m_featuredLevel->m_demonDifficulty = downloadedLevel->m_demonDifficulty;
            m_featuredLevel->m_userID = downloadedLevel->m_userID;
            m_featuredLevel->m_accountID = downloadedLevel->m_accountID;
            m_featuredLevel->m_levelString = downloadedLevel->m_levelString;
            m_featuredLevel->m_songID = downloadedLevel->m_songID;
            m_featuredLevel->m_audioTrack = downloadedLevel->m_audioTrack;
            m_featuredLevel->m_songIDs = downloadedLevel->m_songIDs;
            m_featuredLevel->m_sfxIDs = downloadedLevel->m_sfxIDs;
        }
    }
    
    updateLevelInfo();
}

void LeaderboardLayer::loadLevelsFailed(char const* key, int) {
    loadLevelsFailed(key);
}

void LeaderboardLayer::loadLevelsFailed(char const*) {
    if (m_forYouActive) {
        if (m_currentType != "foryou") return;
        if (m_pendingLevelGeneration != m_requestGeneration) return;
        m_forYouQueryIndex++;
        if (m_forYouQueryIndex < static_cast<int>(m_forYouQueryQueue.size())) {
            fireNextForYouQuery();
        } else {
            finishForYouQueries();
        }
        return;
    }

    if (m_currentType != "daily" && m_currentType != "weekly") return;
    if (m_pendingLevelGeneration != m_requestGeneration) return;
}

void LeaderboardLayer::setupPageInfo(std::string, char const*) {
}

void LeaderboardLayer::updateLevelInfo() {
    if (!m_featuredLevel) return;

    auto container = this->getChildByID("paimon-leaderboard-list"_spr);
    if (!container) return;

    auto findByTag = [&](auto const& self, CCNode* parent, int tag) -> CCNode* {
        if (!parent) return nullptr;
        auto children = parent->getChildren();
        if (!children) return nullptr;
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            if (!child) continue;
            if (child->getTag() == tag) return child;
            auto found = self(self, child, tag);
            if (found) return found;
        }
        return nullptr;
    };

    auto winSize = CCDirector::get()->getWinSize();
    float cardW = std::min(510.f, winSize.width - 56.f);
    float nameMaxW = cardW - 44.f;

    if (auto nameLbl = typeinfo_cast<CCLabelBMFont*>(findByTag(findByTag, container, TAG_NAME_LABEL))) {
        nameLbl->setScale(0.82f);
        nameLbl->setString(m_featuredLevel->m_levelName.c_str());
        if (nameLbl->getScaledContentSize().width > nameMaxW) {
            nameLbl->setScale(nameLbl->getScale() * (nameMaxW / nameLbl->getScaledContentSize().width));
        }
    }

    if (auto creatorLbl = typeinfo_cast<CCLabelBMFont*>(findByTag(findByTag, container, TAG_CREATOR_LABEL))) {
        std::string creatorStr = m_featuredLevel->m_creatorName.size() > 0
            ? "by " + std::string(m_featuredLevel->m_creatorName)
            : "";
        creatorLbl->setScale(0.50f);
        creatorLbl->setString(creatorStr.c_str());
        if (creatorLbl->getScaledContentSize().width > nameMaxW) {
            creatorLbl->setScale(creatorLbl->getScale() * (nameMaxW / creatorLbl->getScaledContentSize().width));
        }
    }

    if (auto chip = findByTag(findByTag, container, TAG_DIFF_SPRITE)) {
        lbFillDiffChip(chip, m_featuredLevel);
    }
}

void LeaderboardLayer::checkLoadingComplete() {
    if (m_dataLoaded && m_thumbLoaded) {
        dismissLoading();

        if (m_isLoadingTab) {
            m_isLoadingTab = false;
            for (auto tab : m_tabs) {
                tab->setEnabled(true);
            }
        }

        if (m_featuredLevel) {
            startCaveMusic();
            auto colors = LevelColors::get().getPair(m_featuredLevel->m_levelID);
            if (colors.has_value()) {
                m_themeColorA = colors->a;
                m_themeColorB = colors->b;
            } else {
                if (m_currentType == "daily") {
                    m_themeColorA = {255, 200, 50};
                    m_themeColorB = {255, 130, 30};
                } else {
                    m_themeColorA = {130, 100, 255};
                    m_themeColorB = {80, 60, 200};
                }
            }
            createThemeParticles();
        } else if (m_forYouActive && !m_forYouFeed.empty()) {
            m_themeColorA = {255, 100, 120};
            m_themeColorB = {200, 60, 100};
            createThemeParticles();
        }
    }
}

void LeaderboardLayer::clearParticles() {
    this->unschedule(schedule_selector(LeaderboardLayer::spawnThemeParticle));
    if (m_particleContainer) {
        m_particleContainer->removeAllChildren();
    }
}

void LeaderboardLayer::createThemeParticles() {
    clearParticles();
    
    this->schedule(schedule_selector(LeaderboardLayer::spawnThemeParticle), 0.4f);
    
    for (int i = 0; i < 8; i++) {
        spawnThemeParticle(0.f);
    }
}

void LeaderboardLayer::spawnThemeParticle(float) {
    if (!m_particleContainer) return;
    
    if (m_particleContainer->getChildrenCount() > 25) return;

    auto winSize = CCDirector::get()->getWinSize();

    float t = (rand() % 100) / 100.f;
    ccColor3B color = {
        (GLubyte)(m_themeColorA.r + (m_themeColorB.r - m_themeColorA.r) * t),
        (GLubyte)(m_themeColorA.g + (m_themeColorB.g - m_themeColorA.g) * t),
        (GLubyte)(m_themeColorA.b + (m_themeColorB.b - m_themeColorA.b) * t),
    };

    char const* spriteNames[] = {
        "GJ_starsIcon_001.png",
        "GJ_bigStar_001.png",
        "particle_01_001.png",
    };
    int idx = rand() % 3;
    
    CCSprite* particle = nullptr;
    particle = paimon::SpriteHelper::safeCreateWithFrameName(spriteNames[idx]);
    if (!particle) {
        particle = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");
    }
    if (!particle) return;

    particle->setColor(color);
    
    float baseScale = 0.08f + (rand() % 15) / 100.f;
    particle->setScale(baseScale);
    
    float startX = (rand() % (int)winSize.width);
    float startY = -10.f;
    particle->setPosition({startX, startY});
    particle->setOpacity(0);

    m_particleContainer->addChild(particle);

    float duration = 6.f + (rand() % 40) / 10.f;
    float driftX = ((rand() % 100) - 50) * 0.8f;
    float endY = winSize.height + 20.f;

    float fadeIn = 0.8f;
    float fadeOut = 1.5f;
    float holdOpacity = 80 + rand() % 100;

    particle->runAction(CCSpawn::create(
        CCMoveBy::create(duration, {driftX, endY + 10.f}),
        CCSequence::create(
            CCFadeTo::create(fadeIn, (GLubyte)holdOpacity),
            CCDelayTime::create(duration - fadeIn - fadeOut),
            CCFadeTo::create(fadeOut, 0),
            CCCallFunc::create(particle, callfunc_selector(CCNode::removeFromParent)),
            nullptr
        ),
        CCRotateBy::create(duration, (rand() % 2 == 0 ? 1.f : -1.f) * (30.f + rand() % 60)),
        nullptr
    ));
}

void LeaderboardLayer::onHistory(CCObject*) {
    auto scene = LeaderboardHistoryLayer::scene();
    TransitionManager::get().pushScene(scene);
}

void LeaderboardLayer::startCaveMusic() {
    if (!m_featuredLevel) return;
    if (m_musicPlaying) return;
    if (m_leavingForGood) return;

    std::string songPath;
    if (m_featuredLevel->m_songID > 0) {
        if (MusicDownloadManager::sharedState()->isSongDownloaded(m_featuredLevel->m_songID)) {
            songPath = MusicDownloadManager::sharedState()->pathForSong(m_featuredLevel->m_songID);
        }
    } else {
        std::string filename = LevelTools::getAudioFileName(m_featuredLevel->m_audioTrack);
        songPath = CCFileUtils::sharedFileUtils()->fullPathForFilename(filename.c_str(), false);
        if (songPath.empty()) songPath = filename;
    }

    if (songPath.empty()) return;

    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system) return;

    // replace the main channel through gd so volume changes cannot leak old audio.
    engine->playMusic(songPath, true, 0.0f, 0);

    auto* bgCh = lbGetMainBgChannel(engine);
    if (bgCh) {
        if (m_savedCaveMusicPosMs > 0) {
            bgCh->setPosition(m_savedCaveMusicPosMs, FMOD_TIMEUNIT_MS);
            m_savedCaveMusicPosMs = 0;
        } else {
            FMOD::Sound* currentSound = nullptr;
            bgCh->getCurrentSound(&currentSound);
            if (currentSound) {
                unsigned int lengthMs = 0;
                currentSound->getLength(&lengthMs, FMOD_TIMEUNIT_MS);
                if (lengthMs > 10000) {
                    static std::mt19937 gen(std::random_device{}());
                    std::uniform_int_distribution<unsigned int> dist(
                        (unsigned int)(lengthMs * 0.1f), (unsigned int)(lengthMs * 0.8f));
                    bgCh->setPosition(dist(gen), FMOD_TIMEUNIT_MS);
                }
            }
        }
    }

    if (!m_fftDSP) {
        engine->m_system->createDSPByType(FMOD_DSP_TYPE_FFT, &m_fftDSP);
        if (m_fftDSP) {
            m_fftDSP->setParameterInt(FMOD_DSP_FFT_WINDOWSIZE, 512);
        }
    }
    if (m_fftDSP && engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->addDSP(2, m_fftDSP);
    }

    float gameVol = engine->m_musicVolume;
    float targetVol = gameVol * 0.55f;
    if (engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(0.f);
    }
    m_musicPlaying = true;
    m_caveMusicShouldRestore = true;

    m_isFadingCaveIn = true;
    m_isFadingCaveOut = false;
    executeCaveFade(0, AUDIO_FADE_STEPS, 0.f, targetVol, false);
}

void LeaderboardLayer::killCaveMusic() {
    m_isFadingCaveIn = false;
    m_isFadingCaveOut = false;

    removeCaveEffect();

    // stop the channel so menu music cannot leak during a scene transition.
    auto engine = FMODAudioEngine::sharedEngine();
    if (engine && engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->stop();
    }

    m_musicPlaying = false;
    m_caveMusicShouldRestore = false;
}

void LeaderboardLayer::executeCaveFade(int step, int totalSteps, float from, float to, bool fadeOut) {
    auto engine = FMODAudioEngine::sharedEngine();

    if (step > totalSteps) {
        if (fadeOut) {
            killCaveMusic();
        } else {
            if (engine && engine->m_backgroundMusicChannel) {
                engine->m_backgroundMusicChannel->setVolume(to);
            }
            m_isFadingCaveIn = false;
        }
        return;
    }

    float t = static_cast<float>(step) / static_cast<float>(totalSteps);
    float eT = (t < 0.5f) ? (2.f * t * t) : (1.f - std::pow(-2.f * t + 2.f, 2.f) / 2.f);
    float vol = from + (to - from) * eT;

    if (engine && engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(std::max(0.f, std::min(1.f, vol)));
    }

    float stepDelay = (AUDIO_FADE_MS / static_cast<float>(totalSteps)) / 1000.f;
    int next = step + 1;
    int token = m_lifecycleToken;

    Ref<LeaderboardLayer> safeRef = this;
    paimon::scheduleMainThreadDelay(stepDelay, [safeRef, next, totalSteps, from, to, fadeOut, token]() {
        if (!safeRef->getParent()) return;
        if (safeRef->m_lifecycleToken != token) return;
        if (fadeOut && !safeRef->m_isFadingCaveOut) return;
        if (!fadeOut && !safeRef->m_isFadingCaveIn) return;
        safeRef->executeCaveFade(next, totalSteps, from, to, fadeOut);
    });
}

void LeaderboardLayer::applyCaveEffect() {
    paimon::audio::attachCaveEffects(FMODAudioEngine::sharedEngine(), m_lowpassDSP, m_reverbDSP);
}

void LeaderboardLayer::removeCaveEffect() {
    auto engine = FMODAudioEngine::sharedEngine();
    paimon::audio::releaseCaveEffects(engine, m_lowpassDSP, m_reverbDSP);
    if (engine && engine->m_backgroundMusicChannel && m_fftDSP) {
        engine->m_backgroundMusicChannel->removeDSP(m_fftDSP);
    }
    if (m_fftDSP) { m_fftDSP->release(); m_fftDSP = nullptr; }
}

LeaderboardLayer::~LeaderboardLayer() {
    // restore dynamic audio if the scene was replaced unexpectedly.
    if (m_didSuspendDynSong) {
        auto* dsm = DynamicSongManager::get();
        if (dsm && dsm->hasSuspendedPlayback()) {
            dsm->resumeSuspendedPlayback();
        }
        m_didSuspendDynSong = false;
    }

    auto engine = FMODAudioEngine::sharedEngine();
    if (engine && engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(engine->m_musicVolume);
        bool isPaused = false;
        engine->m_backgroundMusicChannel->getPaused(&isPaused);
        if (isPaused) engine->m_backgroundMusicChannel->setPaused(false);
    }
    m_featuredLevel = nullptr;
}
