#include "../framework/PermissionPolicy.hpp"
#include "../framework/HookInterceptor.hpp"
#include "../utils/AudioInterop.hpp"
#include "../utils/ExtendedKeybind.hpp"
#include "../utils/Localization.hpp"
#include <Geode/Geode.hpp>
#include <atomic>

using namespace geode::prelude;

namespace paimon {

static void registerDefaultHooks() {
    auto& hooks = HookInterceptor::get();

    hooks.addPreHook("upload", [](HookContext const& ctx) -> HookResult {
        constexpr size_t MAX_PNG = 5 * 1024 * 1024;
        constexpr size_t MAX_GIF = 10 * 1024 * 1024;
        constexpr size_t MAX_MP4 = 25 * 1024 * 1024;

        size_t limit = MAX_PNG;
        if (ctx.format == "gif") limit = MAX_GIF;
        else if (ctx.format == "mp4") limit = MAX_MP4;

        if (ctx.dataSize > limit) {
            return HookResult::deny(
                fmt::format(
                    fmt::runtime(paimon::loc::tx(
                        "Archivo demasiado grande: {} bytes (limite: {} bytes)",
                        "File too large: {} bytes (limit: {} bytes)"
                    )),
                    ctx.dataSize, limit
                )
            );
        }
        if (ctx.format == "gif" || ctx.format == "mp4") {
            auto auth = PermissionPolicy::get().authorize(PermissionTier::Contributor);
            if (!auth) return HookResult::deny(auth.reason);
        }
        return HookResult::allow();
    });

    hooks.addPreHook("validate", [](HookContext const& ctx) -> HookResult {
        if (!ctx.data || ctx.data->size() < 4) {
            return HookResult::deny(paimon::loc::tx("Datos vacios o insuficientes", "Empty or insufficient data"));
        }
        auto const* bytes = ctx.data->data();
        auto sz = ctx.data->size();
        bool validPNG = (bytes[0] == 0x89 && bytes[1] == 0x50 &&
                         bytes[2] == 0x4E && bytes[3] == 0x47);
        bool validGIF = (bytes[0] == 0x47 && bytes[1] == 0x49 && bytes[2] == 0x46);
        bool validMP4 = (sz >= 8 &&
                         bytes[4] == 0x66 && bytes[5] == 0x74 &&
                         bytes[6] == 0x79 && bytes[7] == 0x70);

        if (ctx.format == "png" && !validPNG) return HookResult::deny(paimon::loc::tx("Magic bytes invalidos para PNG", "Invalid PNG magic bytes"));
        if (ctx.format == "gif" && !validGIF) return HookResult::deny(paimon::loc::tx("Magic bytes invalidos para GIF", "Invalid GIF magic bytes"));
        if (ctx.format == "mp4" && !validMP4) return HookResult::deny(paimon::loc::tx("Magic bytes invalidos para MP4", "Invalid MP4 magic bytes"));

        return HookResult::allow();
    });

    static std::atomic<int> s_uploadCount{0};
    hooks.addPreHook("security-check", [](HookContext const&) -> HookResult {
        constexpr int MAX_UPLOADS_PER_SESSION = 50;
        if (s_uploadCount.load(std::memory_order_relaxed) >= MAX_UPLOADS_PER_SESSION) {
            return HookResult::deny(paimon::loc::tx("Limite de uploads por sesion alcanzado", "Session upload limit reached"));
        }
        s_uploadCount.fetch_add(1, std::memory_order_relaxed);
        return HookResult::allow();
    });

    log::info("[PaimonFramework] Default hooks registered (upload/validate/security-check)");
}

static void registerDynamicSongHooks() {
    auto& hooks = HookInterceptor::get();

    hooks.addPreHook("dynamic-play", [](HookContext const&) -> HookResult {
        if (paimon::isVideoAudioInteropActive()) {
            return HookResult::deny("Video audio is active");
        }
        if (paimon::isProfileMusicInteropActive()) {
            return HookResult::deny("Profile music is active");
        }
        return HookResult::allow();
    });

    log::info("[PaimonFramework] Dynamic-song hooks registered");
}

void initFramework() {
    registerDefaultHooks();
    registerDynamicSongHooks();

    paimon::keybinds::initExtendedKeybindSystem();

    log::info("[PaimonFramework] Framework initialized");
}

} // namespace paimon
