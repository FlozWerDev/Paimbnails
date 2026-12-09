#include "SnowManager.hpp"
#include "SnowAtlas.hpp"
#include "SnowmanSimulation.hpp"
#include "../achievements/services/AchievementCrypto.hpp"
#include "../achievements/services/AchievementService.hpp"
#include "../../core/RuntimeLifecycle.hpp"
#include "../../utils/SafeNodeHandle.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJGroundLayer.hpp>
#include <Geode/binding/PlayerObject.hpp>
#include <Geode/modify/CCTouchDispatcher.hpp>
#include <Geode/modify/MenuGameLayer.hpp>
#include <Geode/ui/SceneEvent.hpp>
#if defined(GEODE_IS_DESKTOP)
#include <Geode/utils/Keyboard.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::snow {

namespace {

class SnowmanNode final : public CCNode {
public:
    static SnowmanNode* create(MenuGameLayer* owner) {
        auto* ret = new SnowmanNode();
        if (ret && ret->initWithOwner(owner)) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    void onPlayerReset() {
        m_hasPrevCube = false;
        rollSpawn();
    }

    void rollSpawn() {
        auto* owner = m_owner.get();
        if (!owner || paimon::isRuntimeShuttingDown()) return;
        if (!SnowManager::get().config().enabled) return;
        auto* director = CCDirector::get();
        if (!director) return;
        float const winW = director->getWinSize().width;
        auto& ach = paimon::achievements::AchievementService::get();
        ach.ensureSnowmanLease();
        auto lease = ach.peekSnowmanLease();
        float const forcedRatio = lease
            ? paimon::achievements::expectedSnowmanSpawnXRatio(lease->serverSeed)
            : -1.f;
        if (m_sim.tryRollSpawn(winW, computeGroundY(), forcedRatio)) {
            m_boundChallengeId = lease ? lease->challengeId : std::string{};
        }
    }

    void update(float dt) override {
        auto* owner = m_owner.get();
        if (!owner || paimon::isRuntimeShuttingDown() || !SnowManager::get().config().enabled) {
            if (m_sim.state() != SnowmanState::None) {
                m_sim.reset();
                m_glVerts.clear();
            }
            return;
        }

        if (!owner->isVisible()) {
            m_glVerts.clear();
            return;
        }

        float const groundY = computeGroundY();
        bool hasCube = false;
        Vec2 cubePos{};
        Vec2 cubeVel{};
        bool cubeDestroying = owner->m_isDestroyingPlayer;

        if (auto* player = owner->m_playerObject) {
            CCPoint const worldCenter = player->convertToWorldSpace({0.f, 0.f});
            CCPoint const localCenter = owner->convertToNodeSpace(worldCenter);
            if (std::isfinite(localCenter.x) && std::isfinite(localCenter.y)) {
                cubePos = {localCenter.x, localCenter.y};
                hasCube = true;

                float const safeDt = std::max(0.004f, std::clamp(dt, 0.f, 0.05f));
                if (m_hasPrevCube) {
                    float const dx = cubePos.x - m_prevCubePos.x;
                    float const dy = cubePos.y - m_prevCubePos.y;
                    if (std::hypot(dx, dy) < 140.f) {
                        cubeVel = {
                            std::clamp(dx / safeDt, -1500.f, 1500.f),
                            std::clamp(dy / safeDt, -1500.f, 1500.f)
                        };
                    }
                }
                m_prevCubePos = cubePos;
                m_hasPrevCube = true;
            }
        } else {
            m_hasPrevCube = false;
        }

        m_sim.step(dt, groundY, hasCube, cubePos, cubeVel, cubeDestroying);

        SnowmanShatterEvent shatterEv;
        if (m_sim.consumeShatterEvent(shatterEv)) {
            if (shatterEv.naturalSpawn) {
                paimon::achievements::AchievementService::get().onSnowmanShattered(
                    shatterEv, m_boundChallengeId
                );
            }
            m_boundChallengeId.clear();
        }

        if (m_sim.state() == SnowmanState::None) {
            if (!m_glVerts.empty()) m_glVerts.clear();
            return;
        }

        m_sim.buildVertices(m_simVerts, SnowAtlas::get().layout(), SnowManager::get().config());
        m_glVerts.resize(m_simVerts.size());
        for (size_t i = 0; i < m_simVerts.size(); ++i) {
            auto const& src = m_simVerts[i];
            m_glVerts[i] = {
                {src.x, src.y},
                {src.color.r, src.color.g, src.color.b, src.color.a},
                {src.u, src.v}
            };
        }
    }

    void draw() override {
        if (m_glVerts.empty()) return;
        auto* tex = SnowAtlas::get().texture();
        if (!tex) return;

        if (!this->getShaderProgram()) {
            if (auto* prog = CCShaderCache::sharedShaderCache()->programForKey(kCCShader_PositionTextureColor)) {
                this->setShaderProgram(prog);
            } else {
                return;
            }
        }

        CC_NODE_DRAW_SETUP();

#if CC_TEXTURE_ATLAS_USE_VAO
        ccGLBindVAO(0);
#endif
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        ccGLBindTexture2D(tex->getName());
        ccGLBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        ccGLEnableVertexAttribs(kCCVertexAttribFlag_PosColorTex);

        constexpr size_t kStride = sizeof(ccV2F_C4B_T2F);
        glVertexAttribPointer(kCCVertexAttrib_Position, 2, GL_FLOAT, GL_FALSE,
                              kStride, &m_glVerts[0].vertices);
        glVertexAttribPointer(kCCVertexAttrib_Color, 4, GL_UNSIGNED_BYTE, GL_TRUE,
                              kStride, &m_glVerts[0].colors);
        glVertexAttribPointer(kCCVertexAttrib_TexCoords, 2, GL_FLOAT, GL_FALSE,
                              kStride, &m_glVerts[0].texCoords);

        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(m_glVerts.size()));

        CHECK_GL_ERROR_DEBUG();
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
        CC_INCREMENT_GL_DRAWS(1);
#endif
    }

private:
    paimon::SafeNodeHandle<MenuGameLayer> m_owner;
    SnowmanSimulation m_sim;
    std::string m_boundChallengeId;
    Vec2 m_prevCubePos{};
    bool m_hasPrevCube = false;
    std::vector<Vertex> m_simVerts;
    std::vector<ccV2F_C4B_T2F> m_glVerts;

