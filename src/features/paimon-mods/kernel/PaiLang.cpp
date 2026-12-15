// PaiLang: readable text form of a Paimon Mod (blocks -> code -> blocks).
//
//   mod "Mi Mod" {
//     version "1.0.0"
//     setting umbral: slider = 50 (label: "Umbral", min: 0, max: 100, editable: true)
//     when event.interval(seconds: 1) {
//       $vueltas += 1
//       if sensor.percent() >= @umbral {
//         ui.notify(text: "Vas bien! " .. $vueltas, style: "success")
//       } else {
//         paimon.log(message: "todavia no")
//       }
//     }
//   }
//
// Spanish keywords (cuando, si, si_no, repetir, mientras, siempre, ajuste, y, o, no)
// are accepted everywhere and used by the formatter when spanish = true.

#include "PaiAst.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sstream>

namespace paimon::mods {

namespace {

// ─────────────────────────────── Formatter ───────────────────────────────

std::string quote(std::string_view s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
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
        }
    }
    out += "\"";
    return out;
}

bool isIdent(std::string_view s) {
    if (s.empty() || s.size() > 48) return false;
    if (!(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (unsigned char c : s) {
        if (!(std::isalnum(c) || c == '_')) return false;
    }
    return true;
}

bool isNumberLiteral(std::string const& s) {
    if (s.empty()) return false;
    char* end = nullptr;
    double d = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(d);
}

std::string fmtExpr(ExprNode const& e);

std::string literalOf(ExprNode const& e) {
    if (e.literalKind == ValueKind::Bool) return (e.literal == "true" || e.literal == "1") ? "true" : "false";
    if (e.literalKind == ValueKind::Number && isNumberLiteral(e.literal)) return e.literal;
    return quote(e.literal);
}

std::string argOrDefault(ExprNode const& e, char const* name, char const* fallback) {
    auto it = e.args.find(name);
    return it == e.args.end() ? std::string(fallback) : fmtExpr(it->second);
}

std::string opLiteral(ExprNode const& e, char const* name, char const* fallback) {
    auto it = e.args.find(name);
    if (it == e.args.end()) return fallback;
    if (it->second.isBlock) return {};
    return it->second.literal;
}

std::string fmtArgs(std::map<std::string, ExprNode> const& args, BlockDef const* def) {
    std::string out;
    bool first = true;
    auto emit = [&](std::string const& k, ExprNode const& v) {
        if (!first) out += ", ";
        first = false;
        out += k + ": " + fmtExpr(v);
    };
    if (def) {
        for (auto const& p : def->params) {
            if (auto it = args.find(p.name); it != args.end()) emit(p.name, it->second);
        }
        for (auto const& [k, v] : args) {
            bool known = false;
            for (auto const& p : def->params) known = known || p.name == k;
            if (!known) emit(k, v);
        }
    } else {
        for (auto const& [k, v] : args) emit(k, v);
    }
    return out;
}

std::string fmtExpr(ExprNode const& e) {
    if (!e.isBlock) return literalOf(e);
    auto const& k = e.blockKind;
    if (k == "data.get_var") {
        auto it = e.args.find("name");
        if (it != e.args.end() && !it->second.isBlock && isIdent(it->second.literal)) return "$" + it->second.literal;
    }
    if (k == "data.get_setting") {
        auto it = e.args.find("key");
        if (it != e.args.end() && !it->second.isBlock && isIdent(it->second.literal)) return "@" + it->second.literal;
    }
    if (k == "logic.compare") {
        auto op = opLiteral(e, "op", "==");
        if (op == "==" || op == "!=" || op == ">" || op == ">=" || op == "<" || op == "<=") {
            return "(" + argOrDefault(e, "a", "0") + " " + op + " " + argOrDefault(e, "b", "0") + ")";
        }
    }
    if (k == "logic.and" || k == "logic.or") {
        return "(" + argOrDefault(e, "a", "true") + (k == "logic.and" ? " && " : " || ") + argOrDefault(e, "b", "true") + ")";
    }
    if (k == "logic.not") return "!" + argOrDefault(e, "a", "false");
    if (k == "math.op") {
        auto op = opLiteral(e, "op", "+");
        if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%") {
            return "(" + argOrDefault(e, "a", "0") + " " + op + " " + argOrDefault(e, "b", "0") + ")";
        }
    }
    if (k == "text.concat") return "(" + argOrDefault(e, "a", "\"\"") + " .. " + argOrDefault(e, "b", "\"\"") + ")";
    return k + "(" + fmtArgs(e.args, findBlockDef(k)) + ")";
}

struct Words {
    char const* when;
    char const* iff;
    char const* elseKw;
    char const* repeat;
    char const* whileKw;
    char const* maxKw;
    char const* forever;
    char const* setting;
};

Words words(bool es) {
    if (es) return {"cuando", "si", "si_no", "repetir", "mientras", "max", "siempre", "ajuste"};
    return {"when", "if", "else", "repeat", "while", "max", "forever", "setting"};
}

void fmtBody(std::vector<BlockNode> const& body, int indent, Words const& w, std::ostringstream& out);

void fmtStmt(BlockNode const& b, int indent, Words const& w, std::ostringstream& out) {
    std::string pad(static_cast<size_t>(indent) * 2, ' ');
    auto in = [&](char const* name, char const* fb) {
        auto it = b.inputs.find(name);
        return it == b.inputs.end() ? std::string(fb) : fmtExpr(it->second);
    };
    auto const& k = b.kind;
    if (k == "control.if") {
        out << pad << w.iff << " " << in("condition", "true") << " {\n";
        fmtBody(b.body, indent + 1, w, out);
        if (!b.elseBody.empty()) {
            out << pad << "} " << w.elseKw << " {\n";
            fmtBody(b.elseBody, indent + 1, w, out);
        }
        out << pad << "}\n";
        return;
    }
    if (k == "control.repeat") {
        out << pad << w.repeat << " " << in("count", "1") << " {\n";
        fmtBody(b.body, indent + 1, w, out);
        out << pad << "}\n";
        return;
    }
    if (k == "control.while_bounded") {
        out << pad << w.whileKw << " " << in("condition", "false") << " " << w.maxKw << " " << in("max_iter", "32") << " {\n";
        fmtBody(b.body, indent + 1, w, out);
        out << pad << "}\n";
        return;
    }
    if (k == "control.forever") {
        out << pad << w.forever << " {\n";
        fmtBody(b.body, indent + 1, w, out);
        out << pad << "}\n";
        return;
    }
    if (k == "data.set_var" || k == "data.inc_var") {
        auto it = b.inputs.find("name");
        if (it != b.inputs.end() && !it->second.isBlock && isIdent(it->second.literal)) {
            char const* valName = k == "data.set_var" ? "value" : "delta";
            out << pad << "$" << it->second.literal << (k == "data.set_var" ? " = " : " += ")
                << in(valName, "0") << "\n";
            return;
        }
    }
    auto const* def = findBlockDef(k);
    out << pad << k << "(" << fmtArgs(b.inputs, def) << ")";
    if (def && def->shape == BlockShape::CBlock) {
        out << " {\n";
        fmtBody(b.body, indent + 1, w, out);
        if (!b.elseBody.empty()) {
            out << pad << "} " << w.elseKw << " {\n";
            fmtBody(b.elseBody, indent + 1, w, out);
        }
        out << pad << "}";
    }
    out << "\n";
}

void fmtBody(std::vector<BlockNode> const& body, int indent, Words const& w, std::ostringstream& out) {
    for (auto const& b : body) fmtStmt(b, indent, w, out);
}

std::string fmtNum(double v) {
    if (!std::isfinite(v)) return "0";
    double r = std::round(v);
    if (std::fabs(v - r) < 1e-9 && std::fabs(r) < 9e15) return std::to_string(static_cast<long long>(r));
    std::ostringstream o;
    o.precision(10);
    o << v;
    return o.str();
}

std::string settingDefaultLiteral(ModSettingDef const& s) {
    if (s.type == "number" || s.type == "slider") {
        return isNumberLiteral(s.defaultValue) ? s.defaultValue : "0";
    }
    if (s.type == "bool") return (s.defaultValue == "true" || s.defaultValue == "1") ? "true" : "false";
    return quote(s.defaultValue);
}

// ──────────────────────────────── Lexer ─────────────────────────────────

enum class Tok { End, Ident, Number, String, Sym };

struct Token {
    Tok type = Tok::End;
    std::string text;
    int line = 1;
    int col = 1;
};

struct ParseError {
    std::string message;
    int line = 0;
    int col = 0;
};

class Lexer {
public:
    explicit Lexer(std::string_view src, bool es = true) : m_src(src), m_es(es) {}

    bool run(std::vector<Token>& out, ParseError& err) {
        while (true) {
            skipSpace();
            Token t;
            t.line = m_line;
            t.col = m_col;
            if (m_pos >= m_src.size()) {
                t.type = Tok::End;
                out.push_back(t);
                return true;
            }
            char c = m_src[m_pos];
            if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                t.type = Tok::Ident;
                while (m_pos < m_src.size()) {
                    char d = m_src[m_pos];
                    if (std::isalnum(static_cast<unsigned char>(d)) || d == '_' || d == '.') {
                        // "a..b" is concat, never part of an identifier
                        if (d == '.' && m_pos + 1 < m_src.size() && m_src[m_pos + 1] == '.') break;
                        t.text.push_back(d);
                        advance();
                    } else {
                        break;
                    }
                }
                out.push_back(std::move(t));
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(c))
                || (c == '.' && m_pos + 1 < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos + 1])))) {
                t.type = Tok::Number;
                while (m_pos < m_src.size()) {
                    char d = m_src[m_pos];
                    if (d == '.' && m_pos + 1 < m_src.size() && m_src[m_pos + 1] == '.') break;
                    if (std::isdigit(static_cast<unsigned char>(d)) || d == '.') {
                        t.text.push_back(d);
                        advance();
                    } else if ((d == 'e' || d == 'E') && !t.text.empty()) {
                        t.text.push_back(d);
                        advance();
                        if (m_pos < m_src.size() && (m_src[m_pos] == '+' || m_src[m_pos] == '-')) {
                            t.text.push_back(m_src[m_pos]);
                            advance();
                        }
                    } else {
                        break;
                    }
                }
                if (!isNumberLiteral(t.text)) {
                    err = {(m_es ? std::string("Numero invalido: ") : std::string("Invalid number: ")) + t.text, t.line, t.col};
                    return false;
                }
                out.push_back(std::move(t));
                continue;
            }
            if (c == '"' || c == '\'') {
                char q = c;
                advance();
                t.type = Tok::String;
                bool closed = false;
                while (m_pos < m_src.size()) {
                    char d = m_src[m_pos];
                    if (d == q) { advance(); closed = true; break; }
                    if (d == '\n') break;
                    if (d == '\\' && m_pos + 1 < m_src.size()) {
                        advance();
                        char e = m_src[m_pos];
                        advance();
                        switch (e) {
                            case 'n': t.text.push_back('\n'); break;
                            case 't': t.text.push_back('\t'); break;
                            case 'r': t.text.push_back('\r'); break;
                            case 'u': {
                                unsigned code = 0;
                                int n = 0;
                                while (n < 4 && m_pos < m_src.size() && std::isxdigit(static_cast<unsigned char>(m_src[m_pos]))) {
                                    char h = m_src[m_pos];
                                    code = code * 16 + static_cast<unsigned>(std::isdigit(static_cast<unsigned char>(h)) ? h - '0' : (std::tolower(h) - 'a' + 10));
                                    advance();
                                    ++n;
                                }
                                if (code < 0x80) t.text.push_back(static_cast<char>(code));
                                else if (code < 0x800) {
                                    t.text.push_back(static_cast<char>(0xC0 | (code >> 6)));
                                    t.text.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                                } else {
                                    t.text.push_back(static_cast<char>(0xE0 | (code >> 12)));
                                    t.text.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                                    t.text.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                                }
                                break;
                            }
                            default: t.text.push_back(e); break;
                        }
                        continue;
                    }
                    t.text.push_back(d);
                    advance();
                }
                if (!closed) {
                    err = {m_es ? "Texto sin cerrar (falta la comilla)" : "Unterminated string (missing quote)", t.line, t.col};
                    return false;
                }
                out.push_back(std::move(t));
                continue;
            }
            static char const* const kTwo[] = {"==", "!=", ">=", "<=", "&&", "||", "..", "+="};
            bool matched = false;
            for (char const* two : kTwo) {
                if (m_src.substr(m_pos, 2) == two) {
                    t.type = Tok::Sym;
                    t.text = two;
                    advance();
                    advance();
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                if (std::string_view("{}()[],:$@!<>+-*/%=;").find(c) == std::string_view::npos) {
                    err = {(m_es ? std::string("Caracter inesperado: '") : std::string("Unexpected character: '")) + c + "'", t.line, t.col};
                    return false;
                }
                t.type = Tok::Sym;
                t.text = std::string(1, c);
                advance();
            }
            out.push_back(std::move(t));
        }
    }

