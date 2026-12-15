#pragma once

#include "PaiAst.hpp"
#include "PaiCompiler.hpp"
#include "PaiVM.hpp"
#include "StateDiffStack.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include <Geode/Geode.hpp>
#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::mods {

struct InstalledModEntry {
    std::string id;
    std::string storeId;
    std::string localFile;
    PmodDocument document;
    bool enabled = false;
    bool isBuiltIn = false;
    bool isEphemeral = false;
    bool isQuarantined = false;
    uint32_t capabilities = CAP_NONE;
    bool isFairPlay = true;
    bool requiresSafeMode = false;
    std::unique_ptr<PaiVMInstance> vm;
    // Scheduling / health (kernel frame budget)
    float pendingDt = 0.f;        // time not yet delivered because the frame budget ran out
    float avgTickMicros = 0.f;    // EMA of the per-frame cost of this mod
    uint32_t skippedFrames = 0;
};

struct KernelOpResult {
    bool ok = false;
    std::string error;
    std::string modId;
};

class PaimonKernel final : public IKernelHost {
public:
    static constexpr char const* kModuleId = "paimbnails.kernel.system";

    static PaimonKernel& get();

    void boot();
    void shutdown();

    bool isKernelModuleEnabled() const;
    bool hasEvent(uint64_t eventBit) const {
        return (m_activeEventMask.load(std::memory_order_relaxed) & eventBit) != 0;
    }

    // Install / hot-load / hot-reload / unload
    KernelOpResult installFromDocument(PmodDocument doc, bool enableNow = true,
                                       std::string const& storeId = "", bool isBuiltIn = false,
                                       std::string const& localFile = {});
    KernelOpResult installFromJson(std::string_view jsonText, bool enableNow = true,
                                   std::string const& storeId = "");
    KernelOpResult importLocalFile(std::filesystem::path const& path, bool enableNow = true);
    KernelOpResult exportToFile(std::string const& modId, std::filesystem::path const& destPath) const;
    KernelOpResult hotReload(PmodDocument doc);
    KernelOpResult setEnabled(std::string const& modId, bool enabled);
    KernelOpResult uninstall(std::string const& modId);
    bool setStoreId(std::string const& modId, std::string const& storeId);

    // Ephemeral Try-Before-Install
    KernelOpResult tryEphemeral(std::string_view jsonText, std::string const& storeId = "");
    KernelOpResult commitEphemeral();
    void discardEphemeral();
    bool hasEphemeral() const { return !m_ephemeralId.empty(); }
    std::string const& ephemeralId() const { return m_ephemeralId; }

    // Quarantining (server killswitch)
    void applyQuarantineList(std::vector<std::string> const& storeOrModIds);

    // Mod settings live mutation
    void setModSetting(std::string const& modId, std::string const& key, std::string const& value);
    std::string getModSetting(std::string const& modId, std::string const& key) const;

    // Inspection for UI / PaiForge
    std::vector<InstalledModEntry const*> listMods() const;
    InstalledModEntry const* findMod(std::string const& modId) const;
    InstalledModEntry const* findByStoreId(std::string const& storeId) const;
    size_t enabledCount() const;
    bool isSafeModeActive() const;
    EffectiveKernelState effectiveState() const { return m_stateStack.composite(); }

    // Live runtime hooks -> Kernel
    void setPreviewStageActive(bool active) { m_previewStageActive = active; }
    bool isPreviewStageActive() const { return m_previewStageActive; }
    void onFrameTick(float dt);
    void dispatchEvent(KernelEventPayload const& evt);
    void onSceneLayerEntered(std::string const& layerName, cocos2d::CCNode* layerNode);
    void onPlayLayerInit(PlayLayer* pl);
    void onPlayLayerUpdate(PlayLayer* pl, float dt);
    void onPlayLayerDeath(PlayLayer* pl);
    void onPlayLayerJump();
    void onPlayLayerExit();
    void onKeyPressed(std::string const& keyName);
    void updateBeatEnergy(double energy);

    // IKernelHost implementation
    KernelSensorSnapshot readSensors() const override;
    bool queryNodeExists(std::string const& nodeId) const override;
    double queryAssetX(std::string const& modId, std::string const& assetId) const override;
    double queryAssetY(std::string const& modId, std::string const& assetId) const override;

