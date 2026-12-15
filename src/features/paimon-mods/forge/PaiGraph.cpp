#include "PaiGraph.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>

namespace paimon::mods::forge {

namespace {

constexpr float kExprGap = 26.f;
constexpr float kChainGap = 16.f;

bool unplaced(GNode const& n) { return n.x == 0.f && n.y == 0.f; }

std::string fmtCount(int n, char const* one, char const* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

int& slotRef(GNode& n, Slot s) {
    static int dummy = 0;
    switch (s) {
        case Slot::Next: return n.next;
        case Slot::Body: return n.body;
        case Slot::Else: return n.elseBody;
        default: dummy = 0; return dummy;
    }
}

std::string exprKey(ExprNode const& e) {
    if (!e.isBlock) return "L" + std::to_string(static_cast<int>(e.literalKind)) + ":" + e.literal;
    std::string k = e.blockKind + "(";
    for (auto const& [name, v] : e.args) k += name + "=" + exprKey(v) + ";";
    k += ")";
    return k;
}

} // namespace

std::vector<std::string> const& groupPalette() {
    static std::vector<std::string> const p = {
        "#FF6FB5", "#4FD8FF", "#8CF26B", "#FFA64D", "#B78CFF",
        "#FFE15C", "#FF6B6B", "#4FF0C0", "#6B8CFF", "#F06BFF",
    };
    return p;
}

std::string defaultGroupColor(size_t index) {
    auto const& p = groupPalette();
    return p[index % p.size()];
}

// ───────────────────────────── Graph basics ─────────────────────────────

GNode* Graph::find(int uid) {
    if (uid <= 0) return nullptr;
    for (auto& n : nodes) if (n.uid == uid) return &n;
    return nullptr;
}

GNode const* Graph::find(int uid) const {
    if (uid <= 0) return nullptr;
    for (auto const& n : nodes) if (n.uid == uid) return &n;
    return nullptr;
}

int Graph::add(GNode n) {
    n.uid = m_nextUid++;
    if ((n.role == NodeRole::Hat || n.role == NodeRole::Stmt) && n.blockId.empty()) n.blockId = generateBlockId();
    if (n.role == NodeRole::Note && n.blockId.empty()) n.blockId = "note_" + std::to_string(n.uid);
    nodes.push_back(std::move(n));
    return nodes.back().uid;
}

Graph::Parent Graph::parentOf(int uid) const {
    if (uid <= 0) return {};
    for (auto const& n : nodes) {
        if (n.next == uid) return {n.uid, Slot::Next};
        if (n.body == uid) return {n.uid, Slot::Body};
        if (n.elseBody == uid) return {n.uid, Slot::Else};
    }
    return {};
}

int Graph::hatOf(int uid) const {
    int cur = uid;
    for (int guard = 0; guard < 4096 && cur; ++guard) {
        auto const* n = find(cur);
        if (!n) return 0;
        if (n->role == NodeRole::Hat) return n->uid;
        if (n->role != NodeRole::Stmt) return 0;
        cur = parentOf(cur).uid;
    }
    return 0;
}

std::vector<int> Graph::consumersOf(int src) const {
    std::vector<int> out;
    for (auto const& n : nodes) {
        for (auto const& [_, s] : n.links) {
            if (s == src) { out.push_back(n.uid); break; }
        }
    }
    return out;
}

int Graph::groupOf(int uid) const {
    auto const* n = find(uid);
    if (!n) return 0;
    if (n->role == NodeRole::Hat || n->role == NodeRole::Stmt) return hatOf(uid);
    if (n->role != NodeRole::Expr) return 0;
    std::set<int> seen;
    std::vector<int> stack{uid};
    while (!stack.empty() && seen.size() < 2048) {
        int cur = stack.back();
        stack.pop_back();
        if (!seen.insert(cur).second) continue;
        for (int c : consumersOf(cur)) {
            auto const* cn = find(c);
            if (!cn) continue;
            if (cn->role == NodeRole::Expr) stack.push_back(c);
            else if (int h = hatOf(c)) return h;
        }
    }
    return 0;
}

bool Graph::subtreeContains(int root, int target) const {
    std::vector<int> stack{root};
    std::set<int> seen;
    while (!stack.empty()) {
        int cur = stack.back();
        stack.pop_back();
        if (!cur || !seen.insert(cur).second) continue;
        if (cur == target) return true;
        if (auto const* n = find(cur)) {
            stack.push_back(n->next);
            stack.push_back(n->body);
            stack.push_back(n->elseBody);
        }
    }
    return false;
}

bool Graph::valueDependsOn(int src, int target) const {
    std::vector<int> stack{src};
    std::set<int> seen;
    while (!stack.empty()) {
        int cur = stack.back();
        stack.pop_back();
        if (!cur || !seen.insert(cur).second) continue;
        if (cur == target) return true;
        if (auto const* n = find(cur)) {
            for (auto const& [_, s] : n->links) stack.push_back(s);
        }
    }
    return false;
}

int Graph::chainTail(int uid) const {
    int cur = uid;
    for (int guard = 0; guard < 4096; ++guard) {
        auto const* n = find(cur);
        if (!n || !n->next) return cur;
        cur = n->next;
    }
    return cur;
}

bool Graph::canHaveSlot(GNode const& n, Slot slot) const {
    if (slot == Slot::Next) return n.role == NodeRole::Hat || n.role == NodeRole::Stmt;
    if (n.role != NodeRole::Stmt) return false;
    auto const* def = findBlockDef(n.kind);
    if (!def || def->shape != BlockShape::CBlock) return false;
    return slot == Slot::Body || (slot == Slot::Else && def->hasElseBody);
}

void Graph::detachStmt(int uid) {
    auto p = parentOf(uid);
    if (auto* pn = find(p.uid)) slotRef(*pn, p.slot) = 0;
}

bool Graph::connectStmt(int fromUid, Slot slot, int toUid, std::string* err, bool es) {
    auto* from = find(fromUid);
    auto* to = find(toUid);
    if (!from || !to || fromUid == toUid) { if (err) *err = es ? "Conexion invalida" : "Invalid connection"; return false; }
    if (to->role != NodeRole::Stmt) { if (err) *err = es ? "Solo se pueden unir bloques de accion" : "Only action blocks can be connected"; return false; }
    if (!canHaveSlot(*from, slot)) { if (err) *err = es ? "Ese bloque no tiene esa salida" : "That block does not have that output"; return false; }
    if (subtreeContains(toUid, fromUid)) { if (err) *err = es ? "Eso crearia un bucle infinito de bloques" : "That would create an infinite block loop"; return false; }
    detachStmt(toUid);
    from = find(fromUid);
    int existing = slotRef(*from, slot);
    if (existing == toUid) return true;
    slotRef(*from, slot) = toUid;
    if (existing) {
        int tail = chainTail(toUid);
        if (auto* tn = find(tail); tn && tn->next == 0 && tail != existing && !subtreeContains(existing, tail)) {
            tn->next = existing; // Scratch-style insert: the old chain continues after the new one
        }
    }
    return true;
}

bool Graph::connectValue(int srcUid, int dstUid, std::string const& param, std::string* err, bool es) {
    auto* src = find(srcUid);
    auto* dst = find(dstUid);
    if (!src || !dst || srcUid == dstUid) { if (err) *err = es ? "Conexion invalida" : "Invalid connection"; return false; }
    if (src->role != NodeRole::Expr && src->role != NodeRole::Setting) {
        if (err) *err = es ? "Solo un valor (sensor, logica, ajuste...) puede ir a un parametro"
                            : "Only a value (sensor, logic, setting...) can connect to a parameter";
        return false;
    }
    if (dst->role != NodeRole::Hat && dst->role != NodeRole::Stmt && dst->role != NodeRole::Expr) {
        if (err) *err = es ? "Ese bloque no tiene parametros" : "That block has no parameters";
        return false;
    }
    auto const* def = findBlockDef(dst->kind);
    bool known = false;
    if (def) for (auto const& p : def->params) known = known || p.name == param;
    if (!known) { if (err) *err = es ? "Parametro desconocido" : "Unknown parameter"; return false; }
    if (dst->role == NodeRole::Hat) {
        if (err) *err = es ? "Los parametros de un evento deben ser fijos" : "Event parameters must be constant";
        return false;
    }
    if (valueDependsOn(srcUid, dstUid)) { if (err) *err = es ? "Eso crearia un ciclo de valores" : "That would create a value cycle"; return false; }
    dst->links[param] = srcUid;
    return true;
}

void Graph::disconnectValue(int dstUid, std::string const& param) {
    if (auto* dst = find(dstUid)) dst->links.erase(param);
}

void Graph::remove(int uid) {
    auto* n = find(uid);
    if (!n) return;
    int nextOfRemoved = n->next;
    if (n->role == NodeRole::Stmt) {
        auto p = parentOf(uid);
        if (auto* pn = find(p.uid)) slotRef(*pn, p.slot) = nextOfRemoved; // splice the chain
    }
    for (auto& other : nodes) {
        for (auto it = other.links.begin(); it != other.links.end();) {
            if (it->second == uid) it = other.links.erase(it);
            else ++it;
        }
    }
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [&](GNode const& g) { return g.uid == uid; }), nodes.end());
}

