#include "SnowManager.hpp"
#include "SnowAtlas.hpp"
#include "SnowContourCache.hpp"

#include "../../core/GLContextReload.hpp"
#include "../../core/RuntimeLifecycle.hpp"
#include "../../core/Settings.hpp"
#if defined(GEODE_IS_ANDROID)
#include <EGL/egl.h>
#endif
#include "../../utils/AtomicFileWrite.hpp"
#include "../../utils/FilesystemPath.hpp"
#include "../gameplay-performance/GameplayPerformance.hpp"

#include <Geode/binding/AchievementBar.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCAnimatedSprite.hpp>
#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/binding/CCPartAnimSprite.hpp>
#include <Geode/binding/CCScrollLayerExt.hpp>
#include <Geode/binding/ColorChannelSprite.hpp>
#include <Geode/binding/DialogLayer.hpp>
#include <Geode/binding/EditorUI.hpp>
#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/GJDifficultySprite.hpp>
#include <Geode/binding/GJDropDownLayer.hpp>
#include <Geode/binding/GJItemIcon.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/LoadingLayer.hpp>
#include <Geode/binding/MenuGameLayer.hpp>
#include <Geode/binding/MenuLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include <Geode/binding/SimplePlayer.hpp>
#include <Geode/cocos/extensions/GUI/CCControlExtension/CCScale9Sprite.h>
#include <Geode/cocos/layers_scenes_transitions_nodes/CCTransition.h>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/LazySprite.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/OverlayManager.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/utils/cocos.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::snow {

namespace {

constexpr int kSnowOverlayZOrder = 500;
constexpr int kMaxScanNodes = 2600;
constexpr int kMaxScanDepth = 14;
constexpr size_t kMaxTrackedTargets = 80;

inline bool isMobilePlatform() {
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS) || defined(GEODE_IS_MOBILE)
    return true;
#else
    return false;
#endif
}

bool computeWorldBoundsRect(CCNode* node, Rect& outRect) {
    if (!node) return false;
    auto const sz = node->getContentSize();
    if (!std::isfinite(sz.width) || !std::isfinite(sz.height) ||
        sz.width <= 0.f || sz.height <= 0.f) {
        return false;
    }
    CCPoint const c0 = node->convertToWorldSpace({0.f, 0.f});
    CCPoint const c1 = node->convertToWorldSpace({sz.width, 0.f});
    CCPoint const c2 = node->convertToWorldSpace({sz.width, sz.height});
    CCPoint const c3 = node->convertToWorldSpace({0.f, sz.height});
    float const minX = std::min({c0.x, c1.x, c2.x, c3.x});
    float const maxX = std::max({c0.x, c1.x, c2.x, c3.x});
    float const minY = std::min({c0.y, c1.y, c2.y, c3.y});
    float const maxY = std::max({c0.y, c1.y, c2.y, c3.y});
    if (!std::isfinite(minX) || !std::isfinite(maxX) ||
        !std::isfinite(minY) || !std::isfinite(maxY)) {
        return false;
    }
    outRect = {minX, minY, maxX - minX, maxY - minY};
    return outRect.w > 1.f && outRect.h > 1.f;
}

