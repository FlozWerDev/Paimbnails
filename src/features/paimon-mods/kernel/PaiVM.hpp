#pragma once

#include "PaiCompiler.hpp"

#include <cstdint>
#include <deque>
#include <map>
#include <unordered_map>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::mods {

struct PaiValue {
    enum class Type : uint8_t { Nil = 0, Bool, Number, Text };
    Type type = Type::Nil;
    bool b = false;
    double n = 0.0;
    std::string s;

    static PaiValue nil() { return {}; }
    static PaiValue fromBool(bool v) { PaiValue r; r.type = Type::Bool; r.b = v; return r; }
    static PaiValue fromNum(double v) { PaiValue r; r.type = Type::Number; r.n = v; return r; }
    static PaiValue fromStr(std::string v) { PaiValue r; r.type = Type::Text; r.s = std::move(v); return r; }

    bool asBool() const;
    double asNum() const;
    std::string asStr() const;
    bool equals(PaiValue const& other) const;
};

struct KernelSensorSnapshot {
    double percent = 0.0;
    double bestPercent = 0.0;
    bool isNewBest = false;
    int attempts = 0;
    int deathsSession = 0;
    bool isPractice = false;
    std::string gamemode = "cube";
    bool isMini = false;
    bool isDual = false;
    bool isUpsideDown = false;
    std::string levelName;
    int levelId = 0;
    int levelStars = 0;
    bool isDemon = false;
    bool isPlatformer = false;
    double playerX = 0.0;
    double playerY = 0.0;
    double playerVelY = 0.0;
    double mouseX = 0.0;
    double mouseY = 0.0;
    double winWidth = 569.0;
    double winHeight = 320.0;
    double fps = 60.0;
    std::string screen = "MenuLayer";
    double beatEnergy = 0.0;
    std::string username;
    bool isEditor = false;
    int totalModsActive = 0;
};

struct AssetSpawnParams {
    std::string id;
    std::string sprite;
    std::string layer;
    float x = 284.f;
    float y = 160.f;
    float scale = 1.f;
    float rotation = 0.f;
    float opacity = 1.f;
    std::string colorHex = "#FFFFFF";
    int zOrder = 50;
    std::string group = "default";
    bool asButton = false;
};

struct KernelEventPayload {
    uint64_t eventBit = EVT_NONE;
    std::string textParam = {};   // used for hat filters (button id, key, signal, mode, screen...)
    double numParam = 0.0;
    std::string valueText = {};   // optional extra data readable with "event data (text)"
};

class IKernelHost {
public:
    virtual ~IKernelHost() = default;
    virtual KernelSensorSnapshot readSensors() const = 0;
    virtual bool queryNodeExists(std::string const& nodeId) const { (void)nodeId; return false; }
    virtual double queryAssetX(std::string const& modId, std::string const& assetId) const { (void)modId; (void)assetId; return 0.0; }
    virtual double queryAssetY(std::string const& modId, std::string const& assetId) const { (void)modId; (void)assetId; return 0.0; }

    // Scene & Asset syscalls
    virtual void onAssetSpawn(std::string const& modId, AssetSpawnParams const& params) { (void)modId; (void)params; }
    virtual void onAssetMove(std::string const& modId, std::string const& target, float x, float y, float duration) { (void)modId; (void)target; (void)x; (void)y; (void)duration; }
    virtual void onAssetMoveBy(std::string const& modId, std::string const& target, float dx, float dy, float duration) { (void)modId; (void)target; (void)dx; (void)dy; (void)duration; }
    virtual void onAssetScale(std::string const& modId, std::string const& target, float scale, float duration) { (void)modId; (void)target; (void)scale; (void)duration; }
    virtual void onAssetRotate(std::string const& modId, std::string const& target, float angle, float duration) { (void)modId; (void)target; (void)angle; (void)duration; }
    virtual void onAssetTint(std::string const& modId, std::string const& target, std::string const& colorHex, float opacity) { (void)modId; (void)target; (void)colorHex; (void)opacity; }
    virtual void onAssetVisible(std::string const& modId, std::string const& target, bool visible) { (void)modId; (void)target; (void)visible; }
    virtual void onAssetSetButton(std::string const& modId, std::string const& id, bool asButton) { (void)modId; (void)id; (void)asButton; }
    virtual void onAssetSetZ(std::string const& modId, std::string const& target, int zOrder) { (void)modId; (void)target; (void)zOrder; }
    virtual void onAssetSetSprite(std::string const& modId, std::string const& id, std::string const& sprite) { (void)modId; (void)id; (void)sprite; }
    virtual void onAssetLabel(std::string const& modId, std::string const& id, std::string const& text,
                              std::string const& layer, float x, float y, float scale,
                              std::string const& colorHex, std::string const& font) {
        (void)modId; (void)id; (void)text; (void)layer; (void)x; (void)y; (void)scale; (void)colorHex; (void)font;
    }
    virtual void onAssetAnimate(std::string const& modId, std::string const& target, std::string const& anim, float speed) { (void)modId; (void)target; (void)anim; (void)speed; }
    virtual void onAssetRemove(std::string const& modId, std::string const& target) { (void)modId; (void)target; }
    virtual void onSceneModifyNode(std::string const& modId, std::string const& nodeId, float dx, float dy,
                                   float scale, float opacity, bool visible, std::string const& colorHex) {
        (void)modId; (void)nodeId; (void)dx; (void)dy; (void)scale; (void)opacity; (void)visible; (void)colorHex;
    }
    virtual void onSceneRestoreNode(std::string const& modId, std::string const& nodeId) { (void)modId; (void)nodeId; }
    virtual void onSceneGotoLayer(std::string const& modId, std::string const& layer) { (void)modId; (void)layer; }
    virtual void onFloatingText(std::string const& modId, std::string const& text, float x, float y,
                                std::string const& colorHex, float duration) {
        (void)modId; (void)text; (void)x; (void)y; (void)colorHex; (void)duration;
    }
    virtual void onClearHuds(std::string const& modId) { (void)modId; }
    virtual void onParticlesAt(std::string const& modId, std::string const& preset, float x, float y,
                               int count, std::string const& colorHex) {
        (void)modId; (void)preset; (void)x; (void)y; (void)count; (void)colorHex;
    }

