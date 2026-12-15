#include <Geode/Geode.hpp>
#include <Geode/modify/CCTexture2D.hpp>
#include <Geode/modify/CCGLProgram.hpp>
#include <Geode/modify/CCRenderTexture.hpp>

#include "GLContextReload.hpp"

using namespace geode::prelude;

class $modify(PaimonCCTexture2DContextGuard, cocos2d::CCTexture2D) {
    void destructor() {
        if (paimon::glreload::isCleaningLostContext()) {
            this->m_uName = 0;
        }
        cocos2d::CCTexture2D::~CCTexture2D();
    }
};

class $modify(PaimonCCGLProgramContextGuard, cocos2d::CCGLProgram) {
    void destructor() {
        if (paimon::glreload::isCleaningLostContext()) {
            this->m_uProgram = 0;
            this->m_uVertShader = 0;
            this->m_uFragShader = 0;
        }
        cocos2d::CCGLProgram::~CCGLProgram();
    }
};

class $modify(PaimonCCRenderTextureContextGuard, cocos2d::CCRenderTexture) {
    void destructor() {
        if (paimon::glreload::isCleaningLostContext()) {
            this->m_uFBO = 0;
            this->m_uDepthRenderBufffer = 0;
        }
        cocos2d::CCRenderTexture::~CCRenderTexture();
    }
};