int Graph::duplicate(int uid, float dx, float dy) {
    auto const* src = find(uid);
    if (!src) return 0;
    GNode copy = *src;
    copy.next = copy.body = copy.elseBody = 0;
    copy.x += dx;
    copy.y += dy;
    copy.blockId.clear();
    if (copy.role == NodeRole::Setting) {
        std::string base = copy.setting.key;
        int n = 2;
        auto exists = [&](std::string const& k) {
            for (auto const& o : nodes) if (o.role == NodeRole::Setting && o.setting.key == k) return true;
            return false;
        };
        while (exists(base + "_" + std::to_string(n))) ++n;
        copy.setting.key = base + "_" + std::to_string(n);
        copy.blockId = copy.setting.key;
    }
    if (copy.role == NodeRole::Note) copy.blockId.clear();
    return add(std::move(copy));
}

size_t Graph::blockCount() const {
    size_t c = 0;
    for (auto const& n : nodes) {
        if (n.role == NodeRole::Hat || n.role == NodeRole::Stmt || n.role == NodeRole::Expr) ++c;
    }
    return c;
}

// ─────────────────────────────── Geometry ───────────────────────────────

std::vector<RowInfo> nodeRows(GNode const& n) {
    std::vector<RowInfo> rows;
    if (n.role == NodeRole::Setting) {
        rows.push_back({RowInfo::Kind::SettingInfo, "type"});
        rows.push_back({RowInfo::Kind::SettingInfo, "value"});
        return rows;
    }
    if (n.role == NodeRole::Note) {
        size_t lines = 1;
        size_t col = 0;
        for (char c : n.text) {
            if (c == '\n' || ++col > 26) { ++lines; col = 0; }
        }
        lines = std::clamp<size_t>(lines, 1, 14);
        for (size_t i = 0; i < lines; ++i) rows.push_back({RowInfo::Kind::NoteText, ""});
        return rows;
    }
    auto const* def = findBlockDef(n.kind);
    if (!def) return rows;
    for (auto const& p : def->params) {
        if (n.collapsed && !n.links.count(p.name)) continue;
        rows.push_back({RowInfo::Kind::Param, p.name});
    }
    if (n.role == NodeRole::Stmt && def->shape == BlockShape::CBlock) {
        rows.push_back({RowInfo::Kind::Body, ""});
        if (def->hasElseBody) rows.push_back({RowInfo::Kind::Else, ""});
    }
    return rows;
}

