#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace paimon::engineopt {

class EngineWorkPool;

inline constexpr uint8_t kInterpMaskPos   = 1;
inline constexpr uint8_t kInterpMaskRot   = 2;
inline constexpr uint8_t kInterpMaskScale = 4;

inline constexpr double kPhysicsStep = 1.0 / 240.0;

inline float fastWrapAngleDelta(float from, float to) {
    float d = to - from;
    if (d > -180.f && d <= 180.f) return d;
    d = std::fmod(d, 360.f);
    if (d > 180.f) d -= 360.f;
    else if (d <= -180.f) d += 360.f;
    return d;
}

// Precomputed per-frame Fritsch-Carlson cubic Hermite basis coefficients.
// Evaluated once per rendered frame instead of 6x per moving object.
struct HermiteBasis {
    float h0              = static_cast<float>(kPhysicsStep);
    float h1              = static_cast<float>(kPhysicsStep);
    float invH0           = 240.f;
    float invH1           = 240.f;
    float w0              = 0.f;
    float w1              = 0.f;
    float wSum            = 0.f;
    float t2              = 0.f;
    float t3              = 0.f;
    float h00             = 1.f;
    float h10_h1          = 0.f;
    float h01             = 0.f;
    float h11_h1          = 0.f;
    float clampedT        = 1.f;
    bool  isExtrapolating = false;
};

HermiteBasis makeHermiteBasis(double spanPrev, double spanCur, float t);
float hermiteScalarFast(float p0, float p1, float p2, HermiteBasis const& b);
float hermiteAngleFast(float a0, float a1, float a2, HermiteBasis const& b);

// Open-addressed flat pointer-to-slot index with zero per-entry heap nodes.
// SlotT must expose a `uint32_t stamp` field for compaction sweeps.
// Pure C++23: safe for hot gameplay loops without std::unordered_map node churn.
template <typename SlotT>
class FlatPtrIndex {
public:
    static constexpr uintptr_t kEmptyKey = 0;

    FlatPtrIndex() = default;

    size_t size() const { return m_slots.size(); }
    bool empty() const { return m_slots.empty(); }

    void clear() {
        m_slots.clear();
        m_slotKeys.clear();
        std::fill(m_tableKeys.begin(), m_tableKeys.end(), kEmptyKey);
        std::fill(m_tableIdx.begin(), m_tableIdx.end(), uint32_t{0});
    }

    void reserve(size_t n) {
        if (n == 0) return;
        m_slots.reserve(n);
        m_slotKeys.reserve(n);
        size_t cap = m_tableKeys.empty() ? 64 : m_tableKeys.size();
        while ((n + 1) * 10 >= cap * 7) cap <<= 1;
        if (cap > m_tableKeys.size()) rehash(cap);
    }

    SlotT* find(uintptr_t key) {
        if (key == kEmptyKey || m_tableKeys.empty()) return nullptr;
        size_t const mask = m_tableKeys.size() - 1;
        size_t slot = hashKey(key) & mask;
        while (true) {
            uintptr_t const k = m_tableKeys[slot];
            if (k == key) return &m_slots[m_tableIdx[slot]];
            if (k == kEmptyKey) return nullptr;
            slot = (slot + 1) & mask;
        }
    }

    SlotT& findOrInsert(uintptr_t key) {
        if (m_tableKeys.empty()) {
            rehash(64);
        } else if ((m_slots.size() + 1) * 10 >= m_tableKeys.size() * 7) {
            rehash(m_tableKeys.size() << 1);
        }

        size_t const mask = m_tableKeys.size() - 1;
        size_t slot = hashKey(key) & mask;
        while (true) {
            uintptr_t const k = m_tableKeys[slot];
            if (k == key) return m_slots[m_tableIdx[slot]];
            if (k == kEmptyKey) {
                uint32_t const idx = static_cast<uint32_t>(m_slots.size());
                m_slots.emplace_back();
                m_slotKeys.push_back(key);
                m_tableKeys[slot] = key;
                m_tableIdx[slot]  = idx;
                return m_slots.back();
            }
            slot = (slot + 1) & mask;
        }
    }

    // Compacts entries older than maxAge frames and rebuilds the hash index.
    void sweepStale(uint32_t currentFrame, uint32_t maxAge) {
        if (m_slots.empty()) return;
        size_t write = 0;
        size_t const n = m_slots.size();
        for (size_t read = 0; read < n; ++read) {
            if (currentFrame - m_slots[read].stamp <= maxAge) {
                if (write != read) {
                    m_slots[write]    = std::move(m_slots[read]);
                    m_slotKeys[write] = m_slotKeys[read];
                }
                ++write;
            }
        }
        if (write == n) return;
        m_slots.resize(write);
        m_slotKeys.resize(write);
        rebuildTable();
    }

private:
    static size_t hashKey(uintptr_t key) {
        uint64_t h = static_cast<uint64_t>(key >> 4) * 11400714819323198485ull;
        h ^= (h >> 32);
        return static_cast<size_t>(h);
    }

