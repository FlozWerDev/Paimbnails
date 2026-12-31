#include <Geode/Geode.hpp>
#include <Geode/modify/CCSpriteBatchNode.hpp>

using namespace geode::prelude;

class $modify(PaimonGradientSpriteBatchNode, CCSpriteBatchNode) {
    void visit() {
        if (m_pUserObject && getUserFlag("gradient-child-shaders"_spr)) {
            CCNode::visit();
            return;
        }
        CCSpriteBatchNode::visit();
    }

    void draw() {
        if (m_pUserObject && getUserFlag("gradient-child-shaders"_spr)) {
            CCNode::draw();
            return;
        }
        CCSpriteBatchNode::draw();
    }
};