NodeSize nodeSize(GNode const& n) {
    float w = Layout::kStmtW;
    if (n.role == NodeRole::Expr) w = Layout::kExprW;
    else if (n.role == NodeRole::Setting) w = Layout::kSettingW;
    else if (n.role == NodeRole::Note) w = Layout::kNoteW;
    float header = n.role == NodeRole::Hat ? Layout::kHatHeader : Layout::kHeader;
    auto rows = nodeRows(n);
    float h = header + static_cast<float>(rows.size()) * Layout::kRow + Layout::kPad;
    return {w, std::max(h, header + Layout::kPad)};
}

std::string nodeTitle(GNode const& n, bool es) {
    if (n.role == NodeRole::Setting) {
        return (es ? "Ajuste: " : "Setting: ") + (n.setting.label.empty() ? n.setting.key : n.setting.label);
    }
    if (n.role == NodeRole::Note) return es ? "Nota" : "Note";
    auto const* def = findBlockDef(n.kind);
    if (!def) return n.kind;
    return es ? def->labelEs : def->labelEn;
}

// ───────────────────────────── Doc -> Graph ─────────────────────────────

namespace {

struct Importer {
    Graph& g;
    std::map<std::string, int> settingByKey;
    std::map<std::string, int> dedupe;
    std::set<std::string> collapsed;