private:
    std::string_view m_src;
    bool m_es = true;
    size_t m_pos = 0;
    int m_line = 1;
    int m_col = 1;

    void advance() {
        if (m_pos < m_src.size()) {
            if (m_src[m_pos] == '\n') { ++m_line; m_col = 1; }
            else ++m_col;
            ++m_pos;
        }
    }

    void skipSpace() {
        while (m_pos < m_src.size()) {
            char c = m_src[m_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ';') { advance(); continue; }
            if (c == '/' && m_pos + 1 < m_src.size() && m_src[m_pos + 1] == '/') {
                while (m_pos < m_src.size() && m_src[m_pos] != '\n') advance();
                continue;
            }
            // UTF-8 BOM
            if (static_cast<unsigned char>(c) == 0xEF && m_pos + 2 < m_src.size()) { advance(); advance(); advance(); continue; }
            break;
        }
    }
};

// ──────────────────────────────── Parser ────────────────────────────────

bool kw(Token const& t, std::initializer_list<char const*> names) {
    if (t.type != Tok::Ident) return false;
    for (char const* n : names) if (t.text == n) return true;
    return false;
}

class Parser {
public:
    explicit Parser(std::vector<Token> toks, bool es = true) : m_t(std::move(toks)), m_es(es) {}

    bool parseFile(PmodDocument& doc, ParseError& err) {
        if (kw(peek(), {"mod"})) {
            next();
            if (peek().type == Tok::String) doc.manifest.name = next().text;
            if (!expectSym("{")) {
                err = m_err;
                return false;
            }
            while (!m_hasErr && !isSym("}")) {
                if (peek().type == Tok::End) {
                    fail(m_es ? "Falta '}' para cerrar el mod" : "Missing '}' to close mod");
                    break;
                }
                parseTopItem(doc);
            }
            if (!m_hasErr) next();
        }
        while (!m_hasErr && peek().type != Tok::End) {
            if (++m_parsedBlocks > AstLimits::kMaxBlocks + AstLimits::kMaxLooseBlocks) {
                fail(m_es ? "Demasiados bloques" : "Too many blocks");
                break;
            }
            parseTopItem(doc);
        }
        if (m_hasErr) {
            err = m_err;
            return false;
        }
        return true;
    }

private:
    std::vector<Token> m_t;
    bool m_es = true;
    size_t m_i = 0;
    int m_depth = 0;
    std::size_t m_parsedBlocks = 0;
    bool m_hasErr = false;
    ParseError m_err;

