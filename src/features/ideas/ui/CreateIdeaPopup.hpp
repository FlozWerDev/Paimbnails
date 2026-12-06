#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../services/IdeasService.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/TextInput.hpp>
#include <functional>

namespace paimon::ideas {

class CreateIdeaPopup : public PaimonPopup {
public:
    using OnCreatedCallback = std::function<void(IdeaItem const& idea)>;

    static CreateIdeaPopup* create(OnCreatedCallback onCreated);

protected:
    bool init(OnCreatedCallback onCreated);
    void onExit() override;

    void updateCounters();
    void onSubmit();

    OnCreatedCallback m_onCreated;
    geode::TextInput* m_titleInput = nullptr;
    geode::TextInput* m_descInput = nullptr;
    cocos2d::CCLabelBMFont* m_titleCount = nullptr;
    cocos2d::CCLabelBMFont* m_descCount = nullptr;
    CCMenuItemSpriteExtra* m_submitBtn = nullptr;
    bool m_submitting = false;
};

} // namespace paimon::ideas