    int importValue(ExprNode const& e, int depth) {
        if (!e.isBlock || depth > static_cast<int>(AstLimits::kMaxExprDepth)) return 0;
        if (e.blockKind == "data.get_setting") {
            auto it = e.args.find("key");
            if (it != e.args.end() && !it->second.isBlock) {
                if (auto s = settingByKey.find(it->second.literal); s != settingByKey.end()) return s->second;
            }
        }
        std::string key;
        if (e.x != 0.f || e.y != 0.f) {
            char pos[48];
            std::snprintf(pos, sizeof(pos), "@%.0f,%.0f", e.x, e.y);
            key = exprKey(e) + pos;
            if (auto it = dedupe.find(key); it != dedupe.end()) return it->second;
        }
        GNode n;
        n.role = NodeRole::Expr;
        n.kind = e.blockKind;
        n.x = e.x;
        n.y = e.y;
        for (auto const& [name, arg] : e.args) {
            if (arg.isBlock) {
                if (int src = importValue(arg, depth + 1)) n.links[name] = src;
            } else {
                n.literals[name] = arg;
            }
        }
        int uid = g.add(std::move(n));
        if (!key.empty()) dedupe[key] = uid;
        return uid;
    }

    void fillInputs(GNode& n, std::map<std::string, ExprNode> const& inputs) {
        for (auto const& [name, v] : inputs) {
            if (v.isBlock) {
                if (int src = importValue(v, 0)) n.links[name] = src;
            } else {
                n.literals[name] = v;
            }
        }
    }

    int importStmt(BlockNode const& b) {
        GNode n;
        n.role = NodeRole::Stmt;
        n.kind = b.kind;
        n.blockId = b.id;
        n.x = b.x;
        n.y = b.y;
        n.collapsed = collapsed.count(b.id) > 0;
        fillInputs(n, b.inputs);
        int uid = g.add(std::move(n));
        int body = importChain(b.body);
        int elseBody = importChain(b.elseBody);
        if (auto* self = g.find(uid)) {
            self->body = body;
            self->elseBody = elseBody;
        }
        return uid;
    }

    int importChain(std::vector<BlockNode> const& list) {
        int first = 0;
        int prev = 0;
        for (auto const& b : list) {
            int uid = importStmt(b);
            if (!first) first = uid;
            if (auto* p = g.find(prev)) p->next = uid;
            prev = uid;
        }
        return first;
    }
};

} // namespace

