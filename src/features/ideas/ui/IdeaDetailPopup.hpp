#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../services/IdeasService.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <functional>
#include <string>
#include <vector>

namespace paimon::ideas {

class IdeaDetailPopup : public PaimonPopup {
public:
    using OnChangedCallback = std::function<void()>;

    static IdeaDetailPopup* create(
        IdeaItem const& initialIdea,
        IdeaViewer const& initialViewer,
        OnChangedCallback onChanged = {}
    );

protected:
    bool init(
        IdeaItem const& initialIdea,
        IdeaViewer const& initialViewer,
        OnChangedCallback onChanged
    );
    void onExit() override;
    bool scrollWheel(float x, float y) override;
    void update(float dt) override;

    void fetchDetail();
    void rebuildUI();
    void rebuildCommentsList();
    bool canDecideNow() const;
    bool canDeleteItem(int authorAccountID) const;

    void openIdeaVotePopup();
    void openCommentVotePopup(std::string const& commentId);
    void openDecisionDialog(IdeaStatus targetStatus);
    void onSendComment();
    void onDeleteIdea();
    void onDeleteComment(std::string const& commentId);

    IdeaItem m_idea;
    IdeaViewer m_viewer;
    std::vector<IdeaComment> m_comments;
    OnChangedCallback m_onChanged;

    geode::ScrollLayer* m_commentsScroll = nullptr;
    float m_scrollTarget = 0.f;
    bool m_scrollTargetSet = false;
    geode::TextInput* m_replyInput = nullptr;
    CCMenuItemSpriteExtra* m_sendBtn = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    bool m_loading = false;
    bool m_sending = false;
    float m_commentsAreaY = 44.f;
    float m_commentsAreaH = 110.f;
    float m_innerW = 420.f;
};

} // namespace paimon::ideas
