#pragma once

#include "../model/CreatorAlertModels.hpp"
#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <functional>

namespace paimon::creatoralerts {

class CreatorAlertToast : public cocos2d::CCNodeRGBA {
public:
    static CreatorAlertToast* present(
        CreatorAlertEvent const& event,
        bool bypassSceneGate,
        std::function<void()> onFinished
    );

    ~CreatorAlertToast() override;
    void onEnter() override;
    void onExit() override;
    void cleanup() override;
    void dismissFast();

private:
    enum class Phase { In, Hold, Out };

    bool init(
        CreatorAlertEvent const& event,
        bool bypassSceneGate,
        std::function<void()> onFinished
    );

    void buildVisuals();
    void buildMenus();
    void captureFade();
    void applyAlpha(float alpha, float contentAlpha);
    void tick(float dt);
    void toPhase(Phase phase, float duration);
    void finish();

    void onOpenUrl(cocos2d::CCObject*);
    void onDismiss(cocos2d::CCObject*);

    static CreatorAlertToast* s_active;

    CreatorAlertEvent m_event;
    bool m_bypassSceneGate = false;
    std::function<void()> m_onFinished;

    cocos2d::CCPoint m_restPos{0.f, 0.f};
    cocos2d::CCPoint m_slideOffset{0.f, 0.f};
    cocos2d::CCPoint m_iconRestPos{0.f, 0.f};
    float m_arrowRestX = 0.f;
    float m_badgeBaseScale = 0.34f;
    float m_barBaseScaleX = 1.f;
    float m_barMaxW = 1.f;

    float m_holdDuration = 6.f;
    float m_elapsed = 0.f;
    float m_phaseTime = 0.f;
    float m_phaseDuration = 0.48f;
    Phase m_phase = Phase::In;
    bool m_finished = false;
    bool m_priorityQueued = false;

    cocos2d::CCNode* m_iconHolder = nullptr;
    cocos2d::CCNode* m_contentHolder = nullptr;
    ButtonSprite* m_kindBadge = nullptr;
    cocos2d::CCSprite* m_arrowSprite = nullptr;
    cocos2d::CCSprite* m_barFill = nullptr;

    cocos2d::CCMenu* m_cardMenu = nullptr;
    cocos2d::CCMenu* m_closeMenu = nullptr;
    std::vector<std::pair<geode::Ref<cocos2d::CCNode>, GLubyte>> m_fadeFrame;
    std::vector<std::pair<geode::Ref<cocos2d::CCNode>, GLubyte>> m_fadeContent;
};

} // namespace paimon::creatoralerts