    // Standard syscalls
    virtual void onNotify(std::string const& modId, std::string const& text, std::string const& style) = 0;
    virtual void onBanner(std::string const& modId, std::string const& title, std::string const& subtitle,
                          std::string const& colorHex, float duration) = 0;
    virtual void onHudText(std::string const& modId, std::string const& id, std::string const& text,
                           std::string const& anchor, std::string const& colorHex, float scale) = 0;
    virtual void onHudBar(std::string const& modId, std::string const& id, std::string const& label,
                          float value, float maxVal, std::string const& anchor, std::string const& colorHex) = 0;
    virtual void onHudAnimate(std::string const& modId, std::string const& id, std::string const& anim) = 0;
    virtual void onHudRemove(std::string const& modId, std::string const& id) = 0;
    virtual void onMenuButton(std::string const& modId, std::string const& buttonId,
                              std::string const& label, std::string const& layer) = 0;
    virtual void onHudOpacity(std::string const& modId, float opacity) = 0;
    virtual void onAlert(std::string const& modId, std::string const& title, std::string const& message) = 0;
    virtual void onScreenTint(std::string const& modId, std::string const& colorHex, float opacity, float duration) = 0;
    virtual void onFlash(std::string const& modId, std::string const& colorHex, float opacity, float duration) = 0;
    virtual void onCameraShake(std::string const& modId, float intensity, float duration) = 0;
    virtual void onCameraZoom(std::string const& modId, float zoom, float duration) = 0;
    virtual void onShaderFx(std::string const& modId, std::string const& effect, float intensity, float duration) = 0;
    virtual void onParticles(std::string const& modId, std::string const& preset, int count, std::string const& colorHex) = 0;
    virtual void onRainbowHud(std::string const& modId, bool enabled, float speed) = 0;
    virtual void onClearFx(std::string const& modId) = 0;
    virtual void onPlaySfx(std::string const& modId, std::string const& sound, float volume, float pitch) = 0;
    virtual void onMusicVolume(std::string const& modId, float volume) = 0;
    virtual void onSfxVolume(std::string const& modId, float volume) = 0;
    virtual void onMusicPitch(std::string const& modId, float pitch) = 0;
    virtual void onResetAudioMix(std::string const& modId) = 0;
    virtual void onSetTimeScale(std::string const& modId, float scale) = 0;
    virtual void onSetPlayerScale(std::string const& modId, float scale) = 0;
    virtual void onSetGravityMult(std::string const& modId, float mult) = 0;
    virtual void onSetPlayerTint(std::string const& modId, std::string const& colorHex) = 0;
    virtual void onSetPlayerOpacity(std::string const& modId, float opacity) = 0;
    virtual void onResetSandbox(std::string const& modId) = 0;
    virtual void onPetReact(std::string const& modId, std::string const& mood) = 0;
    virtual void onPetSay(std::string const& modId, std::string const& text) = 0;
    virtual void onCopyClipboard(std::string const& modId, std::string const& text) = 0;
    virtual void onOpenHubTab(std::string const& modId, std::string const& tab) = 0;
    virtual void onLog(std::string const& modId, std::string const& message) = 0;
    virtual void onModFault(std::string const& modId, std::string const& blockId, std::string const& reason) = 0;

