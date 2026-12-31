#include "../../../utils/FilesystemPath.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "FrameGenRenderer.hpp"
#include "FrameInterpolator.hpp"
#include "../../engine-optimizer/EngineOptimizer.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/EndPortalObject.hpp>
#include <Geode/binding/GJBaseGameLayer.hpp>
#include <Geode/binding/GJGroundLayer.hpp>
#include <Geode/binding/GJMGLayer.hpp>
#include <Geode/binding/GameObject.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/cocos/layers_scenes_transitions_nodes/CCTransition.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>

using namespace geode::prelude;

namespace paimon::frameinterp {

namespace {

// gd 2.2 ticks at 240 steps per second. only feeds the lag math,
// so a tickrate-changing mod skews latency, not smoothing.
constexpr double kPhysicsStep = 1.0 / 240.0;

// past this it's a jump, not motion (teleport, checkpoint...):
// drawn as-is that frame, no interpolation.
constexpr float kSnapSpeed = 4000.f;
constexpr float kSnapSpin  = 2000.f;
constexpr float kSnapZoom  = 4.f;

constexpr float kEpsilon = 0.0005f;

constexpr uint8_t kPos   = 1;
constexpr uint8_t kRot   = 2;
constexpr uint8_t kScale = 4;

using paimon::engineopt::fastWrapAngleDelta;
using paimon::engineopt::HermiteBasis;
using paimon::engineopt::hermiteAngleFast;
using paimon::engineopt::hermiteScalarFast;
using paimon::engineopt::makeHermiteBasis;

Transform readTransform(CCNode* node) {
    Transform out;
    out.pos    = node->getPosition();
    out.rotX   = node->getRotationX();
    out.rotY   = node->getRotationY();
    out.scaleX = node->getScaleX();
    out.scaleY = node->getScaleY();
    return out;
}

void writeTransform(CCNode* node, Transform const& state, uint8_t mask) {
    if (mask & kPos) node->setPosition(state.pos);
    if (mask & kRot) {
        node->setRotationX(state.rotX);
        node->setRotationY(state.rotY);
    }
    if (mask & kScale) {
        node->setScaleX(state.scaleX);
        node->setScaleY(state.scaleY);
    }
}

Transform mixLinear(Transform const& from, Transform const& to, float t) {
    Transform out;
    out.pos.x  = from.pos.x  + (to.pos.x  - from.pos.x)  * t;
    out.pos.y  = from.pos.y  + (to.pos.y  - from.pos.y)  * t;
    out.rotX   = from.rotX   + fastWrapAngleDelta(from.rotX, to.rotX) * t;
    out.rotY   = from.rotY   + fastWrapAngleDelta(from.rotY, to.rotY) * t;
    out.scaleX = from.scaleX + (to.scaleX - from.scaleX) * t;
    out.scaleY = from.scaleY + (to.scaleY - from.scaleY) * t;
    return out;
}

Transform mixCubic(Transform const& p0, Transform const& p1, Transform const& p2,
                   HermiteBasis const& basis) {
    Transform out;
    out.pos.x  = hermiteScalarFast(p0.pos.x,  p1.pos.x,  p2.pos.x,  basis);
    out.pos.y  = hermiteScalarFast(p0.pos.y,  p1.pos.y,  p2.pos.y,  basis);
    out.rotX   = hermiteAngleFast (p0.rotX,   p1.rotX,   p2.rotX,   basis);
    out.rotY   = hermiteAngleFast (p0.rotY,   p1.rotY,   p2.rotY,   basis);
    out.scaleX = hermiteScalarFast(p0.scaleX, p1.scaleX, p2.scaleX, basis);
    out.scaleY = hermiteScalarFast(p0.scaleY, p1.scaleY, p2.scaleY, basis);
    return out;
}

bool jumpedNonX(Transform const& from, Transform const& to, double span) {
    float const window = static_cast<float>(span > 0.0 ? span : kPhysicsStep);
    return std::abs(to.pos.y - from.pos.y)                  > kSnapSpeed * window
        || std::abs(fastWrapAngleDelta(from.rotX, to.rotX)) > kSnapSpin * window
        || std::abs(fastWrapAngleDelta(from.rotY, to.rotY)) > kSnapSpin * window
        || std::abs(to.scaleX - from.scaleX)                > kSnapZoom * window
        || std::abs(to.scaleY - from.scaleY)                > kSnapZoom * window;
}

bool jumped(Transform const& from, Transform const& to, double span) {
    float const window = static_cast<float>(span > 0.0 ? span : kPhysicsStep);
    return std::abs(to.pos.x - from.pos.x) > kSnapSpeed * window
        || jumpedNonX(from, to, span);
}

bool moved(float a, float b) {
    return std::abs(a - b) > kEpsilon;
}

} // namespace

double latencyLag(int latency) {
    switch (static_cast<Latency>(latency)) {
        case Latency::Smooth:   return 1.0;
        case Latency::Balanced: return 0.5;
        case Latency::Instant:  return 0.0;
    }
    return 1.0;
}

FrameInterpolator& FrameInterpolator::get() {
    // Heap-leaked so WeakRef/Ref members never run in atexit after GD/WeakRefPool teardown.
    static auto* instance = new FrameInterpolator();
    return *instance;
}

std::filesystem::path FrameInterpolator::configPath() const {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "frame_interp.json";
}

void FrameInterpolator::init() {
    if (m_loaded) return;
    loadConfig();
    m_loaded = true;
    paimon::engineopt::EngineOptimizer::get().syncConfig(m_config.engine, m_config.enabled);
    log::info("[PaimonInterp] Config lista (activo={}, latencia={}, genMode={}, mult=x{}, engineOpt={})",
              m_config.enabled, m_config.latency, m_config.genMode, m_config.multiplier,
              m_config.engine.isEffectivelyActive(m_config.enabled));
}

void FrameInterpolator::loadConfig() {
    auto path = configPath();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return;

    auto rawRes = geode::utils::file::readString(paimon::paths::toSdkPath(path));
    if (!rawRes) {
        log::warn("[PaimonInterp] No se pudo leer la config: {}", rawRes.unwrapErr());
        return;
    }

    auto res = matjson::parse(rawRes.unwrap());
    if (res.isErr()) {
        log::warn("[PaimonInterp] JSON de config invalido: {}", res.unwrapErr());
        return;
    }
    auto j = res.unwrap();

    auto getBool = [&](char const* k, bool d)  { return j[k].asBool().unwrapOr(d); };
    auto getInt  = [&](char const* k, int d)   { return j[k].asInt().unwrapOr(d); };
    auto getFlt  = [&](char const* k, float d) {
        return static_cast<float>(j[k].asDouble().unwrapOr(static_cast<double>(d)));
    };

    FrameInterpConfig& c = m_config;
    c.enabled        = getBool("enabled", c.enabled);
    c.camera         = getBool("camera", c.camera);
    c.scenery        = getBool("scenery", c.scenery);
    c.players        = getBool("players", c.players);
    c.movingObjects  = getBool("movingObjects", c.movingObjects);

    c.latency        = getInt("latency", c.latency);
    c.strength       = getFlt("strength", c.strength);
    c.objectLimit    = getInt("objectLimit", c.objectLimit);
    c.curve          = getInt("curve", c.curve);

    c.genMode        = getInt("genMode", c.genMode);
    c.multiplier     = getInt("multiplier", c.multiplier);
    c.targetFps      = getInt("targetFps", c.targetFps);
    c.quality        = getInt("quality", c.quality);
    c.unlockFpsCap   = getBool("unlockFpsCap", c.unlockFpsCap);
    c.hudProtection  = getBool("hudProtection", c.hudProtection);
    c.sharpness      = getFlt("sharpness", c.sharpness);
    c.showFpsOverlay = getBool("showFpsOverlay", c.showFpsOverlay);

    c.inGameplay     = getBool("inGameplay", c.inGameplay);
    c.inEditor       = getBool("inEditor", c.inEditor);
    c.inMenus        = getBool("inMenus", c.inMenus);

    if (j.contains("engineOptimizer") && j["engineOptimizer"].isObject()) {
        auto ej = j["engineOptimizer"];
        auto eBool = [&](char const* k, bool d) { return ej[k].asBool().unwrapOr(d); };
        auto eInt  = [&](char const* k, int d)  { return ej[k].asInt().unwrapOr(d); };
        c.engine.enabled              = eBool("enabled", c.engine.enabled);
        c.engine.linkWithFrameInterp  = eBool("linkWithFrameInterp", c.engine.linkWithFrameInterp);
        c.engine.profile              = eInt("profile", c.engine.profile);
        c.engine.multithreading       = eBool("multithreading", c.engine.multithreading);
        c.engine.workerThreads        = eInt("workerThreads", c.engine.workerThreads);
        c.engine.sharedCpuGpuLoad     = eBool("sharedCpuGpuLoad", c.engine.sharedCpuGpuLoad);
        c.engine.gpuEngineAccel       = eBool("gpuEngineAccel", c.engine.gpuEngineAccel);
        c.engine.atlasDeltaStreaming  = eBool("atlasDeltaStreaming", c.engine.atlasDeltaStreaming);
        c.engine.triggerEngineAccel   = eBool("triggerEngineAccel", c.engine.triggerEngineAccel);
        c.engine.parallelCullingBatch = eBool("parallelCullingBatch", c.engine.parallelCullingBatch);
        c.engine.pauseModBackgroundIO = eBool("pauseModBackgroundIO", c.engine.pauseModBackgroundIO);
    }

    sanitize();
}

void FrameInterpolator::saveConfig() {
    sanitize();

    FrameInterpConfig const& c = m_config;
    matjson::Value j;
    j["enabled"]        = c.enabled;
    j["camera"]         = c.camera;
    j["scenery"]        = c.scenery;
    j["players"]        = c.players;
    j["movingObjects"]  = c.movingObjects;

    j["latency"]        = c.latency;
    j["strength"]       = c.strength;
    j["objectLimit"]    = c.objectLimit;
    j["curve"]          = c.curve;

    j["genMode"]        = c.genMode;
    j["multiplier"]     = c.multiplier;
    j["targetFps"]      = c.targetFps;
    j["quality"]        = c.quality;
    j["unlockFpsCap"]   = c.unlockFpsCap;
    j["hudProtection"]  = c.hudProtection;
    j["sharpness"]      = c.sharpness;
    j["showFpsOverlay"] = c.showFpsOverlay;

    j["inGameplay"]     = c.inGameplay;
    j["inEditor"]       = c.inEditor;
    j["inMenus"]        = c.inMenus;

    matjson::Value ej;
    ej["enabled"]              = c.engine.enabled;
    ej["linkWithFrameInterp"]  = c.engine.linkWithFrameInterp;
    ej["profile"]              = c.engine.profile;
    ej["multithreading"]       = c.engine.multithreading;
    ej["workerThreads"]        = c.engine.workerThreads;
    ej["sharedCpuGpuLoad"]     = c.engine.sharedCpuGpuLoad;
    ej["gpuEngineAccel"]       = c.engine.gpuEngineAccel;
    ej["atlasDeltaStreaming"]  = c.engine.atlasDeltaStreaming;
    ej["triggerEngineAccel"]   = c.engine.triggerEngineAccel;
    ej["parallelCullingBatch"] = c.engine.parallelCullingBatch;
    ej["pauseModBackgroundIO"] = c.engine.pauseModBackgroundIO;
    j["engineOptimizer"]       = ej;

    auto path = configPath();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        log::error("[PaimonInterp] No se pudo escribir la config en {}",
                   paimon::paths::toUtf8(path));
        return;
    }
    auto txt = j.dump();
    out.write(txt.data(), static_cast<std::streamsize>(txt.size()));
}

