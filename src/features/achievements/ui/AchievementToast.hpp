#pragma once

#include <Geode/Geode.hpp>
#include <string>

namespace paimon::achievements {

class AchievementToast : public cocos2d::CCNode {
public:
    static void present(std::string const& title, int points, bool seasonal = false);

protected:
    using cocos2d::CCNode::init;
    static AchievementToast* create(std::string const& title, int points, bool seasonal);
    bool init(std::string const& title, int points, bool seasonal);
    void slideDown(float delay, float hold, float targetY);
};

} // namespace paimon::achievements