    Token const& peek(size_t off = 0) const {
        size_t idx = std::min(m_i + off, m_t.size() - 1);
        return m_t[idx];
    }
    Token const& next() {
        Token const& t = m_t[std::min(m_i, m_t.size() - 1)];
        if (m_i < m_t.size() - 1) ++m_i;
        return t;
    }
    bool isSym(char const* s, size_t off = 0) const { return peek(off).type == Tok::Sym && peek(off).text == s; }

    void fail(std::string msg, int line = -1, int col = -1) {
        if (m_hasErr) return;
        auto const& t = peek();
        m_err = ParseError{std::move(msg), line >= 0 ? line : t.line, col >= 0 ? col : t.col};
        m_hasErr = true;
    }
    bool expectSym(char const* s) {
        if (m_hasErr) return false;
        if (!isSym(s)) {
            std::string got = peek().type == Tok::End
                ? (m_es ? "fin del codigo" : "end of code")
                : ("'" + peek().text + "'");
            fail((m_es ? std::string("Se esperaba '") : std::string("Expected '"))
                + s + (m_es ? "' pero hay " : "' but found ") + got);
            return false;
        }
        next();
        return true;
    }
    std::string expectIdent(char const* what) {
        if (m_hasErr) return {};
        if (peek().type != Tok::Ident) {
            fail((m_es ? std::string("Se esperaba ") : std::string("Expected ")) + what);
            return {};
        }
        return next().text;
    }
    std::string expectString(char const* what) {
        if (m_hasErr) return {};
        if (peek().type != Tok::String && peek().type != Tok::Ident && peek().type != Tok::Number) {
            fail((m_es ? std::string("Se esperaba ") : std::string("Expected ")) + what);
            return {};
        }
        return next().text;
    }