    bool initWithOwner(MenuGameLayer* owner) {
        if (!CCNode::init()) return false;
        m_owner.reset(owner);
        this->setID("paimon-snowman-node"_spr);
        this->setPosition({0.f, 0.f});
        this->setAnchorPoint({0.f, 0.f});
        if (auto* prog = CCShaderCache::sharedShaderCache()->programForKey(kCCShader_PositionTextureColor)) {
            this->setShaderProgram(prog);
        }

        uint32_t seedVal = static_cast<uint32_t>(
            std::chrono::steady_clock::now().time_since_epoch().count() ^
            reinterpret_cast<uintptr_t>(owner));
        std::random_device rd;
        seedVal ^= rd();
        m_sim.seed(seedVal);

        m_simVerts.reserve(768);
        m_glVerts.reserve(768);
        paimon::achievements::AchievementService::get().ensureSnowmanLease();
        this->scheduleUpdate();
        return true;
    }

    float computeGroundY() const {
        auto* owner = m_owner.get();
        if (!owner) return 90.f;
        if (auto* ground = owner->m_groundLayer) {
            if (auto* line = ground->m_lineSprite) {
                CCPoint const wPos = ground->convertToWorldSpace(line->getPosition());
                CCPoint const lPos = owner->convertToNodeSpace(wPos);
                if (std::isfinite(lPos.y)) return lPos.y;
            }
            if (auto* g1 = ground->m_ground1Sprite) {
                CCPoint const wTop = ground->convertToWorldSpace({
                    g1->getPositionX(),
                    g1->getPositionY() + g1->getScaledContentSize().height * (1.f - g1->getAnchorPoint().y)
                });
                CCPoint const lTop = owner->convertToNodeSpace(wTop);
                if (std::isfinite(lTop.y)) return lTop.y;
            }
        }
        return 90.f;
    }
};

class SnowTickerNode final : public CCNode {
public:
    static SnowTickerNode* create() {
        auto* ret = new SnowTickerNode();
        if (ret && ret->init()) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        this->setID("paimon-snow-ticker"_spr);
        return true;
    }

