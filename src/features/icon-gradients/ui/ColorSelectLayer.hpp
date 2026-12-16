#pragma once
#include "../../../ui/PaimonPopup.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/Popup.hpp>

namespace paimon::icon_gradients {

using namespace geode::prelude;

class GradientLayer;

class ColorSelectLayer : public PaimonPopup {

private:

    paimon::SafeNodeHandle<cocos2d::CCNode> m_layer;

    bool init() override;

    void createButton(int, const CCPoint&);

    void onColor(CCObject*);

public:

    static ColorSelectLayer* create(GradientLayer*);

};

} // namespace paimon::icon_gradients
