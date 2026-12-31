#include "TriggerEngineCore.hpp"
#include "EngineWorkPool.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace paimon::engineopt {

namespace {

constexpr float kSnapSpeed = 4000.f;
constexpr float kSnapSpin  = 2000.f;
constexpr float kSnapZoom  = 4.f;
constexpr float kEpsilon   = 0.0005f;

struct SnapThresholds {
    float pos  = 0.f;
    float spin = 0.f;
    float zoom = 0.f;
};

SnapThresholds makeSnapThresholds(double span) {
    float const window = static_cast<float>(span > 0.0 ? span : kPhysicsStep);
    return SnapThresholds{
        kSnapSpeed * window,
        kSnapSpin * window,
        kSnapZoom * window,
    };
}

bool jumpedTransformFast(float x0, float y0, float rx0, float ry0, float sx0, float sy0,
                         float x1, float y1, float rx1, float ry1, float sx1, float sy1,
                         SnapThresholds const& snap) {
    return std::abs(x1 - x0)                    > snap.pos
        || std::abs(y1 - y0)                    > snap.pos
        || std::abs(fastWrapAngleDelta(rx0, rx1)) > snap.spin
        || std::abs(fastWrapAngleDelta(ry0, ry1)) > snap.spin
        || std::abs(sx1 - sx0)                  > snap.zoom
        || std::abs(sy1 - sy0)                  > snap.zoom;
}

inline bool movedScalar(float a, float b) {
    return std::abs(a - b) > kEpsilon;
}

} // namespace

HermiteBasis makeHermiteBasis(double spanPrev, double spanCur, float t) {
    HermiteBasis b;
    b.h0    = static_cast<float>(spanPrev > 1e-6 ? spanPrev : kPhysicsStep);
    b.h1    = static_cast<float>(spanCur > 1e-6 ? spanCur : kPhysicsStep);
    b.invH0 = 1.f / b.h0;
    b.invH1 = 1.f / b.h1;
    b.w0    = 2.f * b.h1 + b.h0;
    b.w1    = b.h1 + 2.f * b.h0;
    b.wSum  = b.w0 + b.w1;
    b.isExtrapolating = (t < 0.f || t > 1.f);
    b.clampedT = std::clamp(t, -0.5f, 1.5f);
    b.t2     = t * t;
    b.t3     = b.t2 * t;
    b.h00    =  2.f * b.t3 - 3.f * b.t2 + 1.f;
    b.h10_h1 = (b.t3 - 2.f * b.t2 + t) * b.h1;
    b.h01    = -2.f * b.t3 + 3.f * b.t2;
    b.h11_h1 = (b.t3 -       b.t2) * b.h1;
    return b;
}

float hermiteScalarFast(float p0, float p1, float p2, HermiteBasis const& b) {
    float const d1 = p2 - p1;
    if (b.isExtrapolating) {
        return p1 + d1 * b.clampedT;
    }

    float const d0 = p1 - p0;
    float const v0 = d0 * b.invH0;
    float const v1 = d1 * b.invH1;

    float m1 = 0.f;
    if (v0 * v1 > 0.f) {
        m1 = b.wSum / (b.w0 / v0 + b.w1 / v1);
        float const maxSlope = 3.f * std::min(std::abs(v0), std::abs(v1));
        m1 = std::clamp(m1, -maxSlope, maxSlope);
    }

    return b.h00 * p1 + b.h10_h1 * m1 + b.h01 * p2 + b.h11_h1 * v1;
}

float hermiteAngleFast(float a0, float a1, float a2, HermiteBasis const& b) {
    float const d0 = fastWrapAngleDelta(a0, a1);
    float const d1 = fastWrapAngleDelta(a1, a2);
    return hermiteScalarFast(a1 - d0, a1, a1 + d1, b);
}

// --- SubtickCoalescer ---

void SubtickCoalescer::reset() {
    m_inTick     = false;
    m_isLastTick = true;
    m_accumDt.fill(0.f);
}

void SubtickCoalescer::beginTick(float, bool isLastTick) {
    m_inTick     = true;
    m_isLastTick = isLastTick;
}

void SubtickCoalescer::endTick() {
    if (m_isLastTick) {
        m_inTick     = false;
        m_isLastTick = true;
    }
}

void SubtickCoalescer::endFrame() {
    m_inTick     = false;
    m_isLastTick = true;
}

bool SubtickCoalescer::shouldRunVisual(int) const {
    return !m_inTick || m_isLastTick;
}

