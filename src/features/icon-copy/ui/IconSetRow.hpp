#pragma once
// the card both icon lists are built from: cube preview on the left, name and
// subtitle in the middle, and native action buttons on the right.

#include <Geode/Geode.hpp>
#include "../../../ui/PaimonUI.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace paimon::iconcopy {

struct IconSet;

constexpr float kRowHeight = 47.f;

CCMenuItemSpriteExtra* makeRowTextButton(
    char const* text,
    paimon::ui::Btn skin,
    float width,
    std::function<void()> run
);
CCMenuItemSpriteExtra* makeRowIconButton(
    char const* frameName,
    std::function<void()> run
);

cocos2d::CCNode* makeSetRow(
    IconSet const& set,
    std::string const& subtitle,
    float width,
    std::vector<CCMenuItemSpriteExtra*> const& buttons
);

// "2026-07-26 22:03", or "unknown date" for sets stored before we kept one.
std::string formatSetDate(std::int64_t epoch);

}  // namespace paimon::iconcopy
