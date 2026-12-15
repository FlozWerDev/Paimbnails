#include "MyLevelFilterPopup.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/EditLevelLayer.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/GameToolbox.hpp>
#include <Geode/binding/LevelBrowserLayer.hpp>
#include <Geode/binding/LocalLevelManager.hpp>
#include <Geode/ui/General.hpp>

#include <algorithm>
#include <set>

using namespace geode::prelude;
namespace ui = paimon::ui;

namespace paimon::editorfilters {

namespace {
    // Matches CollabCreditsPopup / CollabLevelsPopup 460x300 design system.
    constexpr float kPopupW   = 460.f;
    constexpr float kPopupH   = 300.f;
    constexpr float kListW    = 384.f;
    constexpr float kListH    = 141.f;
    constexpr float kListY    = 41.f;
    constexpr float kLeftX    = (kPopupW - kListW) * 0.5f; // 38.f
    constexpr float kSummaryH = 38.f;
    constexpr float kSummaryY = 223.f;
    constexpr float kToolbarY = 203.f;
    constexpr float kFooterY  = 22.f;
    constexpr float kRowH     = 47.f;
    constexpr int   kPageSize = 25;

    // Toolbar spans [kLeftX, kLeftX + kListW] = 384pt flush left-to-right:
    // nameInput (136) + 5 + searchBtn (21) + 8 + sortBtn (112) + 6 + modeBtn (96) = 384
    constexpr float kInputScale      = 0.75f;
    constexpr float kToolbarBtnScale = 0.70f;
    constexpr float kNameInputW      = 136.f;
    constexpr float kSearchBtnW      = 21.f;
    constexpr float kSortBtnW        = 112.f;
    constexpr float kModeBtnW        = 96.f;
    constexpr float kSearchBtnX      = kLeftX + kNameInputW + 5.f + kSearchBtnW * 0.5f;
    constexpr float kSortBtnX        = kLeftX + kNameInputW + 5.f + kSearchBtnW + 8.f + kSortBtnW * 0.5f;
    constexpr float kModeBtnX        = kLeftX + kListW - kModeBtnW * 0.5f;

    constexpr ccColor4B kListColor {191, 114, 62, 255};
    constexpr ccColor4B kRowDark   {161, 88, 44, 255};
    constexpr ccColor4B kRowLight  {194, 114, 62, 255};
    constexpr ccColor4B kRowLine   {0, 0, 0, 55};
    constexpr ccColor3B kCPColor   {95, 230, 255};
    constexpr ccColor3B kZeroColor {255, 230, 200};

    bool isSpanish() {
        return Localization::get().getLanguage() == Localization::Language::SPANISH;
    }

    char const* tx(char const* es, char const* en) {
        return isSpanish() ? es : en;
    }

    std::string shortCount(int value) {
        return std::string(GameToolbox::pointsToString(value));
    }

    CCSprite* makeIcon(char const* frame, float height) {
        auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(frame);
        if (icon) icon->setScale(height / std::max(1.f, icon->getContentHeight()));
        return icon;
    }

    CCLabelBMFont* makeFontLabel(
        std::string const& text,
        char const* font,
        float scale,
        ccColor3B color = {255, 255, 255}
    ) {
        auto* label = CCLabelBMFont::create(text.c_str(), font);
        label->setScale(scale);
        label->setColor(color);
        return label;
    }

    float addStat(CCNode* parent, char const* frame, std::string const& text, float x, float y) {
        if (auto* icon = makeIcon(frame, 10.5f)) {
            icon->setAnchorPoint({0.f, 0.5f});
            icon->setPosition({x, y});
            parent->addChild(icon);
            x += icon->getScaledContentSize().width + 3.f;
        }
        auto* label = makeFontLabel(text, "bigFont.fnt", 0.30f);
        label->setAnchorPoint({0.f, 0.5f});
        label->setPosition({x, y});
        parent->addChild(label);
        return x + label->getScaledContentSize().width + 9.f;
    }

    void setNativeButtonEnabled(CCMenuItemSpriteExtra* item, bool enabled, ui::Btn skin) {
        if (!item) return;
        item->setEnabled(enabled);
        ui::setButtonSkin(item, enabled ? skin : ui::Btn::Gray);
        if (auto* sprite = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
            if (sprite->m_label) {
                sprite->m_label->setColor(
                    enabled ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170}
                );
            }
        }
    }

    class ViewportClippedMenu : public cocos2d::CCMenu {
    public:
        static ViewportClippedMenu* create(cocos2d::CCNode* viewport) {
            auto* ret = new ViewportClippedMenu();
            if (ret && ret->init()) {
                ret->m_viewport = viewport;
                ret->setPosition({0.f, 0.f});
                ret->autorelease();
                return ret;
            }
            CC_SAFE_DELETE(ret);
            return nullptr;
        }

        bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
            if (auto vp = m_viewport.lock()) {
                for (cocos2d::CCNode* node = vp.data(); node != nullptr; node = node->getParent()) {
                    if (!node->isVisible()) return false;
                }
                auto const pt = touch->getLocation();
                auto const sz = vp->getContentSize();
                auto const bl = vp->convertToWorldSpace({0.f, 0.f});
                auto const tr = vp->convertToWorldSpace({sz.width, sz.height});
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
        geode::WeakRef<cocos2d::CCNode> m_viewport;
    };

    void setChipTextAndSkin(CCMenuItemSpriteExtra* chip, char const* text, ui::Btn skin) {
        if (!chip) return;
        float const baseScale = chip->m_baseScale;
        if (auto* btn = typeinfo_cast<ButtonSprite*>(chip->getNormalImage())) {
            btn->setString(text);
            ui::setButtonSkin(chip, skin);
            if (btn->m_label) {
                float const inner = std::max(8.f, btn->getContentSize().width - 14.f);
                btn->m_label->limitLabelWidth(inner, btn->m_scale, 0.1f);
            }
            chip->updateSprite();
            chip->setScale(baseScale);
            chip->m_baseScale = baseScale;
        } else {
            ui::setButtonSkin(chip, skin);
        }
    }

    CCNode* makeStripeRow(float height, bool dark) {
        auto* row = CCNode::create();
        row->setAnchorPoint({0.f, 0.f});
        row->setContentSize({kListW, height});

        auto* bg = CCLayerColor::create(dark ? kRowDark : kRowLight, kListW, height);
        bg->setPosition({0.f, 0.f});
        row->addChild(bg, -2);

        auto* line = CCLayerColor::create(kRowLine, kListW, 1.f);
        line->setPosition({0.f, 0.f});
        row->addChild(line, -1);
        return row;
    }

