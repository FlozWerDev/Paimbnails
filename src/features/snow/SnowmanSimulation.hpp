#pragma once

#include "SnowConfig.hpp"
#include "SnowSimulation.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace paimon::snow {

enum class SnowmanState : uint8_t {
    None = 0,
    Intact = 1,
    Disassembling = 2,
};

enum class PieceKind : uint8_t {
    BaseBall = 0,
    MidBall = 1,
    HeadBall = 2,
    TopHat = 3,
    CarrotNose = 4,
    LeftArm = 5,
    RightArm = 6,
    ScarfTail = 7,
};

struct SnowmanPiece {
    PieceKind kind = PieceKind::BaseBall;
    float x = 0.f;
    float y = 0.f;
    float vx = 0.f;
    float vy = 0.f;
    float rot = 0.f;
    float angVel = 0.f;
    float radius = 8.f;
    float mass = 1.f;
    float restitution = 0.3f;
    float drag = 0.8f;
    float friction = 0.72f;
    float scale = 1.f;
    bool grounded = false;
    int bounceCount = 0;
};

struct SnowmanPuff {
    float x = 0.f;
    float y = 0.f;
    float vx = 0.f;
    float vy = 0.f;
    float size = 5.f;
    float life = 0.f;
    float maxLife = 0.6f;
    float rot = 0.f;
    float rotSpeed = 0.f;
    uint8_t glyph = 1;
};

struct SnowmanShatterEvent {
    bool naturalSpawn = false;
    float viewportWidth = 0.f;
    float groundY = 0.f;
    float spawnX = 0.f;
    float intactSeconds = 0.f;
    Vec2 cubePos{};
    Vec2 cubeVel{};
    int pieceCount = 0;
    int puffCount = 0;
};

class SnowmanSimulation final {
public:
    static constexpr int kSpawnChanceDenom = 50;
    static constexpr size_t kPieceCount = 8;
    static constexpr size_t kMaxPuffs = 96;

    SnowmanSimulation();

    void seed(uint32_t s);
    void reset();
    bool tryRollSpawn(float viewportWidth, float groundY, float forcedSpawnXRatio = -1.f);
    void forceSpawn(float x, float groundY);
    bool consumeShatterEvent(SnowmanShatterEvent& out);

    void step(
        float dt,
        float groundY,
        bool hasCube,
        Vec2 cubePos,
        Vec2 cubeVel,
        bool cubeDestroying
    );

    void buildVertices(
        std::vector<Vertex>& outVertices,
        AtlasLayout const& atlas,
        SnowConfig const& cfg
    ) const;

    SnowmanState state() const { return m_state; }
    float x() const { return m_x; }
    float groundY() const { return m_groundY; }
    std::array<SnowmanPiece, kPieceCount> const& pieces() const { return m_pieces; }
    std::vector<SnowmanPuff> const& puffs() const { return m_puffs; }
    float fadeAlpha() const { return m_fadeAlpha; }

private:
    SnowmanState m_state = SnowmanState::None;
    float m_x = 0.f;
    float m_groundY = 90.f;
    float m_spawnAnim = 0.f;
    float m_idleTime = 0.f;
    float m_wobble = 0.f;
    float m_wobbleVel = 0.f;
    float m_shatterTimer = 0.f;
    float m_fadeAlpha = 1.f;
    uint32_t m_rngState = 0xA341316Cu;
    bool m_naturalSpawn = false;
    float m_viewportWidth = 0.f;
    bool m_hasShatterEvent = false;
    SnowmanShatterEvent m_lastShatterEvent{};

    std::array<SnowmanPiece, kPieceCount> m_pieces{};
    std::vector<SnowmanPuff> m_puffs;

    uint32_t nextU32();
    float rand01();
    float randRange(float lo, float hi);
    void setupIntactPieces(float x, float groundY);
    void shatter(Vec2 cubePos, Vec2 cubeVel);
    void spawnPuff(Vec2 pos, Vec2 vel, float size, float life, uint8_t glyph);
};

} // namespace paimon::snow