void FrameInterpolator::resetToDefaults() {
    bool const wasEnabled = m_config.enabled;
    m_config = FrameInterpConfig{};
    m_config.enabled = wasEnabled;
    saveConfig();
    reset();
    paimon::engineopt::EngineOptimizer::get().syncConfig(m_config.engine, m_config.enabled);
    FrameGenRenderer::get().onConfigChanged();
}

void FrameInterpolator::sanitize() {
    FrameInterpConfig& c = m_config;
    c.latency     = std::clamp(c.latency, 0, 2);
    c.strength    = std::clamp(c.strength, 0.f, 1.f);
    c.objectLimit = std::clamp(c.objectLimit, 0, 2000);
    c.curve       = std::clamp(c.curve, 0, 1);

    c.genMode     = std::clamp(c.genMode, 0, 2);
    c.multiplier  = std::clamp(c.multiplier, kMinMultiplier, kMaxMultiplier);
    c.targetFps   = std::clamp(c.targetFps, 30, 1200);
    c.quality     = std::clamp(c.quality, 0, 2);
    c.sharpness   = std::clamp(c.sharpness, 0.f, 1.f);
    c.engine.sanitize();
}

bool FrameInterpolator::isEnabled() const {
    return m_config.enabled;
}

void FrameInterpolator::setEnabled(bool enabled) {
    if (m_config.enabled == enabled) return;
    m_config.enabled = enabled;
    if (!enabled) reset();
    paimon::engineopt::EngineOptimizer::get().syncConfig(m_config.engine, m_config.enabled);
    saveConfig();
    FrameGenRenderer::get().onConfigChanged();
}

