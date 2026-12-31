#include "ObsUiFilter.hpp"
#include "../core/ObsUtils.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include <Geode/binding/CCCircleWave.hpp>
#include <Geode/binding/CheckpointObject.hpp>
#include <Geode/binding/ExplodeItemNode.hpp>
#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include <Geode/binding/UILayer.hpp>
#include <Geode/cocos/kazmath/include/kazmath/GL/matrix.h>
#include <Geode/loader/Log.hpp>

#ifdef GEODE_IS_WINDOWS
#include <excpt.h>
#endif

#include <algorithm>
#include <cstring>
#include <string_view>
#include <unordered_set>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
LevelEditorLayer* liveLevelEditor() {
    auto* editor = LevelEditorLayer::get();
    if (!editor) return nullptr;
    auto* scene = CCDirector::get() ? CCDirector::get()->getRunningScene() : nullptr;
    return (scene && paimon::isDirectChildOf(scene, editor) && editor->isRunning()) ? editor : nullptr;
}
}

namespace paimon::obs {

namespace {

#ifdef GEODE_IS_WINDOWS
bool sehSafeCall(bool (*fn)(void*), void* ctx, bool* faulted = nullptr) noexcept {
    __try {
        return fn(ctx);
    } __except (GetExceptionCode() == 0xC0000005L
                    ? EXCEPTION_EXECUTE_HANDLER
                    : EXCEPTION_CONTINUE_SEARCH) {
        if (faulted) *faulted = true;
        return false;
    }
}
#else
bool sehSafeCall(bool (*fn)(void*), void* ctx, bool* = nullptr) {
    return fn(ctx);
}
#endif

struct ChildrenCollectCtx {
    CCNode* cur;
    std::unordered_set<CCNode*>* live;
    std::vector<CCNode*>* stack;
};

bool collectChildrenStep(void* p) {
    auto* c = static_cast<ChildrenCollectCtx*>(p);
    auto* kids = c->cur->getChildren();
    if (!kids) return true;
    for (auto* k : CCArrayExt<CCNode*>(kids)) {
        if (k && c->live->insert(k).second) c->stack->push_back(k);
    }
    return true;
}

std::unordered_set<CCNode*> collectLiveNodes(CCNode* root, CCNode* doNotExpand = nullptr) {
    std::unordered_set<CCNode*> live;
    if (!root) return live;
    std::vector<CCNode*> stack{root};
    live.insert(root);
    while (!stack.empty()) {
        CCNode* cur = stack.back();
        stack.pop_back();
        if (doNotExpand && cur == doNotExpand) continue;
        ChildrenCollectCtx ctx{cur, &live, &stack};
        (void)sehSafeCall(&collectChildrenStep, &ctx);
    }
    return live;
}

bool isKnownModOverlayId(std::string_view id) noexcept {
    if (id.empty()) return false;
    static std::unordered_set<std::string_view> const kModIds = {
        "mat.run-info/RunInfoWidget",
        "cheeseworks.speedruntimer/timer",
        "sawblade.dim_mode/opacityLabel",
        "zilko.xdbot/state-label",
        "zilko.xdbot/frame-label",
        "zilko.xdbot/recording-audio-label",
        "zilko.xdbot/button-menu",
        "tobyadd.gdh/labels_top_left",
        "tobyadd.gdh/labels_top_right",
        "tobyadd.gdh/labels_bottom_left",
        "tobyadd.gdh/labels_bottom_right",
        "tobyadd.gdh/labels_bottom",
        "tobyadd.gdh/labels_top",
        "thesillydoggo.qolmod/noclip-tint-overlay",
        "eclipse.eclipse-menu/hitboxes",
        "eclipse.eclipse-menu/show-trajectory-draw-node",
        "eclipse.eclipse-menu/labels",
        "absolllute.megahack/labels",
        "ninxout.prismatic/status",
    };
    if (kModIds.contains(id)) return true;

    return containsCaseInsensitive(id, "megahack") ||
           containsCaseInsensitive(id, "eclipse-menu") ||
           containsCaseInsensitive(id, "qolmod") ||
           containsCaseInsensitive(id, "tobyadd.gdh") ||
           containsCaseInsensitive(id, "run-info") ||
           containsCaseInsensitive(id, "speedruntimer") ||
           containsCaseInsensitive(id, "xdbot") ||
           containsCaseInsensitive(id, "cps") ||
           containsCaseInsensitive(id, "cheat-indicator") ||
           containsCaseInsensitive(id, "noclip") ||
           containsCaseInsensitive(id, "startpos-switcher");
}

bool isHitboxOrDebugId(std::string_view id) noexcept {
    if (id.empty()) return false;
    return containsCaseInsensitive(id, "hitbox") ||
           containsCaseInsensitive(id, "trajectory") ||
           containsCaseInsensitive(id, "debugdraw");
}

bool isGlobedId(std::string_view id) noexcept {
    return id.starts_with("dankmeme.globed2/");
}

bool isPaimonOverlayId(std::string_view id) noexcept {
    if (id.empty()) return false;
    return id.starts_with("flozwer.paimbnails2/") ||
           id.find("paimon-obs") != std::string_view::npos ||
           id.find("status-dock") != std::string_view::npos ||
           id.find("paimon-pet") != std::string_view::npos;
}

bool isForcedObsOverlayId(std::string_view id) noexcept {
    if (id.empty()) return false;
    return id.find("paimon-obs") != std::string_view::npos ||
           id.find("obs-node-inspector-popup") != std::string_view::npos;
}

void collectForcedOverlayNodes(CCDirector* director, std::vector<CCNode*>& out) {
    if (!director) return;
    auto scan = [&](CCNode* root) {
        if (!root) return;
        if (auto* kids = root->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(kids)) {
                if (!child || !isForcedObsOverlayId(child->getID())) continue;
                if (std::find(out.begin(), out.end(), child) == out.end()) out.push_back(child);
            }
        }
    };
    scan(director->getNotificationNode());
    scan(director->getRunningScene());
}

bool hasVisibleForcedObsOverlay() {
    auto* director = CCDirector::get();
    if (!director) return false;
    std::vector<CCNode*> forcedNodes;
    collectForcedOverlayNodes(director, forcedNodes);
    for (auto* node : forcedNodes) {
        if (!node) continue;
        bool visible = true;
        for (auto* cur = node; cur; cur = cur->getParent()) {
            if (!cur->isVisible()) {
                visible = false;
                break;
            }
        }
        if (visible) return true;
    }
    return false;
}

std::string nodeKeyForInspector(CCNode* node, std::string const& prefix, int index) {
    if (!node) return {};
    std::string id = node->getID();
    if (!id.empty()) return id;
    return fmt::format("{}#{}[{}]", prefix, index, typeid(*node).name());
}

std::string friendlyLabelForNode(CCNode* node, std::string const& fallbackId) {
    if (!node) return fallbackId;
    if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(node)) {
        char const* txt = lbl->getString();
        if (txt && txt[0]) {
            std::string preview(txt);
            if (preview.size() > 26) preview = preview.substr(0, 23) + "...";
            return fmt::format("{} (\"{}\")", fallbackId, preview);
        }
    }
    return fallbackId;
}

