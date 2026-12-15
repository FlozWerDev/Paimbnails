#include "BeatShaderManager.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../utils/Localization.hpp"

#include "../../audio/services/PaimonAudio.hpp"
#include "../../backgrounds/services/LayerBackgroundManager.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../utils/Shaders.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/LeaderboardsLayer.hpp>
#include <Geode/binding/LevelBrowserLayer.hpp>
#include <Geode/binding/LevelSearchLayer.hpp>
#include <Geode/binding/LevelSelectLayer.hpp>
#include <Geode/binding/ProfilePage.hpp>
#include <Geode/cocos/CCDirector.h>

using namespace geode::prelude;

namespace paimon::beat_shaders {

namespace {

constexpr char const* kKeyEnabled    = "beat-shaders-enabled";
constexpr char const* kKeyShader     = "beat-shaders-shader";
constexpr char const* kKeyIntensity  = "beat-shaders-intensity";
constexpr char const* kKeyBassMult   = "beat-shaders-bass-mult";
constexpr char const* kKeyMidMult    = "beat-shaders-mid-mult";
constexpr char const* kKeyTrebleMult = "beat-shaders-treble-mult";
constexpr char const* kKeyBeatMult   = "beat-shaders-beat-mult";
constexpr char const* kKeyEnergyMult = "beat-shaders-energy-mult";

std::string layerEnabledKey(std::string const& layer) {
    return std::string("beat-shaders-layer-") + layer;
}

bool featureEnabled(BeatShaderConfig const& cfg) {
    return cfg.enabled && paimon::modules::isEnabled("paimbnails.beatshaders.global");
}

// swaps fullscreen vanilla sprites for shaderbgsprite and restores them on detach.
class BeatShaderVanillaSwap : public CCNode {
public:
    struct SwappedSprite {
        Ref<cocos2d::CCSprite>           original;
        Ref<Shaders::ShaderBgSprite>     replacement;
        // weak on purpose: the swap node is a child of the same layer, so a
        // strong ref here would form a cycle and leak the layer.
        paimon::SafeNodeHandle<cocos2d::CCNode> parent;
        int                              originalZOrder = 0;
    };

    std::vector<SwappedSprite>      m_swaps;
    cocos2d::CCSize                 m_winSize;
    std::string                     m_shaderName;
    BeatShaderConfig                m_cfg;

    static BeatShaderVanillaSwap* createForLayer(
        CCLayer* layer,
        std::string const& shaderName,
        BeatShaderConfig const& cfg
    ) {
        if (!layer) return nullptr;
        auto* node = new BeatShaderVanillaSwap();
        if (!node) return nullptr;
        node->autorelease();
        if (!node->initSwap(layer, shaderName, cfg)) {
            return nullptr;
        }
        return node;
    }

    bool initSwap(CCLayer* layer, std::string const& shaderName, BeatShaderConfig const& cfg) {
        if (!CCNode::init()) return false;

        m_winSize     = cocos2d::CCDirector::get()->getWinSize();
        m_shaderName  = shaderName;
        m_cfg         = cfg;
        this->setID("paimon-beat-vanilla-swap"_spr);
        this->setContentSize({0, 0});
        this->setVisible(false);

        swapFullscreenSprites(layer);
        if (auto* parent = layer->getParent()) {
            swapSiblingSprites(parent, layer);
        }

        return !m_swaps.empty();
    }

    void swapFullscreenSprites(CCNode* parent) {
        if (!parent) return;
        auto* children = parent->getChildren();
        if (!children) return;

        std::vector<cocos2d::CCNode*> snapshot;
        snapshot.reserve(children->count());
        for (unsigned int i = 0; i < children->count(); ++i) {
            snapshot.push_back(static_cast<cocos2d::CCNode*>(children->objectAtIndex(i)));
        }

        for (auto* child : snapshot) {
            if (!child) continue;
            auto id = std::string(child->getID());
            if (!id.empty() && id.rfind("paimon-", 0) == 0) continue;
            auto* spr = typeinfo_cast<cocos2d::CCSprite*>(child);
            if (!spr) continue;
            if (!spr->getTexture()) continue;
            auto cs = spr->getContentSize();
            if (cs.width < m_winSize.width * 0.5f) continue;
            if (cs.height < m_winSize.height * 0.5f) continue;
            if (!spr->isVisible()) continue;
            performSwap(spr, parent);
        }
    }

