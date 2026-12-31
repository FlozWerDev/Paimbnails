#include "../utils/FilesystemPath.hpp"
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>
#include "../framework/HookConventions.hpp"
#include "../core/modules/ModuleRegistry.hpp"
#include <Geode/utils/cocos.hpp>
#include "../framework/state/SessionState.hpp"
#include <Geode/utils/file.hpp>
#include "../features/pet/services/PetManager.hpp"
#if defined(GEODE_IS_DESKTOP)
#include "../features/cursor/services/CursorManager.hpp"
#endif
#if defined(GEODE_IS_ANDROID)
#include "../features/android-graphics/AndroidGraphicsManager.hpp"
#endif
#include "../features/volume-scroll/services/VolumeScrollManager.hpp"
#include "../features/dynamic-volume/services/DynamicVolumeManager.hpp"
#include "../features/transitions/services/TransitionManager.hpp"
#include "../features/thumbnails/services/LocalThumbs.hpp"
#include "../features/moderation/ui/VerificationCenterLayer.hpp"
#include "../layers/PaiConfigLayer.hpp"
#include "../layers/PaimonHubLayer.hpp"
#include "../features/backgrounds/services/LayerBackgroundManager.hpp"
#include "../utils/SafeNodeHandle.hpp"
#include "../features/backgrounds/services/BackgroundConfigChanged.hpp"
#include "../features/dynamic-ambient/services/AmbientAnalyzer.hpp"
#include "../features/dynamic-ambient/services/AmbientRuntime.hpp"
#include "../framework/EventBus.hpp"
#include "../features/beat-shaders/services/BeatShaderManager.hpp"
#include "../utils/AnimatedGIFSprite.hpp"
#include "../utils/DominantColors.hpp"
#include "../utils/ImageLoadHelper.hpp"
#include "../utils/AsyncImageLoad.hpp"
#include "../utils/LocalAssetStore.hpp"
#include "../utils/RetainedLazyTextureLoad.hpp"
#include "../utils/ShapeStencil.hpp"
#include "../core/Settings.hpp"
#include "../features/profiles/services/ProfilePicCustomizer.hpp"
#include "../features/profiles/services/ProfilePicRenderer.hpp"
#include "../features/profiles/services/ProfileNameDecorator.hpp"
#include "../features/updates/services/UpdateChecker.hpp"
#include "../utils/AudioInterop.hpp"
#include "../features/dynamic-songs/services/DynamicSongManager.hpp"
#include "../utils/SpriteHelper.hpp"
#include "../utils/Shaders.hpp"
#include "../utils/PaimonNotification.hpp"
#include "../video/VideoPlayer.hpp"
#include "../features/forum/services/ForumApi.hpp"
#include "../features/user-status/services/UserStatusService.hpp"
#include "../features/guide/GuideEvents.hpp"
#include "../features/hidden-paimon/services/HiddenPaimon.hpp"
#include "../utils/ThreadTracker.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "../features/onboarding/WelcomeFlow.hpp"
#include <random>
#include <filesystem>
#include <optional>
#include <string>

using namespace geode::prelude;

namespace {
    bool s_menuServicesInitialized = false;
    bool s_menuServicesScheduled = false;
}

extern void initPetTicker();
extern void initCursorTicker();
extern void initVolumeScrollTicker();
extern void initDynamicVolumeTicker();