    bool* lengthForTag(int tag) {
        auto& f = state();
        switch (tag) {
            case 1: return &f.tiny;
            case 2: return &f.shortLen;
            case 3: return &f.medium;
            case 4: return &f.longLen;
            case 5: return &f.xl;
            case 6: return &f.platformer;
        }
        return nullptr;
    }

    bool* statusForTag(int tag) {
        auto& f = state();
        if (tag == 10) return &f.verified;
        if (tag == 11) return &f.unverified;
        return nullptr;
    }

    TriState* flagForTag(int tag) {
        auto& f = state();
        switch (tag) {
            case 20: return &f.customSong;
            case 21: return &f.uploaded;
            case 22: return &f.twoPlayer;
            case 23: return &f.coins;
            case 24: return &f.lowDetail;
            case 25: return &f.copied;
            case 26: return &f.unlisted;
            case 27: return &f.modified;
        }
        return nullptr;
    }

    char const* flagBase(int tag, bool es) {
        switch (tag) {
            case 20: return es ? "Cancion" : "Custom Song";
            case 21: return es ? "Subido" : "Uploaded";
            case 22: return es ? "2 Jug." : "2 Player";
            case 23: return es ? "Monedas" : "Coins";
            case 24: return "LDM";
            case 25: return es ? "Copia" : "Copy";
            case 26: return es ? "Oculto" : "Unlisted";
            case 27: return es ? "Editado" : "Modified";
        }
        return "";
    }

    std::string folderDisplayName(int folderID, bool es) {
        if (folderID < 0) return es ? "Carpeta: Todas" : "Folder: All";
        if (folderID == 0) return es ? "Sin carpeta" : "No Folder";
        if (auto* glm = GameLevelManager::sharedState()) {
            std::string name = glm->getFolderName(folderID, true);
            if (!name.empty()) return fmt::format("{}: {}", es ? "Carp" : "Dir", name);
        }
        return fmt::format("{} #{}", es ? "Carpeta" : "Folder", folderID);
    }

    std::vector<GJGameLevel*> collectMatchingLevels() {
        std::vector<GJGameLevel*> kept;
        auto* llm = LocalLevelManager::sharedState();
        auto* levels = llm ? llm->m_localLevels : nullptr;
        if (!levels) return kept;

        kept.reserve(levels->count());
        for (auto* level : CCArrayExt<GJGameLevel*>(levels)) {
            if (matches(level)) kept.push_back(level);
        }
        if (anySort()) {
            auto mode = state().sort;
            std::stable_sort(kept.begin(), kept.end(),
                [mode](GJGameLevel* a, GJGameLevel* b) { return lessFor(mode, a, b); });
        }
        return kept;
    }
} // namespace

CCMenuItemSpriteExtra* MyLevelFilterPopup::makeChip(
    char const* text,
    float width,
    float scale,
    std::function<void()> onPress
) {
    return ui::makeButton(text, std::move(onPress), ui::Btn::Gray, width, scale, "goldFont.fnt");
}

bool MyLevelFilterPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    this->setID("mylevels-filter-popup"_spr);
    this->setTitle(tx("Filtrar Mis Niveles", "Filter My Levels"));
    this->addInfoButton(
        tx("Filtrar Mis Niveles", "Filter My Levels"),
        tx(
            "Filtra y ordena tus niveles locales.\n\n"
            "<cy>Presets:</c> atajos rapidos como Listos, Sin verificar, 40k+ Obj, Plat u Original.\n"
            "<cy>Flags:</c> cada clic cicla <cg>Si</c> / <cr>No</c> / Todo.\n"
            "<cy>Carpeta y Opciones:</c> filtra por carpeta local, busca en descripcion o invierte resultados.\n"
            "<cy>Ver Lista:</c> previsualiza y abre niveles directo en el editor.",
            "Filter and sort your local editor levels.\n\n"
            "<cy>Presets:</c> quick toggles like Ready, Unverified, 40k+ Obj, Plat, or Original.\n"
            "<cy>Flags:</c> tap to cycle <cg>Yes</c> / <cr>No</c> / Any.\n"
            "<cy>Folder & Options:</c> filter by local folder, search descriptions, or invert matches.\n"
            "<cy>Preview:</c> inspect matching levels and open them directly."
        )
    );

    load();
    rebuildFolderList();

    // Zone 1: Top summary inset (384x38 at {38, 223})
    m_summary = CCNode::create();
    m_summary->setAnchorPoint({0.f, 0.f});
    m_summary->setContentSize({kListW, kSummaryH});
    m_summary->setPosition({kLeftX, kSummaryY});
    m_summary->addChild(ui::makeInset({kListW, kSummaryH}, 80), -1);
    m_mainLayer->addChild(m_summary, 2);

    m_summaryIcon = makeIcon("GJ_filterIcon_001.png", 18.f);
    if (m_summaryIcon) {
        m_summaryIcon->setPosition({17.f, kSummaryH * 0.5f});
        m_summary->addChild(m_summaryIcon);
    }

    m_matchCountLabel = makeFontLabel("-", "bigFont.fnt", 0.50f, kCPColor);
    m_matchCountLabel->setAnchorPoint({0.f, 0.5f});
    m_matchCountLabel->setPosition({32.f, 25.f});
    m_summary->addChild(m_matchCountLabel);

    m_summaryCaption = makeFontLabel("", "goldFont.fnt", 0.38f);
    m_summaryCaption->setAnchorPoint({0.f, 0.5f});
    m_summaryCaption->setPosition({32.f, 11.f});
    m_summary->addChild(m_summaryCaption);

    m_statChips = CCNode::create();
    m_summary->addChild(m_statChips);

    // Zone 2: Flush toolbar (y = 203)
    m_toolbarMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(m_toolbarMenu, 6);

    m_nameInput = TextInput::create(
        kNameInputW / kInputScale,
        tx("Buscar nivel...", "Search level..."),
        "bigFont.fnt"
    );
    if (m_nameInput) {
        m_nameInput->setScale(kInputScale);
        m_nameInput->setCommonFilter(CommonFilter::Any);
        m_nameInput->setMaxCharCount(40);
        m_nameInput->setPosition({kLeftX + kNameInputW * 0.5f, kToolbarY});
        m_nameInput->setString(state().nameQuery);
        m_nameInput->setCallback(paimon::ui::safeTextInputCallback<MyLevelFilterPopup>(
            this, &MyLevelFilterPopup::onNameInputChanged
        ));
        WeakRef<MyLevelFilterPopup> selfRef = this;
        m_nameInput->setEnterCallback([selfRef](std::string const&) {
            if (auto self = selfRef.lock()) self->onSearchSubmit();
        });
        m_mainLayer->addChild(m_nameInput, 4);
    }