bool intersectRect(Rect const& a, Rect const& b, Rect& out) {
    float const x0 = std::max(a.x, b.x);
    float const y0 = std::max(a.y, b.y);
    float const x1 = std::min(a.x + a.w, b.x + b.w);
    float const y1 = std::min(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return false;
    out = {x0, y0, x1 - x0, y1 - y0};
    return true;
}

bool pointInRect(Vec2 p, Rect const& r) {
    return p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h;
}

bool isModalBlockingNode(CCNode* node) {
    if (!node) return false;
    if (node->getID() == "paimon-multisettings-panel"_spr) return true;
    return typeinfo_cast<FLAlertLayer*>(node) != nullptr ||
           typeinfo_cast<GJDropDownLayer*>(node) != nullptr ||
           typeinfo_cast<PauseLayer*>(node) != nullptr ||
           typeinfo_cast<DialogLayer*>(node) != nullptr;
}

bool isNodeOrDescendantOf(CCNode* node, CCNode* root) {
    if (!node || !root) return false;
    for (CCNode* cur = node; cur; cur = cur->getParent()) {
        if (cur == root) return true;
    }
    return false;
}

CCNode* rootAncestorOf(CCNode* node) {
    if (!node) return nullptr;
    CCNode* cur = node;
    while (cur->getParent()) cur = cur->getParent();
    return cur;
}

bool isSkippedSubtree(CCNode* node) {
    if (!node) return true;
    auto const id = node->getID();
    if (id == "paimon-snow-overlay"_spr ||
        id == "paimon-snow-ticker"_spr ||
        id == "paimon-hidden-menu"_spr ||
        id == "paimon-hidden-btn"_spr ||
        id == "paimon-hidden-animated"_spr ||
        id == "paimon-status-dock"_spr) {
        return true;
    }
    return typeinfo_cast<GJBaseGameLayer*>(node) != nullptr ||
           typeinfo_cast<MenuGameLayer*>(node) != nullptr ||
           typeinfo_cast<EditorUI*>(node) != nullptr ||
           typeinfo_cast<CCLabelBMFont*>(node) != nullptr ||
           typeinfo_cast<CCParticleSystem*>(node) != nullptr ||
           typeinfo_cast<AchievementBar*>(node) != nullptr;
}

CCNode* resolveButtonVisual(CCNode* item) {
    if (!item) return nullptr;
    if (auto* spriteBtn = typeinfo_cast<CCMenuItemSpriteExtra*>(item)) {
        if (!spriteBtn->isEnabled()) return nullptr;
        return paimon::safeNormalImage(spriteBtn);
    }
    if (auto* toggler = typeinfo_cast<CCMenuItemToggler*>(item)) {
        if (!toggler->isEnabled()) return nullptr;
        CCMenuItemSpriteExtra* sub = toggler->isToggled() ? toggler->m_onButton : toggler->m_offButton;
        if (!sub) return nullptr;
        return paimon::safeNormalImage(sub);
    }
    return nullptr;
}

bool isCornerArtSprite(CCSprite* sprite) {
    if (!sprite) return false;
    static constexpr std::array<char const*, 4> kCornerFrames = {
        "dailyLevelCorner_001.png",
        "rewardCorner_001.png",
        "gauntletCorner_001.png",
        "GJ_sideArt_001.png",
    };
    for (char const* name : kCornerFrames) {
        if (geode::cocos::isSpriteFrameName(sprite, name)) return true;
    }
    return false;
}

bool isBackdropOrDecorativeId(std::string_view id) {
    if (id.empty()) return false;
    return id.find("background") != std::string_view::npos ||
           id.find("paimon-bg") != std::string_view::npos ||
           id.find("paimon-wallpaper") != std::string_view::npos ||
           id.find("paimon-ambient") != std::string_view::npos ||
           id.find("paimon-glass") != std::string_view::npos ||
           id.find("paimon-blur") != std::string_view::npos ||
           id.find("paimon-pet") != std::string_view::npos ||
           id.find("wallpaper") != std::string_view::npos ||
           id == "main-menu-bg" || id == "menu-bg" || id == "bg" ||
           id.find("thumb") != std::string_view::npos ||
           id.find("avatar") != std::string_view::npos ||
           id.find("cover") != std::string_view::npos ||
           id.find("preview") != std::string_view::npos ||
           id.find("portrait") != std::string_view::npos ||
           id.find("corner") != std::string_view::npos ||
           id.find("border") != std::string_view::npos;
}

bool isTitleOrLogoId(std::string_view id) {
    if (id.empty()) return false;
    return id.find("title") != std::string_view::npos ||
           id.find("logo") != std::string_view::npos ||
           id.find("header") != std::string_view::npos ||
           id.find("banner") != std::string_view::npos;
}

bool hasVisiblePauseLayer(CCScene* scene) {
    if (!scene) return false;
    auto* children = scene->getChildren();
    if (!children) return false;
    for (unsigned int i = 0; i < children->count(); ++i) {
        if (auto* pl = typeinfo_cast<PauseLayer*>(children->objectAtIndex(i))) {
            if (pl->isVisible()) return true;
        }
    }
    return false;
}

bool hasLoadingLayer(CCScene* scene) {
    if (!scene) return false;
    auto* children = scene->getChildren();
    if (!children) return false;
    for (unsigned int i = 0; i < children->count(); ++i) {
        if (typeinfo_cast<LoadingLayer*>(children->objectAtIndex(i))) {
            return true;
        }
    }
    return false;
}

bool hasMenuLayer(CCScene* scene) {
    if (!scene) return false;
    auto* children = scene->getChildren();
    if (!children) return false;
    for (unsigned int i = 0; i < children->count(); ++i) {
        if (auto* ml = typeinfo_cast<MenuLayer*>(children->objectAtIndex(i))) {
            if (ml->isVisible()) return true;
        }
    }
    return false;
}

class SnowOverlayNode final : public CCNode {
public:
    static SnowOverlayNode* create() {
        auto* ret = new SnowOverlayNode();
        if (ret && ret->init()) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        this->setID("paimon-snow-overlay"_spr);
        this->setPosition({0.f, 0.f});
        this->setAnchorPoint({0.f, 0.f});
        if (auto* prog = CCShaderCache::sharedShaderCache()->programForKey(kCCShader_PositionTextureColor)) {
            this->setShaderProgram(prog);
        }
        return true;
    }

    void draw() override {
        // Lazily sample up to 3 uncached sprite silhouettes while GL/EGL context is current.
        SnowManager::get().resolvePendingContoursOnGL();

        auto const& verts = SnowManager::get().glVertices();
        if (verts.empty()) return;

        auto* tex = SnowAtlas::get().texture();
        if (!tex) return;

        auto* prog = CCShaderCache::sharedShaderCache()->programForKey(kCCShader_PositionTextureColor);
        if (!prog) return;
        if (this->getShaderProgram() != prog) this->setShaderProgram(prog);

        CC_NODE_DRAW_SETUP();

#if CC_TEXTURE_ATLAS_USE_VAO
        ccGLBindVAO(0);
#endif
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        ccGLBindTexture2D(tex->getName());
        ccGLBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        ccGLEnableVertexAttribs(kCCVertexAttribFlag_PosColorTex);

        constexpr size_t kStride = sizeof(ccV2F_C4B_T2F);
        glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE,
                              kStride, &verts[0].vertices);
        glVertexAttribPointer(kCCVertexAttrib_Color, 4, GL_UNSIGNED_BYTE, GL_TRUE,
                              kStride, &verts[0].colors);
        glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE,
                              kStride, &verts[0].texCoords);

        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts.size()));

        CHECK_GL_ERROR_DEBUG();
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
        CC_INCREMENT_GL_DRAWS(1);
#endif
    }
};

struct ChildOrder {
    CCNode* node;
    int zOrder;
    unsigned int arrival;
};

} // namespace