    void swapSiblingSprites(CCNode* parent, cocos2d::CCNode* targetLayer) {
        if (!parent) return;
        auto* siblings = parent->getChildren();
        if (!siblings) return;
        for (unsigned int i = 0; i < siblings->count(); ++i) {
            auto* sibling = static_cast<cocos2d::CCNode*>(siblings->objectAtIndex(i));
            if (!sibling || sibling == targetLayer) continue;
            auto id = std::string(sibling->getID());
            if (!id.empty() && id.rfind("paimon-", 0) == 0) continue;
            if (auto* siblingLayer = typeinfo_cast<cocos2d::CCLayer*>(sibling)) {
                if (siblingLayer->isTouchEnabled() || siblingLayer->isKeypadEnabled()) {
                    continue;
                }
            }
            if (sibling->getChildByID("geode.loader/alert-bg")
                || sibling->getChildByID("paimon-popup-blur"_spr)) {
                continue;
            }
            walkAndSwap(sibling, /*depth*/0);
        }
    }

    void walkAndSwap(cocos2d::CCNode* node, int depth) {
        if (!node) return;
        if (depth > 3) return;
        auto id = std::string(node->getID());
        if (!id.empty() && id.rfind("paimon-", 0) == 0) return;

        if (auto* spr = typeinfo_cast<cocos2d::CCSprite*>(node)) {
            auto cs = spr->getContentSize();
            if (spr->getTexture() && spr->isVisible()
                && cs.width  >= m_winSize.width  * 0.5f
                && cs.height >= m_winSize.height * 0.5f) {
                if (auto* p = spr->getParent()) {
                    performSwap(spr, p);
                }
                return;
            }
        }

        auto* children = node->getChildren();
        if (!children) return;
        std::vector<cocos2d::CCNode*> snapshot;
        snapshot.reserve(children->count());
        for (unsigned int i = 0; i < children->count(); ++i) {
            snapshot.push_back(static_cast<cocos2d::CCNode*>(children->objectAtIndex(i)));
        }
        for (auto* c : snapshot) {
            walkAndSwap(c, depth + 1);
        }
    }

    void performSwap(cocos2d::CCSprite* original, cocos2d::CCNode* parent) {
        if (!original || !parent) return;
        auto* tex = original->getTexture();
        if (!tex) return;

        auto rect = original->getTextureRect();
        auto* shaderSpr = Shaders::ShaderBgSprite::createWithTexture(tex);
        if (!shaderSpr) return;

        shaderSpr->setTextureRect(rect);
        shaderSpr->setAnchorPoint(original->getAnchorPoint());
        shaderSpr->setPosition(original->getPosition());
        shaderSpr->setScaleX(original->getScaleX());
        shaderSpr->setScaleY(original->getScaleY());
        shaderSpr->setRotation(original->getRotation());
        shaderSpr->setSkewX(original->getSkewX());
        shaderSpr->setSkewY(original->getSkewY());
        shaderSpr->setColor(original->getColor());
        shaderSpr->setOpacity(original->getOpacity());
        shaderSpr->setFlipX(original->isFlipX());
        shaderSpr->setFlipY(original->isFlipY());
        shaderSpr->setVisible(true);
        shaderSpr->setID("paimon-beat-vanilla-swap-spr"_spr);

        auto* program = Shaders::getBgShaderProgram(m_shaderName);
        if (program) shaderSpr->setShaderProgram(program);

        shaderSpr->m_shaderIntensity = m_cfg.intensity;
        shaderSpr->m_screenW         = m_winSize.width;
        shaderSpr->m_screenH         = m_winSize.height;
        shaderSpr->m_shaderTime      = 0.f;
        shaderSpr->m_audioReactive   = m_cfg.enabled ? 1.f : 0.f;
        shaderSpr->m_bassMult        = m_cfg.bassMult;
        shaderSpr->m_midMult         = m_cfg.midMult;
        shaderSpr->m_trebleMult      = m_cfg.trebleMult;
        shaderSpr->m_beatMult        = m_cfg.beatMult;
        shaderSpr->m_energyMult      = m_cfg.energyMult;
        shaderSpr->schedule(schedule_selector(Shaders::ShaderBgSprite::updateShaderTime));

        int originalZ = original->getZOrder();
        SwappedSprite swap;
        swap.original       = original;
        swap.replacement    = shaderSpr;
        swap.parent         = parent;
        swap.originalZOrder = originalZ;

        original->setVisible(false);
        parent->addChild(shaderSpr, originalZ);

        m_swaps.push_back(std::move(swap));
        log::info("[BeatShaders] Swapped vanilla bg sprite at zOrder={} cs={}x{}",
                  originalZ, rect.size.width, rect.size.height);
    }

