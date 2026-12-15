#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../services/ModlyTypes.hpp"
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/general.hpp>
#include <string>
#include <vector>

namespace paimon::compat_mods {

// Dev/Admin pending review queue for compatible Geode mods.
class CompatModsPendingPopup : public PaimonPopup {
public:
    static CompatModsPendingPopup* create(geode::CopyableFunction<void()> onChanged = {});

protected:
    enum class StatusFilter { All, Pending, Changes };

    bool init(geode::CopyableFunction<void()> onChanged);
    void onClose(cocos2d::CCObject* sender) override;

    void fetchQueue();
    void rebuildList();
    void applyFilterButtons();
    void updateSummaryAndFooter(int visibleCount);
    void setBusy(bool busy);

    void onSearchChanged(std::string const& text);
    void onInspectRow(int index);
    void onReviewRow(int index, std::string const& action);

    geode::CopyableFunction<void()> m_onChanged;
    std::vector<ModlyMod> m_pending;
    StatusFilter m_filter = StatusFilter::All;
    std::string m_search;
    bool m_loading = false;
    bool m_loadFailed = false;
    std::string m_errorMsg;

    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    cocos2d::CCLabelBMFont* m_footerLabel = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    geode::TextInput* m_searchInput = nullptr;
    CCMenuItemSpriteExtra* m_allBtn = nullptr;
    CCMenuItemSpriteExtra* m_pendBtn = nullptr;
    CCMenuItemSpriteExtra* m_chgBtn = nullptr;
    CCMenuItemSpriteExtra* m_refreshBtn = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    cocos2d::CCNode* m_viewportNode = nullptr;
};

} // namespace paimon::compat_mods
