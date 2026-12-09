#pragma once
#include "../../../ui/PaimonPopup.hpp"

#include "../LevelRequest.hpp"

#include <Geode/Geode.hpp>

#include <cstdint>
#include <string>

namespace geode { class ScrollLayer; }

namespace paimon::twitch {

class TwitchMessagePopup : public PaimonPopup {
public:
    static TwitchMessagePopup* create(
        LevelRequest const& request, std::string levelName, std::string author);

protected:
    bool init(LevelRequest const& request, std::string levelName, std::string author);
    void update(float dt) override;
    bool scrollWheel(float x, float y) override;

private:
    void onPlay();
    void onCopyID();
    void onOpenVideo();
    void onTogglePin();
    void onMoveQueue();
    void onToggleReviewed();
    void onBlockUser();
    void onBlockLevel();
    void onDelete();
    void refreshPinButton();
    void refreshReviewedButton();

    int64_t m_entryID = 0;
    int m_levelID = 0;
    Platform m_platform = Platform::Twitch;
    std::string m_requester;
    std::string m_userID;
    std::string m_videoUrl;
    std::string m_queue;
    bool m_pinned = false;
    bool m_played = false;

    CCMenuItemSpriteExtra* m_pinBtn = nullptr;
    CCMenuItemSpriteExtra* m_reviewedBtn = nullptr;
    cocos2d::CCLabelBMFont* m_metaLabel = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    float m_wheelTargetY = 0.f;
    bool m_wheelTargetSet = false;
};

} // namespace paimon::twitch
