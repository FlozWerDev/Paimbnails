#pragma once

#include <Geode/Geode.hpp>

namespace paimon::statusdock {

cocos2d::CCNode* createDock();
void relayoutDock(cocos2d::CCNode* node);

// Recursive search for the dock (ID "paimon-status-dock") under a root node.
cocos2d::CCNode* findDockIn(cocos2d::CCNode* root);
// Panel state helpers; the node must come from createDock()/findDockIn().
bool dockPanelOpen(cocos2d::CCNode* node);
void setDockPanelOpen(cocos2d::CCNode* node, bool open);

// Opens the dock panel in whatever layer is on screen (MenuLayer, PauseLayer,
// PlayLayer, editor...), creating it when missing. During unpaused gameplay
// it pauses first (setting "status-dock-auto-pause") and resumes when the
// panel is closed again through this toggle.
void toggleDockAnywhere();

} // namespace paimon::statusdock