    void parseTopItem(PmodDocument& doc) {
        if (m_hasErr) return;
        auto const& t = peek();
        if (kw(t, {"when", "cuando", "on"})) {
            next();
            auto hat = parseHat();
            if (!m_hasErr) doc.scripts.push_back(std::move(hat));
            return;
        }
        if (kw(t, {"setting", "ajuste"})) { next(); parseSetting(doc); return; }
        if (kw(t, {"id"})) { next(); auto v = expectString(m_es ? "un id" : "an id"); if (!m_hasErr) doc.manifest.id = sanitizeModId(v); return; }
        if (kw(t, {"name", "nombre"})) { next(); auto v = expectString(m_es ? "un nombre" : "a name"); if (!m_hasErr) doc.manifest.name = std::move(v); return; }
        if (kw(t, {"version"})) { next(); auto v = expectString(m_es ? "una version" : "a version"); if (!m_hasErr) doc.manifest.version = std::move(v); return; }
        if (kw(t, {"author", "autor"})) { next(); auto v = expectString(m_es ? "un autor" : "an author"); if (!m_hasErr) doc.manifest.author = std::move(v); return; }
        if (kw(t, {"tagline", "resumen"})) { next(); auto v = expectString(m_es ? "un resumen" : "a tagline"); if (!m_hasErr) doc.manifest.tagline = std::move(v); return; }
        if (kw(t, {"description", "descripcion"})) { next(); auto v = expectString(m_es ? "una descripcion" : "a description"); if (!m_hasErr) doc.manifest.description = std::move(v); return; }
        if (kw(t, {"category", "categoria"})) { next(); auto v = expectString(m_es ? "una categoria" : "a category"); if (!m_hasErr) doc.manifest.category = std::move(v); return; }
        if (kw(t, {"remix"})) { next(); auto v = parseLiteralValue(); if (!m_hasErr) doc.manifest.allowRemix = v.literal == "true"; return; }
        if (kw(t, {"tags", "etiquetas"})) {
            next();
            auto list = parseList();
            if (m_hasErr) return;
            doc.manifest.tags.clear();
            for (auto& v : list) if (!v.empty() && doc.manifest.tags.size() < 8) doc.manifest.tags.push_back(v);
            return;
        }
        fail((m_es ? std::string("Se esperaba 'cuando'/'when', 'ajuste'/'setting' o un dato del mod, pero hay '")
                   : std::string("Expected 'when'/'cuando', 'setting'/'ajuste' or mod metadata, but found '")) + t.text + "'");
    }

    std::vector<std::string> parseList() {
        std::vector<std::string> out;
        if (!expectSym("[")) return out;
        while (!m_hasErr && !isSym("]")) {
            auto v = parseLiteralValue();
            if (m_hasErr) return out;
            out.push_back(std::move(v.literal));
            if (isSym(",")) next();
            else if (!isSym("]")) { fail(m_es ? "Se esperaba ',' o ']'" : "Expected ',' or ']'"); return out; }
        }
        if (!m_hasErr) next();
        return out;
    }

    ExprNode parseLiteralValue() {
        if (m_hasErr) return {};
        bool neg = false;
        if (isSym("-")) { next(); neg = true; }
        auto const& t = peek();
        if (t.type == Tok::Number) { auto v = next().text; return ExprNode::makeLiteral(neg ? "-" + v : v, ValueKind::Number); }
        if (neg) { fail(m_es ? "Se esperaba un numero despues de '-'" : "Expected a number after '-'"); return {}; }
        if (t.type == Tok::String) return ExprNode::makeLiteral(next().text, ValueKind::Text);
        if (kw(t, {"true", "verdadero", "si"})) { next(); return ExprNode::makeLiteral("true", ValueKind::Bool); }
        if (kw(t, {"false", "falso"})) { next(); return ExprNode::makeLiteral("false", ValueKind::Bool); }
        if (t.type == Tok::Ident) return ExprNode::makeLiteral(next().text, ValueKind::Text);
        fail(m_es ? "Se esperaba un valor" : "Expected a value");
        return {};
    }

