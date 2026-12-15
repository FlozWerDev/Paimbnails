#include "PaimonShopLayer.hpp"
#include "ShopCreatePopup.hpp"
#include "ShopPresetPopup.hpp"
#include "ShopUI.hpp"
#include "../services/ShopConfiguration.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../community-base/ui/CommunityShopLayer.hpp"
#include "../../../utils/Base64.hpp"
#include "../../../utils/BoundedFileRead.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/TextInput.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <memory>

using namespace geode::prelude;

namespace paimon::shop {
namespace {
constexpr size_t kPageSize = 4;
constexpr float kPad = 8.f;
constexpr float kPanelGap = 6.f;
constexpr float kColumnGap = 10.f;
constexpr float kRowGap = 10.f;

namespace theme {
inline constexpr ccColor3B kSceneBg{20, 44, 104};
inline constexpr ccColor3B kAllAccent{255, 215, 100};
inline constexpr ccColor3B kLayoutAccent{110, 225, 255};
inline constexpr ccColor3B kRtxAccent{230, 165, 255};
inline constexpr ccColor3B kBeatAccent{130, 200, 255};
inline constexpr ccColor3B kPackAccent{130, 255, 145};
inline constexpr ccColor3B kMutedText{190, 205, 225};
} // namespace theme

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

ccColor3B filterAccent(int filter) {
    switch (filter) {
        case static_cast<int>(Category::Layout):      return theme::kLayoutAccent;
        case static_cast<int>(Category::RTX):         return theme::kRtxAccent;
        case static_cast<int>(Category::BeatShaders): return theme::kBeatAccent;
        case static_cast<int>(Category::Pack):        return theme::kPackAccent;
        default:                                      return theme::kAllAccent;
    }
}

ccColor3B categoryColor(Category category) {
    return filterAccent(static_cast<int>(category));
}

char const* filterActiveButtonTex(int filter) {
    switch (filter) {
        case static_cast<int>(Category::Layout):      return "GJ_button_02.png";
        case static_cast<int>(Category::RTX):         return "GJ_button_03.png";
        case static_cast<int>(Category::BeatShaders): return "GJ_button_05.png";
        case static_cast<int>(Category::Pack):        return "GJ_button_01.png";
        default:                                      return "GJ_button_01.png";
    }
}

char const* filterIconFrame(int filter) {
    switch (filter) {
        case static_cast<int>(Category::Layout):      return "GJ_extendedIcon_001.png";
        case static_cast<int>(Category::RTX):         return "GJ_sMagicIcon_001.png";
        case static_cast<int>(Category::BeatShaders): return "GJ_musicIcon_001.png";
        case static_cast<int>(Category::Pack):        return "GJ_diamondsIcon_001.png";
        default:                                      return "GJ_starsIcon_001.png";
    }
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
    float labelScale = 0.28f,
    CCSprite* icon = nullptr,
    bool iconRight = false
) {
    auto* face = CCNode::create();
    face->setContentSize(size);
    if (auto* bg = makeGDFrame(texture, size, 0.42f)) {
        face->addChild(bg, 0);
    }

    float const padX = 12.f;
    float iconReserve = 0.f;
    if (icon) {
        auto const box = icon->getContentSize();
        float const maxSide = std::max(1.f, std::max(box.width, box.height));
        float const targetH = std::min(12.f, size.height - 8.f);
        icon->setScale(targetH / maxSide);
        iconReserve = icon->getScaledContentSize().width + 4.f;
    }

    float const maxLabelW = std::max(12.f, size.width - padX - iconReserve);
    auto* label = CCLabelBMFont::create(caption ? caption : "", font);
    label->limitLabelWidth(maxLabelW, labelScale, 0.12f);
    label->setColor({255, 255, 255});

    if (icon) {
        float const lw = label->getScaledContentSize().width;
        float const iw = icon->getScaledContentSize().width;
        float const totalW = lw + 4.f + iw;
        float const leftX = (size.width - totalW) * 0.5f;
        if (iconRight) {
            label->setPosition({leftX + lw * 0.5f, size.height * 0.5f});
            icon->setPosition({leftX + lw + 4.f + iw * 0.5f, size.height * 0.5f});
        } else {
            icon->setPosition({leftX + iw * 0.5f, size.height * 0.5f});
            label->setPosition({leftX + iw + 4.f + lw * 0.5f, size.height * 0.5f});
        }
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

// civil date of a unix time (utc), without localtime: it is neither thread safe nor portable.
std::string dateText(int64_t seconds) {
    int64_t const z = seconds / 86400 + 719468;
    int64_t const era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t const doe = z - era * 146097;
    int64_t const yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t const doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t const mp = (5 * doy + 2) / 153;
    int64_t const day = doy - (153 * mp + 2) / 5 + 1;
    int64_t const month = mp < 10 ? mp + 3 : mp - 9;
    int64_t const year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    return fmt::format("{:02}/{:02}/{}", day, month, year);
}

std::string ageText(int64_t createdAt) {
    if (createdAt <= 0) return {};
    auto const now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    auto const days = (now - createdAt) / 86400;
    // imported presets can come from a clock ahead of this one.
    if (days <= 0) return text("Hoy", "Today");
    if (days == 1) return text("Ayer", "Yesterday");
    if (days < 30) return fmt::format(fmt::runtime(text("Hace {} dias", "{} days ago")), days);
    return dateText(createdAt);
}
} // namespace

PaimonShopLayer* PaimonShopLayer::create() {
    auto layer = std::make_unique<PaimonShopLayer>();
    if (!layer->init()) return nullptr;
    layer->autorelease();
    return layer.release();
}

void PaimonShopLayer::open() {
    if (auto* layer = create()) geode::pushSceneWithLayer(layer);
}

PaimonShopLayer::~PaimonShopLayer() = default;

void PaimonShopLayer::onExit() {
    paimon::ui::unfocusGeodeTextInputsRecursive(this);
    CCLayer::onExit();
}

void PaimonShopLayer::cleanup() {
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_search = nullptr;
    CCLayer::cleanup();
}

bool PaimonShopLayer::init() {
    if (!CCLayer::init()) return false;
    setID("paimon-shop-layer"_spr);
    setKeypadEnabled(true);

    m_winSize = CCDirector::get()->getWinSize();
    m_railW = std::clamp(m_winSize.width * 0.255f, 134.f, 158.f);

    m_chromeMenu = paimon::ui::makeZeroMenu("shop-chrome-menu"_spr);
    addChild(m_chromeMenu, 5);

    buildBackgroundAndShell();
    buildLeftRail();
    buildTopCommandBar();
    buildBottomBar();

    m_content = CCNode::create();
    addChild(m_content, 4);
    m_cards = paimon::ui::makeZeroMenu("shop-cards-menu"_spr);
    addChild(m_cards, 5);

    refresh(true);
    return true;
}

void PaimonShopLayer::buildBackgroundAndShell() {
    auto* bg = geode::createLayerBG();
    bg->setColor(theme::kSceneBg);
    bg->setID("shop-gd-bg"_spr);
    addChild(bg, -10);

    float const panelH = m_winSize.height - 2.f * kPad;
    if (auto* railPanel = makeGDFrame("GJ_square02.png", {m_railW, panelH}, 0.55f)) {
        railPanel->setPosition({kPad, kPad});
        addChild(railPanel, 1);
    }

    float const stageX = kPad + m_railW + kPanelGap;
    float const stageW = m_winSize.width - stageX - kPad;
    if (auto* stagePanel = makeGDFrame("GJ_square02.png", {stageW, panelH}, 0.55f)) {
        stagePanel->setPosition({stageX, kPad});
        addChild(stagePanel, 1);
    }

    float const innerLeft = stageX + 9.f;
    float const innerW = stageW - 18.f;
    float const panelTop = kPad + panelH;

    auto* topWell = paimon::ui::makeInset({innerW, 32.f}, 95);
    topWell->setPosition({innerLeft, panelTop - 40.f});
    addChild(topWell, 2);

    auto* bottomWell = paimon::ui::makeInset({innerW, 24.f}, 95);
    bottomWell->setPosition({innerLeft, kPad + 8.f});
    addChild(bottomWell, 2);

    float const canvasBottom = kPad + 37.f;
    float const canvasTop = panelTop - 45.f;
    float const canvasH = std::max(40.f, canvasTop - canvasBottom);
    auto* galleryWell = paimon::ui::makeInset({innerW, canvasH}, 105);
    galleryWell->setPosition({innerLeft, canvasBottom});
    addChild(galleryWell, 2);

    if (auto* galleryBorder = makeGDFrame("GJ_square07.png", {innerW, canvasH}, 0.45f, 65)) {
        galleryBorder->setPosition({innerLeft, canvasBottom});
        addChild(galleryBorder, 3);
    }
}

void PaimonShopLayer::buildLeftRail() {
    float const panelH = m_winSize.height - 2.f * kPad;
    float const panelTop = kPad + panelH;
    float const railLeft = kPad;
    float const railCenterX = kPad + m_railW * 0.5f;

    auto* back = paimon::ui::makeFrameButton("GJ_arrow_01_001.png", 0.58f, [this] { keyBackClicked(); });
    back->setPosition({railLeft + 18.f, panelTop - 21.f});
    back->setID("back-button"_spr);
    m_chromeMenu->addChild(back);

    auto* title = paimon::ui::makeTitle("PAIMON SHOP", m_railW - 40.f, 0.46f);
    title->setAnchorPoint({0.f, 0.5f});
    title->setPosition({railLeft + 32.f, panelTop - 16.f});
    addChild(title, 5);

    auto* vaultTag = paimon::ui::makeLabel(text("BOVEDA LOCAL", "LOCAL VAULT"), m_railW - 40.f, 0.20f, {130, 225, 255});
    vaultTag->setAnchorPoint({0.f, 0.5f});
    vaultTag->setPosition({railLeft + 32.f, panelTop - 29.f});
    addChild(vaultTag, 5);

    auto* headDivider = paimon::ui::makeDivider(m_railW - 18.f, paimon::ui::palette::gold, 140);
    headDivider->setPosition({railCenterX, panelTop - 40.f});
    addChild(headDivider, 3);

    auto* sectionLabel = paimon::ui::makeTitle(text("CATEGORIAS", "CATEGORIES"), m_railW - 22.f, 0.30f);
    sectionLabel->setAnchorPoint({0.f, 0.5f});
    sectionLabel->setPosition({railLeft + 11.f, panelTop - 50.f});
    addChild(sectionLabel, 5);

    float const wellW = m_railW - 14.f;
    float const wellH = 142.f;
    float const wellTop = panelTop - 58.f;
    auto* catsWell = paimon::ui::makeInset({wellW, wellH}, 95);
    catsWell->setPosition({railLeft + 7.f, wellTop - wellH});
    addChild(catsWell, 2);

    float const btnW = m_railW - 22.f;
    constexpr float btnH = 24.f;
    constexpr float btnGap = 3.5f;
    float const firstCenterY = wellTop - 4.f - btnH * 0.5f;

    for (int i = -1; i < 4; ++i) {
        auto const accent = filterAccent(i);
        auto* face = CCNode::create();
        face->setContentSize({btnW, btnH});

        auto* idleBg = makeGDFrame("GJ_button_04.png", {btnW, btnH}, 0.42f, 225);
        if (idleBg) face->addChild(idleBg, 0);

        auto* activeBg = makeGDFrame(filterActiveButtonTex(i), {btnW, btnH}, 0.42f, 255);
        if (activeBg) {
            activeBg->setVisible(false);
            face->addChild(activeBg, 0);
        }

        float textX = 9.f;
        if (auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(filterIconFrame(i))) {
            auto const box = icon->getContentSize();
            float const maxSide = std::max(1.f, std::max(box.width, box.height));
            icon->setScale(12.f / maxSide);
            icon->setPosition({13.f, btnH * 0.5f});
            face->addChild(icon, 1);
            textX = 24.f;
        }

        auto* countBg = paimon::ui::makeInset({22.f, 14.f}, 115);
        countBg->setPosition({btnW - 26.f, (btnH - 14.f) * 0.5f});
        face->addChild(countBg, 1);

        auto* countLabel = CCLabelBMFont::create("0", "bigFont.fnt");
        countLabel->limitLabelWidth(18.f, 0.20f, 0.12f);
        countLabel->setPosition({btnW - 15.f, btnH * 0.5f});
        countLabel->setColor(theme::kMutedText);
        face->addChild(countLabel, 2);

        char const* catText = i < 0 ? text("Todos", "All") : categoryName(static_cast<Category>(i));
        float const maxNameW = std::max(28.f, btnW - textX - 30.f);
        auto* nameLabel = CCLabelBMFont::create(catText, "bigFont.fnt");
        nameLabel->limitLabelWidth(maxNameW, 0.24f, 0.12f);
        nameLabel->setAnchorPoint({0.f, 0.5f});
        nameLabel->setPosition({textX, btnH * 0.5f});
        nameLabel->setColor({235, 240, 248});
        face->addChild(nameLabel, 2);

        auto* button = CCMenuItemExt::createSpriteExtra(face, [this, i](CCMenuItemSpriteExtra*) {
            if (m_filter == i) return;
            m_filter = i;
            m_page = 0;
            refresh(true);
        });
        button->setScale(1.f);
        button->m_baseScale = 1.f;
        button->m_scaleMultiplier = 1.03f;
        button->setPosition({railCenterX, firstCenterY - static_cast<float>(i + 1) * (btnH + btnGap)});
        m_chromeMenu->addChild(button);

        m_railItems.push_back(RailNavItem{button, activeBg, idleBg, nameLabel, countLabel, i, accent});
    }

    // Bottom Rail Dock
    auto* dockDivider = paimon::ui::makeDivider(m_railW - 18.f, paimon::ui::palette::gold, 120);
    dockDivider->setPosition({railCenterX, kPad + 66.f});
    addChild(dockDivider, 3);

    CCSprite* communityArrow = paimon::SpriteHelper::safeCreateWithFrameName("GJ_arrow_03_001.png");
    if (communityArrow) communityArrow->setFlipX(true);
    auto* communityBtn = makeNativeGDButton(
        text("Comunidad", "Community"),
        {m_railW - 18.f, 24.f},
        "GJ_button_03.png",
        [] { paimon::community::CommunityShopLayer::open(); },
        "goldFont.fnt",
        0.42f,
        communityArrow,
        true
    );
    communityBtn->setPosition({railCenterX, kPad + 47.f});
    m_chromeMenu->addChild(communityBtn);

    // Restore backup button with active/idle GD skins
    {
        CCSize const restoreSize{m_railW - 18.f, 22.f};
        auto* face = CCNode::create();
        face->setContentSize(restoreSize);

        m_restoreIdleBg = makeGDFrame("GJ_button_04.png", restoreSize, 0.42f, 210);
        if (m_restoreIdleBg) face->addChild(m_restoreIdleBg, 0);

        m_restoreActiveBg = makeGDFrame("GJ_button_05.png", restoreSize, 0.42f, 255);
        if (m_restoreActiveBg) {
            m_restoreActiveBg->setVisible(false);
            face->addChild(m_restoreActiveBg, 0);
        }

        float labelX = restoreSize.width * 0.5f;
        bool hasIcon = false;
        if (auto* icon = paimon::SpriteHelper::createWithFallback("GJ_replayBtn_001.png", "GJ_updateBtn_001.png")) {
            auto const box = icon->getContentSize();
            float const maxSide = std::max(1.f, std::max(box.width, box.height));
            icon->setScale(11.f / maxSide);
            icon->setPosition({14.f, restoreSize.height * 0.5f});
            face->addChild(icon, 1);
            hasIcon = true;
        }

        auto* rLabel = CCLabelBMFont::create(text("Restaurar", "Restore"), "bigFont.fnt");
        rLabel->limitLabelWidth(restoreSize.width - (hasIcon ? 32.f : 14.f), 0.24f, 0.12f);
        if (hasIcon) {
            rLabel->setAnchorPoint({0.f, 0.5f});
            labelX = 24.f;
        }
        rLabel->setPosition({labelX, restoreSize.height * 0.5f});
        rLabel->setColor({235, 240, 248});
        face->addChild(rLabel, 1);
        m_restoreLabel = rLabel;

        m_restore = CCMenuItemExt::createSpriteExtra(face, [this](CCMenuItemSpriteExtra*) {
            restoreBackup();
        });
        m_restore->setScale(1.f);
        m_restore->m_baseScale = 1.f;
        m_restore->m_scaleMultiplier = 1.04f;
        m_restore->setPosition({railCenterX, kPad + 20.f});
        m_chromeMenu->addChild(m_restore);
    }
}

void PaimonShopLayer::buildTopCommandBar() {
    float const stageX = kPad + m_railW + kPanelGap;
    float const stageW = m_winSize.width - stageX - kPad;
    float const innerLeft = stageX + 9.f;
    float const innerW = stageW - 18.f;
    float const panelTop = m_winSize.height - kPad;
    float const barY = panelTop - 24.f;
    float x = innerLeft + innerW - 5.f;

    auto addRightButton = [&](char const* label, float width, char const* tex, std::function<void()> onPress) {
        auto* btn = makeNativeGDButton(label, {width, 22.f}, tex, std::move(onPress), "bigFont.fnt", 0.25f);
        btn->setPosition({x - width * 0.5f, barY});
        m_chromeMenu->addChild(btn);
        x -= width + 5.f;
        return btn;
    };

    addRightButton(text("+ Crear", "+ Create"), 66.f, "GJ_button_01.png", [this] { createPreset(); });
    addRightButton(text("Importar", "Import"), 62.f, "GJ_button_02.png", [this] { importPreset(); });

    // Sort toggle with native GD gray/blue skins
    {
        CCSize const sortSize{58.f, 22.f};
        auto* face = CCNode::create();
        face->setContentSize(sortSize);

        m_sortIdleBg = makeGDFrame("GJ_button_04.png", sortSize, 0.42f);
        if (m_sortIdleBg) face->addChild(m_sortIdleBg, 0);

        m_sortActiveBg = makeGDFrame("GJ_button_05.png", sortSize, 0.42f);
        if (m_sortActiveBg) {
            m_sortActiveBg->setVisible(false);
            face->addChild(m_sortActiveBg, 0);
        }

        m_sortLabel = CCLabelBMFont::create(text("Nuevo", "Newest"), "bigFont.fnt");
        m_sortLabel->limitLabelWidth(sortSize.width - 12.f, 0.24f, 0.12f);
        m_sortLabel->setPosition({sortSize.width * 0.5f, sortSize.height * 0.5f});
        m_sortLabel->setColor({255, 255, 255});
        face->addChild(m_sortLabel, 1);

        auto* sortBtn = CCMenuItemExt::createSpriteExtra(face, [this](CCMenuItemSpriteExtra*) {
            m_sortByName = !m_sortByName;
            if (m_sortIdleBg) m_sortIdleBg->setVisible(!m_sortByName);
            if (m_sortActiveBg) m_sortActiveBg->setVisible(m_sortByName);
            if (m_sortLabel) {
                m_sortLabel->setString(m_sortByName ? "A-Z" : text("Nuevo", "Newest"));
                m_sortLabel->limitLabelWidth(46.f, 0.24f, 0.12f);
            }
            m_page = 0;
            refresh(true);
        });
        sortBtn->setScale(1.f);
        sortBtn->m_baseScale = 1.f;
        sortBtn->m_scaleMultiplier = 1.05f;
        sortBtn->setPosition({x - sortSize.width * 0.5f, barY});
        m_chromeMenu->addChild(sortBtn);
        x -= sortSize.width + 5.f;
    }

    float const searchLeft = innerLeft + 6.f;
    float const searchRight = x - 1.f;
    float const searchW = std::max(72.f, searchRight - searchLeft);
    constexpr float kSearchScale = 0.64f;

    m_search = TextInput::create(searchW / kSearchScale, text("Buscar por nombre o autor...", "Search by name or author..."), "chatFont.fnt");
    m_search->setCommonFilter(CommonFilter::Text);
    m_search->setMaxCharCount(48);
    m_search->setScale(kSearchScale);
    m_search->setPosition({searchLeft + searchW * 0.5f, barY});
    addChild(m_search, 6);

    auto* clearMenu = paimon::ui::makeZeroMenu("shop-clear-search-menu"_spr);
    addChild(clearMenu, 7);
    m_clearSearch = paimon::ui::makeFrameButton("GJ_deleteIcon_001.png", 0.36f, [this] {
        if (m_search) m_search->setString("");
        m_page = 0;
        refresh();
    });
    m_clearSearch->setPosition({searchRight - 10.f, barY});
    m_clearSearch->setVisible(false);
    clearMenu->addChild(m_clearSearch);

    WeakRef<PaimonShopLayer> weak = this;
    m_search->setCallback([weak](std::string const& value) {
        if (auto self = weak.lock()) {
            if (self->m_clearSearch) self->m_clearSearch->setVisible(!value.empty());
            self->m_page = 0;
            auto const generation = ++self->m_searchDebounce;
            paimon::scheduleMainThreadDelay(0.18f, [weak, generation] {
                if (auto current = weak.lock();
                    current && current->getParent() && current->m_searchDebounce == generation) {
                    current->refresh();
                }
            });
        }
    });
}

void PaimonShopLayer::buildBottomBar() {
    float const stageX = kPad + m_railW + kPanelGap;
    float const stageW = m_winSize.width - stageX - kPad;
    float const innerLeft = stageX + 9.f;
    float const innerW = stageW - 18.f;
    float const botY = kPad + 20.f;

    m_status = paimon::ui::makeLabel("", std::max(70.f, innerW - 106.f), 0.24f, {220, 232, 248});
    m_status->setAnchorPoint({0.f, 0.5f});
    m_status->setPosition({innerLeft + 8.f, botY});
    addChild(m_status, 5);

    float const nextX = innerLeft + innerW - 14.f;
    float const pageX = nextX - 28.f;
    float const prevX = pageX - 28.f;

    m_next = paimon::ui::makeFrameButton("GJ_arrow_03_001.png", 0.42f, [this] {
        ++m_page;
        refresh(true);
    });
    if (auto* arrow = typeinfo_cast<CCSprite*>(m_next->getNormalImage())) arrow->setFlipX(true);
    m_next->setPosition({nextX, botY});
    m_chromeMenu->addChild(m_next);

    m_pageLabel = paimon::ui::makeLabel("1 / 1", 36.f, 0.25f, paimon::ui::palette::text);
    m_pageLabel->setPosition({pageX, botY});
    addChild(m_pageLabel, 5);

    m_previous = paimon::ui::makeFrameButton("GJ_arrow_03_001.png", 0.42f, [this] {
        if (m_page > 0) {
            --m_page;
            refresh(true);
        }
    });
    m_previous->setPosition({prevX, botY});
    m_chromeMenu->addChild(m_previous);
}

void PaimonShopLayer::updateRailSelection(std::array<size_t, 5> const& counts) {
    for (size_t i = 0; i < m_railItems.size(); ++i) {
        auto& item = m_railItems[i];
        bool const active = item.filterValue == m_filter;
        if (item.activeBg) item.activeBg->setVisible(active);
        if (item.idleBg) item.idleBg->setVisible(!active);
        if (item.label) item.label->setColor(active ? paimon::ui::palette::text : ccColor3B{220, 228, 240});
        if (item.count) {
            size_t const value = i < counts.size() ? counts[i] : 0;
            item.count->setString(fmt::format("{}", value).c_str());
            item.count->limitLabelWidth(18.f, 0.20f, 0.12f);
            item.count->setColor(active ? item.accent : theme::kMutedText);
        }
    }
}

std::function<void()> PaimonShopLayer::refreshCallback() {
    WeakRef<PaimonShopLayer> weak = this;
    return [weak] { if (auto self = weak.lock(); self && self->getParent()) self->refresh(); };
}

void PaimonShopLayer::refresh(bool animate) {
    m_cards->removeAllChildren();
    m_content->removeAllChildren();

    {
        bool const restoreEnabled = hasConfigurationBackup();
        m_restore->setEnabled(restoreEnabled);
        m_restore->setOpacity(restoreEnabled ? 255 : 105);
        if (m_restoreActiveBg) m_restoreActiveBg->setVisible(restoreEnabled);
        if (m_restoreIdleBg) m_restoreIdleBg->setVisible(!restoreEnabled);
        if (m_restoreLabel) m_restoreLabel->setColor(restoreEnabled ? paimon::ui::palette::text : ccColor3B{165, 175, 190});
    }

    if (m_clearSearch && m_search) {
        m_clearSearch->setVisible(!m_search->getString().empty());
    }

    auto entries = localLibrary().list();
    if (!entries) {
        updateRailSelection({0, 0, 0, 0, 0});
        m_status->setString("");
        if (m_pageLabel) {
            m_pageLabel->setString("1 / 1");
            m_pageLabel->limitLabelWidth(36.f, 0.25f, 0.12f);
        }
        m_previous->setEnabled(false);
        m_previous->setOpacity(85);
        m_next->setEnabled(false);
        m_next->setOpacity(85);
        showEmptyState(EmptyKind::Error, entries.unwrapErr());
        return;
    }

    auto& listings = entries.unwrap();
    std::array<size_t, 5> counts{listings.size(), 0, 0, 0, 0};
    for (auto const& item : listings) {
        auto const idx = static_cast<size_t>(item.category) + 1;
        if (idx >= 1 && idx < counts.size()) ++counts[idx];
    }
    updateRailSelection(counts);

    size_t const total = listings.size();
    auto query = m_search ? lower(m_search->getString()) : std::string{};
    std::erase_if(listings, [this, &query](Listing const& item) {
        return (m_filter >= 0 && static_cast<int>(item.category) != m_filter)
            || (!query.empty() && lower(item.title + " " + item.author).find(query) == std::string::npos);
    });

    if (m_sortByName) {
        std::stable_sort(listings.begin(), listings.end(), [](auto const& a, auto const& b) {
            auto const la = lower(a.title);
            auto const lb = lower(b.title);
            if (la != lb) return la < lb;
            return a.createdAt > b.createdAt;
        });
    } else {
        std::stable_sort(listings.begin(), listings.end(), [](auto const& a, auto const& b) {
            return a.createdAt > b.createdAt;
        });
    }

    size_t const pages = std::max(size_t{1}, (listings.size() + kPageSize - 1) / kPageSize);
    m_page = std::min(m_page, pages - 1);

    bool const canPrev = m_page > 0;
    bool const canNext = m_page + 1 < pages;
    m_previous->setEnabled(canPrev);
    m_previous->setOpacity(canPrev ? 255 : 85);
    m_next->setEnabled(canNext);
    m_next->setOpacity(canNext ? 255 : 85);

    if (m_pageLabel) {
        m_pageLabel->setString(fmt::format("{} / {}", m_page + 1, pages).c_str());
        m_pageLabel->limitLabelWidth(36.f, 0.25f, 0.12f);
    }

    float const stageX = kPad + m_railW + kPanelGap;
    float const stageW = m_winSize.width - stageX - kPad;
    float const innerLeft = stageX + 9.f;
    float const innerW = stageW - 18.f;

    bool const filtered = m_filter >= 0 || !query.empty();
    std::string statusText = filtered
        ? fmt::format("{} / {} presets", listings.size(), total)
        : fmt::format("{} presets", total);
    if (m_filter >= 0) {
        statusText += fmt::format("  -  {}", categoryName(static_cast<Category>(m_filter)));
    }
    m_status->setString(statusText.c_str());
    m_status->limitLabelWidth(std::max(70.f, innerW - 106.f), 0.24f, 0.12f);

    if (listings.empty()) {
        showEmptyState(total > 0 ? EmptyKind::NoResults : EmptyKind::Library);
        return;
    }

    float const panelTop = m_winSize.height - kPad;
    float const canvasBottom = kPad + 37.f;
    float const canvasTop = panelTop - 45.f;
    float const gridLeft = innerLeft + 8.f;
    float const gridW = innerW - 16.f;
    float const gridTop = canvasTop - 8.f;
    float const gridBottom = canvasBottom + 8.f;
    CCSize const card{(gridW - kColumnGap) * 0.5f, (gridTop - gridBottom - kRowGap) * 0.5f};

    for (size_t i = m_page * kPageSize; i < std::min(listings.size(), (m_page + 1) * kPageSize); ++i) {
        auto const slot = i - m_page * kPageSize;
        auto* button = makeCard(listings[i], card);
        button->setPosition({
            gridLeft + card.width * 0.5f + static_cast<float>(slot % 2) * (card.width + kColumnGap),
            gridTop - card.height * 0.5f - static_cast<float>(slot / 2) * (card.height + kRowGap)
        });
        m_cards->addChild(button);
        if (animate) paimon::ui::animateIn(button, 0.03f * static_cast<float>(slot));
    }
}

CCMenuItemSpriteExtra* PaimonShopLayer::makeCard(Listing const& entry, CCSize size) {
    auto const color = categoryColor(entry.category);
    auto* face = CCNode::create();
    face->setContentSize(size);

    if (auto* shell = makeGDFrame("GJ_square05.png", size, 0.48f)) {
        face->addChild(shell, 0);
    }
    if (auto* border = makeGDFrame("GJ_square07.png", size, 0.48f, 105, color)) {
        face->addChild(border, 5);
    }

    std::string previewEncoded;
    if (auto cacheIt = m_previewCache.find(entry.id); cacheIt != m_previewCache.end()) {
        previewEncoded = cacheIt->second;
    } else {
        auto preset = localLibrary().read(entry.id);
        if (preset) previewEncoded = preset.unwrap().preview;
        if (m_previewCache.size() >= 64) m_previewCache.clear();
        m_previewCache.emplace(entry.id, previewEncoded);
    }

    float const bannerW = size.width - 10.f;
    float const bannerH = std::max(40.f, size.height - 38.f);
    CCPoint const bannerPos{5.f, size.height - 5.f - bannerH};

    auto* bannerBg = paimon::ui::makeInset({bannerW, bannerH}, 165);
    bannerBg->setPosition(bannerPos);
    face->addChild(bannerBg, 1);

    bool renderedPreview = false;
    if (auto* tex = loadPreviewTexture(previewEncoded)) {
        if (auto* sprite = CCSprite::createWithTexture(tex)) {
            auto const texSize = tex->getContentSize();
            float const drawW = std::max(4.f, bannerW - 2.f);
            float const drawH = std::max(4.f, bannerH - 2.f);
            if (texSize.width > 0.f && texSize.height > 0.f) {
                float const targetAspect = drawW / drawH;
                float const texAspect = texSize.width / texSize.height;
                float rectW = texSize.width;
                float rectH = texSize.height;
                float rectX = 0.f;
                float rectY = 0.f;
                if (texAspect > targetAspect) {
                    rectW = texSize.height * targetAspect;
                    rectX = (texSize.width - rectW) * 0.5f;
                } else {
                    rectH = texSize.width / targetAspect;
                    rectY = (texSize.height - rectH) * 0.5f;
                }
                sprite->setTextureRect({rectX, rectY, rectW, rectH});
                sprite->setScale(drawW / std::max(1.f, rectW));
                sprite->setPosition({bannerPos.x + bannerW * 0.5f, bannerPos.y + bannerH * 0.5f});
                face->addChild(sprite, 2);
                renderedPreview = true;
            }
        }
    }
    if (!renderedPreview) {
        auto* placeholder = paimon::ui::makeLabel(text("Vista previa PNG", "PNG preview"), bannerW - 14.f, 0.24f, theme::kMutedText);
        placeholder->setPosition({bannerPos.x + bannerW * 0.5f, bannerPos.y + bannerH * 0.5f});
        face->addChild(placeholder, 2);
    }

    if (auto* bannerFrame = makeGDFrame("GJ_square07.png", {bannerW, bannerH}, 0.35f, 130)) {
        bannerFrame->setPosition(bannerPos);
        face->addChild(bannerFrame, 3);
    }

    // Floating Category Pill (top-left of banner)
    {
        auto* catLabel = CCLabelBMFont::create(categoryName(entry.category), "bigFont.fnt");
        catLabel->limitLabelWidth(bannerW * 0.56f, 0.19f, 0.10f);
        catLabel->setColor(color);
        float const pillW = catLabel->getScaledContentSize().width + 10.f;
        float const pillH = 13.f;
        CCPoint const pillPos{bannerPos.x + 5.f, bannerPos.y + bannerH - pillH - 5.f};
        auto* pillBg = paimon::ui::makeInset({pillW, pillH}, 185);
        pillBg->setPosition(pillPos);
        face->addChild(pillBg, 4);
        catLabel->setPosition({pillPos.x + pillW * 0.5f, pillPos.y + pillH * 0.5f});
        face->addChild(catLabel, 4);
    }

    // Floating Age Pill (top-right of banner)
    if (auto age = ageText(entry.createdAt); !age.empty()) {
        auto* ageLabel = CCLabelBMFont::create(age.c_str(), "bigFont.fnt");
        ageLabel->limitLabelWidth(bannerW * 0.34f, 0.18f, 0.10f);
        ageLabel->setColor({220, 230, 245});
        float const pillW = ageLabel->getScaledContentSize().width + 9.f;
        float const pillH = 13.f;
        CCPoint const pillPos{bannerPos.x + bannerW - pillW - 5.f, bannerPos.y + bannerH - pillH - 5.f};
        auto* pillBg = paimon::ui::makeInset({pillW, pillH}, 165);
        pillBg->setPosition(pillPos);
        face->addChild(pillBg, 4);
        ageLabel->setPosition({pillPos.x + pillW * 0.5f, pillPos.y + pillH * 0.5f});
        face->addChild(ageLabel, 4);
    }

    // Bottom Metadata Strip
    auto* titleLabel = paimon::ui::makeLabel(entry.title.c_str(), size.width - 16.f, 0.30f, paimon::ui::palette::text);
    titleLabel->setAnchorPoint({0.f, 0.5f});
    titleLabel->setPosition({8.f, 22.f});
    face->addChild(titleLabel, 4);

    auto* authorLabel = paimon::ui::makeLabel(
        fmt::format("{} {}", text("por", "by"), entry.author).c_str(),
        size.width - 60.f, 0.21f, paimon::ui::palette::gold);
    authorLabel->setAnchorPoint({0.f, 0.5f});
    authorLabel->setPosition({8.f, 10.f});
    face->addChild(authorLabel, 4);

    auto* openCue = paimon::ui::makeLabel(text("Abrir >", "Open >"), 44.f, 0.20f, color);
    openCue->setAnchorPoint({1.f, 0.5f});
    openCue->setPosition({size.width - 8.f, 10.f});
    face->addChild(openCue, 4);

    auto* button = CCMenuItemExt::createSpriteExtra(face, [weak = WeakRef(this), id = entry.id](auto*) {
        if (auto self = weak.lock()) self->openPreset(id);
    });
    button->setScale(1.f);
    button->m_baseScale = 1.f;
    button->m_scaleMultiplier = 1.025f;
    return button;
}

void PaimonShopLayer::showEmptyState(EmptyKind kind, std::string const& detail) {
    float const stageX = kPad + m_railW + kPanelGap;
    float const stageW = m_winSize.width - stageX - kPad;
    float const innerW = stageW - 18.f;
    float const centerX = stageX + stageW * 0.5f;
    float const panelTop = m_winSize.height - kPad;
    float const canvasBottom = kPad + 37.f;
    float const canvasTop = panelTop - 45.f;
    float const canvasH = std::max(40.f, canvasTop - canvasBottom);
    float const middle = (canvasTop + canvasBottom) * 0.5f;

    float const cardW = std::min(innerW - 24.f, 326.f);
    float const cardH = std::min(canvasH - 18.f, 178.f);

    if (auto* hero = makeGDFrame("GJ_square05.png", {cardW, cardH}, 0.52f)) {
        hero->setPosition({centerX - cardW * 0.5f, middle - cardH * 0.5f});
        m_content->addChild(hero, 0);
    }
    if (auto* border = makeGDFrame("GJ_square07.png", {cardW, cardH}, 0.52f, 95)) {
        border->setPosition({centerX - cardW * 0.5f, middle - cardH * 0.5f});
        m_content->addChild(border, 1);
    }

    float const mascotY = middle + cardH * 0.22f;
    auto* mascot = CCSprite::create("paim_Paimon.png"_spr);
    if (mascot && !mascot->isUsingFallback()) {
        float const height = mascot->getContentSize().height;
        mascot->setScale(height > 0.f ? 46.f / height : 0.1f);
        mascot->setPosition({centerX, mascotY});
        if (kind == EmptyKind::Error) mascot->setColor({255, 150, 150});
        m_content->addChild(mascot, 2);
        if (paimon::ui::motionEnabled()) {
            mascot->runAction(CCRepeatForever::create(CCSequence::create(
                CCEaseSineInOut::create(CCMoveBy::create(0.85f, {0.f, 2.5f})),
                CCEaseSineInOut::create(CCMoveBy::create(0.85f, {0.f, -2.5f})),
                nullptr
            )));
        }
    }

    char const* title = kind == EmptyKind::Library ? text("Tu biblioteca esta vacia", "Your library is empty")
        : kind == EmptyKind::NoResults ? text("Sin resultados", "No results")
        : text("No se pudo abrir la biblioteca", "Could not open the library");
    std::string body = kind == EmptyKind::Library
        ? text("Guarda tus ajustes actuales como preset o importa un JSON compartido.",
               "Save your current settings as a preset or import a shared JSON.")
        : kind == EmptyKind::NoResults
        ? text("Ningun preset coincide con la busqueda o la categoria.", "No preset matches the search or category.")
        : detail;

    auto* heading = paimon::ui::makeTitle(title, cardW - 32.f, 0.48f);
    heading->setPosition({centerX, middle - 5.f});
    m_content->addChild(heading, 2);

    auto* divider = paimon::ui::makeDivider(cardW - 56.f, paimon::ui::palette::gold, 110);
    divider->setPosition({centerX, middle - 16.f});
    m_content->addChild(divider, 2);

    auto* message = paimon::ui::makeText(body.c_str(), cardW - 36.f, 0.46f, {215, 224, 240}, kCCTextAlignmentCenter);
    message->setPosition({centerX, middle - 31.f});
    m_content->addChild(message, 2);

    std::vector<CCMenuItemSpriteExtra*> actions;
    if (kind == EmptyKind::Library) {
        actions.push_back(makeNativeGDButton(
            text("+ Crear preset", "+ Create preset"),
            {116.f, 24.f},
            "GJ_button_01.png",
            [this] { createPreset(); },
            "bigFont.fnt",
            0.25f
        ));
        actions.push_back(makeNativeGDButton(
            text("Importar JSON", "Import JSON"),
            {112.f, 24.f},
            "GJ_button_02.png",
            [this] { importPreset(); },
            "bigFont.fnt",
            0.25f
        ));
    } else if (kind == EmptyKind::NoResults) {
        actions.push_back(makeNativeGDButton(
            text("Limpiar filtros", "Clear filters"),
            {118.f, 24.f},
            "GJ_button_04.png",
            [weak = WeakRef(this)] {
                Loader::get()->queueInMainThread([weak] {
                    if (auto self = weak.lock(); self && self->getParent()) {
                        self->clearFilters();
                    }
                });
            },
            "bigFont.fnt",
            0.25f
        ));
    }
    if (actions.empty()) return;

    constexpr float kGap = 10.f;
    float rowW = kGap * static_cast<float>(actions.size() - 1);
    for (auto* action : actions) rowW += action->getContentSize().width;
    float x = centerX - rowW * 0.5f;
    float const actionY = middle - cardH * 0.5f + 21.f;
    for (auto* action : actions) {
        float const width = action->getContentSize().width;
        action->setPosition({x + width * 0.5f, actionY});
        m_cards->addChild(action);
        x += width + kGap;
    }
}

void PaimonShopLayer::clearFilters() {
    m_filter = -1;
    m_page = 0;
    if (m_search) m_search->setString("");
    refresh(true);
}

void PaimonShopLayer::openPreset(std::string const& id) {
    auto preset = localLibrary().read(id);
    if (!preset) { showShopError(preset.unwrapErr()); return; }
    if (auto* popup = ShopPresetPopup::create(id, preset.unwrap(), refreshCallback())) popup->show();
}

void PaimonShopLayer::createPreset() {
    if (auto* popup = ShopCreatePopup::create(refreshCallback())) popup->show();
}

void PaimonShopLayer::importPreset() {
    WeakRef<PaimonShopLayer> weak = this;
    pt::pickJson([weak](auto result) {
        auto self = weak.lock();
        if (!self || !self->getParent()) return;
        if (!result) { showShopError(result.unwrapErr()); return; }
        if (!result.unwrap()) return;
        auto bytes = paimon::file::readBytes(*result.unwrap(), kMaxPresetBytes);
        if (bytes.empty()) { showShopError(text("Archivo vacio, ilegible o mayor a 2 MB.", "File is empty, unreadable or larger than 2 MB.")); return; }
        auto json = parseBoundedJson(std::string_view(reinterpret_cast<char const*>(bytes.data()), bytes.size()));
        if (!json) { showShopError(text("JSON invalido.", "Invalid JSON.")); return; }
        auto preset = presetFromJson(json.unwrap());
        if (!preset) { showShopError(preset.unwrapErr()); return; }
        std::vector<uint8_t> png;
        paimon::base64Decode(preset.unwrap().preview, png);
        auto decoded = ImageLoadHelper::loadWithSTBFromMemory(png.data(), png.size(), false);
        if (!decoded.success || !decoded.texture) { showShopError(text("La preview PNG esta danada.", "PNG preview is damaged.")); return; }
        decoded.texture->release();
        auto added = localLibrary().add(preset.unwrap());
        if (!added) { showShopError(added.unwrapErr()); return; }
        self->clearFilters();
        PaimonNotify::show(text("Preset importado. Abrelo para aplicarlo.", "Preset imported. Open it to apply."), NotificationIcon::Success);
    });
}

void PaimonShopLayer::restoreBackup() {
    WeakRef<PaimonShopLayer> weak = this;
    geode::createQuickPopup("Paimon Shop", text("Restaurar los ajustes anteriores al ultimo preset aplicado?", "Restore the settings from before the last applied preset?"),
        text("Cancelar", "Cancel"), text("Restaurar", "Restore"), [weak](auto*, bool confirmed) {
            auto self = weak.lock();
            if (!confirmed || !self || !self->getParent()) return;
            auto result = restoreConfiguration();
            if (!result) { showShopError(result.unwrapErr()); return; }
            self->refresh();
            PaimonNotify::show(text("Ajustes anteriores restaurados.", "Previous settings restored."), NotificationIcon::Success);
        });
}

void PaimonShopLayer::keyBackClicked() { CCDirector::get()->popScene(); }
} // namespace paimon::shop
