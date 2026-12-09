#include "../src/features/achievements/services/AchievementCrypto.hpp"
#include "../src/features/snow/SnowmanSimulation.hpp"
#include "../src/utils/HmacSha256.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

using namespace paimon::achievements;
using namespace paimon::snow;

int main() {
    // 1. Seed-to-spawn ratio bounds
    {
        for (uint32_t seed : {0u, 1u, 4800u, 4801u, 0xDEADBEEFu, 0xFFFFFFFFu}) {
            int const bps = expectedSnowmanSpawnXRatioBps(seed);
            assert(bps >= 3000 && bps <= 7800);
            float const ratio = expectedSnowmanSpawnXRatio(seed);
            assert(ratio >= 0.30f && ratio <= 0.78f);
        }
    }

    // 2. Telemetry quantization & validation
    {
        auto ok = quantizeSnowSnowTelemetry(569.f, 90.f, 300.f, 1.45f, 298.f, 105.f, 315.f, 0.f, 8, 42);
        assert(ok.has_value());
        assert(ok->viewportW10 == 5690);
        assert(ok->groundY10 == 900);
        assert(ok->spawnX10 == 3000);
        assert(ok->intactMs == 1450);

        // Reject NaN / Inf
        assert(!quantizeSnowSnowTelemetry(std::numeric_limits<float>::quiet_NaN(), 90.f, 300.f, 1.45f, 298.f, 105.f, 315.f, 0.f, 8, 42).has_value());
        assert(!quantizeSnowSnowTelemetry(569.f, 90.f, 300.f, std::numeric_limits<float>::infinity(), 298.f, 105.f, 315.f, 0.f, 8, 42).has_value());

        // Reject non-colliding cube
        assert(!quantizeSnowSnowTelemetry(569.f, 90.f, 300.f, 1.45f, 100.f, 105.f, 315.f, 0.f, 8, 42).has_value());
        assert(!quantizeSnowSnowTelemetry(569.f, 90.f, 300.f, 1.45f, 300.f, 220.f, 315.f, 0.f, 8, 42).has_value());

        // Reject invalid piece/puff counts or too-short intact time
        assert(!quantizeSnowSnowTelemetry(569.f, 90.f, 300.f, 0.01f, 298.f, 105.f, 315.f, 0.f, 8, 42).has_value());
        assert(!quantizeSnowSnowTelemetry(569.f, 90.f, 300.f, 1.45f, 298.f, 105.f, 315.f, 0.f, 7, 42).has_value());
        assert(!quantizeSnowSnowTelemetry(569.f, 90.f, 300.f, 1.45f, 298.f, 105.f, 315.f, 0.f, 8, 12).has_value());
    }

    // 3. Proof canonical, SHA-256 digest, PoW, and client MAC tamper sensitivity
    {
        auto tel = quantizeSnowSnowTelemetry(569.f, 90.f, 300.f, 1.45f, 298.f, 105.f, 315.f, 0.f, 8, 42);
        assert(tel.has_value());
        std::string const c1 = buildSnowSnowProofCanonical("cid123456789012", "nonceXYZ", 777, "snow_snow", 12345u, *tel);
        std::string const c2 = buildSnowSnowProofCanonical("cid123456789012", "nonceXYZ", 778, "snow_snow", 12345u, *tel);
        assert(c1 != c2);

        std::string const d1 = computeProofDigestHex(c1);
        assert(d1.size() == 64);

        auto pow = solveProofOfWork("cid123456789012", "nonceXYZ", d1, 12);
        assert(pow.has_value());

        std::string const verifyInput = std::string("paimon-ach-pow-v1:cid123456789012:nonceXYZ:") + d1 + ":" + std::to_string(*pow);
        std::array<uint8_t, 32> hash{};
        paimon::crypto::sha256(
            {reinterpret_cast<uint8_t const*>(verifyInput.data()), verifyInput.size()},
            hash.data()
        );
        assert(hasLeadingZeroBits(hash.data(), 12));

        std::string const mac1 = computeClientAttestationMacHex("test-key", "cid123456789012", "nonceXYZ", 777, "snow_snow", d1, *pow);
        std::string const mac2 = computeClientAttestationMacHex("test-key", "cid123456789012", "nonceXYZ", 777, "snow_snow", d1, *pow);
        std::string const macWrongKey = computeClientAttestationMacHex("other-key", "cid123456789012", "nonceXYZ", 777, "snow_snow", d1, *pow);
        assert(mac1.size() == 64);
        assert(mac1 == mac2);
        assert(mac1 != macWrongKey);
    }

    // 4. SnowmanSimulation: forceSpawn must NEVER emit a naturalSpawn shatter event
    {
        SnowmanSimulation sim;
        sim.seed(42u);
        sim.forceSpawn(280.f, 90.f);
        sim.step(0.10f, 90.f, false, {}, {}, false);
        sim.step(0.016f, 90.f, true, {280.f, 105.f}, {260.f, 0.f}, false);
        assert(sim.state() == SnowmanState::Disassembling);

        SnowmanShatterEvent ev;
        assert(sim.consumeShatterEvent(ev));
        assert(ev.naturalSpawn == false);
        assert(!sim.consumeShatterEvent(ev));
    }

    // 5. SnowmanSimulation: natural tryRollSpawn with seed ratio emits valid shatter event once
    {
        SnowmanSimulation sim;
        sim.seed(12345u);
        float const ratio = expectedSnowmanSpawnXRatio(99999u);
        bool spawned = false;
        for (int i = 0; i < 500; ++i) {
            if (sim.tryRollSpawn(569.f, 90.f, ratio)) {
                spawned = true;
                break;
            }
        }
        assert(spawned);
        float const expectedX = 569.f * ratio;
        assert(std::fabs(sim.x() - expectedX) < 0.01f);

        // Keep intact for 1.0s, then smash with cube
        for (int f = 0; f < 20; ++f) {
            sim.step(0.05f, 90.f, false, {}, {}, false);
        }
        sim.step(0.016f, 90.f, true, {expectedX - 4.f, 105.f}, {320.f, 0.f}, false);
        assert(sim.state() == SnowmanState::Disassembling);

        SnowmanShatterEvent ev;
        assert(sim.consumeShatterEvent(ev));
        assert(ev.naturalSpawn == true);
        assert(std::fabs(ev.viewportWidth - 569.f) < 0.01f);
        assert(std::fabs(ev.spawnX - expectedX) < 0.01f);
        assert(ev.intactSeconds >= 0.99f);
        assert(ev.pieceCount == 8);
        assert(ev.puffCount >= 40 && ev.puffCount <= 96);

        // Must be consumed once
        assert(!sim.consumeShatterEvent(ev));

        // Verify quantized telemetry passes local validation
        auto tel = quantizeSnowSnowTelemetry(
            ev.viewportWidth, ev.groundY, ev.spawnX, ev.intactSeconds,
            ev.cubePos.x, ev.cubePos.y, ev.cubeVel.x, ev.cubeVel.y,
            ev.pieceCount, ev.puffCount
        );
        assert(tel.has_value());
    }

    std::cout << "achievements_security_regression passed\n";
    return 0;
}