    void parseSetting(PmodDocument& doc) {
        if (m_hasErr) return;
        ModSettingDef s;
        s.key = expectIdent(m_es ? "el nombre del ajuste" : "the setting name");
        if (m_hasErr) return;
        s.label = s.key;
        s.type = "number";
        if (isSym(":")) {
            next();
            s.type = expectIdent(m_es ? "el tipo (number, slider, bool, text, color, choice)"
                                      : "the type (number, slider, bool, text, color, choice)");
            if (m_hasErr) return;
        }
        if (isSym("=")) {
            next();
            auto v = parseLiteralValue();
            if (m_hasErr) return;
            s.defaultValue = std::move(v.literal);
        }
        if (isSym("(")) {
            next();
            while (!m_hasErr && !isSym(")")) {
                auto key = expectIdent(m_es ? "una opcion del ajuste" : "a setting option");
                if (!expectSym(":")) return;
                if (key == "options" || key == "opciones") {
                    s.options = parseList();
                    if (m_hasErr) return;
                } else {
                    auto v = parseLiteralValue();
                    if (m_hasErr) return;
                    if (key == "label" || key == "etiqueta") s.label = v.literal;
                    else if (key == "min") s.minVal = std::strtod(v.literal.c_str(), nullptr);
                    else if (key == "max") s.maxVal = std::strtod(v.literal.c_str(), nullptr);
                    else if (key == "step" || key == "paso") s.step = std::max(0.0, std::strtod(v.literal.c_str(), nullptr));
                    else if (key == "desc" || key == "description" || key == "descripcion") s.description = v.literal;
                    else if (key == "editable") s.userEditable = v.literal == "true";
                    else { fail((m_es ? std::string("Opcion de ajuste desconocida: ") : std::string("Unknown setting option: ")) + key); return; }
                }
                if (isSym(",")) next();
                else if (!isSym(")")) { fail(m_es ? "Se esperaba ',' o ')'" : "Expected ',' or ')'"); return; }
            }
            if (!m_hasErr) next();
        }
        static char const* const kTypes[] = {"number", "slider", "bool", "text", "color", "choice"};
        bool okType = false;
        for (auto const* ty : kTypes) okType = okType || s.type == ty;
        if (!okType) { fail((m_es ? std::string("Tipo de ajuste desconocido: ") : std::string("Unknown setting type: ")) + s.type); return; }
        for (auto const& o : doc.settings) {
            if (o.key == s.key) { fail((m_es ? std::string("Ajuste repetido: ") : std::string("Duplicate setting: ")) + s.key); return; }
        }
        if (doc.settings.size() >= AstLimits::kMaxSettings) { fail(m_es ? "Maximo de 32 ajustes" : "Max 32 settings"); return; }
        doc.settings.push_back(std::move(s));
    }

    BlockNode parseHat() {
        if (m_hasErr) return {};
        int line = peek().line;
        BlockNode hat;
        hat.kind = expectIdent(m_es ? "un evento (ej. event.mod_loaded)" : "an event (e.g. event.mod_loaded)");
        if (m_hasErr) return {};
        auto const* def = findBlockDef(hat.kind);
        if (!def) { fail((m_es ? std::string("Evento desconocido: ") : std::string("Unknown event: ")) + hat.kind, line, 0); return {}; }
        if (def->shape != BlockShape::Hat) {
            fail(hat.kind + (m_es ? " no es un evento (usa un bloque event.*)" : " is not an event (use an event.* block)"), line, 0);
            return {};
        }
        if (isSym("(")) hat.inputs = parseArgs(def);
        if (m_hasErr) return {};
        hat.body = parseBlockBody();
        return hat;
    }

    std::vector<BlockNode> parseBlockBody() {
        std::vector<BlockNode> out;
        if (!expectSym("{")) return out;
        if (++m_depth > static_cast<int>(AstLimits::kMaxBlockDepth)) {
            fail(m_es ? "Demasiados bloques anidados" : "Too many nested blocks");
            return out;
        }
        while (!m_hasErr && !isSym("}")) {
            if (peek().type == Tok::End) { fail(m_es ? "Falta '}'" : "Missing '}'"); return out; }
            if (++m_parsedBlocks > AstLimits::kMaxBlocks + AstLimits::kMaxLooseBlocks) {
                fail(m_es ? "Demasiados bloques" : "Too many blocks");
                return out;
            }
            auto stmt = parseStatement();
            if (m_hasErr) return out;
            out.push_back(std::move(stmt));
        }
        if (!m_hasErr) next();
        --m_depth;
        return out;
    }

    BlockNode makeStmt(char const* kind) {
        BlockNode b;
        b.kind = kind;
        return b;
    }

    void parseElse(BlockNode& b) {
        if (m_hasErr || !kw(peek(), {"else", "si_no", "sino"})) return;
        if (++m_depth > 64) {
            fail(m_es ? "Expresion demasiado profunda" : "Expression too deep");
            --m_depth;
            return;
        }
        next();
        if (kw(peek(), {"if", "si"})) {
            auto stmt = parseStatement();
            if (!m_hasErr) b.elseBody.push_back(std::move(stmt));
        } else {
            b.elseBody = parseBlockBody();
        }
        --m_depth;
    }

