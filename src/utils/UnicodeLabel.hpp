#pragma once

#include <Geode/ui/Label.hpp>
#include <Geode/ui/TextInput.hpp>
#include "fonts/ExtendedFonts.hpp"
#include <string>
#include <string_view>
#include <utility>

namespace paimon::ui {

// preserve the requested GD font. Ñ, accents, ¿ and ¡ come from the generated
// extended copy of that font (same style); anything else falls back to chatFont.
// Geode normalizes fallback glyphs to the primary font's line height.
inline geode::Label* createUnicodeLabel(std::string text, geode::ZStringView font = "bigFont.fnt") {
    auto* label = geode::Label::create(std::move(text), font);
    if (label) {
        paimon::fonts::registerExtendedFallback(label, std::string_view(font.c_str()));
        label->registerFont("chatFont.fnt");
    }
    return label;
}

// adds the extended-font + chatFont fallbacks to an existing geode::Label.
inline void enableUnicodeGlyphs(geode::Label* label, std::string_view primaryFont) {
    if (!label) return;
    paimon::fonts::registerExtendedFallback(label, primaryFont);
    label->registerFont("chatFont.fnt");
}

// Builds an allowed-characters filter that always includes Spanish/Latin Unicode letters
// (ñ, Ñ, áéíóú, ÁÉÍÓÚ, ü, Ü, ¿, ¡) on top of the requested Geode CommonFilter.
inline std::string unicodeAllowedChars(geode::CommonFilter filter = geode::CommonFilter::Text) {
    std::string allowed = geode::getCommonFilterAllowedChars(filter);
    static constexpr std::string_view kSpanishPairs =
        "\xC3\xB1\xC3\x91"                         // ñ Ñ
        "\xC3\xA1\xC3\xA9\xC3\xAD\xC3\xB3\xC3\xBA" // á é í ó ú
        "\xC3\x81\xC3\x89\xC3\x8D\xC3\x93\xC3\x9A" // Á É Í Ó Ú
        "\xC3\xBC\xC3\x9C\xC2\xBF\xC2\xA1";        // ü Ü ¿ ¡
    for (std::size_t i = 0; i + 1 < kSpanishPairs.size(); i += 2) {
        auto seq = kSpanishPairs.substr(i, 2);
        if (allowed.find(seq) == std::string::npos) {
            allowed.append(seq);
        }
    }
    return allowed;
}

// Configures a geode::TextInput so Unicode characters like Ñ/ñ and accents can both be
// typed (not stripped by ASCII-only CommonFilter::Any) and rendered (chatFont.fnt fallback).
inline void enableUnicodeTextInput(
    geode::TextInput* input,
    geode::CommonFilter filter = geode::CommonFilter::Text
) {
    if (!input) return;
    input->setFilter(unicodeAllowedChars(filter));
    auto addFallbacks = [](geode::Label* label) {
        if (!label) return;
        if (auto* primary = label->getFont(0)) {
            paimon::fonts::registerExtendedFallback(label, std::string_view(primary->getFontFile().c_str()));
        }
        label->registerFont("chatFont.fnt");
    };
    addFallbacks(input->getContentLabel());
    addFallbacks(input->getPlaceholderLabel());
    addFallbacks(input->getCaptionLabel());
}

} // namespace paimon::ui
