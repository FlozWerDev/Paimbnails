#pragma once

#include <Geode/Geode.hpp>

class CommentCell;

namespace paimon::levelcomments {

// Returns true for profile/account comments (both vanilla ProfilePage and redesigned).
bool isProfileComment(CommentCell* cell);

// Applies adaptive contrast (matching LevelCell's IdBadge difference blend)
// to small metadata labels so they remain legible on any background color.
void applyAdaptiveSmallLabel(cocos2d::CCLabelBMFont* label);

// Applies the redesigned layout, card chrome, and adaptive small-label contrast
// to level CommentCells only (account/profile comments are left untouched).
// Idempotent: safe to re-run after async badges, emotes, likes, or translation.
void applyLayout(CommentCell* cell);

} // namespace paimon::levelcomments
