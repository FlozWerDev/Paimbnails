#include "GifParallel.hpp"

#include <algorithm>

namespace paimon::gifimport {

namespace {

thread_local bool t_inParallel = false;

} // namespace

unsigned int workerLimit() {
    auto const available = std::max(1u, std::thread::hardware_concurrency());
#if defined(GEODE_IS_ANDROID) || defined(GEODE_IS_IOS)
    // Leave headroom for the render/game thread and audio on mobile.
    return std::min(3u, available);
#else
    return available > 2 ? available - 1 : 1;
#endif
}

unsigned int parallelThreads(std::size_t count) {
    if (count <= 1 || t_inParallel) return 1;
    return static_cast<unsigned int>(std::min<std::size_t>(workerLimit(), count));
}

void enterParallelRegion() {
    t_inParallel = true;
}

void leaveParallelRegion() {
    t_inParallel = false;
}

} // namespace paimon::gifimport
