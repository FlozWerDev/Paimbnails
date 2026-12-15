#pragma once

#include "../capture/ObsUiFilter.hpp"
#include "../../../ui/PaimonPopup.hpp"
#include <Geode/ui/TextInput.hpp>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace paimon::obs {

// Searchable live inspector allowing users to hide/show ANY PlayLayer,
// UILayer, LevelEditorLayer, or third-party mod UI node one-by-one in OBS.
class ObsNodeInspectorPopup : public PaimonPopup {
public:
    static ObsNodeInspectorPopup* create(std::function<void()> onChanged = nullptr);

protected:
    bool init(std::function<void()> onChanged);
    void onClose(cocos2d::CCObject* sender) override;

private:
    void refreshNodes();
    void updateFilterPillSkins();
    void rebuildList(bool preserveScroll = false);
    void onSearchChanged(std::string const& text);

    std::function<void()> m_onChanged;
    std::vector<LiveUiNodeEntry> m_entries;
    std::string m_query;
    std::string m_catFilter = "All";

    std::vector<std::pair<std::string, CCMenuItemSpriteExtra*>> m_catButtons;
    geode::TextInput* m_searchInput = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    geode::Scrollbar* m_scrollbar = nullptr;
    cocos2d::CCNode* m_listHost = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    cocos2d::CCLabelBMFont* m_summaryLabel = nullptr;
};

} // namespace paimon::obs
