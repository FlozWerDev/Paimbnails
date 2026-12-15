#pragma once

#include "../../../ui/PaimonPopup.hpp"

namespace paimon::compat_mods {

// Informative redirect popup explaining upload & editing on flozwer.org/Paimbnails/mods.
class CompatModSubmitPopup : public PaimonPopup {
public:
    static CompatModSubmitPopup* create();

protected:
    bool init();
    void onOpenPage(cocos2d::CCObject*);
};

} // namespace paimon::compat_mods