class $modify(PaimonMenuLayer, MenuLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "MenuLayer::init");
    }

    struct Fields {
        Ref<CCSprite> m_bgSprite = nullptr;
        Ref<CCLayerColor> m_bgOverlay = nullptr;
        bool m_adaptiveColors = false;
        // cache the button safely without WeakRefPool; other mods may remove it
        paimon::SafeNodeHandle<CCNode> m_hubBtnCached;
        bool m_hubBtnSearched = false;
        int m_adaptiveFrameCounter = 0;
        ccColor3B m_lastAdaptiveColor = {255, 255, 255};
        int m_badgeFrameCounter = 0;
        // decode custom backgrounds off-thread; the loader cancels on scene exit
        paimon::image::RetainedLazyTextureLoad m_bgStaticLoad;
        uint32_t m_profilePhotoGeneration = 0;
        bool m_profileChromeApplied = false;
        paimon::SubscriptionHandle m_bgConfigSubscription = 0;

        ~Fields() {
            if (m_bgConfigSubscription && !paimon::isRuntimeShuttingDown()) {
                paimon::EventBus::get().unsubscribe(m_bgConfigSubscription);
            }
        }
    };

    void setVanillaBackgroundVisible(bool visible) {
        if (auto* bg = this->getChildByID("main-menu-bg")) {
            bg->setVisible(visible);
            bg->setZOrder(-10);
        }
    }

    // shared tail for every return-to-vanilla path: re-show the stock bg,
    // drop our sprite refs, and reset tint/beat/adaptive state.
    void resetToVanillaBackground() {
        this->setVanillaBackgroundVisible(true);
        m_fields->m_bgSprite = nullptr;
        m_fields->m_bgOverlay = nullptr;
        LayerBackgroundManager::get().applyVanillaBackgroundTintFix(this);
        paimon::beat_shaders::BeatShaderManager::get().applyToLayer(this, "menu");
        this->applyAdaptiveColor({255, 255, 255});
    }

    void failBackgroundLoad(CCNode* container, std::string const& reason) {
        if (container && container->getParent()) {
            container->removeFromParent();
        }
        this->resetToVanillaBackground();
        log::warn("[MenuLayer] Background load failed: {}", reason);
    }

    void applyAdaptiveColor(ccColor3B color) {
        auto tintNode = [color](CCNode* node) {
            if (!node) return;
            if (auto btn = typeinfo_cast<ButtonSprite*>(node)) btn->setColor(color);
            else if (auto spr = typeinfo_cast<CCSprite*>(node)) spr->setColor(color);
            else if (auto lbl = typeinfo_cast<CCLabelBMFont*>(node)) lbl->setColor(color);
        };

        static char const* menuIDs[] = {
            "main-menu", "profile-menu", "right-side-menu"
        };
        for (auto const& menuID : menuIDs) {
            if (auto menu = this->getChildByID(menuID)) {
                paimon::forEachChild(menu, [&](CCNode* child) {
                    if (auto* btn = typeinfo_cast<CCMenuItem*>(child)) {
                        paimon::forEachChild(btn, [&](CCNode* kid) {
                            tintNode(kid);
                        });
                    }
                });
            }
        }

        if (auto lbl = typeinfo_cast<CCLabelBMFont*>(this->getChildByID("player-username"))) lbl->setColor(color);
    }

    CCMenuItemSpriteExtra* createPaimonHubButton() {
        auto logoSpr = CCSprite::create("logo.png"_spr);
        if (!logoSpr || logoSpr->isUsingFallback()) {
            logoSpr = CCSprite::create("paim_Paimon.png"_spr);
        }
        if (!logoSpr) return nullptr;

        auto bgBtn = CCScale9Sprite::create("GJ_button_01.png");
        if (!bgBtn) return nullptr;
        bgBtn->setContentSize({44.f, 44.f});
        auto sz = logoSpr->getContentSize();
        float targetH = 46.f;
        logoSpr->setScale(sz.height > 0 ? targetH / sz.height : 0.36f);
        logoSpr->setPosition(bgBtn->getContentSize() / 2);
        bgBtn->addChild(logoSpr);

        auto btn = CCMenuItemSpriteExtra::create(bgBtn, this, menu_selector(PaimonMenuLayer::onPaimonHub));
        if (!btn) return nullptr;
        btn->setID("paimon-hub-btn"_spr);
        return btn;
    }

    $override
    bool init() {
        if (!MenuLayer::init()) return false;
        log::info("[MenuLayer] init");
#if defined(GEODE_IS_ANDROID)
        paimon::android_graphics::AndroidGraphicsManager::get().flushPendingReloadIfSafe();
#endif

        // menu entry clears stale paimon audio ownership
        {
            using namespace paimon;
            bool anyStuck =
                isProfileMusicInteropActive() ||
                isDynamicSongInteropActive()  ||
                isVideoAudioInteropActive();
            if (anyStuck) {
                log::warn("[InteropWatchdog] flags stuck on MenuLayer entry: profile={} dynamic={} video={} - clearing",
                          isProfileMusicInteropActive(),
                          isDynamicSongInteropActive(),
                          isVideoAudioInteropActive());
                setProfileMusicInteropActive(false);
                setDynamicSongInteropActive(false);
                setVideoAudioInteropActive(false);
            }
            auto* dsm = DynamicSongManager::get();
            if (dsm->isActive() && dsm->getState() != DynState::FadingOut) {
                log::warn("[InteropWatchdog] DynamicSongManager stuck in state {} on MenuLayer entry - recovering",
                          static_cast<int>(dsm->getState()));
                if (dsm->isHandingOff()) {
                    dsm->forceKill();
                } else {
                    dsm->stopSong();
                }
            }
        }

        if (!s_menuServicesInitialized && !s_menuServicesScheduled) {
            s_menuServicesScheduled = true;
            this->scheduleOnce(schedule_selector(PaimonMenuLayer::deferredMenuServicesInit), 0.1f);
        }

        if (!paimon::onboarding::isAccepted()) {
            this->scheduleOnce(schedule_selector(PaimonMenuLayer::openWelcomeFlow), 1.0f);
        }
        this->schedule(schedule_selector(PaimonMenuLayer::tickHeartbeat), 60.f);
        // the loading screen stays up until this init returns. account checks,
        // the profile photo and the guide sprite wait until the menu is shown.
        this->scheduleOnce(schedule_selector(PaimonMenuLayer::deferredMenuChrome), 0.05f);

        paimon::SessionState::get().currentListID = 0;

        this->schedule(schedule_selector(PaimonMenuLayer::tickMenu), 1.f / 60.f);
        this->addOnExitCallback([this] {
            this->handleExit();
            return true;
        });

        if (paimon::SessionState::consumeFlag(paimon::SessionState::get().verification.reopenQueue)) {
            this->scheduleOnce(schedule_selector(PaimonMenuLayer::openVerificationQueue), 0.6f);
        }

        if (!this->getChildByID("paimon-hub-btn"_spr) && !this->getChildByID("paimon-fallback-bottom-menu"_spr)) {
            if (auto bottomMenu = this->getChildByID("bottom-menu")) {
                if (auto btn = createPaimonHubButton()) {
                    bottomMenu->addChild(btn);
                    bottomMenu->updateLayout();
                }
            } else {
                auto winSize = CCDirector::get()->getWinSize();
                auto menu = CCMenu::create();
                menu->setContentSize({winSize.width, 40.f});
                menu->setAnchorPoint({0.f, 0.f});
                menu->ignoreAnchorPointForPosition(false);
                menu->setPosition({0.f, 8.f});
                menu->setLayout(RowLayout::create()
                    ->setAxisAlignment(AxisAlignment::Start)
                    ->setGap(8.f));
                menu->setID("paimon-fallback-bottom-menu"_spr);

                if (auto btn = createPaimonHubButton()) {
                    menu->addChild(btn);
                    menu->updateLayout();
                }

                this->addChild(menu);
            }
        }

        this->updateBackground();
        paimon::SafeNodeHandle<MenuLayer> weakMenu(this);
        m_fields->m_bgConfigSubscription = paimon::EventBus::get().subscribe<paimon::wallpaper::BackgroundConfigChanged>(
            [weakMenu](paimon::wallpaper::BackgroundConfigChanged const& ev) {
                if (ev.layerKey != "menu") return;
                if (auto menu = weakMenu.lock()) {
                    static_cast<PaimonMenuLayer*>(menu.data())->updateBackground();
                }
            });

        this->addOnEnterCallback([this] {
            bool const firstChrome = !m_fields->m_profileChromeApplied;
            m_fields->m_profileChromeApplied = true;
            bool const dirty = ProfilePicCustomizer::get().isDirty();
            if (firstChrome || dirty) {
                if (dirty) ProfilePicCustomizer::get().setDirty(false);
                this->updateProfileButton(firstChrome);
            }
            PetManager::get().preloadForMenu();
            initPetTicker();
#if defined(GEODE_IS_DESKTOP)
            CursorManager::get().preloadForMenu();
#endif
            initCursorTicker();
            paimon::hidden_paimon::attach(this);
            return true;
        });
        return true;
    }

    void deferredMenuChrome(float) {
        if (paimon::isRuntimeShuttingDown()) return;
        if (paimon::onboarding::isAccepted()) {
            paimon::status::UserStatusService::get().ensureStarted();
            paimon::modauth::verifyStartupAccount(true);
        }
    }

    void tickMenu(float) {
        if (m_fields->m_adaptiveColors && m_fields->m_bgSprite &&
            ++m_fields->m_adaptiveFrameCounter >= 4) {
            m_fields->m_adaptiveFrameCounter = 0;
            if (auto gif = typeinfo_cast<AnimatedGIFSprite*>(m_fields->m_bgSprite.data())) {
                auto colors = gif->getCurrentFrameColors();
                ccColor3B newColor = {colors.first.r, colors.first.g, colors.first.b};
                if (newColor.r != m_fields->m_lastAdaptiveColor.r ||
                    newColor.g != m_fields->m_lastAdaptiveColor.g ||
                    newColor.b != m_fields->m_lastAdaptiveColor.b) {
                    m_fields->m_lastAdaptiveColor = newColor;
                    this->applyAdaptiveColor(newColor);
                }
            }
        }

        if (ProfilePicCustomizer::get().isDirty()) {
            ProfilePicCustomizer::get().setDirty(false);
            this->updateProfileButton();
        }

        if (++m_fields->m_badgeFrameCounter >= 60) {
            m_fields->m_badgeFrameCounter = 0;
            this->applyUpdateBadge();
        }

    }

    void applyUpdateBadge() {
        // cache the button weakly; it may be recreated with the scene
        Ref<CCNode> btnRef;
        if (!m_fields->m_hubBtnSearched) {
            auto* found = this->getChildByIDRecursive("paimon-hub-btn"_spr);
            m_fields->m_hubBtnCached = found;
            m_fields->m_hubBtnSearched = true;
            btnRef = found;
        } else {
            btnRef = m_fields->m_hubBtnCached.lock();
        }
        auto* btn = btnRef.data();
        if (!btn || !btn->getParent()) {
            m_fields->m_hubBtnSearched = false;
            return;
        }

        bool hasUpdate = paimon::updates::UpdateChecker::get().hasUpdate();
        auto existing = btn->getChildByID("paimon-hub-update-badge"_spr);

        if (hasUpdate && !existing) {
            auto badge = CCSprite::create("GJ_completesIcon_001.png");
            CCNode* badgeNode = nullptr;
            if (badge && !badge->isUsingFallback()) {
                badge->setColor({255, 60, 60});
                badgeNode = badge;
            }
            if (!badgeNode) {
                auto layer = CCLayerColor::create(ccc4(255, 60, 60, 255));
                layer->setContentSize({10.f, 10.f});
                layer->ignoreAnchorPointForPosition(false);
                layer->setAnchorPoint({0.5f, 0.5f});
                badgeNode = layer;
            } else badge->setScale(0.45f);
            badgeNode->setID("paimon-hub-update-badge"_spr);
            auto sz = btn->getContentSize();
            badgeNode->setPosition({sz.width - 4.f, sz.height - 4.f});
            btn->addChild(badgeNode, 100);

            badgeNode->runAction(CCRepeatForever::create(CCSequence::create(
                CCScaleTo::create(0.4f, 0.55f),
                CCScaleTo::create(0.4f, 0.45f),
                nullptr
            )));
        } else if (!hasUpdate && existing) {
            existing->removeFromParent();
        }
    }

    void openVerificationQueue(float) {
        if (auto scene = VerificationCenterLayer::scene()) TransitionManager::get().pushScene(scene);
    }

    void openWelcomeFlow(float) {
        this->unschedule(schedule_selector(PaimonMenuLayer::openWelcomeFlow));
        if (paimon::onboarding::isAccepted()) return;
        if (auto* popup = paimon::onboarding::WelcomePopup::create()) popup->show();
    }

    void deferredMenuServicesInit(float) {
        s_menuServicesScheduled = false;
        if (s_menuServicesInitialized) return;
        s_menuServicesInitialized = true;
        log::info("[PaimonThumbnails] Initializing MenuLayer-bound services");

        paimon::volscroll::VolumeScrollManager::get().init();

        initPetTicker();
        initCursorTicker();
        initVolumeScrollTicker();

        paimon::dynvol::DynamicVolumeManager::get().init();
        initDynamicVolumeTicker();

        // workers only read/parse snapshots: tickers already read the live config.
        auto saveDir = paimon::paths::toStdPath(Mod::get()->getSaveDir());
        paimon::ThreadTracker::get().spawn([saveDir = std::move(saveDir)]() {
            geode::utils::thread::setName("PaimonPetCursorLoad");
            if (paimon::isRuntimeShuttingDown()) return;

            auto readConfig = [](std::filesystem::path const& path) -> std::optional<matjson::Value> {
                auto raw = geode::utils::file::readString(paimon::paths::toSdkPath(path));
                if (!raw) return std::nullopt;
                auto parsed = matjson::parse(raw.unwrap());
                if (parsed.isErr()) {
                    log::warn("[MenuLayer] Invalid overlay config '{}': {}",
                        path.filename().string(), parsed.unwrapErr());
                    return std::nullopt;
                }
                return parsed.unwrap();
            };
            auto petConfig = readConfig(saveDir / "pet_config.json");
            if (paimon::isRuntimeShuttingDown()) return;
#if defined(GEODE_IS_DESKTOP)
            auto cursorConfig = readConfig(saveDir / "cursor_config.json");
#else
            std::optional<matjson::Value> cursorConfig;
#endif

            if (paimon::isRuntimeShuttingDown()) return;

            geode::Loader::get()->queueInMainThread([
                petConfig = std::move(petConfig), cursorConfig = std::move(cursorConfig)
            ]() {
                if (paimon::isRuntimeShuttingDown()) return;

                // seed once: re-seeding on every menu init would restart the sequence.
                static bool seedRand = [] { std::srand(static_cast<unsigned int>(std::time(nullptr))); return true; }();
                (void)seedRand;

#if defined(GEODE_IS_DESKTOP)
                {
                    auto& cm = CursorManager::get();
                    if (cursorConfig) cm.loadConfig(*cursorConfig);
                    if (Mod::get()->hasSetting("custom-cursor-enable")) {
                        Mod::get()->setSettingValue<bool>("custom-cursor-enable", cm.config().enabled);
                    }
                    cm.applyConfigLive();
                }
#else
                (void)cursorConfig;
#endif

                auto& pet = PetManager::get();
                if (petConfig) pet.loadConfig(*petConfig);
                pet.applyLoadedConfig();

                log::info("[PaimonThumbnails] Pet/Cursor config loaded and applied");
            });
        });
    }

    void tickHeartbeat(float) {
        if (paimon::onboarding::isAccepted()) {
            paimon::status::UserStatusService::get().ensureStarted();
        }
    }

    void handleExit() {
        this->unschedule(schedule_selector(PaimonMenuLayer::deferredMenuChrome));
        this->unschedule(schedule_selector(PaimonMenuLayer::tickHeartbeat));
        this->unschedule(schedule_selector(PaimonMenuLayer::deferredMenuServicesInit));
        if (!s_menuServicesInitialized) s_menuServicesScheduled = false;
        this->unschedule(schedule_selector(PaimonMenuLayer::openVerificationQueue));
        this->unschedule(schedule_selector(PaimonMenuLayer::openWelcomeFlow));
        this->unschedule(schedule_selector(PaimonMenuLayer::tickMenu));
        ++m_fields->m_profilePhotoGeneration;
        if (auto* shaderSpr = typeinfo_cast<Shaders::ShaderBgSprite*>(m_fields->m_bgSprite.data())) {
            shaderSpr->unschedule(schedule_selector(Shaders::ShaderBgSprite::updateShaderTime));
        }
        m_fields->m_bgStaticLoad.reset();
    }

    void onBackgroundConfig(CCObject*) {
        TransitionManager::get().pushScene(PaiConfigLayer::scene());
    }

    void onPaimonHub(CCObject*) {
        if (!paimon::onboarding::isAccepted()) {
            openWelcomeFlow(0.f);
            return;
        }
        auto scene = PaimonHubLayer::scene();
        CCDirector::get()->replaceScene(scene);
    }

    void updateBackground() {
        static bool s_updating = false;
        if (s_updating) return;
        struct Guard {
            bool& b;
            explicit Guard(bool& v) : b(v) { b = true; }
            ~Guard() { b = false; }
        } guard(s_updating);

        auto cfg = LayerBackgroundManager::get().getConfig("menu");

        // legacy migration runs once at startup; the unified saved value is the source of truth after
        if (cfg.type == "default"
            || !paimon::modules::isEnabled("paimbnails.backgrounds.global")) {
            LayerBackgroundManager::get().cleanupOldVideoCache(this, "");
            if (auto oldContainer = this->getChildByID("paimon-bg-container"_spr)) {
                oldContainer->removeFromParent();
            }
            LayerBackgroundManager::get().clearAppliedBackground(this, false);
            LayerBackgroundManager::get().forceEvictAllStaleVideos();
            this->resetToVanillaBackground();
            return;
        }

        this->setVanillaBackgroundVisible(true);

        if (auto oldContainer = this->getChildByID("paimon-bg-container"_spr)) {
            oldContainer->removeFromParent();
        }

        auto resolvedMenuCfg = LayerBackgroundManager::get().resolveConfig("menu");
        bool nextOwnsVideoAudio =
            resolvedMenuCfg.type == "video" &&
            paimon::settings::video::audioEnabled();

        if (resolvedMenuCfg.type != "video") {
            LayerBackgroundManager::get().cleanupOldVideoCache(this, "");
        }

        LayerBackgroundManager::get().clearAppliedBackground(this, nextOwnsVideoAudio);
        m_fields->m_bgSprite = nullptr;
        m_fields->m_bgOverlay = nullptr;

        if (resolvedMenuCfg.type == "wallpaper" || resolvedMenuCfg.type == "scene") {
            if (LayerBackgroundManager::get().applyBackground(this, "menu")) {
                this->setVanillaBackgroundVisible(false);
            } else {
                this->failBackgroundLoad(nullptr, "wallpaper renderer could not initialize");
            }
            return;
        }

        auto winSize = CCDirector::get()->getWinSize();

        auto container = CCNode::create();
        container->setContentSize(winSize);
        container->setPosition({0, 0});
        container->setAnchorPoint({0, 0});
        container->setID("paimon-bg-container"_spr);
        container->setZOrder(-10);
        this->addChild(container);

        std::string resolvedType = cfg.type;
        std::string resolvedPath = cfg.customPath;
        int resolvedId = cfg.levelId;
        std::string resolvedShader = cfg.shader;

        int maxHops = 5;
        while (maxHops-- > 0) {
            bool isLayerRef = false;
            for (auto& [k, n] : LayerBackgroundManager::LAYER_OPTIONS) {
                if (resolvedType == k && k != "menu") { isLayerRef = true; break; }
            }
            if (isLayerRef) {
                auto refCfg = LayerBackgroundManager::get().getConfig(resolvedType);
                if (refCfg.type == "default") {
                    this->failBackgroundLoad(container, "referenced layer uses the default background");
                    return;
                }
                resolvedType = refCfg.type;
                resolvedPath = refCfg.customPath;
                resolvedId = refCfg.levelId;
                resolvedShader = refCfg.shader;
                continue;
            }
            break;
        }

        CCSprite* sprite = nullptr;
        CCTexture2D* tex = nullptr;

        if (resolvedType == "custom" && !resolvedPath.empty()) {
            std::error_code fsEc;
            auto backgroundPath = paimon::assets::normalizePath(resolvedPath);
            if (!std::filesystem::exists(backgroundPath, fsEc) || fsEc) {
                this->failBackgroundLoad(container, "custom file not found");
                return;
            }
            if (ImageLoadHelper::isGIF(backgroundPath)) {
                Ref<MenuLayer> safeThis = this;
                Ref<CCNode> safeContainer = container;
                bool darkMode = cfg.darkMode;
                float darkIntensity = cfg.darkIntensity;
                std::string shaderName = cfg.shader;
                AnimatedGIFSprite::pinGIF(resolvedPath);
                AnimatedGIFSprite::createAsync(resolvedPath, [safeThis, safeContainer, winSize, darkMode, darkIntensity, shaderName, resolvedPath](AnimatedGIFSprite* anim) {
                    auto* self = static_cast<PaimonMenuLayer*>(safeThis.data());
                    if (!safeContainer->getParent()) {
                        AnimatedGIFSprite::unpinGIF(resolvedPath);
                        return;
                    }
                    if (!anim) {
                        AnimatedGIFSprite::unpinGIF(resolvedPath);
                        self->failBackgroundLoad(safeContainer, "GIF decode failed");
                        return;
                    }

                    float contentWidth = anim->getContentWidth();
                    float contentHeight = anim->getContentHeight();

                    if (contentWidth <= 0 || contentHeight <= 0) {
                        AnimatedGIFSprite::unpinGIF(resolvedPath);
                        self->failBackgroundLoad(safeContainer, "GIF has invalid dimensions");
                        return;
                    }

                    float scaleX = winSize.width / contentWidth;
                    float scaleY = winSize.height / contentHeight;
                    float scale = std::max(scaleX, scaleY);

                    anim->ignoreAnchorPointForPosition(false);
                    anim->setAnchorPoint({0.5f, 0.5f});
                    anim->setPosition(winSize / 2);
                    anim->setScale(scale);

                    if (!shaderName.empty() && shaderName != "none") {
                        auto* program = Shaders::getBgShaderProgram(shaderName);
                        if (program) {
                            anim->setShaderProgram(program);
                            anim->m_intensity = 0.5f;
                            anim->m_texSize = CCSize(winSize.width, winSize.height);
                        }
                    }

                    if (darkMode) {
                        GLubyte alpha = static_cast<GLubyte>(darkIntensity * 200.0f);
                        auto overlay = CCLayerColor::create({0, 0, 0, alpha});
                        overlay->setContentSize(winSize);
                        overlay->setZOrder(1);
                        safeContainer->addChild(overlay);
                        self->m_fields->m_bgOverlay = overlay;
                    }

                    anim->setID("paimon-bg-sprite"_spr);
                    safeContainer->addChild(anim);
                    self->m_fields->m_bgSprite = anim;
                    self->setVanillaBackgroundVisible(false);
                    if (paimon::ambient::AmbientRuntime::get().active()) {
                        if (auto* animTex = anim->getTexture()) {
                            paimon::ambient::AmbientAnalyzer::get().seedLayerFromTexture(self, animTex, true);
                        }
                    }
                });
                return;
            } else {
                if (auto* cachedTex = LayerBackgroundManager::get().getCachedStaticTexture(backgroundPath)) {
                    this->finalizeBackgroundWithTexture(container, cachedTex, cfg, "custom", resolvedPath);
                    return;
                }

                Ref<CCNode> safeContainer = container;
                Ref<MenuLayer> safeThis = this;
                LayerBgConfig cfgCopy = cfg;
                std::string pathCopy = resolvedPath;

                m_fields->m_bgStaticLoad.loadFromFile(
                    backgroundPath,
                    [safeThis, safeContainer, cfgCopy, pathCopy](CCTexture2D* loadedTex, bool success) {
                        if (paimon::isRuntimeShuttingDown()) return;
                        if (!safeContainer->getParent()) return;
                        auto* self = static_cast<PaimonMenuLayer*>(safeThis.data());
                        if (!self) return;
                        if (!success || !loadedTex) {
                            self->failBackgroundLoad(safeContainer, "static image decode failed");
                            return;
                        }
                        self->finalizeBackgroundWithTexture(safeContainer, loadedTex, cfgCopy, "custom", pathCopy);
                    },
                    /*ignorecache=*/false);
                return;
            }
        } else if (resolvedType == "id" && resolvedId > 0) {
            loadThumbBackgroundAsync(container, cfg, resolvedType, resolvedPath, resolvedId);
            return;
        } else if (resolvedType == "video" && !resolvedPath.empty()) {
            if (!paimon::assets::exists(resolvedPath)) {
                log::warn("[MenuLayer] Video file not found: {} - showing default bg", resolvedPath);
                LayerBackgroundManager::get().forceReleaseSharedVideoByPath(resolvedPath);
                LayerBackgroundManager::get().forceEvictAllStaleVideos();
                this->failBackgroundLoad(container, "video file not found");
                PaimonNotify::show("Video file not found", NotificationIcon::Warning);
                return;
            }
            container->removeFromParent();
            LayerBackgroundManager::get().applyVideoBg(this, resolvedPath, cfg);
            return;
        } else if (resolvedType == "shader") {
            container->removeFromParent();
            auto shaderCfg = cfg;
            shaderCfg.type = "shader";
            shaderCfg.shader = resolvedShader;
            if (!LayerBackgroundManager::get().applyProceduralShaderBg(this, shaderCfg)) {
                this->failBackgroundLoad(nullptr, "procedural shader creation failed");
            }
            this->applyAdaptiveColor({255, 255, 255});
            return;
        }

        if (!sprite && !tex && (resolvedType == "random" || resolvedType == "thumbnails")) {
            auto ids = LocalThumbs::get().getAllLevelIDs();
            if (ids && !ids->empty()) {
                static std::mt19937 rng(std::random_device{}());
                std::uniform_int_distribution<size_t> dist(0, ids->size() - 1);
                int32_t levelID = (*ids)[dist(rng)];
                loadThumbBackgroundAsync(container, cfg, resolvedType, resolvedPath, levelID);
                return;
            }
        }

        if (!tex) {
            this->failBackgroundLoad(container, "background source is unavailable");
            return;
        }

        this->finalizeBackgroundWithTexture(container, tex, cfg, resolvedType, resolvedPath);
    }