    CCMenuItemSpriteExtra* searchBtn = nullptr;
    if (auto* findSpr = paimon::SpriteHelper::safeCreateWithFrameName("gj_findBtn_001.png")) {
        searchBtn = CCMenuItemExt::createSpriteExtra(findSpr, [this](CCMenuItemSpriteExtra*) {
            onSearchSubmit();
        });
        float const scale = 22.f / std::max(1.f, findSpr->getContentHeight());
        searchBtn->setScale(scale);
        searchBtn->m_baseScale = scale;
    } else {
        searchBtn = ui::makeButton(
            tx("Ir", "Go"),
            [this] { onSearchSubmit(); },
            ui::Btn::Green, kSearchBtnW, kToolbarBtnScale, "goldFont.fnt"
        );
    }
    searchBtn->setPosition({kSearchBtnX, kToolbarY});
    m_toolbarMenu->addChild(searchBtn);

    rebuildSortButton();
    rebuildModeButton();

    // Zone 3: Main content well (384x141 at {38, 41})
    auto* listBg = CCLayerColor::create(kListColor, kListW, kListH);
    listBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(listBg, 2);

    m_scroll = ScrollLayer::create({kListW, kListH});
    if (m_scroll) {
        m_scroll->setAnchorPoint({0.f, 0.f});
        m_scroll->setPosition({kLeftX, kListY});
        m_scroll->setID("mylevels-filter-scroll"_spr);
        m_scroll->m_contentLayer->setID("mylevels-filter-content"_spr);
        m_mainLayer->addChild(m_scroll, 3);
        buildFilterRows();
    }

    if (m_scroll) {
        m_scrollbar = Scrollbar::create(m_scroll);
        if (m_scrollbar) {
            m_scrollbar->setPosition({kLeftX + kListW + 12.f, kListY + kListH * 0.5f});
            m_mainLayer->addChild(m_scrollbar, 6);
        }
    }

    m_previewViewport = CCNode::create();
    m_previewViewport->setAnchorPoint({0.f, 0.f});
    m_previewViewport->setContentSize({kListW, kListH});
    m_previewViewport->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(m_previewViewport, 2);

    m_listView = ListView::create(CCArray::create(), kRowH, kListW, kListH);
    if (m_listView) {
        m_listView->setPosition({kLeftX, kListY});
        m_mainLayer->addChild(m_listView, 3);
    }

    float const listMidY = kListY + kListH * 0.5f;
    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, listMidY});
        m_mainLayer->addChild(borders, 5);
    }

    m_emptyLabel = makeFontLabel(
        tx("Ningun nivel coincide con el filtro.", "No levels match this filter."),
        "bigFont.fnt", 0.40f
    );
    m_emptyLabel->setPosition({kPopupW * 0.5f, listMidY});
    ui::shrinkLabelToFit(m_emptyLabel, kListW - 30.f);
    m_emptyLabel->setVisible(false);
    m_mainLayer->addChild(m_emptyLabel, 8);

    // Side pagination arrows for Preview mode
    auto* footerMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(footerMenu, 6);

    float const arrowX = (8.f + kLeftX - 4.f) * 0.5f;
    m_prevBtn = ui::makeFrameButton("GJ_arrow_03_001.png", 0.5f, [this] {
        if (m_previewPage <= 0) return;
        --m_previewPage;
        rebuildPreviewList();
        refreshFooter();
    });
    m_prevBtn->setPosition({arrowX, listMidY});
    footerMenu->addChild(m_prevBtn);

    m_nextBtn = ui::makeFrameButton("GJ_arrow_03_001.png", 0.5f, [this] {
        ++m_previewPage;
        rebuildPreviewList();
        refreshFooter();
    });
    if (auto* spr = typeinfo_cast<CCSprite*>(m_nextBtn->getNormalImage())) {
        spr->setFlipX(true);
    }
    m_nextBtn->setPosition({kPopupW - arrowX, listMidY});
    footerMenu->addChild(m_nextBtn);

    // Zone 4: Footer (y = 22)
    m_countLabel = makeFontLabel("", "goldFont.fnt", 0.45f);
    m_countLabel->setAnchorPoint({0.f, 0.5f});
    m_countLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_countLabel, 6);

    m_applyBtn = ui::makeButton(
        tx("Aplicar", "Apply"),
        [this] { onApply(); },
        ui::Btn::Green, 0.f, 0.65f, "goldFont.fnt"
    );
    float const applyW = m_applyBtn->getScaledContentSize().width;
    m_applyBtn->setPosition({kLeftX + kListW - applyW * 0.5f, kFooterY});
    footerMenu->addChild(m_applyBtn);

    m_resetBtn = ui::makeButton(
        tx("Limpiar", "Reset"),
        [this] { onReset(); },
        ui::Btn::Red, 0.f, 0.65f, "goldFont.fnt"
    );
    float const resetW = m_resetBtn->getScaledContentSize().width;
    m_resetBtn->setPosition({kLeftX + kListW - applyW - 6.f - resetW * 0.5f, kFooterY});
    footerMenu->addChild(m_resetBtn);

    updateModeVisibility();
    refreshChips();
    refreshSummary();
    refreshFooter();
    return true;
}

void MyLevelFilterPopup::rebuildFolderList() {
    m_folders.clear();
    m_folders.push_back(-1); // All folders
    m_folders.push_back(0);  // Root / No folder

    std::set<int> extra;
    if (auto* llm = LocalLevelManager::sharedState()) {
        if (auto* levels = llm->m_localLevels) {
            for (auto* level : CCArrayExt<GJGameLevel*>(levels)) {
                if (level && level->m_levelFolder > 0) {
                    extra.insert(level->m_levelFolder);
                }
            }
        }
    }
    if (state().folder > 0) extra.insert(state().folder);
    for (int id : extra) m_folders.push_back(id);

    auto it = std::find(m_folders.begin(), m_folders.end(), state().folder);
    if (it != m_folders.end()) {
        m_folderIndex = static_cast<int>(it - m_folders.begin());
    } else {
        m_folderIndex = 0;
        state().folder = -1;
    }
}

