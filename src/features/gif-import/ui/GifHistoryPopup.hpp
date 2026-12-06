#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../../editor-suite/EditorPopupKit.hpp"
#include "../services/GifImportHistory.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/ScrollLayer.hpp>

#include <array>
#include <functional>
#include <string>

namespace paimon::gifimport {

class GifHistoryPopup : public PaimonPopup {
public:
    using SelectCallback = std::function<void(HistoryEntry const& entry, bool restoreOptions)>;

    static GifHistoryPopup* create(SelectCallback onSelect);

private:
    enum class Filter {
        All = 0,
        Pinned = 1,
        Animated = 2,
        Svg = 3,
    };

    bool init(SelectCallback onSelect);
    void buildTopBar();
    void buildList();
    void buildFooter();
    void rebuildRows();
    void setFilter(Filter filter);
    void onSelectEntry(std::string const& id);
    void onTogglePin(std::string const& id);
    void onDeleteEntry(std::string const& id);
    void onClearHistory();
    void onToggleRestoreOptions(bool enabled);

    SelectCallback m_onSelect;
    Filter m_filter = Filter::All;
    geode::ScrollLayer* m_scroll = nullptr;
    cocos2d::CCLabelBMFont* m_summaryLabel = nullptr;
    std::array<editor::kit::Pill, 4> m_filterPills;
};

} // namespace paimon::gifimport
