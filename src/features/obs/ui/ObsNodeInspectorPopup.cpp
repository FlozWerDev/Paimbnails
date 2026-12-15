#include "ObsNodeInspectorPopup.hpp"
#include "../ObsManager.hpp"
#include "../core/ObsUtils.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/CCMenuItemToggler.hpp>
#include <Geode/ui/ListView.hpp>
#include <Geode/ui/Scrollbar.hpp>
#include <algorithm>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::obs {

namespace {

constexpr float kPopupW   = 460.f;
constexpr float kPopupH   = 300.f;
constexpr float kListW    = 384.f;
constexpr float kListH    = 141.f;
constexpr float kListY    = 41.f;
constexpr float kLeftX    = (kPopupW - kListW) * 0.5f;
constexpr float kSummaryH = 38.f;
constexpr float kSummaryY = 223.f;
constexpr float kToolbarY = 203.f;
constexpr float kFooterY  = 22.f;
constexpr float kRowH     = 30.f;

constexpr ccColor4B kListColor {191, 114, 62, 255};
constexpr ccColor4B kRowDark   {161, 88, 44, 255};
constexpr ccColor4B kRowLight  {194, 114, 62, 255};
constexpr ccColor4B kRowLine   {0, 0, 0, 55};

std::string tr(char const* es, char const* en) {
    return Localization::get().getLanguage() == Localization::Language::SPANISH ? es : en;
}

class InspectorClippedMenu : public CCMenu {
public:
    static InspectorClippedMenu* create(CCNode* viewport) {
        auto* ret = new InspectorClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewport;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (!touch || !isVisible()) return false;
        if (auto vp = m_viewport.lock()) {
            for (CCNode* cur = vp; cur; cur = cur->getParent()) {
                if (!cur->isVisible()) return false;
            }
            auto pt = touch->getLocation();
            auto bl = vp->convertToWorldSpace({0.f, 0.f});
            auto trPt = vp->convertToWorldSpace(vp->getContentSize());
            float minX = std::min(bl.x, trPt.x), maxX = std::max(bl.x, trPt.x);
            float minY = std::min(bl.y, trPt.y), maxY = std::max(bl.y, trPt.y);
            if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) return false;
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    WeakRef<CCNode> m_viewport;
};

} // namespace

ObsNodeInspectorPopup* ObsNodeInspectorPopup::create(std::function<void()> onChanged) {
    auto* ret = new ObsNodeInspectorPopup();
    if (ret && ret->init(std::move(onChanged))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ObsNodeInspectorPopup::init(std::function<void()> onChanged) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    m_onChanged = std::move(onChanged);
    this->setID("obs-node-inspector-popup"_spr);
    paimon::markDynamicPopup(this);
    this->setTitle(tr("Inspector de UI (Nodo por Nodo)", "UI Node Inspector (Per-Element)").c_str(),
                   "goldFont.fnt", 0.62f, 20.f);
    this->addInfoButton(
        tr("Inspector de UI", "UI Node Inspector"),
        tr("Activa el switch de cualquier nodo para <cr>ocultarlo</c> solo en tus <cy>grabaciones y streams</c> de OBS, sin quitarlo de tu pantalla.",
           "Toggle any node switch to <cr>hide it</c> in your OBS <cy>recordings & streams</c> while keeping it visible on your screen.")
    );

    auto* main = m_mainLayer;

    // Zone 1: Summary Inset
    auto* summary = paimon::ui::makeInset({kListW, kSummaryH}, 80);
    summary->setPosition({kLeftX, kSummaryY});
    main->addChild(summary, 2);

    auto* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn_001.png");
    if (icon) {
        icon->setScale(19.f / std::max(1.f, icon->getContentSize().height));
        icon->setPosition({19.f, kSummaryH * 0.5f});
        summary->addChild(icon);
    }

    m_summaryLabel = CCLabelBMFont::create(
        tr("Escaneando nodos de escena...", "Scanning scene nodes...").c_str(), "bigFont.fnt");
    m_summaryLabel->setAnchorPoint({0.f, 0.5f});
    m_summaryLabel->setPosition({38.f, 25.f});
    m_summaryLabel->setScale(0.42f);
    m_summaryLabel->setColor({95, 230, 255});
    paimon::ui::shrinkLabelToFit(m_summaryLabel, kListW - 48.f);
    summary->addChild(m_summaryLabel);

    auto* sub = CCLabelBMFont::create(
        tr("Entra a un nivel o editor para detectar HUD y mods",
           "Enter a level or editor to inspect live HUD & mod nodes").c_str(), "goldFont.fnt");
    sub->setAnchorPoint({0.f, 0.5f});
    sub->setPosition({38.f, 11.f});
    sub->setScale(0.35f);
    paimon::ui::shrinkLabelToFit(sub, kListW - 48.f);
    summary->addChild(sub);

    // Zone 2: Flush Toolbar
    auto* barMenu = paimon::ui::makeZeroMenu("inspector-toolbar"_spr);
    main->addChild(barMenu, 4);

    float searchW = 136.f;
    m_searchInput = geode::TextInput::create(searchW / 0.75f, tr("Buscar ID...", "Search ID...").c_str(), "bigFont.fnt");
    m_searchInput->setScale(0.75f);
    m_searchInput->setPosition({kLeftX + searchW * 0.5f, kToolbarY});
    m_searchInput->setCallback(paimon::ui::safeTextInputCallback<ObsNodeInspectorPopup>(
        this, &ObsNodeInspectorPopup::onSearchChanged));
    main->addChild(m_searchInput, 4);

    float curX = kLeftX + searchW + 8.f;
    struct CatPill { char const* id; char const* es; char const* en; };
    static constexpr CatPill kCats[] = {
        {"All", "Todo", "All"},
        {"GD HUD", "HUD", "HUD"},
        {"Mod UI", "Mods", "Mods"},
        {"Overlay", "Overlay", "Overlay"},
    };
    WeakRef<ObsNodeInspectorPopup> self = this;
    m_catButtons.clear();
    for (auto const& c : kCats) {
        std::string catId = c.id;
        auto skin = (m_catFilter == catId) ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray;
        auto* btn = paimon::ui::makeButton(
            tr(c.es, c.en).c_str(),
            [self, catId]() {
                if (auto p = self.lock()) {
                    p->m_catFilter = catId;
                    p->updateFilterPillSkins();
                    Loader::get()->queueInMainThread([self]() {
                        if (auto p2 = self.lock()) p2->rebuildList(false);
                    });
                }
            },
            skin, 56.f, 0.65f, "goldFont.fnt");
        btn->setPosition({curX + 28.f, kToolbarY});
        barMenu->addChild(btn);
        m_catButtons.emplace_back(catId, btn);
        curX += 60.f;
    }

    // Zone 3: Content Well
    auto* well = CCLayerColor::create(kListColor, kListW, kListH);
    well->setPosition({kLeftX, kListY});
    main->addChild(well, 2);

    m_listHost = CCNode::create();
    m_listHost->setContentSize({kListW, kListH});
    m_listHost->setPosition({kLeftX, kListY});
    main->addChild(m_listHost, 3);

    auto* borders = geode::ListBorders::create();
    borders->setContentSize({kListW, kListH});
    borders->setPosition({kLeftX + kListW * 0.5f, kListY + kListH * 0.5f});
    main->addChild(borders, 5);

    // Zone 4: Footer
    m_statusLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_statusLabel->setAnchorPoint({0.f, 0.5f});
    m_statusLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_statusLabel->setScale(0.42f);
    main->addChild(m_statusLabel, 4);

    auto* footerMenu = paimon::ui::makeZeroMenu("inspector-footer"_spr);
    main->addChild(footerMenu, 4);

    auto* clearBtn = paimon::ui::makeButton(
        tr("Limpiar", "Clear").c_str(),
        [self]() {
            ObsManager::get().config().uiFilter.customHiddenIds.clear();
            ObsManager::get().saveConfig();
            if (auto p = self.lock()) {
                if (p->m_onChanged) p->m_onChanged();
                Loader::get()->queueInMainThread([self]() {
                    if (auto p2 = self.lock()) {
                        p2->refreshNodes();
                        p2->rebuildList(true);
                    }
                });
            }
        },
        paimon::ui::Btn::Red, 68.f, 0.62f, "goldFont.fnt");
    clearBtn->setPosition({kLeftX + kListW - 116.f, kFooterY});
    footerMenu->addChild(clearBtn);

    auto* refreshBtn = paimon::ui::makeButton(
        tr("Escanear", "Refresh").c_str(),
        [self]() {
            Loader::get()->queueInMainThread([self]() {
                if (auto p = self.lock()) {
                    p->refreshNodes();
                    p->rebuildList(true);
                }
            });
        },
        paimon::ui::Btn::Green, 78.f, 0.62f, "goldFont.fnt");
    refreshBtn->setPosition({kLeftX + kListW - 39.f, kFooterY});
    footerMenu->addChild(refreshBtn);

    refreshNodes();
    rebuildList(false);
    return true;
}

void ObsNodeInspectorPopup::updateFilterPillSkins() {
    for (auto const& [catId, item] : m_catButtons) {
        if (!item) continue;
        float const baseScale = item->m_baseScale;
        paimon::ui::setButtonSkin(item, (m_catFilter == catId) ? paimon::ui::Btn::Cyan : paimon::ui::Btn::Gray);
        item->setScale(baseScale);
        item->m_baseScale = baseScale;
    }
}

void ObsNodeInspectorPopup::onSearchChanged(std::string const& text) {
    m_query = text;
    rebuildList(false);
}

void ObsNodeInspectorPopup::refreshNodes() {
    m_entries = inspectLiveUiNodes(ObsManager::get().config().uiFilter);
}

void ObsNodeInspectorPopup::rebuildList(bool preserveScroll) {
    if (!m_listHost) return;

    float prevOffsetY = 0.f;
    bool hadPrevScroll = false;
    if (preserveScroll && m_scroll && m_scroll->m_contentLayer) {
        prevOffsetY = m_scroll->m_contentLayer->getPositionY();
        hadPrevScroll = true;
    }

    if (m_scrollbar) {
        m_scrollbar->removeFromParent();
        m_scrollbar = nullptr;
    }
    m_listHost->removeAllChildrenWithCleanup(true);
    m_scroll = nullptr;

    auto& filter = ObsManager::get().config().uiFilter;

    std::vector<LiveUiNodeEntry const*> filtered;
    for (auto const& e : m_entries) {
        if (m_catFilter != "All") {
            if (m_catFilter == "Overlay" && e.category != "Overlay" && e.category != "Scene Overlay" && e.category != "Paimbnails") continue;
            if (m_catFilter == "GD HUD" && e.category != "GD HUD" && e.category != "UILayer") continue;
            if (m_catFilter == "Mod UI" && e.category != "Mod UI" && e.category != "Globed") continue;
        }
        if (!m_query.empty()) {
            if (!containsCaseInsensitive(e.displayName, m_query) && !containsCaseInsensitive(e.id, m_query)) {
                continue;
            }
        }
        filtered.push_back(&e);
    }

    if (m_summaryLabel) {
        m_summaryLabel->setString(fmt::format(
            "{}: {} | {}: {}",
            tr("Nodos", "Nodes"), m_entries.size(),
            tr("Ocultos en OBS", "Hidden in OBS"), filter.customHiddenIds.size()
        ).c_str());
        paimon::ui::shrinkLabelToFit(m_summaryLabel, kListW - 48.f);
    }
    if (m_statusLabel) {
        m_statusLabel->setString(fmt::format(
            "{} {} {}", filtered.size(), tr("mostrados", "shown"),
            filter.onlyHideInOutput ? tr("(Solo OBS)", "(OBS Only)") : tr("(Pantalla+OBS)", "(Screen+OBS)")
        ).c_str());
        paimon::ui::shrinkLabelToFit(m_statusLabel, kListW - 165.f);
    }

    if (filtered.empty()) {
        auto* empty = CCLabelBMFont::create(
            tr("No hay nodos que coincidan", "No matching UI nodes found").c_str(), "bigFont.fnt");
        empty->setScale(0.38f);
        empty->setPosition({kListW * 0.5f, kListH * 0.5f});
        m_listHost->addChild(empty, 5);
        return;
    }

    auto* scroll = geode::ScrollLayer::create({kListW, kListH});
    scroll->setAnchorPoint({0.f, 0.f});
    scroll->setPosition({0.f, 0.f});
    m_listHost->addChild(scroll, 1);
    m_scroll = scroll;

    float const totalH = std::max(kListH, static_cast<float>(filtered.size()) * kRowH);
    scroll->m_contentLayer->setContentSize({kListW, totalH});

    WeakRef<ObsNodeInspectorPopup> self = this;
    for (size_t i = 0; i < filtered.size(); ++i) {
        auto const* e = filtered[i];
        float const y = totalH - (static_cast<float>(i) + 1.f) * kRowH;

        auto* row = CCLayerColor::create((i % 2 == 0) ? kRowDark : kRowLight, kListW, kRowH);
        row->setAnchorPoint({0.f, 0.f});
        row->setPosition({0.f, y});
        scroll->m_contentLayer->addChild(row);

        auto* line = CCLayerColor::create(kRowLine, kListW, 1.f);
        line->setPosition({0.f, 0.f});
        row->addChild(line);

        auto* catChip = CCLabelBMFont::create(e->category.c_str(), "goldFont.fnt");
        catChip->setScale(0.30f);
        catChip->setAnchorPoint({0.f, 0.5f});
        catChip->setPosition({8.f, kRowH * 0.5f + 5.f});
        row->addChild(catChip);

        auto* title = CCLabelBMFont::create(e->displayName.c_str(), "bigFont.fnt");
        title->setScale(0.31f);
        title->setAnchorPoint({0.f, 0.5f});
        title->setPosition({8.f, kRowH * 0.5f - 6.f});
        paimon::ui::shrinkLabelToFit(title, kListW - 102.f);
        row->addChild(title);

        auto* rowMenu = InspectorClippedMenu::create(scroll);
        rowMenu->setPosition({0.f, 0.f});
        row->addChild(rowMenu, 2);

        bool const hidden = filter.isCustomIdHidden(e->id);
        auto* eyeLbl = CCLabelBMFont::create(hidden ? "OFF" : "ON", "goldFont.fnt");
        eyeLbl->setScale(0.28f);
        eyeLbl->setColor(hidden ? ccColor3B{255, 130, 130} : ccColor3B{140, 255, 140});
        eyeLbl->setPosition({kListW - 56.f, kRowH * 0.5f});
        row->addChild(eyeLbl);

        WeakRef<CCLabelBMFont> eyeRef = eyeLbl;
        std::string nodeId = e->id;
        auto* tog = paimon::ui::makeToggle(hidden, [self, nodeId, eyeRef](bool newVal) {
            ObsManager::get().config().uiFilter.setCustomIdHidden(nodeId, newVal);
            ObsManager::get().saveConfig();
            if (auto lbl = eyeRef.lock()) {
                lbl->setString(newVal ? "OFF" : "ON");
                lbl->setColor(newVal ? ccColor3B{255, 130, 130} : ccColor3B{140, 255, 140});
            }
            if (auto p = self.lock()) {
                if (p->m_onChanged) p->m_onChanged();
                if (p->m_summaryLabel) {
                    p->m_summaryLabel->setString(fmt::format(
                        "{}: {} | {}: {}",
                        tr("Nodos", "Nodes"), p->m_entries.size(),
                        tr("Ocultos en OBS", "Hidden in OBS"),
                        ObsManager::get().config().uiFilter.customHiddenIds.size()
                    ).c_str());
                    p->m_summaryLabel->setScale(0.42f);
                    paimon::ui::shrinkLabelToFit(p->m_summaryLabel, kListW - 48.f);
                }
            }
        }, 0.62f);
        tog->setPosition({kListW - 24.f, kRowH * 0.5f});
        rowMenu->addChild(tog);
    }

    auto* sb = geode::Scrollbar::create(scroll);
    sb->setPosition({kLeftX + kListW + 12.f, kListY + kListH * 0.5f});
    m_mainLayer->addChild(sb, 6);
    m_scrollbar = sb;

    if (hadPrevScroll) {
        float const minY = std::min(0.f, kListH - totalH);
        scroll->m_contentLayer->setPositionY(std::clamp(prevOffsetY, minY, 0.f));
    } else {
        scroll->scrollToTop();
    }
}

void ObsNodeInspectorPopup::onClose(CCObject* sender) {
    if (m_searchInput) {
        m_query = m_searchInput->getString();
    }
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    PaimonPopup::onClose(sender);
}

} // namespace paimon::obs
