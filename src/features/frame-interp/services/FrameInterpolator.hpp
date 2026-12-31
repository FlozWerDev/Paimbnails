#pragma once

// interpolates between steps to remove micro-stutter. restores all on draw.

#include "FrameInterpConfig.hpp"
#include "../../engine-optimizer/TriggerEngineCore.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include <Geode/Geode.hpp>

#include <cstdint>
#include <filesystem>
#include <vector>

class GJBaseGameLayer;
class GameObject;

namespace paimon::frameinterp {

struct Transform {
    cocos2d::CCPoint pos{0.f, 0.f};
    float rotX   = 0.f;
    float rotY   = 0.f;
    float scaleX = 1.f;
    float scaleY = 1.f;
};

class FrameInterpolator {
public:
    static FrameInterpolator& get();

    FrameInterpConfig& config() { return m_config; }
    FrameInterpConfig const& config() const { return m_config; }

    void init();
    void loadConfig();
    void saveConfig();
    void resetToDefaults();

    bool isEnabled() const;
    void setEnabled(bool enabled);

    // stores the leftover without simulating; nothing arrives while paused.
    void onStepped(double stepped, double leftover);

    void beginVisit(GJBaseGameLayer* layer);
    void endVisit();

    void reset();

    bool isActive() const { return m_active; }
    float lastAlpha() const { return m_alpha; }
    float stepsPerFrame() const { return m_stepsPerFrame; }
    int trackedCount() const { return m_trackedCount; }

private:
    FrameInterpolator() = default;
    FrameInterpolator(FrameInterpolator const&) = delete;
    FrameInterpolator& operator=(FrameInterpolator const&) = delete;

    struct Slot {
        paimon::SafeNodeHandle<cocos2d::CCNode> node;
        cocos2d::CCNode* raw = nullptr;
        Transform prev2;
        Transform prev;
        Transform cur;
        bool hasPrev2 = false;
        bool hasPrev = false;
        bool hasCur = false;
        bool isTiledScenery = false;
        float lastVelX = 0.f;
    };

    // No SafeNodeHandle here: GameObject* keys are only dereferenced while
    // iterating layer->m_objectsToMove->data->arr and purged on reset/layer switch.
    struct ObjectSlot {
        Transform prev2;
        Transform prev;
        Transform cur;
        bool hasPrev2 = false;
        bool hasPrev = false;
        bool hasCur = false;
        uint32_t stamp = 0;
    };

    struct Pending {
        geode::Ref<cocos2d::CCNode> node;
        Transform state;
        uint8_t mask;
    };

    std::filesystem::path configPath() const;
    void sanitize();

    bool shouldRun(GJBaseGameLayer* layer) const;
    void syncTracks(GJBaseGameLayer* layer);
    void syncObjects(GJBaseGameLayer* layer, bool advanced);
    void applyNode(cocos2d::CCNode* node,
                   Transform const* prev2,
                   Transform const& prev,
                   Transform const& authoritative,
                   paimon::engineopt::HermiteBasis const& basis,
                   bool isTiledScenery,
                   float lastVelX);

    FrameInterpConfig m_config;
    bool m_loaded = false;

    // identity check for the current level; SafeNodeHandle guards against pointer reuse after free without WeakRefPool retention.
    paimon::SafeNodeHandle<cocos2d::CCNode> m_layer;
    std::vector<Slot> m_tracked;
    std::vector<std::pair<cocos2d::CCNode*, bool>> m_wanted;
    paimon::engineopt::FlatPtrIndex<ObjectSlot> m_objects;
    std::vector<Pending> m_pending;
    std::vector<GameObject*> m_parallelObjs;
    paimon::engineopt::ParallelInterpBatch m_interpBatch;

    int m_visitDepth = 0;
    bool m_stepPending = false;
    double m_stepped = 0.0;
    double m_leftover = 0.0;
    double m_prevSpan = 0.0;
    double m_span = 0.0;
    uint32_t m_frame = 0;

    bool m_active = false;
    float m_alpha = 1.f;
    float m_stepsPerFrame = 0.f;
    int m_trackedCount = 0;
};

} // namespace paimon::frameinterp
