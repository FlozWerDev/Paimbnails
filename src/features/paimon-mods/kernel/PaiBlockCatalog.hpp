#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace paimon::mods {

enum class BlockCategory : uint8_t {
    Event = 0,
    Scene,
    Sensor,
    UI,
    Visual,
    Audio,
    Control,
    Logic,
    Data,
    Gameplay,
    Paimbnails,
    Math,
    Text,
    Color,
};

enum class BlockShape : uint8_t {
    Hat = 0,       // Event entrypoint
    Command,       // Imperative statement
    CBlock,        // Control block with nested body (and optional else)
    Reporter,      // Value expression (Number / Text / Color)
    Boolean,       // Boolean expression
};

enum class ValueKind : uint8_t {
    Any = 0,
    Number,
    Text,
    Bool,
    Color,
    Choice,
};

enum CapabilityFlag : uint32_t {
    CAP_NONE             = 0,
    CAP_UI_OVERLAY       = 1u << 0,
    CAP_UI_MENU_BUTTON   = 1u << 1,
    CAP_VISUAL_FX        = 1u << 2,
    CAP_AUDIO_PLAY       = 1u << 3,
    CAP_GAMEPLAY_READ    = 1u << 4,
    CAP_STORAGE_LOCAL    = 1u << 5,
    CAP_PAIMON_ECOSYSTEM = 1u << 6,
    CAP_GAMEPLAY_SANDBOX = 1u << 7,  // Automatically enforces Safe Mode in PlayLayer
    CAP_AUDIO_MIX        = 1u << 8,  // Reversible audio mix overrides
    CAP_INPUT_HOTKEY     = 1u << 9,  // Safe non-gameplay hotkeys
    CAP_SCENE_ASSETS     = 1u << 10, // Spawn/animate GD, Geode, or custom PNG assets & modify vanilla nodes
    CAP_MOD_BRIDGE       = 1u << 11, // Shared variables / global signals between Paimon Mods
};

enum KernelEventBit : uint64_t {
    EVT_NONE              = 0,
    EVT_MOD_LOADED        = 1ull << 0,
    EVT_MENU_OPENED       = 1ull << 1,
    EVT_PLAY_STARTED      = 1ull << 2,
    EVT_PLAY_FRAME        = 1ull << 3,
    EVT_PLAYER_DIED       = 1ull << 4,
    EVT_LEVEL_COMPLETED   = 1ull << 5,
    EVT_PERCENT_REACHED   = 1ull << 6,
    EVT_PAUSE_OPENED      = 1ull << 7,
    EVT_LEVEL_INFO_OPENED = 1ull << 8,
    EVT_PROFILE_OPENED    = 1ull << 9,
    EVT_BUTTON_CLICKED    = 1ull << 10,
    EVT_KEY_PRESSED       = 1ull << 11,
    EVT_BEAT_PULSE        = 1ull << 12,
    EVT_SETTING_CHANGED   = 1ull << 13,
    EVT_INTERVAL          = 1ull << 14,
    EVT_PLAYER_JUMP       = 1ull << 15,
    EVT_MODE_CHANGED      = 1ull << 16,
    EVT_NEW_BEST          = 1ull << 17,
    EVT_LEVEL_EXIT        = 1ull << 18,
    EVT_GARAGE_OPENED     = 1ull << 19,
    EVT_CREATOR_OPENED    = 1ull << 20,
    EVT_SEARCH_OPENED     = 1ull << 21,
    EVT_EDITOR_OPENED     = 1ull << 22,
    EVT_CUSTOM_SIGNAL     = 1ull << 23,
    EVT_SCENE_CHANGED     = 1ull << 24,
    EVT_GLOBAL_FRAME      = 1ull << 25,
    EVT_TIMEOUT           = 1ull << 26,
    EVT_PRACTICE_TOGGLED  = 1ull << 27,
    EVT_ATTEMPT_STARTED   = 1ull << 28,
    EVT_THUMB_LOADED      = 1ull << 29,
    EVT_MUSIC_TRACK       = 1ull << 30,
    EVT_GLOBAL_SIGNAL     = 1ull << 31,
};

struct BlockParamSpec {
    std::string name;
    std::string labelEs;
    std::string labelEn;
    ValueKind kind = ValueKind::Any;
    std::string defaultValue;
    std::vector<std::string> choices;
};

struct BlockDef {
    std::string kind;
    BlockCategory category = BlockCategory::Control;
    BlockShape shape = BlockShape::Command;
    std::string labelEs;
    std::string labelEn;
    std::string descEs;
    std::string descEn;
    uint32_t capabilities = CAP_NONE;
    uint64_t eventBit = EVT_NONE;
    bool hasElseBody = false;
    std::vector<BlockParamSpec> params;
};

struct CategoryColor {
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
};

std::vector<BlockDef> const& getBlockCatalog();
// Categories in the order PaiForge shows them.
std::vector<BlockCategory> const& paletteCategories();
inline bool isExpressionShape(BlockShape s) { return s == BlockShape::Reporter || s == BlockShape::Boolean; }
// Name of the hat parameter used to filter events by text (button id, key, signal...), or "".
std::string_view hatTextFilterParam(std::string_view hatKind);
// Name of the hat parameter used as numeric filter (percent, seconds), or "".
std::string_view hatNumberFilterParam(std::string_view hatKind);
BlockDef const* findBlockDef(std::string_view kind);
std::vector<BlockDef const*> getBlocksByCategory(BlockCategory cat);
std::string_view categoryName(BlockCategory cat, bool spanish);
CategoryColor categoryColor(BlockCategory cat);
std::vector<std::string> capabilityNames(uint32_t caps);
bool capabilitiesRequireSafeMode(uint32_t caps);
uint64_t eventBitForKind(std::string_view kind);

} // namespace paimon::mods
