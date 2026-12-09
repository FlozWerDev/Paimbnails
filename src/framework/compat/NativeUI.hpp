#pragma once

#include <Geode/Geode.hpp>
#include <Geode/binding/BoomScrollLayer.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>

namespace paimon::compat {

// Thin null-safe wrappers around the 2.2091 GD bindings.
inline LevelInfoLayer* createLevelInfoLayer(GJGameLevel* level, bool challenge) {
    return level ? LevelInfoLayer::create(level, challenge) : nullptr;
}

inline int averageDifficulty(GJGameLevel const* level) {
    if (!level || level->m_ratings <= 0) return 0;
    return level->m_ratingsSum / level->m_ratings;
}

inline void setPageIndicatorsVisible(BoomScrollLayer* scroll, bool visible) {
    if (scroll) scroll->togglePageIndicators(visible);
}

} // namespace paimon::compat