void FrameInterpolator::reset() {
    m_layer = nullptr;
    m_tracked.clear();
    m_objects.clear();
    m_parallelObjs.clear();
    m_interpBatch.clear();
    if (m_visitDepth == 0) {
        m_pending.clear();
    }
    m_stepPending = false;
    m_stepped = 0.0;
    m_leftover = 0.0;
    m_prevSpan = 0.0;
    m_span = 0.0;
    m_active = false;
    m_alpha = 1.f;
    m_stepsPerFrame = 0.f;
    m_trackedCount = 0;
}

void FrameInterpolator::onStepped(double stepped, double leftover) {
    if (!m_config.enabled || paimon::isRuntimeShuttingDown()) return;
    m_stepped = stepped;
    m_leftover = leftover;
    m_stepPending = true;
}

bool FrameInterpolator::shouldRun(GJBaseGameLayer* layer) const {
    if (!layer || !layer->isRunning() || !m_config.enabled || paimon::isRuntimeShuttingDown()) return false;
    auto* director = CCDirector::get();
    auto* scene = director ? director->getRunningScene() : nullptr;
    if (!scene || typeinfo_cast<CCTransitionScene*>(scene) != nullptr) {
        return false;
    }
    if (m_config.strength <= 0.001f) return false;
    if (!m_config.camera && !m_config.scenery && !m_config.players && !m_config.movingObjects) {
        return false;
    }

    auto* play = paimon::getLivePlayLayer();
    if (play && static_cast<GJBaseGameLayer*>(play) == layer) return m_config.inGameplay;
    return m_config.inEditor;
}

