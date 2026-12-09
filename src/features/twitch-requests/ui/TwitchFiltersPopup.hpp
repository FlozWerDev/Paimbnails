#pragma once
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/TextInput.hpp>

namespace paimon::twitch {

class TwitchFiltersPopup : public PaimonPopup {
public:
    static TwitchFiltersPopup* create();
    ~TwitchFiltersPopup() override;

protected:
    bool init() override;
    void update(float dt) override;
    bool scrollWheel(float x, float y) override;

    void rebuild();
    void scheduleRebuild();
    void onRemoveFiltered();

    int m_tab = 0; // 0: Niveles, 1: Limites y video, 2: Bloqueados
    int m_blockPlatformIdx = 0;
    geode::TextInput* m_blockLevelInput = nullptr;
    geode::TextInput* m_blockUserInput = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    float m_wheelTargetY = 0.f;
    bool m_wheelTargetSet = false;
};

} // namespace paimon::twitch
