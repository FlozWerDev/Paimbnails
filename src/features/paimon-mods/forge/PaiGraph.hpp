#pragma once

// Editor model for PaiForge: a free-form node graph that converts losslessly to and
// from PmodDocument. Engine independent (no cocos) so it can be unit tested.

#include "../kernel/PaiAst.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace paimon::mods::forge {

enum class NodeRole : uint8_t { Hat, Stmt, Expr, Setting, Note };

// Output ports of a node. Statement links form trees (one parent per statement);
// value links (Expr/Setting -> parameter) may fan out to many parameters.
enum class Slot : uint8_t { None, Next, Body, Else };

struct GNode {
    int uid = 0;
    NodeRole role = NodeRole::Stmt;
    std::string blockId;                        // block id / setting key / note id
    std::string kind;                           // catalog kind, "setting" or "note"
    std::map<std::string, ExprNode> literals;   // parameter -> literal value
    std::map<std::string, int> links;           // parameter -> source node uid
    int next = 0;
    int body = 0;
    int elseBody = 0;
    float x = 0.f;                              // top-left corner, world units (y up)
    float y = 0.f;
    bool collapsed = false;
    ModSettingDef setting;                      // role == Setting
    std::string text;                           // role == Note
    std::string color = "#FFE27A";              // role == Note
};

struct NodeSize {
    float w = 0.f;
    float h = 0.f;
};

struct Layout {
    static constexpr float kStmtW = 132.f;
    static constexpr float kExprW = 116.f;
    static constexpr float kSettingW = 124.f;
    static constexpr float kNoteW = 132.f;
    static constexpr float kHeader = 15.f;
    static constexpr float kHatHeader = 18.f;
    static constexpr float kRow = 11.f;
    static constexpr float kPad = 4.f;
};

// Visible rows of a node, in order. Each row may carry an input port (left) or an
// output port (right, for CBlock "do" / "else").
struct RowInfo {
    enum class Kind : uint8_t { Param, Body, Else, SettingInfo, NoteText };
    Kind kind = Kind::Param;
    std::string param;     // Param rows
};

class Graph {
public:
    std::vector<GNode> nodes;
    std::map<std::string, std::string> groupColors; // hat blockId -> "#RRGGBB"
    float viewX = 0.f;
    float viewY = 0.f;
    float zoom = 1.f;

    GNode* find(int uid);
    GNode const* find(int uid) const;
    int add(GNode n);
    void remove(int uid);
    int duplicate(int uid, float dx, float dy);

    struct Parent {
        int uid = 0;
        Slot slot = Slot::None;
    };
    Parent parentOf(int uid) const;
    int hatOf(int uid) const;        // statement/hat -> hat uid (0 = loose)
    int groupOf(int uid) const;      // any node -> hat uid that runs it (0 = none)
    bool subtreeContains(int root, int target) const;
    bool valueDependsOn(int src, int target) const;
    int chainTail(int uid) const;
    std::vector<int> consumersOf(int src) const;

    bool canHaveSlot(GNode const& n, Slot slot) const;
    bool connectStmt(int fromUid, Slot slot, int toUid, std::string* err = nullptr, bool spanish = true);
    void detachStmt(int uid);
    bool connectValue(int srcUid, int dstUid, std::string const& param, std::string* err = nullptr, bool spanish = true);
    void disconnectValue(int dstUid, std::string const& param);

    size_t blockCount() const;
    int nextUidPeek() const { return m_nextUid; }

private:
    int m_nextUid = 1;
};

std::vector<RowInfo> nodeRows(GNode const& n);
NodeSize nodeSize(GNode const& n);
std::string nodeTitle(GNode const& n, bool spanish);

Graph graphFromDoc(PmodDocument const& doc);
// Writes scripts, settings and workspace of `base` from the graph (manifest/assets kept).
PmodDocument docFromGraph(Graph const& g, PmodDocument const& base);
// Places nodes. onlyUnplaced: keep nodes that already have a position.
void autoLayout(Graph& g, bool onlyUnplaced);

// Human readable problems that do not stop compiling (loose blocks, empty events...).
std::vector<std::string> graphWarnings(Graph const& g, bool spanish);

// Default color for the i-th connected group (pink, cyan, lime...).
std::string defaultGroupColor(size_t index);
std::vector<std::string> const& groupPalette();

} // namespace paimon::mods::forge