struct NodeInspectCtx {
    CCNode* node = nullptr;
    std::string id;
    std::string cls;
    int zOrder = 0;
    bool visible = true;
    bool skipSubtree = false;
};

bool inspectNodeStep(void* p) {
    auto* c = static_cast<NodeInspectCtx*>(p);
    if (!c->node) return false;
    c->id = c->node->getID();
    c->cls = typeid(*c->node).name();
    c->zOrder = c->node->getZOrder();
    c->visible = c->node->isVisible();
    c->skipSubtree = typeinfo_cast<CCSpriteBatchNode*>(c->node) != nullptr ||
                     typeinfo_cast<CCParticleSystem*>(c->node) != nullptr ||
                     typeinfo_cast<GameObject*>(c->node) != nullptr;
    return true;
}

bool visitNodeStep(void* p) {
    auto* n = static_cast<CCNode*>(p);
    if (!n || !n->getParent()) return false;
    n->visit();
    return true;
}

} // namespace

bool needsCleanSceneRender(ObsUiFilterConfig const& filter) {
    return filter.anyHidden() || hasVisibleForcedObsOverlay();
}

std::vector<LiveUiNodeEntry> inspectLiveUiNodes(ObsUiFilterConfig const& filter) {
    std::vector<LiveUiNodeEntry> entries;
    auto* director = CCDirector::get();
    if (!director) return entries;

    std::unordered_set<CCNode*> seen;
    auto pushEntry = [&](CCNode* n, std::string id, std::string display, std::string cat) {
        if (!n || !seen.insert(n).second) return;
        LiveUiNodeEntry e;
        e.node = n;
        e.id = std::move(id);
        e.displayName = std::move(display);
        e.category = std::move(cat);
        e.zOrder = n->getZOrder();
        e.visibleOnScreen = n->isVisible();
        e.hiddenInObs = filter.isCustomIdHidden(e.id);
        entries.push_back(std::move(e));
    };

    if (auto* pl = paimon::getLivePlayLayer()) {
        auto live = collectLiveNodes(pl, pl->m_objectLayer);
        if (pl->m_progressBar && live.count(pl->m_progressBar)) {
            pushEntry(pl->m_progressBar, "gd/progress-bar", "Progress Bar (GD)", "GD HUD");
        }
        if (pl->m_percentageLabel && live.count(pl->m_percentageLabel)) {
            pushEntry(pl->m_percentageLabel, "gd/percentage-label", "Percentage Label (%)", "GD HUD");
        }
        if (pl->m_attemptLabel && live.count(pl->m_attemptLabel)) {
            pushEntry(pl->m_attemptLabel, "gd/attempt-label", "Attempt Counter", "GD HUD");
        }
        if (pl->m_infoLabel && live.count(pl->m_infoLabel)) {
            pushEntry(pl->m_infoLabel, "gd/info-label", "Level Info / Debug Text", "GD HUD");
        }
        if (pl->m_debugDrawNode && live.count(pl->m_debugDrawNode)) {
            pushEntry(pl->m_debugDrawNode, "gd/debug-draw", "GD Hitboxes / Debug Draw", "GD HUD");
        }
        if (pl->m_uiTriggerUI && live.count(pl->m_uiTriggerUI)) {
            pushEntry(pl->m_uiTriggerUI, "gd/ui-trigger-layer", "Level UI Triggers", "GD HUD");
        }
        if (pl->m_uiLayer && live.count(pl->m_uiLayer)) {
            if (pl->m_uiLayer->m_pauseBtn && live.count(pl->m_uiLayer->m_pauseBtn)) {
                pushEntry(pl->m_uiLayer->m_pauseBtn, "gd/pause-button", "Pause Button", "GD HUD");
            }
            if (pl->m_uiLayer->m_checkpointMenu && live.count(pl->m_uiLayer->m_checkpointMenu)) {
                pushEntry(pl->m_uiLayer->m_checkpointMenu, "gd/practice-menu", "Practice Checkpoint Buttons", "GD HUD");
            }
            if (auto* kids = pl->m_uiLayer->getChildren()) {
                int idx = 0;
                for (auto* ch : CCArrayExt<CCNode*>(kids)) {
                    if (!ch || !live.count(ch) || seen.count(ch)) continue;
                    std::string id = nodeKeyForInspector(ch, "uilayer", idx++);
                    std::string disp = friendlyLabelForNode(ch, id);
                    std::string cat = (id.find('/') != std::string::npos) ? "Mod UI" : "UILayer";
                    pushEntry(ch, std::move(id), std::move(disp), std::move(cat));
                }
            }
        }

        std::vector<CCNode*> stack{pl};
        int depthGuard = 0;
        while (!stack.empty() && depthGuard++ < 400) {
            CCNode* cur = stack.back();
            stack.pop_back();
            auto* kids = cur->getChildren();
            if (!kids) continue;
            int idx = 0;
            for (auto* child : CCArrayExt<CCNode*>(kids)) {
                if (!child || !live.count(child)) continue;
                NodeInspectCtx ctx{};
                ctx.node = child;
                if (!sehSafeCall(&inspectNodeStep, &ctx)) continue;
                if (ctx.skipSubtree) continue;
                if (child == pl->m_objectLayer || child == pl->m_shaderLayer ||
                    child == pl->m_background || child == pl->m_middleground ||
                    child == pl->m_groundLayer || child == pl->m_groundLayer2 ||
                    child == pl->m_inShaderObjectLayer || child == pl->m_aboveShaderObjectLayer ||
                    child == pl->m_objectParent || child == pl->m_inShaderParent ||
                    child == pl->m_aboveShaderParent || child == pl->m_uiLayer) {
                    continue;
                }
                bool interesting = !ctx.id.empty() ||
                                   typeinfo_cast<CCMenu*>(child) != nullptr ||
                                   typeinfo_cast<CCLabelBMFont*>(child) != nullptr ||
                                   typeinfo_cast<CCLabelTTF*>(child) != nullptr ||
                                   ctx.zOrder >= 10;
                if (interesting) {
                    std::string key = !ctx.id.empty()
                        ? ctx.id
                        : nodeKeyForInspector(child, "playlayer", idx);
                    std::string cat = "PlayLayer Node";
                    if (isGlobedId(key)) cat = "Globed";
                    else if (isPaimonOverlayId(key)) cat = "Paimbnails";
                    else if (key.find('/') != std::string::npos) cat = "Mod UI";
                    pushEntry(child, key, friendlyLabelForNode(child, key), std::move(cat));
                }
                ++idx;
                if (cur == pl) stack.push_back(child);
            }
        }
    } else if (auto* ed = liveLevelEditor()) {
        if (auto* kids = ed->getChildren()) {
            int idx = 0;
            for (auto* child : CCArrayExt<CCNode*>(kids)) {
                if (!child || child == ed->m_objectLayer) continue;
                NodeInspectCtx ctx{};
                ctx.node = child;
                if (!sehSafeCall(&inspectNodeStep, &ctx)) continue;
                if (ctx.skipSubtree) continue;
                std::string key = !ctx.id.empty() ? ctx.id : nodeKeyForInspector(child, "editor", idx);
                std::string cat = isPaimonOverlayId(key) ? "Paimbnails" : ((key.find('/') != std::string::npos) ? "Mod UI" : "GD HUD");
                pushEntry(child, key, friendlyLabelForNode(child, key), std::move(cat));
                ++idx;
            }
        }
    }

    if (auto* scene = director->getRunningScene()) {
        int idx = 0;
        for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
            if (!child || child == paimon::getLivePlayLayer() || child == liveLevelEditor()) continue;
            NodeInspectCtx ctx{};
            ctx.node = child;
            if (!sehSafeCall(&inspectNodeStep, &ctx)) continue;
            std::string key = !ctx.id.empty()
                ? ctx.id
                : nodeKeyForInspector(child, "scene", idx);
            std::string cat = isPaimonOverlayId(key) ? "Paimbnails" : "Scene Overlay";
            pushEntry(child, key, friendlyLabelForNode(child, key), std::move(cat));
            ++idx;
        }
    }

    if (auto* notif = director->getNotificationNode()) {
        pushEntry(notif, "gd/notification-node", "Notifications / Toast Layer", "Overlay");
        if (auto* kids = notif->getChildren()) {
            int idx = 0;
            for (auto* child : CCArrayExt<CCNode*>(kids)) {
                if (!child) continue;
                NodeInspectCtx ctx{};
                ctx.node = child;
                if (!sehSafeCall(&inspectNodeStep, &ctx)) continue;
                std::string key = !ctx.id.empty()
                    ? ctx.id
                    : nodeKeyForInspector(child, "notif", idx);
                pushEntry(child, key, friendlyLabelForNode(child, key), "Overlay");
                ++idx;
            }
        }
    }

    return entries;
}