    BlockNode parseStatement() {
        if (m_hasErr) return {};
        auto const& t = peek();
        if (kw(t, {"if", "si"})) {
            next();
            auto b = makeStmt("control.if");
            b.inputs["condition"] = parseExpr(0);
            if (m_hasErr) return {};
            b.body = parseBlockBody();
            if (m_hasErr) return {};
            parseElse(b);
            return b;
        }
        if (kw(t, {"repeat", "repetir"})) {
            next();
            auto b = makeStmt("control.repeat");
            b.inputs["count"] = parseExpr(0);
            if (m_hasErr) return {};
            b.body = parseBlockBody();
            return b;
        }
        if (kw(t, {"while", "mientras"})) {
            next();
            auto b = makeStmt("control.while_bounded");
            b.inputs["condition"] = parseExpr(0);
            if (m_hasErr) return {};
            if (kw(peek(), {"max"})) {
                next();
                b.inputs["max_iter"] = parseExpr(0);
                if (m_hasErr) return {};
            } else {
                b.inputs["max_iter"] = ExprNode::makeLiteral("32", ValueKind::Number);
            }
            b.body = parseBlockBody();
            return b;
        }
        if (kw(t, {"forever", "siempre"})) {
            next();
            auto b = makeStmt("control.forever");
            b.body = parseBlockBody();
            return b;
        }
        if (isSym("$")) {
            next();
            auto name = expectIdent(m_es ? "el nombre de la variable" : "the variable name");
            if (m_hasErr) return {};
            bool inc = false;
            if (isSym("+=")) { next(); inc = true; }
            else if (!expectSym("=")) return {};
            auto b = makeStmt(inc ? "data.inc_var" : "data.set_var");
            b.inputs["name"] = ExprNode::makeLiteral(name, ValueKind::Text);
            b.inputs[inc ? "delta" : "value"] = parseExpr(0);
            return b;
        }
        int line = t.line;
        int col = t.col;
        auto kind = expectIdent(m_es ? "un bloque (ej. ui.notify(...))" : "a block (e.g. ui.notify(...))");
        if (m_hasErr) return {};
        auto const* def = findBlockDef(kind);
        if (!def) { fail((m_es ? std::string("Bloque desconocido: ") : std::string("Unknown block: ")) + kind, line, col); return {}; }
        if (def->shape == BlockShape::Hat) { fail(kind + (m_es ? " es un evento: usalo con 'cuando'/'when'" : " is an event: use it with 'when'/'cuando'"), line, col); return {}; }
        if (isExpressionShape(def->shape)) { fail(kind + (m_es ? " devuelve un valor; conectalo a un parametro" : " returns a value; wire it into a parameter"), line, col); return {}; }
        BlockNode b;
        b.kind = kind;
        if (isSym("(")) b.inputs = parseArgs(def);
        if (m_hasErr) return {};
        if (def->shape == BlockShape::CBlock) {
            if (isSym("{")) b.body = parseBlockBody();
            if (m_hasErr) return {};
            parseElse(b);
        }
        return b;
    }

    std::map<std::string, ExprNode> parseArgs(BlockDef const* def) {
        std::map<std::string, ExprNode> args;
        if (!expectSym("(")) return args;
        while (!m_hasErr && !isSym(")")) {
            int line = peek().line;
            int col = peek().col;
            auto name = expectIdent(m_es ? "el nombre de un parametro" : "a parameter name");
            if (!expectSym(":")) return args;
            auto value = parseExpr(0);
            if (m_hasErr) return args;
            if (def) {
                BlockParamSpec const* spec = nullptr;
                for (auto const& p : def->params) if (p.name == name) spec = &p;
                if (!spec) {
                    std::string valid;
                    for (auto const& p : def->params) valid += (valid.empty() ? "" : ", ") + p.name;
                    fail((m_es ? std::string("Parametro '") : std::string("Parameter '")) + name
                        + (m_es ? "' no existe en " : "' does not exist on ") + def->kind
                        + (valid.empty() ? (m_es ? " (no tiene parametros)" : " (has no parameters)")
                                         : (m_es ? " (validos: " : " (valid: ") + valid + ")"), line, col);
                    return args;
                }
                // Text params keep numbers as text so "007" survives the round trip.
                if (!value.isBlock && value.literalKind == ValueKind::Number && spec->kind == ValueKind::Text) {
                    value.literalKind = ValueKind::Text;
                }
            }
            if (args.count(name)) { fail((m_es ? std::string("Parametro repetido: ") : std::string("Duplicate parameter: ")) + name, line, col); return args; }
            args[name] = std::move(value);
            if (isSym(",")) next();
            else if (!isSym(")")) { fail(m_es ? "Se esperaba ',' o ')'" : "Expected ',' or ')'"); return args; }
        }
        if (!m_hasErr) next();
        return args;
    }

    // precedence: 0 ||, 1 &&, 2 comparisons, 3 .., 4 + -, 5 * / %
    ExprNode parseExpr(int level) {
        if (m_hasErr) return {};
        if (++m_depth > 64) { fail(m_es ? "Expresion demasiado profunda" : "Expression too deep"); return {}; }
        ExprNode out = parseLevel(level);
        --m_depth;
        return out;
    }