void MyLevelFilterPopup::buildFilterRows() {
    if (!m_scroll) return;
    auto* content = m_scroll->m_contentLayer;
    bool const es = isSpanish();

    std::vector<CCNode*> rows;
    rows.reserve(6);

    // Row 1: Presets (34pt, dark)
    {
        float constexpr h = 34.f;
        auto* row = makeStripeRow(h, true);
        auto* lbl = makeFontLabel("Presets", "goldFont.fnt", 0.38f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, h * 0.5f});
        ui::shrinkLabelToFit(lbl, 56.f);
        row->addChild(lbl);

        auto* menu = ViewportClippedMenu::create(m_scroll);
        menu->setContentSize({kListW, h});
        row->addChild(menu);

        char const* names[] = {
            es ? "Listos" : "Ready",
            es ? "Sin ver." : "Unverif.",
            "40k+ Obj",
            "Plat",
            "Original"
        };
        float x = 74.f;
        for (int i = 0; i < 5; ++i) {
            int const tag = 100 + i;
            auto* chip = makeChip(names[i], 58.f, 0.52f, [this, tag] { onPresetChip(tag); });
            chip->setPosition({x + 29.f, h * 0.5f});
            menu->addChild(chip);
            m_presetChips[tag] = chip;
            x += 61.f;
        }
        rows.push_back(row);
    }

    // Row 2: Length (36pt, light)
    {
        float constexpr h = 36.f;
        auto* row = makeStripeRow(h, false);
        auto* lbl = makeFontLabel(es ? "Duracion" : "Length", "goldFont.fnt", 0.38f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, h * 0.5f});
        ui::shrinkLabelToFit(lbl, 56.f);
        row->addChild(lbl);

        auto* menu = ViewportClippedMenu::create(m_scroll);
        menu->setContentSize({kListW, h});
        row->addChild(menu);

        char const* names[] = {"Tiny", "Short", "Medium", "Long", "XL", "Plat"};
        float x = 70.5f;
        for (int i = 0; i < 6; ++i) {
            int const tag = i + 1;
            auto* chip = makeChip(names[i], 48.f, 0.54f, [this, tag] { onLengthChip(tag); });
            chip->setPosition({x + 24.f, h * 0.5f});
            menu->addChild(chip);
            m_lengthChips[tag] = chip;
            x += 51.5f;
        }
        rows.push_back(row);
    }

    // Row 3: Status & Folder (36pt, dark)
    {
        float constexpr h = 36.f;
        auto* row = makeStripeRow(h, true);
        auto* lbl = makeFontLabel(es ? "Estado" : "Status", "goldFont.fnt", 0.38f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, h * 0.5f});
        ui::shrinkLabelToFit(lbl, 52.f);
        row->addChild(lbl);

        auto* menu = ViewportClippedMenu::create(m_scroll);
        menu->setContentSize({kListW, h});
        row->addChild(menu);

        auto* v = makeChip(es ? "Verif." : "Verified", 72.f, 0.54f, [this] { onStatusChip(10); });
        v->setPosition({104.f, h * 0.5f});
        menu->addChild(v);
        m_statusChips[10] = v;

        auto* u = makeChip(es ? "Sin ver." : "Unverified", 78.f, 0.54f, [this] { onStatusChip(11); });
        u->setPosition({183.f, h * 0.5f});
        menu->addChild(u);
        m_statusChips[11] = u;

        m_folderBtn = ui::makeButton(
            folderDisplayName(state().folder, es).c_str(),
            [this] { onCycleFolder(); },
            state().folder >= 0 ? ui::Btn::Cyan : ui::Btn::Gray,
            142.f, 0.56f, "goldFont.fnt"
        );
        m_folderBtn->setPosition({305.f, h * 0.5f});
        menu->addChild(m_folderBtn);

        rows.push_back(row);
    }

    // Row 4: Flags (62pt, light)
    {
        float constexpr h = 62.f;
        auto* row = makeStripeRow(h, false);
        auto* lbl = makeFontLabel("Flags", "goldFont.fnt", 0.38f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, 51.f});
        row->addChild(lbl);

        auto* hint = makeFontLabel(
            es ? "Clic: Si / No / Todo" : "Tap: Yes / No / Any",
            "bigFont.fnt", 0.24f, kZeroColor
        );
        hint->setOpacity(180);
        hint->setAnchorPoint({1.f, 0.5f});
        hint->setPosition({kListW - 10.f, 51.f});
        row->addChild(hint);

        auto* menu = ViewportClippedMenu::create(m_scroll);
        menu->setContentSize({kListW, h});
        row->addChild(menu);

        for (int i = 0; i < 8; ++i) {
            int const tag = 20 + i;
            int const col = i % 4;
            float const yPos = (i < 4) ? 33.f : 12.f;
            float const xPos = 10.f + col * 92.f + 44.f;
            auto* chip = makeChip(flagBase(tag, es), 88.f, 0.52f, [this, tag] { onFlagChip(tag); });
            chip->setPosition({xPos, yPos});
            menu->addChild(chip);
            m_flagChips[tag] = chip;
        }
        rows.push_back(row);
    }

    // Row 5: Numeric filters (52pt, dark)
    {
        float constexpr h = 52.f;
        auto* row = makeStripeRow(h, true);

        struct NumCol {
            char const* title;
            char const* placeholder;
            float width;
            float centerX;
            geode::TextInput** target;
            std::string initial;
        };

        auto const& f = state();
        NumCol cols[] = {
            {"Song ID", "any", 86.f, 53.f, &m_songInput, f.songID},
            {es ? "Obj. Min" : "Objects Min", "min", 80.f, 144.f, &m_minObjInput,
                f.minObjects > 0 ? std::to_string(f.minObjects) : ""},
            {es ? "Obj. Max" : "Objects Max", "max", 80.f, 232.f, &m_maxObjInput,
                f.maxObjects > 0 ? std::to_string(f.maxObjects) : ""},
            {es ? "Tiempo (m)" : "Min Work (m)", "min", 92.f, 328.f, &m_minWorkInput,
                f.minWorkMinutes > 0 ? std::to_string(f.minWorkMinutes) : ""},
        };

        float constexpr numInputScale = 0.62f;
        for (auto const& col : cols) {
            auto* hdr = makeFontLabel(col.title, "goldFont.fnt", 0.32f);
            hdr->setPosition({col.centerX, 40.f});
            ui::shrinkLabelToFit(hdr, col.width);
            row->addChild(hdr);

            auto* input = TextInput::create(col.width / numInputScale, col.placeholder, "bigFont.fnt");
            if (input) {
                input->setScale(numInputScale);
                input->setFilter("0123456789");
                input->setMaxCharCount(9);
                input->setString(col.initial);
                input->setPosition({col.centerX, 19.f});
                input->setCallback(paimon::ui::safeTextInputCallback<MyLevelFilterPopup>(
                    this, &MyLevelFilterPopup::onNumericInputChanged
                ));
                row->addChild(input);
                *col.target = input;
            }
        }
        rows.push_back(row);
    }

    // Row 6: Options (34pt, light)
    {
        float constexpr h = 34.f;
        auto* row = makeStripeRow(h, false);
        auto* lbl = makeFontLabel(es ? "Opciones" : "Options", "goldFont.fnt", 0.38f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({10.f, h * 0.5f});
        ui::shrinkLabelToFit(lbl, 64.f);
        row->addChild(lbl);

        auto* menu = ViewportClippedMenu::create(m_scroll);
        menu->setContentSize({kListW, h});
        row->addChild(menu);

        m_searchDescChip = makeChip(
            es ? "Buscar en desc." : "Search description",
            146.f, 0.52f, [this] { onToggleSearchDesc(); }
        );
        m_searchDescChip->setPosition({152.f, h * 0.5f});
        menu->addChild(m_searchDescChip);

        m_invertChip = makeChip(
            es ? "Invertir filtro" : "Invert results",
            146.f, 0.52f, [this] { onToggleInvert(); }
        );
        m_invertChip->setPosition({303.f, h * 0.5f});
        menu->addChild(m_invertChip);

        rows.push_back(row);
    }

    float totalH = 0.f;
    for (auto* row : rows) totalH += row->getContentSize().height;
    content->setContentSize({kListW, std::max(totalH, kListH)});

    float y = content->getContentSize().height;
    for (auto* row : rows) {
        float const h = row->getContentSize().height;
        y -= h;
        row->setPosition({0.f, y});
        content->addChild(row);
    }
    m_scroll->scrollToTop();
}