ScopedUiExclusion::ScopedUiExclusion(ObsUiFilterConfig const& filter, bool forceApply) {
    if (!forceApply) return;

    auto* director = CCDirector::get();
    if (!director) return;

    bool const filterHidden = filter.anyHidden();
    std::vector<CCNode*> forcedNodes;
    collectForcedOverlayNodes(director, forcedNodes);
    if (!filterHidden && forcedNodes.empty()) return;

    for (auto* node : forcedNodes) {
        if (!node || !node->isVisible()) continue;
        m_forcedHiddenNodes.emplace_back(paimon::SafeNodeHandle<CCNode>(node), true);
        node->setVisible(false);
    }

    if (!filterHidden) return;

    if (auto* pl = paimon::getLivePlayLayer()) {
        auto live = collectLiveNodes(pl, pl->m_objectLayer);

        if (filter.hideProgressBar) {
            if (pl->m_progressBar && live.count(pl->m_progressBar)) hideNode(pl->m_progressBar);
            if (auto* bar = pl->getChildByID("paimon-custom-progress-bar")) {
                if (live.count(bar)) hideNode(bar);
            }
        }
        if (filter.hidePercentage && pl->m_percentageLabel && live.count(pl->m_percentageLabel)) {
            hideNode(pl->m_percentageLabel);
        }
        if (filter.hideAttemptLabel && pl->m_attemptLabel && live.count(pl->m_attemptLabel)) {
            hideNode(pl->m_attemptLabel);
        }
        if (filter.hideInfoLabel && pl->m_infoLabel && live.count(pl->m_infoLabel)) {
            hideNode(pl->m_infoLabel);
        }
        if (filter.hideUITriggerUI && pl->m_uiTriggerUI && live.count(pl->m_uiTriggerUI)) {
            hideNode(pl->m_uiTriggerUI);
        }
        if (filter.hideHitboxesDebug && pl->m_debugDrawNode && live.count(pl->m_debugDrawNode)) {
            hideNode(pl->m_debugDrawNode);
            if (auto* ddParent = pl->m_debugDrawNode->getParent();
                ddParent && ddParent != pl && ddParent != pl->m_objectLayer && live.count(ddParent)) {
                hideNode(ddParent);
            }
        }

        if (auto* ui = pl->m_uiLayer; ui && live.count(ui)) {
            if (filter.hidePauseButton && ui->m_pauseBtn && live.count(ui->m_pauseBtn)) {
                hideNode(ui->m_pauseBtn);
            }
            if (filter.hidePracticeButtons && ui->m_checkpointMenu && live.count(ui->m_checkpointMenu)) {
                hideNode(ui->m_checkpointMenu);
            }
            if (filter.hidePlatformerControls) {
                if (ui->m_uiNodes) {
                    for (auto* n : CCArrayExt<CCNode*>(ui->m_uiNodes)) {
                        if (n && live.count(n)) hideNode(n);
                    }
                }
                if (ui->m_controllerButtons) {
                    for (auto* n : CCArrayExt<CCNode*>(ui->m_controllerButtons)) {
                        if (n && live.count(n)) hideNode(n);
                    }
                }
                if (auto* kids = ui->getChildren()) {
                    for (auto* ch : CCArrayExt<CCNode*>(kids)) {
                        if (!ch || !live.count(ch)) continue;
                        std::string id = ch->getID();
                        if (containsCaseInsensitive(id, "platformer") ||
                            containsCaseInsensitive(id, "dpad") ||
                            containsCaseInsensitive(id, "movement") ||
                            containsCaseInsensitive(id, "jump")) {
                            hideNode(ch);
                        }
                    }
                }
            }
            if (auto* kids = ui->getChildren()) {
                int idx = 0;
                for (auto* ch : CCArrayExt<CCNode*>(kids)) {
                    if (!ch || !live.count(ch)) continue;
                    std::string id = nodeKeyForInspector(ch, "uilayer", idx++);
                    if (filter.isCustomIdHidden(id) || filter.isCustomIdHidden(ch->getID())) {
                        hideNode(ch);
                    }
                }
            }
        }

        if (filter.isCustomIdHidden("gd/progress-bar") && pl->m_progressBar && live.count(pl->m_progressBar)) {
            hideNode(pl->m_progressBar);
        }
        if (filter.isCustomIdHidden("gd/percentage-label") && pl->m_percentageLabel && live.count(pl->m_percentageLabel)) {
            hideNode(pl->m_percentageLabel);
        }
        if (filter.isCustomIdHidden("gd/attempt-label") && pl->m_attemptLabel && live.count(pl->m_attemptLabel)) {
            hideNode(pl->m_attemptLabel);
        }
        if (filter.isCustomIdHidden("gd/info-label") && pl->m_infoLabel && live.count(pl->m_infoLabel)) {
            hideNode(pl->m_infoLabel);
        }
        if (filter.isCustomIdHidden("gd/debug-draw") && pl->m_debugDrawNode && live.count(pl->m_debugDrawNode)) {
            hideNode(pl->m_debugDrawNode);
        }
        if (filter.isCustomIdHidden("gd/ui-trigger-layer") && pl->m_uiTriggerUI && live.count(pl->m_uiTriggerUI)) {
            hideNode(pl->m_uiTriggerUI);
        }
        if (pl->m_uiLayer && live.count(pl->m_uiLayer)) {
            if (filter.isCustomIdHidden("gd/pause-button") && pl->m_uiLayer->m_pauseBtn) {
                hideNode(pl->m_uiLayer->m_pauseBtn);
            }
            if (filter.isCustomIdHidden("gd/practice-menu") && pl->m_uiLayer->m_checkpointMenu) {
                hideNode(pl->m_uiLayer->m_checkpointMenu);
            }
        }

        if (filter.hidePracticeCheckpoints && pl->m_isPracticeMode) {
            if (auto* cp = pl->getLastCheckpoint()) {
                hideGameObject(cp->m_physicalCheckpointObject);
            }
            if (pl->m_checkpointArray) {
                for (auto* cp : CCArrayExt<CheckpointObject*>(pl->m_checkpointArray)) {
                    if (cp) hideGameObject(cp->m_physicalCheckpointObject);
                }
            }
        }

        if (filter.hideParticlesAndEffects) {
            if (pl->m_circleWaveArray) {
                for (auto* cw : CCArrayExt<CCCircleWave*>(pl->m_circleWaveArray)) {
                    if (cw && cw->getParent()) hideNode(cw);
                }
            }
            if (pl->m_objectLayer && pl->m_objectLayer->getParent()) {
                for (auto* ch : CCArrayExt<CCNode*>(pl->m_objectLayer->getChildren())) {
                    if (ch && (typeinfo_cast<ExplodeItemNode*>(ch) || typeinfo_cast<CCParticleSystem*>(ch))) {
                        hideNode(ch);
                    }
                }
            }
        }

        if (filter.hidePlayer1 || filter.hidePlayer2) {
            m_playerVisActive = true;
            m_hideP1 = filter.hidePlayer1;
            m_hideP2 = filter.hidePlayer2;
            if (m_hideP1 && pl->m_player1) {
                m_p1Ref = pl->m_player1;
                paimTogglePlayer(pl->m_player1, m_p1State, true);
            }
            if (m_hideP2 && pl->m_player2) {
                m_p2Ref = pl->m_player2;
                paimTogglePlayer(pl->m_player2, m_p2State, true);
            }
        }

        std::unordered_set<CCNode*> gameplayRoots;
        auto markRoot = [&](CCNode* n) {
            if (n && live.count(n)) gameplayRoots.insert(n);
        };
        markRoot(pl->m_objectLayer);
        markRoot(pl->m_shaderLayer);
        markRoot(pl->m_background);
        markRoot(pl->m_middleground);
        markRoot(pl->m_groundLayer);
        markRoot(pl->m_groundLayer2);
        markRoot(pl->m_inShaderObjectLayer);
        markRoot(pl->m_aboveShaderObjectLayer);
        markRoot(pl->m_objectParent);
        markRoot(pl->m_inShaderParent);
        markRoot(pl->m_aboveShaderParent);

        std::vector<CCNode*> stack{pl};
        int budget = 0;
        while (!stack.empty() && budget++ < 500) {
            CCNode* cur = stack.back();
            stack.pop_back();
            auto* kids = cur->getChildren();
            if (!kids) continue;
            int idx = 0;
            for (auto* child : CCArrayExt<CCNode*>(kids)) {
                if (!child || !live.count(child)) continue;
                if (gameplayRoots.count(child)) continue;

                NodeInspectCtx ctx{};
                ctx.node = child;
                if (!sehSafeCall(&inspectNodeStep, &ctx)) continue;

                bool matched = false;
                if (filter.hideGlobedPlayers && isGlobedId(ctx.id)) {
                    matched = true;
                } else if (filter.hideHitboxesDebug && isHitboxOrDebugId(ctx.id)) {
                    matched = true;
                } else if (filter.hidePaimonOverlays && isPaimonOverlayId(ctx.id)) {
                    matched = true;
                } else if (filter.hideModOverlays && (isKnownModOverlayId(ctx.id) ||
                           (cur == pl && ctx.id.find('/') != std::string::npos && !isGlobedId(ctx.id) && !isPaimonOverlayId(ctx.id)))) {
                    matched = true;
                } else if (!filter.customHiddenIds.empty()) {
                    std::string key = !ctx.id.empty() ? ctx.id : nodeKeyForInspector(child, "playlayer", idx);
                    if (filter.isCustomIdHidden(key) || filter.isCustomIdHidden(ctx.id)) {
                        matched = true;
                    }
                }

                ++idx;
                if (matched) {
                    hideNode(child);
                    continue;
                }
                if (!ctx.skipSubtree && cur == pl) {
                    stack.push_back(child);
                }
            }
        }
    } else if (auto* ed = liveLevelEditor()) {
        if (auto* kids = ed->getChildren()) {
            int idx = 0;
            for (auto* child : CCArrayExt<CCNode*>(kids)) {
                if (!child || child == ed->m_objectLayer) continue;
                NodeInspectCtx ctx{};
                ctx.node = child;
                if (!sehSafeCall(&inspectNodeStep, &ctx)) continue;
                std::string key = !ctx.id.empty() ? ctx.id : nodeKeyForInspector(child, "editor", idx++);
                bool matched = false;
                if (filter.hidePaimonOverlays && isPaimonOverlayId(key)) matched = true;
                else if (filter.hideModOverlays && key.find('/') != std::string::npos && !isPaimonOverlayId(key)) matched = true;
                else if (filter.isCustomIdHidden(key) || filter.isCustomIdHidden(ctx.id)) matched = true;
                if (matched) hideNode(child);
            }
        }
    }

    if (auto* scene = director->getRunningScene()) {
        auto* pl = paimon::getLivePlayLayer();
        auto* ed = liveLevelEditor();
        int idx = 0;
        for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
            if (!child || child == pl || child == ed) continue;
            NodeInspectCtx ctx{};
            ctx.node = child;
            if (!sehSafeCall(&inspectNodeStep, &ctx)) continue;

            std::string key = !ctx.id.empty() ? ctx.id : nodeKeyForInspector(child, "scene", idx++);
            bool matched = false;
            if (filter.hidePauseMenu && (typeinfo_cast<PauseLayer*>(child) != nullptr ||
                typeinfo_cast<FLAlertLayer*>(child) != nullptr ||
                ctx.cls.find("Popup") != std::string::npos ||
                ctx.cls.find("PauseLayer") != std::string::npos)) {
                matched = true;
            } else if (filter.hidePaimonOverlays && isPaimonOverlayId(key)) {
                matched = true;
            } else if (filter.hideModOverlays && key.find('/') != std::string::npos && !isPaimonOverlayId(key)) {
                matched = true;
            } else if (filter.isCustomIdHidden(key) || filter.isCustomIdHidden(ctx.id)) {
                matched = true;
            }
            if (matched) hideNode(child);
        }
    }

    if (auto* notif = director->getNotificationNode()) {
        if (filter.hidePaimonOverlays || filter.isCustomIdHidden("gd/notification-node")) {
            hideNode(notif);
        } else if (!filter.customHiddenIds.empty() && notif->getChildren()) {
            int idx = 0;
            for (auto* child : CCArrayExt<CCNode*>(notif->getChildren())) {
                if (!child) continue;
                NodeInspectCtx ctx{};
                ctx.node = child;
                if (!sehSafeCall(&inspectNodeStep, &ctx)) continue;
                std::string key = !ctx.id.empty() ? ctx.id : nodeKeyForInspector(child, "notif", idx++);
                if (filter.isCustomIdHidden(key) || filter.isCustomIdHidden(ctx.id)) {
                    hideNode(child);
                }
            }
        }
    }
}