SnowManager& SnowManager::get() {
    static auto* inst = new SnowManager();
    return *inst;
}

SnowManager::SnowManager() {
    m_trackedTargets.reserve(kMaxTrackedTargets);
    m_pendingSamples.reserve(16);
    m_ledges.reserve(kMaxTrackedTargets);
    m_occluders.reserve(kMaxTrackedTargets);
    m_foregroundOccluders.reserve(4);
    m_pendingStrokes.reserve(16);
    m_simVerts.reserve(6144);
    m_glVerts.reserve(6144);
    m_touches.reserve(8);
}

std::filesystem::path SnowManager::configPath() const {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "snow_config.json";
}

void SnowManager::init() {
    if (m_loaded) return;
    loadConfig();
    m_loaded = true;
    syncFromModSetting();
    attachToOverlay();
}

void SnowManager::shutdown() {
    saveConfig();
    detachFromOverlay();
    m_trackedTargets.clear();
    m_pendingSamples.clear();
    m_ledges.clear();
    m_foregroundOccluders.clear();
    m_statusDock.reset();
    m_statusDockPanel.reset();
    m_pendingStrokes.clear();
    m_glVerts.clear();
    m_sim.reset();
    bool canDeleteGL = !paimon::isRuntimeShuttingDown() && !paimon::glreload::isCleaningLostContext();
#if defined(GEODE_IS_ANDROID)
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) canDeleteGL = false;
#endif
    SnowContourCache::get().onGLContextReload(canDeleteGL);
    SnowAtlas::get().invalidate(canDeleteGL);
}

void SnowManager::loadConfig() {
    auto path = configPath();
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
        if (auto raw = geode::utils::file::readString(paimon::paths::toSdkPath(path))) {
            if (auto parsed = matjson::parse(raw.unwrap()); parsed.isOk()) {
                auto const& j = parsed.unwrap();
                if (j.isObject()) {
                    m_config.enabled = j["enabled"].asBool().unwrapOr(m_config.enabled);
                    m_config.preset = static_cast<int>(j["preset"].asInt().unwrapOr(m_config.preset));
                    m_config.theme = static_cast<int>(j["theme"].asInt().unwrapOr(m_config.theme));
                    m_config.density = static_cast<float>(j["density"].asDouble().unwrapOr(m_config.density));
                    m_config.windStrength = static_cast<float>(j["windStrength"].asDouble().unwrapOr(m_config.windStrength));
                    m_config.accumulationRate = static_cast<float>(j["accumulationRate"].asDouble().unwrapOr(m_config.accumulationRate));
                    m_config.maxPileHeight = static_cast<float>(j["maxPileHeight"].asDouble().unwrapOr(m_config.maxPileHeight));
                    m_config.brushRadius = static_cast<float>(j["brushRadius"].asDouble().unwrapOr(m_config.brushRadius));
                    m_config.frostSparkles = j["frostSparkles"].asBool().unwrapOr(m_config.frostSparkles);
                    m_config.snowInPause = j["snowInPause"].asBool().unwrapOr(m_config.snowInPause);
                    m_config.snowOnAssets = j["snowOnAssets"].asBool().unwrapOr(m_config.snowOnAssets);
                    m_config.mainMenuOnly = j["mainMenuOnly"].asBool().unwrapOr(m_config.mainMenuOnly);
                }
            }
        }
    }
    sanitizeConfig(m_config);
}

void SnowManager::saveConfig() {
    matjson::Value j = matjson::Value::object();
    j["enabled"] = m_config.enabled;
    j["preset"] = m_config.preset;
    j["theme"] = m_config.theme;
    j["density"] = static_cast<double>(m_config.density);
    j["windStrength"] = static_cast<double>(m_config.windStrength);
    j["accumulationRate"] = static_cast<double>(m_config.accumulationRate);
    j["maxPileHeight"] = static_cast<double>(m_config.maxPileHeight);
    j["brushRadius"] = static_cast<double>(m_config.brushRadius);
    j["frostSparkles"] = m_config.frostSparkles;
    j["snowInPause"] = m_config.snowInPause;
    j["snowOnAssets"] = m_config.snowOnAssets;
    j["mainMenuOnly"] = m_config.mainMenuOnly;

    (void)paimon::file::writeAtomically(configPath(), std::string_view(j.dump(2)));
}

void SnowManager::setConfig(SnowConfig const& cfg, bool persist) {
    bool const prevEnabled = m_config.enabled;
    bool const prevAssets = m_config.snowOnAssets;
    m_config = cfg;
    sanitizeConfig(m_config);

    if (auto* mod = Mod::get(); mod && mod->hasSetting("snow-enabled")) {
        if (mod->getSettingValue<bool>("snow-enabled") != m_config.enabled) {
            mod->setSettingValue<bool>("snow-enabled", m_config.enabled);
            paimon::settings::internal::invalidateSettingsCache();
        }
    }

    if (persist) saveConfig();

    if (m_config.snowOnAssets != prevAssets) {
        m_rescanNeeded = true;
    }

    if (m_config.enabled && !prevEnabled) {
        m_rescanNeeded = true;
        attachToOverlay();
    } else if (!m_config.enabled && prevEnabled) {
        m_glVerts.clear();
        m_sim.clearCaps();
        detachFromOverlay();
    }
}

void SnowManager::setEnabled(bool enabled, bool persist) {
    SnowConfig next = m_config;
    next.enabled = enabled;
    setConfig(next, persist);
}

