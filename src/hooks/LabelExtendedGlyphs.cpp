#include <Geode/Geode.hpp>
#include <Geode/modify/CCLabelBMFont.hpp>

#include "../core/RuntimeLifecycle.hpp"
#include "../utils/fonts/ExtendedFonts.hpp"

using namespace geode::prelude;

// bigFont/goldFont have no Ñ, ñ, accented vowels, ¿ or ¡. When a label's text needs
// one of them, switch it to the generated extended copy of the same font. The copy
// keeps every original glyph at the same atlas position, so the label looks identical
// apart from the characters that used to disappear. Text without those characters
// never touches the extended font.
namespace {
bool canLoadExtendedFont(char const* path) {
    if (!path || !*path) return false;
    auto* conf = cocos2d::FNTConfigLoadFile(path);
    if (!conf) return false;
    char const* atlas = conf->getAtlasName();
    if (!atlas || !*atlas) return false;
    return cocos2d::CCTextureCache::get()->addImage(atlas, false) != nullptr;
}
} // namespace

class $modify(PaimonLabelExtendedGlyphs, cocos2d::CCLabelBMFont) {
    bool initWithString(char const* str, char const* fntFile, float width,
        cocos2d::CCTextAlignment alignment, cocos2d::CCPoint imageOffset) {
        if (!paimon::isRuntimeShuttingDown() && str && fntFile
            && paimon::fonts::isExtendableFont(fntFile) && paimon::fonts::needsExtendedGlyphs(str)) {
            if (auto const* ext = paimon::fonts::extendedFontPath(fntFile); ext && canLoadExtendedFont(ext->c_str())) {
                return CCLabelBMFont::initWithString(str, ext->c_str(), width, alignment, imageOffset);
            }
        }
        return CCLabelBMFont::initWithString(str, fntFile, width, alignment, imageOffset);
    }

    void setString(char const* str, bool needUpdate) {
        if (!paimon::isRuntimeShuttingDown() && str && m_pConfiguration && this->getTextureAtlas() != nullptr
            && paimon::fonts::needsExtendedGlyphs(str)
            && paimon::fonts::isExtendableFont(m_sFntFile)) {
            if (auto const* ext = paimon::fonts::extendedFontPath(m_sFntFile);
                ext && m_sFntFile != *ext && canLoadExtendedFont(ext->c_str())) {
                this->setFntFile(ext->c_str());
            }
        }
        CCLabelBMFont::setString(str, needUpdate);
    }
};
