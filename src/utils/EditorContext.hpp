#pragma once

// editor isolation switch: detect by running scene, not typeid (fragile with $modify).

#include <Geode/Geode.hpp>
#include "SafeNodeHandle.hpp"

namespace paimon {

inline bool isEditorScene() {
    auto* director = cocos2d::CCDirector::get();
    if (!director) return false;
    auto* scene = director->getRunningScene();
    if (!scene) return false;
    return paimon::safeGetChildByType<LevelEditorLayer>(scene, 0) != nullptr ||
           paimon::safeGetChildByType<EditorUI>(scene, 0) != nullptr;
}

} // namespace paimon