void SnowManager::syncFromModSetting() {
    auto* mod = Mod::get();
    if (!mod || !mod->hasSetting("snow-enabled")) return;
    bool const settingVal = mod->getSettingValue<bool>("snow-enabled");
    if (settingVal != m_config.enabled) {
        m_config.enabled = settingVal;
        saveConfig();
        if (m_config.enabled) {
            m_rescanNeeded = true;
            attachToOverlay();
        } else {
            m_glVerts.clear();
            m_sim.clearCaps();
            detachFromOverlay();
        }
    }
}

void SnowManager::requestRescan() {
    m_rescanNeeded = true;
}

bool SnowManager::isAttached() const {
    auto* node = m_overlayNode.get();
    return node != nullptr && node->getParent() != nullptr;
}

void SnowManager::attachToOverlay() {
    if (!m_config.enabled || paimon::isRuntimeShuttingDown()) return;
    auto* overlay = OverlayManager::get();
    if (!overlay) return;

    if (auto* existing = m_overlayNode.get(); existing && existing->getParent() == overlay) {
        if (existing->getZOrder() != kSnowOverlayZOrder) {
            overlay->reorderChild(existing, kSnowOverlayZOrder);
        }
        return;
    }

    detachFromOverlay();
    if (auto* node = SnowOverlayNode::create()) {
        overlay->addChild(node, kSnowOverlayZOrder);
        m_overlayNode = node;
    }
}

void SnowManager::detachFromOverlay() {
    if (auto* node = m_overlayNode.get()) {
        node->removeFromParentAndCleanup(true);
    }
    m_overlayNode = nullptr;
}

void SnowManager::onGLContextReload(bool oldContextStillAlive) {
    SnowContourCache::get().onGLContextReload(oldContextStillAlive);
    SnowAtlas::get().invalidate(oldContextStillAlive);
    detachFromOverlay();
    if (m_config.enabled && !paimon::isRuntimeShuttingDown()) {
        attachToOverlay();
        m_rescanNeeded = true;
    }
}

void SnowManager::onMouseButton(bool down) {
    m_mouseDown = down;
}

void SnowManager::onTouchBegan(int touchId, CCPoint const& pos) {
    if (!m_config.enabled || !std::isfinite(pos.x) || !std::isfinite(pos.y)) return;
    Vec2 const p{pos.x, pos.y};
    for (auto& t : m_touches) {
        if (t.id == touchId) {
            t.lastPos = p;
            return;
        }
    }
    if (m_touches.size() < 8) {
        m_touches.push_back({touchId, p});
    }
    m_pendingStrokes.push_back({
        p,
        {p.x + 1.f, p.y + 1.f},
        {0.f, 35.f},
        m_config.brushRadius * 0.72f,
        0.18f
    });
}

void SnowManager::onTouchMoved(int touchId, CCPoint const& pos) {
    if (!m_config.enabled || !std::isfinite(pos.x) || !std::isfinite(pos.y)) return;
    Vec2 const p{pos.x, pos.y};
    for (auto& t : m_touches) {
        if (t.id == touchId) {
            float const dx = p.x - t.lastPos.x;
            float const dy = p.y - t.lastPos.y;
            float const dist = std::hypot(dx, dy);
            if (dist > 0.5f && dist < 240.f) {
                float const invDt = 60.f;
                m_pendingStrokes.push_back({
                    t.lastPos,
                    p,
                    {dx * invDt, dy * invDt},
                    m_config.brushRadius,
                    1.05f
                });
            }
            t.lastPos = p;
            return;
        }
    }
    m_touches.push_back({touchId, p});
}

void SnowManager::onTouchEnded(int touchId) {
    for (auto it = m_touches.begin(); it != m_touches.end(); ++it) {
        if (it->id == touchId) {
            m_touches.erase(it);
            return;
        }
    }
}

void SnowManager::blowAllSnowAway() {
    m_sim.blowAllSnowAway();
    rebuildGLVertices();
}

void SnowManager::resetDefaults() {
    SnowConfig def{};
    def.enabled = m_config.enabled;
    setConfig(def, true);
}

bool SnowManager::shouldShowInCurrentScene(CCScene* scene, bool& outScanTargets) const {
    outScanTargets = false;
    if (!m_config.enabled || paimon::isRuntimeShuttingDown() || !scene) return false;

    if (paimon::gameplayperf::isOptionActive(paimon::gameplayperf::kModVisualsModuleId)) {
        return false;
    }

    if (m_config.mainMenuOnly) {
        if (!hasMenuLayer(scene)) {
            return false;
        }
        outScanTargets = true;
        return true;
    }

    if (typeinfo_cast<CCTransitionScene*>(scene)) {
        outScanTargets = false;
        return true;
    }

    if (hasLoadingLayer(scene)) {
        return false;
    }

    if (auto* lel = LevelEditorLayer::get(); lel && paimon::isDirectChildOf(scene, lel)) {
        return false;
    }

    if (paimon::getLivePlayLayer()) {
        if (m_config.snowInPause && hasVisiblePauseLayer(scene)) {
            outScanTargets = true;
            return true;
        }
        return false;
    }

    outScanTargets = true;
    return true;
}