Graph graphFromDoc(PmodDocument const& doc) {
    Graph g;
    Importer im{g, {}, {}, {}};
    im.collapsed.insert(doc.workspace.collapsed.begin(), doc.workspace.collapsed.end());

    for (auto const& s : doc.settings) {
        GNode n;
        n.role = NodeRole::Setting;
        n.kind = "setting";
        n.setting = s;
        n.blockId = s.key;
        n.x = s.x;
        n.y = s.y;
        im.settingByKey[s.key] = g.add(std::move(n));
    }
    for (auto const& hat : doc.scripts) {
        GNode n;
        n.role = NodeRole::Hat;
        n.kind = hat.kind;
        n.blockId = hat.id;
        n.x = hat.x;
        n.y = hat.y;
        n.collapsed = im.collapsed.count(hat.id) > 0;
        im.fillInputs(n, hat.inputs);
        int uid = g.add(std::move(n));
        int first = im.importChain(hat.body);
        if (auto* self = g.find(uid)) self->next = first;
    }
    for (auto const& chain : doc.workspace.looseChains) im.importChain(chain);
    for (auto const& e : doc.workspace.looseExprs) im.importValue(e, 0);
    for (auto const& note : doc.workspace.notes) {
        GNode n;
        n.role = NodeRole::Note;
        n.kind = "note";
        n.blockId = note.id;
        n.text = note.text;
        n.color = note.color;
        n.x = note.x;
        n.y = note.y;
        g.add(std::move(n));
    }
    g.groupColors = doc.workspace.groupColors;
    g.viewX = doc.workspace.viewX;
    g.viewY = doc.workspace.viewY;
    g.zoom = doc.workspace.zoom;
    autoLayout(g, true);
    return g;
}

// ───────────────────────────── Graph -> Doc ─────────────────────────────

namespace {

struct Exporter {
    Graph const& g;
    std::set<int> visitingValues;
    std::set<int> exportedStmts;

    ExprNode exportValue(int uid, int depth) {
        auto const* n = g.find(uid);
        if (!n || depth > static_cast<int>(AstLimits::kMaxExprDepth) || visitingValues.count(uid)) {
            return ExprNode::makeLiteral("0", ValueKind::Number);
        }
        if (n->role == NodeRole::Setting) {
            ExprNode e = ExprNode::makeCall("data.get_setting", {{"key", ExprNode::makeLiteral(n->setting.key, ValueKind::Text)}});
            return e;
        }
        visitingValues.insert(uid);
        ExprNode e = ExprNode::makeCall(n->kind);
        e.x = n->x;
        e.y = n->y;
        for (auto const& [name, lit] : n->literals) e.args[name] = lit;
        for (auto const& [name, src] : n->links) e.args[name] = exportValue(src, depth + 1);
        visitingValues.erase(uid);
        return e;
    }

    void exportInputs(GNode const& n, std::map<std::string, ExprNode>& out) {
        for (auto const& [name, lit] : n.literals) out[name] = lit;
        for (auto const& [name, src] : n.links) {
            if (g.find(src)) out[name] = exportValue(src, 0);
        }
    }

    std::vector<BlockNode> exportChain(int uid, int depth) {
        std::vector<BlockNode> out;
        for (int guard = 0; uid && guard < 1024; ++guard) {
            auto const* n = g.find(uid);
            if (!n || n->role != NodeRole::Stmt || !exportedStmts.insert(uid).second) break;
            BlockNode b;
            b.id = n->blockId.empty() ? generateBlockId() : n->blockId;
            b.kind = n->kind;
            b.x = n->x;
            b.y = n->y;
            exportInputs(*n, b.inputs);
            if (depth < static_cast<int>(AstLimits::kMaxBlockDepth)) {
                b.body = exportChain(n->body, depth + 1);
                b.elseBody = exportChain(n->elseBody, depth + 1);
            }
            out.push_back(std::move(b));
            uid = n->next;
        }
        return out;
    }
};

} // namespace

