#pragma once

#include "../AndroidGraphicsPolicy.hpp"
#include "../../../ui/PaimonPopup.hpp"
#include <Geode/Geode.hpp>

namespace paimon::android_graphics {

class AndroidGraphicsPopup : public PaimonPopup {
public:
    static AndroidGraphicsPopup* create();

protected:
    QualityMode m_selectedMode = QualityMode::Auto;
    bool m_hasUhd = false;
    cocos2d::CCLabelBMFont* m_valueLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    cocos2d::CCLabelBMFont* m_hintLabel = nullptr;

    bool init() override;
    void onPrev(cocos2d::CCObject*);
    void onNext(cocos2d::CCObject*);
    void onApply();
    void updateLabels();
};

} // namespace paimon::android_graphics