void SnowManager::scanSceneTargets(CCScene* scene) {
    m_trackedTargets.clear();
    if (!scene) return;

    auto* director = CCDirector::get();
    if (!director) return;
    CCSize const winSize = director->getWinSize();
    if (winSize.width < 20.f || winSize.height < 20.f) return;

    int budget = kMaxScanNodes;
    bool modalBlocked = false;

    struct WalkState {
        CCNode* clipNode = nullptr;
        Rect clipRect{};
        bool hasClip = false;
    };

    auto classifyButtonVisual = [&](CCNode* item, CCNode* visual) -> TargetKind {
        if (typeinfo_cast<CircleButtonSprite*>(visual)) {
            return TargetKind::CircleButton;
        }
        if (typeinfo_cast<ButtonSprite*>(visual) ||
            typeinfo_cast<NineSlice*>(visual) ||
            typeinfo_cast<extension::CCScale9Sprite*>(visual)) {
            return TargetKind::RoundedRect;
        }
        if (typeinfo_cast<CCSprite*>(visual)) {
            return TargetKind::Sprite;
        }
        // Custom container (e.g. Paimon profile picture container)
        if (item && item->getID() == "profile-button") {
            return TargetKind::AvatarFrame;
        }
        return TargetKind::RoundedRect;
    };

    auto registerTarget = [&](CCNode* item, CCNode* visual, WalkState const& state,
                              TargetKind kind, bool isAsset, bool isWideAsset) {
        if (!item || !visual || m_trackedTargets.size() >= kMaxTrackedTargets) return;
        Rect bounds{};
        if (!computeWorldBoundsRect(visual, bounds)) return;
        if (bounds.w < 16.f || bounds.h < 14.f ||
            bounds.w > winSize.width * 0.92f || bounds.h > winSize.height * 0.85f) {
            return;
        }
        bool const visibleInView =
            bounds.x + bounds.w > 0.f && bounds.x < winSize.width &&
            bounds.y + bounds.h > 0.f && bounds.y < winSize.height;
        if (!visibleInView) return;

        if (state.hasClip) {
            Rect dummy{};
            if (!intersectRect(bounds, state.clipRect, dummy)) return;
        }

        TrackedTarget tt;
        tt.id = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(item));
        tt.item.reset(item);
        tt.visual.reset(visual);
        if (state.clipNode) tt.clipNode.reset(state.clipNode);
        tt.kind = kind;
        tt.isAsset = isAsset;
        tt.isWideAsset = isWideAsset;
        m_trackedTargets.push_back(std::move(tt));
    };

    auto walk = [&](auto& self, CCNode* node, int depth, WalkState state) -> void {
        if (!node || --budget < 0 || depth > kMaxScanDepth ||
            !node->isVisible() || !node->isRunning() ||
            m_trackedTargets.size() >= kMaxTrackedTargets) {
            return;
        }
        if (isSkippedSubtree(node)) return;

        if (auto* scroll = typeinfo_cast<ScrollLayer*>(node)) {
            Rect scrollRect{};
            if (!computeWorldBoundsRect(scroll, scrollRect)) return;
            if (state.hasClip) {
                if (!intersectRect(state.clipRect, scrollRect, state.clipRect)) return;
            } else {
                state.hasClip = true;
                state.clipRect = scrollRect;
            }
            state.clipNode = scroll;
        } else if (auto* scrollExt = typeinfo_cast<CCScrollLayerExt*>(node)) {
            if (scrollExt->m_cutContent) {
                Rect scrollRect{};
                if (!computeWorldBoundsRect(scrollExt, scrollRect)) return;
                if (state.hasClip) {
                    if (!intersectRect(state.clipRect, scrollRect, state.clipRect)) return;
                } else {
                    state.hasClip = true;
                    state.clipRect = scrollRect;
                }
                state.clipNode = scrollExt;
            }
        }

        if (auto* menu = typeinfo_cast<CCMenu*>(node); menu && !menu->isTouchEnabled()) {
            return;
        }

        if (auto* visual = resolveButtonVisual(node)) {
            TargetKind const kind = classifyButtonVisual(node, visual);
            registerTarget(node, visual, state, kind, false, false);
            return;
        }

        // Prominent UI Assets (logos, title banners, exposed frames) when enabled
        if (m_config.snowOnAssets && depth >= 1) {
            if (auto* spr = typeinfo_cast<CCSprite*>(node)) {
                auto const id = spr->getID();
                auto const bf = spr->getBlendFunc();
                bool const additive = (bf.dst == GL_ONE && bf.src != GL_ZERO);
                bool const isGameplayWidget =
                    typeinfo_cast<SimplePlayer*>(spr) != nullptr ||
                    typeinfo_cast<GJDifficultySprite*>(spr) != nullptr ||
                    typeinfo_cast<ColorChannelSprite*>(spr) != nullptr ||
                    typeinfo_cast<GJItemIcon*>(spr) != nullptr ||
                    typeinfo_cast<CCAnimatedSprite*>(spr) != nullptr ||
                    typeinfo_cast<CCPartAnimSprite*>(spr) != nullptr ||
                    typeinfo_cast<LazySprite*>(spr) != nullptr;
                if (!additive && !isGameplayWidget && !isCornerArtSprite(spr) &&
                    !isBackdropOrDecorativeId(id) && !state.hasClip) {
                    Rect bounds{};
                    if (computeWorldBoundsRect(spr, bounds)) {
                        bool const fullBackdrop =
                            (bounds.w >= winSize.width * 0.78f && bounds.h >= winSize.height * 0.78f) ||
                            (spr->getZOrder() <= -4 && bounds.w >= winSize.width * 0.60f);
                        bool const prominentHeader =
                            !fullBackdrop &&
                            bounds.w >= 90.f && bounds.h >= 20.f &&
                            bounds.w <= winSize.width * 0.90f && bounds.h <= winSize.height * 0.36f &&
                            (isTitleOrLogoId(id) ||
                             (bounds.w >= 140.f && bounds.y + bounds.h >= winSize.height * 0.56f &&
                              bounds.y + bounds.h <= winSize.height - 2.f));
                        if (prominentHeader) {
                            bool const wide = (bounds.w / std::max(1.f, bounds.h)) > 2.0f;
                            registerTarget(spr, spr, state, TargetKind::Sprite, true, wide);
                            return;
                        }
                    }
                }
            } else if ((typeinfo_cast<NineSlice*>(node) || typeinfo_cast<extension::CCScale9Sprite*>(node)) &&
                       !state.hasClip && !isBackdropOrDecorativeId(node->getID())) {
                Rect bounds{};
                if (computeWorldBoundsRect(node, bounds)) {
                    // Only exposed outer window/popup frames, not translucent dark insets
                    GLubyte opacity = 255;
                    if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node)) {
                        opacity = rgba->getOpacity();
                    }
                    bool const isExposedFrame =
                        opacity >= 210 &&
                        bounds.w >= 170.f && bounds.h >= 100.f &&
                        bounds.w <= winSize.width * 0.90f &&
                        bounds.y + bounds.h <= winSize.height - 6.f &&
                        bounds.y >= 16.f;
                    if (isExposedFrame) {
                        registerTarget(node, node, state, TargetKind::RoundedRect, true, false);
                    }
                }
            }
        }

        auto* children = node->getChildren();
        if (!children || children->count() == 0) return;

        std::vector<ChildOrder> ordered;
        ordered.reserve(children->count());
        for (unsigned int i = 0; i < children->count(); ++i) {
            if (auto* child = typeinfo_cast<CCNode*>(children->objectAtIndex(i))) {
                ordered.push_back({child, child->getZOrder(), child->getOrderOfArrival()});
            }
        }
        if (ordered.size() > 1) {
            std::sort(ordered.begin(), ordered.end(), [](ChildOrder const& a, ChildOrder const& b) {
                if (a.zOrder != b.zOrder) return a.zOrder < b.zOrder;
                return a.arrival < b.arrival;
            });
        }

        for (size_t i = ordered.size(); i > 0; --i) {
            auto* child = ordered[i - 1].node;
            if (!child->isVisible()) continue;

            if (isModalBlockingNode(child)) {
                self(self, child, depth + 1, state);
                modalBlocked = true;
                return;
            }
            self(self, child, depth + 1, state);
            if (modalBlocked || budget < 0 || m_trackedTargets.size() >= kMaxTrackedTargets) return;
        }
    };

    walk(walk, scene, 0, {});
}