PmodDocument docFromGraph(Graph const& g, PmodDocument const& base) {
    PmodDocument doc;
    doc.format = base.format;
    doc.manifest = base.manifest;
    doc.assets = base.assets;

    std::set<std::string> keys;
    for (auto const& n : g.nodes) {
        if (n.role != NodeRole::Setting) continue;
        ModSettingDef s = n.setting;
        if (s.key.empty()) s.key = "ajuste";
        std::string k = s.key;
        int suffix = 2;
        while (keys.count(k)) k = s.key + "_" + std::to_string(suffix++);
        s.key = k;
        keys.insert(k);
        if (s.label.empty()) s.label = s.key;
        s.x = n.x;
        s.y = n.y;
        if (doc.settings.size() < AstLimits::kMaxSettings) doc.settings.push_back(std::move(s));
    }

    Exporter ex{g, {}, {}};
    std::set<std::string> hatIds;
    for (auto const& n : g.nodes) {
        if (n.role != NodeRole::Hat) continue;
        BlockNode hat;
        hat.id = n.blockId.empty() ? generateBlockId() : n.blockId;
        hat.kind = n.kind;
        hat.x = n.x;
        hat.y = n.y;
        for (auto const& [name, lit] : n.literals) hat.inputs[name] = lit;
        hat.body = ex.exportChain(n.next, 1);
        hatIds.insert(hat.id);
        doc.scripts.push_back(std::move(hat));
    }

    // Loose (disconnected) statements and values live in the workspace.
    for (auto const& n : g.nodes) {
        if (n.role != NodeRole::Stmt || ex.exportedStmts.count(n.uid)) continue;
        if (g.parentOf(n.uid).uid) continue;
        auto chain = ex.exportChain(n.uid, 0);
        if (!chain.empty()) doc.workspace.looseChains.push_back(std::move(chain));
    }
    for (auto const& n : g.nodes) {
        if (n.role != NodeRole::Stmt || ex.exportedStmts.count(n.uid)) continue;
        // statements only reachable from a loose cycle-free remainder
        auto chain = ex.exportChain(n.uid, 0);
        if (!chain.empty()) doc.workspace.looseChains.push_back(std::move(chain));
    }
    for (auto const& n : g.nodes) {
        if (n.role != NodeRole::Expr || !g.consumersOf(n.uid).empty()) continue;
        doc.workspace.looseExprs.push_back(ex.exportValue(n.uid, 0));
    }
    for (auto const& n : g.nodes) {
        if (n.role != NodeRole::Note) continue;
        PmodNote note;
        note.id = n.blockId;
        note.text = n.text.substr(0, AstLimits::kMaxNoteChars);
        note.color = n.color;
        note.x = n.x;
        note.y = n.y;
        if (doc.workspace.notes.size() < AstLimits::kMaxNotes) doc.workspace.notes.push_back(std::move(note));
    }
    for (auto const& [id, color] : g.groupColors) {
        if (hatIds.count(id)) doc.workspace.groupColors[id] = color;
    }
    for (auto const& n : g.nodes) {
        if (n.collapsed && (n.role == NodeRole::Hat || n.role == NodeRole::Stmt)) doc.workspace.collapsed.push_back(n.blockId);
    }
    doc.workspace.viewX = g.viewX;
    doc.workspace.viewY = g.viewY;
    doc.workspace.zoom = g.zoom;
    return doc;
}

// ─────────────────────────────── Layout ────────────────────────────────

namespace {

struct Placer {
    Graph& g;
    bool onlyUnplaced;
    std::vector<std::array<float, 4>> rects;
    std::set<int> done;

    bool overlaps(float x, float y, float w, float h) const {
        for (auto const& r : rects) {
            if (x < r[0] + r[2] + 6.f && x + w + 6.f > r[0] && y > r[1] - r[3] - 6.f && y - h - 6.f < r[1]) return true;
        }
        return false;
    }

    void place(GNode& n, float x, float y) {
        if (!onlyUnplaced || unplaced(n)) {
            n.x = std::round(x);
            n.y = std::round(y);
        }
        auto sz = nodeSize(n);
        rects.push_back({n.x, n.y, sz.w, sz.h});
        done.insert(n.uid);
    }

