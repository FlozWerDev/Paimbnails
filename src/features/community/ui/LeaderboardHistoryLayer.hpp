#pragma once
#include <Geode/DefaultInclude.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/binding/LevelManagerDelegate.hpp>
#include <fmod.hpp>

class PaimonLoadingOverlay;
#include "../../../utils/SafeNodeHandle.hpp"

class LeaderboardHistoryLayer : public cocos2d::CCLayer, public LevelManagerDelegate {
public:
    static LeaderboardHistoryLayer* create();
    static cocos2d::CCScene* scene();

protected:
    bool init() override;
    void onExit() override;
    void keyBackClicked() override;
    void onEnterTransitionDidFinish() override;
    void onExitTransitionDidStart() override;
    void update(float dt) override;

    void onBack(cocos2d::CCObject* sender);
    void onTab(cocos2d::CCObject* sender);
    void onCellClick(cocos2d::CCObject* sender);
    void onNextPage(cocos2d::CCObject* sender);
    void onPrevPage(cocos2d::CCObject* sender);

    void loadHistory(std::string type);
    void createList();
    void updatePageButtons();

    void loadLevelsFinished(cocos2d::CCArray* levels, char const* key) override;
    void loadLevelsFinished(cocos2d::CCArray* levels, char const* key, int) override;
    void loadLevelsFailed(char const* key) override;
    void loadLevelsFailed(char const* key, int) override;
    void setupPageInfo(std::string, char const*) override;

    paimon::SafeNodeHandle<PaimonLoadingOverlay> m_loadingSpinner;
    std::vector<CCMenuItemToggler*> m_tabs;
    std::string m_currentType = "daily";

    struct HistoryEntry {
        int levelID = 0;
        long long setAt = 0;
        std::string setBy;
        std::string levelName;
        std::string creatorName;
    };
    std::vector<HistoryEntry> m_entries;

    static constexpr int ITEMS_PER_PAGE = 4;
    int m_currentPage = 0;
    int m_totalServerItems = 0;
    cocos2d::CCMenu* m_pageMenu = nullptr;
    CCMenuItemSpriteExtra* m_prevBtn = nullptr;
    CCMenuItemSpriteExtra* m_nextBtn = nullptr;
    cocos2d::CCLabelBMFont* m_pageLbl = nullptr;

    cocos2d::CCNode* m_listContainer = nullptr;
    geode::ScrollLayer* m_scrollView = nullptr;

    FMOD::DSP* m_lowpassDSP = nullptr;
    FMOD::DSP* m_reverbDSP = nullptr;
    float m_savedBgVolume = 1.0f;
    bool m_caveApplied = false;

    void applyCaveEffect();
    void removeCaveEffect();

public:
    ~LeaderboardHistoryLayer();
};
