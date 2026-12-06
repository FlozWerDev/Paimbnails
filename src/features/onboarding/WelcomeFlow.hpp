#pragma once
#include "../../ui/PaimonPopup.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <string>
#include <unordered_map>

namespace paimon::onboarding {

bool isAccepted();

class WelcomePopup : public PaimonPopup {
public:
    static WelcomePopup* create();

protected:
    bool init() override;
    void showStep(bool preserveScroll = false);
    void showTerms();
    void nextStep();
    void prevStep();
    void skipStep();
    void skipAll();
    void applyStep();
    void selectLanguage(std::string const& language);
    void toggleOption(std::string const& key);
    void finish();

    cocos2d::CCNode* m_content = nullptr;
    geode::ScrollLayer* m_stepScroll = nullptr;
    int m_step = 0;
    int m_termsPage = 0;
    bool m_skippedTutorial = false;
    float m_savedScrollY = 0.f;
    bool m_hasSavedScroll = false;
    std::unordered_map<std::string, bool> m_pending;
};

}
