#include "AtlasDiffCore.hpp"
#include "EngineWorkPool.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace paimon::engineopt {

AtlasDiffPlan planAndSyncAtlasDiff(EngineWorkPool* pool,
                                   uint8_t const* currentBytes,
                                   uint8_t* shadowBytes,
                                   std::vector<uint8_t>& scratchChunkDirty,
                                   size_t totalQuads,
                                   size_t quadStride,
                                   size_t validShadowQuads,
                                   size_t parallelThresholdQuads) {
    AtlasDiffPlan plan;
    plan.totalQuads = totalQuads;

    if (totalQuads == 0 || quadStride == 0 || !currentBytes || !shadowBytes) {
        plan.strategy = AtlasUploadStrategy::Skip;
        return plan;
    }

    size_t const numChunks = (totalQuads + kAtlasChunkQuads - 1) / kAtlasChunkQuads;
    scratchChunkDirty.resize(numChunks);

    auto compareRange = [&](size_t chunkBegin, size_t chunkEnd, size_t) {
        for (size_t c = chunkBegin; c < chunkEnd; ++c) {
            size_t const start = c * kAtlasChunkQuads;
            size_t const end   = std::min(start + kAtlasChunkQuads, totalQuads);
            if (end > validShadowQuads) {
                scratchChunkDirty[c] = 1;
                continue;
            }
            size_t const byteOffset = start * quadStride;
            size_t const byteLen    = (end - start) * quadStride;
            scratchChunkDirty[c] =
                (std::memcmp(currentBytes + byteOffset, shadowBytes + byteOffset, byteLen) != 0)
                    ? uint8_t{1}
                    : uint8_t{0};
        }
    };

    bool const useParallel = pool != nullptr
        && pool->isActive()
        && totalQuads >= parallelThresholdQuads
        && numChunks >= 8;

    if (useParallel) {
        pool->parallelFor(numChunks, 4, compareRange);
    } else {
        compareRange(0, numChunks, 0);
    }

    // Coalesce adjacent dirty chunks; bridge a single clean chunk gap to avoid
    // issuing fragmented glBufferSubData calls for barely separated updates.
    bool inSpan = false;
    size_t spanStartQuad = 0;
    size_t spanEndQuad   = 0;

    for (size_t c = 0; c < numChunks; ++c) {
        size_t const start = c * kAtlasChunkQuads;
        size_t const end   = std::min(start + kAtlasChunkQuads, totalQuads);
        if (scratchChunkDirty[c] != 0) {
            if (!inSpan) {
                inSpan = true;
                spanStartQuad = start;
            }
            spanEndQuad = end;
        } else if (inSpan) {
            bool const singleGap = (c + 1 < numChunks) && (scratchChunkDirty[c + 1] != 0);
            if (singleGap) {
                spanEndQuad = end;
            } else {
                size_t const quadCount = spanEndQuad - spanStartQuad;
                plan.dirtyQuads += quadCount;
                if (plan.spanCount < kMaxAtlasDirtySpans) {
                    plan.spans[plan.spanCount] = DirtySpan{spanStartQuad, quadCount};
                }
                ++plan.spanCount;
                inSpan = false;
            }
        }
    }

    if (inSpan) {
        size_t const quadCount = spanEndQuad - spanStartQuad;
        plan.dirtyQuads += quadCount;
        if (plan.spanCount < kMaxAtlasDirtySpans) {
            plan.spans[plan.spanCount] = DirtySpan{spanStartQuad, quadCount};
        }
        ++plan.spanCount;
    }

    if (plan.spanCount == 0) {
        plan.strategy = AtlasUploadStrategy::Skip;
        return plan;
    }

    bool const underPartialRatio = (totalQuads <= (std::numeric_limits<size_t>::max() / 100u))
        ? (plan.dirtyQuads * 100u <= totalQuads * 35u)
        : (static_cast<double>(plan.dirtyQuads) <= static_cast<double>(totalQuads) * 0.35);

    if (plan.spanCount <= kMaxAtlasDirtySpans && underPartialRatio) {
        for (size_t i = 0; i < plan.spanCount; ++i) {
            auto const& sp = plan.spans[i];
            size_t const byteOffset = sp.startQuad * quadStride;
            size_t const byteLen    = sp.quadCount * quadStride;
            std::memcpy(shadowBytes + byteOffset, currentBytes + byteOffset, byteLen);
        }
        plan.strategy = AtlasUploadStrategy::PartialSpans;
        return plan;
    }

    auto copyRange = [&](size_t chunkBegin, size_t chunkEnd, size_t) {
        size_t const start = chunkBegin * kAtlasChunkQuads;
        size_t const end   = std::min(chunkEnd * kAtlasChunkQuads, totalQuads);
        if (start >= end) return;
        size_t const byteOffset = start * quadStride;
        size_t const byteLen    = (end - start) * quadStride;
        std::memcpy(shadowBytes + byteOffset, currentBytes + byteOffset, byteLen);
    };

    if (useParallel) {
        pool->parallelFor(numChunks, 4, copyRange);
    } else {
        copyRange(0, numChunks, 0);
    }
    plan.strategy = AtlasUploadStrategy::OrphanFull;
    return plan;
}

} // namespace paimon::engineopt
