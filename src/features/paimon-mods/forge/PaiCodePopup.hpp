#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "PaiForgeLayer.hpp"

#include <Geode/Geode.hpp>
#include <string>

namespace paimon::mods {

class PaiForgeLayer;

// Blocks <-> code. Shows the mod as PaiLang and lets the user bring code back as blocks
// (clipboard, .pai file, or a live file edited in any text editor).
class PaiCodePopup final : public PaimonPopup {
public:
    static PaiCodePopup* create(PaiForgeLayer* layer);

private:
    geode::WeakRef<PaiForgeLayer> m_layer;
    std::string m_code;
    cocos2d::CCLabelBMFont* m_errorLabel = nullptr;
    bool m_es = true;

    bool init(PaiForgeLayer* layer);
    void applyCode(std::string const& source);
};

} // namespace paimon::mods
