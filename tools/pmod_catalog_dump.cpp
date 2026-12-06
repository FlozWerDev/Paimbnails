// Dumps the Paimon Mods block catalog as JSON (used to generate the server whitelist and
// the flozwer.org/paimbnails/pmod reference page).
//   g++ -std=c++20 -I src tools/pmod_catalog_dump.cpp src/features/paimon-mods/kernel/PaiBlockCatalog.cpp -o /tmp/dump
#include "features/paimon-mods/kernel/PaiBlockCatalog.hpp"

#include <cstdio>
#include <iostream>
#include <string>

using namespace paimon::mods;

static std::string esc(std::string const& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += static_cast<char>(c); }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += static_cast<char>(c);
    }
    return o + "\"";
}

static char const* shape(BlockShape s) {
    switch (s) {
        case BlockShape::Hat: return "hat";
        case BlockShape::Command: return "command";
        case BlockShape::CBlock: return "container";
        case BlockShape::Reporter: return "reporter";
        case BlockShape::Boolean: return "boolean";
    }
    return "?";
}

static char const* kind(ValueKind k) {
    switch (k) {
        case ValueKind::Any: return "any";
        case ValueKind::Number: return "number";
        case ValueKind::Text: return "text";
        case ValueKind::Bool: return "bool";
        case ValueKind::Color: return "color";
        case ValueKind::Choice: return "choice";
    }
    return "?";
}

int main() {
    std::cout << "{\"categories\":[";
    bool first = true;
    for (auto c : paletteCategories()) {
        auto col = categoryColor(c);
        char hex[8];
        std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", col.r, col.g, col.b);
        std::cout << (first ? "" : ",") << "{\"id\":" << static_cast<int>(c) << ",\"es\":" << esc(std::string(categoryName(c, true)))
                  << ",\"en\":" << esc(std::string(categoryName(c, false))) << ",\"color\":\"" << hex << "\"}";
        first = false;
    }
    std::cout << "],\"blocks\":[";
    first = true;
    for (auto const& d : getBlockCatalog()) {
        std::cout << (first ? "" : ",") << "\n{\"kind\":" << esc(d.kind) << ",\"category\":" << static_cast<int>(d.category)
                  << ",\"shape\":\"" << shape(d.shape) << "\",\"es\":" << esc(d.labelEs) << ",\"en\":" << esc(d.labelEn)
                  << ",\"descEs\":" << esc(d.descEs) << ",\"descEn\":" << esc(d.descEn) << ",\"else\":" << (d.hasElseBody ? "true" : "false")
                  << ",\"caps\":[";
        bool f2 = true;
        for (auto const& c : capabilityNames(d.capabilities)) { std::cout << (f2 ? "" : ",") << esc(c); f2 = false; }
        std::cout << "],\"params\":[";
        f2 = true;
        for (auto const& p : d.params) {
            std::cout << (f2 ? "" : ",") << "{\"name\":" << esc(p.name) << ",\"es\":" << esc(p.labelEs) << ",\"en\":" << esc(p.labelEn)
                      << ",\"kind\":\"" << kind(p.kind) << "\",\"default\":" << esc(p.defaultValue) << ",\"choices\":[";
            bool f3 = true;
            for (auto const& ch : p.choices) { std::cout << (f3 ? "" : ",") << esc(ch); f3 = false; }
            std::cout << "]}";
            f2 = false;
        }
        std::cout << "]}";
        first = false;
    }
    std::cout << "\n]}\n";
    return 0;
}
