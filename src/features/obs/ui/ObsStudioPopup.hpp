#pragma once

#include "../core/ObsConfig.hpp"
#include "../../../ui/PaimonPopup.hpp"
#include <Geode/ui/TextInput.hpp>
#include <functional>
#include <string>
#include <vector>

namespace paimon::obs {

class ObsPreviewQuadNode;

class ObsStudioPopup : public PaimonPopup {
public:
    enum class Tab : int {
        Control = 0,
        UiFilter = 1,
        Scenes = 2,
        Clips = 3,
        Output = 4,
    };

    static ObsStudioPopup* create(Tab initialTab = Tab::Control);
    static void open(Tab initialTab = Tab::Control, bool bypassIfHubAcknowledged = false);
    static void toggle(Tab initialTab = Tab::Control);

protected:
    ~ObsStudioPopup() override;
    bool init(Tab initialTab);
    void onEnter() override;
    void update(float dt) override;
    void onExit() override;
    void cleanup() override;
    void onClose(cocos2d::CCObject* sender) override;

private:
    void switchTab(Tab tab);
    void rebuildToolbar();
    void rebuildTabBody(bool preserveScroll = false);
    void rebuildFooter();
    void syncTextInputsToConfig();

    void onStreamUrlChanged(std::string const& text);
    void onStreamKeyChanged(std::string const& text);

    void buildControlTab(cocos2d::CCNode* content, float& y);
    void buildUiFilterTab(cocos2d::CCNode* content, float& y);
    void buildScenesTab(cocos2d::CCNode* content, float& y);
    void buildClipsTab(cocos2d::CCNode* content, float& y);
    void buildOutputTab(cocos2d::CCNode* content, float& y);

    void updateLiveMetersAndSummary();

    static ObsStudioPopup* s_instance;

    Tab m_tab = Tab::Control;
    cocos2d::CCNode* m_toolbarHost = nullptr;
    cocos2d::CCNode* m_bodyHost = nullptr;
    cocos2d::CCNode* m_footerHost = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    geode::Scrollbar* m_scrollbar = nullptr;

    // Summary HUD elements
    ObsPreviewQuadNode* m_previewNode = nullptr;
    cocos2d::CCLabelBMFont* m_summaryTitle = nullptr;
    cocos2d::CCLabelBMFont* m_summarySub = nullptr;
    cocos2d::CCLabelBMFont* m_chipRight1 = nullptr;
    cocos2d::CCLabelBMFont* m_chipRight2 = nullptr;
    cocos2d::CCLabelBMFont* m_footerStatus = nullptr;

    // Live VU meter bars & dB labels (updated at 20Hz without rebuilding scroll)
    cocos2d::CCLayerColor* m_gameMeter = nullptr;
    cocos2d::CCLayerColor* m_micMeter = nullptr;
    cocos2d::CCLayerColor* m_deskMeter = nullptr;
    cocos2d::CCLabelBMFont* m_gameDbLbl = nullptr;
    cocos2d::CCLabelBMFont* m_micDbLbl = nullptr;
    cocos2d::CCLabelBMFont* m_deskDbLbl = nullptr;

    // Output/Stream TextInputs (synced & detached cleanly)
    geode::TextInput* m_streamUrlInput = nullptr;
    geode::TextInput* m_streamKeyInput = nullptr;
    std::vector<geode::TextInput*> m_tabInputs;
    bool m_showStreamKey = false;

    bool m_lastRecState = false;
    bool m_lastStreamState = false;
    bool m_lastReplayState = false;
    bool m_lastPausedState = false;
    bool m_lastReconnectingState = false;
    float m_meterAccum = 0.f;
    bool m_uiBuilt = false;
};

bool isExperimentalNoticeDismissed();
void markHubObsNoticeAcknowledged(bool acknowledged);
void showExperimentalNoticeIfNeeded(std::function<void()> onProceed = {});

} // namespace paimon::obs
