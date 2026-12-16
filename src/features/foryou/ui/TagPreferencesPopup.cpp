#include "TagPreferencesPopup.hpp"

#include "LevelTagsGatePopup.hpp"
#include "../services/LevelTagsClient.hpp"
#include "../services/TasteProfile.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonButtonHighlighter.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <fmt/format.h>
#include <algorithm>
#include <cctype>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::foryou {

namespace {

constexpr float kPopupW     = 460.f;
constexpr float kPopupH     = 300.f;
constexpr float kWellW      = 392.f;
constexpr float kWellH      = 164.f;
constexpr float kLeftX      = 30.f;
constexpr float kRightX     = kLeftX + kWellW; // 422.f
constexpr float kWellY      = 40.f;
constexpr float kScrollbarX = 434.f;

constexpr float kChipH   = 22.f;
constexpr float kChipGap = 5.f;
constexpr float kRowGap  = 5.f;

constexpr ccColor3B kChipTextNeutral = {235, 238, 245};
constexpr ccColor3B kChipTextActive  = {255, 255, 255};
constexpr ccColor3B kTabTextIdle     = {205, 210, 222};
constexpr ccColor3B kDisabledText    = {170, 170, 170};

class ViewportClippedMenu : public cocos2d::CCMenu {
public:
    static ViewportClippedMenu* create(cocos2d::CCNode* viewport) {
        auto* ret = new ViewportClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewport;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
        for (CCNode* n = this; n != nullptr; n = n->getParent()) {
            if (!n->isVisible()) return false;
        }
        if (m_viewport) {
            auto const pt = touch->getLocation();
            auto const size = m_viewport->getContentSize();
            auto const bl = m_viewport->convertToWorldSpace({0.f, 0.f});
            auto const tr = m_viewport->convertToWorldSpace({size.width, size.height});
            float const minX = std::min(bl.x, tr.x);
            float const maxX = std::max(bl.x, tr.x);
            float const minY = std::min(bl.y, tr.y);
            float const maxY = std::max(bl.y, tr.y);
            if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
                return false;
            }
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    cocos2d::CCNode* m_viewport = nullptr;
};

NineSlice* makeGDFrame(
    char const* texture,
    CCSize size,
    float scaleMult = 0.34f,
    GLubyte opacity = 255,
    ccColor3B color = {255, 255, 255}
) {
    auto* frame = NineSlice::create(texture);
    if (!frame) return nullptr;
    frame->setScaleMultiplier(scaleMult);
    frame->setContentSize(size);
    frame->setAnchorPoint({0.f, 0.f});
    frame->setOpacity(opacity);
    frame->setColor(color);
    return frame;
}

CCSprite* createFittedSprite(char const* primary, char const* fallback, float targetHeight) {
    auto* spr = paimon::SpriteHelper::safeCreateWithFrameName(primary);
    if (!spr && fallback) {
        spr = paimon::SpriteHelper::safeCreateWithFrameName(fallback);
    }
    if (!spr) return nullptr;
    float const h = std::max(1.f, spr->getContentSize().height);
    spr->setScale(targetHeight / h);
    return spr;
}

std::string trimLower(std::string_view sv) {
    size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    std::string out(sv.substr(a, b - a));
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool containsCaseInsensitive(std::string_view haystack, std::string_view needleLower) {
    if (needleLower.empty()) return true;
    std::string hay(haystack);
    std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return hay.find(needleLower) != std::string::npos;
}

char const* categoryLabelKey(TagCategory category) {
    switch (category) {
        case TagCategory::Style:    return "foryou.tags_cat_style";
        case TagCategory::Theme:    return "foryou.tags_cat_theme";
        case TagCategory::Meta:     return "foryou.tags_cat_meta";
        case TagCategory::Gameplay: return "foryou.tags_cat_gameplay";
        default:                    return "foryou.tags_cat_style";
    }
}

} // namespace

TagPreferencesPopup* TagPreferencesPopup::create(std::function<void()> onChanged) {
    auto ret = new TagPreferencesPopup();
    if (ret && ret->init(std::move(onChanged))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool TagPreferencesPopup::init(std::function<void()> onChanged) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    this->setID("tag-preferences-popup"_spr);

    m_onChanged = std::move(onChanged);

    auto& loc = Localization::get();
    this->setTitle(loc.getString("foryou.tags_popup_title").c_str(), "goldFont.fnt", 0.68f, 20.f);
    this->addInfoButton(
        loc.getString("foryou.tags_popup_title"),
        paimon::loc::tx(
            "Toca cualquier etiqueta para ciclar su estado:\n"
            "<cg>1x Priorizar</c>: muestra mas niveles con esta etiqueta.\n"
            "<cr>2x Evitar</c>: oculta niveles con esta etiqueta.\n"
            "<cy>3x Neutral</c>: sin efecto manual.",
            "Tap any tag to cycle its state:\n"
            "<cg>1x Prioritise</c>: boosts levels with this tag.\n"
            "<cr>2x Avoid</c>: hides levels with this tag.\n"
            "<cy>3x Neutral</c>: no manual preference."
        )
    );

    // -------------------------------------------------------------------------
    // Top Search + Visual 3-State Legend Bar (y = 236..262, width = 392)
    // -------------------------------------------------------------------------
    {
        if (auto* barBg = paimon::ui::makeInset({kWellW, 26.f}, 85)) {
            barBg->setPosition({kLeftX, 236.f});
            m_mainLayer->addChild(barBg, -1);
        }

        constexpr float kSearchW = 168.f;
        constexpr float kSearchScale = 0.70f;
        m_searchInput = geode::TextInput::create(
            kSearchW / kSearchScale,
            paimon::loc::tx("Buscar etiquetas...", "Search tags..."),
            "bigFont.fnt"
        );
        if (m_searchInput) {
            m_searchInput->setScale(kSearchScale);
            m_searchInput->setPosition({kLeftX + 6.f + kSearchW * 0.5f, 249.f});
            m_searchInput->setCallback(
                paimon::ui::safeTextInputCallback<TagPreferencesPopup>(
                    WeakRef<TagPreferencesPopup>(this),
                    &TagPreferencesPopup::onSearchChanged
                )
            );
            m_mainLayer->addChild(m_searchInput, 4);
        }

        auto* barMenu = paimon::ui::makeZeroMenu("tags-search-menu"_spr);
        m_mainLayer->addChild(barMenu, 7);

        {
            auto* clearFace = CCNode::create();
            clearFace->setContentSize({18.f, 18.f});
            if (auto* icon = createFittedSprite("GJ_deleteIcon_001.png", nullptr, 11.f)) {
                icon->setPosition({9.f, 9.f});
                clearFace->addChild(icon);
            }
            m_searchClearBtn = CCMenuItemSpriteExtra::create(
                clearFace, this, menu_selector(TagPreferencesPopup::onClearSearch));
            m_searchClearBtn->setPosition({kLeftX + 162.f, 249.f});
            m_searchClearBtn->setScale(1.f);
            m_searchClearBtn->m_baseScale = 1.f;
            m_searchClearBtn->m_scaleMultiplier = 1.1f;
            m_searchClearBtn->setVisible(false);
            barMenu->addChild(m_searchClearBtn);
        }

        // Visual 3-state legend inside [kLeftX + 180, kRightX - 6] (maxW = 206pt)
        struct LegendEntry {
            char const* bg;
            ccColor3B color;
            char const* text;
        };
        LegendEntry const entries[] = {
            {"GJ_button_01.png", paimon::ui::palette::success, paimon::loc::tx("1x Prior.", "1x Love")},
            {"GJ_button_06.png", paimon::ui::palette::danger,  paimon::loc::tx("2x Evitar", "2x Avoid")},
            {"GJ_button_04.png", paimon::ui::palette::muted,   paimon::loc::tx("3x Neut.",  "3x Neutral")},
        };

        auto* legendContainer = CCNode::create();
        constexpr float kMaxLegendW = 206.f;
        float cursorX = 0.f;
        for (int i = 0; i < 3; ++i) {
            if (auto* swatch = makeGDFrame(entries[i].bg, {13.f, 11.f}, 0.25f, 255)) {
                swatch->setAnchorPoint({0.f, 0.5f});
                swatch->setPosition({cursorX, 0.f});
                legendContainer->addChild(swatch);
            }
            auto* lbl = CCLabelBMFont::create(entries[i].text, "bigFont.fnt");
            lbl->setScale(0.22f);
            lbl->setColor(entries[i].color);
            lbl->setAnchorPoint({0.f, 0.5f});
            lbl->setPosition({cursorX + 16.f, 0.f});
            legendContainer->addChild(lbl);

            cursorX += 16.f + lbl->getScaledContentSize().width + (i < 2 ? 8.f : 0.f);
        }
        float const legendScale = cursorX > kMaxLegendW ? (kMaxLegendW / cursorX) : 1.f;
        legendContainer->setScale(legendScale);
        float const drawnW = cursorX * legendScale;
        legendContainer->setPosition({(kRightX - 6.f) - drawnW, 249.f});
        m_mainLayer->addChild(legendContainer, 2);
    }

    // -------------------------------------------------------------------------
    // Category Filter Tab Bar (y = 221, spanning [kLeftX, kRightX] = 392)
    // -------------------------------------------------------------------------
    {
        auto* tabMenu = paimon::ui::makeZeroMenu("tags-filter-tabs"_spr);
        m_mainLayer->addChild(tabMenu, 4);

        struct TabDef {
            FilterTab tab;
            float w;
            std::string text;
        };
        std::vector<TabDef> const tabDefs = {
            {FilterTab::All,      48.f, paimon::loc::tx("Todas", "All")},
            {FilterTab::Gameplay, 82.f, loc.getString("foryou.tags_cat_gameplay")},
            {FilterTab::Style,    58.f, loc.getString("foryou.tags_cat_style")},
            {FilterTab::Theme,    58.f, loc.getString("foryou.tags_cat_theme")},
            {FilterTab::Meta,     50.f, loc.getString("foryou.tags_cat_meta")},
            {FilterTab::Active,   76.f, paimon::loc::tx("Activas", "Active")},
        };

        constexpr float kTabH = 20.f;
        constexpr float kTabGap = 4.f;
        float cursorX = kLeftX;
        for (auto const& td : tabDefs) {
            auto* face = CCNode::create();
            face->setContentSize({td.w, kTabH});

            auto* idleBg = makeGDFrame("GJ_button_04.png", {td.w, kTabH}, 0.32f, 230);
            auto* activeBg = makeGDFrame("GJ_button_02.png", {td.w, kTabH}, 0.32f, 255);
            if (idleBg) face->addChild(idleBg, 0);
            if (activeBg) {
                activeBg->setVisible(false);
                face->addChild(activeBg, 1);
            }

            float const maxLabelW = td.w - 10.f;
            auto* lbl = CCLabelBMFont::create(td.text.c_str(), "bigFont.fnt");
            lbl->limitLabelWidth(maxLabelW, 0.25f, 0.12f);
            lbl->setColor(kTabTextIdle);
            lbl->setPosition({td.w * 0.5f, kTabH * 0.5f});
            face->addChild(lbl, 2);

            auto* btn = CCMenuItemSpriteExtra::create(
                face, this, menu_selector(TagPreferencesPopup::onTabSelect));
            btn->setTag(static_cast<int>(td.tab));
            btn->setPosition({cursorX + td.w * 0.5f, 221.f});
            btn->setScale(1.f);
            btn->m_baseScale = 1.f;
            btn->m_scaleMultiplier = 1.05f;
            tabMenu->addChild(btn);

            m_tabs.push_back(TabControl{td.tab, btn, idleBg, activeBg, lbl, maxLabelW});
            cursorX += td.w + kTabGap;
        }
    }

    // -------------------------------------------------------------------------
    // Main Scrollable Tag Well (y = 40..204, 392 x 164)
    // -------------------------------------------------------------------------
    {
        if (auto* scrollBg = paimon::ui::makeInset({kWellW, kWellH}, 115)) {
            scrollBg->setPosition({kLeftX, kWellY});
            m_mainLayer->addChild(scrollBg, 1);
        }

        m_scroll = ScrollLayer::create({kWellW, kWellH});
        if (m_scroll) {
            m_scroll->setAnchorPoint({0.f, 0.f});
            m_scroll->setPosition({kLeftX, kWellY});
            m_mainLayer->addChild(m_scroll, 3);
        }

        if (auto* border = makeGDFrame("GJ_square07.png", {kWellW, kWellH}, 0.50f, 120)) {
            border->setPosition({kLeftX, kWellY});
            m_mainLayer->addChild(border, 5);
        }

        if (m_scroll) {
            m_scrollbar = Scrollbar::create(m_scroll);
            if (m_scrollbar) {
                m_scrollbar->setPosition({kScrollbarX, kWellY + kWellH * 0.5f});
                m_mainLayer->addChild(m_scrollbar, 6);
            }
        }
    }

    // -------------------------------------------------------------------------
    // Footer Bar (y = 20, spanning [kLeftX, kRightX])
    // -------------------------------------------------------------------------
    {
        float const footerY = 20.f;

        m_summaryLabel = CCLabelBMFont::create("", "bigFont.fnt");
        m_summaryLabel->setScale(0.25f);
        m_summaryLabel->setAnchorPoint({0.f, 0.5f});
        m_summaryLabel->setPosition({kLeftX + 2.f, footerY});
        m_mainLayer->addChild(m_summaryLabel, 4);

        m_summaryAvoidLabel = CCLabelBMFont::create("", "bigFont.fnt");
        m_summaryAvoidLabel->setScale(0.25f);
        m_summaryAvoidLabel->setAnchorPoint({0.f, 0.5f});
        m_summaryAvoidLabel->setColor(paimon::ui::palette::danger);
        m_summaryAvoidLabel->setPosition({kLeftX + 100.f, footerY});
        m_summaryAvoidLabel->setVisible(false);
        m_mainLayer->addChild(m_summaryAvoidLabel, 4);

        // Right: Clear (76 x 22) + 6pt gap + Done (78 x 22) flush to kRightX
        constexpr float kDoneW  = 78.f;
        constexpr float kClearW = 76.f;
        constexpr float kBtnH   = 22.f;

        {
            auto* clearFace = CCNode::create();
            clearFace->setContentSize({kClearW, kBtnH});

            m_clearActiveBg = makeGDFrame("GJ_button_06.png", {kClearW, kBtnH}, 0.34f, 255);
            m_clearDisabledBg = makeGDFrame("GJ_button_04.png", {kClearW, kBtnH}, 0.34f, 210);
            if (m_clearActiveBg) clearFace->addChild(m_clearActiveBg, 0);
            if (m_clearDisabledBg) clearFace->addChild(m_clearDisabledBg, 1);

            m_clearLabel = CCLabelBMFont::create(
                paimon::loc::tx("Limpiar", "Clear"), "goldFont.fnt");
            m_clearLabel->limitLabelWidth(kClearW - 14.f, 0.45f, 0.18f);
            m_clearLabel->setPosition({kClearW * 0.5f, kBtnH * 0.5f + 0.5f});
            clearFace->addChild(m_clearLabel, 2);

            m_clearBtn = CCMenuItemSpriteExtra::create(
                clearFace, this, menu_selector(TagPreferencesPopup::onClearAll));
            m_clearBtn->setPosition({kRightX - kDoneW - 6.f - kClearW * 0.5f, footerY});
            m_clearBtn->setScale(1.f);
            m_clearBtn->m_baseScale = 1.f;
            m_clearBtn->m_scaleMultiplier = 1.05f;
            m_buttonMenu->addChild(m_clearBtn);
        }

        {
            auto* doneFace = CCNode::create();
            doneFace->setContentSize({kDoneW, kBtnH});

            if (auto* bg = makeGDFrame("GJ_button_01.png", {kDoneW, kBtnH}, 0.34f, 255)) {
                doneFace->addChild(bg, 0);
            }
            auto* doneLbl = CCLabelBMFont::create(
                paimon::loc::tx("Listo", "Done"), "goldFont.fnt");
            doneLbl->limitLabelWidth(kDoneW - 14.f, 0.48f, 0.18f);
            doneLbl->setPosition({kDoneW * 0.5f, kBtnH * 0.5f + 0.5f});
            doneFace->addChild(doneLbl, 2);

            auto* doneBtn = CCMenuItemSpriteExtra::create(
                doneFace, this, menu_selector(TagPreferencesPopup::onClose));
            doneBtn->setPosition({kRightX - kDoneW * 0.5f, footerY});
            doneBtn->setScale(1.f);
            doneBtn->m_baseScale = 1.f;
            doneBtn->m_scaleMultiplier = 1.05f;
            m_buttonMenu->addChild(doneBtn);
        }
    }

    refreshTabs();
    refreshFooter();
    buildContent();

    if (!LevelTagsClient::isAvailable()) return true;

    if (!LevelTagsClient::get().hasCatalog()) {
        WeakRef<TagPreferencesPopup> weak = this;
        LevelTagsClient::get().loadCatalog([weak](bool ok) {
            if (!ok) return;
            auto self = weak.lock();
            if (!self || !self->getParent()) return;
            self->buildContent();
        });
    }

    return true;
}

void TagPreferencesPopup::onExit() {
    paimon::ui::unfocusGeodeTextInputsRecursive(this);
    PaimonPopup::onExit();
}

void TagPreferencesPopup::onClose(CCObject* sender) {
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    PaimonPopup::onClose(sender);
}

void TagPreferencesPopup::cleanup() {
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    PaimonPopup::cleanup();
}

void TagPreferencesPopup::buildContent() {
    if (!m_scroll) return;

    m_chips.clear();
    m_scroll->m_contentLayer->removeAllChildren();

    auto& loc = Localization::get();
    auto& client = LevelTagsClient::get();
    auto* layer = m_scroll->m_contentLayer;

    if (!LevelTagsClient::isAvailable()) {
        layer->setContentSize({kWellW, kWellH});

        auto* msg = CCLabelBMFont::create(
            loc.getString("foryou.tags_popup_unavailable").c_str(), "bigFont.fnt");
        msg->limitLabelWidth(kWellW - 36.f, 0.36f, 0.18f);
        msg->setColor(paimon::ui::palette::muted);
        msg->setPosition({kWellW * 0.5f, kWellH * 0.5f + 18.f});
        layer->addChild(msg);

        if (auto* menu = ViewportClippedMenu::create(m_scroll)) {
            menu->setPosition({0.f, 0.f});
            menu->setContentSize({kWellW, kWellH});
            layer->addChild(menu, 5);

            auto* installBtn = paimon::ui::makeButton(
                loc.getString("foryou.tags_gate_install").c_str(),
                [weak = WeakRef<TagPreferencesPopup>(this)]() {
                    if (auto self = weak.lock()) self->onInstallLevelTags(nullptr);
                },
                paimon::ui::Btn::Green,
                110.f,
                0.70f,
                "goldFont.fnt"
            );
            if (installBtn) {
                installBtn->setPosition({kWellW * 0.5f, kWellH * 0.5f - 16.f});
                menu->addChild(installBtn);
            }
        }

        m_scroll->moveToTop();
        return;
    }

    if (!client.hasCatalog()) {
        layer->setContentSize({kWellW, kWellH});

        if (auto* spinner = LoadingSpinner::create(26.f)) {
            spinner->setPosition({kWellW * 0.5f, kWellH * 0.5f + 12.f});
            layer->addChild(spinner);
        }
        auto* msg = CCLabelBMFont::create(
            loc.getString("foryou.tags_popup_loading").c_str(), "bigFont.fnt");
        msg->setScale(0.36f);
        msg->setColor(paimon::ui::palette::muted);
        msg->setPosition({kWellW * 0.5f, kWellH * 0.5f - 16.f});
        layer->addChild(msg);

        m_scroll->moveToTop();
        return;
    }

    std::string const queryLower = trimLower(m_searchQuery);
    auto& profile = TasteProfile::get();

    struct ChipEntry {
        TagInfo info;
        float width = 44.f;
    };
    struct Row { std::vector<ChipEntry> chips; };
    struct Section { TagCategory category; int count = 0; std::vector<Row> rows; };

    std::vector<TagCategory> categories;
    switch (m_activeTab) {
        case FilterTab::Gameplay: categories = {TagCategory::Gameplay}; break;
        case FilterTab::Style:    categories = {TagCategory::Style}; break;
        case FilterTab::Theme:    categories = {TagCategory::Theme}; break;
        case FilterTab::Meta:     categories = {TagCategory::Meta}; break;
        case FilterTab::All:
        case FilterTab::Active:
        default:
            categories = {TagCategory::Gameplay, TagCategory::Style, TagCategory::Theme, TagCategory::Meta};
            break;
    }

    constexpr float kInnerW = kWellW - 20.f; // 372.f
    std::vector<Section> sections;

    for (auto category : categories) {
        auto allTags = client.catalogFor(category);
        if (allTags.empty()) continue;

        std::vector<TagInfo> filtered;
        filtered.reserve(allTags.size());
        for (auto const& info : allTags) {
            if (m_activeTab == FilterTab::Active && profile.pinnedTagVote(info.name) == 0) {
                continue;
            }
            if (!containsCaseInsensitive(info.name, queryLower)) {
                continue;
            }
            filtered.push_back(info);
        }
        if (filtered.empty()) continue;

        Section section{category, static_cast<int>(filtered.size()), {}};
        Row row;
        float rowWidth = 0.f;

        for (auto const& info : filtered) {
            float labelW = 24.f;
            if (auto* probe = CCLabelBMFont::create(info.name.c_str(), "bigFont.fnt")) {
                probe->setScale(0.27f);
                labelW = probe->getScaledContentSize().width;
            }
            float const chipW = std::clamp(labelW + 26.f, 44.f, kInnerW);

            if (!row.chips.empty() && rowWidth + chipW > kInnerW) {
                section.rows.push_back(std::move(row));
                row = Row{};
                rowWidth = 0.f;
            }
            row.chips.push_back(ChipEntry{info, chipW});
            rowWidth += chipW + kChipGap;
        }
        if (!row.chips.empty()) section.rows.push_back(std::move(row));
        sections.push_back(std::move(section));
    }

    if (sections.empty()) {
        layer->setContentSize({kWellW, kWellH});

        char const* emptyMsg = nullptr;
        if (!queryLower.empty()) {
            emptyMsg = paimon::loc::tx(
                "No hay etiquetas que coincidan con tu busqueda",
                "No tags match your search"
            );
        } else if (m_activeTab == FilterTab::Active) {
            emptyMsg = paimon::loc::tx(
                "Sin etiquetas activas - toca cualquiera para priorizar o evitar",
                "No active tags yet - tap any tag to prioritise or avoid it"
            );
        } else {
            emptyMsg = paimon::loc::tx(
                "No hay etiquetas disponibles",
                "No tags available"
            );
        }

        auto* msg = CCLabelBMFont::create(emptyMsg, "bigFont.fnt");
        msg->limitLabelWidth(kWellW - 36.f, 0.34f, 0.16f);
        msg->setColor(paimon::ui::palette::muted);
        msg->setPosition({kWellW * 0.5f, kWellH * 0.5f});
        layer->addChild(msg);

        m_scroll->moveToTop();
        return;
    }

    constexpr float kHeaderH = 22.f;
    constexpr float kSectionBottomGap = 6.f;
    float totalHeight = 10.f;
    for (auto const& section : sections) {
        totalHeight += kHeaderH + section.rows.size() * (kChipH + kRowGap) + kSectionBottomGap;
    }
    totalHeight = std::max(totalHeight, kWellH);
    layer->setContentSize({kWellW, totalHeight});

    auto* menu = ViewportClippedMenu::create(m_scroll);
    if (!menu) return;
    menu->setPosition({0.f, 0.f});
    menu->setContentSize({kWellW, totalHeight});
    layer->addChild(menu, 5);

    float y = totalHeight - 14.f;
    for (auto const& section : sections) {
        auto* header = CCLabelBMFont::create(
            loc.getString(categoryLabelKey(section.category)).c_str(), "goldFont.fnt");
        header->setScale(0.40f);
        header->setAnchorPoint({0.f, 0.5f});
        header->setPosition({10.f, y});
        layer->addChild(header, 6);

        auto* countLbl = CCLabelBMFont::create(
            fmt::format("({})", section.count).c_str(), "bigFont.fnt");
        countLbl->setScale(0.24f);
        countLbl->setColor(paimon::ui::palette::muted);
        countLbl->setAnchorPoint({0.f, 0.5f});
        countLbl->setPosition({10.f + header->getScaledContentSize().width + 5.f, y - 0.5f});
        layer->addChild(countLbl, 6);

        if (auto* div = paimon::ui::makeDivider(kInnerW, paimon::ui::palette::gold, 85)) {
            div->setPosition({kWellW * 0.5f, y - 8.f});
            layer->addChild(div, 5);
        }

        y -= 22.f;

        for (auto const& row : section.rows) {
            float x = 10.f;
            float const rowCenterY = y - kChipH * 0.5f;

            for (auto const& entry : row.chips) {
                float const chipW = entry.width;
                auto* face = CCNode::create();
                face->setContentSize({chipW, kChipH});

                auto* bgNeutral = makeGDFrame("GJ_button_04.png", {chipW, kChipH}, 0.34f, 230);
                auto* bgLove    = makeGDFrame("GJ_button_01.png", {chipW, kChipH}, 0.34f, 255);
                auto* bgAvoid   = makeGDFrame("GJ_button_06.png", {chipW, kChipH}, 0.34f, 255);
                if (bgNeutral) face->addChild(bgNeutral, 0);
                if (bgLove)    face->addChild(bgLove, 1);
                if (bgAvoid)   face->addChild(bgAvoid, 2);

                auto* dotNeutral = createFittedSprite("GJ_colorBtn_001.png", nullptr, 7.f);
                if (dotNeutral) {
                    dotNeutral->setColor(entry.info.color);
                    dotNeutral->setPosition({10.f, kChipH * 0.5f});
                    face->addChild(dotNeutral, 3);
                }

                auto* iconLove = createFittedSprite("GJ_completesIcon_001.png", "GJ_likesIcon_001.png", 11.f);
                if (iconLove) {
                    iconLove->setPosition({10.f, kChipH * 0.5f});
                    face->addChild(iconLove, 3);
                }

                auto* iconAvoid = createFittedSprite("GJ_deleteIcon_001.png", "GJ_dislikesIcon_001.png", 11.f);
                if (iconAvoid) {
                    iconAvoid->setPosition({10.f, kChipH * 0.5f});
                    face->addChild(iconAvoid, 3);
                }

                auto* label = CCLabelBMFont::create(entry.info.name.c_str(), "bigFont.fnt");
                label->limitLabelWidth(chipW - 24.f, 0.27f, 0.14f);
                label->setAnchorPoint({0.f, 0.5f});
                label->setPosition({18.f, kChipH * 0.5f});
                face->addChild(label, 4);

                auto* button = CCMenuItemSpriteExtra::create(
                    face, this, menu_selector(TagPreferencesPopup::onTagToggle));
                button->setPosition({x + chipW * 0.5f, rowCenterY});
                button->setScale(1.f);
                button->m_baseScale = 1.f;
                button->m_scaleMultiplier = 1.05f;
                button->setUserObject(CCString::create(entry.info.name));
                PaimonButtonHighlighter::registerButton(button);
                menu->addChild(button);

                Chip chip{
                    entry.info.name,
                    entry.info.color,
                    bgNeutral,
                    bgLove,
                    bgAvoid,
                    dotNeutral,
                    iconLove,
                    iconAvoid,
                    label
                };
                refreshChip(chip);
                m_chips.push_back(std::move(chip));

                x += chipW + kChipGap;
            }
            y -= kChipH + kRowGap;
        }
        y -= kSectionBottomGap;
    }

    m_scroll->moveToTop();
}

void TagPreferencesPopup::refreshChip(Chip const& chip) const {
    int const vote = TasteProfile::get().pinnedTagVote(chip.tag);
    bool const isLove = vote > 0;
    bool const isAvoid = vote < 0;
    bool const isNeutral = vote == 0;

    if (chip.bgNeutral) chip.bgNeutral->setVisible(isNeutral);
    if (chip.bgLove) chip.bgLove->setVisible(isLove);
    if (chip.bgAvoid) chip.bgAvoid->setVisible(isAvoid);

    if (chip.dotNeutral) chip.dotNeutral->setVisible(isNeutral);
    if (chip.iconLove) chip.iconLove->setVisible(isLove);
    if (chip.iconAvoid) chip.iconAvoid->setVisible(isAvoid);

    if (chip.label) {
        chip.label->setColor(isNeutral ? kChipTextNeutral : kChipTextActive);
    }
}

void TagPreferencesPopup::refreshTabs() {
    auto const [loved, avoided] = TasteProfile::get().pinnedTagCounts();
    int const total = loved + avoided;

    for (auto const& tab : m_tabs) {
        bool const sel = tab.tab == m_activeTab;
        if (tab.idleBg) tab.idleBg->setVisible(!sel);
        if (tab.activeBg) tab.activeBg->setVisible(sel);
        if (tab.label) {
            if (tab.tab == FilterTab::Active) {
                char const* base = paimon::loc::tx("Activas", "Active");
                std::string text = total > 0 ? fmt::format("{} ({})", base, total) : std::string(base);
                tab.label->setString(text.c_str());
                tab.label->limitLabelWidth(tab.maxLabelWidth, 0.25f, 0.12f);
            }
            tab.label->setColor(sel ? kChipTextActive : kTabTextIdle);
        }
    }
}

void TagPreferencesPopup::refreshFooter() {
    auto const [loved, avoided] = TasteProfile::get().pinnedTagCounts();
    int const total = loved + avoided;

    if (m_summaryLabel) {
        if (total == 0) {
            m_summaryLabel->setString(
                paimon::loc::tx("Sin etiquetas fijadas", "No pinned tags yet"));
            m_summaryLabel->setColor(paimon::ui::palette::muted);
            m_summaryLabel->setScale(0.25f);
            paimon::ui::shrinkLabelToFit(m_summaryLabel, 210.f);
            if (m_summaryAvoidLabel) m_summaryAvoidLabel->setVisible(false);
        } else {
            std::string loveText = fmt::format("+{} {}", loved, paimon::loc::tx("Priorizadas", "Prioritised"));
            m_summaryLabel->setString(loveText.c_str());
            m_summaryLabel->setColor(paimon::ui::palette::success);
            m_summaryLabel->setScale(0.25f);
            paimon::ui::shrinkLabelToFit(m_summaryLabel, 112.f);

            if (m_summaryAvoidLabel) {
                std::string avoidText = fmt::format("-{} {}", avoided, paimon::loc::tx("Evitadas", "Avoided"));
                m_summaryAvoidLabel->setString(avoidText.c_str());
                m_summaryAvoidLabel->setScale(0.25f);
                paimon::ui::shrinkLabelToFit(m_summaryAvoidLabel, 100.f);
                m_summaryAvoidLabel->setPosition({
                    kLeftX + 2.f + m_summaryLabel->getScaledContentSize().width + 10.f,
                    20.f
                });
                m_summaryAvoidLabel->setVisible(true);
            }
        }
    }

    if (m_clearBtn) {
        bool const enabled = total > 0;
        m_clearBtn->setEnabled(enabled);
        if (m_clearActiveBg) m_clearActiveBg->setVisible(enabled);
        if (m_clearDisabledBg) m_clearDisabledBg->setVisible(!enabled);
        if (m_clearLabel) {
            m_clearLabel->setColor(enabled ? kChipTextActive : kDisabledText);
        }
    }
}

void TagPreferencesPopup::notifyChanged() {
    if (m_onChanged) m_onChanged();
}

void TagPreferencesPopup::onTagToggle(CCObject* sender) {
    auto* button = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!button) return;
    auto* tagObject = typeinfo_cast<CCString*>(button->getUserObject());
    if (!tagObject) return;

    std::string tag = tagObject->getCString();
    auto& profile = TasteProfile::get();

    // neutral -> love -> avoid -> neutral
    int const vote = profile.pinnedTagVote(tag);
    int const next = vote == 0 ? 1 : (vote > 0 ? -1 : 0);
    profile.setPinnedTag(tag, next);
    profile.save();

    for (auto const& chip : m_chips) {
        if (chip.tag == tag) refreshChip(chip);
    }
    refreshTabs();
    refreshFooter();
    notifyChanged();
}

void TagPreferencesPopup::onTabSelect(CCObject* sender) {
    if (!sender) return;
    auto const nextTab = static_cast<FilterTab>(sender->getTag());
    if (nextTab == m_activeTab) return;
    m_activeTab = nextTab;
    refreshTabs();
    buildContent();
}

void TagPreferencesPopup::onSearchChanged(std::string const& text) {
    m_searchQuery = text;
    if (m_searchClearBtn) {
        m_searchClearBtn->setVisible(!trimLower(m_searchQuery).empty());
    }
    buildContent();
}

void TagPreferencesPopup::onClearSearch(CCObject*) {
    m_searchQuery.clear();
    if (m_searchInput) m_searchInput->setString("");
    if (m_searchClearBtn) m_searchClearBtn->setVisible(false);
    buildContent();
}

void TagPreferencesPopup::onClearAll(CCObject*) {
    auto& profile = TasteProfile::get();
    auto const [loved, avoided] = profile.pinnedTagCounts();
    if (loved + avoided == 0) return;

    profile.clearPinnedTags();
    profile.save();

    for (auto const& chip : m_chips) {
        refreshChip(chip);
    }
    refreshTabs();
    refreshFooter();
    notifyChanged();

    // Avoid synchronously destroying buttons inside their own click handler on the Active tab.
    if (m_activeTab == FilterTab::Active) {
        WeakRef<TagPreferencesPopup> weak = this;
        Loader::get()->queueInMainThread([weak]() {
            if (auto self = weak.lock()) {
                self->buildContent();
            }
        });
    }
}

void TagPreferencesPopup::onInstallLevelTags(CCObject*) {
    LevelTagsGatePopup::openModPage();
}

} // namespace paimon::foryou
