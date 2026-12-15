#include "PaiSceneVisualizer.hpp"
#include "PaiAssetPickerPopup.hpp"
#include "../kernel/PaimonAssetResolver.hpp"
#include "../kernel/PaimonKernel.hpp"

#include "../../../ui/PaimonPopup.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <Geode/binding/CreatorLayer.hpp>
#include <Geode/binding/GJGarageLayer.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/LevelSearchLayer.hpp>
#include <Geode/binding/LevelSelectLayer.hpp>
#include <Geode/binding/MenuLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <set>

using namespace geode::prelude;

namespace paimon::mods {

namespace {

using paimon::loc::tx;

struct PairDef {
    char const* key;
    char const* es;
    char const* en;
};

constexpr std::array<char const*, 5> kLiveLayers = {
    "MenuLayer",
    "CreatorLayer",
    "GJGarageLayer",
    "LevelSearchLayer",
    "LevelSelectLayer"
};

constexpr std::array<PairDef, 7> kColorPresets = {{
    {"#FFFFFF", "Blanco", "White"},
    {"#FFD84D", "Oro", "Gold"},
    {"#55F2FF", "Cian", "Cyan"},
    {"#FF6BCE", "Rosa", "Pink"},
    {"#66FF99", "Verde", "Green"},
    {"#FF6666", "Rojo", "Red"},
    {"#B980FF", "Violeta", "Violet"},
}};

constexpr std::array<PairDef, 7> kConditions = {{
    {"always", "Siempre visible", "Always visible"},
    {"has_account", "Con cuenta GD", "With GD account"},
    {"fps_60", "Si FPS >= 60", "If FPS >= 60"},
    {"var_active", "Si var 'activo'=1", "If var 'activo'=1"},
    {"only_practice", "Nivel: Practica", "Level: Practice"},
    {"pct_50", "Nivel: % >= 50", "Level: % >= 50"},
    {"hidden", "Oculto al iniciar", "Hidden on start"},
}};

constexpr std::array<PairDef, 6> kButtonActions = {{
    {"notify", "Notificar", "Notify"},
    {"goto_garage", "Ir a Garage", "Go to Garage"},
    {"goto_creator", "Ir a Creator", "Go to Creator"},
    {"open_mods", "Abrir Paimon Mods", "Open Paimon Mods"},
    {"sfx", "Reproducir SFX", "Play SFX"},
    {"signal", "Emitir Senal", "Emit Signal"},
}};

constexpr std::array<char const*, 6> kLoopAnims = {
    "none", "float", "pulse", "spin", "wobble", "rainbow"
};

std::string eventKindForLayer(std::string const& layer) {
    if (layer == "MenuLayer") return "event.menu_opened";
    if (layer == "CreatorLayer") return "event.creator_opened";
    if (layer == "GJGarageLayer") return "event.garage_opened";
    if (layer == "LevelSearchLayer") return "event.search_opened";
    return "event.mod_loaded";
}

std::string labelForPair(
    auto const& arr, std::string const& key, char const* fallbackEs, char const* fallbackEn) {
    for (auto const& e : arr) {
        if (key == e.key) return tx(e.es, e.en);
    }
    return tx(fallbackEs, fallbackEn);
}

std::string nextKeyInPairArray(auto const& arr, std::string const& cur) {
    for (size_t i = 0; i < arr.size(); ++i) {
        if (cur == arr[i].key) {
            return arr[(i + 1) % arr.size()].key;
        }
    }
    return arr[0].key;
}

float parseFloatOr(std::string const& s, float fb) {
    if (s.empty()) return fb;
    return geode::utils::numFromString<float>(s).unwrapOr(fb);
}

int parseIntOr(std::string const& s, int fb) {
    if (s.empty()) return fb;
    return geode::utils::numFromString<int>(s).unwrapOr(fb);
}

// Small modal popup to pick an existing real GD/Geode Node-ID from the live preview layer
class VanillaNodePickerPopup final : public PaimonPopup {
public:
    static VanillaNodePickerPopup* create(
        std::string const& layerName,
        std::vector<std::string> nodeIds,
        std::function<void(std::string const&)> onPicked) {
        auto* ret = new VanillaNodePickerPopup();
        if (ret && ret->init(layerName, std::move(nodeIds), std::move(onPicked))) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

private:
    bool init(std::string const& layerName, std::vector<std::string> nodeIds,
              std::function<void(std::string const&)> onPicked) {
        if (!PaimonPopup::init(310.f, 250.f)) return false;
        setTitle(fmt::format(fmt::runtime(tx("Nodos reales en {}", "Real nodes in {}")), layerName), "goldFont.fnt", 0.56f, 16.f);

        auto sz = m_mainLayer->getContentSize();
        CCSize listSz{sz.width - 28.f, sz.height - 54.f};
        auto* bg = paimon::ui::makeInset(listSz, 110);
        bg->setPosition({14.f, 14.f});
        m_mainLayer->addChild(bg, 1);

        auto* scroll = ScrollLayer::create(listSz);
        scroll->setAnchorPoint({0.f, 0.f});
        scroll->setPosition({14.f, 14.f});
        scroll->setStealingTouches(true);
        m_mainLayer->addChild(scroll, 2);

        float rowH = 22.f;
        float totalH = std::max(listSz.height, static_cast<float>(nodeIds.size()) * (rowH + 3.f) + 10.f);
        auto* content = scroll->m_contentLayer;
        content->setContentSize({listSz.width, totalH});

        auto* menu = paimon::ui::makeZeroMenu();
        menu->setContentSize({listSz.width, totalH});
        content->addChild(menu, 1);

        float y = totalH - 6.f;
        for (auto const& id : nodeIds) {
            auto* btn = paimon::ui::makeButton(id.c_str(), [this, id, onPicked] {
                if (onPicked) onPicked(id);
                this->onClose(nullptr);
            }, paimon::ui::Btn::Blue, listSz.width - 16.f, 0.36f);
            btn->setPosition({listSz.width * 0.5f, y - rowH * 0.5f});
            menu->addChild(btn);
            y -= (rowH + 3.f);
        }
        scroll->moveToTop();
        return true;
    }
};

} // namespace

PaiSceneVisualizer* PaiSceneVisualizer::create(
    PmodDocument doc,
    std::function<void(PmodDocument const&)> onApplied) {
    auto* ret = new PaiSceneVisualizer();
    if (ret && ret->init(std::move(doc), std::move(onApplied))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

void PaiSceneVisualizer::open(
    PmodDocument doc,
    std::function<void(PmodDocument const&)> onApplied) {
    auto* layer = create(std::move(doc), std::move(onApplied));
    if (!layer) return;
    auto* scene = CCScene::create();
    scene->addChild(layer);
    CCDirector::get()->pushScene(CCTransitionFade::create(0.18f, scene));
}

bool PaiSceneVisualizer::init(PmodDocument doc, std::function<void(PmodDocument const&)> onApplied) {
    if (!CCLayer::init()) return false;
    m_doc = std::move(doc);
    m_onApplied = std::move(onApplied);

    setKeypadEnabled(true);
    setMouseEnabled(true);
    loadFromDoc();

    auto win = CCDirector::get()->getWinSize();

    m_stageRoot = CCNode::create();
    m_stageRoot->setContentSize(win);
    m_stageRoot->setPosition({0.f, 0.f});
    addChild(m_stageRoot, 1);

    m_overlayAssetsRoot = CCNode::create();
    m_overlayAssetsRoot->setContentSize(win);
    m_overlayAssetsRoot->setPosition({0.f, 0.f});
    addChild(m_overlayAssetsRoot, 20);

    m_topBar = CCNode::create();
    m_topBar->setContentSize({win.width, 28.f});
    m_topBar->setPosition({0.f, win.height - 28.f});
    addChild(m_topBar, 50);

    m_inspectorRoot = CCNode::create();
    m_inspectorRoot->setContentSize({168.f, win.height - 34.f});
    m_inspectorRoot->setPosition({win.width - 172.f, 4.f});
    addChild(m_inspectorRoot, 55);

    m_collapseBtnMenu = paimon::ui::makeZeroMenu();
    addChild(m_collapseBtnMenu, 60);

    m_statusLabel = paimon::ui::makeLabel("", win.width - 190.f, 0.28f, paimon::ui::palette::gold);
    m_statusLabel->setAnchorPoint({0.f, 0.f});
    m_statusLabel->setPosition({8.f, 6.f});
    addChild(m_statusLabel, 58);

    rebuildTopBar();
    rebuildLiveStage();
    rebuildOverlayAssets();
    rebuildInspector();
    scheduleUpdate();
    return true;
}

void PaiSceneVisualizer::onEnter() {
    CCLayer::onEnter();
    if (auto* td = CCDirector::get()->getTouchDispatcher()) {
        td->addTargetedDelegate(this, -110, false);
    }
}

void PaiSceneVisualizer::onExit() {
    if (auto* td = CCDirector::get()->getTouchDispatcher()) {
        td->removeDelegate(this);
    }
    if (m_stageRoot) {
        auto* gm = GameManager::sharedState();
        MenuLayer* savedMenu = gm ? gm->m_menuLayer : nullptr;
        auto savedScene = gm ? gm->m_sceneEnum : 0;
        PaimonKernel::get().setPreviewStageActive(true);
        m_stageRoot->removeAllChildren();
        m_liveLayer = nullptr;
        PaimonKernel::get().setPreviewStageActive(false);
        if (gm) {
            gm->m_menuLayer = savedMenu;
            gm->m_sceneEnum = savedScene;
        }
    }
    CCLayer::onExit();
}

void PaiSceneVisualizer::deferRefresh(bool topBar, bool stage, bool overlay, bool inspector) {
    Ref<PaiSceneVisualizer> self = this;
    geode::queueInMainThread([self, topBar, stage, overlay, inspector] {
        if (!self || !self->getParent()) return;
        if (topBar) self->rebuildTopBar();
        if (stage) self->rebuildLiveStage();
        if (overlay) self->rebuildOverlayAssets();
        if (inspector) self->rebuildInspector();
    });
}

void PaiSceneVisualizer::keyBackClicked() {
    onBack();
}

bool PaiSceneVisualizer::scrollWheel(float vertical, float horizontal) {
    if (m_inspectorScroll && m_inspectorScroll->getParent() && m_inspectorScroll->m_contentLayer &&
        m_inspectorRoot && m_inspectorRoot->isVisible()) {
        CCPoint local = m_inspectorScroll->convertToNodeSpace(geode::cocos::getMousePos());
        CCRect rect{{0.f, 0.f}, m_inspectorScroll->getContentSize()};
        if (rect.containsPoint(local)) {
            m_inspectorScroll->enableScrollWheel(false);
            if (std::abs(vertical) >= 0.001f) {
                auto* content = m_inspectorScroll->m_contentLayer;
                float minY = std::min(0.f, m_inspectorScroll->getContentSize().height - content->getContentSize().height);
                content->setPositionY(std::clamp(content->getPositionY() + vertical, minY, 0.f));
            }
            return true;
        }
    }
    return CCLayer::scrollWheel(vertical, horizontal);
}

void PaiSceneVisualizer::loadFromDoc() {
    m_assets.clear();
    m_vanillaEdits.clear();

    std::map<std::string, std::string> animByTarget;
    std::map<std::string, float> speedByTarget;
    std::map<std::string, std::string> condByTarget;
    std::map<std::string, std::string> btnActionById;

    auto inferLayerFromHat = [](std::string const& kind) -> std::string {
        if (kind == "event.creator_opened") return "CreatorLayer";
        if (kind == "event.garage_opened") return "GJGarageLayer";
        if (kind == "event.search_opened") return "LevelSearchLayer";
        return "MenuLayer";
    };

    for (auto const& hat : m_doc.scripts) {
        if (hat.id.rfind("studio_", 0) != 0) continue;
        if (hat.kind == "event.button_clicked") {
            std::string btnId;
            if (auto it = hat.inputs.find("button_id"); it != hat.inputs.end()) {
                btnId = it->second.literal;
            }
            if (!btnId.empty() && !hat.body.empty()) {
                auto const& first = hat.body[0];
                if (first.kind == "scene.goto_layer") {
                    auto lit = first.inputs.find("layer");
                    std::string lyr = lit != first.inputs.end() ? lit->second.literal : "";
                    btnActionById[btnId] = (lyr == "CreatorLayer") ? "goto_creator" : "goto_garage";
                } else if (first.kind == "paimon.open_hub_tab") {
                    btnActionById[btnId] = "open_mods";
                } else if (first.kind == "audio.play_sfx") {
                    btnActionById[btnId] = "sfx";
                } else if (first.kind == "control.broadcast") {
                    btnActionById[btnId] = "signal";
                } else {
                    btnActionById[btnId] = "notify";
                }
            }
            continue;
        }

        std::string hatLayer = inferLayerFromHat(hat.kind);
        for (auto const& b : hat.body) {
            auto getLit = [&](char const* k, std::string const& fb = "") -> std::string {
                auto it = b.inputs.find(k);
                return (it != b.inputs.end() && !it->second.isBlock) ? it->second.literal : fb;
            };
            if (b.kind == "asset.spawn") {
                StudioAssetItem item;
                item.id = getLit("id", nextUniqueAssetId());
                item.sprite = getLit("sprite", "GJ_starsIcon_001.png");
                item.layer = getLit("layer", hatLayer);
                item.x = parseFloatOr(getLit("x", "284"), 284.f);
                item.y = parseFloatOr(getLit("y", "160"), 160.f);
                item.scale = parseFloatOr(getLit("scale", "1.0"), 1.f);
                item.rotation = parseFloatOr(getLit("rotation", "0"), 0.f);
                item.opacity = parseFloatOr(getLit("opacity", "1.0"), 1.f);
                item.colorHex = getLit("color", "#FFFFFF");
                item.zOrder = parseIntOr(getLit("z_order", "50"), 50);
                item.group = getLit("group", "default");
                item.asButton = (getLit("as_button", "false") == "true");
                m_assets.push_back(std::move(item));
            } else if (b.kind == "asset.animate_loop") {
                std::string t = getLit("target");
                animByTarget[t] = getLit("anim", "float");
                speedByTarget[t] = parseFloatOr(getLit("speed", "1.0"), 1.f);
            } else if (b.kind == "asset.set_visible") {
                if (getLit("visible", "true") == "false") {
                    condByTarget[getLit("target")] = "hidden";
                }
            } else if (b.kind == "control.if" && !b.body.empty() && b.body[0].kind == "asset.set_visible") {
                auto tit = b.body[0].inputs.find("target");
                std::string target = (tit != b.body[0].inputs.end()) ? tit->second.literal : "";
                auto cit = b.inputs.find("condition");
                if (!target.empty() && cit != b.inputs.end()) {
                    auto const& condExpr = cit->second;
                    if (condExpr.isBlock && condExpr.blockKind == "sensor.is_practice") {
                        condByTarget[target] = "only_practice";
                    } else if (condExpr.isBlock && condExpr.blockKind == "logic.compare") {
                        auto ait = condExpr.args.find("a");
                        if (ait != condExpr.args.end() && ait->second.blockKind == "sensor.percent") {
                            condByTarget[target] = "pct_50";
                        } else if (ait != condExpr.args.end() && ait->second.blockKind == "sensor.username") {
                            condByTarget[target] = "has_account";
                        } else if (ait != condExpr.args.end() && ait->second.blockKind == "sensor.fps") {
                            condByTarget[target] = "fps_60";
                        } else {
                            condByTarget[target] = "var_active";
                        }
                    }
                }
            } else if (b.kind == "scene.modify_node") {
                StudioVanillaEdit ve;
                ve.layer = hatLayer;
                ve.nodeId = getLit("node_id");
                ve.dx = parseFloatOr(getLit("dx", "0"), 0.f);
                ve.dy = parseFloatOr(getLit("dy", "0"), 0.f);
                ve.scale = parseFloatOr(getLit("scale", "1.0"), 1.f);
                ve.opacity = parseFloatOr(getLit("opacity", "1.0"), 1.f);
                ve.visible = (getLit("visible", "true") != "false");
                ve.colorHex = getLit("color", "#FFFFFF");
                if (!ve.nodeId.empty()) m_vanillaEdits.push_back(std::move(ve));
            }
        }
    }

    for (auto& a : m_assets) {
        if (auto it = animByTarget.find(a.id); it != animByTarget.end()) {
            a.loopAnim = it->second;
            a.loopSpeed = speedByTarget[a.id];
        } else if (auto git = animByTarget.find("group:" + a.group); git != animByTarget.end()) {
            a.loopAnim = git->second;
            a.loopSpeed = speedByTarget["group:" + a.group];
        }
        if (auto cit = condByTarget.find(a.id); cit != condByTarget.end()) {
            a.condition = cit->second;
        }
        if (auto bit = btnActionById.find(a.id); bit != btnActionById.end()) {
            a.buttonAction = bit->second;
        }
    }

    if (!m_assets.empty()) {
        // Default to the first asset's layer if it's one of our live layers
        for (auto const* l : kLiveLayers) {
            if (m_assets[0].layer == l) {
                m_activeLayerName = l;
                break;
            }
        }
    }
}

void PaiSceneVisualizer::applyToDoc() {
    // Only studio-generated scripts are rebuilt; user scripts are preserved verbatim.
    std::vector<BlockNode> kept;
    for (auto& hat : m_doc.scripts) {
        if (hat.id.rfind("studio_", 0) == 0) continue;
        kept.push_back(std::move(hat));
    }
    m_doc.scripts = std::move(kept);

    // Group assets and vanilla edits by target layer
    std::set<std::string> layersUsed;
    for (auto const& a : m_assets) layersUsed.insert(a.layer);
    for (auto const& v : m_vanillaEdits) layersUsed.insert(v.layer);

    int seq = 1;
    for (auto const& layerName : layersUsed) {
        BlockNode hat;
        hat.id = "studio_scene_" + sanitizeModId(layerName);
        hat.kind = eventKindForLayer(layerName);

        for (auto const& a : m_assets) {
            if (a.layer != layerName) continue;
            BlockNode sp;
            sp.id = fmt::format("studio_spawn_{}", seq++);
            sp.kind = "asset.spawn";
            sp.inputs["id"] = ExprNode::makeLiteral(a.id, ValueKind::Text);
            sp.inputs["sprite"] = ExprNode::makeLiteral(a.sprite, ValueKind::Text);
            sp.inputs["layer"] = ExprNode::makeLiteral(a.layer, ValueKind::Choice);
            sp.inputs["x"] = ExprNode::makeLiteral(fmt::format("{:.1f}", a.x), ValueKind::Number);
            sp.inputs["y"] = ExprNode::makeLiteral(fmt::format("{:.1f}", a.y), ValueKind::Number);
            sp.inputs["scale"] = ExprNode::makeLiteral(fmt::format("{:.2f}", a.scale), ValueKind::Number);
            sp.inputs["rotation"] = ExprNode::makeLiteral(fmt::format("{:.0f}", a.rotation), ValueKind::Number);
            sp.inputs["opacity"] = ExprNode::makeLiteral(fmt::format("{:.2f}", a.opacity), ValueKind::Number);
            sp.inputs["color"] = ExprNode::makeLiteral(a.colorHex, ValueKind::Color);
            sp.inputs["z_order"] = ExprNode::makeLiteral(std::to_string(a.zOrder), ValueKind::Number);
            sp.inputs["group"] = ExprNode::makeLiteral(a.group.empty() ? "default" : a.group, ValueKind::Text);
            sp.inputs["as_button"] = ExprNode::makeLiteral(a.asButton ? "true" : "false", ValueKind::Choice);
            hat.body.push_back(std::move(sp));

            if (a.loopAnim != "none" && !a.loopAnim.empty()) {
                BlockNode an;
                an.id = fmt::format("studio_anim_{}", seq++);
                an.kind = "asset.animate_loop";
                an.inputs["target"] = ExprNode::makeLiteral(a.id, ValueKind::Text);
                an.inputs["anim"] = ExprNode::makeLiteral(a.loopAnim, ValueKind::Choice);
                an.inputs["speed"] = ExprNode::makeLiteral(fmt::format("{:.2f}", a.loopSpeed), ValueKind::Number);
                hat.body.push_back(std::move(an));
            }

            if (a.condition == "hidden") {
                BlockNode hv;
                hv.id = fmt::format("studio_hide_{}", seq++);
                hv.kind = "asset.set_visible";
                hv.inputs["target"] = ExprNode::makeLiteral(a.id, ValueKind::Text);
                hv.inputs["visible"] = ExprNode::makeLiteral("false", ValueKind::Bool);
                hat.body.push_back(std::move(hv));
            } else if (a.condition != "always") {
                BlockNode condBlk;
                condBlk.id = fmt::format("studio_cond_{}", seq++);
                condBlk.kind = "control.if";
                if (a.condition == "only_practice") {
                    condBlk.inputs["condition"] = ExprNode::makeCall("sensor.is_practice");
                } else if (a.condition == "has_account") {
                    condBlk.inputs["condition"] = ExprNode::makeCall("logic.compare", {
                        {"a", ExprNode::makeCall("sensor.username")},
                        {"op", ExprNode::makeLiteral("!=", ValueKind::Choice)},
                        {"b", ExprNode::makeLiteral("", ValueKind::Text)}
                    });
                } else if (a.condition == "fps_60") {
                    condBlk.inputs["condition"] = ExprNode::makeCall("logic.compare", {
                        {"a", ExprNode::makeCall("sensor.fps")},
                        {"op", ExprNode::makeLiteral(">=", ValueKind::Choice)},
                        {"b", ExprNode::makeLiteral("60", ValueKind::Number)}
                    });
                } else if (a.condition == "pct_50") {
                    condBlk.inputs["condition"] = ExprNode::makeCall("logic.compare", {
                        {"a", ExprNode::makeCall("sensor.percent")},
                        {"op", ExprNode::makeLiteral(">=", ValueKind::Choice)},
                        {"b", ExprNode::makeLiteral("50", ValueKind::Number)}
                    });
                } else {
                    condBlk.inputs["condition"] = ExprNode::makeCall("logic.compare", {
                        {"a", ExprNode::makeCall("data.get_var", {{"name", ExprNode::makeLiteral("activo", ValueKind::Text)}})},
                        {"op", ExprNode::makeLiteral("==", ValueKind::Choice)},
                        {"b", ExprNode::makeLiteral("1", ValueKind::Number)}
                    });
                }

                BlockNode showBlk;
                showBlk.id = fmt::format("studio_show_{}", seq++);
                showBlk.kind = "asset.set_visible";
                showBlk.inputs["target"] = ExprNode::makeLiteral(a.id, ValueKind::Text);
                showBlk.inputs["visible"] = ExprNode::makeLiteral("true", ValueKind::Bool);
                condBlk.body.push_back(std::move(showBlk));

                BlockNode hideBlk;
                hideBlk.id = fmt::format("studio_elsehide_{}", seq++);
                hideBlk.kind = "asset.set_visible";
                hideBlk.inputs["target"] = ExprNode::makeLiteral(a.id, ValueKind::Text);
                hideBlk.inputs["visible"] = ExprNode::makeLiteral("false", ValueKind::Bool);
                condBlk.elseBody.push_back(std::move(hideBlk));

                hat.body.push_back(std::move(condBlk));
            }
        }

        for (auto const& ve : m_vanillaEdits) {
            if (ve.layer != layerName) continue;
            BlockNode mn;
            mn.id = fmt::format("studio_vnode_{}", seq++);
            mn.kind = "scene.modify_node";
            mn.inputs["node_id"] = ExprNode::makeLiteral(ve.nodeId, ValueKind::Text);
            mn.inputs["dx"] = ExprNode::makeLiteral(fmt::format("{:.1f}", ve.dx), ValueKind::Number);
            mn.inputs["dy"] = ExprNode::makeLiteral(fmt::format("{:.1f}", ve.dy), ValueKind::Number);
            mn.inputs["scale"] = ExprNode::makeLiteral(fmt::format("{:.2f}", ve.scale), ValueKind::Number);
            mn.inputs["opacity"] = ExprNode::makeLiteral(fmt::format("{:.2f}", ve.opacity), ValueKind::Number);
            mn.inputs["visible"] = ExprNode::makeLiteral(ve.visible ? "true" : "false", ValueKind::Choice);
            mn.inputs["color"] = ExprNode::makeLiteral(ve.colorHex, ValueKind::Color);
            hat.body.push_back(std::move(mn));
        }

        if (!hat.body.empty()) m_doc.scripts.push_back(std::move(hat));
    }

    // Generate button click handlers for assets acting as interactive buttons. If the
    // user already wrote their own handler for this button, keep theirs only (the old
    // code added a second one each time, so a click ran two actions).
    for (auto const& a : m_assets) {
        if (!a.asButton) continue;
        bool userHandler = false;
        for (auto const& hat : m_doc.scripts) {
            if (hat.kind != "event.button_clicked" || hat.id.rfind("studio_", 0) == 0) continue;
            auto it = hat.inputs.find("button_id");
            if (it != hat.inputs.end() && it->second.literal == a.id) userHandler = true;
        }
        if (userHandler) continue;
        BlockNode btnHat;
        btnHat.id = "studio_btn_" + sanitizeModId(a.id);
        btnHat.kind = "event.button_clicked";
        btnHat.inputs["button_id"] = ExprNode::makeLiteral(a.id, ValueKind::Text);

        BlockNode act;
        act.id = fmt::format("studio_btnact_{}", seq++);
        if (a.buttonAction == "goto_garage") {
            act.kind = "scene.goto_layer";
            act.inputs["layer"] = ExprNode::makeLiteral("GJGarageLayer", ValueKind::Choice);
        } else if (a.buttonAction == "goto_creator") {
            act.kind = "scene.goto_layer";
            act.inputs["layer"] = ExprNode::makeLiteral("CreatorLayer", ValueKind::Choice);
        } else if (a.buttonAction == "open_mods") {
            act.kind = "paimon.open_hub_tab";
            act.inputs["tab"] = ExprNode::makeLiteral("mods", ValueKind::Choice);
        } else if (a.buttonAction == "sfx") {
            act.kind = "audio.play_sfx";
            act.inputs["sound"] = ExprNode::makeLiteral("playSound_01.ogg", ValueKind::Choice);
            act.inputs["volume"] = ExprNode::makeLiteral("0.9", ValueKind::Number);
            act.inputs["pitch"] = ExprNode::makeLiteral("1.0", ValueKind::Number);
        } else if (a.buttonAction == "signal") {
            act.kind = "control.broadcast";
            act.inputs["signal"] = ExprNode::makeLiteral("click_" + a.id, ValueKind::Text);
        } else {
            act.kind = "ui.notify";
            act.inputs["text"] = ExprNode::makeLiteral(fmt::format(fmt::runtime(tx("Boton '{}' activado!", "Button '{}' triggered!")), a.id), ValueKind::Text);
            act.inputs["style"] = ExprNode::makeLiteral("success", ValueKind::Choice);
        }
        btnHat.body.push_back(std::move(act));
        m_doc.scripts.push_back(std::move(btnHat));
    }
}

void PaiSceneVisualizer::disableInteractionRecursive(CCNode* node) {
    if (!node) return;
    if (auto* menu = typeinfo_cast<CCMenu*>(node)) {
        menu->setEnabled(false);
    }
    if (auto* layer = typeinfo_cast<CCLayer*>(node)) {
        layer->setTouchEnabled(false);
        layer->setKeypadEnabled(false);
        layer->setMouseEnabled(false);
    }
    if (auto* children = node->getChildren()) {
        for (unsigned int i = 0; i < children->count(); ++i) {
            if (auto* child = typeinfo_cast<CCNode*>(children->objectAtIndex(i))) {
                disableInteractionRecursive(child);
            }
        }
    }
}

void PaiSceneVisualizer::rebuildLiveStage() {
    auto* gm = GameManager::sharedState();
    MenuLayer* savedMenu = gm ? gm->m_menuLayer : nullptr;
    auto savedScene = gm ? gm->m_sceneEnum : 0;

    PaimonKernel::get().setPreviewStageActive(true);
    m_stageRoot->removeAllChildren();
    m_liveLayer = nullptr;
    m_vanillaOrigCache.clear();

    // Instantiate the REAL GD scene/layer live without mutating global GD pointers or firing kernel hooks.
    // Note: MenuLayer and GJGarageLayer do not define ::create(); ::scene() constructs the real layer properly.
    CCScene* tempScene = nullptr;
    if (m_activeLayerName == "CreatorLayer") {
        tempScene = CreatorLayer::scene();
    } else if (m_activeLayerName == "GJGarageLayer") {
        tempScene = GJGarageLayer::scene();
    } else if (m_activeLayerName == "LevelSearchLayer") {
        tempScene = LevelSearchLayer::scene(0);
    } else if (m_activeLayerName == "LevelSelectLayer") {
        tempScene = LevelSelectLayer::scene(0);
    } else {
        tempScene = MenuLayer::scene(false);
    }

    // Restore global GameManager pointers immediately so preview MenuLayer never clobbers the real one
    if (gm) {
        gm->m_menuLayer = savedMenu;
        gm->m_sceneEnum = savedScene;
    }

    Ref<CCNode> extractedLayer;
    if (tempScene && tempScene->getChildren() && tempScene->getChildren()->count() > 0) {
        extractedLayer = typeinfo_cast<CCNode*>(tempScene->getChildren()->objectAtIndex(0));
        if (extractedLayer) {
            extractedLayer->removeFromParentAndCleanup(false);
        }
    }
    PaimonKernel::get().setPreviewStageActive(false);

    if (extractedLayer) {
        m_stageRoot->addChild(extractedLayer, 0);
        // Disable touches/menus AFTER addChild so onEnter()-registered touch delegates are properly removed!
        disableInteractionRecursive(extractedLayer);
        m_liveLayer = extractedLayer;
    }

    applyVanillaEditsToStage();
}

void PaiSceneVisualizer::applyVanillaEditsToStage() {
    if (!m_liveLayer) return;

    // First restore any previously modified nodes on this stage back to their captured originals
    for (auto const& [nodeId, snap] : m_vanillaOrigCache) {
        if (auto* target = m_liveLayer->getChildByIDRecursive(nodeId)) {
            target->setPosition(snap.pos);
            target->setScaleX(snap.scaleX);
            target->setScaleY(snap.scaleY);
            target->setVisible(snap.visible);
            if (snap.hasRgba) {
                if (auto* rgba = dynamic_cast<CCRGBAProtocol*>(target)) {
                    rgba->setOpacity(snap.opacity);
                    rgba->setColor(snap.color);
                }
            }
        }
    }

    for (auto const& ve : m_vanillaEdits) {
        if (ve.layer != m_activeLayerName || ve.nodeId.empty()) continue;
        auto* target = m_liveLayer->getChildByIDRecursive(ve.nodeId);
        if (!target) continue;

        auto it = m_vanillaOrigCache.find(ve.nodeId);
        if (it == m_vanillaOrigCache.end()) {
            OrigNodeSnapshot snap;
            snap.pos = target->getPosition();
            snap.scaleX = target->getScaleX();
            snap.scaleY = target->getScaleY();
            snap.visible = target->isVisible();
            if (auto* rgba = dynamic_cast<CCRGBAProtocol*>(target)) {
                snap.hasRgba = true;
                snap.opacity = rgba->getOpacity();
                snap.color = rgba->getColor();
            }
            it = m_vanillaOrigCache.emplace(ve.nodeId, snap).first;
        }

        auto const& orig = it->second;
        target->setPosition({orig.pos.x + ve.dx, orig.pos.y + ve.dy});
        target->setScaleX(orig.scaleX * ve.scale);
        target->setScaleY(orig.scaleY * ve.scale);
        target->setVisible(ve.visible);
        if (auto* rgba = dynamic_cast<CCRGBAProtocol*>(target)) {
            rgba->setOpacity(static_cast<GLubyte>(std::clamp(ve.opacity, 0.f, 1.f) * 255.f));
            auto col = parseHex(ve.colorHex);
            if (!(col.r == 255 && col.g == 255 && col.b == 255)) {
                rgba->setColor(col);
            }
        }
    }
}

CCNode* PaiSceneVisualizer::makeSelectionFrame(CCSize size, ccColor3B color) {
    float w = std::max(size.width, 24.f) + 6.f;
    float h = std::max(size.height, 24.f) + 6.f;
    float t = 1.6f;

    auto* box = CCNode::create();
    box->setContentSize({w, h});
    box->setAnchorPoint({0.5f, 0.5f});

    ccColor4B c4{color.r, color.g, color.b, 235};
    auto* top = CCLayerColor::create(c4, w, t);
    top->setPosition({0.f, h - t});
    box->addChild(top);
    auto* bot = CCLayerColor::create(c4, w, t);
    bot->setPosition({0.f, 0.f});
    box->addChild(bot);
    auto* left = CCLayerColor::create(c4, t, h);
    left->setPosition({0.f, 0.f});
    box->addChild(left);
    auto* right = CCLayerColor::create(c4, t, h);
    right->setPosition({w - t, 0.f});
    box->addChild(right);
    return box;
}

void PaiSceneVisualizer::rebuildOverlayAssets() {
    m_overlayAssetsRoot->removeAllChildren();
    m_liveAssets.clear();

    std::string selectedGroup;
    if (m_selectedAssetIdx >= 0 && m_selectedAssetIdx < static_cast<int>(m_assets.size())) {
        selectedGroup = m_assets[m_selectedAssetIdx].group;
    }

    int hiddenInRealCount = 0;
    for (size_t i = 0; i < m_assets.size(); ++i) {
        auto const& a = m_assets[i];
        if (a.layer != m_activeLayerName && a.layer != "Any") continue;

        auto* sp = createSpriteForAssetSpec(a.sprite, &m_doc);
        if (!sp) continue;

        bool hiddenByMenuCond = (a.condition == "hidden" || a.condition == "only_practice" || a.condition == "pct_50" || a.condition == "var_active");
        sp->setPosition({a.x, a.y});
        sp->setScale(a.scale);
        sp->setRotation(a.rotation);
        sp->setColor(parseHex(a.colorHex));
        float visOp = (hiddenByMenuCond && !m_previewClean) ? std::min(a.opacity, 0.38f) : a.opacity;
        sp->setOpacity(static_cast<GLubyte>(std::clamp(visOp, 0.f, 1.f) * 255.f));
        if (hiddenByMenuCond && m_previewClean) {
            sp->setVisible(false);
            ++hiddenInRealCount;
        }

        m_overlayAssetsRoot->addChild(sp, std::clamp(a.zOrder, -50, 900));

        CCNode* frame = nullptr;
        if (!m_previewClean) {
            bool isPrimary = (static_cast<int>(i) == m_selectedAssetIdx);
            bool isSameGroup = m_groupMode && !selectedGroup.empty() && a.group == selectedGroup;
            if (isPrimary || isSameGroup) {
                auto csz = sp->getContentSize();
                CCSize scaledSz{csz.width * a.scale, csz.height * a.scale};
                frame = makeSelectionFrame(scaledSz, isPrimary ? paimon::ui::palette::info : paimon::ui::palette::gold);
                frame->setPosition({a.x, a.y});
                m_overlayAssetsRoot->addChild(frame, 920);
            }
            if (hiddenByMenuCond) {
                auto* hTag = paimon::ui::makeLabel(tx("OCULTO", "HIDDEN"), 44.f, 0.22f, paimon::ui::palette::danger);
                hTag->setPosition({sp->getContentSize().width * 0.5f, -6.f});
                sp->addChild(hTag, 5);
            }
            // Tiny [BTN] indicator badge on assets acting as buttons
            if (a.asButton) {
                auto* bTag = paimon::ui::makeLabel("BTN", 26.f, 0.22f, paimon::ui::palette::success);
                bTag->setPosition({sp->getContentSize().width * 0.5f, sp->getContentSize().height + 6.f});
                sp->addChild(bTag, 5);
            }
        }

        m_liveAssets.push_back({i, sp, frame, 0.f});
    }

    if (m_statusLabel) {
        if (m_previewClean) {
            if (hiddenInRealCount > 0) {
                m_statusLabel->setString(fmt::format(
                    fmt::runtime(tx("Vista Real: {} asset(s) oculto(s) por su condicion! Cambia 'Cond:' a 'Siempre visible'",
                                    "Live View: {} asset(s) hidden by condition! Change 'Cond:' to 'Always visible'")),
                    hiddenInRealCount).c_str());
            } else {
                m_statusLabel->setString(tx("Vista previa limpia: toca tus assets-boton para probarlos",
                                            "Clean preview: tap your button assets to test them"));
            }
        } else if (m_selectedAssetIdx >= 0 && m_selectedAssetIdx < static_cast<int>(m_assets.size())) {
            auto const& a = m_assets[m_selectedAssetIdx];
            bool warnsHiddenInMenu = (a.condition == "only_practice" || a.condition == "pct_50" || a.condition == "hidden");
            m_statusLabel->setString(fmt::format(
                "{} '{}' ({}) | X:{:.0f} Y:{:.0f}{}",
                m_groupMode ? tx("GRUPO", "GROUP") : "Asset",
                a.id, a.group, a.x, a.y,
                warnsHiddenInMenu ? tx(" | AVISO: Condicion lo oculta en menus!", " | WARN: Condition hides it in menus!") : "").c_str());
        } else {
            m_statusLabel->setString(fmt::format(
                fmt::runtime(tx("Escena en vivo: {} | Toca un asset para seleccionarlo o pulsa '+ Asset'",
                                "Live scene: {} | Tap an asset to select or press '+ Asset'")),
                m_activeLayerName).c_str());
        }
    }
}

void PaiSceneVisualizer::rebuildTopBar() {
    m_topBar->removeAllChildren();
    auto win = CCDirector::get()->getWinSize();

    auto* barBg = CCLayerColor::create({12, 16, 28, m_previewClean ? static_cast<GLubyte>(110) : static_cast<GLubyte>(215)}, win.width, 28.f);
    barBg->setPosition({0.f, 0.f});
    m_topBar->addChild(barBg, 0);

    auto* menu = paimon::ui::makeZeroMenu();
    m_topBar->addChild(menu, 2);

    float x = 18.f;
    auto* backBtn = paimon::ui::makeButton("<-", [this] { onBack(); }, paimon::ui::Btn::Red, 28.f, 0.42f);
    backBtn->setPosition({x, 14.f});
    menu->addChild(backBtn);
    x += 22.f;

    auto* layerBtn = paimon::ui::makeButton(
        fmt::format("Layer: {}", m_activeLayerName).c_str(),
        [this] { onCycleLayer(); }, paimon::ui::Btn::Blue, 118.f, 0.36f);
    layerBtn->setPosition({x + 59.f, 14.f});
    menu->addChild(layerBtn);
    x += 122.f;

    if (!m_previewClean) {
        auto* addAssetBtn = paimon::ui::makeButton("+ Asset", [this] { onPickNewAsset(); }, paimon::ui::Btn::Green, 68.f, 0.38f);
        addAssetBtn->setPosition({x + 34.f, 14.f});
        menu->addChild(addAssetBtn);
        x += 72.f;

        auto* addVanillaBtn = paimon::ui::makeButton(tx("+ Nodo GD", "+ GD Node"), [this] { onPickVanillaNode(); }, paimon::ui::Btn::Cyan, 74.f, 0.36f);
        addVanillaBtn->setPosition({x + 37.f, 14.f});
        menu->addChild(addVanillaBtn);
        x += 78.f;

        auto* modeBtn = paimon::ui::makeButton(
            m_groupMode ? tx("Mover: GRUPO", "Move: GROUP") : tx("Mover: 1 Asset", "Move: 1 Asset"),
            [this] {
                m_groupMode = !m_groupMode;
                deferRefresh(true, false, true, false);
            }, m_groupMode ? paimon::ui::Btn::Pink : paimon::ui::Btn::Gray, 92.f, 0.35f);
        modeBtn->setPosition({x + 46.f, 14.f});
        menu->addChild(modeBtn);
        x += 96.f;
    }

    auto* previewBtn = paimon::ui::makeButton(
        m_previewClean ? tx("Editar", "Edit") : tx("Vista Real", "Live View"),
        [this] {
            m_previewClean = !m_previewClean;
            deferRefresh(true, false, true, true);
        }, m_previewClean ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray, 66.f, 0.36f);
    previewBtn->setPosition({win.width - 116.f, 14.f});
    menu->addChild(previewBtn);

    auto* saveBtn = paimon::ui::makeButton(tx("Guardar", "Save"), [this] { onSaveAndApply(); }, paimon::ui::Btn::Green, 68.f, 0.38f);
    saveBtn->setPosition({win.width - 42.f, 14.f});
    menu->addChild(saveBtn);
}

void PaiSceneVisualizer::rebuildInspector() {
    bool sameSelection = (m_selectedAssetIdx == m_lastInspAssetIdx && m_selectedVanillaIdx == m_lastInspVanillaIdx);
    if (sameSelection && m_inspectorScroll && m_inspectorScroll->m_contentLayer) {
        auto* ic = m_inspectorScroll->m_contentLayer;
        float prevMinY = std::min(0.f, m_inspectorScroll->getContentSize().height - ic->getContentSize().height);
        m_inspectorScrollFromTop = std::max(0.f, ic->getPositionY() - prevMinY);
    } else {
        m_inspectorScrollFromTop = 0.f;
    }
    m_lastInspAssetIdx = m_selectedAssetIdx;
    m_lastInspVanillaIdx = m_selectedVanillaIdx;

    m_inspectorRoot->removeAllChildren();
    m_collapseBtnMenu->removeAllChildren();
    m_inspectorScroll = nullptr;

    if (m_previewClean) {
        m_inspectorRoot->setVisible(false);
        return;
    }

    auto win = CCDirector::get()->getWinSize();
    auto* toggleBtn = paimon::ui::makeButton(
        m_inspectorOpen ? ">" : "<",
        [this] {
            m_inspectorOpen = !m_inspectorOpen;
            deferRefresh(false, false, false, true);
        }, paimon::ui::Btn::Gray, 20.f, 0.40f);
    toggleBtn->setPosition({m_inspectorOpen ? (win.width - 182.f) : (win.width - 14.f), win.height * 0.5f});
    m_collapseBtnMenu->addChild(toggleBtn);

    m_inspectorRoot->setVisible(m_inspectorOpen);
    if (!m_inspectorOpen) return;

    auto sz = m_inspectorRoot->getContentSize();
    auto* panelBg = paimon::ui::makeInset(sz, 210);
    panelBg->setPosition({0.f, 0.f});
    m_inspectorRoot->addChild(panelBg, 0);

    CCSize viewSz{sz.width - 8.f, sz.height - 8.f};
    m_inspectorScroll = ScrollLayer::create(viewSz);
    m_inspectorScroll->setAnchorPoint({0.f, 0.f});
    m_inspectorScroll->setPosition({4.f, 4.f});
    m_inspectorScroll->setStealingTouches(true);
    m_inspectorRoot->addChild(m_inspectorScroll, 2);

    auto* content = m_inspectorScroll->m_contentLayer;
    float w = viewSz.width;

    // Case A: Selected Asset
    if (m_selectedAssetIdx >= 0 && m_selectedAssetIdx < static_cast<int>(m_assets.size())) {
        size_t idx = static_cast<size_t>(m_selectedAssetIdx);
        auto const& a = m_assets[idx];

        float totalH = std::max(viewSz.height, 368.f);
        content->setContentSize({w, totalH});
        auto* menu = paimon::ui::makeZeroMenu();
        menu->setContentSize({w, totalH});
        content->addChild(menu, 2);

        float y = totalH - 12.f;
        auto addTitle = [&](std::string const& txt, ccColor3B col = paimon::ui::palette::gold) {
            auto* l = paimon::ui::makeLabel(txt.c_str(), w - 8.f, 0.32f, col);
            l->setPosition({w * 0.5f, y});
            content->addChild(l, 2);
            y -= 15.f;
        };

        addTitle(fmt::format("Asset: {}", a.id));

        // Sprite change button
        auto* spBtn = paimon::ui::makeButton(tx("Cambiar Sprite / PNG", "Change Sprite / PNG"), [this, idx] {
            if (auto* pop = PaiAssetPickerPopup::create(&m_doc, [this, idx](std::string const& spec) {
                if (idx < m_assets.size()) {
                    m_assets[idx].sprite = spec;
                    m_dirty = true;
                    rebuildOverlayAssets();
                    rebuildInspector();
                }
            })) pop->show();
        }, paimon::ui::Btn::Cyan, w - 10.f, 0.34f);
        spBtn->setPosition({w * 0.5f, y - 4.f});
        menu->addChild(spBtn);
        y -= 24.f;

        // ID & Group inputs
        auto* idLbl = paimon::ui::makeLabel(tx("ID del Asset:", "Asset ID:"), w - 10.f, 0.26f, paimon::ui::palette::muted);
        idLbl->setAnchorPoint({0.f, 0.5f});
        idLbl->setPosition({6.f, y});
        content->addChild(idLbl, 2);
        y -= 16.f;

        auto* idIn = TextInput::create(w - 12.f, "id");
        idIn->setScale(0.75f);
        idIn->setString(a.id);
        idIn->setPosition({w * 0.5f, y});
        idIn->setCallback([this, idx](std::string const& val) {
            if (idx < m_assets.size() && !val.empty()) { m_assets[idx].id = val; m_dirty = true; }
        });
        content->addChild(idIn, 3);
        y -= 20.f;

        auto* grpLbl = paimon::ui::makeLabel(tx("Grupo (para mover juntos):", "Group (move together):"), w - 10.f, 0.25f, paimon::ui::palette::muted);
        grpLbl->setAnchorPoint({0.f, 0.5f});
        grpLbl->setPosition({6.f, y});
        content->addChild(grpLbl, 2);
        y -= 16.f;

        auto* grpIn = TextInput::create(w - 12.f, "default");
        grpIn->setScale(0.75f);
        grpIn->setString(a.group);
        grpIn->setPosition({w * 0.5f, y});
        grpIn->setCallback([this, idx](std::string const& val) {
            if (idx < m_assets.size()) {
                m_assets[idx].group = val.empty() ? "default" : val;
                m_dirty = true;
                rebuildOverlayAssets();
            }
        });
        content->addChild(grpIn, 3);
        y -= 22.f;

        // Helper for numeric stepper rows
        auto addStepper = [&](std::string const& label, std::string const& valText,
                              std::function<void()> onMinus, std::function<void()> onPlus) {
            auto* l = paimon::ui::makeLabel(fmt::format("{}: {}", label, valText).c_str(), w - 58.f, 0.27f, paimon::ui::palette::text);
            l->setAnchorPoint({0.f, 0.5f});
            l->setPosition({6.f, y});
            content->addChild(l, 2);

            auto* bM = paimon::ui::makeButton("-", std::move(onMinus), paimon::ui::Btn::Gray, 22.f, 0.36f);
            bM->setPosition({w - 38.f, y});
            menu->addChild(bM);

            auto* bP = paimon::ui::makeButton("+", std::move(onPlus), paimon::ui::Btn::Gray, 22.f, 0.36f);
            bP->setPosition({w - 14.f, y});
            menu->addChild(bP);
            y -= 20.f;
        };

        addStepper(tx("Escala", "Scale"), fmt::format("{:.2f}", a.scale), [this, idx] {
            m_assets[idx].scale = std::max(0.1f, m_assets[idx].scale - 0.1f);
            m_dirty = true; deferRefresh(false, false, true, true);
        }, [this, idx] {
            m_assets[idx].scale = std::min(5.f, m_assets[idx].scale + 0.1f);
            m_dirty = true; deferRefresh(false, false, true, true);
        });

        addStepper("Rot", fmt::format("{:.0f}deg", a.rotation), [this, idx] {
            m_assets[idx].rotation -= 15.f;
            m_dirty = true; deferRefresh(false, false, true, true);
        }, [this, idx] {
            m_assets[idx].rotation += 15.f;
            m_dirty = true; deferRefresh(false, false, true, true);
        });

        addStepper("Opac", fmt::format("{:.0f}%", a.opacity * 100.f), [this, idx] {
            m_assets[idx].opacity = std::max(0.1f, m_assets[idx].opacity - 0.1f);
            m_dirty = true; deferRefresh(false, false, true, true);
        }, [this, idx] {
            m_assets[idx].opacity = std::min(1.f, m_assets[idx].opacity + 0.1f);
            m_dirty = true; deferRefresh(false, false, true, true);
        });

        addStepper(tx("Capa Z", "Z Layer"), std::to_string(a.zOrder), [this, idx] {
            m_assets[idx].zOrder = std::max(-20, m_assets[idx].zOrder - 5);
            m_dirty = true; deferRefresh(false, false, true, true);
        }, [this, idx] {
            m_assets[idx].zOrder = std::min(800, m_assets[idx].zOrder + 5);
            m_dirty = true; deferRefresh(false, false, true, true);
        });

        // Color cycle
        auto* colBtn = paimon::ui::makeButton(
            fmt::format("Color: {}", labelForPair(kColorPresets, a.colorHex, a.colorHex.c_str(), a.colorHex.c_str())).c_str(),
            [this, idx] {
                m_assets[idx].colorHex = nextKeyInPairArray(kColorPresets, m_assets[idx].colorHex);
                m_dirty = true; deferRefresh(false, false, true, true);
            }, paimon::ui::Btn::Blue, w - 10.f, 0.34f);
        colBtn->setPosition({w * 0.5f, y});
        menu->addChild(colBtn);
        y -= 22.f;

        // Act as button toggle
        auto* asBtn = paimon::ui::makeButton(
            a.asButton ? tx("Actuar como Boton: SI", "Act as Button: YES") : tx("Actuar como Boton: NO", "Act as Button: NO"),
            [this, idx] {
                m_assets[idx].asButton = !m_assets[idx].asButton;
                m_dirty = true; deferRefresh(false, false, true, true);
            }, a.asButton ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray, w - 10.f, 0.33f);
        asBtn->setPosition({w * 0.5f, y});
        menu->addChild(asBtn);
        y -= 22.f;

        if (a.asButton) {
            auto* actBtn = paimon::ui::makeButton(
                fmt::format(fmt::runtime(tx("Clic -> {}", "Click -> {}")), labelForPair(kButtonActions, a.buttonAction, "Notificar", "Notify")).c_str(),
                [this, idx] {
                    m_assets[idx].buttonAction = nextKeyInPairArray(kButtonActions, m_assets[idx].buttonAction);
                    m_dirty = true; deferRefresh(false, false, false, true);
                }, paimon::ui::Btn::Cyan, w - 10.f, 0.32f);
            actBtn->setPosition({w * 0.5f, y});
            menu->addChild(actBtn);
            y -= 22.f;
        }

        // Visibility Condition
        auto* condBtn = paimon::ui::makeButton(
            fmt::format("Cond: {}", labelForPair(kConditions, a.condition, "Siempre", "Always")).c_str(),
            [this, idx] {
                m_assets[idx].condition = nextKeyInPairArray(kConditions, m_assets[idx].condition);
                m_dirty = true; deferRefresh(false, false, true, true);
            }, paimon::ui::Btn::Blue, w - 10.f, 0.31f);
        condBtn->setPosition({w * 0.5f, y});
        menu->addChild(condBtn);
        y -= 22.f;

        // Loop Animation
        auto* animBtn = paimon::ui::makeButton(
            fmt::format("Anim: {}", a.loopAnim).c_str(),
            [this, idx] {
                size_t nextIdx = 0;
                for (size_t k = 0; k < kLoopAnims.size(); ++k) {
                    if (m_assets[idx].loopAnim == kLoopAnims[k]) { nextIdx = (k + 1) % kLoopAnims.size(); break; }
                }
                m_assets[idx].loopAnim = kLoopAnims[nextIdx];
                m_dirty = true; deferRefresh(false, false, true, true);
            }, paimon::ui::Btn::Pink, w - 10.f, 0.33f);
        animBtn->setPosition({w * 0.5f, y});
        menu->addChild(animBtn);
        y -= 24.f;

        // Duplicate & Delete
        auto* dupBtn = paimon::ui::makeButton(tx("Duplicar", "Duplicate"), [this, idx] {
            if (idx >= m_assets.size()) return;
            StudioAssetItem copy = m_assets[idx];
            copy.id = nextUniqueAssetId();
            copy.x += 22.f;
            copy.y -= 14.f;
            m_assets.push_back(std::move(copy));
            m_selectedAssetIdx = static_cast<int>(m_assets.size()) - 1;
            m_dirty = true;
            deferRefresh(false, false, true, true);
        }, paimon::ui::Btn::Green, (w - 14.f) * 0.5f, 0.33f);
        dupBtn->setPosition({w * 0.27f, y});
        menu->addChild(dupBtn);

        auto* delBtn = paimon::ui::makeButton(tx("Borrar", "Delete"), [this, idx] {
            if (idx >= m_assets.size()) return;
            m_assets.erase(m_assets.begin() + static_cast<ptrdiff_t>(idx));
            m_selectedAssetIdx = -1;
            m_dirty = true;
            deferRefresh(false, false, true, true);
        }, paimon::ui::Btn::Red, (w - 14.f) * 0.5f, 0.33f);
        delBtn->setPosition({w * 0.73f, y});
        menu->addChild(delBtn);

        if (!sameSelection) {
            m_inspectorScroll->moveToTop();
        } else {
            float newMinY = std::min(0.f, viewSz.height - totalH);
            content->setPositionY(std::clamp(newMinY + m_inspectorScrollFromTop, newMinY, 0.f));
        }
        return;
    }

    // Case B: Selected Vanilla GD Node Edit
    if (m_selectedVanillaIdx >= 0 && m_selectedVanillaIdx < static_cast<int>(m_vanillaEdits.size())) {
        size_t idx = static_cast<size_t>(m_selectedVanillaIdx);
        auto const& v = m_vanillaEdits[idx];

        float totalH = std::max(viewSz.height, 250.f);
        content->setContentSize({w, totalH});
        auto* menu = paimon::ui::makeZeroMenu();
        menu->setContentSize({w, totalH});
        content->addChild(menu, 2);

        float y = totalH - 14.f;
        auto* t = paimon::ui::makeLabel(fmt::format(fmt::runtime(tx("Nodo GD: {}", "GD Node: {}")), v.nodeId).c_str(), w - 10.f, 0.31f, paimon::ui::palette::info);
        t->setPosition({w * 0.5f, y});
        content->addChild(t, 2);
        y -= 20.f;

        auto addStep = [&](std::string const& lbl, std::string const& val,
                           std::function<void()> m, std::function<void()> p) {
            auto* l = paimon::ui::makeLabel(fmt::format("{}: {}", lbl, val).c_str(), w - 58.f, 0.27f, paimon::ui::palette::text);
            l->setAnchorPoint({0.f, 0.5f});
            l->setPosition({6.f, y});
            content->addChild(l, 2);
            auto* bm = paimon::ui::makeButton("-", std::move(m), paimon::ui::Btn::Gray, 22.f, 0.36f);
            bm->setPosition({w - 38.f, y});
            menu->addChild(bm);
            auto* bp = paimon::ui::makeButton("+", std::move(p), paimon::ui::Btn::Gray, 22.f, 0.36f);
            bp->setPosition({w - 14.f, y});
            menu->addChild(bp);
            y -= 22.f;
        };

        addStep("Offset X", fmt::format("{:.0f}", v.dx), [this, idx] {
            m_vanillaEdits[idx].dx -= 10.f; m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
        }, [this, idx] {
            m_vanillaEdits[idx].dx += 10.f; m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
        });
        addStep("Offset Y", fmt::format("{:.0f}", v.dy), [this, idx] {
            m_vanillaEdits[idx].dy -= 10.f; m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
        }, [this, idx] {
            m_vanillaEdits[idx].dy += 10.f; m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
        });
        addStep(tx("Escala", "Scale"), fmt::format("{:.2f}", v.scale), [this, idx] {
            m_vanillaEdits[idx].scale = std::max(0.2f, m_vanillaEdits[idx].scale - 0.1f);
            m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
        }, [this, idx] {
            m_vanillaEdits[idx].scale = std::min(3.f, m_vanillaEdits[idx].scale + 0.1f);
            m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
        });
        addStep("Opac", fmt::format("{:.0f}%", v.opacity * 100.f), [this, idx] {
            m_vanillaEdits[idx].opacity = std::max(0.f, m_vanillaEdits[idx].opacity - 0.1f);
            m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
        }, [this, idx] {
            m_vanillaEdits[idx].opacity = std::min(1.f, m_vanillaEdits[idx].opacity + 0.1f);
            m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
        });

        auto* visBtn = paimon::ui::makeButton(
            v.visible ? tx("Visible: SI", "Visible: YES") : tx("Visible: OCULTO", "Visible: HIDDEN"),
            [this, idx] {
                m_vanillaEdits[idx].visible = !m_vanillaEdits[idx].visible;
                m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
            }, v.visible ? paimon::ui::Btn::Green : paimon::ui::Btn::Red, w - 10.f, 0.34f);
        visBtn->setPosition({w * 0.5f, y});
        menu->addChild(visBtn);
        y -= 24.f;

        auto* colBtn = paimon::ui::makeButton(
            fmt::format("Color: {}", labelForPair(kColorPresets, v.colorHex, v.colorHex.c_str(), v.colorHex.c_str())).c_str(),
            [this, idx] {
                m_vanillaEdits[idx].colorHex = nextKeyInPairArray(kColorPresets, m_vanillaEdits[idx].colorHex);
                m_dirty = true; applyVanillaEditsToStage(); deferRefresh(false, false, false, true);
            }, paimon::ui::Btn::Blue, w - 10.f, 0.34f);
        colBtn->setPosition({w * 0.5f, y});
        menu->addChild(colBtn);
        y -= 24.f;

        auto* rmBtn = paimon::ui::makeButton(tx("Restaurar Nodo", "Restore Node"), [this, idx] {
            m_vanillaEdits.erase(m_vanillaEdits.begin() + static_cast<ptrdiff_t>(idx));
            m_selectedVanillaIdx = -1;
            m_dirty = true;
            applyVanillaEditsToStage();
            deferRefresh(false, false, false, true);
        }, paimon::ui::Btn::Red, w - 10.f, 0.34f);
        rmBtn->setPosition({w * 0.5f, y});
        menu->addChild(rmBtn);

        if (!sameSelection) {
            m_inspectorScroll->moveToTop();
        } else {
            float newMinY = std::min(0.f, viewSz.height - totalH);
            content->setPositionY(std::clamp(newMinY + m_inspectorScrollFromTop, newMinY, 0.f));
        }
        return;
    }

    // Case C: Overview list of all placed assets & modified vanilla nodes on this layer
    float rowH = 22.f;
    size_t count = m_assets.size() + m_vanillaEdits.size();
    float totalH = std::max(viewSz.height, static_cast<float>(count) * (rowH + 3.f) + 64.f);
    content->setContentSize({w, totalH});
    auto* menu = paimon::ui::makeZeroMenu();
    menu->setContentSize({w, totalH});
    content->addChild(menu, 2);

    float y = totalH - 12.f;
    auto* hdr = paimon::ui::makeLabel(tx("Elementos del Mod", "Mod Elements"), w - 8.f, 0.32f, paimon::ui::palette::gold);
    hdr->setPosition({w * 0.5f, y});
    content->addChild(hdr, 2);
    y -= 18.f;

    if (count == 0) {
        auto* hint = CCLabelBMFont::create(
            tx("Pulsa '+ Asset' arriba\npara anadir sprites de GD,\nGeode o PNGs propios.\n\nO '+ Nodo GD' para\nmover, escalar u ocultar\nelementos reales de\nesta pantalla.",
               "Press '+ Asset' above\nto add GD, Geode or\ncustom PNG sprites.\n\nOr '+ GD Node' to\nmove, scale or hide\nreal elements on\nthis screen."),
            "chatFont.fnt");
        hint->setAlignment(kCCTextAlignmentCenter);
        hint->setScale(0.46f);
        hint->setColor(paimon::ui::palette::muted);
        hint->setAnchorPoint({0.5f, 1.f});
        hint->setPosition({w * 0.5f, y - 4.f});
        content->addChild(hint, 2);
    } else {
        for (size_t i = 0; i < m_assets.size(); ++i) {
            auto const& a = m_assets[i];
            std::string tag = fmt::format("{} [{}]", a.id, a.group);
            auto* b = paimon::ui::makeButton(tag.c_str(), [this, i] {
                m_selectedVanillaIdx = -1;
                m_selectedAssetIdx = static_cast<int>(i);
                bool switchStage = (m_assets[i].layer != m_activeLayerName && m_assets[i].layer != "Any");
                if (switchStage) m_activeLayerName = m_assets[i].layer;
                deferRefresh(switchStage, switchStage, true, true);
            }, a.asButton ? paimon::ui::Btn::Green : paimon::ui::Btn::Blue, w - 10.f, 0.32f);
            b->setPosition({w * 0.5f, y - rowH * 0.5f});
            menu->addChild(b);
            y -= (rowH + 3.f);
        }
        for (size_t i = 0; i < m_vanillaEdits.size(); ++i) {
            auto const& v = m_vanillaEdits[i];
            auto* b = paimon::ui::makeButton(fmt::format("GD: {}", v.nodeId).c_str(), [this, i] {
                m_selectedAssetIdx = -1;
                m_selectedVanillaIdx = static_cast<int>(i);
                deferRefresh(false, false, true, true);
            }, paimon::ui::Btn::Cyan, w - 10.f, 0.32f);
            b->setPosition({w * 0.5f, y - rowH * 0.5f});
            menu->addChild(b);
            y -= (rowH + 3.f);
        }
    }
    if (!sameSelection) {
        m_inspectorScroll->moveToTop();
    } else {
        float newMinY = std::min(0.f, viewSz.height - totalH);
        content->setPositionY(std::clamp(newMinY + m_inspectorScrollFromTop, newMinY, 0.f));
    }
}

void PaiSceneVisualizer::update(float dt) {
    for (auto& la : m_liveAssets) {
        if (la.itemIndex >= m_assets.size() || !la.sprite) continue;
        auto const& a = m_assets[la.itemIndex];
        if (a.loopAnim.empty() || a.loopAnim == "none") continue;
        la.animPhase += dt * a.loopSpeed * 3.0f;
        if (a.loopAnim == "float") {
            float py = a.y + std::sin(la.animPhase) * 6.f;
            la.sprite->setPositionY(py);
            if (la.frameBox) la.frameBox->setPositionY(py);
        } else if (a.loopAnim == "pulse") {
            la.sprite->setScale(a.scale * (1.f + std::sin(la.animPhase * 1.4f) * 0.12f));
        } else if (a.loopAnim == "spin") {
            la.sprite->setRotation(std::fmod(a.rotation + la.animPhase * 35.f, 360.f));
        } else if (a.loopAnim == "wobble") {
            la.sprite->setRotation(a.rotation + std::sin(la.animPhase * 1.8f) * 10.f);
        } else if (a.loopAnim == "rainbow") {
            float h = std::fmod(la.animPhase * 0.08f, 1.f) * 6.f;
            int sector = static_cast<int>(std::floor(h));
            float f = h - static_cast<float>(sector);
            float r = 1.f, g = 1.f, b = 1.f;
            switch (sector % 6) {
                case 0: r = 1.f; g = f; b = 0.15f; break;
                case 1: r = 1.f - f; g = 1.f; b = 0.15f; break;
                case 2: r = 0.15f; g = 1.f; b = f; break;
                case 3: r = 0.15f; g = 1.f - f; b = 1.f; break;
                case 4: r = f; g = 0.15f; b = 1.f; break;
                case 5: r = 1.f; g = 0.15f; b = 1.f - f; break;
            }
            la.sprite->setColor({
                static_cast<uint8_t>(r * 255.f),
                static_cast<uint8_t>(g * 255.f),
                static_cast<uint8_t>(b * 255.f)
            });
        }
    }
}

int PaiSceneVisualizer::hitTestAsset(CCPoint const& pt) const {
    int best = -1;
    int bestZ = -99999;
    for (auto const& la : m_liveAssets) {
        if (!la.sprite || la.itemIndex >= m_assets.size()) continue;
        auto const& a = m_assets[la.itemIndex];
        auto sz = la.sprite->getContentSize();
        float hw = std::max(14.f, sz.width * a.scale * 0.5f);
        float hh = std::max(14.f, sz.height * a.scale * 0.5f);
        if (std::fabs(pt.x - a.x) <= hw && std::fabs(pt.y - a.y) <= hh) {
            if (a.zOrder >= bestZ) {
                bestZ = a.zOrder;
                best = static_cast<int>(la.itemIndex);
            }
        }
    }
    return best;
}

bool PaiSceneVisualizer::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (!touch) return false;
    auto pt = convertTouchToNodeSpace(touch);
    auto win = CCDirector::get()->getWinSize();

    // Ignore touches on top toolbar or open inspector drawer
    if (pt.y >= win.height - 30.f) return false;
    if (!m_previewClean && m_inspectorOpen && pt.x >= win.width - 174.f) return false;

    int hit = hitTestAsset(pt);
    if (m_previewClean) {
        if (hit >= 0 && m_assets[hit].asButton) {
            PaimonNotify::show(
                fmt::format(fmt::runtime(tx("[Vista Real] Boton '{}' activado ({})", "[Live View] Button '{}' triggered ({})")),
                    m_assets[hit].id,
                    labelForPair(kButtonActions, m_assets[hit].buttonAction, "Notificar", "Notify")),
                NotificationIcon::Success);
            for (auto& la : m_liveAssets) {
                if (static_cast<int>(la.itemIndex) == hit && la.sprite) {
                    float base = m_assets[hit].scale;
                    la.sprite->runAction(CCSequence::create(
                        CCScaleTo::create(0.06f, base * 1.18f),
                        CCScaleTo::create(0.10f, base),
                        nullptr));
                }
            }
            return true;
        }
        return false;
    }

    if (hit >= 0) {
        m_selectedVanillaIdx = -1;
        m_selectedAssetIdx = hit;
        m_dragging = true;
        m_lastTouchPos = pt;
        rebuildOverlayAssets();
        rebuildInspector();
        return true;
    }

    if (m_selectedAssetIdx != -1 || m_selectedVanillaIdx != -1) {
        m_selectedAssetIdx = -1;
        m_selectedVanillaIdx = -1;
        rebuildOverlayAssets();
        rebuildInspector();
    }
    return false;
}

void PaiSceneVisualizer::ccTouchMoved(CCTouch* touch, CCEvent*) {
    if (!m_dragging || !touch || m_selectedAssetIdx < 0 ||
        m_selectedAssetIdx >= static_cast<int>(m_assets.size())) return;

    auto pt = convertTouchToNodeSpace(touch);
    float dx = pt.x - m_lastTouchPos.x;
    float dy = pt.y - m_lastTouchPos.y;
    m_lastTouchPos = pt;

    auto win = CCDirector::get()->getWinSize();
    std::string targetGroup = m_assets[m_selectedAssetIdx].group;

    for (auto& la : m_liveAssets) {
        if (la.itemIndex >= m_assets.size()) continue;
        bool moveThis = (static_cast<int>(la.itemIndex) == m_selectedAssetIdx) ||
                        (m_groupMode && m_assets[la.itemIndex].group == targetGroup);
        if (!moveThis) continue;

        auto& item = m_assets[la.itemIndex];
        item.x = std::clamp(item.x + dx, 0.f, win.width);
        item.y = std::clamp(item.y + dy, 0.f, win.height);
        m_dirty = true;
        if (la.sprite) la.sprite->setPosition({item.x, item.y});
        if (la.frameBox) la.frameBox->setPosition({item.x, item.y});
    }

    if (m_statusLabel) {
        auto const& a = m_assets[m_selectedAssetIdx];
        m_statusLabel->setString(fmt::format(
            "{} '{}' ({}) | X:{:.0f} Y:{:.0f}",
            m_groupMode ? tx("Moviendo GRUPO", "Moving GROUP") : tx("Moviendo", "Moving"),
            a.id, a.group, a.x, a.y).c_str());
    }
}

void PaiSceneVisualizer::ccTouchEnded(CCTouch*, CCEvent*) {
    m_dragging = false;
}

void PaiSceneVisualizer::ccTouchCancelled(CCTouch*, CCEvent*) {
    m_dragging = false;
}

void PaiSceneVisualizer::onPickNewAsset() {
    auto* pop = PaiAssetPickerPopup::create(&m_doc, [this](std::string const& spec) {
        auto win = CCDirector::get()->getWinSize();
        StudioAssetItem item;
        item.id = nextUniqueAssetId();
        item.sprite = spec;
        item.layer = m_activeLayerName;
        item.x = win.width * 0.42f;
        item.y = win.height * 0.50f;
        item.group = "default";
        m_assets.push_back(std::move(item));
        m_selectedVanillaIdx = -1;
        m_selectedAssetIdx = static_cast<int>(m_assets.size()) - 1;
        m_dirty = true;
        rebuildOverlayAssets();
        rebuildInspector();
    });
    if (pop) pop->show();
}

std::vector<std::string> PaiSceneVisualizer::collectLiveNodeIds() const {
    std::vector<std::string> ids;
    std::set<std::string> seen;
    std::function<void(CCNode*)> walk = [&](CCNode* n) {
        if (!n) return;
        std::string nid = n->getID();
        if (!nid.empty() && nid.rfind("paimon-mod", 0) != 0 && seen.insert(nid).second) {
            ids.push_back(nid);
        }
        if (auto* ch = n->getChildren()) {
            for (unsigned int i = 0; i < ch->count(); ++i) {
                if (auto* c = typeinfo_cast<CCNode*>(ch->objectAtIndex(i))) walk(c);
            }
        }
    };
    walk(m_liveLayer);
    std::sort(ids.begin(), ids.end());
    return ids;
}

void PaiSceneVisualizer::onPickVanillaNode() {
    auto ids = collectLiveNodeIds();
    if (ids.empty()) {
        PaimonNotify::show(tx("No se encontraron Node-IDs en esta pantalla.", "No Node-IDs found on this screen."), NotificationIcon::Warning);
        return;
    }
    auto* pop = VanillaNodePickerPopup::create(m_activeLayerName, std::move(ids), [this](std::string const& nodeId) {
        for (size_t i = 0; i < m_vanillaEdits.size(); ++i) {
            if (m_vanillaEdits[i].layer == m_activeLayerName && m_vanillaEdits[i].nodeId == nodeId) {
                m_selectedAssetIdx = -1;
                m_selectedVanillaIdx = static_cast<int>(i);
                rebuildInspector();
                return;
            }
        }
        StudioVanillaEdit ve;
        ve.layer = m_activeLayerName;
        ve.nodeId = nodeId;
        m_vanillaEdits.push_back(std::move(ve));
        m_selectedAssetIdx = -1;
        m_selectedVanillaIdx = static_cast<int>(m_vanillaEdits.size()) - 1;
        m_dirty = true;
        applyVanillaEditsToStage();
        rebuildInspector();
    });
    if (pop) pop->show();
}

void PaiSceneVisualizer::onCycleLayer() {
    size_t next = 0;
    for (size_t i = 0; i < kLiveLayers.size(); ++i) {
        if (m_activeLayerName == kLiveLayers[i]) {
            next = (i + 1) % kLiveLayers.size();
            break;
        }
    }
    m_activeLayerName = kLiveLayers[next];
    m_selectedAssetIdx = -1;
    m_selectedVanillaIdx = -1;
    deferRefresh(true, true, true, true);
}

void PaiSceneVisualizer::onSaveAndApply() {
    applyToDoc();
    m_dirty = false;
    auto res = PaimonKernel::get().hotReload(m_doc);
    if (res.ok) {
        PaimonKernel::get().setEnabled(res.modId, true);
        PaimonNotify::show(tx("Escena guardada y activada en caliente!", "Scene saved and hot-activated!"), NotificationIcon::Success);
    } else {
        PaimonNotify::show(res.error, NotificationIcon::Error);
    }
    if (m_onApplied) m_onApplied(m_doc);
}

void PaiSceneVisualizer::onBack() {
    if (m_dirty) {
        applyToDoc();
        if (m_onApplied) m_onApplied(m_doc);
    }
    CCDirector::get()->popSceneWithTransition(0.18f, PopTransition::kPopTransitionFade);
}

std::string PaiSceneVisualizer::nextUniqueAssetId() const {
    for (int i = 1; i < 999; ++i) {
        std::string cand = fmt::format("asset_{}", i);
        bool used = false;
        for (auto const& a : m_assets) {
            if (a.id == cand) { used = true; break; }
        }
        if (!used) return cand;
    }
    return "asset_x";
}

ccColor3B PaiSceneVisualizer::parseHex(std::string const& hex) {
    std::string h = hex;
    if (!h.empty() && h[0] == '#') h.erase(h.begin());
    if (h.size() < 6) return {255, 255, 255};
    auto byte = [](std::string_view sv) -> uint8_t {
        unsigned int v = 255;
        std::sscanf(std::string(sv).c_str(), "%02x", &v);
        return static_cast<uint8_t>(std::min(v, 255u));
    };
    return {byte(h.substr(0, 2)), byte(h.substr(2, 2)), byte(h.substr(4, 2))};
}

} // namespace paimon::mods
