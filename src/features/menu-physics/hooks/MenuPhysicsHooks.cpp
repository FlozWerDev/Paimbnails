#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/CreatorLayer.hpp>
#include <Geode/modify/LevelSelectLayer.hpp>
#include <Geode/modify/GJGarageLayer.hpp>
#include <Geode/modify/LevelBrowserLayer.hpp>
#include <Geode/modify/LeaderboardsLayer.hpp>

#include "../services/MenuPhysicsManager.hpp"

using namespace geode::prelude;

namespace {
    inline void apply(cocos2d::CCNode* host) {
        paimon::menuphysics::MenuPhysicsManager::get().onLayerEntered(host);
    }
}

class $modify(PaimonMenuPhysicsMenuLayer, MenuLayer) {
    $override
    bool init() {
        if (!MenuLayer::init()) return false;
        this->scheduleOnce(schedule_selector(PaimonMenuPhysicsMenuLayer::deferredApply), 0.f);
        return true;
    }

    void deferredApply(float) {
        apply(this);
    }
};

class $modify(PaimonMenuPhysicsCreatorLayer, CreatorLayer) {
    $override
    bool init() {
        if (!CreatorLayer::init()) return false;
        this->scheduleOnce(schedule_selector(PaimonMenuPhysicsCreatorLayer::deferredApply), 0.f);
        return true;
    }

    void deferredApply(float) {
        apply(this);
    }
};

class $modify(PaimonMenuPhysicsLevelSelectLayer, LevelSelectLayer) {
    bool init(int page) {
        if (!LevelSelectLayer::init(page)) return false;
        this->scheduleOnce(schedule_selector(PaimonMenuPhysicsLevelSelectLayer::deferredApply), 0.f);
        return true;
    }

    void deferredApply(float) {
        apply(this);
    }
};

class $modify(PaimonMenuPhysicsGarageLayer, GJGarageLayer) {
    $override
    bool init() {
        if (!GJGarageLayer::init()) return false;
        this->scheduleOnce(schedule_selector(PaimonMenuPhysicsGarageLayer::deferredApply), 0.f);
        return true;
    }

    void deferredApply(float) {
        apply(this);
    }
};

class $modify(PaimonMenuPhysicsBrowserLayer, LevelBrowserLayer) {
    $override
    bool init(GJSearchObject* obj) {
        if (!LevelBrowserLayer::init(obj)) return false;
        this->scheduleOnce(schedule_selector(PaimonMenuPhysicsBrowserLayer::deferredApply), 0.f);
        return true;
    }

    void deferredApply(float) {
        apply(this);
    }
};

class $modify(PaimonMenuPhysicsLeaderboardsLayer, LeaderboardsLayer) {
    bool init(LeaderboardType type, LeaderboardStat stat) {
        if (!LeaderboardsLayer::init(type, stat)) return false;
        this->scheduleOnce(schedule_selector(PaimonMenuPhysicsLeaderboardsLayer::deferredApply), 0.f);
        return true;
    }

    void deferredApply(float) {
        apply(this);
    }
};
