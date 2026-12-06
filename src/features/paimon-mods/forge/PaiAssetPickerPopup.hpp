#pragma once

#include "../kernel/PaiAst.hpp"
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <functional>
#include <string>

namespace paimon::mods {

class PaiAssetPickerPopup final : public PaimonPopup {
public:
    static PaiAssetPickerPopup* create(
        PmodDocument* doc,
        std::function<void(std::string const& spriteSpec)> onPicked
    );

private:
    PmodDocument* m_doc = nullptr;
    std::function<void(std::string const&)> m_onPicked;
    std::string m_category = "all";
    std::string m_query;

    geode::TextInput* m_searchInput = nullptr;
    cocos2d::CCMenu* m_catMenu = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;

    bool init(PmodDocument* doc, std::function<void(std::string const&)> onPicked);
    void rebuildCategoryButtons();
    void rebuildGrid();
    void onImportCustomPng();
};

} // namespace paimon::mods