void MyLevelFilterPopup::rebuildSortButton() {
    if (!m_toolbarMenu) return;
    if (m_sortBtn) {
        m_sortBtn->removeFromParent();
        m_sortBtn = nullptr;
    }
    ui::Btn const skin = anySort() ? ui::Btn::Cyan : ui::Btn::Gray;
    m_sortBtn = ui::makeButton(
        sortLabel(state().sort, isSpanish()),
        [this] { onCycleSort(); },
        skin, kSortBtnW, kToolbarBtnScale, "goldFont.fnt"
    );
    m_sortBtn->setPosition({kSortBtnX, kToolbarY});
    m_toolbarMenu->addChild(m_sortBtn);
}

void MyLevelFilterPopup::rebuildModeButton() {
    if (!m_toolbarMenu) return;
    if (m_modeBtn) {
        m_modeBtn->removeFromParent();
        m_modeBtn = nullptr;
    }
    ui::Btn const skin = m_previewMode ? ui::Btn::Cyan : ui::Btn::Gray;
    char const* label = m_previewMode
        ? tx("Filtros", "Filters")
        : tx("Ver Lista", "Preview");
    m_modeBtn = ui::makeButton(
        label,
        [this] { onToggleMode(); },
        skin, kModeBtnW, kToolbarBtnScale, "goldFont.fnt"
    );
    m_modeBtn->setPosition({kModeBtnX, kToolbarY});
    m_toolbarMenu->addChild(m_modeBtn);
}

void MyLevelFilterPopup::rebuildFolderButton() {
    if (m_folders.empty()) return;
    auto* parent = m_folderBtn ? m_folderBtn->getParent() : nullptr;
    if (!parent) return;
    auto const pos = m_folderBtn->getPosition();
    m_folderBtn->removeFromParent();
    m_folderBtn = nullptr;

    int const folderID = m_folders[std::clamp(m_folderIndex, 0, static_cast<int>(m_folders.size()) - 1)];
    ui::Btn const skin = folderID >= 0 ? ui::Btn::Cyan : ui::Btn::Gray;
    m_folderBtn = ui::makeButton(
        folderDisplayName(folderID, isSpanish()).c_str(),
        [this] { onCycleFolder(); },
        skin, 142.f, 0.56f, "goldFont.fnt"
    );
    m_folderBtn->setPosition(pos);
    parent->addChild(m_folderBtn);
}

