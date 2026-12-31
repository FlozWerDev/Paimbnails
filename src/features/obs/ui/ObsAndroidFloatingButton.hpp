#pragma once

namespace paimon::obs {
#ifdef GEODE_IS_ANDROID
class ObsAndroidFloatingButton {
public:
    static void update(bool active);
    static void shutdown();
};
#endif
}
