#include "PaiAst.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <functional>
#include <random>
#include <set>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace paimon::mods {

namespace {

class JsonParser {
public:
    explicit JsonParser(std::string_view src) : m_src(src) {}

    std::optional<PaiJson> parseRoot(std::string* err) {
        skipWs();
        auto val = parseValue(0, err);
        if (!val) return std::nullopt;
        skipWs();
        if (m_pos != m_src.size()) {
            if (err) *err = "Unexpected trailing characters in JSON";
            return std::nullopt;
        }
        return val;
    }

private:
    static constexpr int kMaxJsonDepth = 72;
    std::string_view m_src;
    size_t m_pos = 0;

    void skipWs() {
        while (m_pos < m_src.size()) {
            char c = m_src[m_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++m_pos;
            else break;
        }
    }

    bool consume(std::string_view lit) {
        if (m_src.substr(m_pos, lit.size()) == lit) {
            m_pos += lit.size();
            return true;
        }
        return false;
    }

    std::optional<PaiJson> parseValue(int depth, std::string* err) {
        if (depth > kMaxJsonDepth) {
            if (err) *err = "JSON nesting depth exceeded";
            return std::nullopt;
        }
        skipWs();
        if (m_pos >= m_src.size()) {
            if (err) *err = "Unexpected end of JSON";
            return std::nullopt;
        }
        char c = m_src[m_pos];
        if (c == '{') return parseObject(depth + 1, err);
        if (c == '[') return parseArray(depth + 1, err);
        if (c == '"') {
            auto s = parseString(err);
            if (!s) return std::nullopt;
            return PaiJson(std::move(*s));
        }
        if (c == 't') {
            if (consume("true")) return PaiJson(true);
            if (err) *err = "Invalid token";
            return std::nullopt;
        }
        if (c == 'f') {
            if (consume("false")) return PaiJson(false);
            if (err) *err = "Invalid token";
            return std::nullopt;
        }
        if (c == 'n') {
            if (consume("null")) return PaiJson(nullptr);
            if (err) *err = "Invalid token";
            return std::nullopt;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parseNumber(err);
        }
        if (err) *err = std::string("Unexpected character: ") + c;
        return std::nullopt;
    }

    std::optional<std::string> parseString(std::string* err) {
        if (m_pos >= m_src.size() || m_src[m_pos] != '"') {
            if (err) *err = "Expected '\"'";
            return std::nullopt;
        }
        ++m_pos;
        std::string out;
        while (m_pos < m_src.size()) {
            char c = m_src[m_pos++];
            if (c == '"') return out;
            if (c == '\\') {
                if (m_pos >= m_src.size()) {
                    if (err) *err = "Unterminated escape";
                    return std::nullopt;
                }
                char esc = m_src[m_pos++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (m_pos + 4 > m_src.size()) {
                            if (err) *err = "Invalid unicode escape";
                            return std::nullopt;
                        }
                        unsigned int code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = m_src[m_pos++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
                            else {
                                if (err) *err = "Invalid hex in unicode escape";
                                return std::nullopt;
                            }
                        }
                        if (code < 0x80) {
                            out.push_back(static_cast<char>(code));
                        } else if (code < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default:
                        if (err) *err = "Invalid escape sequence";
                        return std::nullopt;
                }
            } else {
                out.push_back(c);
            }
        }
        if (err) *err = "Unterminated string";
        return std::nullopt;
    }

    std::optional<PaiJson> parseNumber(std::string* err) {
        size_t start = m_pos;
        if (m_src[m_pos] == '-') ++m_pos;
        while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) ++m_pos;
        if (m_pos < m_src.size() && m_src[m_pos] == '.') {
            ++m_pos;
            while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) ++m_pos;
        }
        if (m_pos < m_src.size() && (m_src[m_pos] == 'e' || m_src[m_pos] == 'E')) {
            ++m_pos;
            if (m_pos < m_src.size() && (m_src[m_pos] == '+' || m_src[m_pos] == '-')) ++m_pos;
            while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) ++m_pos;
        }
        std::string token(m_src.substr(start, m_pos - start));
        char* endPtr = nullptr;
        double val = std::strtod(token.c_str(), &endPtr);
        if (!endPtr || endPtr != token.c_str() + token.size() || !std::isfinite(val)) {
            if (err) *err = "Invalid number";
            return std::nullopt;
        }
        return PaiJson(val);
    }