    void onAssetSpawn(std::string const& modId, AssetSpawnParams const& params) override;
    void onAssetMove(std::string const& modId, std::string const& target, float x, float y, float duration) override;
    void onAssetMoveBy(std::string const& modId, std::string const& target, float dx, float dy, float duration) override;
    void onAssetScale(std::string const& modId, std::string const& target, float scale, float duration) override;
    void onAssetRotate(std::string const& modId, std::string const& target, float angle, float duration) override;
    void onAssetTint(std::string const& modId, std::string const& target, std::string const& colorHex, float opacity) override;
    void onAssetVisible(std::string const& modId, std::string const& target, bool visible) override;
    void onAssetSetButton(std::string const& modId, std::string const& id, bool asButton) override;
    void onAssetSetZ(std::string const& modId, std::string const& target, int zOrder) override;
    void onAssetSetSprite(std::string const& modId, std::string const& id, std::string const& sprite) override;
    void onAssetLabel(std::string const& modId, std::string const& id, std::string const& text,
                      std::string const& layer, float x, float y, float scale,
                      std::string const& colorHex, std::string const& font) override;
    void onAssetAnimate(std::string const& modId, std::string const& target, std::string const& anim, float speed) override;
    void onAssetRemove(std::string const& modId, std::string const& target) override;
    void onSceneModifyNode(std::string const& modId, std::string const& nodeId, float dx, float dy,
                           float scale, float opacity, bool visible, std::string const& colorHex) override;
    void onSceneRestoreNode(std::string const& modId, std::string const& nodeId) override;
    void onSceneGotoLayer(std::string const& modId, std::string const& layer) override;
    void onFloatingText(std::string const& modId, std::string const& text, float x, float y,
                        std::string const& colorHex, float duration) override;
    void onClearHuds(std::string const& modId) override;
    void onParticlesAt(std::string const& modId, std::string const& preset, float x, float y,
                       int count, std::string const& colorHex) override;

    void onNotify(std::string const& modId, std::string const& text, std::string const& style) override;
    void onBanner(std::string const& modId, std::string const& title, std::string const& subtitle,
                  std::string const& colorHex, float duration) override;
    void onHudText(std::string const& modId, std::string const& id, std::string const& text,
                   std::string const& anchor, std::string const& colorHex, float scale) override;
    void onHudBar(std::string const& modId, std::string const& id, std::string const& label,
                  float value, float maxVal, std::string const& anchor, std::string const& colorHex) override;
    void onHudAnimate(std::string const& modId, std::string const& id, std::string const& anim) override;
    void onHudRemove(std::string const& modId, std::string const& id) override;
    void onMenuButton(std::string const& modId, std::string const& buttonId,
                      std::string const& label, std::string const& layer) override;
    void onHudOpacity(std::string const& modId, float opacity) override;
    void onAlert(std::string const& modId, std::string const& title, std::string const& message) override;
    void onScreenTint(std::string const& modId, std::string const& colorHex, float opacity, float duration) override;
    void onFlash(std::string const& modId, std::string const& colorHex, float opacity, float duration) override;
    void onCameraShake(std::string const& modId, float intensity, float duration) override;
    void onCameraZoom(std::string const& modId, float zoom, float duration) override;
    void onShaderFx(std::string const& modId, std::string const& effect, float intensity, float duration) override;
    void onParticles(std::string const& modId, std::string const& preset, int count, std::string const& colorHex) override;
    void onRainbowHud(std::string const& modId, bool enabled, float speed) override;
    void onClearFx(std::string const& modId) override;
    void onPlaySfx(std::string const& modId, std::string const& sound, float volume, float pitch) override;
    void onMusicVolume(std::string const& modId, float volume) override;
    void onSfxVolume(std::string const& modId, float volume) override;
    void onMusicPitch(std::string const& modId, float pitch) override;
    void onResetAudioMix(std::string const& modId) override;
    void onSetTimeScale(std::string const& modId, float scale) override;
    void onSetPlayerScale(std::string const& modId, float scale) override;
    void onSetGravityMult(std::string const& modId, float mult) override;
    void onSetPlayerTint(std::string const& modId, std::string const& colorHex) override;
    void onSetPlayerOpacity(std::string const& modId, float opacity) override;
    void onResetSandbox(std::string const& modId) override;
    void onPetReact(std::string const& modId, std::string const& mood) override;
    void onPetSay(std::string const& modId, std::string const& text) override;
    void onCopyClipboard(std::string const& modId, std::string const& text) override;
    void onOpenHubTab(std::string const& modId, std::string const& tab) override;
    void onLog(std::string const& modId, std::string const& message) override;
    void onModFault(std::string const& modId, std::string const& blockId, std::string const& reason) override;
    void onGenericCall(std::string const& modId, std::string const& kind, std::vector<PaiValue> const& args) override;
    PaiValue onGenericQuery(std::string const& modId, std::string const& kind, std::vector<PaiValue> const& args) override;