void ScopedUiExclusion::redrawForPlayer(bool includeFiltered) {
    if (m_redrawn) return;
    m_redrawn = true;

    auto drawInPlace = [](CCNode* node) {
        if (!node || !node->getParent()) return;
        node->setVisible(true);
        kmGLMatrixMode(KM_GL_MODELVIEW);
        kmGLPushMatrix();
        if (auto* parent = node->getParent()) {
            auto t = parent->nodeToWorldTransform();
            kmMat4 m{};
            m.mat[0] = t.a;
            m.mat[1] = t.b;
            m.mat[4] = t.c;
            m.mat[5] = t.d;
            m.mat[10] = 1.f;
            m.mat[12] = t.tx;
            m.mat[13] = t.ty;
            m.mat[15] = 1.f;
            kmGLMultMatrix(&m);
        }
        (void)sehSafeCall(&visitNodeStep, node);
        kmGLPopMatrix();
    };

    auto drawList = [&](std::vector<std::pair<paimon::SafeNodeHandle<CCNode>, bool>> const& list) {
        std::unordered_set<CCNode*> hidden;
        hidden.reserve(list.size());
        for (auto const& [handle, wasVisible] : list) {
            (void)wasVisible;
            if (auto* n = handle.get()) hidden.insert(n);
        }
        for (auto const& [handle, wasVisible] : list) {
            auto* node = handle.get();
            if (!node || !wasVisible) continue;
            bool coveredByParent = false;
            for (auto* parent = node->getParent(); parent; parent = parent->getParent()) {
                if (hidden.count(parent)) {
                    coveredByParent = true;
                    break;
                }
            }
            if (!coveredByParent) drawInPlace(node);
        }
    };

    if (includeFiltered) drawList(m_hiddenNodes);
    drawList(m_forcedHiddenNodes);

    if (includeFiltered) {
        for (auto& obj : m_hiddenObjects) {
            auto* g = obj.obj.get();
            if (!g || !obj.visible) continue;
            g->m_isDisabled2 = obj.disabled2;
            g->m_isInvisible = obj.invisible;
            g->setVisible(true);
            g->m_isHide = obj.hide;
            g->setOpacity(obj.opacity);
            drawInPlace(g);
        }

        if (m_playerVisActive) {
            if (m_hideP1) {
                if (auto* p = m_p1Ref.get()) {
                    paimTogglePlayer(p, m_p1State, false);
                    drawInPlace(p);
                }
            }
            if (m_hideP2) {
                if (auto* p = m_p2Ref.get()) {
                    paimTogglePlayer(p, m_p2State, false);
                    drawInPlace(p);
                }
            }
            m_playerVisActive = false;
        }
    }
}

