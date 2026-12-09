#pragma once
#include "../../../ui/PaimonPopup.hpp"
// your own stylings: the plus saves whatever you are wearing right now, and the
// list puts any of them back on later.

#include <Geode/Geode.hpp>
#include <Geode/ui/ListView.hpp>
#include <Geode/ui/TextInput.hpp>

#include <cstddef>
#include <string>

namespace paimon::iconcopy {

struct IconPreset;

class MyIconSetsPopup : public PaimonPopup {
public:
    static MyIconSetsPopup* create();

protected:
    bool init() override;
    void onClose(cocos2d::CCObject* sender) override;
    void rebuild();
    cocos2d::CCNode* makeRow(IconPreset const& preset, float width);

    void onSearchChanged(std::string const& text);
    void onSearchSubmit();
    void onAdd();
    void use(IconPreset const& preset);
    void showIcons(IconPreset const& preset);
    void rename(IconPreset const& preset);
    void erase(IconPreset const& preset);
    void queueRebuild();

    std::string m_query;
    cocos2d::CCLabelBMFont* m_totalLabel = nullptr;
    cocos2d::CCLabelBMFont* m_slotsSummaryLabel = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    cocos2d::CCLabelBMFont* m_capacityLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    geode::TextInput* m_searchInput = nullptr;
    geode::ListView* m_listView = nullptr;
};

}  // namespace paimon::iconcopy
