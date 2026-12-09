#pragma once
#include "../../../ui/PaimonPopup.hpp"

// popup behind the "notices" button: toggles the new-request notice and
// previews it on a fake screen (spot, size, seconds) before it hits the stream.

#include <Geode/Geode.hpp>

#include "../TwitchRequestNotify.hpp"

namespace geode { class ScrollLayer; }

namespace paimon::twitch {

class TwitchNotifyPopup : public PaimonPopup {
public:
    static TwitchNotifyPopup* create();

protected:
    bool init() override;
    void update(float dt) override;
    bool scrollWheel(float x, float y) override;

    void buildPreview(cocos2d::CCPoint origin, cocos2d::CCSize size);
    void buildOptions(cocos2d::CCPoint origin, cocos2d::CCSize size);

    void rebuildCard(bool replayEnter);
    void syncCard(bool replayEnter);
    void replayExit();
    cocos2d::CCPoint cardRestPoint() const;
    void apply(std::function<void(NotifyConfig&)> const& change, bool rebuild, bool replay);
    void onTest();

    NotifyConfig m_config;
    cocos2d::CCNode* m_screen = nullptr;
    cocos2d::CCNodeRGBA* m_card = nullptr;
    cocos2d::CCLabelBMFont* m_spotLabel = nullptr;
    cocos2d::CCLabelBMFont* m_sizeLabel = nullptr;
    cocos2d::CCLabelBMFont* m_animLabel = nullptr;
    float m_ratio = 1.f;
    float m_infoWidth = 240.f;
    geode::ScrollLayer* m_scroll = nullptr;
    float m_wheelTargetY = 0.f;
    bool m_wheelTargetSet = false;
};

} // namespace paimon::twitch
