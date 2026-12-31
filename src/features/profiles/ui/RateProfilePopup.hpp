#pragma once
#include "../../../ui/PaimonPopup.hpp"
#include <Geode/Geode.hpp>

class PaimonLoadingOverlay;
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

class RateProfilePopup : public PaimonPopup {
protected:
    int m_accountID;
    std::string m_targetUsername;
    float m_rating = 0.f;
    std::vector<CCMenuItemSpriteExtra*> m_starBtns;
    std::vector<cocos2d::CCNode*> m_starFillClips;
    float m_starWidth = 0.f;
    float m_starHeight = 0.f;
    geode::TextInput* m_messageInput = nullptr;
    cocos2d::CCLabelBMFont* m_averageLabel = nullptr;
    cocos2d::CCLabelBMFont* m_countLabel = nullptr;
    cocos2d::CCLabelBMFont* m_selectedLabel = nullptr;
    paimon::SafeNodeHandle<PaimonLoadingOverlay> m_loadingSpinner;

    bool init(int accountID, std::string const& targetUsername);
    void onStar(cocos2d::CCObject* sender);
    void onSubmit(cocos2d::CCObject* sender);
    void onReport(cocos2d::CCObject* sender);
    void onViewReviews(cocos2d::CCObject* sender);
    void updateStarVisuals();
    void loadExistingRating();

public:
    static RateProfilePopup* create(int accountID, std::string const& targetUsername);
};