bool SubtickCoalescer::consumeVisualDt(int channel, float dt, float& outDt) {
    if (channel < 0 || channel >= kChannelCount) {
        outDt = dt;
        return true;
    }
    float const safeDt = std::isfinite(dt) && dt >= 0.f ? dt : 0.f;
    m_accumDt[static_cast<size_t>(channel)] += safeDt;

    if (!m_inTick || m_isLastTick) {
        outDt = m_accumDt[static_cast<size_t>(channel)];
        m_accumDt[static_cast<size_t>(channel)] = 0.f;
        return true;
    }
    outDt = 0.f;
    return false;
}

// --- ParallelInterpBatch ---

void ParallelInterpBatch::clear() {
    prev2PosX.clear(); prev2PosY.clear(); prev2RotX.clear(); prev2RotY.clear(); prev2ScaleX.clear(); prev2ScaleY.clear();
    prevPosX.clear();  prevPosY.clear();  prevRotX.clear();  prevRotY.clear();  prevScaleX.clear();  prevScaleY.clear();
    curPosX.clear();   curPosY.clear();   curRotX.clear();   curRotY.clear();   curScaleX.clear();   curScaleY.clear();
    hasPrev2.clear();
    outPosX.clear();   outPosY.clear();   outRotX.clear();   outRotY.clear();   outScaleX.clear();   outScaleY.clear();
    outMask.clear();
}

void ParallelInterpBatch::reserve(size_t n) {
    prev2PosX.reserve(n); prev2PosY.reserve(n); prev2RotX.reserve(n); prev2RotY.reserve(n); prev2ScaleX.reserve(n); prev2ScaleY.reserve(n);
    prevPosX.reserve(n);  prevPosY.reserve(n);  prevRotX.reserve(n);  prevRotY.reserve(n);  prevScaleX.reserve(n);  prevScaleY.reserve(n);
    curPosX.reserve(n);   curPosY.reserve(n);   curRotX.reserve(n);   curRotY.reserve(n);   curScaleX.reserve(n);   curScaleY.reserve(n);
    hasPrev2.reserve(n);
    outPosX.reserve(n);   outPosY.reserve(n);   outRotX.reserve(n);   outRotY.reserve(n);   outScaleX.reserve(n);   outScaleY.reserve(n);
    outMask.reserve(n);
}

void ParallelInterpBatch::resize(size_t n) {
    prev2PosX.resize(n); prev2PosY.resize(n); prev2RotX.resize(n); prev2RotY.resize(n); prev2ScaleX.resize(n); prev2ScaleY.resize(n);
    prevPosX.resize(n);  prevPosY.resize(n);  prevRotX.resize(n);  prevRotY.resize(n);  prevScaleX.resize(n);  prevScaleY.resize(n);
    curPosX.resize(n);   curPosY.resize(n);   curRotX.resize(n);   curRotY.resize(n);   curScaleX.resize(n);   curScaleY.resize(n);
    hasPrev2.resize(n);
    outPosX.resize(n);   outPosY.resize(n);   outRotX.resize(n);   outRotY.resize(n);   outScaleX.resize(n);   outScaleY.resize(n);
    outMask.resize(n);
}

