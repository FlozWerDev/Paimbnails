#pragma once
#include "../../../ui/PaimonPopup.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <functional>
#include <vector>

namespace paimon::foryou {

// quality tier used by the rating selector (4th card of the popup).
// each tier is a superset of the previous one when seeded into the tracker.
enum class RatingTier : int {
    StarRated = 0,
    Featured  = 1,
    Epic      = 2,
    Legendary = 3,
    Mythic    = 4,
    Count     = 5
};

class ForYouPreferencesPopup : public PaimonPopup {
public:
    static ForYouPreferencesPopup* create(std::function<void()> onConfirm);

protected:
    struct OptionControl {
        int value = 0;
        CCMenuItemSpriteExtra* button = nullptr;
        geode::NineSlice* idleBg = nullptr;
        geode::NineSlice* activeBg = nullptr;
        cocos2d::CCNode* icon = nullptr;
        cocos2d::CCLabelBMFont* label = nullptr;
    };

    bool init(std::function<void()> onConfirm);

    void onDifficultySelect(cocos2d::CCObject* sender);
    void onDemonDiffSelect(cocos2d::CCObject* sender);
    void onGameModeSelect(cocos2d::CCObject* sender);
    void onLengthSelect(cocos2d::CCObject* sender);
    void onRatingSelect(cocos2d::CCObject* sender);
    void onTagPreferences(cocos2d::CCObject* sender);
    void onConfirm(cocos2d::CCObject* sender);

    void refreshDifficultyButtons();
    void refreshDemonButtons();
    void refreshGameModeButtons();
    void refreshLengthButtons();
    void refreshRatingTier();
    void refreshDemonRowVisibility();
    void refreshDifficultySummary();
    void refreshTagsButton();

    std::function<void()> m_onConfirm;
    int m_difficulty  = 30; // 10=easy,20=normal,30=hard,40=harder,50=insane,60=demon
    int m_demonDiff   = 0;  // 0=any,1=easy,2=medium,3=hard,4=insane,5=extreme
    int m_gameMode    = 0;  // 0=classic,1=platformer,2=both
    int m_length      = 2;  // 0=tiny,1=short,2=medium,3=long,4=xl,5=any
    int m_ratingTier  = 0;  // RatingTier: 0..4

    std::vector<OptionControl> m_diffOptions;
    std::vector<OptionControl> m_demonOptions;
    std::vector<OptionControl> m_modeOptions;
    std::vector<OptionControl> m_lengthOptions;
    std::vector<OptionControl> m_ratingOptions;

    cocos2d::CCNode*        m_demonRow         = nullptr;
    cocos2d::CCMenu*        m_demonMenu        = nullptr;
    cocos2d::CCLabelBMFont* m_demonHint        = nullptr;
    cocos2d::CCLabelBMFont* m_diffSummaryLabel = nullptr;
    cocos2d::CCLabelBMFont* m_ratingName       = nullptr;

    CCMenuItemSpriteExtra*  m_tagsBtn          = nullptr;
    geode::NineSlice*       m_tagsIdleBg       = nullptr;
    geode::NineSlice*       m_tagsActiveBg     = nullptr;
    cocos2d::CCLabelBMFont* m_tagsLabel        = nullptr;
};

} // namespace paimon::foryou
