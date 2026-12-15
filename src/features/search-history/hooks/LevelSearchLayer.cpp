#include "../SearchHistory.hpp"
#include "../ui/SearchHistoryPopup.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/LevelSearchLayer.hpp>
#include "../../../framework/HookConventions.hpp"
#include <algorithm>
#include <vector>

using namespace geode::prelude;

// filter capture/restore ported from "search history" by hiimjasmine00 (mit); see third-party-notices.md.

// separate from the main levelsearchlayer hook: geode chains both $modifies without conflict.
class $modify(PaimonSearchHistoryLayer, LevelSearchLayer) {
    static void onModify(auto& self) {
        // run after node-ids assigns "other-filter-menu".
        paimon::hooks::afterNodeIdsOrLate(self, "LevelSearchLayer::init");
    }

    static bool incognito() {
        return Mod::get()->getSettingValue<bool>("incognito-mode");
    }

    static bool historyOn() {
        return paimon::modules::isEnabled("paimbnails.searchhistory.browser") && !incognito();
    }

    $override
    bool init(int type) {
        if (!LevelSearchLayer::init(type)) return false;

        // module off or incognito mode: don't show the button or save anything.
        if (historyOn()) {
            if (auto menu = this->getChildByID("search-button-menu")) {
                // same square style as rate-profile-btn.
                auto bg = CCScale9Sprite::create("GJ_button_04.png");
                if (!bg) bg = CCScale9Sprite::create("GJ_button_01.png");
                if (bg) {
                    bg->setContentSize({30.f, 30.f});
                    
                    auto clockIcon = CCSprite::createWithSpriteFrameName("GJ_timeIcon_001.png");
                    if (clockIcon) {
                        float targetSize = 18.f;
                        float iconSize = clockIcon->getContentSize().width;
                        if (iconSize > 0.f) {
                            clockIcon->setScale(targetSize / iconSize);
                        }
                        clockIcon->setPosition({15.f, 15.f});
                        bg->addChild(clockIcon);
                    }
                    
                    auto btn = CCMenuItemSpriteExtra::create(
                        bg, this, menu_selector(PaimonSearchHistoryLayer::onHistory));
                    btn->setID("search-history-button"_spr);
                    btn->setPosition({ -200.f, 130.f });
                    menu->addChild(btn);
                }
            }
        }
        return true;
    }

    void onHistory(CCObject*) {
        SearchHistoryPopup::create([this](int index) {
            auto& history = paimon::searchhistory::history;
            if (index < 0 || index >= (int)history.size()) return;
            auto& object = history[index];
            auto glm = GameLevelManager::get();

            if (object.type == 0) {
                glm->setBoolForKey(object.uncompleted, "uncompleted_filter");
                glm->setBoolForKey(object.completed, "completed_filter");
                glm->setBoolForKey(object.original, "original_filter");
                glm->setBoolForKey(object.coins, "coin_filter");
                glm->setBoolForKey(object.twoPlayer, "twoP_filter");
                glm->setBoolForKey(object.song, "enable_songFilter");
                glm->setBoolForKey(object.noStar, "nostar_filter");
                glm->setBoolForKey(object.featured, "featured_filter");
                glm->setBoolForKey(object.epic, "epic_filter");
                // gd swaps these two keys internally.
                glm->setBoolForKey(object.mythic, "legendary_filter");
                glm->setBoolForKey(object.legendary, "mythic_filter");
                glm->setBoolForKey(object.customSong, "customsong_filter");
                glm->setIntForKey(object.songID, "song_filter");
            }

            if (object.type == 0 || object.type == 1) {
                if (glm->getBoolForKey("star_filter") != object.star) this->toggleStar(nullptr);
                auto diffIndex = [](int diff) {
                    return diff == -1 ? 0 : diff == -2 ? 6 : diff == -3 ? 7 : diff;
                };
                std::vector<int> wantedDiffs;
                for (auto diff : object.difficulties) {
                    if (diff > -4 && diff < 6 && diff != 0) {
                        int idx = diffIndex(diff);
                        if (idx >= 0 && idx <= 7 &&
                            std::find(wantedDiffs.begin(), wantedDiffs.end(), idx) == wantedDiffs.end()) {
                            wantedDiffs.push_back(idx);
                        }
                    }
                }
                for (int idx = 0; idx <= 7; ++idx) {
                    bool want = std::find(wantedDiffs.begin(), wantedDiffs.end(), idx) != wantedDiffs.end();
                    if (this->checkDiff(idx) != want) this->toggleDifficultyNum(idx, want);
                }
                bool demonToggled = this->checkDiff(6);
                if (m_demonTypeButton) {
                    m_demonTypeButton->setEnabled(demonToggled);
                    m_demonTypeButton->setVisible(demonToggled);
                }
                if (object.type == 0) {
                    std::vector<int> wantedLengths;
                    for (auto len : object.lengths) {
                        if (len > -1 && len < 6 &&
                            std::find(wantedLengths.begin(), wantedLengths.end(), len) == wantedLengths.end()) {
                            wantedLengths.push_back(len);
                        }
                    }
                    for (int len = 0; len < 6; ++len) {
                        bool want = std::find(wantedLengths.begin(), wantedLengths.end(), len) != wantedLengths.end();
                        if (this->checkTime(len) != want) this->toggleTimeNum(len, want);
                    }
                }
                this->demonFilterSelectClosed(object.demonFilter);
            }

            m_searchInput->setString(object.query);

            // fire the search directly instead of just filling the form.
            if (object.type == 2) this->onSearchUser(nullptr);
            else this->onSearch(nullptr);
        })->show();
    }

    $override
    void onSearch(CCObject* sender) {
        LevelSearchLayer::onSearch(sender);
        if (!historyOn()) return;

        std::vector<int> difficulties;
        if (this->checkDiff(0)) difficulties.push_back(-1);       // auto
        else if (this->checkDiff(6)) difficulties.push_back(-2);  // demon
        else if (this->checkDiff(7)) difficulties.push_back(-3);  // n/a
        else {
            for (int i = 1; i < 6; ++i) {
                if (this->checkDiff(i)) difficulties.push_back(i);
            }
        }

        std::vector<int> lengths;
        for (int i = 0; i < 6; ++i) {
            if (this->checkTime(i)) lengths.push_back(i);
        }

        paimon::searchhistory::add(
            this->getSearchObject(SearchType::Search, m_searchInput->getString()),
            std::move(difficulties), std::move(lengths), m_type);
    }

    $override
    void onSearchUser(CCObject* sender) {
        LevelSearchLayer::onSearchUser(sender);
        if (!historyOn()) return;
        paimon::searchhistory::add(
            this->getSearchObject(SearchType::Users, m_searchInput->getString()), {}, {}, 2);
    }
};