void FrameInterpolator::syncTracks(GJBaseGameLayer* layer) {
    m_wanted.clear();
    auto add = [this](CCNode* node, bool tiledScenery) {
        if (node) m_wanted.push_back({node, tiledScenery});
    };

    if (m_config.camera) add(layer->m_objectLayer, false);
    if (m_config.scenery) {
        add(layer->m_background, true);
        for (auto* ground : {layer->m_groundLayer, layer->m_groundLayer2}) {
            if (!ground) continue;
            add(ground, true);
            add(ground->m_ground1Sprite, true);
            add(ground->m_ground2Sprite, true);
        }
        if (auto* mg = layer->m_middleground) {
            add(mg, true);
            add(mg->m_ground1Sprite, true);
            add(mg->m_ground2Sprite, true);
        }
    }
    if (m_config.players) {
        add(layer->m_player1, false);
        add(layer->m_player2, false);
    }

    if (m_wanted.size() == m_tracked.size()) {
        size_t i = 0;
        while (i < m_wanted.size()
               && m_tracked[i].raw == m_wanted[i].first
               && m_tracked[i].node.get() == m_wanted[i].first) {
            i++;
        }
        if (i == m_wanted.size()) return;
    }

    m_tracked.clear();
    m_tracked.reserve(m_wanted.size());
    for (auto const& [node, tiled] : m_wanted) {
        Slot slot;
        slot.node = node;
        slot.raw = node;
        slot.isTiledScenery = tiled;
        m_tracked.push_back(slot);
    }
}

