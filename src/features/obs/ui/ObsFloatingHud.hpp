#pragma once

#include "../core/ObsConfig.hpp"

namespace paimon::obs {

class ObsFloatingHud {
public:
    static void updateTelemetry(ObsTelemetry const& tel, int corner);
    static void notifyClipSaved(ObsClipMetadata const& clip);
    static void hideIfIdle();
    static void shutdown();
};

} // namespace paimon::obs
