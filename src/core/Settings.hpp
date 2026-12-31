#pragma once

#include <Geode/Geode.hpp>
#include "ModAuthFlow.hpp"
#include <string>
#include <string_view>
#include <atomic>
#include <cstdint>
#include <climits>

namespace paimon::settings {

namespace internal {
    inline std::atomic<uint64_t> g_settingsVersion{0};

// bump after writes mirrored by hot-path caches; otherwise changes stay stale
// until restart.
    inline void invalidateSettingsCache() {
        g_settingsVersion.fetch_add(1, std::memory_order_relaxed);
    }

// getSettingValue throws when the key is missing or the type mismatches
// (stale config, hand-edited json). hot paths must not crash on that.
    template <typename T>
    inline T safeSetting(std::string_view key, T fallback) {
        try {
            auto* mod = geode::Mod::get();
            if (!mod || !mod->hasSetting(key)) return fallback;
            return mod->getSettingValue<T>(std::string(key));
        } catch (...) {
            return fallback;
        }
    }
}

namespace thumbnails {
    inline std::string backgroundType() {
        return geode::Mod::get()->getSavedValue<std::string>("levelcell-background-type", "thumbnail");
    }
    inline double backgroundBlur() {
        return geode::Mod::get()->getSavedValue<double>("levelcell-background-blur", 3.0);
    }
    inline double backgroundDarkness() {
        return geode::Mod::get()->getSavedValue<double>("levelcell-background-darkness", 0.2);
    }
    inline bool showSeparator() {
        return geode::Mod::get()->getSavedValue<bool>("levelcell-show-separator", true);
    }
    inline bool showViewButton() {
        return geode::Mod::get()->getSavedValue<bool>("levelcell-show-view-button", true);
    }
    inline bool hoverEffects() {
        return internal::safeSetting<bool>("levelcell-hover-effects", true);
    }
    inline std::string animType() {
        return geode::Mod::get()->getSavedValue<std::string>("levelcell-anim-type", "zoom-slide");
    }
    inline double animSpeed() {
        return geode::Mod::get()->getSavedValue<double>("levelcell-anim-speed", 1.0);
    }
    inline std::string animEffect() {
        return geode::Mod::get()->getSavedValue<std::string>("levelcell-anim-effect", "none");
    }
    inline bool animatedGradient() {
        return geode::Mod::get()->getSavedValue<bool>("levelcell-animated-gradient", true);
    }
    inline bool mythicParticles() {
        return geode::Mod::get()->getSavedValue<bool>("levelcell-mythic-particles", true);
    }
    inline bool effectOnGradient() {
        return geode::Mod::get()->getSavedValue<bool>("levelcell-effect-on-gradient", false);
    }
    inline bool compactListMode() {
        return internal::safeSetting<bool>("compact-list-mode", true);
    }
    inline bool transparentListMode() {
        return geode::Mod::get()->getSavedValue<bool>("transparent-list-mode", false);
    }
    inline double thumbWidth() {
        return internal::safeSetting<double>("level-thumb-width", 0.5);
    }
    inline int64_t concurrentDownloads() {
        return internal::safeSetting<int64_t>("thumbnail-concurrent-downloads", 20);
    }
    inline bool enableCapture() {
        return internal::safeSetting<bool>("enable-thumbnail-taking", true);
    }
    inline bool gifRamCache() {
        return geode::Mod::get()->getSavedValue<bool>("gif-ram-cache", true);
    }
    inline double thumbnailEdgeBlend() {
        return geode::Mod::get()->getSavedValue<double>("levelcell-thumbnail-edge-blend", 0.65);
    }
}

namespace levelinfo {
    inline std::string backgroundStyle() {
        return internal::safeSetting<std::string>("levelinfo-background-style", "blur");
    }
    inline int effectIntensity() {
        return geode::Mod::get()->getSavedValue<int>("levelinfo-effect-intensity", 4);
    }
    inline int bgDarkness() {
        return geode::Mod::get()->getSavedValue<int>("levelinfo-bg-darkness", 27);
    }
    inline std::string extraStyles() {
        return geode::Mod::get()->getSavedValue<std::string>("levelinfo-extra-styles", "");
    }
    inline bool dynamicSong() {
        return internal::safeSetting<bool>("dynamic-song", true);
    }
}

namespace backgrounds {
    inline std::string bgType() {
        return geode::Mod::get()->getSavedValue<std::string>("bg-type", "default");
    }
    inline std::string bgCustomPath() {
        return geode::Mod::get()->getSavedValue<std::string>("bg-custom-path", "");
    }
    inline int bgId() {
        return geode::Mod::get()->getSavedValue<int>("bg-id", 0);
    }
    inline bool bgDarkMode() {
        return geode::Mod::get()->getSavedValue<bool>("bg-dark-mode", false);
    }
    inline float bgDarkIntensity() {
        return geode::Mod::get()->getSavedValue<float>("bg-dark-intensity", 0.5f);
    }
    inline bool bgAdaptiveColors() {
        return geode::Mod::get()->getSavedValue<bool>("bg-adaptive-colors", false);
    }
    inline bool transparentBackgroundMode() {
        return geode::Mod::get()->getSavedValue<bool>("transparent-background-mode", false);
    }
}

namespace popupblur {
    inline bool enabled() {
        return internal::safeSetting<bool>("popup-blur-enabled", true);
    }
    inline std::string style() {
        return geode::Mod::get()->getSavedValue<std::string>("popup-blur-style", "paiblur");
    }
    inline double intensity() {
        return geode::Mod::get()->getSavedValue<double>("popup-blur-intensity", 4.0);
    }
    inline double darkness() {
        return geode::Mod::get()->getSavedValue<double>("popup-blur-darkness", 0.28);
    }
    inline double padding() {
        return geode::Mod::get()->getSavedValue<double>("popup-blur-padding", 4.0);
    }
    inline double cornerRadius() {
        return geode::Mod::get()->getSavedValue<double>("popup-blur-corner-radius", 8.0);
    }
    inline double fadeDuration() {
        return geode::Mod::get()->getSavedValue<double>("popup-blur-fade-duration", 0.18);
    }
    inline bool showPlaceholder() {
        return geode::Mod::get()->getSavedValue<bool>("popup-blur-show-placeholder", true);
    }
}

namespace video {
    inline int fpsLimit() {
        return geode::Mod::get()->getSavedValue<int>("video-fps-limit", 30);
    }
    inline bool audioEnabled() {
        return geode::Mod::get()->getSavedValue<bool>("video-audio-enabled", false);
    }
    inline bool disableVideoChunks() {
        return geode::Mod::get()->getSavedValue<bool>("disable-video-chunks", true);
    }
// 0=auto, 50=low, 75=medium, 100=high.
    inline int videoQuality() {
        return geode::Mod::get()->getSavedValue<int>("video-quality", 0);
    }
// longest-side decode cap in pixels; 0 keeps native size.
// decode-time scaling also reduces ring-buffer, gl texture, pbo, and fbo memory.
    inline int videoMaxDecodeDimension() {
// snapshot per settings version; dim published before version so concurrent opens never race.
        static std::atomic<int> s_cachedDim{-1};
        static std::atomic<uint64_t> s_ver{UINT64_MAX};
        uint64_t ver = internal::g_settingsVersion.load(std::memory_order_relaxed);
        if (ver == s_ver.load(std::memory_order_acquire)) return s_cachedDim.load(std::memory_order_relaxed);
// keep the mapping local to avoid a settings.hpp/video include cycle.
        int q = videoQuality();
        int dim = 1920;
        switch (q) {
            case 100: dim = 0; break;
            case 75:  dim = 1280; break;
            case 50:  dim = 854; break;
            default:  break;
        }
        s_cachedDim.store(dim, std::memory_order_relaxed);
        s_ver.store(ver, std::memory_order_release);
        return dim;
    }
    inline std::string videoBlurType() {
        return geode::Mod::get()->getSavedValue<std::string>("video-blur-type", "none");
    }
    inline float videoBlurIntensity() {
        return geode::Mod::get()->getSavedValue<float>("video-blur-intensity", 0.5f);
    }
// degrees: 0, 90, 180, 270.
    inline int videoRotation() {
        return geode::Mod::get()->getSavedValue<int>("video-rotation", 0);
    }
// 512 mb allows roughly 2–3 concurrent 4k players.
    inline int maxChunkMemoryMB() {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
        return geode::Mod::get()->getSavedValue<int>("video-max-chunk-memory-mb", 256);
#else
        return geode::Mod::get()->getSavedValue<int>("video-max-chunk-memory-mb", 512);
#endif
    }

