#pragma once

#include "../../../ui/PaimonPopup.hpp"
#include "../services/CommentCardStore.hpp"

#include <Geode/Geode.hpp>
#include <functional>
#include <string>
#include <vector>

namespace paimon::commentcards {

// cards other players share: drawn live, with likes, and "use" hands one back to
// the editor (nothing is saved until the editor saves).
class CommentCardGalleryPopup : public PaimonPopup {
public:
    using PickCallback = std::function<void(CardInfo const& card)>;
    static CommentCardGalleryPopup* create(PickCallback onPick);

protected:
    bool init(PickCallback onPick);

private:
    PickCallback m_onPick;
    std::string m_sort = "top";
    int m_offset = 0;
    bool m_hasMore = false;
    int m_total = 0;
    int m_token = 0;
    cocos2d::CCNode* m_list = nullptr;
    cocos2d::CCLabelBMFont* m_status = nullptr;
    cocos2d::CCLabelBMFont* m_pageLabel = nullptr;
    CCMenuItemSpriteExtra* m_prev = nullptr;
    CCMenuItemSpriteExtra* m_next = nullptr;
    std::vector<CCMenuItemSpriteExtra*> m_sortButtons;

    void load();
    void showPage(GalleryPage const& page);
    cocos2d::CCNode* makeRow(CardInfo const& card);
    void refreshControls();
};

} // namespace paimon::commentcards
