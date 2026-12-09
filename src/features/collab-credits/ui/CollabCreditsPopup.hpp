#pragma once

#include "../model/CollabCreditsTypes.hpp"
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/ui/ListView.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/TextInput.hpp>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace paimon::collabs {

class CollabCreditsPopup : public PaimonPopup {
public:
    using ChangedCallback = std::function<void(int participantCount)>;

    static CollabCreditsPopup* create(
        int levelID,
        std::string const& levelName,
        int creatorAccountID,
        std::string const& creatorName,
        ChangedCallback onChanged = nullptr
    );
    static CollabCreditsPopup* create(
        int levelID,
        std::string const& levelName,
        int creatorAccountID,
        std::string const& creatorName,
        std::optional<CollabLevelInfo> localLevelMeta,
        ChangedCallback onChanged = nullptr
    );
    static CollabCreditsPopup* create(GJGameLevel* level, ChangedCallback onChanged = nullptr);

protected:
    bool init(
        int levelID,
        std::string const& levelName,
        int creatorAccountID,
        std::string const& creatorName,
        std::optional<CollabLevelInfo> localLevelMeta,
        ChangedCallback onChanged
    );
    void onClose(cocos2d::CCObject* sender) override;

private:
    enum class ToolbarMode { None, Editor, Viewer };

    CollabLevelInfo effectiveLevelMeta() const;
    void load(bool force = false);
    void setStatus(char const* text, bool loading, cocos2d::ccColor3B color = {255, 255, 255});
    void setLoading(bool loading, char const* message = nullptr, bool showOnAddBtn = false);
    void render();
    void renderHeader();
    void renderToolbar();
    void renderList();
    void renderFooter();
    void rebuildList(cocos2d::CCArray* rows);
    void rebuildRoleButton();
    void rebuildFilterRoleButton();
    void updateActionButtons();
    void onAddParticipant();
    void onRemoveParticipant(int accountID, std::string const& username);
    void onRefreshMeta();
    void onCycleRole();
    void onCycleFilterRole();
    void onFilterChanged(std::string const& text);
    void onFilterSubmit();

    int m_levelID = 0;
    std::string m_levelName;
    int m_creatorAccountID = 0;
    std::string m_creatorName;
    std::optional<CollabLevelInfo> m_localLevelMeta;
    ChangedCallback m_onChanged;

    LevelCollabResponse m_data;
    bool m_loaded = false;
    bool m_busy = false;
    bool m_adding = false;
    ToolbarMode m_toolbarMode = ToolbarMode::None;
    int m_roleIndex = 0;
    int m_filterRoleIndex = 0;
    std::string m_filterQuery;
    size_t m_shownCount = 0;
    std::uint64_t m_userLookupToken = 0;
    std::uint64_t m_levelLookupToken = 0;

    cocos2d::CCNode* m_summary = nullptr;
    cocos2d::CCNode* m_summaryContent = nullptr;
    cocos2d::CCNode* m_toolbarContainer = nullptr;
    cocos2d::CCMenu* m_toolbarMenu = nullptr;
    geode::TextInput* m_userInput = nullptr;
    geode::TextInput* m_filterInput = nullptr;
    CCMenuItemSpriteExtra* m_roleBtn = nullptr;
    CCMenuItemSpriteExtra* m_filterRoleBtn = nullptr;
    CCMenuItemSpriteExtra* m_addBtn = nullptr;
    geode::LoadingSpinner* m_addSpinner = nullptr;
    geode::ListView* m_listView = nullptr;
    cocos2d::CCLayerColor* m_busyOverlay = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    cocos2d::CCLabelBMFont* m_busyLabel = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    cocos2d::CCNode* m_footerContainer = nullptr;
    CCMenuItemSpriteExtra* m_refreshBtn = nullptr;
};

} // namespace paimon::collabs