size_t evaluateInterpBatchParallel(EngineWorkPool& pool,
                                   ParallelInterpBatch& batch,
                                   float alpha,
                                   double prevSpan,
                                   double span,
                                   bool allowCubic,
                                   size_t parallelThreshold) {
    size_t const n = batch.size();
    if (n == 0) return 0;

    double const prevWin = prevSpan > 0.0 ? prevSpan : span;
    HermiteBasis const basis = makeHermiteBasis(prevSpan, span, alpha);
    SnapThresholds const curSnap = makeSnapThresholds(span);
    SnapThresholds const prevSnap = makeSnapThresholds(prevWin);

    constexpr size_t kMaxWorkerSlots = 16;
    std::array<size_t, kMaxWorkerSlots> modifiedPerWorker{};

    auto kernel = [&](size_t begin, size_t end, size_t workerIdx) {
        size_t localMod = 0;
        for (size_t i = begin; i < end; ++i) {
            float const px  = batch.prevPosX[i],   py  = batch.prevPosY[i];
            float const prx = batch.prevRotX[i],   pry = batch.prevRotY[i];
            float const psx = batch.prevScaleX[i], psy = batch.prevScaleY[i];

            float const cx  = batch.curPosX[i],    cy  = batch.curPosY[i];
            float const crx = batch.curRotX[i],    cry = batch.curRotY[i];
            float const csx = batch.curScaleX[i],  csy = batch.curScaleY[i];

            bool cubic = allowCubic && (batch.hasPrev2[i] != 0);

            // Early motionless fast-skip (common for idle objects inside m_objectsToMove).
            bool const curUnchanged = (px == cx && py == cy && prx == crx && pry == cry && psx == csx && psy == csy);
            if (curUnchanged) {
                if (!cubic
                    || (batch.prev2PosX[i] == px && batch.prev2PosY[i] == py
                        && batch.prev2RotX[i] == prx && batch.prev2RotY[i] == pry
                        && batch.prev2ScaleX[i] == psx && batch.prev2ScaleY[i] == psy)) {
                    batch.outMask[i] = 0;
                    continue;
                }
            }

            if (jumpedTransformFast(px, py, prx, pry, psx, psy,
                                    cx, cy, crx, cry, csx, csy, curSnap)) {
                batch.outMask[i] = 0;
                continue;
            }

            if (cubic) {
                cubic = !jumpedTransformFast(batch.prev2PosX[i], batch.prev2PosY[i],
                                             batch.prev2RotX[i], batch.prev2RotY[i],
                                             batch.prev2ScaleX[i], batch.prev2ScaleY[i],
                                             px, py, prx, pry, psx, psy, prevSnap);
            }

            float tx, ty, trx, try_, tsx, tsy;
            if (cubic) {
                tx   = (px == cx && batch.prev2PosX[i] == px)
                    ? cx : hermiteScalarFast(batch.prev2PosX[i], px, cx, basis);
                ty   = (py == cy && batch.prev2PosY[i] == py)
                    ? cy : hermiteScalarFast(batch.prev2PosY[i], py, cy, basis);
                trx  = (prx == crx && batch.prev2RotX[i] == prx)
                    ? crx : hermiteAngleFast(batch.prev2RotX[i], prx, crx, basis);
                try_ = (pry == cry && batch.prev2RotY[i] == pry)
                    ? cry : hermiteAngleFast(batch.prev2RotY[i], pry, cry, basis);
                tsx  = (psx == csx && batch.prev2ScaleX[i] == psx)
                    ? csx : hermiteScalarFast(batch.prev2ScaleX[i], psx, csx, basis);
                tsy  = (psy == csy && batch.prev2ScaleY[i] == psy)
                    ? csy : hermiteScalarFast(batch.prev2ScaleY[i], psy, csy, basis);
            } else {
                tx   = (px == cx)   ? cx  : px  + (cx  - px)  * alpha;
                ty   = (py == cy)   ? cy  : py  + (cy  - py)  * alpha;
                trx  = (prx == crx) ? crx : prx + fastWrapAngleDelta(prx, crx) * alpha;
                try_ = (pry == cry) ? cry : pry + fastWrapAngleDelta(pry, cry) * alpha;
                tsx  = (psx == csx) ? csx : psx + (csx - psx) * alpha;
                tsy  = (psy == csy) ? csy : psy + (csy - psy) * alpha;
            }

            uint8_t mask = 0;
            if (movedScalar(tx, cx) || movedScalar(ty, cy)) {
                mask |= kInterpMaskPos;
            }
            if (movedScalar(fastWrapAngleDelta(crx, trx), 0.f)
                || movedScalar(fastWrapAngleDelta(cry, try_), 0.f)) {
                mask |= kInterpMaskRot;
            }
            if (movedScalar(tsx, csx) || movedScalar(tsy, csy)) {
                mask |= kInterpMaskScale;
            }

            batch.outPosX[i]   = tx;
            batch.outPosY[i]   = ty;
            batch.outRotX[i]   = trx;
            batch.outRotY[i]   = try_;
            batch.outScaleX[i] = tsx;
            batch.outScaleY[i] = tsy;
            batch.outMask[i]   = mask;
            if (mask != 0) ++localMod;
        }
        if (workerIdx < kMaxWorkerSlots) {
            modifiedPerWorker[workerIdx] += localMod;
        }
    };

    if (n >= parallelThreshold && pool.isActive()) {
        pool.parallelFor(n, std::max<size_t>(32, parallelThreshold / 2), kernel);
    } else {
        kernel(0, n, 0);
    }

    size_t total = 0;
    for (size_t c : modifiedPerWorker) total += c;
    return total;
}

} // namespace paimon::engineopt
