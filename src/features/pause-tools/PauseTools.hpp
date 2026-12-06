#pragma once

#include <Geode/Geode.hpp>
#include <functional>
#include <string>
#include <vector>

// Paimbnails tools reachable from the pause menu. They share one sidebar button
// ("paimbnails-tools-button") that opens PauseToolsPopup, so the pause menu
// gets a single Paimbnails entry instead of one button per feature.
namespace paimon::pause_tools {

struct Tool {
    std::string id;
    char const* english = "";
    char const* spanish = "";
    std::function<cocos2d::CCSprite*()> makeIcon;
    std::function<void()> open;
    // nullptr means always available.
    std::function<bool()> available;
    // popup position, lowest first; $execute order across files is unspecified.
    int order = 0;
};

// call from $execute.
void add(Tool tool);
std::vector<Tool const*> availableTools();

} // namespace paimon::pause_tools
