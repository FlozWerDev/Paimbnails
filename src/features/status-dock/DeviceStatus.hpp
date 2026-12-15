#pragma once

namespace paimon::statusdock {

struct PowerInfo {
    bool desktop = false;
    bool hasBattery = false;
    bool charging = false;
    int percent = -1;
};

struct RadioInfo {
    bool known = false;
    int bars = 0;
};

struct SystemVolume {
    bool available = false;
    // true when the OS mixer is unreachable (Wine/Proton) and the level applies to this game only.
    bool appOnly = false;
    float level = 0.f;
};

PowerInfo readPower();
RadioInfo readRadio();
SystemVolume readSystemVolume();
bool writeSystemVolume(float level);

} // namespace paimon::statusdock