    std::optional<PaiJson> parseArray(int depth, std::string* err) {
        ++m_pos; // '['
        PaiJson::Array arr;
        skipWs();
        if (m_pos < m_src.size() && m_src[m_pos] == ']') {
            ++m_pos;
            return PaiJson(std::move(arr));
        }
        while (m_pos < m_src.size()) {
            auto item = parseValue(depth, err);
            if (!item) return std::nullopt;
            arr.push_back(std::move(*item));
            skipWs();
            if (m_pos < m_src.size() && m_src[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_pos < m_src.size() && m_src[m_pos] == ']') {
                ++m_pos;
                return PaiJson(std::move(arr));
            }
            if (err) *err = "Expected ',' or ']'";
            return std::nullopt;
        }
        if (err) *err = "Unterminated array";
        return std::nullopt;
    }

    std::optional<PaiJson> parseObject(int depth, std::string* err) {
        ++m_pos; // '{'
        PaiJson::Object obj;
        skipWs();
        if (m_pos < m_src.size() && m_src[m_pos] == '}') {
            ++m_pos;
            return PaiJson(std::move(obj));
        }
        while (m_pos < m_src.size()) {
            skipWs();
            auto key = parseString(err);
            if (!key) return std::nullopt;
            skipWs();
            if (m_pos >= m_src.size() || m_src[m_pos] != ':') {
                if (err) *err = "Expected ':'";
                return std::nullopt;
            }
            ++m_pos;
            auto val = parseValue(depth, err);
            if (!val) return std::nullopt;
            obj[std::move(*key)] = std::move(*val);
            skipWs();
            if (m_pos < m_src.size() && m_src[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_pos < m_src.size() && m_src[m_pos] == '}') {
                ++m_pos;
                return PaiJson(std::move(obj));
            }
            if (err) *err = "Expected ',' or '}'";
            return std::nullopt;
        }
        if (err) *err = "Unterminated object";
        return std::nullopt;
    }
};

std::string escapeJsonString(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string formatNumberClean(double v) {
    if (!std::isfinite(v)) return "0";
    double rounded = std::round(v);
    if (std::fabs(v - rounded) < 1e-9 && std::fabs(rounded) < 9e15) {
        return std::to_string(static_cast<long long>(rounded));
    }
    std::ostringstream oss;
    oss << std::setprecision(10) << v;
    return oss.str();
}

ExprNode parseExpr(PaiJson const& j, int depth) {
    if (depth > static_cast<int>(AstLimits::kMaxExprDepth)) {
        return ExprNode::makeLiteral("0", ValueKind::Number);
    }
    if (j.isObject()) {
        if (auto const* bk = j.get("block"); bk && bk->isString()) {
            ExprNode node;
            node.isBlock = true;
            node.blockKind = bk->asString();
            if (auto const* args = j.get("args"); args && args->isObject()) {
                for (auto const& [k, v] : *args->asObject()) {
                    node.args[k] = parseExpr(v, depth + 1);
                }
            }
            if (auto const* px = j.get("x")) node.x = static_cast<float>(px->asNumber(0.0));
            if (auto const* py = j.get("y")) node.y = static_cast<float>(py->asNumber(0.0));
            if (!std::isfinite(node.x)) node.x = 0.f;
            if (!std::isfinite(node.y)) node.y = 0.f;
            return node;
        }
        if (auto const* lit = j.get("lit")) {
            return parseExpr(*lit, depth + 1);
        }
    }
    if (j.isBool()) {
        return ExprNode::makeLiteral(j.asBool() ? "true" : "false", ValueKind::Bool);
    }
    if (j.isNumber()) {
        return ExprNode::makeLiteral(formatNumberClean(j.asNumber()), ValueKind::Number);
    }
    return ExprNode::makeLiteral(j.asString(), ValueKind::Text);
}

PaiJson serializeExpr(ExprNode const& e) {
    if (e.isBlock) {
        PaiJson::Object obj;
        obj["block"] = PaiJson(e.blockKind);
        if (!e.args.empty()) {
            PaiJson::Object a;
            for (auto const& [k, v] : e.args) {
                a[k] = serializeExpr(v);
            }
            obj["args"] = PaiJson(std::move(a));
        }
        if (e.x != 0.f || e.y != 0.f) {
            obj["x"] = PaiJson(static_cast<double>(std::round(e.x)));
            obj["y"] = PaiJson(static_cast<double>(std::round(e.y)));
        }
        return PaiJson(std::move(obj));
    }
    if (e.literalKind == ValueKind::Bool) {
        return PaiJson(e.literal == "true" || e.literal == "1");
    }
    if (e.literalKind == ValueKind::Number) {
        char* endPtr = nullptr;
        double d = std::strtod(e.literal.c_str(), &endPtr);
        if (endPtr && endPtr == e.literal.c_str() + e.literal.size() && std::isfinite(d)) {
            return PaiJson(d);
        }
    }
    return PaiJson(e.literal);
}

BlockNode parseBlock(PaiJson const& j, int depth, int& idCounter) {
    BlockNode b;
    if (!j.isObject() || depth > static_cast<int>(AstLimits::kMaxBlockDepth)) return b;
    b.id = j.get("id") ? j.get("id")->asString() : ("blk_" + std::to_string(++idCounter));
    b.kind = j.get("kind") ? j.get("kind")->asString() : "";
    b.x = static_cast<float>(j.get("x") ? j.get("x")->asNumber(0.0) : 0.0);
    b.y = static_cast<float>(j.get("y") ? j.get("y")->asNumber(0.0) : 0.0);
    if (!std::isfinite(b.x)) b.x = 0.f;
    if (!std::isfinite(b.y)) b.y = 0.f;
    if (auto const* inputs = j.get("inputs"); inputs && inputs->isObject()) {
        for (auto const& [k, v] : *inputs->asObject()) {
            b.inputs[k] = parseExpr(v, 0);
        }
    }
    if (auto const* body = j.get("body"); body && body->isArray()) {
        for (auto const& child : *body->asArray()) {
            auto parsed = parseBlock(child, depth + 1, idCounter);
            if (!parsed.kind.empty()) b.body.push_back(std::move(parsed));
        }
    }
    if (auto const* eb = j.get("else"); eb && eb->isArray()) {
        for (auto const& child : *eb->asArray()) {
            auto parsed = parseBlock(child, depth + 1, idCounter);
            if (!parsed.kind.empty()) b.elseBody.push_back(std::move(parsed));
        }
    }
    return b;
}

PaiJson serializeBlock(BlockNode const& b) {
    PaiJson::Object obj;
    obj["id"] = PaiJson(b.id);
    obj["kind"] = PaiJson(b.kind);
    if (b.x != 0.f || b.y != 0.f) {
        obj["x"] = PaiJson(static_cast<double>(std::round(b.x)));
        obj["y"] = PaiJson(static_cast<double>(std::round(b.y)));
    }
    if (!b.inputs.empty()) {
        PaiJson::Object inp;
        for (auto const& [k, v] : b.inputs) {
            inp[k] = serializeExpr(v);
        }
        obj["inputs"] = PaiJson(std::move(inp));
    }
    if (!b.body.empty()) {
        PaiJson::Array arr;
        for (auto const& child : b.body) arr.push_back(serializeBlock(child));
        obj["body"] = PaiJson(std::move(arr));
    }
    if (!b.elseBody.empty()) {
        PaiJson::Array arr;
        for (auto const& child : b.elseBody) arr.push_back(serializeBlock(child));
        obj["else"] = PaiJson(std::move(arr));
    }
    return PaiJson(std::move(obj));
}

bool validateExpr(ExprNode const& e, size_t depth, std::string* err) {
    if (depth > AstLimits::kMaxExprDepth) {
        if (err) *err = "Expression depth limit exceeded";
        return false;
    }
    if (e.isBlock) {
        auto const* def = findBlockDef(e.blockKind);
        if (!def) {
            if (err) *err = "Unknown expression block: " + e.blockKind;
            return false;
        }
        if (def->shape != BlockShape::Reporter && def->shape != BlockShape::Boolean) {
            if (err) *err = "Block is not an expression: " + e.blockKind;
            return false;
        }
        for (auto const& [_, child] : e.args) {
            if (!validateExpr(child, depth + 1, err)) return false;
        }
    }
    return true;
}

bool validateBlockTree(BlockNode const& b, size_t depth, size_t& count, bool requireHat, std::string* err) {
    if (depth > AstLimits::kMaxBlockDepth) {
        if (err) *err = "Block nesting depth exceeded";
        return false;
    }
    if (++count > AstLimits::kMaxBlocks) {
        if (err) *err = "Maximum block count (512) exceeded";
        return false;
    }
    auto const* def = findBlockDef(b.kind);
    if (!def) {
        if (err) *err = "Unknown block kind: " + b.kind;
        return false;
    }
    if (requireHat && def->shape != BlockShape::Hat) {
        if (err) *err = "Top-level script must begin with an event Hat block: " + b.kind;
        return false;
    }
    if (!requireHat && def->shape == BlockShape::Hat) {
        if (err) *err = "Event Hat block cannot be nested: " + b.kind;
        return false;
    }
    for (auto const& [_, expr] : b.inputs) {
        if (!validateExpr(expr, 0, err)) return false;
    }
    for (auto const& child : b.body) {
        if (!validateBlockTree(child, depth + 1, count, false, err)) return false;
    }
    for (auto const& child : b.elseBody) {
        if (!validateBlockTree(child, depth + 1, count, false, err)) return false;
    }
    return true;
}

// Loose editor blocks are never compiled. Unknown kinds (e.g. from a newer client)
// are dropped instead of rejecting the whole document.
bool sanitizeLooseExpr(ExprNode& e, size_t depth) {
    if (!e.isBlock) return true;
    if (depth > AstLimits::kMaxExprDepth) return false;
    auto const* def = findBlockDef(e.blockKind);
    if (!def || (def->shape != BlockShape::Reporter && def->shape != BlockShape::Boolean)) return false;
    for (auto it = e.args.begin(); it != e.args.end();) {
        if (!sanitizeLooseExpr(it->second, depth + 1)) it = e.args.erase(it);
        else ++it;
    }
    return true;
}

bool sanitizeLooseBlock(BlockNode& b, size_t depth, size_t& count) {
    if (depth > AstLimits::kMaxBlockDepth || ++count > AstLimits::kMaxLooseBlocks) return false;
    auto const* def = findBlockDef(b.kind);
    if (!def || def->shape == BlockShape::Hat) return false;
    for (auto it = b.inputs.begin(); it != b.inputs.end();) {
        if (!sanitizeLooseExpr(it->second, 0)) it = b.inputs.erase(it);
        else ++it;
    }
    auto cleanList = [&](std::vector<BlockNode>& list) {
        std::vector<BlockNode> kept;
        for (auto& c : list) {
            if (sanitizeLooseBlock(c, depth + 1, count)) kept.push_back(std::move(c));
        }
        list = std::move(kept);
    };
    cleanList(b.body);
    cleanList(b.elseBody);
    return true;
}

std::string clampText(std::string s, size_t maxLen) {
    if (s.size() > maxLen) s.resize(maxLen);
    return s;
}

void parseWorkspace(PaiJson const& w, PmodWorkspace& ws) {
    if (!w.isObject()) return;
    int idCounter = 0;
    size_t looseCount = 0;
    if (auto const* chains = w.get("loose"); chains && chains->isArray()) {
        for (auto const& chain : *chains->asArray()) {
            if (!chain.isArray()) continue;
            std::vector<BlockNode> out;
            for (auto const& bj : *chain.asArray()) {
                auto blk = parseBlock(bj, 0, idCounter);
                if (blk.kind.empty()) continue;
                if (sanitizeLooseBlock(blk, 0, looseCount)) out.push_back(std::move(blk));
            }
            if (!out.empty()) ws.looseChains.push_back(std::move(out));
        }
    }
    if (auto const* exprs = w.get("looseExpr"); exprs && exprs->isArray()) {
        for (auto const& ej : *exprs->asArray()) {
            if (ws.looseExprs.size() >= AstLimits::kMaxLooseBlocks) break;
            auto e = parseExpr(ej, 0);
            if (e.isBlock && sanitizeLooseExpr(e, 0)) ws.looseExprs.push_back(std::move(e));
        }
    }
    if (auto const* colors = w.get("colors"); colors && colors->isObject()) {
        for (auto const& [k, v] : *colors->asObject()) {
            auto c = v.asString();
            if (k.size() <= 64 && c.size() <= 9) ws.groupColors[k] = c;
        }
    }
    if (auto const* notes = w.get("notes"); notes && notes->isArray()) {
        for (auto const& nj : *notes->asArray()) {
            if (!nj.isObject() || ws.notes.size() >= AstLimits::kMaxNotes) continue;
            PmodNote n;
            n.id = clampText(nj.get("id") ? nj.get("id")->asString() : "", 32);
            n.text = clampText(nj.get("text") ? nj.get("text")->asString() : "", AstLimits::kMaxNoteChars);
            n.color = clampText(nj.get("color") ? nj.get("color")->asString("#FFE27A") : "#FFE27A", 9);
            n.x = static_cast<float>(nj.get("x") ? nj.get("x")->asNumber(0.0) : 0.0);
            n.y = static_cast<float>(nj.get("y") ? nj.get("y")->asNumber(0.0) : 0.0);
            if (!std::isfinite(n.x)) n.x = 0.f;
            if (!std::isfinite(n.y)) n.y = 0.f;
            if (n.id.empty()) n.id = "note_" + std::to_string(ws.notes.size() + 1);
            ws.notes.push_back(std::move(n));
        }
    }
    if (auto const* col = w.get("collapsed"); col && col->isArray()) {
        for (auto const& c : *col->asArray()) {
            if (ws.collapsed.size() >= 512) break;
            ws.collapsed.push_back(clampText(c.asString(), 64));
        }
    }
    if (auto const* view = w.get("view"); view && view->isObject()) {
        ws.viewX = static_cast<float>(view->get("x") ? view->get("x")->asNumber(0.0) : 0.0);
        ws.viewY = static_cast<float>(view->get("y") ? view->get("y")->asNumber(0.0) : 0.0);
        ws.zoom = static_cast<float>(view->get("zoom") ? view->get("zoom")->asNumber(1.0) : 1.0);
        if (!std::isfinite(ws.viewX)) ws.viewX = 0.f;
        if (!std::isfinite(ws.viewY)) ws.viewY = 0.f;
        if (!std::isfinite(ws.zoom)) ws.zoom = 1.f;
        ws.zoom = std::clamp(ws.zoom, 0.3f, 2.5f);
    }
}

bool workspaceIsEmpty(PmodWorkspace const& ws) {
    return ws.looseChains.empty() && ws.looseExprs.empty() && ws.groupColors.empty()
        && ws.notes.empty() && ws.collapsed.empty()
        && ws.viewX == 0.f && ws.viewY == 0.f && ws.zoom == 1.f;
}

PaiJson serializeWorkspace(PmodWorkspace const& ws) {
    PaiJson::Object o;
    if (!ws.looseChains.empty()) {
        PaiJson::Array chains;
        for (auto const& chain : ws.looseChains) {
            PaiJson::Array arr;
            for (auto const& b : chain) arr.push_back(serializeBlock(b));
            chains.push_back(PaiJson(std::move(arr)));
        }
        o["loose"] = PaiJson(std::move(chains));
    }
    if (!ws.looseExprs.empty()) {
        PaiJson::Array arr;
        for (auto const& e : ws.looseExprs) arr.push_back(serializeExpr(e));
        o["looseExpr"] = PaiJson(std::move(arr));
    }
    if (!ws.groupColors.empty()) {
        PaiJson::Object c;
        for (auto const& [k, v] : ws.groupColors) c[k] = PaiJson(v);
        o["colors"] = PaiJson(std::move(c));
    }
    if (!ws.notes.empty()) {
        PaiJson::Array arr;
        for (auto const& n : ws.notes) {
            PaiJson::Object no;
            no["id"] = PaiJson(n.id);
            no["text"] = PaiJson(n.text);
            no["color"] = PaiJson(n.color);
            no["x"] = PaiJson(static_cast<double>(std::round(n.x)));
            no["y"] = PaiJson(static_cast<double>(std::round(n.y)));
            arr.push_back(PaiJson(std::move(no)));
        }
        o["notes"] = PaiJson(std::move(arr));
    }
    if (!ws.collapsed.empty()) {
        PaiJson::Array arr;
        for (auto const& c : ws.collapsed) arr.push_back(PaiJson(c));
        o["collapsed"] = PaiJson(std::move(arr));
    }
    PaiJson::Object view;
    view["x"] = PaiJson(static_cast<double>(std::round(ws.viewX)));
    view["y"] = PaiJson(static_cast<double>(std::round(ws.viewY)));
    view["zoom"] = PaiJson(static_cast<double>(std::round(ws.zoom * 100.f) / 100.f));
    o["view"] = PaiJson(std::move(view));
    return PaiJson(std::move(o));
}

std::string sanitizeSettingKey(std::string const& raw) {
    std::string out;
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_' || c == '-' || c == '.') out.push_back(static_cast<char>(c));
        else if (c == ' ') out.push_back('_');
        if (out.size() >= 40) break;
    }
    return out;
}

bool isKnownSettingType(std::string const& t) {
    return t == "number" || t == "slider" || t == "bool" || t == "text" || t == "color" || t == "choice";
}

} // namespace

bool PaiJson::asBool(bool fallback) const {
    if (auto const* b = std::get_if<bool>(&data)) return *b;
    if (auto const* n = std::get_if<double>(&data)) return *n != 0.0;
    if (auto const* s = std::get_if<std::string>(&data)) return *s == "true" || *s == "1";
    return fallback;
}

double PaiJson::asNumber(double fallback) const {
    if (auto const* n = std::get_if<double>(&data)) return *n;
    if (auto const* b = std::get_if<bool>(&data)) return *b ? 1.0 : 0.0;
    if (auto const* s = std::get_if<std::string>(&data)) {
        char* endPtr = nullptr;
        double d = std::strtod(s->c_str(), &endPtr);
        if (endPtr && endPtr != s->c_str() && std::isfinite(d)) return d;
    }
    return fallback;
}

int64_t PaiJson::asInt(int64_t fallback) const {
    return static_cast<int64_t>(std::llround(asNumber(static_cast<double>(fallback))));
}

std::string PaiJson::asString(std::string const& fallback) const {
    if (auto const* s = std::get_if<std::string>(&data)) return *s;
    if (auto const* b = std::get_if<bool>(&data)) return *b ? "true" : "false";
    if (auto const* n = std::get_if<double>(&data)) return formatNumberClean(*n);
    return fallback;
}

PaiJson const* PaiJson::get(std::string const& key) const {
    auto const* obj = asObject();
    if (!obj) return nullptr;
    auto it = obj->find(key);
    return it == obj->end() ? nullptr : &it->second;
}

std::optional<PaiJson> PaiJson::parse(std::string_view input, std::string* errorOut) {
    JsonParser parser(input);
    return parser.parseRoot(errorOut);
}

std::string PaiJson::dump(bool pretty, int indent) const {
    if (isNull()) return "null";
    if (isBool()) return std::get<bool>(data) ? "true" : "false";
    if (isNumber()) return formatNumberClean(std::get<double>(data));
    if (isString()) return escapeJsonString(std::get<std::string>(data));
    if (auto const* arr = asArray()) {
        if (arr->empty()) return "[]";
        std::string out = "[";
        std::string childPad = pretty ? std::string(static_cast<size_t>((indent + 1) * 2), ' ') : "";
        std::string endPad = pretty ? std::string(static_cast<size_t>(indent * 2), ' ') : "";
        for (size_t i = 0; i < arr->size(); ++i) {
            if (i > 0) out += ",";
            if (pretty) out += "\n" + childPad;
            out += (*arr)[i].dump(pretty, indent + 1);
        }
        if (pretty) out += "\n" + endPad;
        out += "]";
        return out;
    }
    if (auto const* obj = asObject()) {
        if (obj->empty()) return "{}";
        std::string out = "{";
        std::string childPad = pretty ? std::string(static_cast<size_t>((indent + 1) * 2), ' ') : "";
        std::string endPad = pretty ? std::string(static_cast<size_t>(indent * 2), ' ') : "";
        size_t i = 0;
        for (auto const& [k, v] : *obj) {
            if (i++ > 0) out += ",";
            if (pretty) out += "\n" + childPad;
            out += escapeJsonString(k) + (pretty ? ": " : ":") + v.dump(pretty, indent + 1);
        }
        if (pretty) out += "\n" + endPad;
        out += "}";
        return out;
    }
    return "null";
}

std::string sanitizeModId(std::string_view raw) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 64));
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.') {
            out.push_back(static_cast<char>(std::tolower(c)));
        } else if (c == ' ') {
            out.push_back('-');
        }
        if (out.size() >= 64) break;
    }
    while (!out.empty() && (out.front() == '.' || out.front() == '-')) out.erase(out.begin());
    while (!out.empty() && (out.back() == '.' || out.back() == '-')) out.pop_back();
    if (out.empty()) out = "local.unnamed-mod";
    return out;
}

