#pragma once

#include "PaiBlockCatalog.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace paimon::mods {

// Zero-dependency JSON value used by the portable PKernel core and .pmod format.
struct PaiJson {
    using Array = std::vector<PaiJson>;
    using Object = std::map<std::string, PaiJson>;
    using Storage = std::variant<std::nullptr_t, bool, double, std::string, Array, Object>;

    Storage data = nullptr;

    PaiJson() = default;
    PaiJson(std::nullptr_t) : data(nullptr) {}
    PaiJson(bool v) : data(v) {}
    PaiJson(int v) : data(static_cast<double>(v)) {}
    PaiJson(int64_t v) : data(static_cast<double>(v)) {}
    PaiJson(double v) : data(v) {}
    PaiJson(char const* v) : data(std::string(v ? v : "")) {}
    PaiJson(std::string v) : data(std::move(v)) {}
    PaiJson(Array v) : data(std::move(v)) {}
    PaiJson(Object v) : data(std::move(v)) {}

    bool isNull() const { return std::holds_alternative<std::nullptr_t>(data); }
    bool isBool() const { return std::holds_alternative<bool>(data); }
    bool isNumber() const { return std::holds_alternative<double>(data); }
    bool isString() const { return std::holds_alternative<std::string>(data); }
    bool isArray() const { return std::holds_alternative<Array>(data); }
    bool isObject() const { return std::holds_alternative<Object>(data); }

    bool asBool(bool fallback = false) const;
    double asNumber(double fallback = 0.0) const;
    int64_t asInt(int64_t fallback = 0) const;
    std::string asString(std::string const& fallback = {}) const;
    Array const* asArray() const { return std::get_if<Array>(&data); }
    Object const* asObject() const { return std::get_if<Object>(&data); }
    PaiJson const* get(std::string const& key) const;

    static std::optional<PaiJson> parse(std::string_view input, std::string* errorOut = nullptr);
    std::string dump(bool pretty = false, int indent = 0) const;
};

// A mod setting is a "control block": the creator decides its range and whether the
// end user may change it (userEditable=false keeps it locked to defaultValue).
struct ModSettingDef {
    std::string key;
    std::string label;
    std::string type = "number"; // "number" | "slider" | "bool" | "text" | "color" | "choice"
    std::string defaultValue = "0";
    double minVal = 0.0;
    double maxVal = 100.0;
    double step = 0.0;            // 0 = free
    std::string description = {};
    std::vector<std::string> options = {}; // "choice" values
    bool userEditable = true;
    float x = 0.f;                // editor canvas position
    float y = 0.f;
};

// Clamps/normalizes a raw value for a setting definition. Locked settings always
// resolve to their default value.
std::string normalizeSettingValue(ModSettingDef const& def, std::string const& raw);

struct ExprNode {
    bool isBlock = false;
    std::string literal;       // Used when !isBlock (stringified literal)
    ValueKind literalKind = ValueKind::Text;
    std::string blockKind;     // Used when isBlock (e.g. "sensor.percent", "logic.compare")
    std::map<std::string, ExprNode> args;
    float x = 0.f;             // editor canvas position of a reporter node (0,0 = auto)
    float y = 0.f;

    static ExprNode makeLiteral(std::string val, ValueKind kind = ValueKind::Text) {
        ExprNode n;
        n.isBlock = false;
        n.literal = std::move(val);
        n.literalKind = kind;
        return n;
    }

    static ExprNode makeCall(std::string kind, std::map<std::string, ExprNode> callArgs = {}) {
        ExprNode n;
        n.isBlock = true;
        n.blockKind = std::move(kind);
        n.args = std::move(callArgs);
        return n;
    }
};

struct BlockNode {
    std::string id;
    std::string kind;
    std::map<std::string, ExprNode> inputs;
    std::vector<BlockNode> body;
    std::vector<BlockNode> elseBody;
    float x = 0.f;
    float y = 0.f;
};

struct PmodManifest {
    std::string id;              // e.g. "flozwer.dramatic-fail-fx"
    std::string name;
    std::string version = "1.0.0";
    std::string author;
    int accountId = 0;
    std::string tagline;
    std::string description;
    std::string category = "visual"; // hud | visual | audio | qol | menu | sandbox | fun | pack
    std::vector<std::string> tags;
    bool allowRemix = true;
    std::string remixOfId;
    std::string remixOfAuthor;
    int minKernelApi = 1;
};

struct PmodNote {
    std::string id;
    std::string text;
    std::string color = "#FFE27A";
    float x = 0.f;
    float y = 0.f;
};

// Editor-only data. Never compiled: loose (disconnected) blocks, sticky notes,
// per-script group colors and the last camera position of PaiForge.
struct PmodWorkspace {
    std::vector<std::vector<BlockNode>> looseChains;
    std::vector<ExprNode> looseExprs;
    std::map<std::string, std::string> groupColors; // hat block id -> "#RRGGBB"
    std::vector<PmodNote> notes;
    std::vector<std::string> collapsed;              // block ids shown folded
    float viewX = 0.f;
    float viewY = 0.f;
    float zoom = 1.f;
};

struct PmodDocument {
    std::string format = "paimon-mod-v1";
    PmodManifest manifest;
    std::vector<ModSettingDef> settings;
    std::vector<BlockNode> scripts; // Top-level Hat blocks
    std::map<std::string, std::string> assets; // Optional small base64 assets
    PmodWorkspace workspace;
};

struct PmodParseResult {
    bool ok = false;
    std::string error;
    int errorLine = 0;
    int errorColumn = 0;
    PmodDocument doc;
};

struct AstLimits {
    static constexpr size_t kMaxSourceBytes = 2560 * 1024;
    static constexpr size_t kMaxBlocks = 512;
    static constexpr size_t kMaxBlockDepth = 16;
    static constexpr size_t kMaxExprDepth = 12;
    static constexpr size_t kMaxSettings = 32;
    static constexpr size_t kMaxAssets = 16;
    static constexpr size_t kMaxTotalAssetBytes = 2 * 1024 * 1024;
    static constexpr size_t kMaxLooseBlocks = 256;
    static constexpr size_t kMaxNotes = 64;
    static constexpr size_t kMaxNoteChars = 400;
};

PmodParseResult parsePmodJson(std::string_view jsonText);
std::string serializePmodJson(PmodDocument const& doc, bool pretty = true);
bool validateAstLimits(PmodDocument const& doc, std::string* errorOut = nullptr);
std::string computeAstFingerprint(PmodDocument const& doc);
std::string sanitizeModId(std::string_view raw);
std::string generateBlockId();

// PaiLang: readable text form of a mod. formatPaiLang() and parsePaiLang() round-trip
// scripts, settings and manifest metadata. `base` (optional) supplies the fields the
// code does not carry (assets, workspace, ids) so blocks keep their canvas positions.
std::string formatPaiLang(PmodDocument const& doc, bool spanish = true);
PmodParseResult parsePaiLang(std::string_view source, PmodDocument const* base = nullptr, bool spanish = true);

} // namespace paimon::mods