    std::filesystem::path modsDirectory() const;

    // Kernel-wide limits that keep many simultaneous mods from starving the game.
    static constexpr float kFrameBudgetMicros = 4000.f; // all mods together, per frame
    static constexpr size_t kMaxAssetsPerMod = 96;
    static constexpr size_t kMaxAssetsTotal = 600;
    static constexpr size_t kMaxLabelsPerMod = 32;
    static constexpr size_t kMaxHudsPerMod = 16;
    static constexpr size_t kMaxBarsPerMod = 8;
    static constexpr size_t kMaxButtonsPerMod = 8;
    static constexpr size_t kMaxNodeEditsPerMod = 32;
    static constexpr int kMaxLiveParticles = 400;
    static constexpr int kMaxLiveFloatingTexts = 48;
    float lastFrameMicros() const { return m_lastFrameMicros; }
    std::string const& currentScreen() const { return m_currentScreen; }

private:
    struct HudSpec {
        std::string modId;
        std::string id;
        std::string text;
        std::string anchor;
        cocos2d::ccColor3B color{255, 255, 255};
        float scale = 0.45f;
        paimon::SafeNodeHandle<cocos2d::CCLabelBMFont> node;
    };

    struct HudBarSpec {
        std::string modId;
        std::string id;
        std::string label;
        float value = 0.f;
        float maxVal = 100.f;
        std::string anchor;
        cocos2d::ccColor3B color{85, 242, 255};
        paimon::SafeNodeHandle<cocos2d::CCNode> rootNode;
        paimon::SafeNodeHandle<cocos2d::CCLayerColor> fillNode;
        paimon::SafeNodeHandle<cocos2d::CCLabelBMFont> labelNode;
    };

    struct MenuButtonSpec {
        std::string modId;
        std::string buttonId;
        std::string label;
        std::string layer;
        paimon::SafeNodeHandle<CCMenuItemSpriteExtra> node;
    };

    struct SpawnedAssetEntry {
        std::string modId;
        std::string id;
        std::string group = "default";
        std::string sprite;
        std::string layer = "MenuLayer";
        float x = 284.f;
        float y = 160.f;
        float scale = 1.f;
        float rotation = 0.f;
        float opacity = 1.f;
        cocos2d::ccColor3B color{255, 255, 255};
        int zOrder = 50;
        bool asButton = false;
        bool visible = true;
        std::string loopAnim; // "", "float", "pulse", "spin", "wobble", "rainbow"
        float loopSpeed = 1.f;
        float animPhase = 0.f;
        std::string followMode;   // "", follow, parallax, look_at
        float followStrength = 0.15f;
        bool flipX = false;
        bool flipY = false;
        bool isThumbnail = false; // paimon.show_thumbnail (texture loaded async)
        int thumbLevelId = 0;
        float thumbWidth = 160.f;
        float thumbBlur = 0.f;
        uint32_t thumbToken = 0;
        bool thumbScaled = false;
        paimon::SafeNodeHandle<cocos2d::CCNode> hostNode;
        paimon::SafeNodeHandle<cocos2d::CCSprite> visualSprite;
    };

    struct SceneLabelEntry {
        std::string modId;
        std::string id;
        std::string text;
        std::string layer = "MenuLayer";
        float x = 284.f;
        float y = 260.f;
        float scale = 0.55f;
        cocos2d::ccColor3B color{255, 216, 77};
        std::string font = "goldFont.fnt";
        paimon::SafeNodeHandle<cocos2d::CCLabelBMFont> node;
    };

