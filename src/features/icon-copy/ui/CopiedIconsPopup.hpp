#pragma once
#include "../../../ui/PaimonPopup.hpp"
// garage side of the icon clipboard: every set you copied, with the name of the
// user it came from.

#include <Geode/Geode.hpp>
#include <Geode/ui/ListView.hpp>
#include <Geode/ui/TextInput.hpp>

#include <cstddef>
#include <string>

namespace paimon::iconcopy {

struct IconSet;

class CopiedIconsPopup : public PaimonPopup {
public:
    static CopiedIconsPopup* create();

protected:
    bool init() override;
    void onClose(cocos2d::CCObject* sender) override;
    void rebuild();
    cocos2d::CCNode* makeRow(IconSet const& set, float width);

    void onSearchChanged(std::string const& text);
    void onSearchSubmit();
    void use(IconSet const& set);
    void showIcons(IconSet const& set);
    void erase(IconSet const& set);
    void onClearAll();
    void queueRebuild();

    std::string m_query;
    cocos2d::CCLabelBMFont* m_totalLabel = nullptr;
    cocos2d::CCLabelBMFont* m_presetsLabel = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    geode::TextInput* m_searchInput = nullptr;
    geode::ListView* m_listView = nullptr;
    CCMenuItemSpriteExtra* m_clearBtn = nullptr;
};

}  // namespace paimon::iconcopy
