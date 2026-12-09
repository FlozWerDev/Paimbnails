#pragma once
#include "../../../ui/PaimonPopup.hpp"
#include "../../../features/emotes/models/EmoteModels.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>

#include <string>
#include <vector>

class CustomBadgePickerPopup : public PaimonPopup {
public:
    using SelectCallback = geode::CopyableFunction<void(std::string const& emoteName)>;

    static CustomBadgePickerPopup* create(int accountID, std::string const& currentBadge = "");

    void setOnSelectCallback(SelectCallback cb) { m_onSelect = std::move(cb); }

protected:
    int m_accountID = 0;
    std::string m_currentBadge;
    std::string m_query;
    SelectCallback m_onSelect;

    cocos2d::CCNode* m_currentPreviewNode = nullptr;
    cocos2d::CCLabelBMFont* m_currentLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    geode::TextInput* m_searchInput = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    cocos2d::CCNode* m_contentNode = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    CCMenuItemSpriteExtra* m_clearBtn = nullptr;

    bool init(int accountID, std::string const& currentBadge);
    void onClose(cocos2d::CCObject* sender) override;
    void updateSummary();
    void updateCurrentPreview();
    void buildEmoteGrid(std::vector<paimon::emotes::EmoteInfo> const& emotes);
    void onSearchChanged(std::string const& text);
    void onSearchSubmit();
    void onClearBadge();
    void onSaveBadge(std::string const& emoteName);
};
