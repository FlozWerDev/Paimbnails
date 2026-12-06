#pragma once

#include "../../../ui/PaimonPopup.hpp"

// grid of the available Paimbnails pause tools; picking one closes this popup and opens it.
class PauseToolsPopup : public PaimonPopup {
public:
    static PauseToolsPopup* create();

protected:
    bool init() override;
};
