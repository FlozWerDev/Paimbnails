#pragma once
#include "../../../ui/PaimonPopup.hpp"
#include "../services/ProfileIdentityStore.hpp"
#include <Geode/Geode.hpp>
#include <string>
#include <unordered_map>
#include <vector>

// opened from the profile name: level / global rank, thumbnails, plus custom badge.
class ProfileIdentityPopup : public PaimonPopup {
public:
    static ProfileIdentityPopup* create(std::string const& username,
        std::vector<paimon::profiles::IdentityEntry> entries);
    static ProfileIdentityPopup* create(std::string const& username,
        paimon::profiles::IdentityStore* store);

protected:
    struct RowSlot {
        cocos2d::CCNode* content = nullptr;
        CCMenuItemSpriteExtra* actionBtn = nullptr;
        float rowY = 0.f;
    };

    geode::WeakRef<paimon::profiles::IdentityStore> m_store;
    cocos2d::CCMenu* m_menu = nullptr;
    std::unordered_map<std::string, RowSlot> m_rowSlots;

    bool init(std::string const& username, std::vector<paimon::profiles::IdentityEntry> entries,
        paimon::profiles::IdentityStore* store);
    void populateRow(RowSlot& slot, paimon::profiles::IdentityEntry const& entry);
    void refreshFromStore();
    void onExit() override;
};