    void update(float dt) override {
        SnowManager::get().update(dt);
    }
};

Ref<SnowTickerNode>& snowTicker() {
    static auto* s_ticker = new Ref<SnowTickerNode>();
    return *s_ticker;
}

bool g_snowListenersRegistered = false;

void initSnowTicker() {
    if (!snowTicker()) {
        if (auto* director = CCDirector::get()) {
            if (auto* scheduler = director->getScheduler()) {
                snowTicker() = SnowTickerNode::create();
                scheduler->scheduleUpdateForTarget(snowTicker().data(), 10, false);
            }
        }
    }

    if (g_snowListenersRegistered) return;
    g_snowListenersRegistered = true;

    SceneEvent().listen(+[](CCScene*) -> bool {
        if (!paimon::isRuntimeShuttingDown()) {
            SnowManager::get().requestRescan();
        }
        return false;
    }).leak();

#if defined(GEODE_IS_DESKTOP)
    MouseInputEvent().listen(+[](MouseInputData& data) -> ListenerResult {
        if (!paimon::isRuntimeShuttingDown() &&
            data.button == MouseInputData::Button::Left) {
            bool const down = (data.action == MouseInputData::Action::Press);
            SnowManager::get().onMouseButton(down);
        }
        return ListenerResult::Propagate;
    }).leak();
#endif
}

void shutdownSnowTicker() {
    if (auto& ticker = snowTicker()) {
        if (auto* director = CCDirector::get()) {
            if (auto* scheduler = director->getScheduler()) {
                scheduler->unscheduleUpdateForTarget(ticker.data());
            }
        }
        (void)ticker.take();
    }
    SnowManager::get().shutdown();
}

} // namespace

class $modify(PaimonSnowMenuGameHook, MenuGameLayer) {
    bool init() {
        if (!MenuGameLayer::init()) return false;
        if (auto* snowman = SnowmanNode::create(this)) {
            int z = 2;
            if (m_groundLayer) z = std::max(z, m_groundLayer->getZOrder() + 1);
            if (m_playerObject) z = std::max(z, m_playerObject->getZOrder() + 1);
            this->addChild(snowman, z);
            snowman->rollSpawn();
        }
        return true;
    }

    void resetPlayer() {
        MenuGameLayer::resetPlayer();
        if (auto* node = typeinfo_cast<SnowmanNode*>(this->getChildByID("paimon-snowman-node"_spr))) {
            node->onPlayerReset();
        }
    }
};

class $modify(PaimonSnowTouchHook, CCTouchDispatcher) {
    void touchesBegan(CCSet* touches, CCEvent* event) {
        if (touches && !paimon::isRuntimeShuttingDown() && SnowManager::get().config().enabled) {
            for (auto it = touches->begin(); it != touches->end(); ++it) {
                if (auto* touch = typeinfo_cast<CCTouch*>(*it)) {
                    SnowManager::get().onTouchBegan(touch->getID(), touch->getLocation());
                }
            }
        }
        CCTouchDispatcher::touchesBegan(touches, event);
    }

    void touchesMoved(CCSet* touches, CCEvent* event) {
        if (touches && !paimon::isRuntimeShuttingDown() && SnowManager::get().config().enabled) {
            for (auto it = touches->begin(); it != touches->end(); ++it) {
                if (auto* touch = typeinfo_cast<CCTouch*>(*it)) {
                    SnowManager::get().onTouchMoved(touch->getID(), touch->getLocation());
                }
            }
        }
        CCTouchDispatcher::touchesMoved(touches, event);
    }

    void touchesEnded(CCSet* touches, CCEvent* event) {
        if (touches && !paimon::isRuntimeShuttingDown() && SnowManager::get().config().enabled) {
            for (auto it = touches->begin(); it != touches->end(); ++it) {
                if (auto* touch = typeinfo_cast<CCTouch*>(*it)) {
                    SnowManager::get().onTouchEnded(touch->getID());
                }
            }
        }
        CCTouchDispatcher::touchesEnded(touches, event);
    }

    void touchesCancelled(CCSet* touches, CCEvent* event) {
        if (touches && !paimon::isRuntimeShuttingDown() && SnowManager::get().config().enabled) {
            for (auto it = touches->begin(); it != touches->end(); ++it) {
                if (auto* touch = typeinfo_cast<CCTouch*>(*it)) {
                    SnowManager::get().onTouchEnded(touch->getID());
                }
            }
        }
        CCTouchDispatcher::touchesCancelled(touches, event);
    }
};

$on_game(Loaded) {
    initSnowTicker();
}

$on_game(TexturesLoaded) {
    auto& sm = SnowManager::get();
    if (sm.config().enabled && !sm.isAttached()) {
        sm.attachToOverlay();
    }
    sm.requestRescan();
}

$on_game(Exiting) {
    shutdownSnowTicker();
}

} // namespace paimon::snow