void MyLevelFilterPopup::rebuildPreviewList() {
    if (m_listView) {
        m_listView->removeFromParent();
        m_listView = nullptr;
    }

    auto kept = collectMatchingLevels();
    int const total = static_cast<int>(kept.size());
    int const maxPage = std::max(0, (total - 1) / kPageSize);
    m_previewPage = std::clamp(m_previewPage, 0, maxPage);

    if (kept.empty()) {
        if (m_previewViewport && m_previewViewport->getParent()) m_previewViewport->removeFromParent();
        m_previewViewport = CCNode::create();
    m_previewViewport->setAnchorPoint({0.f, 0.f});
    m_previewViewport->setContentSize({kListW, kListH});
    m_previewViewport->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(m_previewViewport, 2);

    m_listView = ListView::create(CCArray::create(), kRowH, kListW, kListH);
        if (m_listView) {
            m_listView->setPosition({kLeftX, kListY});
            m_listView->setVisible(m_previewMode);
            m_mainLayer->addChild(m_listView, 3);
        }
        if (m_emptyLabel) m_emptyLabel->setVisible(m_previewMode);
        if (m_prevBtn) m_prevBtn->setVisible(false);
        if (m_nextBtn) m_nextBtn->setVisible(false);
        return;
    }

    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    int const start = m_previewPage * kPageSize;
    int const end = std::min(total, start + kPageSize);
    bool const es = isSpanish();
    float constexpr rightBlock = 64.f;
    float constexpr textX = 46.f;
    float constexpr textMaxW = kListW - textX - rightBlock;

    auto* rows = CCArray::create();
    for (int i = start; i < end; ++i) {
        auto* level = kept[i];
        auto* row = CCNode::create();
        row->setContentSize({kListW, kRowH});

        bool const isVerified = level->m_isVerified;
        bool const isPlat = isPlatformerLevel(level);

        float const iconY = isPlat ? 29.f : kRowH * 0.5f;
        if (auto* icon = makeIcon(isVerified ? "GJ_completesIcon_001.png" : "GJ_hammerIcon_001.png", 17.f)) {
            if (!isVerified) {
                icon->setColor(kZeroColor);
                icon->setOpacity(185);
            }
            icon->setPosition({24.f, iconY});
            row->addChild(icon);
        }
        if (isPlat) {
            if (auto* moon = makeIcon("GJ_moonsIcon_001.png", 9.5f)) {
                moon->setPosition({24.f, 10.f});
                row->addChild(moon);
            }
        }

        // Line 1: level name
        auto* nameLbl = CCLabelBMFont::create(level->m_levelName.c_str(), "bigFont.fnt");
        nameLbl->limitLabelWidth(textMaxW, 0.46f, 0.1f);
        nameLbl->setAnchorPoint({0.f, 0.5f});
        nameLbl->setPosition({textX, 35.f});
        row->addChild(nameLbl);

        // Line 2: compact metadata summary
        std::string sub = isVerified ? (es ? "Verificado" : "Verified") : (es ? "Sin verificar" : "Unverified");
        if (level->m_isUploaded || level->m_levelID.value() > 0) {
            sub += es ? " - Subido" : " - Uploaded";
        }
        if (level->m_levelFolder > 0) {
            sub += fmt::format(" - {}", folderDisplayName(level->m_levelFolder, es));
        } else if (level->m_originalLevel.value() > 0) {
            sub += es ? " - Copia" : " - Copy";
        } else if (level->m_unlisted) {
            sub += es ? " - Oculto" : " - Unlisted";
        }
        auto* subLbl = CCLabelBMFont::create(sub.c_str(), "goldFont.fnt");
        subLbl->limitLabelWidth(textMaxW, 0.36f, 0.1f);
        subLbl->setAnchorPoint({0.f, 0.5f});
        subLbl->setPosition({textX, 22.f});
        row->addChild(subLbl);

        // Line 3: native icon + stat row
        float statX = textX;
        char const* lenStr = lengthNameShort(level);
        if (lenStr[0] != '\0') {
            statX = addStat(row, "GJ_timeIcon_001.png", lenStr, statX, 9.5f);
        }
        statX = addStat(row, "GJ_hammerIcon_001.png", shortCount(level->m_objectCount.value()), statX, 9.5f);
        if (level->m_coins > 0) {
            statX = addStat(row, "GJ_coinsIcon2_001.png", std::to_string(level->m_coins), statX, 9.5f);
        }
        if (level->m_workingTime > 0 && statX < kListW - rightBlock - 26.f) {
            auto* workLbl = makeFontLabel(formatWorkTime(level->m_workingTime), "bigFont.fnt", 0.28f, kZeroColor);
            workLbl->setOpacity(195);
            workLbl->setAnchorPoint({0.f, 0.5f});
            workLbl->setPosition({statX, 9.5f});
            row->addChild(workLbl);
        }

        // Right action button: open level directly in EditLevelLayer
        auto* menu = ViewportClippedMenu::create(m_previewViewport);
        menu->setContentSize(row->getContentSize());
        row->addChild(menu);

        Ref<GJGameLevel> levelRef = level;
        auto* openBtn = ui::makeButton(
            tx("Abrir", "Open"),
            [this, levelRef] { onOpenLevel(levelRef.data()); },
            ui::Btn::Green, 48.f, 0.65f, "bigFont.fnt"
        );
        openBtn->setPosition({kListW - 30.f, kRowH * 0.5f});
        menu->addChild(openBtn);

        rows->addObject(row);
    }

    m_listView = ListView::create(rows, kRowH, kListW, kListH);
    if (m_listView) {
        m_listView->setPosition({kLeftX, kListY});
        m_listView->setVisible(m_previewMode);
        m_mainLayer->addChild(m_listView, 3);
    }

    if (m_prevBtn) m_prevBtn->setVisible(m_previewMode && m_previewPage > 0);
    if (m_nextBtn) m_nextBtn->setVisible(m_previewMode && end < total);
}

void MyLevelFilterPopup::updateModeVisibility() {
    if (m_scroll) m_scroll->setVisible(!m_previewMode);
    if (m_scrollbar) m_scrollbar->setVisible(!m_previewMode);
    if (m_previewViewport) m_previewViewport->setVisible(m_previewMode);
    if (m_listView) m_listView->setVisible(m_previewMode);
    setFilterInputsEnabled(!m_previewMode);
    if (m_previewMode) {
        rebuildPreviewList();
    } else {
        if (m_emptyLabel) m_emptyLabel->setVisible(false);
        if (m_prevBtn) m_prevBtn->setVisible(false);
        if (m_nextBtn) m_nextBtn->setVisible(false);
    }
}

void MyLevelFilterPopup::setFilterInputsEnabled(bool enabled) {
    for (auto* input : {m_songInput, m_minObjInput, m_maxObjInput, m_minWorkInput}) {
        if (!input) continue;
        if (!enabled) input->unfocus();
        input->setEnabled(enabled);
    }
}