void SnowManager::collectForegroundOccluders(CCSize const& winSize) {
    m_foregroundOccluders.clear();
    if (winSize.width <= 1.f || winSize.height <= 1.f) return;

    auto* director = CCDirector::get();
    auto* scene = director ? director->getRunningScene() : nullptr;
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene)) return;

    auto addOccluder = [&](CCNode* root, Rect const& rect) {
        if (!root || rect.w <= 1.f || rect.h <= 1.f) return;
        for (auto const& existing : m_foregroundOccluders) {
            if (existing.root == root) return;
        }
        m_foregroundOccluders.push_back({rect, root});
    };

    // Full-screen modal roots (popups, dropdowns, pause, own settings panel):
    // their dim/background covers whatever sits behind them, so snow caps on
    // the base layer must not draw over them. Descendants stay exempt.
    auto considerModalRoot = [&](CCNode* node) {
        if (!node || !node->getParent() || !node->isRunning()) return;
        if (!geode::cocos::nodeIsVisible(node)) return;
        if (!isModalBlockingNode(node)) return;
        addOccluder(node, {0.f, 0.f, winSize.width, winSize.height});
    };

    auto considerChildren = [&](CCNode* parent) {
        auto* children = parent ? parent->getChildren() : nullptr;
        if (!children) return;
        for (unsigned int i = 0; i < children->count(); ++i) {
            considerModalRoot(typeinfo_cast<CCNode*>(children->objectAtIndex(i)));
        }
    };

    considerChildren(scene);
    // Popups nested one level inside the base layer (e.g. added to MenuLayer).
    if (auto* children = scene->getChildren()) {
        for (unsigned int i = 0; i < children->count(); ++i) {
            if (auto* child = typeinfo_cast<CCNode*>(children->objectAtIndex(i))) {
                considerChildren(child);
            }
        }
    }
    // Modals hosted by the overlay manager draw above the scene too.
    // (The snow overlay itself is a plain CCNode and never passes the modal test.)
    if (auto* overlay = OverlayManager::get()) {
        considerChildren(overlay);
    }

    // Top-right status dock: a partial panel, so occlude only its real rect
    // (the pill when closed, the opened panel when shown).
    auto resolveCached = [&](auto& handle, auto finder) -> CCNode* {
        if (auto* cached = handle.get()) {
            if (cached->isRunning() && rootAncestorOf(cached) == scene) return cached;
            handle.reset();
        }
        if (CCNode* found = finder()) {
            if (found->isRunning() && rootAncestorOf(found) == scene) handle.reset(found);
        }
        return handle.get();
    };

    CCNode* dock = resolveCached(m_statusDock, [&] {
        return scene->getChildByIDRecursive("paimon-status-dock"_spr);
    });
    if (dock && geode::cocos::nodeIsVisible(dock)) {
        CCNode* panel = resolveCached(m_statusDockPanel, [&] {
            return dock->getChildByIDRecursive("paimon-status-dock-panel"_spr);
        });
        Rect rect{};
        if (panel && panel->isVisible() && geode::cocos::nodeIsVisible(panel) &&
            computeWorldBoundsRect(panel, rect)) {
            addOccluder(panel, rect);
        } else if (computeWorldBoundsRect(dock, rect)) {
            addOccluder(dock, rect);
        }
    }
}