    struct ModifiedNodeBackup {
        std::string modId;
        std::string layerName;
        std::string nodeId;
        float dx = 0.f;
        float dy = 0.f;
        float scale = 1.f;
        float opacity = 1.f;
        bool visible = true;
        cocos2d::ccColor3B color{255, 255, 255};
        bool hasCapturedOrig = false;
        cocos2d::CCPoint origPos{0.f, 0.f};
        float origScaleX = 1.f;
        float origScaleY = 1.f;
        bool origVisible = true;
        bool origHasRgba = false;
        GLubyte origOpacity = 255;
        cocos2d::ccColor3B origColor{255, 255, 255};
        paimon::SafeNodeHandle<cocos2d::CCNode> node;
    };

    struct CountdownSpec {
        std::string modId;
        std::string id;
        float remaining = 0.f;
        std::string anchor;
        cocos2d::ccColor3B color{255, 216, 77};
        std::string signal;
        paimon::SafeNodeHandle<cocos2d::CCLabelBMFont> node;
    };

    struct TypewriterSpec {
        std::string modId;
        std::string id;
        std::vector<std::string> chars;
        float progress = 0.f;
        float speed = 30.f;
        size_t shown = 0;
        paimon::SafeNodeHandle<cocos2d::CCLabelBMFont> node;
    };

    struct BlurSpec {
        std::string modId;
        float intensity = 4.f;
        float darkness = 0.25f;
        paimon::SafeNodeHandle<cocos2d::CCNode> node;
    };

    struct MouseTrailSpec {
        std::string modId;
        std::string preset;
        float rate = 30.f;
        float accum = 0.f;
        cocos2d::CCPoint lastPos{-1.f, -1.f};
    };

    struct MusicFadeSpec {
        std::string modId;
        float from = 1.f;
        float to = 1.f;
        float elapsed = 0.f;
        float duration = 1.f;
    };

    PaimonKernel() = default;

    std::atomic<uint64_t> m_activeEventMask{0};
    bool m_booted = false;
    bool m_shuttingDown = false;
    bool m_previewStageActive = false;
    std::string m_currentScreen = "MenuLayer";
    std::string m_ephemeralId;
    double m_beatEnergy = 0.0;
    bool m_beatHigh = false;
    double m_fps = 60.0;
    int m_sessionDeaths = 0;
    int m_baselineBestPct = 0;
    bool m_newBestTriggeredThisAttempt = false;
    std::string m_lastGamemode = "cube";
    float m_persistSaveTimer = 0.f;
    float m_fxAnimPhase = 0.f;
    float m_alertCooldown = 0.f;
    float m_clipboardCooldown = 0.f;
    float m_navCooldown = 0.f;
    bool m_hasAudioBaseline = false;
    float m_baselineMusicVol = 1.f;
    float m_baselineSfxVol = 1.f;
    cocos2d::CCScene* m_lastRunningScene = nullptr;
    bool m_loadingDisk = false;
    bool m_stateDirty = false;
    float m_stateSaveTimer = 0.f;
    size_t m_tickCursor = 0;
    float m_lastFrameMicros = 0.f;
    float m_lastDt = 0.f;
    bool m_ownsSceneTransform = false;
    bool m_ownsTimeScale = false;
    bool m_lastPractice = false;
    int m_lastAttempt = -1;
    double m_attemptSeconds = 0.0;
    int m_attemptJumps = 0;
    int m_infoLevelId = 0;
    std::string m_infoLevelAuthor;
    int m_infoLevelLikes = 0;
    int m_infoLevelDownloads = 0;
    uint32_t m_thumbTokenSeq = 0;
    uint64_t m_frameCounter = 0;
    mutable uint64_t m_sensorFrame = ~0ull;
    mutable KernelSensorSnapshot m_sensorCache;
    bool m_busSubscribed = false;
    uint64_t m_thumbBusHandle = 0;
    std::size_t m_musicListenerToken = 0;
    std::map<std::string, PaiValue> m_globals;
    double m_clock = 0.0;
    std::deque<std::pair<double, int>> m_particleWindows; // (expiresAt, count)
    std::deque<double> m_floatWindows;
    uint64_t m_sfxFrame = 0;
    int m_sfxThisFrame = 0;
    uint64_t m_signalFrame = 0;
    int m_signalsThisFrame = 0;
    float m_musicCtlCooldown = 0.f;
    float m_askCooldown = 0.f;
    std::map<std::string, geode::Ref<cocos2d::CCTexture2D>> m_thumbTextures; // "level:blur" -> texture
    std::deque<std::string> m_thumbTextureLru;
    std::set<std::string> m_thumbFlipY;
    std::set<std::string> m_thumbPending;
    float m_letterboxSize = 0.f;
    std::vector<CountdownSpec> m_countdowns;
    std::vector<TypewriterSpec> m_typewriters;
    std::vector<BlurSpec> m_blurs;
    std::vector<MouseTrailSpec> m_mouseTrails;
    std::vector<MusicFadeSpec> m_musicFades;
    paimon::SafeNodeHandle<cocos2d::CCNode> m_letterbox;
    std::string m_letterboxOwner;

