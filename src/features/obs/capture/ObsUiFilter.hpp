#pragma once

#include "../core/ObsConfig.hpp"
#include "../../../utils/PlayerToggleHelper.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <string>
#include <utility>
#include <vector>

namespace paimon::obs {

struct LiveUiNodeEntry {
    paimon::SafeNodeHandle<cocos2d::CCNode> node;
    std::string id;          // node->getID() or synthetic stable path key
    std::string displayName; // friendly label for UI
    std::string category;    // "GD HUD", "Mod UI", "Overlay", "Scene"
    int zOrder = 0;
    bool visibleOnScreen = true;
    bool hiddenInObs = false;
};

// Inspects the active PlayLayer/LevelEditorLayer/CCScene safely and returns
// individual UI elements that the user can toggle off one-by-one in OBS.
std::vector<LiveUiNodeEntry> inspectLiveUiNodes(ObsUiFilterConfig const& filter);

// RAII guard that temporarily hides only the UI elements enabled in `filter`
// for the duration of an offscreen/backbuffer render, then restores every node's
// original state before returning.
class ScopedUiExclusion {
public:
    explicit ScopedUiExclusion(ObsUiFilterConfig const& filter, bool forceApply = true);
    ~ScopedUiExclusion();

    ScopedUiExclusion(ScopedUiExclusion const&) = delete;
    ScopedUiExclusion& operator=(ScopedUiExclusion const&) = delete;

    size_t hiddenCount() const {
        return m_hiddenNodes.size() + m_forcedHiddenNodes.size() + m_hiddenObjects.size();
    }

    // Draw the hidden nodes back onto the default framebuffer so the player
    // still sees them after a clean capture. Safe to call once, before destroy.
    void redrawForPlayer(bool includeFiltered = true);

private:
    struct HiddenObject {
        paimon::SafeNodeHandle<GameObject> obj;
        bool disabled2 = false;
        bool invisible = false;
        bool visible = true;
        bool hide = false;
        uint8_t opacity = 255;
    };

    void hideNode(cocos2d::CCNode* node);
    void hideGameObject(GameObject* obj);

    std::vector<std::pair<paimon::SafeNodeHandle<cocos2d::CCNode>, bool>> m_hiddenNodes;
    std::vector<std::pair<paimon::SafeNodeHandle<cocos2d::CCNode>, bool>> m_forcedHiddenNodes;
    std::vector<HiddenObject> m_hiddenObjects;

    bool m_redrawn = false;
    bool m_playerVisActive = false;
    bool m_hideP1 = false;
    bool m_hideP2 = false;
    paimon::SafeNodeHandle<PlayerObject> m_p1Ref;
    paimon::SafeNodeHandle<PlayerObject> m_p2Ref;
    PlayerVisState m_p1State{};
    PlayerVisState m_p2State{};
};

// Returns true if the OBS pipeline needs UI node exclusion during rendering.
bool needsCleanSceneRender(ObsUiFilterConfig const& filter);

} // namespace paimon::obs
