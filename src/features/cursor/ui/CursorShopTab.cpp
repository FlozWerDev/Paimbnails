#include "CursorShopTab.hpp"
#include "CursorShopDetailPopup.hpp"
#include "../services/CursorShopImages.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/Localization.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <algorithm>
#include <cctype>

using namespace geode::prelude;
using namespace cocos2d;
using namespace paimon::cursorshop;

namespace {

namespace kit = paimon::configkit;
using paimon::loc::tx;

constexpr float kCellWidth  = 138.f;
constexpr float kCellHeight = 67.f;
constexpr float kCellGap    = 6.f;
// cards per view; each drags a thumb download, so keep it low even when the request brings more.
constexpr int kPageSize = 18;
// max page crawl requests dispatched per deep search to avoid rate limiting remote cursor sources.
constexpr int kDeepSearchRequests = 12;

class ViewportClippedMenu : public CCMenu {
public:
    static ViewportClippedMenu* create(CCNode* viewportNode) {
        auto* ret = new ViewportClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewportNode;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (!touch || !m_viewport) return CCMenu::ccTouchBegan(touch, event);
        for (auto* n = m_viewport; n; n = n->getParent()) {
            if (!n->isVisible()) return false;
        }
        auto const sz = m_viewport->getContentSize();
        auto const bl = m_viewport->convertToWorldSpace({0.f, 0.f});
        auto const tr = m_viewport->convertToWorldSpace({sz.width, sz.height});
        float const minX = std::min(bl.x, tr.x);
        float const maxX = std::max(bl.x, tr.x);
        float const minY = std::min(bl.y, tr.y);
        float const maxY = std::max(bl.y, tr.y);
        auto const pt = touch->getLocation();
        if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
            return false;
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    CCNode* m_viewport = nullptr;
};

std::string toLower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string buildShopInfo() {
    return tx(
        "<cy>Tienda de cursores</c> - catalogos publicos de dos webs:\n\n"
        "<cg>RW-Designer</c>: sets completos de Windows (.cur/.ani). Cada cursor "
        "trae su rol, asi que <cj>Instalar set</c> rellena los estados solo.\n\n"
        "<cb>Custom-Cursor</c>: packs de dos piezas (flecha + puntero) en PNG.\n\n"
        "<cy>Buscar</c>: el cuadro filtra lo que ya esta en pantalla. Si no hay "
        "nada, sale un boton para rastrear mas paginas de la tienda.\n\n"
        "Toca una ficha para ver sus cursores, previsualizarlos y elegir a que "
        "estado va cada uno. Solo se descarga lo que instalas.",
        "<cy>Cursor Shop</c> - public catalogs from two sites:\n\n"
        "<cg>RW-Designer</c>: full Windows cursor sets (.cur/.ani). Each cursor "
        "tags its role, so <cj>Install set</c> fills in states automatically.\n\n"
        "<cb>Custom-Cursor</c>: two-piece packs (arrow + pointer) in PNG.\n\n"
        "<cy>Search</c>: the input filters what's currently on screen. If nothing "
        "matches, a button appears to scan more pages in the store.\n\n"
        "Tap an item to view its cursors, preview them, and pick which state "
        "each goes to. Only what you install is downloaded.");
}

} // namespace

CursorShopTab* CursorShopTab::create(CCSize size, std::function<void()> onInstalled) {
    auto ret = new CursorShopTab();
    ret->m_onInstalled = std::move(onInstalled);
    if (ret->initWithSize(size)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CursorShopTab::initWithSize(CCSize size) {
    if (!CCNode::init()) return false;
    this->setContentSize(size);

    m_categories[0] = ShopClient::builtinCategories(Store::RwDesigner);
    m_categories[1] = ShopClient::builtinCategories(Store::CustomCursor);

    buildChrome(size);
    applyStoreStyle();
    updateChrome();
    return true;
}

void CursorShopTab::onShown() {
    if (m_search) m_search->setEnabled(true);
    if (m_loading || m_scanning || !m_loadedKey.empty()) return;
    selectStore(m_store);
}

void CursorShopTab::onHidden() {
    if (m_search) {
        m_search->unfocus();
        m_search->setEnabled(false);
    }
}

void CursorShopTab::buildChrome(CCSize size) {
    float centerX = size.width / 2.f;

    auto* menu = paimon::ui::makeZeroMenu("cursor-shop-menu"_spr);
    this->addChild(menu, 10);

    // Zone 1: Top store & search bar (x=14..466, y=222..250, h=28)
    auto* topBarBg = paimon::ui::makeInset({452.f, 28.f}, 90);
    topBarBg->setPosition({14.f, 222.f});
    this->addChild(topBarBg, 0);

    auto* topBarBorder = NineSlice::create("GJ_square07.png");
    topBarBorder->setScaleMultiplier(0.45f);
    topBarBorder->setAnchorPoint({0.f, 0.f});
    topBarBorder->setContentSize({452.f, 28.f});
    topBarBorder->setPosition({14.f, 222.f});
    topBarBorder->setOpacity(125);
    this->addChild(topBarBorder, 2);

    float const storeRowY = 236.f;
    char const* labels[] = {"RW-Designer", "Custom-Cursor"};
    for (int i = 0; i < kStoreCount; ++i) {
        auto* button = paimon::ui::makeButton(
            labels[i], [this] {}, paimon::ui::Btn::Gray, 94.f, 0.52f, "goldFont.fnt");
        button->setTarget(this, menu_selector(CursorShopTab::onStoreButton));
        button->setTag(i);
        button->setPosition({66.f + i * 99.f, storeRowY});
        menu->addChild(button);
        m_storeButtons[i] = button;
    }

    m_search = TextInput::create(205.f, tx("Buscar cursores...", "Search cursors..."), "chatFont.fnt");
    m_search->setMaxCharCount(24);
    m_search->setAlignment(Label::Alignment::Left);
    m_search->setScale(0.78f);
    m_search->setPosition({316.f, storeRowY});
    m_search->setCallback([this](std::string const& text) {
        stopDeepSearch();
        m_query = toLower(text);
        m_localPage = 0;

        // clearing search returns to the previous category.
        if (m_query.empty() && m_searchResults) {
            m_searchResults = false;
            m_loadedKey.clear();
            requestPage(0);
            return;
        }
        applyFilter();
        rebuildGrid();
        updateChrome();
    });
    this->addChild(m_search, 5);

    if (auto* clearBtn = paimon::ui::makeFrameButton("GJ_deleteIcon_001.png", 0.36f, [this] {
        stopDeepSearch();
        if (m_search) m_search->setString("");
        m_query.clear();
        m_localPage = 0;
        if (m_searchResults) {
            m_searchResults = false;
            m_loadedKey.clear();
            requestPage(0);
            return;
        }
        applyFilter();
        rebuildGrid();
        updateChrome();
    })) {
        clearBtn->setPosition({386.f, storeRowY});
        clearBtn->setVisible(false);
        clearBtn->setEnabled(false);
        menu->addChild(clearBtn, 12);
        m_clearSearchBtn = clearBtn;
    }

    if (auto* findBtn = paimon::ui::makeFrameButton("gj_findBtn_001.png", 0.54f, [this] {
        startSearch();
    })) {
        findBtn->setPosition({414.f, storeRowY});
        menu->addChild(findBtn);
        m_findButton = findBtn;
    } else {
        auto* fb = paimon::ui::makeButton(
            tx("Ir", "Go"), [this] { startSearch(); },
            paimon::ui::Btn::Green, 28.f, 0.45f, "goldFont.fnt");
        fb->setPosition({414.f, storeRowY});
        menu->addChild(fb);
        m_findButton = fb;
    }

    if (auto* info = paimon::ui::makeInfoButton(
            tx("Tienda de Cursores", "Cursor Shop"), buildShopInfo(), 0.48f)) {
        info->setPosition({446.f, storeRowY});
        menu->addChild(info);
    }

    // Zone 2: Category ribbon (x=14..466, y=196..218, h=22)
    auto* catBg = paimon::ui::makeInset({452.f, 22.f}, 75);
    catBg->setPosition({14.f, 196.f});
    this->addChild(catBg, 0);

    float const categoryRowY = 207.f;
    if (auto* prevBtn = paimon::ui::makeFrameButton("GJ_arrow_02_001.png", 0.40f,
            [this] { onCategoryPrev(nullptr); })) {
        prevBtn->setPosition({centerX - 115.f, categoryRowY});
        menu->addChild(prevBtn);
    }
    if (auto* nextBtn = paimon::ui::makeFrameButton("GJ_arrow_02_001.png", 0.40f,
            [this] { onCategoryNext(nullptr); })) {
        if (auto* img = typeinfo_cast<CCSprite*>(nextBtn->getNormalImage())) img->setFlipX(true);
        nextBtn->setPosition({centerX + 115.f, categoryRowY});
        menu->addChild(nextBtn);
    }

    m_categoryLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_categoryLabel->limitLabelWidth(200.f, 0.48f, 0.15f);
    m_categoryLabel->setPosition({centerX, categoryRowY});
    this->addChild(m_categoryLabel, 5);

    m_creditLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_creditLabel->setColor(paimon::ui::palette::dim);
    m_creditLabel->setAnchorPoint({1.f, 0.5f});
    m_creditLabel->setPosition({size.width - 22.f, categoryRowY});
    this->addChild(m_creditLabel, 5);

    // Zone 3: Framed native catalog well (x=14..466, y=40..192, h=152)
    constexpr float kWellX = 14.f;
    constexpr float kWellY = 40.f;
    constexpr float kWellW = 452.f;
    constexpr float kWellH = 152.f;
    float const gridMidY = kWellY + kWellH * 0.5f;

    auto* backdrop = paimon::ui::makeInset({kWellW, kWellH}, 115);
    backdrop->setPosition({kWellX, kWellY});
    this->addChild(backdrop, 0);

    auto* wellBorder = NineSlice::create("GJ_square07.png");
    wellBorder->setScaleMultiplier(0.5f);
    wellBorder->setAnchorPoint({0.f, 0.f});
    wellBorder->setContentSize({kWellW, kWellH});
    wellBorder->setPosition({kWellX, kWellY});
    wellBorder->setOpacity(140);
    this->addChild(wellBorder, 4);

    m_grid = ScrollLayer::create({436.f, 144.f});
    if (m_grid) m_grid->setAnchorPoint({0.f, 0.f});
    m_grid->setPosition({18.f, 44.f});
    this->addChild(m_grid, 2);

    if (auto* sb = geode::Scrollbar::create(m_grid)) {
        sb->setPosition({460.f, gridMidY});
        this->addChild(sb, 5);
    }

    m_spinner = geode::LoadingSpinner::create(26.f);
    if (m_spinner) {
        m_spinner->setPosition({centerX, gridMidY + 18.f});
        m_spinner->setVisible(false);
        this->addChild(m_spinner, 5);
    }

    m_overlayLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_overlayLabel->setScale(0.32f);
    m_overlayLabel->setAlignment(kCCTextAlignmentCenter);
    m_overlayLabel->setPosition({centerX, gridMidY - 8.f});
    this->addChild(m_overlayLabel, 5);

    m_overlayButton = paimon::ui::makeButton(
        tx("Buscar en la tienda", "Search store"),
        [this] { onOverlayAction(nullptr); },
        paimon::ui::Btn::Green, 130.f, 0.56f, "goldFont.fnt");
    m_overlayButton->setPosition({centerX, gridMidY - 36.f});
    m_overlayButton->setVisible(false);
    m_overlayButton->setEnabled(false);
    menu->addChild(m_overlayButton);

    // Zone 4: Bottom status & pagination bar (x=14..466, y=10..34, h=24)
    auto* footerBg = paimon::ui::makeInset({452.f, 24.f}, 90);
    footerBg->setPosition({14.f, 10.f});
    this->addChild(footerBg, 0);

    float const pagerY = 22.f;
    if (auto* prevBtn = paimon::ui::makeFrameButton("GJ_arrow_03_001.png", 0.44f,
            [this] { onPagePrev(nullptr); })) {
        prevBtn->setPosition({centerX - 50.f, pagerY});
        menu->addChild(prevBtn);
        m_prevPageBtn = prevBtn;
    }
    if (auto* nextBtn = paimon::ui::makeFrameButton("GJ_arrow_03_001.png", 0.44f,
            [this] { onPageNext(nullptr); })) {
        if (auto* img = typeinfo_cast<CCSprite*>(nextBtn->getNormalImage())) img->setFlipX(true);
        nextBtn->setPosition({centerX + 50.f, pagerY});
        menu->addChild(nextBtn);
        m_nextPageBtn = nextBtn;
    }

    m_searchButton = paimon::ui::makeButton(
        tx("Buscar web", "Web search"),
        [this] { onOverlayAction(nullptr); },
        paimon::ui::Btn::Green, 88.f, 0.48f, "goldFont.fnt");
    m_searchButton->setPosition({414.f, pagerY});
    m_searchButton->setVisible(false);
    m_searchButton->setEnabled(false);
    menu->addChild(m_searchButton);

    m_pageLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_pageLabel->setScale(0.46f);
    m_pageLabel->setPosition({centerX, pagerY});
    this->addChild(m_pageLabel, 5);

    m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
    m_statusLabel->setScale(0.42f);
    m_statusLabel->setColor(paimon::ui::palette::muted);
    m_statusLabel->setAnchorPoint({0.f, 0.5f});
    m_statusLabel->setPosition({22.f, pagerY});
    this->addChild(m_statusLabel, 5);
}

Category const& CursorShopTab::currentCategory() const {
    static Category const empty{};
    if (m_searchResults) return m_searchCategory;
    auto const& list = m_categories[storeIndex()];
    if (list.empty()) return empty;
    int index = std::clamp(m_categoryIdx[storeIndex()], 0, static_cast<int>(list.size()) - 1);
    return list[index];
}

std::string CursorShopTab::listingKey() const {
    auto const& category = currentCategory();
    if (category.paged) {
        return fmt::format("{}|{}|{}", storeIndex(), category.id, m_serverPage);
    }
    return fmt::format("{}|{}", storeIndex(), category.id);
}

int CursorShopTab::localPagesPerFetch() const {
    auto const& category = currentCategory();
    if (m_searchResults || !category.paged || category.fetchSize <= 0) return 1;
    return std::max(1, (category.fetchSize + kPageSize - 1) / kPageSize);
}

int CursorShopTab::localPageCount() const {
    int pages = (static_cast<int>(m_filtered.size()) + kPageSize - 1) / kPageSize;
    return std::max(1, pages);
}

void CursorShopTab::applyStoreStyle() {
    for (int i = 0; i < kStoreCount; ++i) {
        auto* btn = m_storeButtons[i];
        if (!btn) continue;
        bool const active = i == storeIndex();
        float const baseScale = btn->m_baseScale;
        auto const activeSkin = (i == static_cast<int>(Store::RwDesigner))
            ? paimon::ui::Btn::Green
            : paimon::ui::Btn::Cyan;
        paimon::ui::setButtonSkin(btn, active ? activeSkin : paimon::ui::Btn::Gray);
        btn->updateSprite();
        btn->setScale(baseScale);
        btn->m_baseScale = baseScale;
        btn->setOpacity(active ? 255 : 210);
    }
    if (m_creditLabel) {
        m_creditLabel->setString(ShopClient::storeCredit(m_store));
        m_creditLabel->limitLabelWidth(92.f, 0.36f, 0.12f);
    }
}

void CursorShopTab::selectStore(Store store) {
    m_store = store;
    applyStoreStyle();
    ensureCategories();
    m_serverPage = 0;
    m_localPage = 0;
    m_pendingLocalPage = 0;
    m_searchResults = false;
    m_loadedKey.clear();
    requestPage(0);
}

void CursorShopTab::ensureCategories() {
    // custom-cursor recents load once per session; a failure retries next time.
    if (m_store != Store::CustomCursor) return;
    static bool loaded = false;
    if (loaded) return;

    WeakRef<CursorShopTab> self = this;
    ShopClient::fetchCategories(Store::CustomCursor, [self](std::vector<Category> categories) {
        auto locked = self.lock();
        if (!locked) return;
        auto* tab = static_cast<CursorShopTab*>(locked.data());
        if (!tab->m_alive || categories.empty()) return;
        if (categories.size() > ShopClient::builtinCategories(Store::CustomCursor).size()) {
            loaded = true;
        }

        auto current = tab->currentCategory().id;
        tab->m_categories[static_cast<int>(Store::CustomCursor)] = std::move(categories);

        auto const& list = tab->m_categories[static_cast<int>(Store::CustomCursor)];
        auto at = std::find_if(list.begin(), list.end(),
            [&](Category const& c) { return c.id == current; });
        tab->m_categoryIdx[static_cast<int>(Store::CustomCursor)] =
            at == list.end() ? 0 : static_cast<int>(at - list.begin());
        tab->updateChrome();
    });
}

void CursorShopTab::requestPage(int serverPage) {
    auto const& category = currentCategory();
    if (category.id.empty()) return;

    if (category.paged) {
        m_serverPage = std::max(0, serverPage);
        fetchListing();
        return;
    }

    if (m_loadedKey == listingKey()) {
        m_localPage = std::clamp(m_localPage, 0, localPageCount() - 1);
        rebuildGrid();
        updateChrome();
        return;
    }

    m_serverPage = 0;
    fetchListing();
}

void CursorShopTab::fetchListing() {
    if (m_loading) return;
    m_loading = true;

    ShopImages::get().forgetFailures();
    m_items.clear();
    m_filtered.clear();
    m_localPage = 0;
    rebuildGrid();
    setOverlay(tx("Cargando catalogo...", "Loading catalog..."), kit::kValueColor);
    setOverlayAction("", false);
    updateChrome();

    auto store = m_store;
    auto category = currentCategory();
    auto page = m_serverPage;
    auto key = listingKey();

    WeakRef<CursorShopTab> self = this;
    ShopClient::fetchListing(store, category, page,
                             [self, key](Result<ListingPage> res) {
        auto locked = self.lock();
        if (!locked) return;
        auto* tab = static_cast<CursorShopTab*>(locked.data());
        if (!tab->m_alive) return;

        tab->m_loading = false;

        // user may have switched store/category while loading.
        if (key != tab->listingKey()) return;

        if (!res) {
            tab->setOverlay(
                fmt::format(fmt::runtime(tx("{}\nToca otra categoria para reintentar.",
                                            "{}\nTap another category to retry.")),
                            res.unwrapErr()),
                ccc3(255, 130, 130));
            tab->updateChrome();
            return;
        }

        auto listing = res.unwrap();
        tab->m_items = std::move(listing.items);
        tab->m_serverPageCount = std::max(1, listing.pageCount);
        tab->m_loadedKey = key;
        tab->applyFilter();
        // stepping back a page enters at the block end.
        tab->m_localPage = tab->m_pendingLocalPage < 0
            ? tab->localPageCount() - 1
            : std::clamp(tab->m_pendingLocalPage, 0, tab->localPageCount() - 1);
        tab->m_pendingLocalPage = 0;
        tab->rebuildGrid();
        tab->updateChrome();
    });
}

bool CursorShopTab::matchesQuery(Listing const& item) const {
    if (m_query.empty()) return true;
    return toLower(item.name).find(m_query) != std::string::npos
        || toLower(item.author).find(m_query) != std::string::npos;
}

void CursorShopTab::applyFilter() {
    m_filtered.clear();
    m_filtered.reserve(m_items.size());
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        if (matchesQuery(m_items[i])) m_filtered.push_back(i);
    }
    m_localPage = std::clamp(m_localPage, 0, localPageCount() - 1);
}

void CursorShopTab::rebuildGrid() {
    if (!m_grid || !m_grid->m_contentLayer) return;

    auto* layer = m_grid->m_contentLayer;
    layer->removeAllChildren();

    int first = m_localPage * kPageSize;
    int last = std::min(first + kPageSize, static_cast<int>(m_filtered.size()));
    int visible = std::max(0, last - first);

    auto viewSize = m_grid->getContentSize();
    // same split rowlayout does; shorting it left ghost rows and shifted content.
    int columns = std::max(1, static_cast<int>((viewSize.width + kCellGap) / (kCellWidth + kCellGap)));
    int rows = (visible + columns - 1) / columns;
    float gridHeight = std::max(viewSize.height, rows * (kCellHeight + kCellGap) + kCellGap);
    layer->setContentSize({viewSize.width, gridHeight});

    if (visible == 0) {
        // stepdeepsearch owns the message while scanning.
        if (!m_scanning && !m_loading && !m_items.empty()) {
            setOverlay(tx("Nada coincide en esta pagina.", "Nothing matches on this page."), kit::kDescColor);
            setOverlayAction(tx("Buscar en la tienda", "Search store"), !m_query.empty());
        }
        m_grid->scrollToTop();
        m_gridScrollTargetSet = false;
        return;
    }
    if (!m_scanning) {
        setOverlay("", kit::kDescColor);
        setOverlayAction("", false);
    }

    auto* holder = CCNode::create();
    holder->setContentSize({viewSize.width, gridHeight});
    holder->setLayout(
        RowLayout::create()
            ->setGap(kCellGap)
            ->setGrowCrossAxis(true)
            ->setCrossAxisOverflow(false)
            ->setAutoScale(false)
            ->setAxisAlignment(AxisAlignment::Center)
            ->setCrossAxisAlignment(AxisAlignment::End)
    );
    layer->addChild(holder);

    ccColor3B const storeAccent = (m_store == Store::RwDesigner)
        ? ccColor3B{120, 235, 160}
        : ccColor3B{110, 210, 255};

    for (int slot = first; slot < last; ++slot) {
        int index = m_filtered[slot];
        auto const& item = m_items[index];

        auto* cell = CCNode::create();
        cell->setContentSize({kCellWidth, kCellHeight});
        cell->setAnchorPoint({0.5f, 0.5f});
        holder->addChild(cell);

        auto* bg = NineSlice::create("GJ_square05.png");
        bg->setScaleMultiplier(0.45f);
        bg->setAnchorPoint({0.f, 0.f});
        bg->setContentSize({kCellWidth, kCellHeight});
        bg->setPosition({0.f, 0.f});
        cell->addChild(bg, 0);

        auto* border = NineSlice::create("GJ_square07.png");
        border->setScaleMultiplier(0.45f);
        border->setAnchorPoint({0.f, 0.f});
        border->setContentSize({kCellWidth, kCellHeight});
        border->setPosition({0.f, 0.f});
        border->setColor(storeAccent);
        border->setOpacity(125);
        cell->addChild(border, 4);

        // Left preview well with light-neutral contrast so both dark and light cursors read clearly.
        constexpr float kWellSizeW = 52.f;
        constexpr float kWellSizeH = 55.f;
        auto* previewBg = paimon::ui::makeInset({kWellSizeW, kWellSizeH}, 75, {190, 200, 215});
        previewBg->setPosition({6.f, 6.f});
        cell->addChild(previewBg, 1);

        auto* previewBorder = NineSlice::create("GJ_square07.png");
        previewBorder->setScaleMultiplier(0.35f);
        previewBorder->setAnchorPoint({0.f, 0.f});
        previewBorder->setContentSize({kWellSizeW, kWellSizeH});
        previewBorder->setPosition({6.f, 6.f});
        previewBorder->setOpacity(130);
        cell->addChild(previewBorder, 3);

        auto* thumbSlot = CCNode::create();
        thumbSlot->setContentSize({kWellSizeW, kWellSizeH});
        thumbSlot->setPosition({6.f, 6.f});
        cell->addChild(thumbSlot, 2);
        mountThumb(thumbSlot, item.thumbUrl, kWellSizeW - 8.f, kWellSizeH - 8.f);

        if (item.animated) {
            auto* aniPill = paimon::ui::makeInset({22.f, 11.f}, 160);
            aniPill->setPosition({7.f, 49.f});
            cell->addChild(aniPill, 3);

            auto* badge = CCLabelBMFont::create("ANI", "bigFont.fnt");
            badge->setScale(0.18f);
            badge->setColor({255, 110, 110});
            badge->setPosition({18.f, 54.5f});
            cell->addChild(badge, 4);
        }

        // Right column: wrapped 2-line title, native divider, metadata pill + Open cue.
        constexpr float kRightX = 64.f;
        constexpr float kRightW = kCellWidth - kRightX - 6.f; // 68
        constexpr float kTitleBaseScale = 0.23f;
        auto* name = CCLabelBMFont::create(
            item.name.c_str(), "bigFont.fnt", kRightW / kTitleBaseScale, kCCTextAlignmentLeft);
        name->setScale(kTitleBaseScale);
        float const scaledH = name->getContentSize().height * kTitleBaseScale;
        if (scaledH > 29.f && scaledH > 0.f) {
            name->setScale(kTitleBaseScale * (29.f / scaledH));
        }
        float const scaledW = name->getContentSize().width * name->getScale();
        if (scaledW > kRightW && scaledW > 0.f) {
            name->setScale(name->getScale() * (kRightW / scaledW));
        }
        name->setAnchorPoint({0.f, 1.f});
        name->setPosition({kRightX, 60.f});
        cell->addChild(name, 3);

        auto* cardDiv = paimon::ui::makeDivider(kRightW - 2.f, paimon::ui::palette::gold, 85);
        cardDiv->setPosition({kRightX + kRightW * 0.5f, 26.f});
        cell->addChild(cardDiv, 3);

        if (!item.extra.empty()) {
            auto* extraPill = paimon::ui::makeInset({36.f, 13.f}, 125);
            extraPill->setPosition({kRightX, 7.5f});
            cell->addChild(extraPill, 2);

            auto* extra = CCLabelBMFont::create(item.extra.c_str(), "bigFont.fnt");
            extra->limitLabelWidth(32.f, 0.19f, 0.10f);
            extra->setColor(paimon::ui::palette::gold);
            extra->setPosition({kRightX + 18.f, 14.f});
            cell->addChild(extra, 3);
        }

        auto* openCue = CCLabelBMFont::create(tx("Ver >", "Open >"), "bigFont.fnt");
        openCue->setScale(0.18f);
        openCue->setColor(paimon::ui::palette::gold);
        openCue->setAnchorPoint({1.f, 0.5f});
        openCue->setPosition({kCellWidth - 6.f, 14.f});
        cell->addChild(openCue, 3);

        auto* cellMenu = ViewportClippedMenu::create(m_grid);
        cellMenu->setPosition({0.f, 0.f});
        cellMenu->setContentSize({kCellWidth, kCellHeight});
        cell->addChild(cellMenu, 5);

        auto* hit = CCNode::create();
        hit->setContentSize({kCellWidth, kCellHeight});
        auto* button = CCMenuItemSpriteExtra::create(
            hit, this, menu_selector(CursorShopTab::onCard));
        button->setContentSize({kCellWidth, kCellHeight});
        button->setPosition({kCellWidth / 2.f, kCellHeight / 2.f});
        button->setTag(index);
        cellMenu->addChild(button);
    }

    holder->updateLayout();
    m_grid->scrollToTop();
    m_gridScrollTargetSet = false;
}

void CursorShopTab::updateChrome() {
    auto const& category = currentCategory();

    if (m_categoryLabel) {
        m_categoryLabel->setString(category.name.empty() ? "-" : category.name.c_str());
        m_categoryLabel->limitLabelWidth(200.f, 0.48f, 0.15f);
    }

    int const perFetch = localPagesPerFetch();
    int const page = m_serverPage * perFetch + m_localPage + 1;
    int const total = std::max(page, (m_searchResults || !category.paged)
        ? localPageCount()
        : m_serverPageCount * perFetch);

    if (m_pageLabel) {
        m_pageLabel->setString(fmt::format(fmt::runtime(tx("Pag {}/{}", "Page {}/{}")), page, total).c_str());
        m_pageLabel->limitLabelWidth(76.f, 0.46f, 0.15f);
    }

    bool const canPrev = !m_loading && !m_scanning
        && (m_localPage > 0 || (!m_searchResults && category.paged && m_serverPage > 0));
    bool const canNext = !m_loading && !m_scanning
        && ((m_localPage + 1 < localPageCount())
            || (!m_searchResults && category.paged && m_serverPage + 1 < m_serverPageCount));
    if (m_prevPageBtn) {
        m_prevPageBtn->setEnabled(canPrev);
        m_prevPageBtn->setOpacity(canPrev ? 255 : 85);
    }
    if (m_nextPageBtn) {
        m_nextPageBtn->setEnabled(canNext);
        m_nextPageBtn->setOpacity(canNext ? 255 : 85);
    }

    if (m_clearSearchBtn) {
        bool const hasQuery = !m_query.empty();
        m_clearSearchBtn->setVisible(hasQuery);
        m_clearSearchBtn->setEnabled(hasQuery);
    }
    if (m_spinner) {
        m_spinner->setVisible(m_loading || m_scanning);
    }

    if (m_statusLabel) {
        if (m_loading) {
            m_statusLabel->setString(tx("Cargando...", "Loading..."));
        } else if (m_scanning) {
            m_statusLabel->setString(tx("Buscando...", "Searching..."));
        } else if (m_filtered.empty()) {
            m_statusLabel->setString("");
        } else {
            int first = m_localPage * kPageSize + 1;
            int last = std::min<int>((m_localPage + 1) * kPageSize,
                                     static_cast<int>(m_filtered.size()));
            m_statusLabel->setString(
                fmt::format(fmt::runtime(tx("{}-{} de {}", "{}-{} of {}")), first, last, m_filtered.size()).c_str());
        }
    }

    if (m_searchButton) {
        bool offer = !m_query.empty() && !m_searchResults && !m_scanning && !m_loading;
        m_searchButton->setVisible(offer);
        m_searchButton->setEnabled(offer);
    }
}

void CursorShopTab::setOverlay(std::string const& text, ccColor3B color) {
    if (!m_overlayLabel) return;
    m_overlayLabel->setString(text.c_str());
    m_overlayLabel->setColor(color);
    m_overlayLabel->setVisible(!text.empty());
}

void CursorShopTab::setOverlayAction(char const* label, bool visible) {
    if (!m_overlayButton) return;
    if (visible && label && *label) {
        if (auto* bs = typeinfo_cast<ButtonSprite*>(m_overlayButton->getNormalImage())) {
            float const baseScale = m_overlayButton->m_baseScale;
            bs->setString(label);
            if (bs->m_label) {
                float const inner = std::max(8.f, bs->getContentSize().width - 14.f);
                bs->m_label->limitLabelWidth(inner, bs->m_scale, 0.1f);
            }
            m_overlayButton->updateSprite();
            m_overlayButton->setScale(baseScale);
            m_overlayButton->m_baseScale = baseScale;
        }
    }
    m_overlayButton->setVisible(visible);
    m_overlayButton->setEnabled(visible);
}

std::vector<CursorShopTab::ScanTarget> CursorShopTab::buildScanTargets() const {
    std::vector<ScanTarget> targets;
    auto const& category = currentCategory();

    // rw-designer catalog is one long list; scan its top-rated first pages.
    if (category.paged) {
        int pages = std::min(kDeepSearchRequests, std::max(1, m_serverPageCount));
        for (int i = 0; i < pages; ++i) targets.push_back({category, i});
        return targets;
    }

    // custom-cursor serves each collection whole, so walk collections.
    for (auto const& other : m_categories[storeIndex()]) {
        if (static_cast<int>(targets.size()) >= kDeepSearchRequests) break;
        targets.push_back({other, 0});
    }
    return targets;
}

void CursorShopTab::startDeepSearch() {
    if (m_query.empty() || m_scanning || m_loading) return;

    m_scanTargets = buildScanTargets();
    if (m_scanTargets.empty()) return;

    m_scanIndex = 0;
    m_scanning = true;
    m_searchCategory = ShopClient::searchCategory(m_store, m_query);
    m_searchResults = true;
    // leaving search must reload the category.
    m_loadedKey.clear();
    ShopImages::get().forgetFailures();
    m_items.clear();
    m_filtered.clear();
    m_localPage = 0;
    m_serverPage = 0;
    rebuildGrid();
    stepDeepSearch();
}

void CursorShopTab::stepDeepSearch() {
    if (!m_scanning) return;
    if (m_scanIndex >= m_scanTargets.size()) {
        finishDeepSearch();
        return;
    }

    setOverlay(fmt::format(fmt::runtime(tx("Buscando \"{}\"...\n{}/{} paginas  -  {} encontradas",
                                           "Searching \"{}\"...\n{}/{} pages  -  {} found")),
                           m_query, m_scanIndex, m_scanTargets.size(), m_filtered.size()),
               kit::kValueColor);
    setOverlayAction(tx("Parar", "Stop"), true);
    updateChrome();

    auto target = m_scanTargets[m_scanIndex];
    auto store = m_store;

    WeakRef<CursorShopTab> self = this;
    ShopClient::fetchListing(store, target.category, target.page,
                             [self](Result<ListingPage> res) {
        auto locked = self.lock();
        if (!locked) return;
        auto* tab = static_cast<CursorShopTab*>(locked.data());
        if (!tab->m_alive || !tab->m_scanning) return;

        if (res) {
            for (auto& item : res.unwrap().items) {
                if (!tab->matchesQuery(item)) continue;
                bool known = std::any_of(tab->m_items.begin(), tab->m_items.end(),
                    [&](Listing const& other) { return other.id == item.id; });
                if (known) continue;
                tab->m_items.push_back(std::move(item));
            }
            // build the grid at the end so progress never paints over cards.
            tab->applyFilter();
        }

        ++tab->m_scanIndex;
        tab->stepDeepSearch();
    });
}

void CursorShopTab::finishDeepSearch() {
    m_scanning = false;
    applyFilter();
    rebuildGrid();

    if (m_filtered.empty()) {
        setOverlay(fmt::format(fmt::runtime(tx("Sin resultados para \"{}\".\nPrueba otra palabra u otra categoria.",
                                               "No results for \"{}\".\nTry another word or category.")),
                               m_query), kit::kDescColor);
        setOverlayAction("", false);
    }
    updateChrome();
}

void CursorShopTab::stopDeepSearch() {
    if (!m_scanning) return;
    m_scanning = false;
    setOverlayAction("", false);
}

void CursorShopTab::onOverlayAction(CCObject*) {
    if (m_scanning) {
        stopDeepSearch();
        finishDeepSearch();
        return;
    }
    startSearch();
}

void CursorShopTab::startSearch() {
    if (m_query.empty() || m_loading || m_scanning) return;

    // custom-cursor search is blocked, so crawl there.
    if (!ShopClient::supportsSearch(m_store)) {
        startDeepSearch();
        return;
    }

    m_searchCategory = ShopClient::searchCategory(m_store, m_query);
    m_searchResults = true;
    m_serverPage = 0;
    m_localPage = 0;
    m_pendingLocalPage = 0;
    m_loadedKey.clear();
    requestPage(0);
}

void CursorShopTab::onStoreButton(CCObject* sender) {
    auto* button = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!button) return;
    auto store = static_cast<Store>(std::clamp(button->getTag(), 0, kStoreCount - 1));
    if (store == m_store) return;

    stopDeepSearch();
    if (m_search) m_search->setString("");
    m_query.clear();
    selectStore(store);
}

void CursorShopTab::onCategoryPrev(CCObject*) {
    auto const& list = m_categories[storeIndex()];
    if (list.empty()) return;
    stopDeepSearch();
    m_searchResults = false;
    int count = static_cast<int>(list.size());
    m_categoryIdx[storeIndex()] = (m_categoryIdx[storeIndex()] + count - 1) % count;
    m_loadedKey.clear();
    m_pendingLocalPage = 0;
    requestPage(0);
    updateChrome();
}

void CursorShopTab::onCategoryNext(CCObject*) {
    auto const& list = m_categories[storeIndex()];
    if (list.empty()) return;
    stopDeepSearch();
    m_searchResults = false;
    int count = static_cast<int>(list.size());
    m_categoryIdx[storeIndex()] = (m_categoryIdx[storeIndex()] + 1) % count;
    m_loadedKey.clear();
    m_pendingLocalPage = 0;
    requestPage(0);
    updateChrome();
}

void CursorShopTab::onPagePrev(CCObject*) {
    if (m_loading || m_scanning) return;

    if (m_localPage > 0) {
        --m_localPage;
        rebuildGrid();
        updateChrome();
        return;
    }
    if (!m_searchResults && currentCategory().paged && m_serverPage > 0) {
        m_pendingLocalPage = -1;
        requestPage(m_serverPage - 1);
    }
}

void CursorShopTab::onPageNext(CCObject*) {
    if (m_loading || m_scanning) return;

    if (m_localPage + 1 < localPageCount()) {
        ++m_localPage;
        rebuildGrid();
        updateChrome();
        return;
    }
    if (!m_searchResults && currentCategory().paged && m_serverPage + 1 < m_serverPageCount) {
        m_pendingLocalPage = 0;
        requestPage(m_serverPage + 1);
    }
}

void CursorShopTab::onCard(CCObject* sender) {
    auto* button = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!button) return;
    int index = button->getTag();
    if (index < 0 || index >= static_cast<int>(m_items.size())) return;

    auto callback = m_onInstalled;
    if (auto* popup = CursorShopDetailPopup::create(m_items[index], callback)) {
        popup->show();
    }
}

void CursorShopTab::handleScrollWheel(float x, float y) {
    kit::queueWheelScroll(m_grid, x, y, m_gridScrollTargetY, m_gridScrollTargetSet);
}

void CursorShopTab::stepScroll(float dt) {
    kit::stepWheelScroll(m_grid, m_gridScrollTargetY, m_gridScrollTargetSet, dt);
}

void CursorShopTab::shutdown() {
    m_alive = false;
    m_scanning = false;
    if (m_search) {
        m_search->unfocus();
        m_search->setEnabled(false);
    }
    paimon::ui::detachGeodeTextInput(m_search);
    m_search = nullptr;
    ShopImages::get().clear();
}
