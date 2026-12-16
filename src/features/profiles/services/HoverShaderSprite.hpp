#pragma once
#include "../../../utils/SafeNodeHandle.hpp"
#include <Geode/Geode.hpp>
#include <Geode/cocos/shaders/CCGLProgram.h>
#include <cstdint>
#include <string>

// u_time only advances while hovered or after a tap, so idle pictures cost nothing.
namespace paimon::profile_pic {

class HoverShaderSprite : public cocos2d::CCSprite {
public:
    static HoverShaderSprite* createWithTexture(cocos2d::CCTexture2D* tex,
                                                std::string const& shaderId,
                                                float intensity);

    void draw() override;
    void update(float dt) override;

    // owning container reports whether the pointer is inside the picture.
    void setHoverSource(cocos2d::CCNode* hitNode) { m_hitNode.reset(hitNode); }

    // android fallback: pulse the effect for a few seconds.
    void triggerBurst();

protected:
    bool initEffect(cocos2d::CCTexture2D* tex, std::string const& shaderId, float intensity);
    bool pointerInside() const;

    geode::Ref<cocos2d::CCGLProgram> m_program;
    uint64_t m_glEpoch = 0;
    paimon::SafeNodeHandle<cocos2d::CCNode> m_hitNode;
    std::string m_shaderId;
    float m_intensity = 1.f;
    float m_time = 0.f;
    float m_hover = 0.f;
    float m_burst = 0.f;
    float m_cursorX = -1.f;
    float m_cursorY = -1.f;
};

}