    ExprNode parseLevel(int level) {
        if (m_hasErr) return {};
        if (level >= 6) return parseUnary();
        ExprNode lhs = parseLevel(level + 1);
        while (!m_hasErr) {
            auto const& t = peek();
            std::string op;
            if (level == 0 && (isSym("||") || kw(t, {"or", "o"}))) op = "||";
            else if (level == 1 && (isSym("&&") || kw(t, {"and", "y"}))) op = "&&";
            else if (level == 2 && t.type == Tok::Sym && (t.text == "==" || t.text == "!=" || t.text == ">" || t.text == ">=" || t.text == "<" || t.text == "<=")) op = t.text;
            else if (level == 3 && isSym("..")) op = "..";
            else if (level == 4 && t.type == Tok::Sym && (t.text == "+" || t.text == "-")) op = t.text;
            else if (level == 5 && t.type == Tok::Sym && (t.text == "*" || t.text == "/" || t.text == "%")) op = t.text;
            if (op.empty()) return lhs;
            next();
            ExprNode rhs = parseLevel(level + 1);
            if (m_hasErr) return {};
            if (op == "||" || op == "&&") {
                lhs = ExprNode::makeCall(op == "&&" ? "logic.and" : "logic.or", {{"a", std::move(lhs)}, {"b", std::move(rhs)}});
            } else if (level == 2) {
                lhs = ExprNode::makeCall("logic.compare", {{"a", std::move(lhs)}, {"op", ExprNode::makeLiteral(op)}, {"b", std::move(rhs)}});
                if (level == 2) return lhs; // comparisons do not chain
            } else if (op == "..") {
                lhs = ExprNode::makeCall("text.concat", {{"a", std::move(lhs)}, {"b", std::move(rhs)}});
            } else {
                lhs = ExprNode::makeCall("math.op", {{"a", std::move(lhs)}, {"op", ExprNode::makeLiteral(op)}, {"b", std::move(rhs)}});
            }
        }
        return {};
    }

    ExprNode parseUnary() {
        if (m_hasErr) return {};
        if (++m_depth > 64) {
            fail(m_es ? "Expresion demasiado profunda" : "Expression too deep");
            return {};
        }
        ExprNode out;
        if (isSym("!") || kw(peek(), {"not", "no"})) {
            next();
            out = ExprNode::makeCall("logic.not", {{"a", parseUnary()}});
        } else if (isSym("-")) {
            next();
            if (peek().type == Tok::Number) out = ExprNode::makeLiteral("-" + next().text, ValueKind::Number);
            else out = ExprNode::makeCall("math.op", {
                {"a", ExprNode::makeLiteral("0", ValueKind::Number)}, {"op", ExprNode::makeLiteral("-")}, {"b", parseUnary()}});
        } else {
            out = parsePrimary();
        }
        --m_depth;
        return out;
    }

    ExprNode parsePrimary() {
        if (m_hasErr) return {};
        auto const& t = peek();
        if (isSym("(")) {
            next();
            ExprNode e = parseExpr(0);
            if (!expectSym(")")) return {};
            return e;
        }
        if (isSym("$")) {
            next();
            auto name = expectIdent(m_es ? "el nombre de la variable" : "the variable name");
            if (m_hasErr) return {};
            return ExprNode::makeCall("data.get_var", {{"name", ExprNode::makeLiteral(name)}});
        }
        if (isSym("@")) {
            next();
            auto key = expectIdent(m_es ? "el nombre del ajuste" : "the setting name");
            if (m_hasErr) return {};
            return ExprNode::makeCall("data.get_setting", {{"key", ExprNode::makeLiteral(key)}});
        }
        if (t.type == Tok::Number) return ExprNode::makeLiteral(next().text, ValueKind::Number);
        if (t.type == Tok::String) return ExprNode::makeLiteral(next().text, ValueKind::Text);
        if (kw(t, {"true", "verdadero"})) { next(); return ExprNode::makeLiteral("true", ValueKind::Bool); }
        if (kw(t, {"false", "falso"})) { next(); return ExprNode::makeLiteral("false", ValueKind::Bool); }
        if (t.type == Tok::Ident) {
            int line = t.line;
            int col = t.col;
            auto kind = next().text;
            auto const* def = findBlockDef(kind);
            if (!def) { fail((m_es ? std::string("Bloque de valor desconocido: ") : std::string("Unknown value block: ")) + kind, line, col); return {}; }
            if (!isExpressionShape(def->shape)) { fail(kind + (m_es ? " no devuelve un valor" : " does not return a value"), line, col); return {}; }
            ExprNode e;
            e.isBlock = true;
            e.blockKind = kind;
            if (isSym("(")) e.args = parseArgs(def);
            return e;
        }
        fail(m_es ? "Se esperaba un valor" : "Expected a value");
        return {};
    }
};

// Copies ids/positions from the previous document so applying code keeps the canvas layout.
void inheritExpr(ExprNode& now, ExprNode const* before) {
    if (!now.isBlock || !before || !before->isBlock || before->blockKind != now.blockKind) return;
    now.x = before->x;
    now.y = before->y;
    for (auto& [k, v] : now.args) {
        auto it = before->args.find(k);
        inheritExpr(v, it == before->args.end() ? nullptr : &it->second);
    }
}

void inheritBlocks(std::vector<BlockNode>& now, std::vector<BlockNode> const* before) {
    for (size_t i = 0; i < now.size(); ++i) {
        auto& b = now[i];
        BlockNode const* old = (before && i < before->size() && (*before)[i].kind == b.kind) ? &(*before)[i] : nullptr;
        if (old) {
            b.id = old->id;
            b.x = old->x;
            b.y = old->y;
            for (auto& [k, v] : b.inputs) {
                auto it = old->inputs.find(k);
                inheritExpr(v, it == old->inputs.end() ? nullptr : &it->second);
            }
        }
        if (b.id.empty()) b.id = generateBlockId();
        inheritBlocks(b.body, old ? &old->body : nullptr);
        inheritBlocks(b.elseBody, old ? &old->elseBody : nullptr);
    }
}

void ensureUniqueIds(std::vector<BlockNode>& list, std::set<std::string>& seen) {
    for (auto& b : list) {
        if (b.id.empty() || !seen.insert(b.id).second) {
            b.id = generateBlockId();
            seen.insert(b.id);
        }
        ensureUniqueIds(b.body, seen);
        ensureUniqueIds(b.elseBody, seen);
    }
}

} // namespace

