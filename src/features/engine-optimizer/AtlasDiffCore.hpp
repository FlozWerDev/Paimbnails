#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace paimon::engineopt {

class EngineWorkPool;

inline constexpr size_t kAtlasChunkQuads = 32;
inline constexpr size_t kMaxAtlasDirtySpans = 4;

struct DirtySpan {
    size_t startQuad = 0;
    size_t quadCount = 0;
};

enum class AtlasUploadStrategy : uint8_t {
    Skip         = 0,
    PartialSpans = 1,
    OrphanFull   = 2,
};

struct AtlasDiffPlan {
    AtlasUploadStrategy strategy = AtlasUploadStrategy::OrphanFull;
    std::array<DirtySpan, kMaxAtlasDirtySpans> spans{};
    size_t spanCount  = 0;
    size_t dirtyQuads = 0;
    size_t totalQuads = 0;
};

// Compares currentBytes against shadowBytes in kAtlasChunkQuads chunks,
// coalesces dirty ranges (bridging single clean chunk gaps), updates
// shadowBytes in place for dirty regions only, and selects the optimal
// VBO upload strategy (Skip / PartialSpans / OrphanFull).
//
// Pure C++23: zero Cocos2d-x, Geode, OpenGL, or throwing calls.
AtlasDiffPlan planAndSyncAtlasDiff(EngineWorkPool* pool,
                                   uint8_t const* currentBytes,
                                   uint8_t* shadowBytes,
                                   std::vector<uint8_t>& scratchChunkDirty,
                                   size_t totalQuads,
                                   size_t quadStride,
                                   size_t validShadowQuads,
                                   size_t parallelThresholdQuads);

} // namespace paimon::engineopt