PmodParseResult parsePmodJson(std::string_view jsonText) {
    PmodParseResult res;
    if (jsonText.size() > AstLimits::kMaxSourceBytes) {
        res.error = "PMOD payload exceeds the 2.5MB limit";
        return res;
    }
    std::string err;
    auto rootOpt = PaiJson::parse(jsonText, &err);
    if (!rootOpt || !rootOpt->isObject()) {
        res.error = err.empty() ? "Invalid PMOD JSON root" : err;
        return res;
    }
    auto const& root = *rootOpt;
    PmodDocument doc;
    doc.format = root.get("format") ? root.get("format")->asString("paimon-mod-v1") : "paimon-mod-v1";
    if (doc.format != "paimon-mod-v1") {
        res.error = "Unsupported PMOD format: " + doc.format;
        return res;
    }

    if (auto const* m = root.get("manifest"); m && m->isObject()) {
        doc.manifest.id = sanitizeModId(m->get("id") ? m->get("id")->asString() : "");
        doc.manifest.name = m->get("name") ? m->get("name")->asString("Unnamed Mod") : "Unnamed Mod";
        doc.manifest.version = m->get("version") ? m->get("version")->asString("1.0.0") : "1.0.0";
        doc.manifest.author = m->get("author") ? m->get("author")->asString("Unknown") : "Unknown";
        doc.manifest.accountId = static_cast<int>(m->get("accountId") ? m->get("accountId")->asInt(0) : 0);
        doc.manifest.tagline = m->get("tagline") ? m->get("tagline")->asString() : "";
        doc.manifest.description = m->get("description") ? m->get("description")->asString() : "";
        doc.manifest.category = m->get("category") ? m->get("category")->asString("visual") : "visual";
        doc.manifest.allowRemix = m->get("allowRemix") ? m->get("allowRemix")->asBool(true) : true;
        doc.manifest.remixOfId = m->get("remixOfId") ? m->get("remixOfId")->asString() : "";
        doc.manifest.remixOfAuthor = m->get("remixOfAuthor") ? m->get("remixOfAuthor")->asString() : "";
        doc.manifest.minKernelApi = static_cast<int>(m->get("minKernelApi") ? m->get("minKernelApi")->asInt(1) : 1);
        if (auto const* tags = m->get("tags"); tags && tags->isArray()) {
            for (auto const& t : *tags->asArray()) {
                auto s = t.asString();
                if (!s.empty() && doc.manifest.tags.size() < 8) doc.manifest.tags.push_back(std::move(s));
            }
        }
    } else {
        res.error = "Missing manifest object in PMOD";
        return res;
    }

    if (auto const* sets = root.get("settings"); sets && sets->isArray()) {
        for (auto const& s : *sets->asArray()) {
            if (!s.isObject()) continue;
            ModSettingDef def;
            def.key = sanitizeSettingKey(s.get("key") ? s.get("key")->asString() : "");
            def.label = clampText(s.get("label") ? s.get("label")->asString(def.key) : def.key, 64);
            def.type = s.get("type") ? s.get("type")->asString("number") : "number";
            if (!isKnownSettingType(def.type)) def.type = "text";
            def.defaultValue = clampText(s.get("default") ? s.get("default")->asString("0") : "0", 256);
            def.minVal = s.get("min") ? s.get("min")->asNumber(0.0) : 0.0;
            def.maxVal = s.get("max") ? s.get("max")->asNumber(100.0) : 100.0;
            if (!std::isfinite(def.minVal)) def.minVal = 0.0;
            if (!std::isfinite(def.maxVal)) def.maxVal = 100.0;
            if (def.minVal > def.maxVal) std::swap(def.minVal, def.maxVal);
            def.step = s.get("step") ? std::max(0.0, s.get("step")->asNumber(0.0)) : 0.0;
            if (!std::isfinite(def.step)) def.step = 0.0;
            def.description = clampText(s.get("desc") ? s.get("desc")->asString() : "", 240);
            def.userEditable = s.get("editable") ? s.get("editable")->asBool(true) : true;
            if (auto const* opts = s.get("options"); opts && opts->isArray()) {
                for (auto const& o : *opts->asArray()) {
                    if (def.options.size() >= 16) break;
                    auto v = clampText(o.asString(), 40);
                    if (!v.empty()) def.options.push_back(std::move(v));
                }
            }
            def.x = static_cast<float>(s.get("x") ? s.get("x")->asNumber(0.0) : 0.0);
            def.y = static_cast<float>(s.get("y") ? s.get("y")->asNumber(0.0) : 0.0);
            if (!std::isfinite(def.x)) def.x = 0.f;
            if (!std::isfinite(def.y)) def.y = 0.f;
            if (def.key.empty()) continue;
            bool dup = false;
            for (auto const& other : doc.settings) dup = dup || other.key == def.key;
            if (!dup) doc.settings.push_back(std::move(def));
        }
    }

    int idCounter = 0;
    if (auto const* scripts = root.get("scripts"); scripts && scripts->isArray()) {
        for (auto const& s : *scripts->asArray()) {
            auto blk = parseBlock(s, 0, idCounter);
            if (!blk.kind.empty()) doc.scripts.push_back(std::move(blk));
        }
    }

    if (auto const* assets = root.get("assets"); assets && assets->isObject()) {
        for (auto const& [k, v] : *assets->asObject()) {
            if (v.isString()) doc.assets[k] = v.asString();
        }
    }

    if (auto const* ws = root.get("workspace")) {
        parseWorkspace(*ws, doc.workspace);
    }

    // Duplicate block ids confuse the editor and the live highlighter; re-key them.
    {
        std::set<std::string> seen;
        std::function<void(BlockNode&)> rekey = [&](BlockNode& b) {
            if (b.id.empty() || b.id.size() > 64 || !seen.insert(b.id).second) {
                b.id = generateBlockId();
                seen.insert(b.id);
            }
            for (auto& c : b.body) rekey(c);
            for (auto& c : b.elseBody) rekey(c);
        };
        for (auto& s : doc.scripts) rekey(s);
        for (auto& chain : doc.workspace.looseChains) for (auto& b : chain) rekey(b);
    }

    std::string valErr;
    if (!validateAstLimits(doc, &valErr)) {
        res.error = valErr;
        return res;
    }

    res.ok = true;
    res.doc = std::move(doc);
    return res;
}