    std::vector<std::unique_ptr<InstalledModEntry>> m_mods;
    StateDiffStack m_stateStack;
    std::vector<HudSpec> m_hudSpecs;
    std::vector<HudBarSpec> m_hudBars;
    std::vector<MenuButtonSpec> m_menuButtons;
    std::vector<SpawnedAssetEntry> m_spawnedAssets;
    std::vector<SceneLabelEntry> m_sceneLabels;
    std::vector<ModifiedNodeBackup> m_modifiedNodes;

    paimon::SafeNodeHandle<cocos2d::CCLayerColor> m_fxOverlay;
    paimon::SafeNodeHandle<cocos2d::CCNode> m_tryBanner;
    paimon::SafeNodeHandle<PlayLayer> m_activePlayLayer;
    paimon::SafeNodeHandle<cocos2d::CCNode> m_activeLayerNode;

    InstalledModEntry* findModMut(std::string const& modId);
    void safeDispatch(InstalledModEntry& m, KernelEventPayload const& evt);
    void safeTick(InstalledModEntry& m, float dt);
    void handleVmException(InstalledModEntry& m, char const* what);
    void markStateDirty();
    void subscribeEcosystemEvents();
    size_t countAssetsFor(std::string const& modId) const;
    void spawnParticle(cocos2d::CCNode* parent, cocos2d::ccColor3B color, cocos2d::CCPoint pos,
                       cocos2d::CCPoint delta, float size, float dur, float spin);
    void tickExtras(float dt);
    void applyBlurOverlay();
    bool canNavigateNow() const;
    bool reserveParticles(int count, float lifetime);
    bool reserveFloatingText(float lifetime);
    bool reserveSfx();
    void dispatchToMod(std::string const& modId, KernelEventPayload const& evt);
    void requestThumbnailFor(SpawnedAssetEntry& entry);
    cocos2d::CCSprite* createThumbnailSprite(SpawnedAssetEntry& entry);
    int effectiveLevelId() const;
    void recomputeEventMask();
    void rollbackModResources(std::string const& modId);
    void applyAudioMix();
    void applyHudToCurrentScene(HudSpec& spec);
    void applyHudBarToCurrentScene(HudBarSpec& spec);
    void mountMenuButtonsOnLayer(std::string const& layerName, cocos2d::CCNode* layerNode);
    void mountSpawnedAsset(SpawnedAssetEntry& entry, bool forceRebuild = false);
    void mountSceneLabel(SceneLabelEntry& entry, bool forceRebuild = false);
    void remountAssetsForCurrentScene();
    void syncActiveLayerFromScene(cocos2d::CCScene* scene);
    void tickSpawnedAssets(float dt);
    void applyModifiedNodeOnLayer(ModifiedNodeBackup& modNode, cocos2d::CCNode* layerNode);
    void restoreModifiedNode(ModifiedNodeBackup& modNode);
    static bool matchesAssetTarget(SpawnedAssetEntry const& entry, std::string const& modId, std::string const& target);
    void updateVisualOverlay(float dt);
    void updateTryBanner();
    void loadDiskState();
    void saveDiskState() const;
    void persistSingleMod(InstalledModEntry const& entry) const;
    void ensureTickerStarted();
    static std::string detectGamemode(PlayerObject* p);
    static cocos2d::ccColor3B parseHexColor(std::string const& hex);
    static cocos2d::ccColor3B hsvToRgb(float h, float s, float v);
};

} // namespace paimon::mods
