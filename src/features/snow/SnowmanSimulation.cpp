#include "SnowmanSimulation.hpp"

#include <algorithm>
#include <cmath>

namespace paimon::snow {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.f * kPi;
constexpr float kGravity = -680.f;

inline float clamp01(float v) {
    return std::clamp(v, 0.f, 1.f);
}

inline float smoothstep01(float t) {
    t = clamp01(t);
    return t * t * (3.f - 2.f * t);
}

inline Color4B withAlpha(Color4B c, float alpha01) {
    uint8_t const a = static_cast<uint8_t>(std::clamp(std::lround(clamp01(alpha01) * 255.f), 0l, 255l));
    return {c.r, c.g, c.b, a};
}

inline Vec2 rotatePoint(Vec2 p, float c, float s) {
    return {p.x * c - p.y * s, p.x * s + p.y * c};
}

inline void emitSolidTriangle(
    std::vector<Vertex>& out,
    Vec2 p0,
    Vec2 p1,
    Vec2 p2,
    Color4B col,
    float solidU,
    float solidV
) {
    if (col.a == 0) return;
    out.push_back({p0.x, p0.y, col, solidU, solidV});
    out.push_back({p1.x, p1.y, col, solidU, solidV});
    out.push_back({p2.x, p2.y, col, solidU, solidV});
}

inline void emitSolidQuad(
    std::vector<Vertex>& out,
    Vec2 center,
    Vec2 localMin,
    Vec2 localMax,
    float rot,
    Color4B col,
    float solidU,
    float solidV
) {
    if (col.a == 0) return;
    float const c = std::cos(rot);
    float const s = std::sin(rot);
    Vec2 const a = rotatePoint({localMin.x, localMin.y}, c, s);
    Vec2 const b = rotatePoint({localMax.x, localMin.y}, c, s);
    Vec2 const d = rotatePoint({localMax.x, localMax.y}, c, s);
    Vec2 const e = rotatePoint({localMin.x, localMax.y}, c, s);
    Vec2 const p0{center.x + a.x, center.y + a.y};
    Vec2 const p1{center.x + b.x, center.y + b.y};
    Vec2 const p2{center.x + d.x, center.y + d.y};
    Vec2 const p3{center.x + e.x, center.y + e.y};
    emitSolidTriangle(out, p0, p1, p2, col, solidU, solidV);
    emitSolidTriangle(out, p0, p2, p3, col, solidU, solidV);
}

inline void emitShadedCircle(
    std::vector<Vertex>& out,
    Vec2 center,
    float radius,
    Color4B topCol,
    Color4B botCol,
    float solidU,
    float solidV,
    int segments = 16
) {
    if (radius <= 0.1f || (topCol.a == 0 && botCol.a == 0)) return;
    Color4B const midCol{
        static_cast<uint8_t>((static_cast<int>(topCol.r) + botCol.r) / 2),
        static_cast<uint8_t>((static_cast<int>(topCol.g) + botCol.g) / 2),
        static_cast<uint8_t>((static_cast<int>(topCol.b) + botCol.b) / 2),
        static_cast<uint8_t>((static_cast<int>(topCol.a) + botCol.a) / 2),
    };
    float const step = kTwoPi / static_cast<float>(segments);
    for (int i = 0; i < segments; ++i) {
        float const a0 = step * static_cast<float>(i);
        float const a1 = step * static_cast<float>(i + 1);
        float const y0 = std::sin(a0);
        float const y1 = std::sin(a1);
        float const t0 = clamp01((y0 + 1.f) * 0.5f);
        float const t1 = clamp01((y1 + 1.f) * 0.5f);
        auto lerpCol = [&](float t) -> Color4B {
            return {
                static_cast<uint8_t>(botCol.r + (topCol.r - botCol.r) * t),
                static_cast<uint8_t>(botCol.g + (topCol.g - botCol.g) * t),
                static_cast<uint8_t>(botCol.b + (topCol.b - botCol.b) * t),
                static_cast<uint8_t>(botCol.a + (topCol.a - botCol.a) * t),
            };
        };
        Vec2 const p0{center.x + std::cos(a0) * radius, center.y + y0 * radius};
        Vec2 const p1{center.x + std::cos(a1) * radius, center.y + y1 * radius};
        out.push_back({center.x, center.y, midCol, solidU, solidV});
        out.push_back({p0.x, p0.y, lerpCol(t0), solidU, solidV});
        out.push_back({p1.x, p1.y, lerpCol(t1), solidU, solidV});
    }
}

inline void emitRotatedAtlasQuad(
    std::vector<Vertex>& out,
    float cx,
    float cy,
    float rx,
    float ry,
    float rot,
    AtlasUV const& uv,
    Color4B col
) {
    if (col.a == 0 || rx <= 0.1f || ry <= 0.1f) return;
    float const c = std::cos(rot);
    float const s = std::sin(rot);
    Vec2 const d0 = rotatePoint({-rx, -ry}, c, s);
    Vec2 const d1 = rotatePoint({rx, -ry}, c, s);
    Vec2 const p0{cx + d0.x, cy + d0.y};
    Vec2 const p1{cx + d1.x, cy + d1.y};
    Vec2 const p2{cx - d0.x, cy - d0.y};
    Vec2 const p3{cx - d1.x, cy - d1.y};
    out.push_back({p0.x, p0.y, col, uv.u0, uv.v1});
    out.push_back({p1.x, p1.y, col, uv.u1, uv.v1});
    out.push_back({p2.x, p2.y, col, uv.u1, uv.v0});
    out.push_back({p0.x, p0.y, col, uv.u0, uv.v1});
    out.push_back({p2.x, p2.y, col, uv.u1, uv.v0});
    out.push_back({p3.x, p3.y, col, uv.u0, uv.v0});
}

} // namespace

