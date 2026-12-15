#include "../../../utils/FilesystemPath.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "IconGalleryLayer.hpp"

#include "IconActionSheet.hpp"
#include "IconEditorLayer.hpp"
#include "IconHelpPopup.hpp"
#include "IconMakerKit.hpp"
#include "IconMakerUI.hpp"
#include "IconNamePopup.hpp"
#include "NewIconPopup.hpp"
#include "../data/IconAnatomy.hpp"
#include "../persist/IconProjectStore.hpp"
#include "../services/IconApplier.hpp"
#include "../services/IconBuildService.hpp"
#include "../services/MoreIconsBridge.hpp"
#include "../services/IconShare.hpp"
#include "../services/IconThumbs.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <Geode/ui/ScrollLayer.hpp>

#include <algorithm>
#include <cctype>
#include <ctime>

using namespace geode::prelude;
namespace kit = paimon::icon_maker::gdkit;
namespace mkui = paimon::icon_maker::ui;

namespace paimon::icon_maker {

namespace {

constexpr float kHeaderH = 74.f;
constexpr float kCardW = 122.f;
constexpr float kCardH = 142.f;
constexpr float kCardGap = 10.f;

std::string formatDate(std::int64_t unixMs) {
    if (unixMs <= 0) return "-";
    std::time_t t = static_cast<std::time_t>(unixMs / 1000);
    std::tm tmv{};
#ifdef GEODE_IS_WINDOWS
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%d/%m/%Y", &tmv);
    return buf;
}

std::string lowered(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool isInUse(IconIndexEntry const& entry) {
    if (MoreIconsBridge::available()) {
        return MoreIconsBridge::activeOursSlotId(entry.type) == entry.id;
    }
    return IconApplier::get().activeFor(entry.type) == entry.id;
}

IconIndexEntry const* entryFor(std::string const& id) {
    for (auto const& entry : IconProjectStore::get().list()) {
        if (entry.id == id) return &entry;
    }
    return nullptr;
}

CCSprite* makeTrashSprite() {
    if (auto* spr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_trashBtn_001.png")) {
        return spr;
    }
    return paimon::SpriteHelper::safeCreateWithFrameName("GJ_deleteIcon_001.png");
}

}  // anonymous namespace

IconGalleryLayer* IconGalleryLayer::create() {
    auto* ret = new IconGalleryLayer();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

CCScene* IconGalleryLayer::scene() {
    auto* scene = CCScene::create();
    scene->addChild(IconGalleryLayer::create());
    return scene;
}

void IconGalleryLayer::open() {
    if (auto* layer = IconGalleryLayer::create()) {
        geode::pushSceneWithLayer(layer);
    }
}

bool IconGalleryLayer::init() {
    if (!CCLayer::init()) return false;
    setKeypadEnabled(true);
    setID("icon-maker-gallery"_spr);

    IconProjectStore::get().loadIndex();

    buildBackground();
    buildHeader();

    auto win = CCDirector::get()->getWinSize();
    m_scrollHost = CCNode::create();
    m_scrollHost->setPosition({20.f, 34.f});
    addChild(m_scrollHost, 5);

    m_statusLabel = CCLabelBMFont::create("", "chatFont.fnt");
    if (m_statusLabel) {
        m_statusLabel->setScale(0.5f);
        m_statusLabel->setColor(kit::kDescColor);
        m_statusLabel->setPosition({win.width / 2.f, 16.f});
        addChild(m_statusLabel, 6);
    }

    rebuildGrid();
    scheduleUpdate();
    return true;
}

void IconGalleryLayer::buildBackground() {
    paimon::ui::decorateScene(this);
}

void IconGalleryLayer::buildHeader() {
    using paimon::loc::tx;
    auto win = CCDirector::get()->getWinSize();

    if (auto* title = CCLabelBMFont::create(tx("Mis iconos", "My Icons"), "goldFont.fnt")) {
        title->setAnchorPoint({0.f, 0.5f});
        title->setScale(0.66f);
        title->setPosition({44.f, win.height - 22.f});
        addChild(title, 5);
    }

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    addChild(menu, 10);

    if (auto* spr = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png")) {
        spr->setScale(0.62f);
        auto* back = CCMenuItemExt::createSpriteExtra(spr,
            [this](CCMenuItemSpriteExtra*) { this->onBack(); });
        back->setPosition({20.f, win.height - 22.f});
        menu->addChild(back);
    }

    float x = win.width - 18.f;
    auto addButton = [&](char const* label, paimon::ui::Btn skin,
                         std::function<void()> action) {
        auto* btn = paimon::ui::makeButton(label, std::move(action), skin, 64.f, 0.55f);
        x -= btn->getScaledContentSize().width / 2.f;
        btn->setPosition({x, win.height - 22.f});
        menu->addChild(btn);
        x -= btn->getScaledContentSize().width / 2.f + 6.f;
        return btn;
    };

    paimon::ui::matchButtonLabels({
        addButton(tx("Crear", "Create"), paimon::ui::Btn::Green, [this] { this->onNewIcon(); }),
        addButton(tx("Importar", "Import"), paimon::ui::Btn::Blue, [this] { this->onImportIcon(); }),
    });

    if (auto* info = CCSprite::createWithSpriteFrameName("GJ_infoIcon_001.png")) {
        info->setScale(0.6f);
        auto* help = CCMenuItemExt::createSpriteExtra(info,
            [](CCMenuItemSpriteExtra*) {
                if (auto* p = IconHelpPopup::create()) p->show();
            });
        x -= help->getScaledContentSize().width / 2.f + 2.f;
        help->setPosition({x, win.height - 22.f});
        menu->addChild(help);
    }

    auto* sortMenu = CCMenu::create();
    sortMenu->setPosition({0.f, 0.f});
    addChild(sortMenu, 10);

    float const rowCY = win.height - 52.f;
    float const tabsW = std::clamp(win.width * 0.34f, 150.f, 210.f);
    auto* tabs = kit::makeTabBar(tabsW,
        {tx("Recientes", "Recent"), tx("Nombre", "Name"), tx("Creacion", "Created")}, 0,
        [this](int index) {
            m_sort = index == 1 ? Sort::Name
                   : index == 2 ? Sort::Created : Sort::Recent;
            Ref<IconGalleryLayer> self = this;
            Loader::get()->queueInMainThread([self] {
                if (paimon::isRuntimeShuttingDown() || !self) return;
                self->rebuildGrid();
            });
        });
    if (tabs) {
        tabs->setPosition({win.width - 20.f - tabsW, rowCY - kit::kTabBarHeight / 2.f});
        addChild(tabs, 6);
    }

    float toolX = win.width - 26.f - tabsW;

    constexpr float kFilterW = 62.f;
    constexpr float kFilterH = 18.f;
    auto* filterHolder = CCNode::create();
    filterHolder->setAnchorPoint({0.5f, 0.5f});
    filterHolder->setContentSize({kFilterW, kFilterH});
    if (auto* face = paimon::ui::makeButtonSprite("", paimon::ui::Btn::Blue, kFilterW, kFilterH / 30.f)) {
        face->setPosition({kFilterW / 2.f, kFilterH / 2.f});
        filterHolder->addChild(face, -1);
    }
    m_filterLabel = CCLabelBMFont::create(tx("Todos", "All"), "bigFont.fnt");
    m_filterLabel->setAnchorPoint({0.5f, 0.5f});
    m_filterLabel->limitLabelWidth(kFilterW - 12.f, 0.3f, 0.12f);
    m_filterLabel->setPosition({kFilterW / 2.f, kFilterH / 2.f});
    filterHolder->addChild(m_filterLabel);

    if (auto* filterBtn = CCMenuItemExt::createSpriteExtra(filterHolder,
            [this](CCMenuItemSpriteExtra*) { this->onFilterMenu(); })) {
        toolX -= kFilterW / 2.f;
        filterBtn->setPosition({toolX, rowCY});
        sortMenu->addChild(filterBtn);
        toolX -= kFilterW / 2.f + 6.f;
    }

    if (auto* star = CCSprite::createWithSpriteFrameName("GJ_starsIcon_001.png")) {
        star->setScale(0.55f);
        star->setOpacity(110);
        m_favGlyph = star;
        if (auto* favBtn = CCMenuItemExt::createSpriteExtra(star,
                [this](CCMenuItemSpriteExtra*) {
                    m_onlyFavorites = !m_onlyFavorites;
                    if (m_favGlyph) m_favGlyph->setOpacity(m_onlyFavorites ? 255 : 110);
                    Ref<IconGalleryLayer> self = this;
                    Loader::get()->queueInMainThread([self] {
                        if (paimon::isRuntimeShuttingDown() || !self) return;
                        self->rebuildGrid();
                    });
                })) {
            toolX -= favBtn->getScaledContentSize().width / 2.f;
            favBtn->setPosition({toolX, rowCY});
            favBtn->setSizeMult(1.3f);
            sortMenu->addChild(favBtn);
            toolX -= favBtn->getScaledContentSize().width / 2.f;
        }
    }

    constexpr float kSearchScale = 0.8f;
    float const searchW = std::clamp(toolX - 10.f - 22.f, 100.f, 260.f);
    m_search = TextInput::create(searchW / kSearchScale,
        tx("Buscar por nombre...", "Search by name..."), "chatFont.fnt");
    if (m_search) {
        m_search->setScale(kSearchScale);
        m_search->setPosition({22.f + searchW / 2.f, rowCY});
        Ref<IconGalleryLayer> self = this;
        m_search->setCallback([self](std::string const& value) {
            if (paimon::isRuntimeShuttingDown() || !self) return;
            self->m_query = lowered(value);
            Loader::get()->queueInMainThread([self] {
                if (paimon::isRuntimeShuttingDown() || !self) return;
                if (self->getParent()) self->rebuildGrid();
            });
        });
        addChild(m_search, 6);
    }
}

void IconGalleryLayer::onFilterMenu() {
    using paimon::loc::tx;
    Ref<IconGalleryLayer> self = this;
    std::vector<IconActionSheet::Action> actions;

    actions.push_back({tx("Todos los gamemodes", "All gamemodes"), "", [self] {
        if (!self) return;
        self->m_typeFilter = -1;
        if (self->m_filterLabel) {
            self->m_filterLabel->setString(paimon::loc::tx("Todos", "All"));
            self->m_filterLabel->limitLabelWidth(50.f, 0.3f, 0.12f);
        }
        self->rebuildGrid();
    }, false});

    auto const& types = supportedTypes();
    for (std::size_t i = 0; i < types.size(); ++i) {
        auto const* def = anatomyFor(types[i]);
        if (!def) continue;
        std::string name(def->displayName);
        int const index = static_cast<int>(i);
        actions.push_back({name, "", [self, index, name] {
            if (!self) return;
            self->m_typeFilter = index;
            if (self->m_filterLabel) {
                self->m_filterLabel->setString(name.c_str());
                self->m_filterLabel->limitLabelWidth(50.f, 0.3f, 0.12f);
            }
            self->rebuildGrid();
        }, false});
    }

    if (auto* sheet = IconActionSheet::create(tx("Ver solo", "Filter by"), std::move(actions))) {
        sheet->show();
    }
}

void IconGalleryLayer::rebuildGrid() {
    if (!m_scrollHost) return;
    m_scrollHost->removeAllChildren();
    m_scroll = nullptr;
    m_wheelTargetSet = false;

    auto win = CCDirector::get()->getWinSize();
    float const scrollW = win.width - 40.f;
    float const scrollH = win.height - kHeaderH - 44.f;

    auto const& types = supportedTypes();
    std::vector<IconIndexEntry> entries;
    for (auto const& entry : IconProjectStore::get().list()) {
        if (!m_query.empty() && lowered(entry.name).find(m_query) == std::string::npos) {
            continue;
        }
        if (m_onlyFavorites && !entry.favorite) continue;
        if (m_typeFilter >= 0 && m_typeFilter < static_cast<int>(types.size()) &&
            entry.type != types[static_cast<std::size_t>(m_typeFilter)]) {
            continue;
        }
        entries.push_back(entry);
    }

    Sort const sort = m_sort;
    std::sort(entries.begin(), entries.end(),
        [sort](IconIndexEntry const& a, IconIndexEntry const& b) {
            if (a.favorite != b.favorite) return a.favorite;
            switch (sort) {
                case Sort::Name:    return lowered(a.name) < lowered(b.name);
                case Sort::Created: return a.createdAt > b.createdAt;
                case Sort::Recent:
                default:            return a.modifiedAt > b.modifiedAt;
            }
        });

    if (entries.empty()) {
        using paimon::loc::tx;
        auto* empty = mkui::makeEmptyState(scrollW,
            m_query.empty() && !m_onlyFavorites && m_typeFilter < 0
                ? tx("Todavia no tienes iconos", "No icons yet")
                : tx("Nada con ese filtro", "No matching icons"),
            m_query.empty() && !m_onlyFavorites && m_typeFilter < 0
                ? tx("Toca Crear para hacer el primero. Puedes partir de un icono "
                     "oficial, una forma base o el lienzo en blanco. Los iconos "
                     "que crees tambien aparecen al final de la barra del garaje.",
                     "Tap Create to make your first one. You can start from an "
                     "official icon, a starter shape, or a blank canvas. Icons "
                     "you create also appear at the end of the garage bar.")
                : tx("Prueba con otras palabras, o quita el filtro de gamemode y "
                     "el de favoritos.",
                     "Try different keywords, or clear the gamemode and favorites "
                     "filters."));
        if (empty) {
            empty->setPosition({0.f, scrollH / 2.f});
            m_scrollHost->addChild(empty);
        }
        return;
    }

    int perRow = std::max(1, static_cast<int>((scrollW + kCardGap) / (kCardW + kCardGap)));
    int rowCount = (static_cast<int>(entries.size()) + perRow - 1) / perRow;
    float gridW = static_cast<float>(perRow) * (kCardW + kCardGap) - kCardGap;
    float originX = (scrollW - gridW) / 2.f;

    m_scroll = ScrollLayer::create({scrollW, scrollH});
    if (!m_scroll) return;
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({0.f, 0.f});
    m_scrollHost->addChild(m_scroll);

    auto* content = m_scroll->m_contentLayer;
    float contentH = std::max(scrollH,
        static_cast<float>(rowCount) * (kCardH + kCardGap) - kCardGap + 8.f);
    content->setContentSize({scrollW, contentH});

    for (std::size_t i = 0; i < entries.size(); ++i) {
        auto* card = buildCard(entries[i].id, kCardW);
        if (!card) continue;
        int col = static_cast<int>(i) % perRow;
        int row = static_cast<int>(i) / perRow;
        card->setPosition({
            originX + static_cast<float>(col) * (kCardW + kCardGap),
            contentH - 4.f - static_cast<float>(row + 1) * kCardH
                - static_cast<float>(row) * kCardGap,
        });
        content->addChild(card);
    }

    m_scroll->moveToTop();
}

CCNode* IconGalleryLayer::buildCard(std::string const& id, float width) {
    auto const* entry = entryFor(id);
    if (!entry) return nullptr;

    auto* card = CCNode::create();
    card->setAnchorPoint({0.f, 0.f});
    card->setContentSize({width, kCardH});

    if (auto* panel = kit::makePlate(width, kCardH)) {
        panel->setPosition({0.f, 0.f});
        card->addChild(panel, -1);
    }

    // Well sits cleanly in the upper portion with clear room below for name + buttons.
    float const thumbBox = 86.f;
    float const thumbY = kCardH - 10.f - thumbBox;
    float const thumbCY = thumbY + thumbBox * 0.5f;

    if (auto* well = paimon::ui::makeInset({thumbBox, thumbBox}, 115)) {
        well->setPosition({(width - thumbBox) * 0.5f, thumbY});
        card->addChild(well);
    }

    // Subtle loading placeholder (protected with VanillaScope) that gets REMOVED
    // the moment the real rendered thumbnail lands — zero ghost overlap!
    Ref<CCNode> placeholderRef;
    {
        IconApplier::VanillaScope vanillaGuard;
        if (auto* placeholder = SimplePlayer::create(1)) {
            placeholder->updatePlayerFrame(1, entry->type);
            placeholder->setPosition({width / 2.f, thumbCY});
            placeholder->setScale(0.75f);
            placeholder->setOpacity(65);
            card->addChild(placeholder, 1);
            placeholderRef = placeholder;
        }
    }

    Ref<CCNode> cardRef = card;
    IconThumbs::get().request(id, [cardRef, placeholderRef, width, thumbCY, thumbBox](CCTexture2D* texture) {
        if (paimon::isRuntimeShuttingDown() || !cardRef) return;
        if (placeholderRef) {
            placeholderRef->removeFromParent();
        }
        if (!texture) return;
        auto* sprite = CCSprite::createWithTexture(texture);
        if (!sprite) return;
        sprite->setBlendFunc({GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
        float longest = std::max(sprite->getContentSize().width,
                                 sprite->getContentSize().height);
        if (longest > 0.f) sprite->setScale((thumbBox * 1.15f) / longest);
        sprite->setPosition({width / 2.f, thumbCY});
        cardRef->addChild(sprite, 2);
    });

    if (auto* name = CCLabelBMFont::create(entry->name.c_str(), "bigFont.fnt")) {
        name->setAnchorPoint({0.5f, 0.5f});
        name->limitLabelWidth(width - 48.f, 0.38f, 0.14f);
        name->setPosition({width / 2.f, 31.f});
        card->addChild(name, 3);
    }

    if (isInUse(*entry)) {
        if (auto* badge = paimon::SpriteHelper::createColorPanel(
                42.f, 13.f, {70, 200, 110}, 240, 3.f)) {
            badge->setAnchorPoint({1.f, 1.f});
            badge->setPosition({width - 6.f, kCardH - 6.f});
            card->addChild(badge, 4);
        }
        if (auto* text = CCLabelBMFont::create(paimon::loc::tx("En uso", "Active"), "bigFont.fnt")) {
            text->setAnchorPoint({1.f, 1.f});
            text->limitLabelWidth(38.f, 0.3f, 0.12f);
            text->setPosition({width - 8.f, kCardH - 7.f});
            card->addChild(text, 5);
        }
    }

    std::string info = entry->hasBuiltOnce
        ? paimon::loc::tx("Listo", "Ready")
        : paimon::loc::tx("Borrador", "Draft");
    if (auto const* def = anatomyFor(entry->type)) {
        info = fmt::format("{} - {}", def->displayName, formatDate(entry->modifiedAt));
    }
    if (auto* infoLbl = CCLabelBMFont::create(info.c_str(), "chatFont.fnt")) {
        infoLbl->setAnchorPoint({0.5f, 0.5f});
        infoLbl->setScale(0.36f);
        infoLbl->setColor(kit::kDescColor);
        infoLbl->limitLabelWidth(width - 14.f, 0.36f, 0.16f);
        infoLbl->setPosition({width / 2.f, 12.f});
        card->addChild(infoLbl, 3);
    }

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    menu->setTouchPriority(
        CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
    card->addChild(menu, 5);

    // Tapping the thumbnail / upper area opens the editor.
    auto* hit = CCNode::create();
    hit->setAnchorPoint({0.5f, 0.5f});
    hit->setContentSize({width - 8.f, thumbBox + 4.f});
    auto* openBtn = CCMenuItemExt::createSpriteExtra(hit,
        [this, id](CCMenuItemSpriteExtra*) { this->onEditIcon(id); });
    openBtn->setPosition({width / 2.f, thumbCY});
    menu->addChild(openBtn);

    // Direct red Delete Icon button right on the card (bottom-left)!
    if (auto* trash = makeTrashSprite()) {
        trash->setScale(0.46f);
        auto* delBtn = CCMenuItemExt::createSpriteExtra(trash,
            [this, id](CCMenuItemSpriteExtra*) { this->onDeleteIcon(id); });
        delBtn->setPosition({14.f, 30.f});
        delBtn->setSizeMult(1.25f);
        menu->addChild(delBtn);
    }

    // Overflow actions menu (bottom-right).
    if (auto* more = CCSprite::createWithSpriteFrameName("GJ_optionsBtn_001.png")) {
        more->setScale(0.32f);
        auto* btn = CCMenuItemExt::createSpriteExtra(more,
            [this, id](CCMenuItemSpriteExtra*) { this->onIconMenu(id); });
        btn->setPosition({width - 14.f, 30.f});
        btn->setSizeMult(1.25f);
        menu->addChild(btn);
    }

    // Favorite star (top-left).
    if (auto* star = CCSprite::createWithSpriteFrameName("GJ_starsIcon_001.png")) {
        star->setScale(0.5f);
        star->setOpacity(entry->favorite ? 255 : 90);
        auto* btn = CCMenuItemExt::createSpriteExtra(star,
            [this, id](CCMenuItemSpriteExtra*) { this->onToggleFavorite(id); });
        btn->setPosition({13.f, kCardH - 12.f});
        menu->addChild(btn);
    }

    return card;
}

void IconGalleryLayer::onEnter() {
    CCLayer::onEnter();
    if (m_enteredOnce) rebuildGrid();
    m_enteredOnce = true;
}

void IconGalleryLayer::update(float dt) {
    kit::stepWheelScroll(m_scroll, m_wheelTargetY, m_wheelTargetSet, dt);
}

bool IconGalleryLayer::scrollWheel(float x, float y) {
    if (kit::queueWheelScroll(m_scroll, x, y, m_wheelTargetY, m_wheelTargetSet)) {
        return true;
    }
    return CCLayer::scrollWheel(x, y);
}

void IconGalleryLayer::keyBackClicked() {
    onBack();
}

void IconGalleryLayer::onBack() {
    CCDirector::get()->popSceneWithTransition(0.4f, PopTransition::kPopTransitionFade);
}

void IconGalleryLayer::setStatus(std::string const& text) {
    if (m_statusLabel) m_statusLabel->setString(text.c_str());
}

void IconGalleryLayer::onNewIcon() {
    Ref<IconGalleryLayer> self = this;
    auto* popup = NewIconPopup::create([self](std::string const& slotId) {
        if (paimon::isRuntimeShuttingDown() || !self) return;
        self->rebuildGrid();
        self->onEditIcon(slotId);
    });
    if (popup) popup->show();
}

void IconGalleryLayer::onEditIcon(std::string const& slotId) {
    IconEditorLayer::open(slotId);
}

void IconGalleryLayer::onIconMenu(std::string const& slotId) {
    auto const* entry = entryFor(slotId);
    std::string title = entry ? entry->name : slotId;
    bool const equipped = entry && isInUse(*entry);
    IconType const entryType = entry ? entry->type : IconType::Cube;

    using paimon::loc::tx;
    Ref<IconGalleryLayer> self = this;
    std::vector<IconActionSheet::Action> actions{
        {tx("Editar", "Edit"), tx("Abre el creador con este icono.", "Open this icon in the editor."),
         [self, slotId] { if (self) self->onEditIcon(slotId); }, false},
        {equipped ? tx("Quitar del kit", "Unequip") : tx("Usar ahora", "Use now"),
         equipped ? tx("Vuelve al icono normal del juego.", "Restore the regular in-game icon.")
                  : tx("Compila el icono y te lo pone en el kit.", "Build the icon and equip it now."),
         [self, slotId, equipped, entryType] {
             if (!self) return;
             if (equipped) {
                 IconApplier::get().clearActive(entryType);
                 MoreIconsBridge::clearIcon(entryType, slotId);
                 self->rebuildGrid();
                 self->setStatus(paimon::loc::tx("Icono quitado del kit.", "Icon unequipped."));
             } else {
                 self->onUseIcon(slotId);
             }
         }, false},
        {tx("Renombrar", "Rename"), "", [self, slotId] { if (self) self->onRenameIcon(slotId); }, false},
        {tx("Duplicar", "Duplicate"), tx("Una copia para probar cambios sin miedo.", "Make a copy to test changes safely."),
         [self, slotId] { if (self) self->onDuplicateIcon(slotId); }, false},
        {tx("Compartir", "Share"), tx("Crea un archivo .paimbicon para pasarselo a alguien.", "Create a .paimbicon file to share."),
         [self, slotId] { if (self) self->onShareIcon(slotId); }, false},
        {tx("Borrar", "Delete"), tx("Se va para siempre.", "Deletes permanently."),
         [self, slotId] { if (self) self->onDeleteIcon(slotId); }, true},
    };

    if (auto* sheet = IconActionSheet::create(title, std::move(actions))) sheet->show();
}

void IconGalleryLayer::onToggleFavorite(std::string const& slotId) {
    auto const* entry = entryFor(slotId);
    if (!entry) return;
    bool const wanted = !entry->favorite;
    if (auto r = IconProjectStore::get().setFavorite(slotId, wanted); !r) {
        setStatus(r.unwrapErr());
        return;
    }
    rebuildGrid();
    setStatus(wanted ? paimon::loc::tx("Marcado como favorito.", "Added to favorites.")
                     : paimon::loc::tx("Quitado de favoritos.", "Removed from favorites."));
}

void IconGalleryLayer::onUseIcon(std::string const& slotId) {
    if (m_busy) return;
    auto loaded = IconProjectStore::get().loadProject(slotId);
    if (!loaded) {
        setStatus(paimon::loc::tx("No se pudo abrir el icono.", "Could not open icon."));
        return;
    }

    m_busy = true;
    setStatus(paimon::loc::tx("Preparando el icono...", "Preparing icon..."));

    Ref<IconGalleryLayer> self = this;
    IconBuildService::buildAndApply(loaded.unwrap(),
        [self](geode::Result<std::string> result) {
            if (paimon::isRuntimeShuttingDown() || !self) return;
            self->m_busy = false;
            if (!result) {
                self->setStatus(std::string(paimon::loc::tx("Error: ", "Error: ")) + result.unwrapErr());
                return;
            }
            self->setStatus(result.unwrap());
            self->rebuildGrid();
        });
}

void IconGalleryLayer::onImportIcon() {
    Ref<IconGalleryLayer> self = this;
    IconShare::pickAndImport([self](geode::Result<std::string> res) {
        if (paimon::isRuntimeShuttingDown() || !self) return;
        if (!res) {
            Notification::create((std::string(paimon::loc::tx("No se pudo importar: ", "Could not import: ")) + res.unwrapErr()).c_str(),
                NotificationIcon::Error, 3.f)->show();
            return;
        }
        Notification::create(paimon::loc::tx("Icono importado!", "Icon imported!"),
            NotificationIcon::Success, 2.f)->show();
        self->rebuildGrid();
    });
}

void IconGalleryLayer::onShareIcon(std::string const& slotId) {
    auto exported = IconShare::exportProject(slotId);
    if (!exported) {
        Notification::create((std::string(paimon::loc::tx("No se pudo exportar: ", "Could not export: ")) + exported.unwrapErr()).c_str(),
            NotificationIcon::Error, 3.f)->show();
        return;
    }
    setStatus(paimon::loc::tx("Archivo .paimbicon creado.", "Created .paimbicon file."));
#if defined(GEODE_IS_MOBILE)
    geode::utils::clipboard::write(paimon::paths::toUtf8(exported.unwrap()));
    Notification::create(
        fmt::format(fmt::runtime(paimon::loc::tx("Exportado (ruta copiada): {}", "Exported (path copied): {}")),
                    paimon::paths::toUtf8(exported.unwrap())),
        NotificationIcon::Success, 3.0f)->show();
#else
    geode::utils::file::openFolder(paimon::paths::toSdkPath(exported.unwrap().parent_path()));
#endif
}

void IconGalleryLayer::onDuplicateIcon(std::string const& slotId) {
    auto dup = IconProjectStore::get().duplicateProject(slotId);
    if (!dup) {
        Notification::create((std::string(paimon::loc::tx("No se pudo duplicar: ", "Could not duplicate: ")) + dup.unwrapErr()).c_str(),
            NotificationIcon::Error, 3.f)->show();
        return;
    }
    rebuildGrid();
    setStatus(paimon::loc::tx("Copia creada.", "Copy created."));
}

void IconGalleryLayer::onRenameIcon(std::string const& slotId) {
    auto loaded = IconProjectStore::get().loadProject(slotId);
    if (!loaded) return;

    using paimon::loc::tx;
    Ref<IconGalleryLayer> self = this;
    auto* popup = IconNamePopup::create(tx("Nombre del icono", "Icon name"), tx("Mi icono", "My icon"),
        loaded.unwrap().name, [self, slotId](std::string const& name) {
            if (paimon::isRuntimeShuttingDown() || !self) return;
            auto again = IconProjectStore::get().loadProject(slotId);
            if (!again) return;
            auto project = again.unwrap();
            project.name = name;
            project.modifiedAt = nowUnixMs();
            if (auto r = IconProjectStore::get().saveProject(project); !r) {
                Notification::create((std::string(paimon::loc::tx("No se pudo guardar: ", "Could not save: ")) + r.unwrapErr()).c_str(),
                    NotificationIcon::Error, 3.f)->show();
                return;
            }
            self->rebuildGrid();
        });
    if (popup) popup->show();
}

void IconGalleryLayer::onDeleteIcon(std::string const& slotId) {
    auto const* entry = entryFor(slotId);
    std::string name = entry ? entry->name : slotId;
    IconType const entryType = entry ? entry->type : IconType::Cube;

    using paimon::loc::tx;
    Ref<IconGalleryLayer> self = this;
    PopupManager::get().quickPopup(
        tx("Borrar icono", "Delete Icon"),
        fmt::format(fmt::runtime(tx("Seguro que quieres borrar <cy>{}</c>?\n"
                                    "Esto no se puede deshacer.",
                                    "Are you sure you want to delete <cy>{}</c>?\n"
                                    "This cannot be undone.")), name),
        tx("Cancelar", "Cancel"), tx("Borrar", "Delete"),
        [self, slotId, entryType](FLAlertLayer*, bool confirmed) {
            if (!confirmed || paimon::isRuntimeShuttingDown() || !self) return;
            IconApplier::get().onDeleteProject(slotId, entryType);
            if (auto r = IconProjectStore::get().deleteProject(slotId); !r) {
                Notification::create((std::string(paimon::loc::tx("No se pudo borrar: ", "Could not delete: ")) + r.unwrapErr()).c_str(),
                    NotificationIcon::Error, 3.f)->show();
            } else {
                self->setStatus(paimon::loc::tx("Icono borrado.", "Icon deleted."));
            }
            IconThumbs::get().invalidate(slotId);
            self->rebuildGrid();
        }).showInstant();
}

}  // namespace paimon::icon_maker
