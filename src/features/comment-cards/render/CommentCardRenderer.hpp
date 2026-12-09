#pragma once

// one builder for every comment card on screen: comment cells, the editor preview
// and the gallery all draw through CommentCardNode, so the editor shows exactly
// what other players will see.

#include "../model/CommentCardStyle.hpp"

#include <Geode/Geode.hpp>
#include <functional>
#include <string>

namespace paimon::commentcards {

struct CardLayout {
    cocos2d::CCPoint origin;
    cocos2d::CCSize size;
    float radius = 5.f;
};

// insets of the classic dark comment panel.
CardLayout layoutForCell(cocos2d::CCSize cellSize);

// the dark panel every comment gets when its author has no card.
cocos2d::CCNode* makeDefaultPanel(CardLayout const& layout);

// darkens a card just enough that white comment text stays readable.
CommentCardStyle readableStyle(CommentCardStyle style);

class CommentCardNode : public cocos2d::CCNode {
public:
    static CommentCardNode* create(CommentCardStyle const& style, cocos2d::CCSize size, float radius, bool motion);

    bool needsImage() const { return m_needsImage; }
    bool hasImage() const { return m_hasImage; }
    // cover-fits the image and frames it at the style's focus.
    void setImage(cocos2d::CCNode* image);

protected:
    using cocos2d::CCNode::init;
    bool init(CommentCardStyle const& style, cocos2d::CCSize size, float radius, bool motion);

private:
    CommentCardStyle m_style;
    cocos2d::CCNode* m_imageSlot = nullptr;
    bool m_needsImage = false;
    bool m_hasImage = false;

    void addEffects(cocos2d::CCNode* clip, cocos2d::CCSize size, bool motion);
    void addEdge(cocos2d::CCNode* clip, cocos2d::CCSize size, float radius);
};

// image of an image card, downloaded once per source and blurred once per look.
// `priority` skips the shared blur queue (editor preview). nullptr when the source
// has nothing to show. always answers on the main thread.
using ImageCallback = std::function<void(cocos2d::CCNode* image)>;
void loadCardImage(CommentCardStyle const& style, int accountID, std::string const& username,
    cocos2d::CCSize cardSize, bool priority, ImageCallback callback);

// drops the cached banner and profile photo of an account.
void forgetSources(int accountID);

} // namespace paimon::commentcards