    float rowY(GNode const& n, std::string const& param) const {
        float header = n.role == NodeRole::Hat ? Layout::kHatHeader : Layout::kHeader;
        auto rows = nodeRows(n);
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].kind == RowInfo::Kind::Param && rows[i].param == param) {
                return n.y - header - static_cast<float>(i) * Layout::kRow;
            }
        }
        return n.y - header;
    }

    int valueDepth(int uid, int depth = 0) const {
        auto const* n = g.find(uid);
        if (!n || n->role != NodeRole::Expr || depth > 16) return 0;
        int best = 0;
        for (auto const& [_, s] : n->links) best = std::max(best, valueDepth(s, depth + 1));
        return 1 + best;
    }

    int chainValueDepth(int uid) const {
        int best = 0;
        for (int guard = 0; uid && guard < 1024; ++guard) {
            auto const* n = g.find(uid);
            if (!n) break;
            for (auto const& [_, s] : n->links) best = std::max(best, valueDepth(s));
            uid = n->next;
        }
        return best;
    }

    void placeValues(GNode const& consumer) {
        for (auto const& [param, src] : consumer.links) {
            auto* v = g.find(src);
            if (!v || v->role != NodeRole::Expr || done.count(src)) continue;
            auto sz = nodeSize(*v);
            float x = consumer.x - sz.w - kExprGap;
            float y = rowY(consumer, param) + 4.f;
            for (int i = 0; i < 60 && overlaps(x, y, sz.w, sz.h); ++i) y -= 8.f;
            place(*v, x, y);
            placeValues(*v);
        }
    }

    // Returns {maxX, minY} of the laid out chain.
    std::pair<float, float> placeChain(int uid, float x, float y) {
        float maxX = x;
        float minY = y;
        for (int guard = 0; uid && guard < 1024; ++guard) {
            auto* n = g.find(uid);
            if (!n || done.count(uid)) break;
            place(*n, x, y);
            n = g.find(uid);
            placeValues(*n);
            n = g.find(uid);
            auto sz = nodeSize(*n);
            float bottom = n->y - sz.h;
            maxX = std::max(maxX, n->x + sz.w);
            float below = bottom;
            if (n->body || n->elseBody) {
                float bx = n->x + sz.w + 40.f + static_cast<float>(chainValueDepth(n->body)) * (Layout::kExprW + kExprGap);
                auto [mx1, my1] = placeChain(n->body, bx, n->y);
                maxX = std::max(maxX, mx1);
                below = std::min(below, my1);
                if (n->elseBody) {
                    float ex = n->x + sz.w + 40.f + static_cast<float>(chainValueDepth(n->elseBody)) * (Layout::kExprW + kExprGap);
                    auto [mx2, my2] = placeChain(n->elseBody, std::max(ex, bx), my1 - 24.f);
                    maxX = std::max(maxX, mx2);
                    below = std::min(below, my2);
                }
            }
            minY = std::min(minY, below);
            y = below - kChainGap;
            uid = n->next;
        }
        return {maxX, minY};
    }
};

} // namespace