void MyLevelFilterPopup::onPresetChip(int tag) {
    auto& f = state();
    switch (tag) {
        case 100: { // Ready (Verified + Not Uploaded)
            bool const active = f.verified && !f.unverified && f.uploaded == TriState::No;
            if (active) {
                f.verified = false;
                f.uploaded = TriState::Any;
            } else {
                f.verified = true;
                f.unverified = false;
                f.uploaded = TriState::No;
            }
            break;
        }
        case 101: { // Unverified
            bool const active = f.unverified && !f.verified;
            if (active) {
                f.unverified = false;
            } else {
                f.unverified = true;
                f.verified = false;
            }
            break;
        }
        case 102: { // 40k+ Objects
            f.minObjects = (f.minObjects == 40000) ? 0 : 40000;
            if (m_minObjInput) {
                m_minObjInput->setString(f.minObjects > 0 ? std::to_string(f.minObjects) : "");
            }
            break;
        }
        case 103: { // Platformer
            f.platformer = !f.platformer;
            break;
        }
        case 104: { // Original (not a copy)
            f.copied = (f.copied == TriState::No) ? TriState::Any : TriState::No;
            break;
        }
    }
    refreshChips();
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onLengthChip(int tag) {
    if (auto* b = lengthForTag(tag)) *b = !*b;
    refreshChips();
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onStatusChip(int tag) {
    if (auto* b = statusForTag(tag)) *b = !*b;
    refreshChips();
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onFlagChip(int tag) {
    if (auto* t = flagForTag(tag)) {
        *t = static_cast<TriState>((static_cast<int>(*t) + 1) % 3);
    }
    refreshChips();
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onToggleSearchDesc() {
    state().searchDesc = !state().searchDesc;
    refreshChips();
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onToggleInvert() {
    state().invertMatch = !state().invertMatch;
    refreshChips();
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onCycleFolder() {
    if (m_folders.empty()) return;
    m_folderIndex = (m_folderIndex + 1) % static_cast<int>(m_folders.size());
    state().folder = m_folders[m_folderIndex];
    WeakRef<MyLevelFilterPopup> selfRef = this;
    Loader::get()->queueInMainThread([selfRef] {
        if (auto self = selfRef.lock()) self->rebuildFolderButton();
    });
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onCycleSort() {
    state().sort = nextSort(state().sort, 1);
    WeakRef<MyLevelFilterPopup> selfRef = this;
    Loader::get()->queueInMainThread([selfRef] {
        if (auto self = selfRef.lock()) self->rebuildSortButton();
    });
    if (m_previewMode) {
        m_previewPage = 0;
        rebuildPreviewList();
    }
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onToggleMode() {
    syncFromInputs();
    m_previewMode = !m_previewMode;
    m_previewPage = 0;
    WeakRef<MyLevelFilterPopup> selfRef = this;
    Loader::get()->queueInMainThread([selfRef] {
        if (auto self = selfRef.lock()) self->rebuildModeButton();
    });
    updateModeVisibility();
    refreshFooter();
}

void MyLevelFilterPopup::onSearchSubmit() {
    syncFromInputs();
    m_previewPage = 0;
    if (!m_previewMode) {
        m_previewMode = true;
        WeakRef<MyLevelFilterPopup> selfRef = this;
        Loader::get()->queueInMainThread([selfRef] {
            if (auto self = selfRef.lock()) self->rebuildModeButton();
        });
        updateModeVisibility();
    } else {
        rebuildPreviewList();
    }
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onNameInputChanged(std::string const& text) {
    state().nameQuery = text;
    if (m_previewMode) {
        m_previewPage = 0;
        rebuildPreviewList();
    }
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onNumericInputChanged(std::string const&) {
    syncFromInputs();
    if (m_previewMode) {
        m_previewPage = 0;
        rebuildPreviewList();
    }
    refreshChips();
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onReset() {
    reset();
    m_folderIndex = 0;
    m_previewPage = 0;

    if (m_nameInput) m_nameInput->setString("");
    if (m_songInput) m_songInput->setString("");
    if (m_minObjInput) m_minObjInput->setString("");
    if (m_maxObjInput) m_maxObjInput->setString("");
    if (m_minWorkInput) m_minWorkInput->setString("");

    WeakRef<MyLevelFilterPopup> selfRef = this;
    Loader::get()->queueInMainThread([selfRef] {
        if (auto self = selfRef.lock()) {
            self->rebuildSortButton();
            self->rebuildFolderButton();
        }
    });

    if (m_previewMode) rebuildPreviewList();
    refreshChips();
    refreshSummary();
    refreshFooter();
}

void MyLevelFilterPopup::onApply() {
    syncFromInputs();
    save();
    reloadBrowser();
    m_skipReloadOnClose = true;
    this->onClose(nullptr);
}

void MyLevelFilterPopup::onOpenLevel(GJGameLevel* level) {
    if (!level) return;
    Ref<GJGameLevel> target = level;
    if (auto* scene = EditLevelLayer::scene(target)) {
        syncFromInputs();
        save();
        m_skipReloadOnClose = true;
        this->onClose(nullptr);
        CCDirector::sharedDirector()->pushScene(CCTransitionFade::create(0.4f, scene));
    }
}

void MyLevelFilterPopup::syncFromInputs() {
    auto& f = state();
    if (m_nameInput) f.nameQuery = std::string(m_nameInput->getString());
    if (m_songInput) f.songID = std::string(m_songInput->getString());

    auto parseNonNeg = [](geode::TextInput* input) {
        if (!input) return 0;
        std::string const s = input->getString();
        if (s.empty()) return 0;
        return std::max(0, geode::utils::numFromString<int>(s).unwrapOr(0));
    };

    f.minObjects = parseNonNeg(m_minObjInput);
    f.maxObjects = parseNonNeg(m_maxObjInput);
    f.minWorkMinutes = parseNonNeg(m_minWorkInput);
}

void MyLevelFilterPopup::refreshChips() {
    bool const es = isSpanish();
    auto const& f = state();

    for (auto& [tag, chip] : m_presetChips) {
        bool active = false;
        switch (tag) {
            case 100: active = f.verified && !f.unverified && f.uploaded == TriState::No; break;
            case 101: active = f.unverified && !f.verified; break;
            case 102: active = f.minObjects == 40000; break;
            case 103: active = f.platformer; break;
            case 104: active = f.copied == TriState::No; break;
        }
        ui::setButtonSkin(chip, active ? ui::Btn::Cyan : ui::Btn::Gray);
    }

    for (auto& [tag, chip] : m_lengthChips) {
        auto* b = lengthForTag(tag);
        ui::setButtonSkin(chip, (b && *b) ? ui::Btn::Green : ui::Btn::Gray);
    }

    for (auto& [tag, chip] : m_statusChips) {
        auto* b = statusForTag(tag);
        ui::setButtonSkin(chip, (b && *b) ? ui::Btn::Green : ui::Btn::Gray);
    }

    for (auto& [tag, chip] : m_flagChips) {
        auto* t = flagForTag(tag);
        if (!t) continue;
        std::string label = flagBase(tag, es);
        ui::Btn skin = ui::Btn::Gray;
        if (*t == TriState::Yes) {
            label += es ? ": Si" : ": Yes";
            skin = ui::Btn::Green;
        } else if (*t == TriState::No) {
            label += ": No";
            skin = ui::Btn::Red;
        }
        setChipTextAndSkin(chip, label.c_str(), skin);
    }

    if (m_searchDescChip) {
        ui::setButtonSkin(m_searchDescChip, f.searchDesc ? ui::Btn::Green : ui::Btn::Gray);
    }
    if (m_invertChip) {
        ui::setButtonSkin(m_invertChip, f.invertMatch ? ui::Btn::Pink : ui::Btn::Gray);
    }
}

void MyLevelFilterPopup::refreshSummary() {
    auto* llm = LocalLevelManager::sharedState();
    auto* levels = llm ? llm->m_localLevels : nullptr;

    int const total = levels ? static_cast<int>(levels->count()) : 0;
    int shown = 0;
    int verifiedCount = 0;
    int coinsCount = 0;
    int platCount = 0;
    long long totalObjs = 0;

    if (levels) {
        bool const filterOn = anyActive();
        for (auto* level : CCArrayExt<GJGameLevel*>(levels)) {
            if (!level) continue;
            if (filterOn && !matches(level)) continue;
            ++shown;
            if (level->m_isVerified) ++verifiedCount;
            if (level->m_coins > 0) ++coinsCount;
            if (isPlatformerLevel(level)) ++platCount;
            totalObjs += std::max(0, level->m_objectCount.value());
        }
    }

    if (m_summaryIcon) {
        bool const active = anyActive() || anySort();
        m_summaryIcon->setColor(active ? kCPColor : kZeroColor);
        m_summaryIcon->setOpacity(active ? 255 : 185);
    }

    // Right stat chips laid out right-to-left from kListW - 10.f
    float rightLeftX = kListW - 10.f;
    if (m_statChips) {
        m_statChips->removeAllChildren();
        float x = kListW - 10.f;
        float constexpr midY = kSummaryH * 0.5f;

        struct StatChip {
            char const* frame;
            std::string text;
            bool dim;
        };
        int const clampedObjs = static_cast<int>(std::min<long long>(totalObjs, 2000000000LL));
        StatChip const chips[] = {
            {"GJ_hammerIcon_001.png", shortCount(clampedObjs), totalObjs == 0},
            {"GJ_moonsIcon_001.png", shortCount(platCount), platCount == 0},
            {"GJ_coinsIcon2_001.png", shortCount(coinsCount), coinsCount == 0},
            {"GJ_completesIcon_001.png", shortCount(verifiedCount), verifiedCount == 0},
        };

        for (auto const& chip : chips) {
            auto* countLbl = makeFontLabel(chip.text, "bigFont.fnt", 0.34f);
            countLbl->setAnchorPoint({1.f, 0.5f});
            countLbl->setPosition({x, midY});
            if (chip.dim) countLbl->setOpacity(150);
            m_statChips->addChild(countLbl);
            x -= countLbl->getScaledContentSize().width + 3.f;

            if (auto* icon = makeIcon(chip.frame, 13.f)) {
                float const w = icon->getScaledContentSize().width;
                icon->setPosition({x - w * 0.5f, midY});
                if (chip.dim) icon->setOpacity(150);
                m_statChips->addChild(icon);
                x -= w;
            }
            x -= 8.f;
        }
        rightLeftX = x + 4.f;
    }

    float const leftMaxW = std::max(60.f, rightLeftX - 36.f);

    if (m_matchCountLabel) {
        std::string const headline = anyActive()
            ? fmt::format("{} / {}", shown, total)
            : std::to_string(total);
        m_matchCountLabel->setString(headline.c_str());
        m_matchCountLabel->setScale(0.50f);
        ui::shrinkLabelToFit(m_matchCountLabel, leftMaxW);
    }

    if (m_summaryCaption) {
        bool const es = isSpanish();
        int const active = activeFilterCount();
        std::string const levelWord = shown == 1 ? (es ? "nivel" : "level") : (es ? "niveles" : "levels");
        std::string caption;
        if (active == 0) {
            caption = fmt::format("{} {} - {}", shown, levelWord, es ? "Sin filtros" : "No filters");
        } else {
            std::string const filterWord = active == 1 ? (es ? "filtro" : "filter") : (es ? "filtros" : "filters");
            caption = fmt::format("{} {} - {} {}", shown, levelWord, active, filterWord);
        }
        m_summaryCaption->setString(caption.c_str());
        m_summaryCaption->setScale(0.38f);
        ui::shrinkLabelToFit(m_summaryCaption, leftMaxW);
    }
}

void MyLevelFilterPopup::refreshFooter() {
    bool const es = isSpanish();
    bool const canReset = anyActive() || anySort() || state().searchDesc || state().invertMatch;
    setNativeButtonEnabled(m_resetBtn, canReset, ui::Btn::Red);

    if (!m_countLabel) return;

    auto kept = collectMatchingLevels();
    int const shown = static_cast<int>(kept.size());
    auto* llm = LocalLevelManager::sharedState();
    int const total = (llm && llm->m_localLevels) ? static_cast<int>(llm->m_localLevels->count()) : 0;

    std::string text;
    if (m_previewMode) {
        if (shown > 0) {
            int const from = m_previewPage * kPageSize + 1;
            int const to = std::min(shown, (m_previewPage + 1) * kPageSize);
            text = es
                ? fmt::format("{} a {} de {}", from, to, shown)
                : fmt::format("{} to {} of {}", from, to, shown);
        } else {
            text = es ? "0 coincidencias" : "0 matches";
        }
    } else {
        text = es
            ? fmt::format("{} de {} niveles", shown, total)
            : fmt::format("{} of {} levels", shown, total);
        if (anySort()) {
            text += fmt::format(" - {}", sortLabel(state().sort, es));
        }
    }

    float const leftEdgeOfReset = m_resetBtn
        ? (m_resetBtn->getPositionX() - m_resetBtn->getScaledContentSize().width * 0.5f)
        : (kLeftX + kListW);
    float const maxW = std::max(60.f, leftEdgeOfReset - (kLeftX + 4.f) - 10.f);
    m_countLabel->setString(text.c_str());
    m_countLabel->setScale(0.45f);
    ui::shrinkLabelToFit(m_countLabel, maxW);
}

void MyLevelFilterPopup::reloadBrowser() {
    auto* scene = CCDirector::sharedDirector()->getRunningScene();
    if (!scene) return;
    auto* browser = scene->getChildByType<LevelBrowserLayer>(0);
    if (!browser || !browser->m_searchObject) return;
    browser->m_searchObject->m_page = 0;
    browser->loadPage(browser->m_searchObject);
}

void MyLevelFilterPopup::onClose(CCObject* sender) {
    if (!m_skipReloadOnClose) {
        syncFromInputs();
        save();
    }
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_nameInput = nullptr;
    m_songInput = nullptr;
    m_minObjInput = nullptr;
    m_maxObjInput = nullptr;
    m_minWorkInput = nullptr;
    PaimonPopup::onClose(sender);
    if (!m_skipReloadOnClose) {
        reloadBrowser();
    }
}

MyLevelFilterPopup* MyLevelFilterPopup::create() {
    auto* ret = new MyLevelFilterPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

} // namespace paimon::editorfilters