std::string formatPaiLang(PmodDocument const& doc, bool spanish) {
    auto w = words(spanish);
    std::ostringstream out;
    out << "// PaiLang - " << (spanish ? "edita y vuelve a importar en PaiForge" : "edit and import back into PaiForge") << "\n";
    out << "mod " << quote(doc.manifest.name) << " {\n";
    out << "  id " << quote(doc.manifest.id) << "\n";
    out << "  version " << quote(doc.manifest.version) << "\n";
    if (!doc.manifest.author.empty()) out << "  " << (spanish ? "autor " : "author ") << quote(doc.manifest.author) << "\n";
    if (!doc.manifest.tagline.empty()) out << "  " << (spanish ? "resumen " : "tagline ") << quote(doc.manifest.tagline) << "\n";
    if (!doc.manifest.description.empty()) out << "  " << (spanish ? "descripcion " : "description ") << quote(doc.manifest.description) << "\n";
    out << "  " << (spanish ? "categoria " : "category ") << quote(doc.manifest.category) << "\n";
    if (!doc.manifest.tags.empty()) {
        out << "  " << (spanish ? "etiquetas [" : "tags [");
        for (size_t i = 0; i < doc.manifest.tags.size(); ++i) out << (i ? ", " : "") << quote(doc.manifest.tags[i]);
        out << "]\n";
    }
    if (!doc.manifest.allowRemix) out << "  remix false\n";

    if (!doc.settings.empty()) out << "\n";
    for (auto const& s : doc.settings) {
        out << "  " << w.setting << " " << (isIdent(s.key) ? s.key : "ajuste") << ": " << s.type << " = " << settingDefaultLiteral(s);
        std::vector<std::string> opts;
        if (s.label != s.key) opts.push_back("label: " + quote(s.label));
        if (s.type == "number" || s.type == "slider") {
            opts.push_back("min: " + fmtNum(s.minVal));
            opts.push_back("max: " + fmtNum(s.maxVal));
            if (s.step > 0.0) opts.push_back("step: " + fmtNum(s.step));
        }
        if (!s.options.empty()) {
            std::string list = "options: [";
            for (size_t i = 0; i < s.options.size(); ++i) list += (i ? ", " : "") + quote(s.options[i]);
            opts.push_back(list + "]");
        }
        if (!s.description.empty()) opts.push_back("desc: " + quote(s.description));
        if (!s.userEditable) opts.push_back("editable: false");
        if (!opts.empty()) {
            out << " (";
            for (size_t i = 0; i < opts.size(); ++i) out << (i ? ", " : "") << opts[i];
            out << ")";
        }
        out << "\n";
    }

    for (auto const& hat : doc.scripts) {
        out << "\n  " << w.when << " " << hat.kind;
        if (!hat.inputs.empty()) out << "(" << fmtArgs(hat.inputs, findBlockDef(hat.kind)) << ")";
        out << " {\n";
        fmtBody(hat.body, 2, w, out);
        out << "  }\n";
    }
    out << "}\n";
    return out.str();
}

PmodParseResult parsePaiLang(std::string_view source, PmodDocument const* base, bool spanish) {
    PmodParseResult res;
    if (source.size() > AstLimits::kMaxSourceBytes) {
        res.error = spanish ? "El codigo es demasiado grande" : "Code is too large";
        return res;
    }
    std::vector<Token> toks;
    ParseError err;
    Lexer lexer(source, spanish);
    if (!lexer.run(toks, err)) {
        res.error = err.message;
        res.errorLine = err.line;
        res.errorColumn = err.col;
        return res;
    }

    PmodDocument doc;
    if (base) {
        doc.manifest = base->manifest;
        doc.assets = base->assets;
        doc.workspace = base->workspace;
    }
    if (doc.manifest.name.empty()) doc.manifest.name = "Mod PaiLang";

    Parser parser(std::move(toks), spanish);
    if (!parser.parseFile(doc, err)) {
        res.error = err.message;
        res.errorLine = err.line;
        res.errorColumn = err.col;
        return res;
    }
    if (doc.manifest.id.empty()) doc.manifest.id = sanitizeModId(doc.manifest.name);

    // Keep canvas layout of the previous version where the structure matches.
    if (base) {
        std::vector<BlockNode> const& oldScripts = base->scripts;
        for (size_t i = 0; i < doc.scripts.size(); ++i) {
            auto& hat = doc.scripts[i];
            BlockNode const* old = (i < oldScripts.size() && oldScripts[i].kind == hat.kind) ? &oldScripts[i] : nullptr;
            if (old) {
                hat.id = old->id;
                hat.x = old->x;
                hat.y = old->y;
            }
            inheritBlocks(hat.body, old ? &old->body : nullptr);
        }
        for (auto& s : doc.settings) {
            for (auto const& o : base->settings) {
                if (o.key == s.key) { s.x = o.x; s.y = o.y; }
            }
        }
    }
    std::set<std::string> seen;
    for (auto& hat : doc.scripts) {
        if (hat.id.empty() || !seen.insert(hat.id).second) {
            hat.id = generateBlockId();
            seen.insert(hat.id);
        }
        ensureUniqueIds(hat.body, seen);
    }
    // Group colors of scripts that no longer exist are dropped.
    for (auto it = doc.workspace.groupColors.begin(); it != doc.workspace.groupColors.end();) {
        if (!seen.count(it->first)) it = doc.workspace.groupColors.erase(it);
        else ++it;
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

} // namespace paimon::mods
