#pragma once

#include "../model/CollabCreditsTypes.hpp"
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/ui/ListView.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/TextInput.hpp>
#include <string>

namespace paimon::collabs {

class CollabLevelsPopup : public PaimonPopup {
public:
    static CollabLevelsPopup* create(int accountID, std::string const& username);

protected:
    bool init(int accountID, std::string const& username);
    void onClose(cocos2d::CCObject* sender) override;

private:
    void load();
    void renderHeader();
    void renderList();
    void renderPagination();
    void rebuildList(cocos2d::CCArray* rows);
    void rebuildSortButton();
    void rebuildTierButton();
    void setStatus(char const* text, bool loading);
    void onCycleSort();
    void onCycleTier();
    void onSearchSubmit();
    void onOpenLevelInGD(int levelID);
    void onOpenAllInGD();

    int m_accountID = 0;
    std::string m_username;

    int m_sortIndex = 0;
    int m_tierIndex = 0;
    std::string m_query;
    int m_offset = 0;
    bool m_busy = false;

    UserCollabListResponse m_data;

    cocos2d::CCNode* m_summary = nullptr;
    cocos2d::CCLabelBMFont* m_pointsLabel = nullptr;
    cocos2d::CCLabelBMFont* m_captionLabel = nullptr;
    cocos2d::CCNode* m_tierChips = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    cocos2d::CCLabelBMFont* m_pageLabel = nullptr;
    geode::TextInput* m_searchInput = nullptr;
    cocos2d::CCMenu* m_toolbarMenu = nullptr;
    CCMenuItemSpriteExtra* m_sortBtn = nullptr;
    CCMenuItemSpriteExtra* m_tierBtn = nullptr;
    CCMenuItemSpriteExtra* m_prevBtn = nullptr;
    CCMenuItemSpriteExtra* m_nextBtn = nullptr;
    CCMenuItemSpriteExtra* m_openAllBtn = nullptr;
    geode::ListView* m_listView = nullptr;
};

} // namespace paimon::collabs
