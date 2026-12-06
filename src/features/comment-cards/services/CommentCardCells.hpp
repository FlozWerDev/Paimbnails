#pragma once

// what a CommentCell shows behind the comment. the cell hook (BadgeHooks) calls
// resetCell before GD loads a comment into a recycled cell and attachToCell after.

class CommentCell;

namespace paimon::commentcards {

// drops what the previous comment of a recycled cell left behind.
void resetCell(CommentCell* cell);
// installs the classic dark panel now and the author's card once it is known.
void attachToCell(CommentCell* cell);
// draws the cards again on every comment cell on screen; 0 = every author.
void refreshVisibleCells(int accountID = 0);

} // namespace paimon::commentcards