    void restoreAll() {
        for (auto& swap : m_swaps) {
            if (auto* repl = swap.replacement.data()) {
                repl->unscheduleAllSelectors();
                if (repl->getParent()) {
                    repl->removeFromParent();
                }
            }
            if (auto* orig = swap.original.data()) {
                if (orig->getParent()) {
                    orig->setVisible(true);
                }
            }
        }
        m_swaps.clear();
    }

    void onExit() override {
        if (!paimon::isRuntimeShuttingDown()) {
            restoreAll();
        }
        CCNode::onExit();
    }

    ~BeatShaderVanillaSwap() override {
        // Never call removeFromParent() on sibling nodes from a destructor:
        // CCNode::~CCNode() may currently be iterating and releasing m_pChildren.
        for (auto& swap : m_swaps) {
            if (auto* repl = swap.replacement.data()) {
                repl->unscheduleAllSelectors();
            }
        }
        m_swaps.clear();
    }

    void updateConfig(BeatShaderConfig const& cfg) {
        m_cfg = cfg;
        for (auto& swap : m_swaps) {
            auto* spr = swap.replacement.data();
            if (!spr) continue;
            spr->m_shaderIntensity = cfg.intensity;
            spr->m_audioReactive   = cfg.enabled ? 1.f : 0.f;
            spr->m_bassMult        = cfg.bassMult;
            spr->m_midMult         = cfg.midMult;
            spr->m_trebleMult      = cfg.trebleMult;
            spr->m_beatMult        = cfg.beatMult;
            spr->m_energyMult      = cfg.energyMult;
        }
    }

