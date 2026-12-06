#pragma once

#include "PaiAst.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace paimon::mods {

enum class OpCode : uint8_t {
    Nop = 0,
    PushNil,
    PushBool,
    PushNum,
    PushStr,
    Pop,
    Dup,

    // Logic & Math & Text
    CmpEq,
    CmpNeq,
    CmpGt,
    CmpGe,
    CmpLt,
    CmpLe,
    LogicAnd,
    LogicOr,
    LogicNot,
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    MathMin,
    MathMax,
    MathPow,
    MathSin,
    MathCos,
    MathAbs,
    MathRound,
    MathFloor,
    MathSqrt,
    MathLerp,
    MathDistance,
    MathSinDeg,
    MathCosDeg,
    MathRemap,
    Clamp,
    Random,
    Concat,
    TextContains,
    TextUpper,
    TextLower,
    TextLength,
    TextReplace,
    TextFormatTime,
    TextSplitGet,
    TextPadZero,

    // Control flow & Signals & Cooldowns
    Jump,
    JumpIfFalse,
    WaitSeconds,
    YieldFrame,
    ForCheck,   // operand = var name; peeks [to, step, guard], pushes continue?
    ForStep,    // operand = var name; var += step (peeked)
    BroadcastSignal,
    CooldownReady,

    // Variables / Lists / Settings / Storage
    LoadVar,
    StoreVar,
    IncVar,
    ToggleVar,
    ListPush,
    ListGet,
    ListLen,
    ListContains,
    ListRemoveAt,
    ListClear,
    LoadSetting,
    LoadPersist,
    StorePersist,

    // Sensors
    SensorPercent,
    SensorBestPercent,
    SensorIsNewBest,
    SensorAttempts,
    SensorDeathsSession,
    SensorIsPractice,
    SensorGamemode,
    SensorIsMini,
    SensorIsDual,
    SensorIsUpsideDown,
    SensorLevelName,
    SensorLevelId,
    SensorLevelStars,
    SensorIsDemon,
    SensorIsPlatformer,
    SensorPlayerX,
    SensorPlayerY,
    SensorPlayerVelY,
    SensorMouseX,
    SensorMouseY,
    SensorWinWidth,
    SensorWinHeight,
    SensorNodeExists,
    SensorAssetX,
    SensorAssetY,
    SensorFps,
    SensorTime,
    SensorScreen,
    SensorBeatEnergy,
    SensorUsername,
    SensorIsEditor,
    SensorTotalModsActive,

    // Scene & Asset Syscalls
    CallAssetSpawn,      // id, sprite, layer, x, y, scale, rot, opacity, color, z, group, as_button
    CallAssetMove,       // target, x, y, duration
    CallAssetMoveBy,     // target, dx, dy, duration
    CallAssetScale,      // target, scale, duration
    CallAssetRotate,     // target, angle, duration
    CallAssetTint,       // target, color, opacity
    CallAssetVisible,    // target, visible
    CallAssetSetButton,  // id, as_button
    CallAssetSetZ,       // target, z_order
    CallAssetSetSprite,  // id, sprite
    CallAssetLabel,      // id, text, layer, x, y, scale, color, font
    CallAssetAnimate,    // target, anim, speed
    CallAssetRemove,     // target
    CallSceneModifyNode, // node_id, dx, dy, scale, opacity, visible, color
    CallSceneRestoreNode,// node_id
    CallSceneGotoLayer,  // layer

    // Host Calls (UI, FX, Audio, Sandbox, Paimbnails)
    CallNotify,
    CallBanner,
    CallHudText,
    CallHudBar,
    CallHudAnimate,
    CallHudRemove,
    CallClearHuds,
    CallFloatingText,
    CallProgressToast,
    CallMenuButton,
    CallHudOpacity,
    CallAlert,
    CallScreenTint,
    CallFlash,
    CallCameraShake,
    CallCameraZoom,
    CallShaderFx,
    CallVignettePulse,
    CallChromaticBurst,
    CallParticles,
    CallConfettiAt,
    CallRainbowHud,
    CallClearFx,
    CallPlaySfx,
    CallMusicVolume,
    CallSfxVolume,
    CallMusicPitch,
    CallResetAudioMix,
    CallSetTimeScale,
    CallSetPlayerScale,
    CallSetGravityMult,
    CallSetPlayerTint,
    CallSetPlayerOpacity,
    CallResetSandbox,
    CallPetReact,
    CallPetSay,
    CallCopyClipboard,
    CallOpenHubTab,
    CallLog,

    // Catalog-driven call: operand = strPool index of the block kind. Pops one value
    // per catalog parameter; reporters/booleans push their result.
    CallGeneric,

    Halt,
};

struct Instruction {
    OpCode op = OpCode::Nop;
    int32_t operand = 0;
    uint16_t sourceBlockIdx = 0;
};

struct CompiledHandler {
    uint64_t eventBit = EVT_NONE;
    std::string eventKind;
    std::string filterText;    // button_id, key, signal, mode, screen or setting key ("" / any = all)
    double filterNumber = 0.0; // percent or interval seconds
    uint32_t entryPc = 0;
    std::string hatBlockId;
};

struct PaiProgram {
    PmodManifest manifest;
    std::vector<ModSettingDef> settings;
    std::vector<Instruction> code;
    std::vector<double> numPool;
    std::vector<std::string> strPool;
    std::vector<std::string> sourceBlockIds;
    std::vector<CompiledHandler> handlers;
    uint32_t capabilities = CAP_NONE;
    uint64_t subscribedEvents = EVT_NONE;
    bool isFairPlay = true;
    bool requiresSafeMode = false;
    std::string astFingerprint;
};

struct CompileResult {
    bool ok = false;
    std::string error;
    std::string errorBlockId;
    PaiProgram program;
};

CompileResult compilePmod(PmodDocument const& doc);

} // namespace paimon::mods
