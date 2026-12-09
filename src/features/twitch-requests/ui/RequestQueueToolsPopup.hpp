#pragma once

#include "../../../ui/PaimonPopup.hpp"

#include <Geode/ui/TextInput.hpp>

#include <string>
#include <vector>

namespace paimon::twitch {

class RequestQueueToolsPopup : public PaimonPopup {
public:
    static RequestQueueToolsPopup* create(bool toolsTab = false);
    ~RequestQueueToolsPopup() override;

protected:
    bool init(bool toolsTab);

private:
    void selectTab(int tab);
    void buildAddTab(cocos2d::CCSize content);
    void buildToolsTab(cocos2d::CCSize content);
    void addManualRequest();
    void openPendingInGD();
    void shufflePending();
    void copyPendingIDs();
    void confirmRemoveReviewed();
    void confirmClearQueue();
    bool queueStillSelected() const;
    void showStatus(std::string const& text, bool success);

    int m_tab = 0;
    std::string m_queue;
    std::string m_targetQueue;
    std::vector<std::string> m_queueOptions;

    cocos2d::CCNode* m_addTab = nullptr;
    cocos2d::CCNode* m_toolsTab = nullptr;
    cocos2d::CCMenu* m_addMenu = nullptr;
    cocos2d::CCMenu* m_toolsMenu = nullptr;
    geode::TextInput* m_requestInput = nullptr;
    geode::TextInput* m_requesterInput = nullptr;
    cocos2d::CCLabelBMFont* m_status = nullptr;
};

} // namespace paimon::twitch