// decode thumbnail backgrounds off-thread; upload on the main thread.
    void loadThumbBackgroundAsync(
        CCNode* container, LayerBgConfig const& cfg,
        std::string const& resolvedType, std::string const& resolvedPath, int32_t levelID
    ) {
        if (auto* cached = LocalThumbs::get().getCachedTexture(levelID)) {
            this->finalizeBackgroundWithTexture(container, cached, cfg, resolvedType, resolvedPath);
            return;
        }

        Ref<CCNode> safeContainer = container;
        Ref<MenuLayer> safeThis = this;
        LayerBgConfig cfgCopy = cfg;
        std::string typeCopy = resolvedType;
        std::string pathCopy = resolvedPath;
        LocalThumbs::get().loadTextureAsync(levelID,
            [safeThis, safeContainer, cfgCopy, typeCopy, pathCopy](CCTexture2D* tex) {
                if (paimon::isRuntimeShuttingDown()) return;
                if (!safeContainer->getParent()) return;
                auto* self = static_cast<PaimonMenuLayer*>(safeThis.data());
                if (!self) return;
                if (!tex) {
                    self->failBackgroundLoad(safeContainer, "thumbnail texture load failed");
                    return;
                }
                self->finalizeBackgroundWithTexture(safeContainer, tex, cfgCopy, typeCopy, pathCopy);
            });
    }

    void finalizeBackgroundWithTexture(
        CCNode* container, CCTexture2D* tex, LayerBgConfig const& cfg,
        std::string const& resolvedType, std::string const& resolvedPath
    ) {
        if (!container || !tex) {
            this->failBackgroundLoad(container, "background texture is unavailable");
            return;
        }

        auto winSize = CCDirector::get()->getWinSize();
        CCSprite* sprite = nullptr;

        if (!cfg.shader.empty() && cfg.shader != "none") {
            auto shaderSpr = Shaders::ShaderBgSprite::createWithTexture(tex);
            if (shaderSpr) {
                auto* program = Shaders::getBgShaderProgram(cfg.shader);
                if (program) {
                    shaderSpr->setShaderProgram(program);
                    shaderSpr->m_shaderIntensity = geode::Mod::get()->getSavedValue<float>("layerbg-shader-intensity", 0.5f);
                    shaderSpr->m_screenW = winSize.width;
                    shaderSpr->m_screenH = winSize.height;
                    shaderSpr->m_shaderTime = 0.f;
                    shaderSpr->schedule(schedule_selector(Shaders::ShaderBgSprite::updateShaderTime));
                }
                sprite = shaderSpr;
            }
        }
        if (!sprite) {
            sprite = CCSprite::createWithTexture(tex);
        }
        if (!sprite) {
            this->failBackgroundLoad(container, "background sprite creation failed");
            return;
        }

        if (sprite->getContentWidth() <= 0 || sprite->getContentHeight() <= 0) {
            this->failBackgroundLoad(container, "background has invalid dimensions");
            return;
        }

        float scaleX = winSize.width / sprite->getContentWidth();
        float scaleY = winSize.height / sprite->getContentHeight();
        if (cfg.fitMode == "stretch") {
            sprite->setScaleX(scaleX);
            sprite->setScaleY(scaleY);
        } else if (cfg.fitMode == "contain") {
            sprite->setScale(std::min(scaleX, scaleY));
        } else {
            sprite->setScale(std::max(scaleX, scaleY));
        }

        sprite->setPosition(winSize / 2);
        sprite->ignoreAnchorPointForPosition(false);
        sprite->setAnchorPoint({0.5f, 0.5f});
        sprite->setID("paimon-bg-sprite"_spr);

        if (cfg.darkMode) {
            GLubyte alpha = static_cast<GLubyte>(cfg.darkIntensity * 200.0f);
            auto overlay = CCLayerColor::create({0, 0, 0, alpha});
            overlay->setContentSize(winSize);
            overlay->setZOrder(1);
            container->addChild(overlay);
            m_fields->m_bgOverlay = overlay;
        }

        container->addChild(sprite);
        m_fields->m_bgSprite = sprite;
        this->setVanillaBackgroundVisible(false);
        if (paimon::ambient::AmbientRuntime::get().active()) {
            paimon::ambient::AmbientAnalyzer::get().seedLayerFromTexture(this, tex, true);
        }

        bool adaptive = Mod::get()->getSavedValue<bool>("bg-adaptive-colors", false);
        m_fields->m_adaptiveColors = adaptive;
        if (adaptive && resolvedType == "custom" && !resolvedPath.empty()) {
            // safe node handle across threads; lock only on the main thread
            paimon::SafeNodeHandle<MenuLayer> safeThis(this);
            std::string pathCopy = resolvedPath;
            paimon::ThreadTracker::get().spawn([safeThis, pathCopy]() {
                geode::utils::thread::setName("PaimonThumbDecode");
                if (paimon::isRuntimeShuttingDown()) return;
                auto imgDeleter = [](CCImage* p) { if (p) p->release(); };
                std::unique_ptr<CCImage, decltype(imgDeleter)> img(
                    new (std::nothrow) CCImage(), imgDeleter);
                ccColor3B primary{255, 255, 255};
                bool ok = false;
                auto fileData = ImageLoadHelper::readBinaryFile(pathCopy, 32);
                if (img && !fileData.empty() &&
                    img->initWithImageData(fileData.data(), fileData.size())) {
                    auto colors = DominantColors::extract(img->getData(), img->getWidth(), img->getHeight());
                    primary = { colors.first.r, colors.first.g, colors.first.b };
                    ok = true;
                }
                geode::Loader::get()->queueInMainThread([safeThis, primary, ok]() {
                    if (paimon::isRuntimeShuttingDown()) return;
                    auto ref = safeThis.lock();
                    if (!ref) return;
                    auto* self = static_cast<PaimonMenuLayer*>(ref.data());
                    if (!self->getParent()) return;
                    self->applyAdaptiveColor(ok ? primary : ccColor3B{255, 255, 255});
                });
            });
        } else {
            this->applyAdaptiveColor({255, 255, 255});
        }
    }

    void updateProfileButton(bool allowSync = false) {
        auto profileMenu = this->getChildByID("profile-menu");
        if (!profileMenu) profileMenu = this->getChildByIDRecursive("profile-menu");
        if (!profileMenu) return;

        auto profileButton = typeinfo_cast<CCMenuItemSpriteExtra*>(profileMenu->getChildByID("profile-button"));
        if (!profileButton) return;

        uint32_t const generation = ++m_fields->m_profilePhotoGeneration;
        float const targetSize = 48.0f;

        auto picCfg = ProfilePicCustomizer::get().getConfig();

        if (!picCfg.profileFont.empty()) {
            if (auto lbl = typeinfo_cast<CCLabelBMFont*>(this->getChildByID("player-username"))) {
                lbl->setFntFile(picCfg.profileFont.c_str());
                if (picCfg.nameConfig.enabled) {
                    paimon::profile_name::decorate(lbl, picCfg.nameConfig);
                }
            }
        }

        if (picCfg.onlyIconMode) {
            auto container = paimon::profile_pic::composeProfilePicture(nullptr, targetSize, picCfg);
            if (container) {
                profileButton->setNormalImage(container);
            }
            return;
        }

        auto photo = paimon::profile_pic::resolveProfilePhoto(picCfg);
        using PhotoKind = paimon::profile_pic::ResolvedProfilePhoto::Kind;

        if (photo.kind == PhotoKind::GifFile) {
            if (auto* preloaded = paimon::profile_pic::takePreloadedPhotoNode(photo)) {
                auto container = paimon::profile_pic::composeProfilePicture(preloaded, targetSize, picCfg);
                if (container) profileButton->setNormalImage(container);
                return;
            }
            if (allowSync) {
                auto* imageNode = paimon::profile_pic::createResolvedPhotoNode(photo);
                if (imageNode) {
                    auto container = paimon::profile_pic::composeProfilePicture(imageNode, targetSize, picCfg);
                    if (container) profileButton->setNormalImage(container);
                }
                return;
            }
            auto path = photo.path;
            AnimatedGIFSprite::pinGIF(path);
            Ref<MenuLayer> safeMenu = this;
            Ref<CCMenuItemSpriteExtra> safeProfileBtn = profileButton;
            AnimatedGIFSprite::createAsync(path, [safeMenu, safeProfileBtn, targetSize, picCfg, path, generation](AnimatedGIFSprite* anim) {
                auto* self = static_cast<PaimonMenuLayer*>(safeMenu.data());
                if (!anim || !safeProfileBtn->getParent() || !self ||
                    self->m_fields->m_profilePhotoGeneration != generation) {
                    AnimatedGIFSprite::unpinGIF(path);
                    return;
                }

                auto container = paimon::profile_pic::composeProfilePicture(anim, targetSize, picCfg);
                if (container) {
                    safeProfileBtn->setNormalImage(container);
                }
            });
            return;
        }

        if (photo.kind == PhotoKind::StaticFile) {
            if (auto* preloaded = paimon::profile_pic::takePreloadedPhotoNode(photo)) {
                auto container = paimon::profile_pic::composeProfilePicture(preloaded, targetSize, picCfg);
                if (container) profileButton->setNormalImage(container);
                return;
            }
            if (allowSync) {
                auto* imageNode = paimon::profile_pic::createResolvedPhotoNode(photo);
                if (imageNode) {
                    auto container = paimon::profile_pic::composeProfilePicture(imageNode, targetSize, picCfg);
                    if (container) profileButton->setNormalImage(container);
                }
                return;
            }
            auto path = photo.path;
            Ref<MenuLayer> safeMenu = this;
            Ref<CCMenuItemSpriteExtra> safeProfileBtn = profileButton;
            ProfilePicConfig cfgCopy = picCfg;
            paimon::asyncimg::loadStaticSprite(std::filesystem::path(path), 16,
                [safeMenu, safeProfileBtn, targetSize, generation, cfgCopy](CCSprite* sprite) {
                    auto* self = static_cast<PaimonMenuLayer*>(safeMenu.data());
                    if (!sprite || !self || !safeProfileBtn ||
                        !safeProfileBtn->getParent() ||
                        self->m_fields->m_profilePhotoGeneration != generation) {
                        return;
                    }
                    auto container = paimon::profile_pic::composeProfilePicture(sprite, targetSize, cfgCopy);
                    if (container) safeProfileBtn->setNormalImage(container);
                });
            return;
        }

        auto imageNode = paimon::profile_pic::createResolvedPhotoNode(photo);
        if (!imageNode) return;

        auto container = paimon::profile_pic::composeProfilePicture(imageNode, targetSize, picCfg);
        if (container) {
            profileButton->setNormalImage(container);
        }
    }
};




// keep the hidden paimon in sync with the guide toggle.
$execute {
    using namespace paimon::guide;

    GuideEnabledChangedEvent(kGuideEventFilter).listen(
        [](bool) {
            paimon::hidden_paimon::refresh(CCDirector::get()->getRunningScene());
            return geode::ListenerResult::Propagate;
        }
    ).leak();
}
