#include "PaiAssetPickerPopup.hpp"
#include "../kernel/PaimonAssetResolver.hpp"

#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <algorithm>
#include <array>

using namespace geode::prelude;

namespace paimon::mods {

namespace {

using paimon::loc::tx;

ccColor3B sourceColor(std::string const& src) {
    if (src == "Custom") return paimon::ui::palette::success;
    if (src == "Geode") return paimon::ui::palette::info;
    if (src == "Paimbnails") return paimon::ui::palette::violet;
    return paimon::ui::palette::gold;
}

} // namespace

PaiAssetPickerPopup* PaiAssetPickerPopup::create(
    PmodDocument* doc,
    std::function<void(std::string const& spriteSpec)> onPicked) {
    auto* ret = new PaiAssetPickerPopup();
    if (ret && ret->init(doc, std::move(onPicked))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool PaiAssetPickerPopup::init(PmodDocument* doc, std::function<void(std::string const&)> onPicked) {
    if (!PaimonPopup::init(450.f, 290.f)) return false;
    m_doc = doc;
    m_onPicked = std::move(onPicked);

    setTitle(tx("Assets de GD, Geode y PNG Custom", "GD, Geode & Custom PNG Assets"), "goldFont.fnt", 0.62f, 16.f);

    auto size = m_mainLayer->getContentSize();

    // Search input + Import PNG button
    float searchW = m_doc ? 278.f : 416.f;
    m_searchInput = TextInput::create(searchW, tx("Buscar sprite (ej. star, btn, icon, geode, custom)...", "Search sprite (e.g. star, btn, icon, geode, custom)..."));
    m_searchInput->setAnchorPoint({0.f, 0.5f});
    m_searchInput->setPosition({16.f, size.height - 46.f});
    m_searchInput->setCallback([this](std::string const& text) {
        m_query = text;
        rebuildGrid();
    });
    m_mainLayer->addChild(m_searchInput, 4);

    if (m_doc) {
        auto* topMenu = paimon::ui::makeZeroMenu();
        m_mainLayer->addChild(topMenu, 5);
        auto* importBtn = paimon::ui::makeButton(tx("+ Importar PNG", "+ Import PNG"), [this] {
            onImportCustomPng();
        }, paimon::ui::Btn::Green, 128.f, 0.44f);
        importBtn->setPosition({size.width - 80.f, size.height - 46.f});
        topMenu->addChild(importBtn);
    }

    // Category filter bar
    m_catMenu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(m_catMenu, 5);
    rebuildCategoryButtons();

    // Counter label
    m_countLabel = paimon::ui::makeLabel("", 416.f, 0.30f, paimon::ui::palette::muted);
    m_countLabel->setAnchorPoint({0.f, 0.5f});
    m_countLabel->setPosition({18.f, size.height - 86.f});
    m_mainLayer->addChild(m_countLabel, 4);

    // Scroll grid container
    CCSize gridSize{size.width - 32.f, size.height - 110.f};
    auto* gridBg = paimon::ui::makeInset(gridSize, 105);
    gridBg->setPosition({16.f, 14.f});
    m_mainLayer->addChild(gridBg, 2);

    m_scroll = ScrollLayer::create(gridSize);
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({16.f, 14.f});
    m_scroll->setStealingTouches(true);
    m_mainLayer->addChild(m_scroll, 4);

    rebuildGrid();
    return true;
}

void PaiAssetPickerPopup::rebuildCategoryButtons() {
    if (!m_catMenu) return;
    m_catMenu->removeAllChildren();

    auto size = m_mainLayer->getContentSize();
    struct CatDef { char const* key; char const* es; char const* en; };
    static constexpr std::array<CatDef, 6> kCats = {{
        {"all", "Todos", "All"},
        {"buttons", "Botones", "Buttons"},
        {"icons", "Iconos", "Icons"},
        {"geode", "Geode", "Geode"},
        {"paimon", "Paimbnails", "Paimbnails"},
        {"custom", "Custom PNG", "Custom PNG"},
    }};

    float x = 16.f;
    float y = size.height - 70.f;
    float btnW = 66.f;
    for (auto const& c : kCats) {
        bool active = (m_category == c.key);
        std::string key = c.key;
        auto* btn = paimon::ui::makeButton(tx(c.es, c.en), [this, key] {
            m_category = key;
            Ref<PaiAssetPickerPopup> self = this;
            geode::queueInMainThread([self] {
                if (!self || !self->getParent()) return;
                self->rebuildCategoryButtons();
                self->rebuildGrid();
            });
        }, active ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray, btnW, 0.36f);
        btn->setPosition({x + btnW * 0.5f, y});
        m_catMenu->addChild(btn);
        x += btnW + 4.f;
    }
}

void PaiAssetPickerPopup::rebuildGrid() {
    if (!m_scroll) return;
    auto* content = m_scroll->m_contentLayer;
    content->removeAllChildren();

    auto entries = enumerateAssets(m_query, m_category, m_doc, 220);
    if (m_countLabel) {
        m_countLabel->setString(fmt::format(
            fmt::runtime(tx("Mostrando {} recursos cargados (haz clic en cualquiera para usarlo)", "Showing {} loaded assets (click any to use)")),
            entries.size()).c_str());
    }

    constexpr int kCols = 4;
    constexpr float kTileW = 98.f;
    constexpr float kTileH = 62.f;
    constexpr float kGapX = 6.f;
    constexpr float kGapY = 6.f;
    float viewW = m_scroll->getContentSize().width;
    float viewH = m_scroll->getContentSize().height;

    if (entries.empty()) {
        content->setContentSize({viewW, viewH});
        auto* emptyLbl = paimon::ui::makeLabel(
            m_category == "custom"
                ? tx("Aun no hay PNGs custom. Pulsa '+ Importar PNG' arriba.", "No custom PNGs yet. Press '+ Import PNG' above.")
                : tx("Sin coincidencias en los recursos cargados.", "No matching loaded assets."),
            viewW - 24.f, 0.38f, paimon::ui::palette::muted);
        emptyLbl->setPosition({viewW * 0.5f, viewH * 0.55f});
        content->addChild(emptyLbl);
        m_scroll->moveToTop();
        return;
    }

    int rows = static_cast<int>((entries.size() + kCols - 1) / kCols);
    float totalH = std::max(viewH, static_cast<float>(rows) * (kTileH + kGapY) + 12.f);
    content->setContentSize({viewW, totalH});

    auto* menu = paimon::ui::makeZeroMenu();
    menu->setContentSize({viewW, totalH});
    content->addChild(menu, 2);

    float startX = (viewW - (kCols * kTileW + (kCols - 1) * kGapX)) * 0.5f;
    for (size_t i = 0; i < entries.size(); ++i) {
        int r = static_cast<int>(i / kCols);
        int c = static_cast<int>(i % kCols);
        float tx = startX + static_cast<float>(c) * (kTileW + kGapX);
        float ty = totalH - 6.f - static_cast<float>(r + 1) * kTileH - static_cast<float>(r) * kGapY;

        auto const& e = entries[i];
        auto* tileNode = CCNode::create();
        tileNode->setContentSize({kTileW, kTileH});

        auto* card = paimon::ui::makeInset({kTileW, kTileH}, 130);
        card->setPosition({0.f, 0.f});
        tileNode->addChild(card, 0);

        if (auto* preview = createSpriteForAssetSpec(e.spec, m_doc)) {
            auto ps = preview->getContentSize();
            float maxW = 42.f;
            float maxH = 30.f;
            if (ps.width > 0.f && ps.height > 0.f) {
                float sc = std::min(maxW / ps.width, maxH / ps.height);
                preview->setScale(std::min(sc, 1.35f));
            }
            preview->setPosition({kTileW * 0.5f, kTileH * 0.58f});
            tileNode->addChild(preview, 1);
        }

        auto* badge = paimon::ui::makeLabel(e.source.c_str(), 44.f, 0.22f, sourceColor(e.source));
        badge->setAnchorPoint({1.f, 1.f});
        badge->setPosition({kTileW - 4.f, kTileH - 3.f});
        tileNode->addChild(badge, 2);

        std::string shortName = e.displayName;
        if (shortName.size() > 16) shortName = shortName.substr(0, 15) + "..";
        auto* nameLbl = paimon::ui::makeLabel(shortName.c_str(), kTileW - 8.f, 0.23f, paimon::ui::palette::text);
        nameLbl->setPosition({kTileW * 0.5f, 9.f});
        tileNode->addChild(nameLbl, 2);

        std::string pickedSpec = e.spec;
        auto* item = CCMenuItemExt::createSpriteExtra(tileNode, [this, pickedSpec](CCMenuItemSpriteExtra*) {
            if (m_onPicked) m_onPicked(pickedSpec);
            this->onClose(nullptr);
        });
        item->setPosition({tx + kTileW * 0.5f, ty + kTileH * 0.5f});
        menu->addChild(item);
    }

    m_scroll->moveToTop();
}

void PaiAssetPickerPopup::onImportCustomPng() {
    if (!m_doc) return;
    Ref<PaiAssetPickerPopup> self = this;
    pt::pickImage([self](geode::Result<std::optional<std::filesystem::path>> res) {
        if (!res || !res.unwrap().has_value()) return;
        if (!self || !self->m_doc) return;
        std::string spec;
        std::string err;
        if (importCustomAssetFile(*res.unwrap(), *self->m_doc, spec, err)) {
            PaimonNotify::show(tx("PNG custom importado en el .pmod!", "Custom PNG imported into .pmod!"), NotificationIcon::Success);
            self->m_category = "custom";
            self->m_query.clear();
            if (self->m_searchInput) self->m_searchInput->setString("");
            self->rebuildCategoryButtons();
            self->rebuildGrid();
        } else {
            PaimonNotify::show(err, NotificationIcon::Error);
        }
    });
}

} // namespace paimon::mods