void FrameInterpolator::syncObjects(GJBaseGameLayer* layer, bool advanced) {
    auto* moving = layer->m_objectsToMove;
    if (!moving || !moving->data || !moving->data->arr || moving->data->num <= 0) return;

    auto* const* arr = moving->data->arr;
    auto const total = static_cast<unsigned int>(moving->data->num);
    int const limit = m_config.objectLimit;
    int seen = 0;

    auto& eng = paimon::engineopt::EngineOptimizer::get();
    bool const useParallel = eng.isParallelInterpActive()
        && eng.workPool().isActive()
        && total >= static_cast<unsigned int>(std::max(64, eng.balancer().parallelThreshold()));

    if (useParallel) {
        size_t const maxN = std::min(static_cast<size_t>(total), static_cast<size_t>(std::max(0, limit)));
        m_parallelObjs.resize(maxN);
        m_interpBatch.resize(maxN);
        size_t batchIdx = 0;

        for (unsigned int i = 0; i < total && seen < limit; ++i) {
            auto* object = typeinfo_cast<GameObject*>(arr[i]);
            if (!object || !object->getParent() || typeinfo_cast<EndPortalObject*>(object) != nullptr) continue;
            seen++;

            auto& slot = m_objects.findOrInsert(reinterpret_cast<uintptr_t>(object));
            if (advanced && slot.hasCur) {
                if (slot.hasPrev) {
                    slot.prev2 = slot.prev;
                    slot.hasPrev2 = true;
                }
                slot.prev = slot.cur;
                slot.hasPrev = true;
            }
            slot.cur = readTransform(object);
            slot.hasCur = true;
            slot.stamp = m_frame;
            if (!slot.hasPrev) continue;

            m_parallelObjs[batchIdx] = object;
            m_interpBatch.prev2PosX[batchIdx]   = slot.prev2.pos.x;
            m_interpBatch.prev2PosY[batchIdx]   = slot.prev2.pos.y;
            m_interpBatch.prev2RotX[batchIdx]   = slot.prev2.rotX;
            m_interpBatch.prev2RotY[batchIdx]   = slot.prev2.rotY;
            m_interpBatch.prev2ScaleX[batchIdx] = slot.prev2.scaleX;
            m_interpBatch.prev2ScaleY[batchIdx] = slot.prev2.scaleY;

            m_interpBatch.prevPosX[batchIdx]   = slot.prev.pos.x;
            m_interpBatch.prevPosY[batchIdx]   = slot.prev.pos.y;
            m_interpBatch.prevRotX[batchIdx]   = slot.prev.rotX;
            m_interpBatch.prevRotY[batchIdx]   = slot.prev.rotY;
            m_interpBatch.prevScaleX[batchIdx] = slot.prev.scaleX;
            m_interpBatch.prevScaleY[batchIdx] = slot.prev.scaleY;

            m_interpBatch.curPosX[batchIdx]   = slot.cur.pos.x;
            m_interpBatch.curPosY[batchIdx]   = slot.cur.pos.y;
            m_interpBatch.curRotX[batchIdx]   = slot.cur.rotX;
            m_interpBatch.curRotY[batchIdx]   = slot.cur.rotY;
            m_interpBatch.curScaleX[batchIdx] = slot.cur.scaleX;
            m_interpBatch.curScaleY[batchIdx] = slot.cur.scaleY;

            m_interpBatch.hasPrev2[batchIdx] = slot.hasPrev2 ? 1 : 0;
            ++batchIdx;
        }

        m_interpBatch.resize(batchIdx);
        size_t const batchN = batchIdx;
        if (batchN > 0) {
            bool const allowCubic = static_cast<InterpCurve>(m_config.curve) == InterpCurve::Cubic;
            size_t const threshold = static_cast<size_t>(std::max(64, eng.balancer().parallelThreshold()));
            auto const t0 = std::chrono::steady_clock::now();
            paimon::engineopt::evaluateInterpBatchParallel(
                eng.workPool(), m_interpBatch, m_alpha, m_prevSpan, m_span, allowCubic, threshold);
            auto const t1 = std::chrono::steady_clock::now();

            float const ms = std::chrono::duration<float, std::milli>(t1 - t0).count();
            eng.balancer().reportWorkerMs(ms);
            eng.balancer().addParallelObjects(static_cast<uint32_t>(batchN));
            if (batchN >= threshold) {
                eng.balancer().addParallelJobsRun(1);
            }

            // Apply only modified objects back on the main thread (Cocos-safe).
            for (size_t i = 0; i < batchN; ++i) {
                uint8_t const mask = m_interpBatch.outMask[i];
                if (mask == 0) continue;
                GameObject* object = m_parallelObjs[i];
                Transform auth;
                auth.pos    = CCPoint{m_interpBatch.curPosX[i], m_interpBatch.curPosY[i]};
                auth.rotX   = m_interpBatch.curRotX[i];
                auth.rotY   = m_interpBatch.curRotY[i];
                auth.scaleX = m_interpBatch.curScaleX[i];
                auth.scaleY = m_interpBatch.curScaleY[i];

                Transform target;
                target.pos    = CCPoint{m_interpBatch.outPosX[i], m_interpBatch.outPosY[i]};
                target.rotX   = m_interpBatch.outRotX[i];
                target.rotY   = m_interpBatch.outRotY[i];
                target.scaleX = m_interpBatch.outScaleX[i];
                target.scaleY = m_interpBatch.outScaleY[i];

                m_pending.push_back({Ref<CCNode>(object), auth, mask});
                writeTransform(object, target, mask);
                m_trackedCount++;
            }
        }
    } else {
        HermiteBasis const basis = makeHermiteBasis(m_prevSpan, m_span, m_alpha);
        for (unsigned int i = 0; i < total && seen < limit; ++i) {
            auto* object = typeinfo_cast<GameObject*>(arr[i]);
            if (!object || !object->getParent() || typeinfo_cast<EndPortalObject*>(object) != nullptr) continue;
            seen++;

            auto& slot = m_objects.findOrInsert(reinterpret_cast<uintptr_t>(object));
            if (advanced && slot.hasCur) {
                if (slot.hasPrev) {
                    slot.prev2 = slot.prev;
                    slot.hasPrev2 = true;
                }
                slot.prev = slot.cur;
                slot.hasPrev = true;
            }
            slot.cur = readTransform(object);
            slot.hasCur = true;
            slot.stamp = m_frame;
            if (slot.hasPrev) {
                applyNode(object, slot.hasPrev2 ? &slot.prev2 : nullptr, slot.prev, slot.cur, basis, false, 0.f);
            }
        }
    }

    // Sweep stale entries periodically so long sessions don't grow the flat table.
    if (m_frame % 600 == 0) {
        m_objects.sweepStale(m_frame, 600);
    }
}

