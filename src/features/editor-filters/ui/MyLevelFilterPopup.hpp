#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../services/MyLevelFilters.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/ListView.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/Scrollbar.hpp>
#include <Geode/ui/TextInput.hpp>
#include <functional>
#include <map>
#include <vector>

namespace paimon::editorfilters {

class MyLevelFilterPopup : public PaimonPopup {
protected:
    bool init() override;
    void onClose(cocos2d::CCObject* sender) override;

    void onPresetChip(int tag);
    void onLengthChip(int tag);
    void onStatusChip(int tag);
    void onFlagChip(int tag);
    void onToggleSearchDesc();
    void onToggleInvert();
    void onCycleFolder();
    void onCycleSort();
    void onToggleMode();
    void onSearchSubmit();
    void onReset();
    void onApply();
    void onOpenLevel(GJGameLevel* level);

    void onNameInputChanged(std::string const& text);
    void onNumericInputChanged(std::string const& text);

    CCMenuItemSpriteExtra* makeChip(
        char const* text,
        float width,
        float scale,
        std::function<void()> onPress
    );
    void buildFilterRows();
    void rebuildFolderList();
    void rebuildSortButton();
    void rebuildModeButton();
    void rebuildFolderButton();
    void rebuildPreviewList();
    void updateModeVisibility();
    void refreshSummary();
    void refreshChips();
    void refreshFooter();
    void syncFromInputs();
    void setFilterInputsEnabled(bool enabled);
    void reloadBrowser();

    cocos2d::CCNode* m_summary = nullptr;
    cocos2d::CCSprite* m_summaryIcon = nullptr;
    cocos2d::CCLabelBMFont* m_matchCountLabel = nullptr;
    cocos2d::CCLabelBMFont* m_summaryCaption = nullptr;
    cocos2d::CCNode* m_statChips = nullptr;

    cocos2d::CCMenu* m_toolbarMenu = nullptr;
    geode::TextInput* m_nameInput = nullptr;
    CCMenuItemSpriteExtra* m_sortBtn = nullptr;
    CCMenuItemSpriteExtra* m_modeBtn = nullptr;

    geode::ScrollLayer* m_scroll = nullptr;
    geode::Scrollbar* m_scrollbar = nullptr;
    cocos2d::CCNode* m_previewViewport = nullptr;
    geode::ListView* m_listView = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;

    CCMenuItemSpriteExtra* m_prevBtn = nullptr;
    CCMenuItemSpriteExtra* m_nextBtn = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    CCMenuItemSpriteExtra* m_resetBtn = nullptr;
    CCMenuItemSpriteExtra* m_applyBtn = nullptr;

    geode::TextInput* m_songInput = nullptr;
    geode::TextInput* m_minObjInput = nullptr;
    geode::TextInput* m_maxObjInput = nullptr;
    geode::TextInput* m_minWorkInput = nullptr;

    CCMenuItemSpriteExtra* m_folderBtn = nullptr;
    CCMenuItemSpriteExtra* m_searchDescChip = nullptr;
    CCMenuItemSpriteExtra* m_invertChip = nullptr;
    std::map<int, CCMenuItemSpriteExtra*> m_presetChips;
    std::map<int, CCMenuItemSpriteExtra*> m_lengthChips;
    std::map<int, CCMenuItemSpriteExtra*> m_statusChips;
    std::map<int, CCMenuItemSpriteExtra*> m_flagChips;

    std::vector<int> m_folders;
    int m_folderIndex = 0;
    bool m_previewMode = false;
    int m_previewPage = 0;
    bool m_skipReloadOnClose = false;

public:
    static MyLevelFilterPopup* create();
};

} // namespace paimon::editorfilters
