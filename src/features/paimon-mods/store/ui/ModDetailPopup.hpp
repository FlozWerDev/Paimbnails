#pragma once

#include "../PaimonModsClient.hpp"
#include "../../../../ui/PaimonPopup.hpp"
#include <functional>
#include <map>
#include <set>
#include <string>

namespace paimon::mods {

class ModDetailPopup : public PaimonPopup {
public:
    static ModDetailPopup* create(std::string const& modId, std::function<void()> onChanged = nullptr);
protected:
    bool init(std::string const& modId, std::function<void()> onChanged);
private:
    std::string m_modId;
    std::function<void()> m_onChanged;
    StoreDetailResult m_detail;
    int m_selectedStars = 5;
    bool m_hasLoadedOnce = false;

    geode::ScrollLayer* m_scroll = nullptr;
    cocos2d::CCLabelBMFont* m_statusLbl = nullptr;
    geode::TextInput* m_commentInput = nullptr;
    std::vector<CCMenuItemSpriteExtra*> m_starBtns;
    std::map<int, geode::Ref<cocos2d::CCTexture2D>> m_imageTex; // slot -> texture
    std::set<std::string> m_requestedImages;

    using PaimonPopup::rebuildContent;
    void fetch(bool forceRefresh = false);
    void rebuildContent(bool resetScroll = false);
    void updateStarVisuals();
    void onTryHot();
    void onInstallHot();
    void onInspectOrRemix();
    void onViewPaiLang();
    void onSubmitRating();
    void onSubmitComment();
    void onModerate(std::string const& status);
    void requestImages();
    void showImage(int slot);
};

} // namespace paimon::mods