    // Catalog-driven blocks (PaiForge pass 5+). `args` follow the catalog parameter order.
    virtual void onGenericCall(std::string const& modId, std::string const& kind, std::vector<PaiValue> const& args) {
        (void)modId; (void)kind; (void)args;
    }
    virtual PaiValue onGenericQuery(std::string const& modId, std::string const& kind, std::vector<PaiValue> const& args) {
        (void)modId; (void)kind; (void)args;
        return PaiValue::nil();
    }
};

struct ModProfilerStats {
    uint64_t totalTicks = 0;
    uint64_t totalOps = 0;
    uint32_t lastTickMicros = 0;
    uint32_t peakTickMicros = 0;
    uint32_t activeFibers = 0;
    std::string lastExecutedBlockId;
    uint32_t droppedFibers = 0;
    uint32_t lastTickOps = 0;
    bool faulted = false;
    std::string faultBlockId;
    std::string faultReason;
    std::deque<std::string> recentLogs;
};

class PaiVMInstance {
public:
    static constexpr uint32_t kMaxOpsPerTick = 10000;
    static constexpr uint32_t kMaxTickMicros = 1500;
    static constexpr size_t kMaxFibers = 32;
    static constexpr size_t kMaxStackDepth = 256;
    static constexpr size_t kMaxPersistBytes = 64 * 1024;
    static constexpr size_t kMaxListItems = 256;
    static constexpr size_t kMaxLogEntries = 40;

    explicit PaiVMInstance(PaiProgram program);

    PaiProgram const& program() const { return m_program; }
    ModProfilerStats const& stats() const { return m_stats; }
    bool isFaulted() const { return m_stats.faulted; }

    void setSettingValue(std::string const& key, std::string const& value);
    std::string getSettingValue(std::string const& key) const;
    std::map<std::string, std::string> const& allSettings() const { return m_settingValues; }

    void loadPersistMap(std::map<std::string, std::string> const& map);
    std::map<std::string, std::string> const& persistMap() const { return m_persist; }
    bool persistDirty() const { return m_persistDirty; }
    void clearPersistDirty() { m_persistDirty = false; }

    void resetAttemptMilestones();
    void dispatchEvent(KernelEventPayload const& evt, IKernelHost& host);
    void tick(float dt, IKernelHost& host);
    void clearFault();
    // Faults the VM from outside (e.g. the kernel caught an exception in a host call).
    void forceFault(std::string const& reason, IKernelHost& host);
    double uptime() const { return m_uptimeSec; }
    bool isRunning() const { return m_running; }

private:
    struct Fiber {
        uint32_t pc = 0;
        float waitRemaining = 0.f;
        std::vector<PaiValue> stack;
        bool finished = false;
        std::string evtText;
        double evtNum = 0.0;
    };

    PaiProgram m_program;
    double m_uptimeSec = 0.0;
    float m_lastDt = 0.f;
    uint32_t m_rngState = 0x12345678u;
    std::vector<Fiber> m_fibers;
    std::vector<Fiber> m_pendingFibers; // spawned while running; merged safely afterwards
    bool m_running = false;
    std::string m_stepFault;            // set inside stepFiber, applied by runFibers
    std::vector<bool> m_milestoneTriggered;
    std::vector<float> m_intervalAccum;
    std::vector<bool> m_timeoutFired;
    std::vector<int16_t> m_internalFn;  // strPool index -> internal function id (-2 = unresolved)
    std::map<std::string, PaiValue> m_vars;
    std::map<std::string, std::vector<PaiValue>> m_lists;
    std::map<std::string, double> m_cooldownLastSec;
    std::map<std::string, std::string> m_settingValues;
    std::map<std::string, std::string> m_persist;
    size_t m_persistBytes = 0;
    bool m_persistDirty = false;
    uint16_t m_lastSrcIdx = 0xFFFF;
    ModProfilerStats m_stats;
    IKernelHost const* m_sensorHost = nullptr;
    KernelSensorSnapshot m_sensorSnapshot;
    bool m_sensorSnapshotValid = false;

    void spawnFiber(uint32_t entryPc, KernelEventPayload const* evt = nullptr);
    void runFibers(IKernelHost& host);
    bool stepFiber(Fiber& f, IKernelHost& host, uint32_t& opsBudget);
    KernelSensorSnapshot const& sensorSnapshot(IKernelHost& host);
    void fault(std::string const& blockId, std::string const& reason, IKernelHost& host);
    PaiValue pop(Fiber& f);
    void push(Fiber& f, PaiValue v);
    double nextRandom01();
    std::string blockIdForPc(uint32_t pc) const;
    bool callGeneric(Fiber& f, int32_t kindIdx, IKernelHost& host);
    bool evalInternal(int fnId, std::vector<PaiValue>& args, Fiber& f, PaiValue& out);
    std::vector<PaiValue>* listFor(std::string const& name, bool create);
};

} // namespace paimon::mods