void FrameInterpolator::applyNode(CCNode* node,
                                  Transform const* prev2,
                                  Transform const& prev,
                                  Transform const& authoritative,
                                  HermiteBasis const& basis,
                                  bool isTiledScenery,
                                  float lastVelX) {
    if (!node) return;

    Transform effPrev = prev;
    bool allowCubic = (prev2 != nullptr) && (static_cast<InterpCurve>(m_config.curve) == InterpCurve::Cubic);

    if (jumped(prev, authoritative, m_span)) {
        // Seamless tile-wrap recovery for background/ground/middleground layers.
        double const span = m_span > 0.0 ? m_span : kPhysicsStep;
        if (isTiledScenery && !jumpedNonX(prev, authoritative, m_span) && std::abs(lastVelX) > kEpsilon) {
            effPrev = authoritative;
            effPrev.pos.x = authoritative.pos.x - static_cast<float>(lastVelX * span);
            allowCubic = false;
        } else {
            return;
        }
    }

    // Disable cubic if prev2 -> prev had a teleport/jump.
    if (allowCubic && jumped(*prev2, effPrev, m_prevSpan > 0.0 ? m_prevSpan : m_span)) {
        allowCubic = false;
    }

    Transform const target = allowCubic
        ? mixCubic(*prev2, effPrev, authoritative, basis)
        : mixLinear(effPrev, authoritative, m_alpha);

    uint8_t mask = 0;
    if (moved(target.pos.x, authoritative.pos.x) || moved(target.pos.y, authoritative.pos.y)) {
        mask |= kPos;
    }
    if (moved(fastWrapAngleDelta(authoritative.rotX, target.rotX), 0.f)
        || moved(fastWrapAngleDelta(authoritative.rotY, target.rotY), 0.f)) {
        mask |= kRot;
    }
    if (moved(target.scaleX, authoritative.scaleX) || moved(target.scaleY, authoritative.scaleY)) {
        mask |= kScale;
    }
    if (mask == 0) return;

    m_pending.push_back({Ref<CCNode>(node), authoritative, mask});
    writeTransform(node, target, mask);
    m_trackedCount++;
}