    void setShader(std::string const& shaderName) {
        if (m_shaderName == shaderName) return;
        m_shaderName = shaderName;
        auto* program = Shaders::getBgShaderProgram(shaderName);
        if (!program) return;
        for (auto& swap : m_swaps) {
            if (auto* spr = swap.replacement.data()) {
                spr->setShaderProgram(program);
            }
        }
    }
};

void collectShaderSprites(CCNode* node, std::vector<Shaders::ShaderBgSprite*>& out) {
    if (!node) return;
    if (auto* spr = typeinfo_cast<Shaders::ShaderBgSprite*>(node)) {
        out.push_back(spr);
    }
    auto* children = node->getChildren();
    if (!children) return;
    for (unsigned int i = 0; i < children->count(); ++i) {
        if (auto* child = static_cast<CCNode*>(children->objectAtIndex(i))) {
            collectShaderSprites(child, out);
        }
    }
}

CCLayer* findLayerByKey(std::string const& key) {
    auto* dir = CCDirector::get();
    if (!dir) return nullptr;
    auto* scene = dir->getRunningScene();
    if (!scene) return nullptr;

    auto* children = scene->getChildren();
    if (!children) return nullptr;

    for (unsigned int i = 0; i < children->count(); ++i) {
        auto* child = static_cast<CCNode*>(children->objectAtIndex(i));
        if (!child) continue;

        if (key == "menu") {
            if (auto* l = typeinfo_cast<MenuLayer*>(child)) return l;
        } else if (key == "creator") {
            if (auto* l = typeinfo_cast<CreatorLayer*>(child)) return l;
        } else if (key == "levelinfo") {
            if (auto* l = typeinfo_cast<LevelInfoLayer*>(child)) return l;
        } else if (key == "levelselect") {
            if (auto* l = typeinfo_cast<LevelSelectLayer*>(child)) return l;
        } else if (key == "browser") {
            if (auto* l = typeinfo_cast<LevelBrowserLayer*>(child)) return l;
        } else if (key == "search") {
            if (auto* l = typeinfo_cast<LevelSearchLayer*>(child)) return l;
        } else if (key == "leaderboards") {
            if (auto* l = typeinfo_cast<LeaderboardsLayer*>(child)) return l;
        } else if (key == "profile") {
            if (auto* l = typeinfo_cast<ProfilePage*>(child)) return l;
        } else if (key == "garage") {
            if (auto* l = typeinfo_cast<GJGarageLayer*>(child)) return l;
        }
    }
    return nullptr;
}

}

BeatShaderManager& BeatShaderManager::get() {
    // Heap-leaked so Ref/WeakRef<CCNode> never runs in atexit after WeakRefPool teardown.
    static auto* instance = new BeatShaderManager();
    return *instance;
}

BeatShaderConfig BeatShaderManager::getConfig() const {
    auto* mod = Mod::get();
    BeatShaderConfig cfg;
    cfg.enabled    = mod->getSavedValue<bool>(kKeyEnabled, false);
    cfg.shaderName = mod->getSavedValue<std::string>(kKeyShader, std::string("glitch-beat"));
    cfg.intensity  = static_cast<float>(mod->getSavedValue<double>(kKeyIntensity, 0.7));
    cfg.bassMult   = static_cast<float>(mod->getSavedValue<double>(kKeyBassMult, 1.0));
    cfg.midMult    = static_cast<float>(mod->getSavedValue<double>(kKeyMidMult, 1.0));
    cfg.trebleMult = static_cast<float>(mod->getSavedValue<double>(kKeyTrebleMult, 1.0));
    cfg.beatMult   = static_cast<float>(mod->getSavedValue<double>(kKeyBeatMult, 1.0));
    cfg.energyMult = static_cast<float>(mod->getSavedValue<double>(kKeyEnergyMult, 1.0));

    static auto const isLegacy = [](std::string const& s) {
        return s == "beat-bars" || s == "beat-circles" || s == "beat-grid"
            || s == "freq-spectrum" || s == "beat-tunnel" || s == "audio-aurora";
    };
    if (isLegacy(cfg.shaderName)) {
        cfg.shaderName = "glitch-beat";
    }
    return cfg;
}

void BeatShaderManager::saveConfig(BeatShaderConfig const& cfg) {
    auto* mod = Mod::get();
    mod->setSavedValue<bool>(kKeyEnabled, cfg.enabled);
    mod->setSavedValue<std::string>(kKeyShader, cfg.shaderName);
    mod->setSavedValue<double>(kKeyIntensity, static_cast<double>(cfg.intensity));
    mod->setSavedValue<double>(kKeyBassMult, static_cast<double>(cfg.bassMult));
    mod->setSavedValue<double>(kKeyMidMult, static_cast<double>(cfg.midMult));
    mod->setSavedValue<double>(kKeyTrebleMult, static_cast<double>(cfg.trebleMult));
    mod->setSavedValue<double>(kKeyBeatMult, static_cast<double>(cfg.beatMult));
    mod->setSavedValue<double>(kKeyEnergyMult, static_cast<double>(cfg.energyMult));

    bool on = featureEnabled(cfg);
    Shaders::ShaderBgSpriteAudioGate::setEnabled(on);

    if (on) activateAudioIfNeeded();
    else deactivateAudioIfUnused();
}

bool BeatShaderManager::isLayerEnabled(std::string const& key) const {
    return Mod::get()->getSavedValue<bool>(layerEnabledKey(key), true);
}

void BeatShaderManager::setLayerEnabled(std::string const& key, bool enabled) {
    Mod::get()->setSavedValue<bool>(layerEnabledKey(key), enabled);
}

std::vector<BeatShaderManager::ShaderEntry> BeatShaderManager::availableShaders() const {
    using paimon::loc::tx;
    return {
        {"glitch-beat",       "Glitch",        tx("Slicing horizontal + chromatico, intensifica con bass.", "Horizontal slicing + chromatic aberration, intensifies with bass.")},
        {"wave-beat",         "Wave",          tx("Distorsion sinusoidal con frecuencia/amplitud reactiva.", "Sinusoidal distortion with reactive frequency and amplitude.")},
        {"chromatic-beat",    "Chromatic",     tx("Aberracion cromatica radial que pulsa con beat.", "Radial chromatic aberration pulsing with the beat.")},
        {"pixelate-beat",     "Pixelate",      tx("Tamaño de pixel variable segun bass.", "Variable pixel size driven by bass.")},
        {"shockwave-beat",    "Shockwave",     tx("Anillos radiales emitidos con cada beat.", "Radial shockwave rings emitted on every beat.")},
        {"rgb-split-beat",    "RGB Split",     tx("Separacion fuerte + zoom pulse en cada beat.", "Strong RGB split + zoom pulse on every beat.")},
        {"kaleidoscope-beat", "Kaleidoscope",  tx("Espejo caleidoscopico, segmentos crecen con bass.", "Kaleidoscopic mirror, segments grow with bass.")},
        {"zoom-pulse-beat",   "Zoom Pulse",    tx("Zoom radial que late con cada golpe.", "Radial zoom pulsing with every hit.")},
        {"scanlines-beat",    "Scanlines",     tx("Lineas CRT animadas, banda brillante con beat.", "Animated CRT scanlines with a bright beat band.")},
        {"vortex-beat",       "Vortex",        tx("Remolino central que se intensifica con bass+beat.", "Center swirl intensifying with bass + beat.")},
        {"edge-pulse-beat",   "Edge Pulse",    tx("Detector de bordes con neon que pulsa al ritmo.", "Neon edge detector pulsing to the rhythm.")},
        {"hue-shift-beat",    "Hue Shift",     tx("Rotacion de tono continua + saturacion con bass.", "Continuous hue rotation + bass-driven saturation.")},
        {"liquid-beat",       "Liquid",        tx("Distorsion fluida tipo agua, bass = amplitud.", "Fluid water-like distortion, bass = amplitude.")},
        {"mosaic-beat",       "Mosaic",        tx("Bloques voronoi pulsando, celdas crecen con bass.", "Pulsing Voronoi blocks, cells grow with bass.")},
        {"dream-beat",        "Dream",         tx("Soft blur + halo + sparkles que respiran con la musica.", "Soft blur + halo + sparkles breathing with the music.")},
    };
}

std::vector<std::pair<std::string, std::string>> BeatShaderManager::availableLayers() const {
    return {
        {"menu",         "Menu"},
        {"creator",      "Creator"},
        {"levelinfo",    "Level Info"},
        {"levelselect",  "Level Select"},
        {"browser",      "Browser"},
        {"search",       "Search"},
        {"leaderboards", "Leaderboards"},
        {"profile",      "Profile"},
        {"garage",       "Garage"},
    };
}

void BeatShaderManager::applyToLayer(CCLayer* layer, std::string const& layerKey) {
    if (m_shuttingDown || paimon::isRuntimeShuttingDown()) return;
    auto cfg = getConfig();
    log::info("[BeatShaders] applyToLayer key='{}' enabled={} shader='{}' layerEnabled={}",
        layerKey, cfg.enabled, cfg.shaderName, isLayerEnabled(layerKey));

    bool layerActive = featureEnabled(cfg) && isLayerEnabled(layerKey);

    auto& bgMgr = LayerBackgroundManager::get();
    auto bgCfg = bgMgr.getConfig(layerKey);

    auto isBeatShader = [](std::string const& s) {
        return s == "glitch-beat" || s == "wave-beat" || s == "chromatic-beat"
            || s == "pixelate-beat" || s == "shockwave-beat" || s == "rgb-split-beat"
            || s == "kaleidoscope-beat" || s == "zoom-pulse-beat" || s == "scanlines-beat"
            || s == "vortex-beat" || s == "edge-pulse-beat" || s == "hue-shift-beat"
            || s == "liquid-beat" || s == "mosaic-beat" || s == "dream-beat";
    };
    auto const previousShaderKey = "beat-shaders-prev-shader-" + layerKey;

    std::string const oldShader = bgCfg.shader;
    if (layerActive) {
        if (!isBeatShader(bgCfg.shader)) {
            Mod::get()->setSavedValue(previousShaderKey, bgCfg.shader);
        }
        bgCfg.shader = cfg.shaderName;
    } else if (isBeatShader(bgCfg.shader)) {
        bgCfg.shader = Mod::get()->getSavedValue<std::string>(previousShaderKey, "none");
    }
    if (bgCfg.shader != oldShader) {
        bgMgr.saveConfig(layerKey, bgCfg);
    }

    if (layerActive) activateAudioIfNeeded();

    if (!layer) {
        return;
    }

    if (layerKey != "menu" && (layerActive || bgCfg.shader != oldShader)) {
        bgMgr.applyBackground(layer, layerKey);
    }

    bool isDefaultBg = bgCfg.type == "default"
        || !paimon::modules::isEnabled("paimbnails.backgrounds.global");
    auto* existingSwap = static_cast<BeatShaderVanillaSwap*>(
        layer->getChildByID("paimon-beat-vanilla-swap"_spr));

    if (layerActive && isDefaultBg) {
        if (existingSwap) {
            existingSwap->setShader(cfg.shaderName);
            existingSwap->updateConfig(cfg);
        } else {
            if (typeinfo_cast<FLAlertLayer*>(layer)) {
                log::info("[BeatShaders] Skipping vanilla swap on popup layer '{}'", layerKey);
            } else {
                Ref<CCLayer> layerRef = layer;
                std::string keyCopy = layerKey;
                BeatShaderConfig cfgCopy = cfg;
                Loader::get()->queueInMainThread([layerRef, keyCopy, cfgCopy]() {
                    if (paimon::isRuntimeShuttingDown()) return;
                    if (BeatShaderManager::get().isShuttingDown()) return;
                    auto* l = layerRef.data();
                    if (!l) return;
                    if (!l->getParent()) {
                        return;
                    }
                    if (l->getChildByID("paimon-beat-vanilla-swap"_spr)) return;
                    if (auto* swapNode = BeatShaderVanillaSwap::createForLayer(
                            l, cfgCopy.shaderName, cfgCopy)) {
                        l->addChild(swapNode);
                        log::info("[BeatShaders] (deferred) Swapped vanilla bg sprites on '{}'", keyCopy);
                    } else {
                        log::warn("[BeatShaders] (deferred) No vanilla bg sprites found to swap on '{}'", keyCopy);
                    }
                });
            }
        }
    } else {
        if (existingSwap) {
            existingSwap->removeFromParent();
            log::info("[BeatShaders] Removed vanilla-swap from '{}'", layerKey);
        }
    }
}

void BeatShaderManager::refreshLiveSpriteUniforms() {
    if (m_shuttingDown || paimon::isRuntimeShuttingDown()) return;
    auto* dir = CCDirector::get();
    if (!dir) return;
    auto* scene = dir->getRunningScene();
    if (!scene) return;

    auto cfg = getConfig();
    float gate = featureEnabled(cfg) ? 1.0f : 0.0f;

    std::vector<Shaders::ShaderBgSprite*> sprites;
    collectShaderSprites(scene, sprites);

    for (auto* spr : sprites) {
        spr->m_audioReactive  = gate;
        spr->m_bassMult       = cfg.bassMult;
        spr->m_midMult        = cfg.midMult;
        spr->m_trebleMult     = cfg.trebleMult;
        spr->m_beatMult       = cfg.beatMult;
        spr->m_energyMult     = cfg.energyMult;
        spr->m_shaderIntensity = cfg.intensity;
    }

    std::vector<BeatShaderVanillaSwap*> swaps;
    std::function<void(CCNode*)> walk = [&](CCNode* node) {
        if (!node) return;
        if (auto* sw = typeinfo_cast<BeatShaderVanillaSwap*>(node)) {
            swaps.push_back(sw);
        }
        if (auto* children = node->getChildren()) {
            for (unsigned int i = 0; i < children->count(); ++i) {
                walk(static_cast<CCNode*>(children->objectAtIndex(i)));
            }
        }
    };
    walk(scene);
    for (auto* sw : swaps) {
        sw->updateConfig(cfg);
        sw->setShader(cfg.shaderName);
    }

    log::debug("[BeatShaders] refreshLiveSpriteUniforms sprites={} swaps={} gate={:.1f}",
        sprites.size(), swaps.size(), gate);
}

void BeatShaderManager::rebuildBackgrounds() {
    if (m_shuttingDown || paimon::isRuntimeShuttingDown()) return;
    for (auto const& [key, _] : availableLayers()) {
        if (auto* layer = findLayerByKey(key)) {
            applyToLayer(layer, key);
        }
    }
    refreshLiveSpriteUniforms();
}

void BeatShaderManager::init() {
    auto cfg = getConfig();
    bool on = featureEnabled(cfg);
    Shaders::ShaderBgSpriteAudioGate::setEnabled(on);
    if (on) activateAudioIfNeeded();
}

void BeatShaderManager::shutdown() {
    m_shuttingDown = true;
    deactivateAudioIfUnused();
}

void BeatShaderManager::activateAudioIfNeeded() {
    if (m_audioActive) return;
    m_audioActive = PaimonAudio::get().activate();
}

void BeatShaderManager::deactivateAudioIfUnused() {
    if (!m_audioActive) return;
    PaimonAudio::get().deactivate();
    m_audioActive = false;
}

}
