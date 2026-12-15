#pragma once
#include "../../../ui/PaimonPopup.hpp"

#include "../services/ModlyTypes.hpp"
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/utils/general.hpp>

namespace paimon::compat_mods {

class ModlyModPopup : public PaimonPopup {
public:
    static ModlyModPopup* create(ModlyMod const& mod);
    static ModlyModPopup* createForReview(ModlyMod const& mod, geode::CopyableFunction<void()> onReviewed = {});

protected:
    ModlyMod m_mod;
    bool m_reviewMode = false;
    geode::CopyableFunction<void()> m_onReviewed;

    bool init(ModlyMod const& mod, bool reviewMode, geode::CopyableFunction<void()> onReviewed);
    void buildHeader();
    void buildBody();
    void buildButtons();
    cocos2d::CCNode* buildPreviewStrip(float width);

    void onAuthor(cocos2d::CCObject*);
    void onComments(cocos2d::CCObject*);
    void onDownload(cocos2d::CCObject*);
    void onRepo(cocos2d::CCObject*);
    void onDiscord(cocos2d::CCObject*);
    void onKofi(cocos2d::CCObject*);
    void onPreview(cocos2d::CCObject* sender);
    void submitReview(std::string const& action);
};

} // namespace paimon::compat_mods