void FrameInterpolator::beginVisit(GJBaseGameLayer* layer) {
    if (++m_visitDepth > 1) return;

    m_active = false;
    m_trackedCount = 0;
    m_pending.clear();

    if (!shouldRun(layer)) {
        if (m_layer.get()) reset();
        return;
    }

    auto* currentLayer = m_layer.get();
    if (!currentLayer || currentLayer != layer) {
        reset();
        m_layer = layer;
    }

    // no update means no new step: paused, loading or stopped scheduler
    // draws the true state and touches nothing.
    if (!m_stepPending) return;
    m_stepPending = false;
    m_frame++;

    bool const advanced = m_stepped > 0.0;
    if (advanced) {
        m_prevSpan = m_span > 0.0 ? m_span : m_stepped;
        m_span = m_stepped;
    }
    m_stepsPerFrame = m_stepsPerFrame * 0.85f + static_cast<float>(m_stepped / kPhysicsStep) * 0.15f;

    // draws t_b + leftover minus lag, as a fraction of the snapshot span.
    // leaving [0, 1] is fine: the prev-cur line is the velocity.
    double const span = m_span > 0.0 ? m_span : kPhysicsStep;
    double const raw = 1.0 + (m_leftover - kPhysicsStep * latencyLag(m_config.latency)) / span;
    double const eased = 1.0 + (std::clamp(raw, -0.5, 1.5) - 1.0)
                             * static_cast<double>(m_config.strength);
    m_alpha = static_cast<float>(eased);

    syncTracks(layer);
    HermiteBasis const basis = makeHermiteBasis(m_prevSpan, m_span, m_alpha);
    for (auto& slot : m_tracked) {
        auto* node = slot.node.get();
        if (!node) continue;
        if (advanced && slot.hasCur) {
            if (slot.hasPrev) {
                slot.prev2 = slot.prev;
                slot.hasPrev2 = true;
            }
            slot.prev = slot.cur;
            slot.hasPrev = true;
        }
        slot.cur = readTransform(node);
        slot.hasCur = true;

        if (advanced && slot.hasPrev && slot.isTiledScenery && m_span > 1e-6) {
            float const dx = slot.cur.pos.x - slot.prev.pos.x;
            float const window = static_cast<float>(m_span);
            if (std::abs(dx) <= kSnapSpeed * window) {
                slot.lastVelX = dx / window;
            }
        }

        if (slot.hasPrev) {
            applyNode(node,
                      slot.hasPrev2 ? &slot.prev2 : nullptr,
                      slot.prev,
                      slot.cur,
                      basis,
                      slot.isTiledScenery,
                      slot.lastVelX);
        }
    }

    if (m_config.movingObjects) syncObjects(layer, advanced);

    m_active = !m_pending.empty();
}

void FrameInterpolator::endVisit() {
    if (m_visitDepth <= 0) return;
    if (--m_visitDepth > 0) return;
    for (auto it = m_pending.rbegin(); it != m_pending.rend(); ++it) {
        if (it->node && it->node->getParent()) writeTransform(it->node.data(), it->state, it->mask);
    }
    m_pending.clear();
}

} // namespace paimon::frameinterp