ScopedUiExclusion::~ScopedUiExclusion() {
    for (auto& [handle, wasVisible] : m_hiddenNodes) {
        if (auto* n = handle.get()) {
            if (auto* pause = typeinfo_cast<PauseLayer*>(n)) {
                auto* pl = paimon::getLivePlayLayer();
                if (!pl || !pl->m_isPaused) continue;
                (void)pause;
            }
            n->setVisible(wasVisible);
        }
    }
    for (auto& [handle, wasVisible] : m_forcedHiddenNodes) {
        if (auto* n = handle.get()) n->setVisible(wasVisible);
    }
    for (auto& obj : m_hiddenObjects) {
        if (auto* g = obj.obj.get()) {
            g->m_isDisabled2 = obj.disabled2;
            g->m_isInvisible = obj.invisible;
            g->setVisible(obj.visible);
            g->m_isHide = obj.hide;
            g->setOpacity(obj.opacity);
        }
    }
    if (m_playerVisActive) {
        if (m_hideP1) {
            if (auto* p = m_p1Ref.get()) paimTogglePlayer(p, m_p1State, false);
        }
        if (m_hideP2) {
            if (auto* p = m_p2Ref.get()) paimTogglePlayer(p, m_p2State, false);
        }
    }
}

void ScopedUiExclusion::hideNode(CCNode* node) {
    if (!node || !node->isVisible()) return;
    m_hiddenNodes.emplace_back(paimon::SafeNodeHandle<CCNode>(node), true);
    node->setVisible(false);
}

void ScopedUiExclusion::hideGameObject(GameObject* obj) {
    if (!obj) return;
    if (obj->m_isInvisible && !obj->isVisible() && obj->getOpacity() == 0) return;
    HiddenObject st;
    st.obj = obj;
    st.disabled2 = obj->m_isDisabled2;
    st.invisible = obj->m_isInvisible;
    st.visible = obj->isVisible();
    st.hide = obj->m_isHide;
    st.opacity = obj->getOpacity();
    m_hiddenObjects.push_back(st);

    obj->m_isDisabled2 = true;
    obj->m_isInvisible = true;
    obj->setOpacity(0);
    obj->setVisible(false);
    obj->m_isHide = true;
}

} // namespace paimon::obs