std::string serializePmodJson(PmodDocument const& doc, bool pretty) {
    PaiJson::Object root;
    root["format"] = PaiJson(doc.format.empty() ? "paimon-mod-v1" : doc.format);

    PaiJson::Object m;
    m["id"] = PaiJson(sanitizeModId(doc.manifest.id));
    m["name"] = PaiJson(doc.manifest.name);
    m["version"] = PaiJson(doc.manifest.version);
    m["author"] = PaiJson(doc.manifest.author);
    m["accountId"] = PaiJson(doc.manifest.accountId);
    m["tagline"] = PaiJson(doc.manifest.tagline);
    m["description"] = PaiJson(doc.manifest.description);
    m["category"] = PaiJson(doc.manifest.category);
    m["allowRemix"] = PaiJson(doc.manifest.allowRemix);
    if (!doc.manifest.remixOfId.empty()) {
        m["remixOfId"] = PaiJson(doc.manifest.remixOfId);
        m["remixOfAuthor"] = PaiJson(doc.manifest.remixOfAuthor);
    }
    m["minKernelApi"] = PaiJson(doc.manifest.minKernelApi);
    if (!doc.manifest.tags.empty()) {
        PaiJson::Array tags;
        for (auto const& t : doc.manifest.tags) tags.push_back(PaiJson(t));
        m["tags"] = PaiJson(std::move(tags));
    }
    root["manifest"] = PaiJson(std::move(m));

    PaiJson::Array sets;
    for (auto const& s : doc.settings) {
        PaiJson::Object so;
        so["key"] = PaiJson(s.key);
        so["label"] = PaiJson(s.label);
        so["type"] = PaiJson(s.type);
        so["default"] = PaiJson(s.defaultValue);
        so["min"] = PaiJson(s.minVal);
        so["max"] = PaiJson(s.maxVal);
        if (s.step > 0.0) so["step"] = PaiJson(s.step);
        if (!s.description.empty()) so["desc"] = PaiJson(s.description);
        if (!s.userEditable) so["editable"] = PaiJson(false);
        if (!s.options.empty()) {
            PaiJson::Array opts;
            for (auto const& o : s.options) opts.push_back(PaiJson(o));
            so["options"] = PaiJson(std::move(opts));
        }
        if (s.x != 0.f || s.y != 0.f) {
            so["x"] = PaiJson(static_cast<double>(std::round(s.x)));
            so["y"] = PaiJson(static_cast<double>(std::round(s.y)));
        }
        sets.push_back(PaiJson(std::move(so)));
    }
    root["settings"] = PaiJson(std::move(sets));

    PaiJson::Array scripts;
    for (auto const& s : doc.scripts) {
        scripts.push_back(serializeBlock(s));
    }
    root["scripts"] = PaiJson(std::move(scripts));

    if (!doc.assets.empty()) {
        PaiJson::Object a;
        for (auto const& [k, v] : doc.assets) a[k] = PaiJson(v);
        root["assets"] = PaiJson(std::move(a));
    }

    if (!workspaceIsEmpty(doc.workspace)) {
        root["workspace"] = serializeWorkspace(doc.workspace);
    }

    return PaiJson(std::move(root)).dump(pretty);
}

