#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../model/CommentCardStyle.hpp"
#include "../services/CommentCardStore.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <random>
#include <string>
#include <vector>

namespace paimon::commentcards {

// comment card editor: live preview of a real comment on top, four tabs below
// (source, image, effects, global) and save / reset / surprise me at the bottom.
class CommentCardStudioPopup : public PaimonPopup {
public:
    static CommentCardStudioPopup* create();
    // opens above every other popup (profile popups use very high z orders).
    static void open();

    void onClose(cocos2d::CCObject* sender) override;
    bool scrollWheel(float y, float x) override;

protected:
    bool init() override;
    void update(float dt) override;

private:
    CommentCardStyle m_style;
    CommentCardStyle m_savedStyle;
    bool m_shareable = true;
    bool m_savedShareable = true;
    int m_copiedFrom = 0;
    std::string m_copiedName;
    std::string m_username;
    int m_accountID = 0;

    bool m_loaded = false;
    bool m_saving = false;
    bool m_closeConfirmed = false;
    bool m_hasSavedCard = false;
    int m_likes = 0;
    int m_copies = 0;

    int m_tab = 0;
    geode::ScrollLayer* m_scroll = nullptr;
    bool m_rebuildQueued = false;
    bool m_keepScroll = false;
    float m_wheelTargetY = 0.f;
    bool m_wheelTargetSet = false;

    cocos2d::CCNode* m_previewCell = nullptr;
    // the card on screen, and the next one while its image loads (no flicker on sliders).
    cocos2d::CCNode* m_previewShown = nullptr;
    cocos2d::CCNode* m_previewPending = nullptr;
    cocos2d::CCLabelBMFont* m_previewStatus = nullptr;
    cocos2d::CCLabelBMFont* m_saveState = nullptr;
    bool m_previewDirty = true;
    float m_previewDelay = 0.f;
    int m_previewToken = 0;

    int m_thumbCount = 0;
    int m_thumbLevel = 0;
    int m_thumbToken = 0;
    std::string m_communityTitle;
    std::mt19937 m_rng;

    void buildPreview();
    void rebuildPreview();
    void setPreviewStatus(std::string const& text, cocos2d::ccColor3B color);
    void showPreviewNode(cocos2d::CCNode* node);
    void markDirty();
    bool unsaved() const;
    void refreshSaveState();

    void scheduleRebuild(bool keepScroll);
    void rebuildTab(bool keepScroll);
    std::vector<cocos2d::CCNode*> buildSourceTab(float width);
    std::vector<cocos2d::CCNode*> buildImageTab(float width);
    std::vector<cocos2d::CCNode*> buildEffectsTab(float width);
    std::vector<cocos2d::CCNode*> buildGlobalTab(float width);
    cocos2d::CCNode* makeTypeGrid(float width);
    cocos2d::CCNode* makePresetGrid(float width);
    cocos2d::CCNode* makeLevelRow(float width);
    // the color picker can outlive this popup: its callback only holds a weak reference.
    std::function<void(cocos2d::ccColor3B)> colorSetter(cocos2d::ccColor3B CommentCardStyle::* field);

    void loadCard();
    void setType(CardType type);
    void promptLevel();
    void setLevel(int levelId);
    void fetchThumbCount();
    void pickCommunity();
    void applyCopied(CardInfo const& card);
    void onCopyFromPlayer();
    void onGallery();
    void onSave();
    void onReset();
    void onSurprise();
};

} // namespace paimon::commentcards