void SnowManager::collectLiveLedges(CCSize const& winSize) {
    m_ledges.clear();
    m_occluders.clear();
    m_pendingSamples.clear();
    collectForegroundOccluders(winSize);

    auto& contourCache = SnowContourCache::get();

    for (auto const& tt : m_trackedTargets) {
        auto* item = tt.item.get();
        auto* visual = tt.visual.get();
        if (!item || !visual || !item->isRunning() || !visual->isRunning()) continue;
        if (!geode::cocos::nodeIsVisible(item) || !geode::cocos::nodeIsVisible(visual)) continue;

        auto const sz = visual->getContentSize();
        if (!std::isfinite(sz.width) || !std::isfinite(sz.height) ||
            sz.width <= 1.f || sz.height <= 1.f) {
            continue;
        }

        CCPoint const bl = visual->convertToWorldSpace({0.f, 0.f});
        CCPoint const br = visual->convertToWorldSpace({sz.width, 0.f});
        CCPoint const tl = visual->convertToWorldSpace({0.f, sz.height});
        CCPoint const tr = visual->convertToWorldSpace({sz.width, sz.height});
        if (!std::isfinite(bl.x) || !std::isfinite(bl.y) ||
            !std::isfinite(br.x) || !std::isfinite(br.y) ||
            !std::isfinite(tl.x) || !std::isfinite(tl.y) ||
            !std::isfinite(tr.x) || !std::isfinite(tr.y)) {
            continue;
        }

        Vec2 const axisX{br.x - bl.x, br.y - bl.y};
        Vec2 const axisY{tl.x - bl.x, tl.y - bl.y};
        float const worldW = std::hypot(axisX.x, axisX.y);
        float const worldH = std::hypot(axisY.x, axisY.y);
        if (worldW < 14.f || worldH < 12.f) continue;

        // Skip elements flipped upside down or tilted > ~28 degrees
        if (axisX.x <= 0.f || axisY.y <= 0.f || std::fabs(axisX.y) > axisX.x * 0.54f) continue;

        float const minX = std::min({bl.x, br.x, tl.x, tr.x});
        float const maxX = std::max({bl.x, br.x, tl.x, tr.x});
        float const minY = std::min({bl.y, br.y, tl.y, tr.y});
        float const maxY = std::max({bl.y, br.y, tl.y, tr.y});
        if (maxX < 0.f || minX > winSize.width || maxY < 0.f || minY > winSize.height) {
            continue;
        }

        ContourProfile contour{};
        if (tt.kind == TargetKind::CircleButton) {
            contour = makeCircleProfile();
        } else if (tt.kind == TargetKind::AvatarFrame) {
            contour = makeRoundedRectProfile(0.14f);
        } else if (tt.kind == TargetKind::RoundedRect) {
            contour = makeRoundedRectProfile(0.09f);
        } else if (auto* sprite = typeinfo_cast<CCSprite*>(visual)) {
            // Pure CPU cache lookup only; GPU FBO sampling runs safely inside SnowOverlayNode::draw.
            if (!contourCache.tryGetCachedContour(sprite, tt.isWideAsset, contour)) {
                if (m_pendingSamples.size() < 16) {
                    m_pendingSamples.push_back({paimon::SafeNodeHandle<CCSprite>(sprite), tt.isWideAsset});
                }
                if (!tt.isAsset && maxX - minX > 8.f && maxY - minY > 8.f) {
                    m_occluders.push_back({minX + 2.f, minY + 2.f, (maxX - minX) - 4.f, (maxY - minY) - 4.f});
                }
                continue;
            }
        } else {
            contour = makeRoundedRectProfile(0.09f);
        }

        ButtonLedge ledge;
        ledge.id = tt.id;
        ledge.origin = {bl.x, bl.y};
        ledge.axisX = axisX;
        ledge.axisY = axisY;
        ledge.contour = contour;
        ledge.isAsset = tt.isAsset;

        // Front-to-back foreground occlusion: mask bins covered by a higher-Z button
        // or by a popup/panel drawn in front of this element.
        {
            // Foreground rects that apply to this target (its own popup stays exempt).
            Rect fgRects[8];
            int fgCount = 0;
            for (auto const& fg : m_foregroundOccluders) {
                if (isNodeOrDescendantOf(item, fg.root) ||
                    isNodeOrDescendantOf(visual, fg.root)) {
                    continue;
                }
                if (fgCount < 8) fgRects[fgCount++] = fg.rect;
            }

            if (!m_occluders.empty() || fgCount > 0) {
                bool anyDrawable = false;
                for (int b = 0; b < kContourBins; ++b) {
                    if (ledge.contour.surfaceY[b] < 0.f || ledge.contour.catchWeight[b] <= 0.02f) continue;
                    float const u = (static_cast<float>(b) + 0.5f) / static_cast<float>(kContourBins);
                    Vec2 const p = worldPointOnLedge(ledge, u, ledge.contour.surfaceY[b]);
                    bool occluded = false;
                    for (auto const& occ : m_occluders) {
                        if (pointInRect(p, occ)) {
                            occluded = true;
                            break;
                        }
                    }
                    if (!occluded) {
                        for (int f = 0; f < fgCount; ++f) {
                            if (pointInRect(p, fgRects[f])) {
                                occluded = true;
                                break;
                            }
                        }
                    }
                    if (occluded) {
                        ledge.contour.surfaceY[b] = -1.f;
                        ledge.contour.catchWeight[b] = 0.f;
                    } else {
                        anyDrawable = true;
                    }
                }
                ledge.contour.valid = anyDrawable;
            }
        }

        // Record this element as an occluder for lower-Z elements behind it
        if (!tt.isAsset && (maxX - minX) > 8.f && (maxY - minY) > 8.f) {
            m_occluders.push_back({minX + 2.f, minY + 2.f, (maxX - minX) - 4.f, (maxY - minY) - 4.f});
        }

        if (!ledge.contour.valid) continue;

        if (auto* clip = tt.clipNode.get()) {
            Rect cr{};
            if (computeWorldBoundsRect(clip, cr)) {
                ledge.hasClip = true;
                ledge.clipRect = cr;
            }
        }

        m_ledges.push_back(std::move(ledge));
    }
}

