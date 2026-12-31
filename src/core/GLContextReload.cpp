#include "GLContextReload.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/GameManager.hpp>
#if defined(GEODE_IS_ANDROID)
#include <Geode/modify/AppDelegate.hpp>
#include <EGL/egl.h>
#endif

#include "../framework/ModEvents.hpp"
#include "../utils/GLSLLoader.hpp"
#include "../utils/DominantColorsGPU.hpp"
#include "../utils/PaimonDrawNode.hpp"
#include "../utils/AnimatedGIFSprite.hpp"
#include "../utils/VideoThumbnailSprite.hpp"
#include "../blur/BlurSystem.hpp"
#include "../blur/PaiblurNode.hpp"
#include "../features/thumbnails/services/ThumbnailLoader.hpp"
#include "../features/thumbnails/services/LocalThumbs.hpp"
#include "../features/profiles/services/ProfileThumbs.hpp"
#include "../features/profiles/services/ProfileImageCache.hpp"
#include "../features/profiles/services/ProfilePicRenderer.hpp"
#include "../features/emotes/services/EmoteCache.hpp"
#include "../features/auto-preview/services/AutoPreviewStore.hpp"
#include "../features/pet/services/PetManager.hpp"
#if defined(GEODE_IS_DESKTOP)
#include "../features/cursor/services/CursorManager.hpp"
#include "../features/cursor/services/CursorShopImages.hpp"
#endif
#include "../features/backgrounds/services/LayerBackgroundManager.hpp"
#include "../features/backgrounds/services/WallpaperThumbnailCache.hpp"
#include "../features/backgrounds/ui/LiveWallpaperNode.hpp"
#include "../features/backgrounds/ui/SceneWallpaperNode.hpp"
#include "../features/custom-slider/services/CustomSliderManager.hpp"
#include "../features/progressbar/services/ProgressBarManager.hpp"
#include "../features/rtx/services/RTXRenderer.hpp"
#include "../features/frame-interp/services/FrameGenRenderer.hpp"
#include "../features/engine-optimizer/EngineOptimizer.hpp"
#include "../features/snow/SnowManager.hpp"
#include "../features/icon-maker/services/IconApplier.hpp"
#include "../features/icon-maker/services/IconThumbs.hpp"
#include "../features/icon-maker/ui/IconMakerUI.hpp"
#include "../features/icon-maker/ui/IconEditorLayer.hpp"
#include "../features/icon-gradients/services/GradientAnimationManager.hpp"
#include "../features/icon-gradients/services/GradientImage.hpp"
#include "../features/obs/capture/ObsCapturePipeline.hpp"
#include "../features/texture-studio/services/LiveSlotRuntime.hpp"
#include "../features/liquid-glass/services/GlassNode.hpp"
#include "../features/dynamic-ambient/services/AmbientNode.hpp"
#include "../features/button-skins/services/ButtonSkinRuntime.hpp"
#include "../features/volume-scroll/services/VolumeScrollManager.hpp"
#include "../features/menu-music/ui/components/VinylDisc.hpp"
#include "../features/thread-images/ChatImageService.hpp"
#include "../features/transitions/services/TransitionMedia.hpp"
#include "../features/transitions/services/TransitionManager.hpp"
#include <atomic>

using namespace geode::prelude;