    inline int maxConcurrentVideos() {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
        return geode::Mod::get()->getSavedValue<int>("video-max-concurrent", 2);
#else
        return geode::Mod::get()->getSavedValue<int>("video-max-concurrent", 4);
#endif
    }

// effective fps = clamp(fpslimit() / activecount, minvideofps(), fpslimit()).
    inline bool adaptiveFPS() {
        return geode::Mod::get()->getSavedValue<bool>("video-adaptive-fps", true);
    }

    inline int minVideoFPS() {
        return geode::Mod::get()->getSavedValue<int>("video-min-fps", 12);
    }

    static constexpr size_t kMaxVideoFileSize = 64ULL * 1024 * 1024;
}

namespace profiles {
    inline std::string scorecellBgType() {
        return geode::Mod::get()->getSavedValue<std::string>("scorecell-background-type", "thumbnail");
    }
    inline float scorecellBlur() {
        return geode::Mod::get()->getSavedValue<float>("scorecell-background-blur", 3.0f);
    }
    inline float scorecellDarkness() {
        return geode::Mod::get()->getSavedValue<float>("scorecell-background-darkness", 0.2f);
    }
    inline float profileThumbWidth() {
        return geode::Mod::get()->getSavedValue<float>("profile-thumb-width", 0.6f);
    }
    inline int64_t profileImgZLayer() {
// -1 keeps the background behind the comment list.
        return geode::Mod::get()->getSavedValue<int>("profile-img-zlayer", -1);
    }
    inline std::string profileBgType() {
        return geode::Mod::get()->getSavedValue<std::string>("profile-bg-type", "none");
    }
    inline std::string profileBgPath() {
        return geode::Mod::get()->getSavedValue<std::string>("profile-bg-path", "");
    }
    inline bool redesignEnabled() {
        return internal::safeSetting<bool>("profile-redesign-enabled", true);
    }
}

namespace moderation {
    inline bool isVerifiedModerator() {
        return paimon::modauth::isVerified();
    }
    inline bool isVerifiedAdmin() {
        return paimon::modauth::isVerified(true);
    }
    inline bool isVerifiedVip() {
        // volatile server verdict only; the persisted flag is a ui hint and
        // editing it in config must never grant upload tiers.
        return paimon::modauth::isVerifiedVip();
    }
    inline bool canUploadGIF() {
        return isVerifiedVip() || isVerifiedModerator() || isVerifiedAdmin();
    }
}

namespace general {
    inline bool smoothScroll() {
        return internal::safeSetting<bool>("smooth-scroll", false);
    }
    inline bool clearCacheOnExit() {
        return internal::safeSetting<bool>("clear-cache-on-exit", false);
    }
    inline std::string language() {
        return internal::safeSetting<std::string>("language", "english");
    }
    inline bool enableDebugLogs() {
        return internal::safeSetting<bool>("enable-debug-logs", false);
    }
    inline bool enableDiskCache() {
        return internal::safeSetting<bool>("enable-disk-cache", true);
    }
    inline bool autoUpdate() {
        return internal::safeSetting<bool>("auto-update", false);
    }
    inline std::string androidGraphicsQuality() {
        return internal::safeSetting<std::string>("android-graphics-quality", "auto");
    }
}

namespace smoothscroll {
    inline constexpr double kSensitivityDefault = 2.0;
    inline constexpr double kSensitivityMin     = 0.25;
    inline constexpr double kSensitivityMax     = 5.0;
    inline constexpr double kSmoothnessDefault  = 1.0;
    inline constexpr double kSmoothnessMin      = 0.25;
    inline constexpr double kSmoothnessMax      = 3.0;
    inline constexpr double kEditorZoomSensitivityDefault = 1.0;
    inline constexpr double kEditorZoomSensitivityMin     = 0.25;
    inline constexpr double kEditorZoomSensitivityMax     = 3.0;
    inline constexpr double kEditorZoomSmoothnessDefault  = 1.15;
    inline constexpr double kEditorZoomSmoothnessMin      = 0.25;
    inline constexpr double kEditorZoomSmoothnessMax      = 3.0;

