#include <Geode/Geode.hpp>
#include <Geode/modify/LevelBrowserLayer.hpp>
#include <Geode/binding/LocalLevelManager.hpp>
#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/GJGameLevel.hpp>

#include <algorithm>
#include <vector>

#include "../services/MyLevelFilters.hpp"
#include "../ui/MyLevelFilterPopup.hpp"
#include "../../editor-suite/EditorModule.hpp"
#include "../../../framework/HookConventions.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/Localization.hpp"

using namespace geode::prelude;

namespace {
    inline bool filtersEnabled() {
        return paimon::editor::featureEnabled("editor-filters-enable");
    }

    bool isMyLevels(GJSearchObject* obj) {
        return obj && obj->m_searchType == SearchType::MyLevels;
    }

    struct LocalLevelSwap {
        LocalLevelManager* llm;
        CCArray* original;
        Ref<CCArray> filtered;
        LocalLevelSwap(LocalLevelManager* m, CCArray* orig, CCArray* filt)
            : llm(m), original(orig), filtered(filt) {
            llm->m_localLevels = filt;
        }
        ~LocalLevelSwap() { llm->m_localLevels = original; }
        LocalLevelSwap(LocalLevelSwap const&) = delete;
        LocalLevelSwap& operator=(LocalLevelSwap const&) = delete;
    };
}

class $modify(PaimonMyLevelsFilterBrowser, LevelBrowserLayer) {
    void updateFilterButton() {
        auto icon = typeinfo_cast<CCSprite*>(
            this->getChildByIDRecursive("paim-mylevels-filter-icon"_spr));
        if (!icon) return;

        icon->setColor((paimon::editorfilters::anyActive() || paimon::editorfilters::anySort())
            ? ccColor3B{0, 255, 127}
            : ccColor3B{255, 255, 255});
    }

    void updateEmptyState(bool show) {
        if (auto old = this->getChildByID("paim-mylevels-filter-empty"_spr)) {
            old->removeFromParent();
        }
        if (!show) return;

        bool const es = Localization::get().getLanguage() == Localization::Language::SPANISH;
        auto const size = this->getContentSize();
        constexpr float kPanelW = 360.f;
        constexpr float kPanelH = 76.f;

        auto* panel = CCNode::create();
        panel->setID("paim-mylevels-filter-empty"_spr);
        panel->setContentSize({kPanelW, kPanelH});
        panel->setAnchorPoint({0.5f, 0.5f});
        panel->ignoreAnchorPointForPosition(false);
        panel->setPosition({size.width / 2.f, size.height / 2.f});
        panel->addChild(paimon::ui::makeInset({kPanelW, kPanelH}, 175), -1);

        auto* title = CCLabelBMFont::create(
            es ? "SIN NIVELES COINCIDENTES" : "NO LEVELS MATCH",
            "bigFont.fnt"
        );
        title->setScale(0.50f);
        title->setPosition({kPanelW * 0.5f, 57.f});
        paimon::ui::shrinkLabelToFit(title, kPanelW - 24.f);
        panel->addChild(title);

        auto* hint = CCLabelBMFont::create(
            es ? "Ajusta o limpia los filtros activos" : "Adjust or clear the active filters",
            "chatFont.fnt"
        );
        hint->setScale(0.58f);
        hint->setColor(paimon::ui::palette::muted);
        hint->setPosition({kPanelW * 0.5f, 40.f});
        paimon::ui::shrinkLabelToFit(hint, kPanelW - 24.f);
        panel->addChild(hint);

        auto* menu = paimon::ui::makeZeroMenu();
        menu->setContentSize({kPanelW, kPanelH});

        auto* clearBtn = paimon::ui::makeButton(
            es ? "Limpiar" : "Clear",
            [this] {
                paimon::editorfilters::reset();
                paimon::editorfilters::save();
                if (this->m_searchObject) {
                    this->m_searchObject->m_page = 0;
                    this->loadPage(this->m_searchObject);
                }
            },
            paimon::ui::Btn::Red, 0.f, 0.55f, "goldFont.fnt"
        );
        auto* filtersBtn = paimon::ui::makeButton(
            es ? "Filtros" : "Filters",
            [this] { this->onFilter(nullptr); },
            paimon::ui::Btn::Green, 0.f, 0.55f, "goldFont.fnt"
        );
        menu->addChild(clearBtn);
        menu->addChild(filtersBtn);
        paimon::ui::layoutButtonRow(
            {clearBtn, filtersBtn},
            0.f, kPanelW, 18.f, 8.f,
            paimon::ui::RowAlign::Center
        );
        panel->addChild(menu);

        this->addChild(panel, 100);
    }

    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "LevelBrowserLayer::init");
    }

    $override
    bool init(GJSearchObject* obj) {
        if (!LevelBrowserLayer::init(obj)) return false;
        if (!filtersEnabled() || !isMyLevels(obj)) return true;

        paimon::editorfilters::load();

        auto pageMenu = this->getChildByID("page-menu");
        if (!pageMenu) return true;

        auto spr = CCSprite::createWithSpriteFrameName("GJ_filterIcon_001.png");
        if (!spr) return true;
        spr->setScale(0.9f);
        spr->setID("paim-mylevels-filter-icon"_spr);
        auto btn = CCMenuItemSpriteExtra::create(
            spr, this, menu_selector(PaimonMyLevelsFilterBrowser::onFilter));
        btn->setID("paim-mylevels-filter-btn"_spr);
        pageMenu->addChild(btn);
        pageMenu->updateLayout();
        updateFilterButton();

        return true;
    }

    void onFilter(CCObject*) {
        if (!filtersEnabled()) return;
        paimon::editorfilters::MyLevelFilterPopup::create()->show();
    }

    $override
    void loadPage(GJSearchObject* searchObj) {
        using namespace paimon::editorfilters;

        if (filtersEnabled() && isMyLevels(searchObj) && (anyActive() || anySort())) {
            auto* llm = LocalLevelManager::sharedState();
            auto* original = llm ? llm->m_localLevels : nullptr;
            if (llm && original) {
                std::vector<GJGameLevel*> kept;
                kept.reserve(original->count());
                for (auto* level : CCArrayExt<GJGameLevel*>(original)) {
                    if (matches(level)) kept.push_back(level);
                }
                if (anySort()) {
                    auto mode = state().sort;
                    std::stable_sort(kept.begin(), kept.end(),
                        [mode](GJGameLevel* a, GJGameLevel* b) { return lessFor(mode, a, b); });
                }

                auto* filtered = CCArray::create();
                for (auto* level : kept) filtered->addObject(level);

                LocalLevelSwap swap(llm, original, filtered);
                LevelBrowserLayer::loadPage(searchObj);
                updateFilterButton();
                updateEmptyState(filtered->count() == 0);
                return;
            }
        }

        LevelBrowserLayer::loadPage(searchObj);
        updateFilterButton();
        updateEmptyState(false);
    }
};