namespace paimon::glreload {

namespace {

std::atomic<bool>& cleaningLostContextFlag() {
    static std::atomic<bool> flag{false};
    return flag;
}

std::atomic<bool>& lastReloadAliveFlag() {
    static std::atomic<bool> flag{true};
    return flag;
}

std::atomic<uint64_t>& contextEpochCounter() {
    static std::atomic<uint64_t> epoch{1};
    return epoch;
}

void resetModGLState(bool oldContextStillAlive) {
    contextEpochCounter().fetch_add(1, std::memory_order_acq_rel);
    struct ContextCleanupFlag {
        bool active;
        explicit ContextCleanupFlag(bool alive) : active(!alive) {
            if (active) cleaningLostContextFlag().store(true, std::memory_order_release);
        }
        ~ContextCleanupFlag() {
            if (active) cleaningLostContextFlag().store(false, std::memory_order_release);
        }
    } cleanupFlag(oldContextStillAlive);

    paimon::texture_studio::LiveSlotRuntime::get().onGLContextReload();
    log::info("[GLContextReload] soltando texturas y shaders del mod (contextAlive={})",
              oldContextStillAlive);

    // thumbnails: ram cache and pending queues hold dead textures.
    ThumbnailLoader::get().onGLContextReload();
    LocalThumbs::get().clearTextureCache();

    ProfileThumbs::get().clearPendingDownloads();
    ProfileThumbs::get().clearAllCache();
    clearProfileImgCache();
    paimon::profile_pic::clearPreloadedProfilePhotos();

    paimon::emotes::EmoteCache::get().clearRam();
    paimon::autopreview::AutoPreviewStore::get().clearRamCache();
    AnimatedGIFSprite::clearCacheForReload();
    VideoThumbnailSprite::onGLContextReload();
    paimon::chatimg::ChatImageService::get().clearTextureCache();

    // persistent overlays survive the reload scene change.
#if defined(GEODE_IS_DESKTOP)
    CursorManager::get().onGLContextReload();
    paimon::cursorshop::ShopImages::get().clear();
#endif
    PetManager::get().onGLContextReload();
    paimon::volscroll::VolumeScrollManager::get().releaseSharedResources();
    paimon::menumusic::VinylDisc::clearTextureCache();

    paimon::rtx::RTXRenderer::get().onGLContextReload(oldContextStillAlive);
    paimon::frameinterp::FrameGenRenderer::get().onGLContextReload(oldContextStillAlive);
    paimon::engineopt::EngineOptimizer::get().onGLContextReload(oldContextStillAlive);
    paimon::snow::SnowManager::get().onGLContextReload(oldContextStillAlive);

    LayerBackgroundManager::get().onGLContextReload();
    paimon::wallpaper::LiveWallpaperNode::onGLContextReload();
    paimon::wallpaper::SceneWallpaperNode::onGLContextReload();
    paimon::wallpaper::WallpaperThumbnailCache::get().clearTextures();
    paimon::paiblur::PaiblurNode::onGLContextReloadAll(oldContextStillAlive);
    BlurSystem::getInstance()->onGLContextReload();
    paimon::glass::GlassNode::onGLContextReloadAll(oldContextStillAlive);
    paimon::ambient::AmbientNode::onGLContextReloadAll(oldContextStillAlive);
    paimon::slider::CustomSliderManager::get().invalidateImageCache();
    ProgressBarManager::get().releaseCustomTextures();
    ProgressBarManager::get().invalidateBaseline();

    paimon::icon_maker::IconApplier::get().onGLContextReload();
    paimon::icon_maker::IconThumbs::get().onGLContextReload();
    paimon::icon_maker::ui::resetCheckerTexture();
    paimon::icon_maker::IconEditorLayer::onGLContextReloadAll();
    paimon::icon_gradients::onGLContextReload();
    paimon::icon_gradients::GradientAnimationManager::get().onGLContextReload();
    paimon::obs::ObsCapturePipeline::onGLContextReloadAll(oldContextStillAlive);
    paimon::buttonskin::ButtonSkinRuntime::get().onGLContextReload();

    paimon::ThumbnailBackgroundChangedEvent::setLastTexture(nullptr);
    paimon::ThumbnailBackgroundChangedEvent::s_lastLevelID = 0;
    PaimonDrawNode::invalidateWhiteTextureCache();
    DominantColorsGPU::onGLContextReload(oldContextStillAlive);
    paimon::transitions::onGLContextReload();
    TransitionManager::get().onGLContextReload();

    // mod shaders die with the context; ccshadercache only rebuilds cocos defaults.
    paimon::shaders::purgeTrackedShaders();
}

} // namespace

void onBeforeGameReload() {
    lastReloadAliveFlag().store(true, std::memory_order_release);
    resetModGLState(true);
}

void onContextLost() {
    lastReloadAliveFlag().store(false, std::memory_order_release);
    resetModGLState(false);
}

bool isCleaningLostContext() {
    return cleaningLostContextFlag().load(std::memory_order_acquire);
}

bool lastContextReloadKeptContext() {
    return lastReloadAliveFlag().load(std::memory_order_acquire);
}

uint64_t contextEpoch() {
    return contextEpochCounter().load(std::memory_order_acquire);
}

#if defined(GEODE_IS_ANDROID)
void syncAndroidContext() {
    static void const* s_lastEglContext = nullptr;
    static GLuint s_sentinelTex = 0;
    EGLContext curCtx = eglGetCurrentContext();
    if (curCtx == EGL_NO_CONTEXT) return;
    void const* cur = static_cast<void const*>(curCtx);
    bool const pointerChanged = (s_lastEglContext != nullptr && s_lastEglContext != cur);
    bool const sentinelDead = (s_sentinelTex != 0 && glIsTexture(s_sentinelTex) == GL_FALSE);
    if (pointerChanged || sentinelDead) {
        s_sentinelTex = 0;
        onContextLost();
    }
    s_lastEglContext = cur;
    if (s_sentinelTex == 0) {
        glGenTextures(1, &s_sentinelTex);
        if (s_sentinelTex != 0) {
            GLint prevTex = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
            glBindTexture(GL_TEXTURE_2D, s_sentinelTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            static constexpr uint8_t kPixel[4] = {0, 0, 0, 0};
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, kPixel);
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
        }
    }
}
#endif

} // namespace paimon::glreload

// reloadall rebuilds glfw and purges cctexturecache: run before the original
// so releases still see the old gl context.
class $modify(PaimonGLReloadHook, GameManager) {
    void reloadAll(bool switchingModes, bool toFullscreen, bool borderless, bool fix, bool unused) {
        paimon::glreload::onBeforeGameReload();
        GameManager::reloadAll(switchingModes, toFullscreen, borderless, fix, unused);
    }
};

#if defined(GEODE_IS_ANDROID)
class $modify(PaimonAndroidForegroundReloadHook, AppDelegate) {
    void applicationWillEnterForeground() {
        paimon::glreload::syncAndroidContext();
        AppDelegate::applicationWillEnterForeground();
        paimon::glreload::syncAndroidContext();
    }
};

$on_game(TexturesLoaded) {
    paimon::glreload::syncAndroidContext();
}
#endif
