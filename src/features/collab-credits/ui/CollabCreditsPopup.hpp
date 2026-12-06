#pragma once

#include "../model/CollabCreditsTypes.hpp"
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/ui/ScrollLayer.hpp>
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
    void load(bool force = false);
    void render();
    void renderList();
    void renderEditorBar();
    void onAddParticipant();
    void onRemoveParticipant(int accountID, std::string const& username);
    void onRefreshMeta();
    void onCycleRole();
    void updateRoleLabel();

    int m_levelID = 0;
    std::string m_levelName;
    int m_creatorAccountID = 0;
    std::string m_creatorName;
    std::optional<CollabLevelInfo> m_localLevelMeta;
    ChangedCallback m_onChanged;

    LevelCollabResponse m_data;
    bool m_loaded = false;
    bool m_busy = false;
    int m_roleIndex = 0;
    std::uint64_t m_userLookupToken = 0;
    std::uint64_t m_levelLookupToken = 0;

    cocos2d::CCLabelBMFont* m_rateLabel = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    cocos2d::CCNode* m_editorContainer = nullptr;
    geode::TextInput* m_userInput = nullptr;
    CCMenuItemSpriteExtra* m_roleBtn = nullptr;
    CCMenuItemSpriteExtra* m_addBtn = nullptr;
    CCMenuItemSpriteExtra* m_refreshBtn = nullptr;
};

} // namespace paimon::collabs
