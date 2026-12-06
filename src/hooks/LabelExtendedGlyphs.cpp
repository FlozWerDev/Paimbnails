#include <Geode/Geode.hpp>
#include <Geode/modify/CCLabelBMFont.hpp>

#include "../utils/fonts/ExtendedFonts.hpp"

using namespace geode::prelude;

// bigFont/goldFont have no Ñ, ñ, accented vowels, ¿ or ¡. When a label's text needs
// one of them, switch it to the generated extended copy of the same font. The copy
// keeps every original glyph at the same atlas position, so the label looks identical
// apart from the characters that used to disappear. Text without those characters
// never touches the extended font.
class $modify(PaimonLabelExtendedGlyphs, cocos2d::CCLabelBMFont) {
    bool initWithString(char const* str, char const* fntFile, float width,
        cocos2d::CCTextAlignment alignment, cocos2d::CCPoint imageOffset) {
        if (fntFile && paimon::fonts::isExtendableFont(fntFile) && paimon::fonts::needsExtendedGlyphs(str)) {
            if (auto const* ext = paimon::fonts::extendedFontPath(fntFile)) {
                return CCLabelBMFont::initWithString(str, ext->c_str(), width, alignment, imageOffset);
            }
        }
        return CCLabelBMFont::initWithString(str, fntFile, width, alignment, imageOffset);
    }

    void setString(char const* str, bool needUpdate) {
        if (m_pConfiguration && paimon::fonts::needsExtendedGlyphs(str)
            && paimon::fonts::isExtendableFont(m_sFntFile)) {
            if (auto const* ext = paimon::fonts::extendedFontPath(m_sFntFile)) {
                this->setFntFile(ext->c_str());
            }
        }
        CCLabelBMFont::setString(str, needUpdate);
    }
};