void autoLayout(Graph& g, bool onlyUnplaced) {
    bool allUnplaced = true;
    for (auto const& n : g.nodes) {
        if (!unplaced(n)) { allUnplaced = false; break; }
    }
    if (allUnplaced) onlyUnplaced = false;

    Placer pl{g, onlyUnplaced, {}, {}};
    float boundsMaxX = 0.f;
    float boundsMinY = 0.f;
    if (onlyUnplaced) {
        for (auto const& n : g.nodes) {
            if (unplaced(n)) continue;
            auto sz = nodeSize(n);
            pl.rects.push_back({n.x, n.y, sz.w, sz.h});
            boundsMaxX = std::max(boundsMaxX, n.x + sz.w);
            boundsMinY = std::min(boundsMinY, n.y - sz.h);
        }
    }

    // Settings column on the far left.
    // Origin is offset from (0,0): a node exactly at the origin reads as "unplaced".
    float sy = -40.f;
    float cursorX = 40.f;
    bool anySetting = false;
    for (auto& n : g.nodes) {
        if (n.role != NodeRole::Setting) continue;
        anySetting = true;
        if (!onlyUnplaced || unplaced(n)) {
            float x = onlyUnplaced ? -Layout::kSettingW - 80.f : 40.f;
            pl.place(n, x, sy);
        } else {
            pl.done.insert(n.uid);
        }
        sy -= nodeSize(n).h + 12.f;
    }
    if (!onlyUnplaced && anySetting) cursorX = 40.f + Layout::kSettingW + 70.f;
    if (onlyUnplaced) cursorX = boundsMaxX + 70.f;

    for (auto& n : g.nodes) {
        if (n.role != NodeRole::Hat) continue;
        int uid = n.uid;
        if (onlyUnplaced && !unplaced(n)) {
            // Placed script: only fill in unplaced children relative to their parents.
            continue;
        }
        float depth = static_cast<float>(pl.chainValueDepth(g.find(uid)->next));
        float x = cursorX + depth * (Layout::kExprW + kExprGap);
        auto [maxX, minY] = pl.placeChain(uid, x, -40.f);
        (void)minY;
        cursorX = maxX + 70.f;
    }

    if (onlyUnplaced) {
        // Children of already placed nodes: relative placement, repeated until stable.
        for (int pass = 0; pass < 8; ++pass) {
            bool progress = false;
            for (auto& n : g.nodes) {
                if (!unplaced(n) || pl.done.count(n.uid)) continue;
                if (n.role == NodeRole::Stmt) {
                    auto p = g.parentOf(n.uid);
                    auto const* pn = g.find(p.uid);
                    if (!pn || unplaced(*pn)) continue;
                    auto psz = nodeSize(*pn);
                    float x = p.slot == Slot::Next ? pn->x : pn->x + psz.w + 40.f;
                    float y = p.slot == Slot::Next ? pn->y - psz.h - kChainGap : pn->y;
                    pl.placeChain(n.uid, x, y);
                    progress = true;
                } else if (n.role == NodeRole::Expr) {
                    for (int c : g.consumersOf(n.uid)) {
                        auto const* cn = g.find(c);
                        if (cn && !unplaced(*cn)) {
                            pl.placeValues(*cn);
                            progress = true;
                            break;
                        }
                    }
                }
            }
            if (!progress) break;
        }
    }

    // Whatever is left (loose blocks, notes) goes below everything.
    float minY = 0.f;
    for (auto const& r : pl.rects) minY = std::min(minY, r[1] - r[3]);
    float lx = 40.f;
    float ly = minY - 60.f;
    for (auto& n : g.nodes) {
        if (pl.done.count(n.uid)) continue;
        if (onlyUnplaced && !unplaced(n)) continue;
        if (n.role == NodeRole::Stmt) {
            auto [mx, my] = pl.placeChain(n.uid, lx, ly);
            (void)my;
            lx = mx + 40.f;
        } else {
            auto sz = nodeSize(n);
            pl.place(n, lx, ly);
            lx += sz.w + 30.f;
        }
    }
}

std::vector<std::string> graphWarnings(Graph const& g, bool es) {
    std::vector<std::string> out;
    int looseStmts = 0;
    int looseValues = 0;
    int emptyHats = 0;
    int unusedSettings = 0;
    for (auto const& n : g.nodes) {
        if (n.role == NodeRole::Stmt && !g.hatOf(n.uid)) ++looseStmts;
        if (n.role == NodeRole::Expr && g.consumersOf(n.uid).empty()) ++looseValues;
        if (n.role == NodeRole::Hat && !n.next) ++emptyHats;
        if (n.role == NodeRole::Setting && g.consumersOf(n.uid).empty()) ++unusedSettings;
    }
    if (looseStmts) out.push_back(es ? fmtCount(looseStmts, "bloque suelto no se ejecuta (unelo a un evento)", "bloques sueltos no se ejecutan (unelos a un evento)")
                                     : fmtCount(looseStmts, "loose block does not run (connect it to an event)", "loose blocks do not run (connect them to an event)"));
    if (looseValues) out.push_back(es ? fmtCount(looseValues, "valor sin conectar", "valores sin conectar")
                                      : fmtCount(looseValues, "unconnected value", "unconnected values"));
    if (emptyHats) out.push_back(es ? fmtCount(emptyHats, "evento vacio", "eventos vacios")
                                    : fmtCount(emptyHats, "empty event", "empty events"));
    if (unusedSettings) out.push_back(es ? fmtCount(unusedSettings, "ajuste no controla nada", "ajustes no controlan nada")
                                         : fmtCount(unusedSettings, "setting controls nothing", "settings control nothing"));
    return out;
}

} // namespace paimon::mods::forge