SnowmanSimulation::SnowmanSimulation() {
    m_puffs.reserve(kMaxPuffs);
}

void SnowmanSimulation::seed(uint32_t s) {
    m_rngState = s ? s : 0xA341316Cu;
}

uint32_t SnowmanSimulation::nextU32() {
    uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x ? x : 0x6D2B79F5u;
    return m_rngState;
}

float SnowmanSimulation::rand01() {
    return static_cast<float>(nextU32() & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

float SnowmanSimulation::randRange(float lo, float hi) {
    return lo + (hi - lo) * rand01();
}

void SnowmanSimulation::reset() {
    m_state = SnowmanState::None;
    m_puffs.clear();
    m_spawnAnim = 0.f;
    m_idleTime = 0.f;
    m_wobble = 0.f;
    m_wobbleVel = 0.f;
    m_shatterTimer = 0.f;
    m_fadeAlpha = 1.f;
    m_naturalSpawn = false;
    m_viewportWidth = 0.f;
}

void SnowmanSimulation::setupIntactPieces(float x, float groundY) {
    m_x = x;
    m_groundY = groundY;
    m_spawnAnim = 0.f;
    m_idleTime = 0.f;
    m_wobble = 0.f;
    m_wobbleVel = 0.f;
    m_shatterTimer = 0.f;
    m_fadeAlpha = 1.f;
    m_puffs.clear();

    auto initPiece = [&](size_t idx, PieceKind kind, float px, float py, float radius,
                         float mass, float restitution, float drag, float friction) {
        auto& p = m_pieces[idx];
        p = SnowmanPiece{};
        p.kind = kind;
        p.x = px;
        p.y = py;
        p.radius = radius;
        p.mass = mass;
        p.restitution = restitution;
        p.drag = drag;
        p.friction = friction;
    };

    initPiece(0, PieceKind::BaseBall, x, groundY + 12.f, 12.5f, 3.2f, 0.28f, 0.55f, 0.78f);
    initPiece(1, PieceKind::MidBall, x, groundY + 29.f, 9.2f, 2.0f, 0.36f, 0.70f, 0.74f);
    initPiece(2, PieceKind::HeadBall, x, groundY + 42.f, 6.8f, 1.3f, 0.42f, 0.85f, 0.70f);
    initPiece(3, PieceKind::TopHat, x, groundY + 51.5f, 5.2f, 0.45f, 0.22f, 2.20f, 0.55f);
    initPiece(4, PieceKind::CarrotNose, x + 5.5f, groundY + 42.5f, 2.2f, 0.25f, 0.34f, 1.25f, 0.62f);
    initPiece(5, PieceKind::LeftArm, x - 11.5f, groundY + 31.f, 2.6f, 0.35f, 0.30f, 1.60f, 0.60f);
    initPiece(6, PieceKind::RightArm, x + 11.5f, groundY + 31.f, 2.6f, 0.35f, 0.30f, 1.60f, 0.60f);
    initPiece(7, PieceKind::ScarfTail, x - 4.5f, groundY + 34.f, 2.4f, 0.22f, 0.14f, 3.10f, 0.48f);
}

bool SnowmanSimulation::tryRollSpawn(float viewportWidth, float groundY, float forcedSpawnXRatio) {
    if (m_state != SnowmanState::None) return false;
    if (viewportWidth < 80.f) return false;
    if ((nextU32() % static_cast<uint32_t>(kSpawnChanceDenom)) != 0u) {
        return false;
    }
    float spawnX = 0.f;
    if (std::isfinite(forcedSpawnXRatio) && forcedSpawnXRatio >= 0.30f && forcedSpawnXRatio <= 0.78f) {
        spawnX = viewportWidth * forcedSpawnXRatio;
    } else {
        float const minX = viewportWidth * 0.30f;
        float const maxX = viewportWidth * 0.78f;
        spawnX = minX + (maxX - minX) * rand01();
    }
    setupIntactPieces(spawnX, groundY);
    m_state = SnowmanState::Intact;
    m_naturalSpawn = true;
    m_viewportWidth = viewportWidth;
    return true;
}

void SnowmanSimulation::forceSpawn(float x, float groundY) {
    setupIntactPieces(x, groundY);
    m_state = SnowmanState::Intact;
    m_naturalSpawn = false;
    m_viewportWidth = 0.f;
}

bool SnowmanSimulation::consumeShatterEvent(SnowmanShatterEvent& out) {
    if (!m_hasShatterEvent) return false;
    out = m_lastShatterEvent;
    m_hasShatterEvent = false;
    return true;
}

void SnowmanSimulation::spawnPuff(Vec2 pos, Vec2 vel, float size, float life, uint8_t glyph) {
    if (m_puffs.size() >= kMaxPuffs) {
        m_puffs.erase(m_puffs.begin());
    }
    SnowmanPuff p;
    p.x = pos.x;
    p.y = pos.y;
    p.vx = vel.x;
    p.vy = vel.y;
    p.size = size;
    p.life = life;
    p.maxLife = std::max(0.15f, life);
    p.rot = randRange(0.f, kTwoPi);
    p.rotSpeed = randRange(-4.0f, 4.0f);
    p.glyph = glyph;
    m_puffs.push_back(p);
}

void SnowmanSimulation::shatter(Vec2 cubePos, Vec2 cubeVel) {
    if (m_state != SnowmanState::Intact) return;
    m_state = SnowmanState::Disassembling;
    m_shatterTimer = 0.f;
    m_fadeAlpha = 1.f;

    float const cubeVx = std::fabs(cubeVel.x) > 15.f
        ? std::clamp(cubeVel.x, -420.f, 420.f)
        : 260.f;
    float const dirSign = (cubeVx >= 0.f) ? 1.f : -1.f;
    bool const stomp = (cubePos.y > m_groundY + 26.f) && (cubeVel.y < -40.f);

    for (auto& p : m_pieces) {
        p.grounded = false;
        p.bounceCount = 0;

        switch (p.kind) {
            case PieceKind::BaseBall:
                p.vx = cubeVx * (stomp ? 0.25f : 0.52f) + randRange(-25.f, 35.f);
                p.vy = stomp ? randRange(40.f, 70.f) : randRange(65.f, 105.f);
                p.angVel = -p.vx / p.radius;
                break;
            case PieceKind::MidBall:
                p.vx = cubeVx * (stomp ? 0.35f : 0.66f) + randRange(-45.f, 55.f);
                p.vy = stomp ? randRange(110.f, 155.f) : randRange(135.f, 185.f);
                p.angVel = dirSign * randRange(-11.f, -6.f);
                break;
            case PieceKind::HeadBall:
                p.vx = cubeVx * 0.42f + randRange(-65.f, 75.f);
                p.vy = randRange(190.f, 245.f);
                p.angVel = dirSign * randRange(-16.f, -9.f);
                break;
            case PieceKind::TopHat:
                p.vx = cubeVx * 0.22f + randRange(-55.f, 65.f);
                p.vy = randRange(235.f, 290.f);
                p.angVel = dirSign * randRange(8.f, 13.f);
                break;
            case PieceKind::CarrotNose:
                p.vx = cubeVx * 0.85f + randRange(30.f, 95.f) * dirSign;
                p.vy = randRange(145.f, 205.f);
                p.angVel = randRange(15.f, 23.f) * dirSign;
                break;
            case PieceKind::LeftArm:
                p.vx = -randRange(75.f, 135.f) + cubeVx * 0.25f;
                p.vy = randRange(145.f, 205.f);
                p.angVel = randRange(10.f, 18.f);
                break;
            case PieceKind::RightArm:
                p.vx = randRange(75.f, 135.f) + cubeVx * 0.42f;
                p.vy = randRange(145.f, 205.f);
                p.angVel = -randRange(10.f, 18.f);
                break;
            case PieceKind::ScarfTail:
                p.vx = cubeVx * 0.18f + randRange(-50.f, 50.f);
                p.vy = randRange(125.f, 175.f);
                p.angVel = randRange(-6.f, 6.f);
                break;
        }
    }

    // Dramatic snow explosion burst
    for (int i = 0; i < 42; ++i) {
        float const ang = randRange(0.08f * kPi, 0.92f * kPi);
        float const spd = randRange(65.f, 235.f);
        Vec2 const pos{
            m_x + randRange(-12.f, 12.f),
            m_groundY + randRange(8.f, 44.f)
        };
        Vec2 const vel{
            std::cos(ang) * spd + cubeVx * randRange(0.15f, 0.45f),
            std::sin(ang) * spd
        };
        uint8_t const glyph = (i % 5 == 0) ? 2 : ((i % 2 == 0) ? 0 : 1);
        spawnPuff(pos, vel, randRange(3.6f, 8.8f), randRange(0.45f, 1.05f), glyph);
    }

    m_lastShatterEvent = SnowmanShatterEvent{
        .naturalSpawn = m_naturalSpawn,
        .viewportWidth = m_viewportWidth,
        .groundY = m_groundY,
        .spawnX = m_x,
        .intactSeconds = m_idleTime,
        .cubePos = cubePos,
        .cubeVel = cubeVel,
        .pieceCount = static_cast<int>(m_pieces.size()),
        .puffCount = static_cast<int>(m_puffs.size()),
    };
    m_hasShatterEvent = true;
    m_naturalSpawn = false;
}

void SnowmanSimulation::step(
    float dt,
    float groundY,
    bool hasCube,
    Vec2 cubePos,
    Vec2 cubeVel,
    bool cubeDestroying
) {
    if (!std::isfinite(dt) || dt <= 0.f) return;
    dt = std::clamp(dt, 0.f, 0.05f);
    m_groundY = groundY;

    if (m_state == SnowmanState::None) return;

    if (m_state == SnowmanState::Intact) {
        m_spawnAnim = std::min(1.f, m_spawnAnim + dt / 0.38f);
        m_idleTime += dt;

        // Damped spring wobble (e.g. if cube flies just overhead)
        float const springForce = -42.f * m_wobble - 6.5f * m_wobbleVel;
        m_wobbleVel += springForce * dt;
        m_wobble += m_wobbleVel * dt;

        // Keep stacked vertical positions anchored to current groundY
        m_pieces[0].y = groundY + 12.f;
        m_pieces[1].y = groundY + 29.f;
        m_pieces[2].y = groundY + 42.f;
        m_pieces[3].y = groundY + 51.5f;
        m_pieces[4].y = groundY + 42.5f;
        m_pieces[5].y = groundY + 31.f;
        m_pieces[6].y = groundY + 31.f;
        m_pieces[7].y = groundY + 34.f;

        if (hasCube && !cubeDestroying) {
            bool const hitX = (cubePos.x + 14.f >= m_x - 16.f) && (cubePos.x - 14.f <= m_x + 16.f);
            bool const hitY = (cubePos.y - 14.f <= groundY + 42.f) && (cubePos.y + 14.f >= groundY);
            if (hitX && hitY) {
                shatter(cubePos, cubeVel);
                return;
            }
            if (cubePos.y > groundY + 48.f && cubePos.y < groundY + 92.f &&
                std::fabs(cubePos.x - m_x) < 28.f) {
                float const push = (cubeVel.x >= 0.f ? 1.f : -1.f) * 1.8f;
                m_wobbleVel += push * dt * 22.f;
            }
        }
        return;
    }

    // Disassembling physics
    m_shatterTimer += dt;
    if (m_shatterTimer > 3.2f) {
        m_fadeAlpha = std::max(0.f, 1.f - (m_shatterTimer - 3.2f) / 1.4f);
        if (m_fadeAlpha <= 0.001f) {
            reset();
            return;
        }
    }

    for (auto& p : m_pieces) {
        float const gravScale = (p.kind == PieceKind::TopHat) ? 0.72f
                              : (p.kind == PieceKind::ScarfTail ? 0.58f : 1.0f);
        p.vy += kGravity * gravScale * dt;

        // Air drag
        float const airDrag = std::max(0.f, 1.f - p.drag * dt);
        p.vx *= airDrag;
        if (p.kind == PieceKind::ScarfTail && !p.grounded) {
            p.vx += std::sin(m_shatterTimer * 7.5f) * 45.f * dt;
        }

        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.rot += p.angVel * dt;

        float const floorY = groundY + p.radius;
        if (p.y <= floorY) {
            p.y = floorY;
            if (p.vy < -28.f) {
                p.vy = -p.vy * p.restitution;
                p.vx *= p.friction;
                if (p.kind == PieceKind::BaseBall || p.kind == PieceKind::MidBall || p.kind == PieceKind::HeadBall) {
                    p.angVel = -p.vx / std::max(4.f, p.radius);
                } else {
                    p.angVel *= 0.65f;
                }
                if (p.bounceCount < 2) {
                    int const dustCount = (p.kind <= PieceKind::HeadBall) ? 4 : 2;
                    for (int d = 0; d < dustCount; ++d) {
                        spawnPuff(
                            {p.x + randRange(-5.f, 5.f), groundY + 2.f},
                            {p.vx * 0.3f + randRange(-55.f, 55.f), randRange(25.f, 75.f)},
                            randRange(3.f, 6.f), randRange(0.28f, 0.52f), 0);
                    }
                }
                ++p.bounceCount;
            } else {
                p.vy = 0.f;
                p.grounded = true;
                float const rollDamp = std::max(0.f, 1.f - dt * 3.8f);
                p.vx *= rollDamp;
                if (p.kind == PieceKind::BaseBall || p.kind == PieceKind::MidBall || p.kind == PieceKind::HeadBall) {
                    p.angVel = -p.vx / std::max(4.f, p.radius);
                } else {
                    p.angVel *= std::max(0.f, 1.f - dt * 8.0f);
                }
            }
        }
    }

    for (auto it = m_puffs.begin(); it != m_puffs.end();) {
        it->life -= dt;
        if (it->life <= 0.f) {
            it = m_puffs.erase(it);
            continue;
        }
        it->vx *= std::max(0.f, 1.f - dt * 2.2f);
        it->vy -= 260.f * dt;
        it->x += it->vx * dt;
        it->y += it->vy * dt;
        if (it->y < groundY + 1.f) {
            it->y = groundY + 1.f;
            it->vy = 0.f;
            it->vx *= 0.6f;
        }
        it->rot += it->rotSpeed * dt;
        ++it;
    }
}

void SnowmanSimulation::buildVertices(
    std::vector<Vertex>& outVertices,
    AtlasLayout const& atlas,
    SnowConfig const& cfg
) const {
    outVertices.clear();
    if (m_state == SnowmanState::None) return;

    float const solidU = atlas.capStrip.uMid;
    float const solidV = (atlas.capStrip.vSolidTop + atlas.capStrip.vSolidBot) * 0.5f;

    float alpha = m_fadeAlpha;
    float popScale = 1.f;
    if (m_state == SnowmanState::Intact) {
        float const t = clamp01(m_spawnAnim);
        // Gentle overshoot pop-in
        popScale = (t < 1.f) ? (1.f - std::pow(1.f - t, 3.f) * std::cos(t * kPi * 1.5f)) : 1.f;
        alpha = smoothstep01(t * 2.f);
    }
    if (alpha <= 0.01f) return;

    Color4B const snowTop = (cfg.theme == static_cast<int>(SnowTheme::AuroraFrost))
        ? withAlpha({248, 254, 255, 255}, alpha)
        : withAlpha({255, 255, 255, 255}, alpha);
    Color4B const snowBot = (cfg.theme == static_cast<int>(SnowTheme::PureWhite))
        ? withAlpha({216, 232, 248, 255}, alpha)
        : withAlpha({188, 224, 252, 255}, alpha);
    Color4B const outlineCol = withAlpha({32, 52, 82, 255}, alpha * 0.62f);
    Color4B const coalCol = withAlpha({28, 32, 42, 255}, alpha);
    Color4B const hatCol = withAlpha({34, 36, 46, 255}, alpha);
    Color4B const hatRibbon = withAlpha({215, 48, 62, 255}, alpha);
    Color4B const scarfCol = withAlpha({222, 46, 62, 255}, alpha);
    Color4B const scarfShade = withAlpha({168, 28, 44, 255}, alpha);
    Color4B const carrotCol = withAlpha({248, 134, 32, 255}, alpha);
    Color4B const twigCol = withAlpha({108, 68, 38, 255}, alpha);
    Color4B const shadowCol = withAlpha({16, 28, 52, 255}, alpha * 0.36f);

    // Soft ground contact shadow
    if (m_state == SnowmanState::Intact) {
        emitRotatedAtlasQuad(outVertices, m_x, m_groundY + 1.f, 16.f * popScale, 4.5f * popScale,
                             0.f, atlas.bokeh, shadowCol);
    } else {
        for (int idx = 0; idx < 3; ++idx) {
            auto const& ball = m_pieces[idx];
            float const hAbove = std::max(0.f, (ball.y - ball.radius) - m_groundY);
            float const shScale = std::max(0.25f, 1.f - hAbove / 90.f);
            emitRotatedAtlasQuad(outVertices, ball.x, m_groundY + 1.f,
                                 ball.radius * 1.15f * shScale, 3.5f * shScale,
                                 0.f, atlas.bokeh, withAlpha({16, 28, 52, 255}, alpha * 0.32f * shScale));
        }
    }

    auto piecePivot = [&](SnowmanPiece const& p, float heightMul) -> Vec2 {
        if (m_state != SnowmanState::Intact) return {p.x, p.y};
        float const sway = m_wobble + 0.025f * std::sin(m_idleTime * 2.1f);
        float const relY = (p.y - m_groundY) * popScale;
        float const dx = (p.x - m_x) * popScale + sway * relY * heightMul * 0.32f;
        return {m_x + dx, m_groundY + relY};
    };

    auto drawBall = [&](SnowmanPiece const& p, float heightMul) {
        Vec2 const pos = piecePivot(p, heightMul);
        float const r = p.radius * (m_state == SnowmanState::Intact ? popScale : 1.f);
        emitShadedCircle(outVertices, pos, r + 1.1f, outlineCol, outlineCol, solidU, solidV, 16);
        emitShadedCircle(outVertices, pos, r, snowTop, snowBot, solidU, solidV, 16);

        float const rot = (m_state == SnowmanState::Intact)
            ? (m_wobble * 0.25f * heightMul)
            : p.rot;
        float const c = std::cos(rot);
        float const s = std::sin(rot);

        if (p.kind == PieceKind::MidBall) {
            // Two coal buttons + red scarf collar
            for (int b = 0; b < 2; ++b) {
                Vec2 const off = rotatePoint({1.5f, (b == 0 ? 2.4f : -2.6f)}, c, s);
                emitShadedCircle(outVertices, {pos.x + off.x, pos.y + off.y}, 1.5f,
                                 coalCol, coalCol, solidU, solidV, 8);
            }
            emitSolidQuad(outVertices, pos, {-r * 0.88f, r * 0.56f}, {r * 0.88f, r * 0.92f},
                          rot, scarfCol, solidU, solidV);
        } else if (p.kind == PieceKind::HeadBall) {
            // Coal eyes + smile dots
            Vec2 const eL = rotatePoint({-1.4f, 1.8f}, c, s);
            Vec2 const eR = rotatePoint({2.6f, 1.8f}, c, s);
            emitShadedCircle(outVertices, {pos.x + eL.x, pos.y + eL.y}, 1.1f, coalCol, coalCol, solidU, solidV, 8);
            emitShadedCircle(outVertices, {pos.x + eR.x, pos.y + eR.y}, 1.1f, coalCol, coalCol, solidU, solidV, 8);
        }
    };

    // Draw arms behind body when intact
    auto drawArm = [&](SnowmanPiece const& p, bool isLeft) {
        Vec2 const pos = piecePivot(p, 0.8f);
        float const idleWave = (m_state == SnowmanState::Intact)
            ? std::sin(m_idleTime * 2.8f + (isLeft ? 0.f : 1.7f)) * 0.14f
            : 0.f;
        float const rot = (m_state == SnowmanState::Intact)
            ? ((isLeft ? 0.45f : -0.45f) + idleWave + m_wobble * 0.4f)
            : p.rot;
        float const dir = isLeft ? -1.f : 1.f;
        float const len = 10.5f * (m_state == SnowmanState::Intact ? popScale : 1.f);
        emitSolidQuad(outVertices, pos, {dir > 0 ? 0.f : -len, -0.9f}, {dir > 0 ? len : 0.f, 0.9f},
                      rot, twigCol, solidU, solidV);
        // Little twig fork
        float const c = std::cos(rot), s = std::sin(rot);
        Vec2 const tipOff = rotatePoint({dir * len * 0.65f, 0.f}, c, s);
        emitSolidQuad(outVertices, {pos.x + tipOff.x, pos.y + tipOff.y},
                      {0.f, -0.7f}, {dir * 4.2f, 0.7f}, rot + dir * 0.65f, twigCol, solidU, solidV);
    };

    drawArm(m_pieces[5], true);
    drawArm(m_pieces[6], false);

    // Snowballs: base, mid, head
    drawBall(m_pieces[0], 0.25f);
    drawBall(m_pieces[1], 0.75f);
    drawBall(m_pieces[2], 1.15f);

    // Scarf tail
    {
        auto const& tail = m_pieces[7];
        Vec2 const pos = piecePivot(tail, 0.85f);
        float const rot = (m_state == SnowmanState::Intact)
            ? (0.25f + 0.08f * std::sin(m_idleTime * 3.4f) + m_wobble * 0.5f)
            : tail.rot;
        float const sc = (m_state == SnowmanState::Intact) ? popScale : 1.f;
        emitSolidQuad(outVertices, pos, {-1.8f * sc, -6.2f * sc}, {1.8f * sc, 1.5f * sc},
                      rot, scarfShade, solidU, solidV);
    }

    // Carrot nose (triangle pointing right)
    {
        auto const& nose = m_pieces[4];
        Vec2 const pos = piecePivot(nose, 1.15f);
        float const rot = (m_state == SnowmanState::Intact) ? (m_wobble * 0.3f) : nose.rot;
        float const c = std::cos(rot), s = std::sin(rot);
        float const sc = (m_state == SnowmanState::Intact) ? popScale : 1.f;
        Vec2 const tip = rotatePoint({6.5f * sc, 0.f}, c, s);
        Vec2 const top = rotatePoint({-1.f * sc, 1.5f * sc}, c, s);
        Vec2 const bot = rotatePoint({-1.f * sc, -1.5f * sc}, c, s);
        emitSolidTriangle(
            outVertices,
            {pos.x + top.x, pos.y + top.y},
            {pos.x + bot.x, pos.y + bot.y},
            {pos.x + tip.x, pos.y + tip.y},
            carrotCol, solidU, solidV);
    }

    // Top hat (brim + crown + red ribbon)
    {
        auto const& hat = m_pieces[3];
        Vec2 const pos = piecePivot(hat, 1.35f);
        float const rot = (m_state == SnowmanState::Intact) ? (m_wobble * 0.45f) : hat.rot;
        float const sc = (m_state == SnowmanState::Intact) ? popScale : 1.f;
        // Brim
        emitSolidQuad(outVertices, pos, {-7.6f * sc, -3.2f * sc}, {7.6f * sc, -1.2f * sc},
                      rot, hatCol, solidU, solidV);
        // Crown
        emitSolidQuad(outVertices, pos, {-4.8f * sc, -1.2f * sc}, {4.8f * sc, 6.2f * sc},
                      rot, hatCol, solidU, solidV);
        // Ribbon band
        emitSolidQuad(outVertices, pos, {-4.9f * sc, -1.0f * sc}, {4.9f * sc, 0.9f * sc},
                      rot, hatRibbon, solidU, solidV);
    }

    // Snow burst puffs
    for (auto const& pf : m_puffs) {
        float const t = clamp01(pf.life / pf.maxLife);
        float const pAlpha = smoothstep01(t) * alpha * 0.92f;
        float const half = pf.size * 0.5f * (0.65f + 0.35f * t);
        AtlasUV const& uv = (pf.glyph == 2) ? atlas.crystal
                          : (pf.glyph == 0 ? atlas.bokeh : atlas.flakeDot);
        emitRotatedAtlasQuad(outVertices, pf.x, pf.y, half, half, pf.rot, uv,
                             withAlpha({248, 253, 255, 255}, pAlpha));
    }
}

} // namespace paimon::snow
