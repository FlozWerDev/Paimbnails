#pragma once

#include "SnowSimulation.hpp"
#include <Geode/cocos/textures/CCTexture2D.h>

namespace paimon::snow {

class SnowAtlas final {
public:
    static SnowAtlas& get();

    cocos2d::CCTexture2D* texture();
    AtlasLayout const& layout() const { return m_layout; }

    void invalidate(bool deleteTexture);

private:
    SnowAtlas();
    ~SnowAtlas() = default;

    cocos2d::CCTexture2D* m_texture = nullptr;
    AtlasLayout m_layout{};

    void buildLayout();
};

} // namespace paimon::snow
