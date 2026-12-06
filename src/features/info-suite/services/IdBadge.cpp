#include "IdBadge.hpp"
#include "../InfoModule.hpp"
#include <algorithm>
#include <vector>

using namespace geode::prelude;

namespace paimon::info {

namespace {

bool g_shiftHeld = false;

// badges alive right now. entries whose node lost its parent are dropped on the
// next sweep, so cells recycled by the table view do not pile up.
std::vector<Ref<CCLabelBMFont>>& badges() {
    // leaked on purpose: a label freed by a static destructor would delete its
    // atlas buffers and textures after the gl context is gone.
    static auto& list = *new std::vector<Ref<CCLabelBMFont>>();
    return list;
}

bool revealMode() {
    return moduleSetting<bool>("info-ids-shift-reveal", false);
}

void applyVisibility() {
    bool visible = idBadgesVisible();
    auto& list = badges();
    list.erase(std::remove_if(list.begin(), list.end(),
        [](Ref<CCLabelBMFont> const& badge) {
            return !badge || !badge->getParent();
        }), list.end());

    for (auto& badge : list) {
        badge->setVisible(visible);
    }
}

} // namespace

ccColor3B idBadgeColor() {
    return moduleSetting<ccColor3B>("info-ids-color", ccColor3B{255, 255, 255});
}

GLubyte idBadgeOpacity() {
    auto value = static_cast<int>(moduleSetting<int64_t>("info-ids-opacity", 190));
    return static_cast<GLubyte>(std::clamp(value, 0, 255));
}

bool idBadgesVisible() {
    if (!revealMode()) return true;
    return g_shiftHeld;
}

void setShiftHeld(bool held) {
    if (g_shiftHeld == held) return;
    g_shiftHeld = held;
    if (revealMode()) applyVisibility();
}

CCLabelBMFont* makeIdBadge(std::string const& text, float scale) {
    if (text.empty()) return nullptr;

    auto label = CCLabelBMFont::create(text.c_str(), "chatFont.fnt");
    if (!label) return nullptr;

    label->setScale(scale);
    label->setColor(idBadgeColor());
    label->setOpacity(idBadgeOpacity());
    label->setVisible(idBadgesVisible());

    badges().push_back(label);
    return label;
}

CCLabelBMFont* attachIdBadge(CCNode* parent, char const* nodeID,
                             std::string const& text, float scale,
                             CCPoint anchor, CCPoint position) {
    if (!parent || parent->getChildByID(nodeID)) return nullptr;

    auto* badge = makeIdBadge(text, scale);
    if (!badge) return nullptr;

    badge->setID(nodeID);
    badge->setAnchorPoint(anchor);
    badge->setPosition(position);
    parent->addChild(badge, 100);
    return badge;
}

void applyAdaptiveIdBadgeContrast(CCLabelBMFont* label) {
    // difference blending needs premultiplied glyph rgb to preserve transparent pixels.
    if (!label || !label->isOpacityModifyRGB()) return;

    label->setColor({255, 255, 255});
    label->setOpacity(255);
    label->setBlendFunc({GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_COLOR});
}

} // namespace paimon::info

// use the portable key event; the dispatcher modify header lacks lifecycle addresses on ios.
$execute {
    KeyboardInputEvent().listen(+[](KeyboardInputData& data) {
        switch (data.key) {
            case KEY_Shift:
            case KEY_LeftShift:
            case KEY_RightShift:
                paimon::info::setShiftHeld(
                    data.action != KeyboardInputData::Action::Release
                );
                break;
            default:
                break;
        }
        return false;
    }).leak();
}
