#pragma once

#include "../../../../ui/PaimonPopup.hpp"
#include <string>

namespace paimon::mods {

class ModSettingsPopup : public PaimonPopup {
public:
    static ModSettingsPopup* create(std::string const& modId);
protected:
    bool init(std::string const& modId);
private:
    std::string m_modId;
    geode::ScrollLayer* m_scroll = nullptr;
    void rebuild(bool resetScroll = false);
};

class PaiLangPopup : public PaimonPopup {
public:
    static PaiLangPopup* create(std::string const& title, std::string const& codeText);
protected:
    bool init(std::string const& title, std::string const& codeText);
};

} // namespace paimon::mods