    inline bool enabled() {
        return internal::safeSetting<bool>("smooth-scroll", false);
    }
    inline double sensitivity() {
        return geode::Mod::get()->getSavedValue<double>("smooth-scroll-sensitivity", kSensitivityDefault);
    }
    inline double smoothness() {
        return geode::Mod::get()->getSavedValue<double>("smooth-scroll-smoothness", kSmoothnessDefault);
    }
    inline bool editorZoomEnabled() {
        return geode::Mod::get()->getSavedValue<bool>("smooth-scroll-editor-zoom", true);
    }
    inline bool fixEditorScroll() {
        return geode::Mod::get()->getSavedValue<bool>("smooth-scroll-fix-editor", true);
    }
    inline double editorZoomSensitivity() {
        return geode::Mod::get()->getSavedValue<double>(
            "smooth-scroll-editor-zoom-sensitivity", kEditorZoomSensitivityDefault);
    }
    inline double editorZoomSmoothness() {
        return geode::Mod::get()->getSavedValue<double>(
            "smooth-scroll-editor-zoom-smoothness", kEditorZoomSmoothnessDefault);
    }
}

namespace smoothui {
    inline bool enabled() {
        return internal::safeSetting<bool>("smooth-ui-enabled", true);
    }
    inline bool reducedMotion() {
        return geode::Mod::get()->getSavedValue<bool>("smooth-ui-reduced-motion", false);
    }
    inline double globalSpeed() {
        return geode::Mod::get()->getSavedValue<double>("smooth-ui-global-speed", 1.0);
    }
    inline double motionStrength() {
        return geode::Mod::get()->getSavedValue<double>("smooth-ui-motion-strength", 1.0);
    }
    inline bool animateButtons() {
        return geode::Mod::get()->getSavedValue<bool>("smooth-ui-animate-buttons", true);
    }
    inline std::string buttonScope() {
        return geode::Mod::get()->getSavedValue<std::string>("smooth-ui-button-scope", "all");
    }
    inline double buttonPressScale() {
        return geode::Mod::get()->getSavedValue<double>("smooth-ui-button-press-scale", 0.94);
    }
    inline bool buttonReleaseBounce() {
        return geode::Mod::get()->getSavedValue<bool>("smooth-ui-button-release-bounce", true);
    }
}

namespace dynamicpopup {
    inline bool enabled() {
        return internal::safeSetting<bool>("dynamic-popup-enabled", true);
    }
    inline bool exitEnabled() {
        return internal::safeSetting<bool>("dynamic-exit-enabled", true);
    }
    inline std::string style() {
        return geode::Mod::get()->getSavedValue<std::string>("dynamic-popup-style", "paimonUI");
    }
    inline double popupSpeed() {
        return geode::Mod::get()->getSavedValue<double>("dynamic-popup-speed", 1.0);
    }
    inline double exitSpeed() {
        return geode::Mod::get()->getSavedValue<double>("dynamic-exit-speed", 1.0);
    }
}

namespace discord_rpc {
    inline bool enabled() {
        auto* mod = geode::Mod::get();
        return mod && mod->hasSetting("discord-rpc-enabled")
            && internal::safeSetting<bool>("discord-rpc-enabled", false);
    }
    inline bool privateMode() {
        return geode::Mod::get()->getSavedValue<bool>("discord-rpc-private-mode", false);
    }
    inline bool idleWhenUnfocused() {
        return geode::Mod::get()->getSavedValue<bool>("discord-rpc-idle-when-unfocused", true);
    }
    inline bool showProgress() {
        return geode::Mod::get()->getSavedValue<bool>("discord-rpc-show-progress", true);
    }
    inline bool includePaimbnailsFeatures() {
        return geode::Mod::get()->getSavedValue<bool>("discord-rpc-include-paimbnails-features", true);
    }
    inline std::string largeText() {
        return geode::Mod::get()->getSavedValue<std::string>("discord-rpc-large-text", "");
    }
    inline std::string largeImageKey() {
        return geode::Mod::get()->getSavedValue<std::string>("discord-rpc-large-image-key", "");
    }
    inline std::string smallImageKey() {
        return geode::Mod::get()->getSavedValue<std::string>("discord-rpc-small-image-key", "");
    }
    inline std::string smallText() {
        return geode::Mod::get()->getSavedValue<std::string>("discord-rpc-small-text", "");
    }
    inline std::string activityType() {
        return geode::Mod::get()->getSavedValue<std::string>("discord-rpc-activity-type", "Playing");
    }
    inline bool showTimestamp() {
        return geode::Mod::get()->getSavedValue<bool>("discord-rpc-show-timestamp", true);
    }
    inline bool overrideDetails() {
        return geode::Mod::get()->getSavedValue<bool>("discord-rpc-override-details", false);
    }
    inline std::string customDetails() {
        return geode::Mod::get()->getSavedValue<std::string>("discord-rpc-custom-details", "");
    }
    inline bool overrideState() {
        return geode::Mod::get()->getSavedValue<bool>("discord-rpc-override-state", false);
    }
    inline std::string customState() {
        return geode::Mod::get()->getSavedValue<std::string>("discord-rpc-custom-state", "");
    }
}

namespace icon_maker {
    inline bool enabled() {
        return internal::safeSetting<bool>("icon-maker-enabled", true);
    }
}

namespace cursor {
    inline bool hideInGameplay() {
        return geode::Mod::get()->getSavedValue<bool>("custom-cursor-hide-in-gameplay", true);
    }
}

namespace input_scroll {
    inline bool enabled() {
        return internal::safeSetting<bool>("input-scroll-enable", false);
    }
    inline int intStep() {
        return static_cast<int>(internal::safeSetting<int64_t>("input-scroll-step", 1));
    }
    inline std::string decimalModifier() {
        return internal::safeSetting<std::string>("input-scroll-decimal-modifier", "shift");
    }
    inline double decimalStep() {
        return internal::safeSetting<double>("input-scroll-decimal-step", 0.10);
    }
    inline int decimalPlaces() {
        return static_cast<int>(internal::safeSetting<int64_t>("input-scroll-decimal-places", 2));
    }
    inline bool focusOnly() {
        return internal::safeSetting<bool>("input-scroll-focus-only", false);
    }
    inline bool wrap() {
        return internal::safeSetting<bool>("input-scroll-wrap", false);
    }
}

namespace quality {
// 22 main levels are pinned; the byte cap remains the real memory limit.
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    inline size_t ramCacheEntries() { return 40; }
    inline size_t ramCacheBytes()   { return 100ull * 1024 * 1024; }
#else
    inline size_t ramCacheEntries() { return 64; }
    inline size_t ramCacheBytes()   { return 200ull * 1024 * 1024; }
#endif
    inline size_t diskCacheBytes()  { return 512ull * 1024 * 1024; }
    inline std::string cacheSubdir() { return "cache"; }
}

}