void SnowManager::resolvePendingContoursOnGL() {
    auto& cache = SnowContourCache::get();
    cache.beginFrame();
    if (m_pendingSamples.empty()) return;

    for (auto const& req : m_pendingSamples) {
        if (auto* sprite = req.sprite.get(); sprite && sprite->isRunning()) {
            if (!cache.sampleSpriteContourOnGL(sprite, req.isWideAsset)) {
                break; // Per-frame GPU budget reached
            }
        }
    }
    m_pendingSamples.clear();
}

void SnowManager::collectDesktopMouseStroke(float dt) {
#if !defined(GEODE_IS_ANDROID) && !defined(GEODE_IS_IOS) && !defined(GEODE_IS_MOBILE)
    CCPoint const mp = geode::cocos::getMousePos();
    if (!std::isfinite(mp.x) || !std::isfinite(mp.y)) return;

    Vec2 const curr{mp.x, mp.y};
    if (!m_hasLastMouse) {
        m_lastMouse = curr;
        m_hasLastMouse = true;
        return;
    }

    float const dx = curr.x - m_lastMouse.x;
    float const dy = curr.y - m_lastMouse.y;
    float const dist = std::hypot(dx, dy);
    if (dist > 240.f) {
        m_lastMouse = curr;
        return;
    }

    if (dist > 0.45f) {
        float const safeDt = std::max(0.004f, dt);
        m_pendingStrokes.push_back({
            m_lastMouse,
            curr,
            {dx / safeDt, dy / safeDt},
            m_config.brushRadius,
            m_mouseDown ? 1.15f : 0.72f
        });
    }
    m_lastMouse = curr;
#else
    (void)dt;
#endif
}

void SnowManager::rebuildGLVertices() {
    m_sim.buildVertices(m_simVerts, SnowAtlas::get().layout(), m_config);
    m_glVerts.resize(m_simVerts.size());
    for (size_t i = 0; i < m_simVerts.size(); ++i) {
        auto const& src = m_simVerts[i];
        m_glVerts[i] = {
            {src.x, src.y},
            {src.color.r, src.color.g, src.color.b, src.color.a},
            {src.u, src.v}
        };
    }
}

void SnowManager::update(float dt) {
    if (paimon::isRuntimeShuttingDown() || !m_config.enabled) {
        if (!m_glVerts.empty()) m_glVerts.clear();
        return;
    }

    auto* director = CCDirector::get();
    auto* scene = director ? director->getRunningScene() : nullptr;
    if (!scene) return;

    bool scanTargets = false;
    bool const show = shouldShowInCurrentScene(scene, scanTargets);
    if (auto* node = m_overlayNode.get()) {
        node->setVisible(show);
    } else if (show) {
        attachToOverlay();
    }

    if (!show) {
        m_pendingStrokes.clear();
        m_pendingSamples.clear();
        m_glVerts.clear();
        m_ledgeCooldown = 0.f;
        m_hasLastMouse = false;
        if (scene != m_lastScene) {
            m_lastScene = scene;
            m_trackedTargets.clear();
            m_sim.clearCaps();
            m_touches.clear();
        }
        return;
    }

    if (auto* overlay = OverlayManager::get()) {
        if (auto* node = m_overlayNode.get(); node && node->getParent() == overlay) {
            if (node->getZOrder() != kSnowOverlayZOrder) {
                overlay->reorderChild(node, kSnowOverlayZOrder);
            }
        }
    }

    if (scene != m_lastScene) {
        m_lastScene = scene;
        m_rescanNeeded = true;
        m_ledgeCooldown = 0.f;
        m_hasLastMouse = false;
        m_touches.clear();
    }

    dt = std::isfinite(dt) ? std::clamp(dt, 0.f, 0.05f) : 0.f;
    m_scanCooldown -= dt;
    if (scanTargets && (m_rescanNeeded || m_scanCooldown <= 0.f)) {
        scanSceneTargets(scene);
        m_rescanNeeded = false;
        m_scanCooldown = 0.25f;
    } else if (!scanTargets) {
        m_trackedTargets.clear();
    }

    CCSize const winSize = director->getWinSize();
    m_ledgeCooldown -= dt;
    if (m_ledgeCooldown <= 0.f) {
        collectLiveLedges(winSize);
        m_ledgeCooldown = isMobilePlatform() ? 0.066f : 0.033f;
    }
    collectDesktopMouseStroke(dt);

    m_sim.step(
        dt,
        {winSize.width, winSize.height},
        m_config,
        isMobilePlatform(),
        m_ledges,
        m_pendingStrokes
    );
    m_pendingStrokes.clear();

    rebuildGLVertices();
}

} // namespace paimon::snow
