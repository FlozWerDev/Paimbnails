#include "CommunityShopLayer.hpp"
#include "CommunityBasePopup.hpp"
#include "CommunityItemPopup.hpp"
#include "CommunityWidgets.hpp"
#include "../services/CommunityClient.hpp"
#include "../services/CommunityItems.hpp"
#include "../../global-icon/GlobalIconTypes.hpp"
#include "../../paimon-shop/data/ShopPreset.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../layers/PaimonHubLayer.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/ui/NineSlice.hpp>
#include <array>
#include <memory>

using namespace geode::prelude;

namespace paimon::community {

namespace {
constexpr int kPageSize = 4;
constexpr float kSideGutter = 34.f;
constexpr std::array<char const*, 4> kTypes = {"presets", "gradients", "icons", "backgrounds"};
constexpr std::array<char const*, 3> kSorts = {"new", "popular", "top"};
constexpr ccColor3B kSceneTint{58, 28, 96};

void enable(CCMenuItemSpriteExtra* button, bool on) {
    if (!button) return;
    button->setEnabled(on);
    button->setOpacity(on ? 255 : 75);
}

char const* sortLabel(std::string const& sort) {
    if (sort == "popular") return tx("Populares", "Most downloaded");
    if (sort == "top") return tx("Top", "Top rated");
    return tx("Nuevos", "Newest");
}

char const* tabIconFrame(std::string const& id) {
    if (id == "gradients") return "GJ_colorBtn_001.png";
    if (id == "icons") return "GJ_extendedIcon_001.png";
    if (id == "backgrounds") return "GJ_sMagicIcon_001.png";
    return "GJ_starsIcon_001.png";
}

ccColor3B typeAccent(std::string const& type) {
    if (type == "gradients") return paimon::ui::palette::violet;
    if (type == "icons") return paimon::ui::palette::gold;
    if (type == "backgrounds") return paimon::ui::palette::success;
    return paimon::ui::palette::info;
}

std::string cardTag(matjson::Value const& item, std::string const& type) {
    if (type == "presets") {
        auto category = shop::parseCategory(item["category"].asString().unwrapOr(""));
        return category ? shop::categoryName(category.unwrap()) : "";
    }
    if (type == "gradients" || type == "icons") {
        auto iconType = paimon::globalicon::iconTypeFromString(item["iconType"].asString().unwrapOr(""));
        return iconType ? items::gamemodeName(*iconType) : "";
    }
    return "";
}

char const* emptyText(std::string const& type) {
    if (type == "gradients") return tx("Aun no hay gradientes publicados.", "No gradients published yet.");
    if (type == "icons") return tx("Aun no hay iconos publicados.", "No icons published yet.");
    if (type == "backgrounds") return tx("Aun no hay fondos publicados.", "No backgrounds published yet.");
    return tx("Aun no hay presets publicados.", "No presets published yet.");
}

NineSlice* makeGDFrame(
    char const* texture,
    CCSize size,
    float scaleMult = 0.55f,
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

CCMenuItemSpriteExtra* makeNativeGDButton(
    char const* caption,
    CCSize size,
    char const* texture,
    std::function<void()> onPress,
    char const* font = "bigFont.fnt",
    float labelScale = 0.25f,
    CCSprite* icon = nullptr
) {
    auto* face = CCNode::create();
    face->setContentSize(size);
    if (auto* bg = makeGDFrame(texture, size, 0.40f)) {
        face->addChild(bg, 0);
    }

    float iconReserve = 0.f;
    if (icon) {
        auto const box = icon->getContentSize();
        float const maxSide = std::max(1.f, std::max(box.width, box.height));
        float const targetH = std::min(11.f, size.height - 8.f);
        icon->setScale(targetH / maxSide);
        iconReserve = icon->getScaledContentSize().width + 4.f;
    }

    float const maxLabelW = std::max(12.f, size.width - 12.f - iconReserve);
    auto* label = CCLabelBMFont::create(caption ? caption : "", font);
    label->limitLabelWidth(maxLabelW, labelScale, 0.10f);
    label->setColor({255, 255, 255});

    if (icon) {
        float const lw = label->getScaledContentSize().width;
        float const iw = icon->getScaledContentSize().width;
        float const totalW = lw + 4.f + iw;
        float const leftX = (size.width - totalW) * 0.5f;
        icon->setPosition({leftX + iw * 0.5f, size.height * 0.5f});
        label->setPosition({leftX + iw + 4.f + lw * 0.5f, size.height * 0.5f});
        face->addChild(icon, 1);
    } else {
        label->setPosition({size.width * 0.5f, size.height * 0.5f});
    }
    face->addChild(label, 1);

    auto* item = CCMenuItemExt::createSpriteExtra(face, [cb = std::move(onPress)](CCMenuItemSpriteExtra*) {
        if (cb) cb();
    });
    item->setScale(1.f);
    item->m_baseScale = 1.f;
    item->m_scaleMultiplier = 1.05f;
    return item;
}
} // namespace

CommunityShopLayer* CommunityShopLayer::create(std::string const& type) {
    auto layer = std::make_unique<CommunityShopLayer>();
    if (!layer->init(type)) return nullptr;
    layer->autorelease();
    return layer.release();
}

void CommunityShopLayer::open(std::string const& type) {
    if (auto* layer = create(type)) geode::pushSceneWithLayer(layer);
}

bool CommunityShopLayer::init(std::string const& type) {
    if (!CCLayer::init()) return false;
    setID("paimon-community-shop-layer"_spr);
    setKeypadEnabled(true);

    m_winSize = CCDirector::get()->getWinSize();
    m_boardW = std::min(m_winSize.width - 2.f * kSideGutter, 540.f);
    m_boardLeft = (m_winSize.width - m_boardW) * 0.5f;
    m_boardBottom = 10.f;
    m_boardTop = m_winSize.height - 62.f;
    m_stageBottom = m_boardBottom + 27.f;
    m_stageTop = m_boardTop - 36.f;

    m_chromeMenu = paimon::ui::makeZeroMenu("community-chrome-menu"_spr);
    addChild(m_chromeMenu, 5);

    buildBackdropAndBoard();
    buildHeader();
    buildChannelTabsAndSort();
    buildBottomStripAndArrows();

    m_filterMenu = paimon::ui::makeZeroMenu("community-filter-menu"_spr);
    addChild(m_filterMenu, 5);

    m_stateContent = CCNode::create();
    addChild(m_stateContent, 4);

    m_cards = paimon::ui::makeZeroMenu("community-cards-menu"_spr);
    addChild(m_cards, 5);

    float const stageMidY = (m_stageBottom + m_stageTop) * 0.5f;
    m_spinner = LoadingSpinner::create(26.f);
    m_spinner->setPosition({m_winSize.width * 0.5f, stageMidY + 8.f});
    m_spinner->setVisible(false);
    addChild(m_spinner, 6);

    m_loadingLabel = paimon::ui::makeLabel(tx("Cargando...", "Loading..."), m_boardW - 60.f, 0.30f, paimon::ui::palette::muted);
    m_loadingLabel->setPosition({m_winSize.width * 0.5f, stageMidY - 18.f});
    m_loadingLabel->setVisible(false);
    addChild(m_loadingLabel, 6);

    bool known = false;
    for (auto const* id : kTypes) known = known || type == id;
    selectType(known ? type : "presets");
    return true;
}

void CommunityShopLayer::buildBackdropAndBoard() {
    auto* bg = geode::createLayerBG();
    bg->setColor(kSceneTint);
    bg->setID("community-gd-bg"_spr);
    addChild(bg, -10);

    for (bool right : {false, true}) {
        if (auto* art = paimon::SpriteHelper::safeCreateWithFrameName("GJ_sideArt_001.png")) {
            art->setColor(kSceneTint);
            art->setFlipX(right);
            art->setAnchorPoint({right ? 1.f : 0.f, 0.f});
            art->setPosition({right ? m_winSize.width : 0.f, 0.f});
            addChild(art, -9);
        }
    }

    float const boardH = m_boardTop - m_boardBottom;
    if (auto* board = makeGDFrame("GJ_square04.png", {m_boardW, boardH}, 0.55f)) {
        board->setPosition({m_boardLeft, m_boardBottom});
        addChild(board, 2);
    }

    float const innerLeft = m_boardLeft + 9.f;
    float const innerW = m_boardW - 18.f;

    // Zone A: Sub-filter ribbon well
    auto* filterRibbon = paimon::ui::makeInset({innerW, 24.f}, 95);
    filterRibbon->setPosition({innerLeft, m_boardTop - 32.f});
    addChild(filterRibbon, 3);

    // Zone B: Recessed showcase well
    float const stageH = std::max(40.f, m_stageTop - m_stageBottom);
    auto* stageWell = paimon::ui::makeInset({innerW, stageH}, 115);
    stageWell->setPosition({innerLeft, m_stageBottom});
    addChild(stageWell, 3);

    if (auto* stageBorder = makeGDFrame("GJ_square07.png", {innerW, stageH}, 0.45f, 70)) {
        stageBorder->setPosition({innerLeft, m_stageBottom});
        addChild(stageBorder, 4);
    }

    // Zone C: Bottom status strip well
    auto* statusStrip = paimon::ui::makeInset({innerW, 19.f}, 90);
    statusStrip->setPosition({innerLeft, m_boardBottom + 5.f});
    addChild(statusStrip, 3);
}

void CommunityShopLayer::buildHeader() {
    float const headerY = m_winSize.height - 18.f;

    auto* back = paimon::ui::makeFrameButton("GJ_arrow_01_001.png", 0.62f, [this] { keyBackClicked(); });
    back->setPosition({22.f, headerY});
    back->setID("back-button"_spr);
    m_chromeMenu->addChild(back);

    float rightX = m_winSize.width - 12.f;

    auto* suggest = makeNativeGDButton(
        tx("Sugerir", "Suggest"),
        {78.f, 22.f},
        "GJ_button_03.png",
        [] { CommunityBasePopup::open(); },
        "bigFont.fnt",
        0.25f,
        paimon::SpriteHelper::safeCreateWithFrameName("GJ_plusBtn_001.png")
    );
    suggest->setPosition({rightX - 39.f, headerY});
    m_chromeMenu->addChild(suggest);
    rightX -= 78.f + 6.f;

    auto* pmodsBtn = makeNativeGDButton(
        "Paimon Mods",
        {94.f, 22.f},
        "GJ_button_01.png",
        [] { PaimonHubLayer::openAtTab(3); },
        "bigFont.fnt",
        0.24f,
        paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png")
    );
    pmodsBtn->setPosition({rightX - 47.f, headerY});
    m_chromeMenu->addChild(pmodsBtn);
    rightX -= 94.f + 10.f;

    float const maxTitleW = std::max(100.f, rightX - 42.f);
    auto* title = paimon::ui::makeTitle("PAIMON SHOP", maxTitleW, 0.56f);
    title->setAnchorPoint({0.f, 0.5f});
    title->setPosition({40.f, m_winSize.height - 13.f});
    addChild(title, 5);

    auto* subtitle = paimon::ui::makeLabel(
        tx("COMUNIDAD  -  PAIMON BASE", "COMMUNITY  -  PAIMON BASE"),
        maxTitleW, 0.21f, {215, 175, 255});
    subtitle->setAnchorPoint({0.f, 0.5f});
    subtitle->setPosition({40.f, m_winSize.height - 26.f});
    addChild(subtitle, 5);
}

void CommunityShopLayer::buildChannelTabsAndSort() {
    float const baseTabY = m_boardTop + 10.f;
    float const sortW = std::clamp(m_boardW * 0.23f, 94.f, 118.f);
    float const tabGap = 4.f;
    float const tabsStartX = m_boardLeft + 8.f;
    float const tabsTotalW = m_boardW - 16.f - sortW - 8.f;
    float const tabW = (tabsTotalW - 3.f * tabGap) / static_cast<float>(kTypes.size());
    constexpr float tabH = 22.f;

    for (size_t i = 0; i < kTypes.size(); ++i) {
        std::string id = kTypes[i];
        auto* face = CCNode::create();
        face->setContentSize({tabW, tabH});

        auto* idleBg = makeGDFrame("GJ_button_04.png", {tabW, tabH}, 0.40f, 220);
        if (idleBg) face->addChild(idleBg, 0);

        auto* activeBg = makeGDFrame("GJ_button_01.png", {tabW, tabH}, 0.40f, 255);
        if (activeBg) {
            activeBg->setVisible(false);
            face->addChild(activeBg, 0);
        }

        float iconReserve = 0.f;
        CCSprite* icon = paimon::SpriteHelper::safeCreateWithFrameName(tabIconFrame(id));
        if (icon) {
            auto const box = icon->getContentSize();
            float const maxSide = std::max(1.f, std::max(box.width, box.height));
            icon->setScale(11.f / maxSide);
            iconReserve = icon->getScaledContentSize().width + 4.f;
        }

        auto* label = CCLabelBMFont::create(items::typeName(id), "bigFont.fnt");
        label->limitLabelWidth(std::max(16.f, tabW - 10.f - iconReserve), 0.24f, 0.10f);
        label->setColor({235, 240, 248});

        if (icon) {
            float const lw = label->getScaledContentSize().width;
            float const iw = icon->getScaledContentSize().width;
            float const leftX = (tabW - (lw + 4.f + iw)) * 0.5f;
            icon->setPosition({leftX + iw * 0.5f, tabH * 0.5f});
            label->setPosition({leftX + iw + 4.f + lw * 0.5f, tabH * 0.5f});
            face->addChild(icon, 1);
        } else {
            label->setPosition({tabW * 0.5f, tabH * 0.5f});
        }
        face->addChild(label, 1);

        auto* button = CCMenuItemExt::createSpriteExtra(face, [this, id](CCMenuItemSpriteExtra*) {
            if (m_type == id) return;
            selectType(id);
        });
        button->setScale(1.f);
        button->m_baseScale = 1.f;
        button->m_scaleMultiplier = 1.04f;
        button->setPosition({tabsStartX + tabW * 0.5f + static_cast<float>(i) * (tabW + tabGap), baseTabY});
        m_chromeMenu->addChild(button);

        m_tabs.push_back(ChannelTab{id, button, activeBg, idleBg, label, baseTabY});
    }

    // Sort Cycle Button on top-right lip of board
    {
        CCSize const sortSize{sortW, tabH};
        auto* face = CCNode::create();
        face->setContentSize(sortSize);

        m_sortBgNew = makeGDFrame("GJ_button_02.png", sortSize, 0.40f);
        if (m_sortBgNew) face->addChild(m_sortBgNew, 0);

        m_sortBgPopular = makeGDFrame("GJ_button_05.png", sortSize, 0.40f);
        if (m_sortBgPopular) {
            m_sortBgPopular->setVisible(false);
            face->addChild(m_sortBgPopular, 0);
        }

        m_sortBgTop = makeGDFrame("GJ_button_03.png", sortSize, 0.40f);
        if (m_sortBgTop) {
            m_sortBgTop->setVisible(false);
            face->addChild(m_sortBgTop, 0);
        }

        float textX = sortW * 0.5f;
        bool hasIcon = false;
        if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_sortIcon_001.png")) {
            auto const box = icon->getContentSize();
            float const maxSide = std::max(1.f, std::max(box.width, box.height));
            icon->setScale(11.f / maxSide);
            icon->setPosition({13.f, tabH * 0.5f});
            face->addChild(icon, 1);
            hasIcon = true;
            textX = 23.f;
        }

        m_sortLabel = CCLabelBMFont::create(sortLabel(m_sort), "bigFont.fnt");
        m_sortLabel->limitLabelWidth(sortW - (hasIcon ? 30.f : 12.f), 0.23f, 0.10f);
        if (hasIcon) m_sortLabel->setAnchorPoint({0.f, 0.5f});
        m_sortLabel->setPosition({textX, tabH * 0.5f});
        m_sortLabel->setColor({255, 255, 255});
        face->addChild(m_sortLabel, 1);

        auto* sortBtn = CCMenuItemExt::createSpriteExtra(face, [this](CCMenuItemSpriteExtra*) {
            size_t index = 0;
            while (index < kSorts.size() && m_sort != kSorts[index]) ++index;
            m_sort = kSorts[(index + 1) % kSorts.size()];
            m_offset = 0;
            updateTabAndSortChrome();
            load();
        });
        sortBtn->setScale(1.f);
        sortBtn->m_baseScale = 1.f;
        sortBtn->m_scaleMultiplier = 1.05f;
        sortBtn->setPosition({m_boardLeft + m_boardW - 8.f - sortW * 0.5f, baseTabY});
        m_chromeMenu->addChild(sortBtn);
    }
}

void CommunityShopLayer::buildBottomStripAndArrows() {
    float const innerLeft = m_boardLeft + 9.f;
    float const innerW = m_boardW - 18.f;
    float const stripY = m_boardBottom + 14.5f;

    m_status = paimon::ui::makeLabel("", innerW * 0.36f, 0.22f, {215, 225, 245});
    m_status->setAnchorPoint({0.f, 0.5f});
    m_status->setPosition({innerLeft + 6.f, stripY});
    addChild(m_status, 5);

    m_pageLabel = paimon::ui::makeTitle("", 110.f, 0.36f);
    m_pageLabel->setPosition({m_winSize.width * 0.5f, stripY});
    addChild(m_pageLabel, 5);

    auto* refreshBtn = paimon::ui::makeFrameButton("GJ_updateBtn_001.png", 0.36f, [this] {
        load();
    });
    refreshBtn->setPosition({innerLeft + innerW - 12.f, stripY});
    m_chromeMenu->addChild(refreshBtn);

    auto* baseTag = paimon::ui::makeLabel("PAIMON BASE", 84.f, 0.20f, {220, 175, 255});
    baseTag->setAnchorPoint({1.f, 0.5f});
    baseTag->setPosition({innerLeft + innerW - 24.f, stripY});
    addChild(baseTag, 5);

    float const stageMidY = (m_stageBottom + m_stageTop) * 0.5f;
    m_prev = paimon::ui::makeFrameButton("GJ_arrow_03_001.png", 0.72f, [this] {
        if (m_offset == 0) return;
        m_offset = std::max(0, m_offset - kPageSize);
        load();
    });
    m_prev->setPosition({m_boardLeft * 0.5f, stageMidY});
    m_chromeMenu->addChild(m_prev);

    m_next = paimon::ui::makeFrameButton("GJ_arrow_03_001.png", 0.72f, [this] {
        if (!m_hasMore) return;
        m_offset += kPageSize;
        load();
    });
    if (auto* arrow = typeinfo_cast<CCSprite*>(m_next->getNormalImage())) arrow->setFlipX(true);
    m_next->setPosition({m_winSize.width - m_boardLeft * 0.5f, stageMidY});
    m_chromeMenu->addChild(m_next);
}

void CommunityShopLayer::updateTabAndSortChrome() {
    for (auto const& tab : m_tabs) {
        bool const active = tab.id == m_type;
        if (tab.activeBg) tab.activeBg->setVisible(active);
        if (tab.idleBg) tab.idleBg->setVisible(!active);
        if (tab.label) tab.label->setColor(active ? ccColor3B{255, 255, 255} : ccColor3B{215, 224, 240});
        if (tab.button) tab.button->setPositionY(active ? tab.baseY + 2.f : tab.baseY);
    }

    if (m_sortBgNew) m_sortBgNew->setVisible(m_sort == "new");
    if (m_sortBgPopular) m_sortBgPopular->setVisible(m_sort == "popular");
    if (m_sortBgTop) m_sortBgTop->setVisible(m_sort == "top");
    if (m_sortLabel) {
        m_sortLabel->setString(sortLabel(m_sort));
        float const sortW = std::clamp(m_boardW * 0.23f, 94.f, 118.f);
        m_sortLabel->limitLabelWidth(sortW - 30.f, 0.23f, 0.10f);
    }
}

void CommunityShopLayer::updateFilterChipsChrome() {
    for (auto const& chip : m_filters) {
        bool const active = chip.id == m_filter;
        if (chip.activeBg) chip.activeBg->setVisible(active);
        if (chip.idleBg) chip.idleBg->setVisible(!active);
        if (chip.label) chip.label->setColor(active ? ccColor3B{255, 255, 255} : ccColor3B{215, 224, 238});
    }
}

void CommunityShopLayer::selectType(std::string const& type) {
    m_type = type;
    m_filter.clear();
    m_offset = 0;
    updateTabAndSortChrome();
    buildFilters();
    load();
}

void CommunityShopLayer::buildFilters() {
    m_filterMenu->removeAllChildren();
    m_filters.clear();

    float const innerLeft = m_boardLeft + 9.f;
    float const innerW = m_boardW - 18.f;
    float const ribbonY = m_boardTop - 20.f;

    std::vector<std::pair<std::string, std::string>> options;
    if (m_type == "presets") {
        options.emplace_back("", tx("Todos", "All"));
        for (int i = 0; i < 4; ++i) {
            auto category = static_cast<shop::Category>(i);
            options.emplace_back(shop::categoryId(category), shop::categoryName(category));
        }
    } else if (m_type == "gradients" || m_type == "icons") {
        options.emplace_back("", tx("Todos", "All"));
        for (auto type : items::gamemodes()) {
            options.emplace_back(std::string(paimon::globalicon::iconTypeToString(type)), items::gamemodeName(type));
        }
    }

    if (options.empty()) {
        auto* hint = paimon::ui::makeLabel(
            tx("Toca un fondo para usarlo en tus comentarios.", "Tap a background to use it for your comments."),
            innerW - 16.f, 0.26f, {205, 215, 235});
        hint->setPosition({m_winSize.width * 0.5f, ribbonY});
        m_filterMenu->addChild(hint);
        return;
    }

    constexpr float kChipGap = 3.f;
    constexpr float kChipH = 18.f;
    float const usableW = innerW - 8.f;
    float const chipW = (usableW - kChipGap * static_cast<float>(options.size() - 1)) / static_cast<float>(options.size());
    float const startX = innerLeft + 4.f + chipW * 0.5f;

    for (size_t i = 0; i < options.size(); ++i) {
        auto id = options[i].first;
        auto* face = CCNode::create();
        face->setContentSize({chipW, kChipH});

        auto* idleBg = makeGDFrame("GJ_button_04.png", {chipW, kChipH}, 0.35f, 215);
        if (idleBg) face->addChild(idleBg, 0);

        auto* activeBg = makeGDFrame("GJ_button_02.png", {chipW, kChipH}, 0.35f, 255);
        if (activeBg) {
            activeBg->setVisible(id == m_filter);
            face->addChild(activeBg, 0);
        }
        if (idleBg) idleBg->setVisible(id != m_filter);

        auto* label = CCLabelBMFont::create(options[i].second.c_str(), "bigFont.fnt");
        label->limitLabelWidth(std::max(10.f, chipW - 8.f), 0.22f, 0.10f);
        label->setPosition({chipW * 0.5f, kChipH * 0.5f});
        label->setColor(id == m_filter ? ccColor3B{255, 255, 255} : ccColor3B{215, 224, 238});
        face->addChild(label, 1);

        auto* button = CCMenuItemExt::createSpriteExtra(face, [this, id](CCMenuItemSpriteExtra*) {
            if (m_filter == id) return;
            m_filter = id;
            m_offset = 0;
            load();
        });
        button->setScale(1.f);
        button->m_baseScale = 1.f;
        button->m_scaleMultiplier = 1.05f;
        button->setPosition({startX + static_cast<float>(i) * (chipW + kChipGap), ribbonY});
        m_filterMenu->addChild(button);

        m_filters.push_back(FilterChip{id, button, activeBg, idleBg, label});
    }
}

void CommunityShopLayer::load() {
    int token = ++m_token;
    m_cards->removeAllChildren();
    m_stateContent->removeAllChildren();
    updateTabAndSortChrome();
    updateFilterChipsChrome();

    if (m_spinner) m_spinner->setVisible(true);
    if (m_loadingLabel) m_loadingLabel->setVisible(true);

    enable(m_prev, false);
    enable(m_next, false);

    float const innerW = m_boardW - 18.f;
    m_status->setString(fmt::format("{}  -  {}", items::typeName(m_type), sortLabel(m_sort)).c_str());
    m_status->limitLabelWidth(innerW * 0.36f, 0.22f, 0.10f);

    if (m_pageLabel) {
        m_pageLabel->setString(fmt::format("{} {}", tx("Pagina", "Page"), m_offset / kPageSize + 1).c_str());
        m_pageLabel->limitLabelWidth(110.f, 0.36f, 0.12f);
    }

    WeakRef<CommunityShopLayer> weak = this;
    CommunityClient::get().listItems(m_type, m_filter, m_sort, m_offset, kPageSize,
        [weak, token](bool ok, matjson::Value const& json, std::string const& error) {
            auto self = weak.lock();
            if (!self || token != self->m_token || !self->getParent()) return;
            if (self->m_spinner) self->m_spinner->setVisible(false);
            if (self->m_loadingLabel) self->m_loadingLabel->setVisible(false);

            if (!ok) {
                self->showEmptyState(tx("No se pudo cargar", "Could not load"), error, true, false);
                return;
            }
            self->m_hasMore = json["hasMore"].asBool().unwrapOr(false);
            enable(self->m_prev, self->m_offset > 0);
            enable(self->m_next, self->m_hasMore);
            auto const& list = json["items"];
            if (!list.isArray() || list.size() == 0) {
                if (self->m_offset > 0) {
                    self->showEmptyState(
                        tx("No hay mas elementos", "Nothing more here"),
                        tx("Vuelve a la pagina anterior para ver los resultados.", "Go back to the previous page to see earlier results."),
                        false, false);
                } else {
                    self->showEmptyState(
                        emptyText(self->m_type),
                        tx("Se el primero en compartir algo con la comunidad.", "Be the first to share something with the community."),
                        false, true);
                }
                return;
            }
            self->showItems(list);
        });
}

void CommunityShopLayer::showEmptyState(
    std::string const& headingText,
    std::string const& bodyText,
    bool isError,
    bool showSuggestCta
) {
    float const innerW = m_boardW - 18.f;
    float const stageH = std::max(40.f, m_stageTop - m_stageBottom);
    float const centerX = m_winSize.width * 0.5f;
    float const centerY = (m_stageBottom + m_stageTop) * 0.5f;

    float const cardW = std::min(innerW - 32.f, 320.f);
    float const cardH = std::min(stageH - 18.f, 138.f);

    if (auto* card = makeGDFrame("GJ_square05.png", {cardW, cardH}, 0.50f)) {
        card->setPosition({centerX - cardW * 0.5f, centerY - cardH * 0.5f});
        m_stateContent->addChild(card, 0);
    }
    if (auto* border = makeGDFrame("GJ_square07.png", {cardW, cardH}, 0.50f, 100,
            isError ? paimon::ui::palette::danger : typeAccent(m_type))) {
        border->setPosition({centerX - cardW * 0.5f, centerY - cardH * 0.5f});
        m_stateContent->addChild(border, 1);
    }

    float const mascotY = centerY + cardH * 0.24f;
    if (auto* mascot = paimon::SpriteHelper::safeCreate("paim_Paimon.png"_spr)) {
        float const height = mascot->getContentSize().height;
        mascot->setScale(height > 0.f ? 38.f / height : 0.1f);
        mascot->setPosition({centerX, mascotY});
        if (isError) mascot->setColor({255, 150, 150});
        m_stateContent->addChild(mascot, 2);
        if (paimon::ui::motionEnabled()) {
            mascot->runAction(CCRepeatForever::create(CCSequence::create(
                CCEaseSineInOut::create(CCMoveBy::create(0.85f, {0.f, 2.f})),
                CCEaseSineInOut::create(CCMoveBy::create(0.85f, {0.f, -2.f})),
                nullptr
            )));
        }
    }

    auto* heading = paimon::ui::makeTitle(headingText.c_str(), cardW - 28.f, 0.44f);
    heading->setPosition({centerX, centerY - 2.f});
    m_stateContent->addChild(heading, 2);

    auto* divider = paimon::ui::makeDivider(cardW - 56.f, paimon::ui::palette::gold, 110);
    divider->setPosition({centerX, centerY - 13.f});
    m_stateContent->addChild(divider, 2);

    auto* body = paimon::ui::makeText(bodyText.c_str(), cardW - 32.f, 0.44f, {215, 224, 240}, kCCTextAlignmentCenter);
    body->setPosition({centerX, showSuggestCta ? centerY - 25.f : centerY - 31.f});
    m_stateContent->addChild(body, 2);

    if (showSuggestCta) {
        auto* cta = makeNativeGDButton(
            tx("Sugerir", "Suggest"),
            {106.f, 22.f},
            "GJ_button_03.png",
            [] { CommunityBasePopup::open(); },
            "bigFont.fnt",
            0.25f,
            paimon::SpriteHelper::safeCreateWithFrameName("GJ_plusBtn_001.png")
        );
        cta->setPosition({centerX, centerY - cardH * 0.5f + 18.f});
        m_cards->addChild(cta);
    }
}

void CommunityShopLayer::showItems(matjson::Value const& list) {
    float const innerLeft = m_boardLeft + 9.f;
    float const innerW = m_boardW - 18.f;
    float const stageH = std::max(40.f, m_stageTop - m_stageBottom);
    constexpr float kGridPad = 7.f;
    constexpr float kColGap = 8.f;
    constexpr float kRowGap = 7.f;

    float const cardW = (innerW - 2.f * kGridPad - kColGap) * 0.5f;
    float const cardH = (stageH - 2.f * kGridPad - kRowGap) * 0.5f;
    bool const square = m_type == "gradients" || m_type == "icons";
    auto const accent = typeAccent(m_type);

    int index = 0;
    for (auto const& item : list) {
        if (index >= kPageSize) break;

        auto* face = CCNode::create();
        face->setContentSize({cardW, cardH});

        if (auto* shell = makeGDFrame("GJ_square05.png", {cardW, cardH}, 0.45f)) {
            face->addChild(shell, 0);
        }
        if (auto* border = makeGDFrame("GJ_square07.png", {cardW, cardH}, 0.45f, 95, accent)) {
            face->addChild(border, 5);
        }

        float const previewH = std::max(36.f, cardH - 12.f);
        float const previewW = square ? previewH : std::min(104.f, cardW * 0.43f);
        // each card keeps its own gradient shader slot.
        auto* preview = makeItemPreview(item, {previewW, previewH}, index);
        preview->setPosition({6.f, 6.f});
        face->addChild(preview, 1);

        if (auto* previewBorder = makeGDFrame("GJ_square07.png", {previewW, previewH}, 0.32f, 120)) {
            previewBorder->setPosition({6.f, 6.f});
            face->addChild(previewBorder, 2);
        }

        float const left = previewW + 13.f;
        float const textW = cardW - left - 7.f;

        auto* titleLabel = paimon::ui::makeLabel(
            item["title"].asString().unwrapOr("").c_str(), textW, 0.31f, paimon::ui::palette::text);
        titleLabel->setAnchorPoint({0.f, 0.5f});
        titleLabel->setPosition({left, cardH - 15.f});
        face->addChild(titleLabel, 3);

        auto tag = cardTag(item, m_type);
        float tagPillW = 0.f;
        if (!tag.empty()) {
            auto* tagLabel = paimon::ui::makeLabel(tag.c_str(), std::min(74.f, textW * 0.46f), 0.19f, accent);
            tagPillW = tagLabel->getScaledContentSize().width + 8.f;
            auto* tagBg = paimon::ui::makeInset({tagPillW, 12.f}, 160);
            tagBg->setPosition({cardW - 7.f - tagPillW, cardH - 36.f});
            face->addChild(tagBg, 3);
            tagLabel->setPosition({cardW - 7.f - tagPillW * 0.5f, cardH - 30.f});
            face->addChild(tagLabel, 4);
        }

        float const authorMaxW = std::max(28.f, textW - (tagPillW > 0.f ? tagPillW + 5.f : 0.f));
        auto* authorLabel = paimon::ui::makeLabel(
            item["username"].asString().unwrapOr("").c_str(), authorMaxW, 0.24f, paimon::ui::palette::gold);
        authorLabel->setAnchorPoint({0.f, 0.5f});
        authorLabel->setPosition({left, cardH - 30.f});
        face->addChild(authorLabel, 3);

        auto* sep = paimon::ui::makeDivider(textW, paimon::ui::palette::gold, 70);
        sep->setPosition({left + textW * 0.5f, 27.f});
        face->addChild(sep, 3);

        int const myVote = static_cast<int>(item["myVote"].asInt().unwrapOr(0));
        float votePillW = 0.f;
        if (myVote != 0) {
            auto const voteColor = myVote > 0 ? paimon::ui::palette::success : paimon::ui::palette::danger;
            auto* mark = paimon::ui::makeLabel(
                myVote > 0 ? tx("Te gusta", "Liked") : tx("No te gusta", "Disliked"),
                54.f, 0.18f, voteColor);
            votePillW = mark->getScaledContentSize().width + 8.f;
            auto* markBg = paimon::ui::makeInset({votePillW, 12.f}, 150);
            markBg->setPosition({cardW - 7.f - votePillW, 8.f});
            face->addChild(markBg, 3);
            mark->setPosition({cardW - 7.f - votePillW * 0.5f, 14.f});
            face->addChild(mark, 4);
        }

        float const countersMaxW = std::max(32.f, textW - (votePillW > 0.f ? votePillW + 4.f : 0.f));
        auto* counters = makeCounters(
            static_cast<int>(item["likes"].asInt().unwrapOr(0)),
            static_cast<int>(item["dislikes"].asInt().unwrapOr(0)),
            static_cast<int>(item["downloads"].asInt().unwrapOr(0)),
            0.27f);
        if (counters->getContentWidth() > countersMaxW) {
            counters->setScale(countersMaxW / counters->getContentWidth());
        }
        counters->setPosition({left, 14.f});
        face->addChild(counters, 3);

        WeakRef<CommunityShopLayer> weak = this;
        auto* button = CCMenuItemExt::createSpriteExtra(face, [weak, item](auto*) {
            if (auto self = weak.lock()) self->openItem(item);
        });
        button->setScale(1.f);
        button->m_baseScale = 1.f;
        button->m_scaleMultiplier = 1.025f;
        int const col = index % 2;
        int const row = index / 2;
        button->setPosition({
            innerLeft + kGridPad + cardW * 0.5f + static_cast<float>(col) * (cardW + kColGap),
            m_stageTop - kGridPad - cardH * 0.5f - static_cast<float>(row) * (cardH + kRowGap)
        });
        m_cards->addChild(button);
        paimon::ui::animateIn(button, 0.03f * static_cast<float>(index));
        index++;
    }
}

void CommunityShopLayer::openItem(matjson::Value const& item) {
    WeakRef<CommunityShopLayer> weak = this;
    auto* popup = CommunityItemPopup::create(item, [weak] {
        if (auto self = weak.lock(); self && self->getParent()) self->load();
    });
    if (popup) showOnTop(popup);
}

void CommunityShopLayer::keyBackClicked() { CCDirector::get()->popScene(); }

} // namespace paimon::community