    void rehash(size_t newCap) {
        m_tableKeys.assign(newCap, kEmptyKey);
        m_tableIdx.assign(newCap, uint32_t{0});
        size_t const mask = newCap - 1;
        for (size_t i = 0; i < m_slotKeys.size(); ++i) {
            uintptr_t const key = m_slotKeys[i];
            size_t slot = hashKey(key) & mask;
            while (m_tableKeys[slot] != kEmptyKey) {
                slot = (slot + 1) & mask;
            }
            m_tableKeys[slot] = key;
            m_tableIdx[slot]  = static_cast<uint32_t>(i);
        }
    }

    void rebuildTable() {
        std::fill(m_tableKeys.begin(), m_tableKeys.end(), kEmptyKey);
        std::fill(m_tableIdx.begin(), m_tableIdx.end(), uint32_t{0});
        if (m_tableKeys.empty()) return;
        size_t const mask = m_tableKeys.size() - 1;
        for (size_t i = 0; i < m_slotKeys.size(); ++i) {
            uintptr_t const key = m_slotKeys[i];
            size_t slot = hashKey(key) & mask;
            while (m_tableKeys[slot] != kEmptyKey) {
                slot = (slot + 1) & mask;
            }
            m_tableKeys[slot] = key;
            m_tableIdx[slot]  = static_cast<uint32_t>(i);
        }
    }

    std::vector<SlotT>     m_slots;
    std::vector<uintptr_t> m_slotKeys;
    std::vector<uintptr_t> m_tableKeys;
    std::vector<uint32_t>  m_tableIdx;
};

// Accumulates exact dt across intermediate physics substeps inside one rendered
// frame so visual-only triggers run once per frame with identical total dt.
// Physics/collision/move/rotate/spawn triggers MUST NEVER be coalesced here.
class SubtickCoalescer {
public:
    SubtickCoalescer() = default;

    void reset();
    void beginTick(float dt, bool isLastTick);
    void endTick();
    void endFrame();

    bool isLastTick() const { return m_isLastTick; }
    bool shouldRunVisual(int channel) const;

    // Adds dt to channel accumulator. Returns true and outputs full accumulated dt
    // when on the last tick of the rendered frame; false on intermediate ticks.
    bool consumeVisualDt(int channel, float dt, float& outDt);

    static constexpr int kChannelAreaVisual    = 0;
    static constexpr int kChannelGradients     = 1;
    static constexpr int kChannelShaders       = 2;
    static constexpr int kChannelParticles     = 3;
    static constexpr int kChannelAreaFade      = 4;
    static constexpr int kChannelAreaTint      = 5;
    static constexpr int kChannelLevelColors   = 6;
    static constexpr int kChannelGroundShadows = 7;
    static constexpr int kChannelSpecialLabels = 8;
    static constexpr int kChannelTimerLabels   = 9;
    static constexpr int kChannelProximityVol  = 10;
    static constexpr int kChannelCount         = 11;

private:
    bool  m_inTick     = false;
    bool  m_isLastTick = true;
    std::array<float, kChannelCount> m_accumDt{};
};

// Pure-POD Structure-of-Arrays batch for parallel sub-tick interpolation of
// moving objects (Fritsch-Carlson cubic Hermite + linear + jump detection).
// Zero Cocos2d-x / OpenGL references: safe to execute on EngineWorkPool workers.
struct ParallelInterpBatch {
    std::vector<float>   prev2PosX, prev2PosY, prev2RotX, prev2RotY, prev2ScaleX, prev2ScaleY;
    std::vector<float>   prevPosX,  prevPosY,  prevRotX,  prevRotY,  prevScaleX,  prevScaleY;
    std::vector<float>   curPosX,   curPosY,   curRotX,   curRotY,   curScaleX,   curScaleY;
    std::vector<uint8_t> hasPrev2;

    std::vector<float>   outPosX, outPosY, outRotX, outRotY, outScaleX, outScaleY;
    std::vector<uint8_t> outMask;

    void clear();
    void reserve(size_t n);
    void resize(size_t n);
    size_t size() const { return curPosX.size(); }
};

// Evaluates [0, batch.size()) transforms in parallel via pool when size >= parallelThreshold.
// Returns count of entries with outMask != 0.
size_t evaluateInterpBatchParallel(EngineWorkPool& pool,
                                   ParallelInterpBatch& batch,
                                   float alpha,
                                   double prevSpan,
                                   double span,
                                   bool allowCubic,
                                   size_t parallelThreshold);

} // namespace paimon::engineopt
