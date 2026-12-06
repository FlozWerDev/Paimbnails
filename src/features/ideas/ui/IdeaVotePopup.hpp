#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../services/IdeasService.hpp"
#include <Geode/Geode.hpp>
#include <functional>
#include <string>

namespace paimon::ideas {

// Like / Dislike popup (like GD's LikeItemLayer) tracking likes and dislikes separately.
class IdeaVotePopup : public PaimonPopup {
public:
    enum class TargetKind {
        Idea,
        Comment,
    };

    using OnVotedCallback = std::function<void(int likes, int dislikes, int myVote)>;

    static IdeaVotePopup* create(
        TargetKind kind,
        std::string targetId,
        int likes,
        int dislikes,
        int myVote,
        OnVotedCallback onVoted
    );

protected:
    bool init(
        TargetKind kind,
        std::string targetId,
        int likes,
        int dislikes,
        int myVote,
        OnVotedCallback onVoted
    );

    void submitVote(int value);
    void refreshState();

    TargetKind m_kind = TargetKind::Comment;
    std::string m_targetId;
    int m_likes = 0;
    int m_dislikes = 0;
    int m_myVote = 0;
    bool m_busy = false;
    OnVotedCallback m_onVoted;

    cocos2d::CCLabelBMFont* m_likesLabel = nullptr;
    cocos2d::CCLabelBMFont* m_dislikesLabel = nullptr;
    cocos2d::CCLabelBMFont* m_hintLabel = nullptr;
    CCMenuItemSpriteExtra* m_likeBtn = nullptr;
    CCMenuItemSpriteExtra* m_dislikeBtn = nullptr;
    geode::NineSlice* m_likeFaceBg = nullptr;
    geode::NineSlice* m_dislikeFaceBg = nullptr;
};

} // namespace paimon::ideas