bool validateAstLimits(PmodDocument const& doc, std::string* errorOut) {
    if (doc.manifest.name.empty() || doc.manifest.name.size() > 64) {
        if (errorOut) *errorOut = "Mod name must be 1..64 characters";
        return false;
    }
    if (doc.settings.size() > AstLimits::kMaxSettings) {
        if (errorOut) *errorOut = "Too many mod settings (max 32)";
        return false;
    }
    if (doc.assets.size() > AstLimits::kMaxAssets) {
        if (errorOut) *errorOut = "Too many embedded assets (max 16)";
        return false;
    }
    size_t totalAssetBytes = 0;
    for (auto const& [_, v] : doc.assets) {
        totalAssetBytes += v.size();
        if (totalAssetBytes > AstLimits::kMaxTotalAssetBytes) {
            if (errorOut) *errorOut = "Embedded assets exceed 2MB budget";
            return false;
        }
    }
    size_t totalBlocks = 0;
    for (auto const& hat : doc.scripts) {
        if (!validateBlockTree(hat, 0, totalBlocks, true, errorOut)) {
            return false;
        }
    }
    return true;
}

std::string computeAstFingerprint(PmodDocument const& doc) {
    // Editor-only data (loose blocks, notes, camera) must not change the fingerprint.
    PmodDocument stripped = doc;
    stripped.workspace = PmodWorkspace{};
    std::string canonical = serializePmodJson(stripped, false);
    // 64-bit FNV-1a dual-lane digest (128-bit hex fingerprint, zero dependencies)
    uint64_t h1 = 14695981039346656037ull;
    uint64_t h2 = 1099511628211ull ^ 0x9e3779b97f4a7c15ull;
    for (unsigned char c : canonical) {
        h1 ^= c;
        h1 *= 1099511628211ull;
        h2 ^= static_cast<uint64_t>(c) + 0x9e3779b97f4a7c15ull + (h2 << 6) + (h2 >> 2);
    }
    char buf[33];
    std::snprintf(buf, sizeof(buf), "%016llx%016llx",
        static_cast<unsigned long long>(h1),
        static_cast<unsigned long long>(h2));
    return std::string(buf);
}

std::string generateBlockId() {
    static std::atomic<uint32_t> counter{0};
    static uint64_t const seed = [] {
        std::random_device rd;
        uint64_t t = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        return (static_cast<uint64_t>(rd()) << 32) ^ t;
    }();
    uint64_t x = seed + 0x9E3779B97F4A7C15ull * (static_cast<uint64_t>(++counter) + 1);
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27; x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    char buf[24];
    std::snprintf(buf, sizeof(buf), "b_%010llx", static_cast<unsigned long long>(x & 0xFFFFFFFFFFull));
    return buf;
}

std::string normalizeSettingValue(ModSettingDef const& def, std::string const& raw) {
    std::string const& v = def.userEditable ? raw : def.defaultValue;
    if (def.type == "number" || def.type == "slider") {
        char* endPtr = nullptr;
        double d = std::strtod(v.c_str(), &endPtr);
        if (!endPtr || endPtr == v.c_str() || !std::isfinite(d)) {
            d = std::strtod(def.defaultValue.c_str(), nullptr);
            if (!std::isfinite(d)) d = 0.0;
        }
        double lo = std::min(def.minVal, def.maxVal);
        double hi = std::max(def.minVal, def.maxVal);
        d = std::clamp(d, lo, hi);
        if (def.step > 0.0) d = lo + std::round((d - lo) / def.step) * def.step;
        d = std::clamp(d, lo, hi);
        return formatNumberClean(d);
    }
    if (def.type == "bool") {
        return (v == "true" || v == "1") ? "true" : "false";
    }
    if (def.type == "color") {
        std::string h = v;
        if (!h.empty() && h[0] != '#') h = "#" + h;
        bool ok = h.size() == 7;
        for (size_t i = 1; ok && i < h.size(); ++i) ok = std::isxdigit(static_cast<unsigned char>(h[i])) != 0;
        return ok ? h : (def.defaultValue.empty() ? "#FFFFFF" : def.defaultValue);
    }
    if (def.type == "choice") {
        for (auto const& o : def.options) if (o == v) return v;
        if (!def.options.empty()) {
            for (auto const& o : def.options) if (o == def.defaultValue) return o;
            return def.options.front();
        }
        return v;
    }
    return clampText(v, 256);
}

} // namespace paimon::mods
