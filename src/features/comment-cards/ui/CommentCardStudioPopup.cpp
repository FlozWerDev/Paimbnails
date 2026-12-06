#include "CommentCardStudioPopup.hpp"

#include "CommentCardGalleryPopup.hpp"
#include "../render/CommentCardRenderer.hpp"
#include "../services/CommentCardCells.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../community-base/ui/CommunityBackgroundsPopup.hpp"
#include "../../community-base/ui/CommunityWidgets.hpp"
#include "../../../managers/ThumbnailAPI.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/SimplePlayer.hpp>
#include <Geode/ui/ColorPickPopup.hpp>
#include <algorithm>
#include <cmath>
#include <memory>

using namespace geode::prelude;

namespace paimon::commentcards {

namespace {

namespace kit = paimon::configkit;
namespace ui = paimon::ui;
using community::tx;

constexpr float kPopupW = 470.f;
constexpr float kPopupH = 300.f;
constexpr float kCellW = 356.f;
constexpr float kCellH = 58.f;
constexpr float kPreviewY = 236.f;
constexpr float kContentX = 14.f;
constexpr float kContentW = kPopupW - kContentX * 2.f;
constexpr float kTabY = 172.f;
constexpr float kScrollY = 40.f;
constexpr float kScrollH = kTabY - 4.f - kScrollY;

constexpr ccColor3B kSourceAccent{255, 190, 110};
constexpr ccColor3B kImageAccent{120, 210, 255};
constexpr ccColor3B kEffectAccent{255, 150, 220};
constexpr ccColor3B kGlobalAccent{140, 245, 170};

int rowTouchPriority() {
    return CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2;
}

CCMenu* rowMenu(CCNode* row) {
    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    menu->setTouchPriority(rowTouchPriority());
    row->addChild(menu, 5);
    return menu;
}

CCNode* makeRow(float width, float height) {
    auto* row = CCNode::create();
    row->setAnchorPoint({0.f, 0.f});
    row->setContentSize({width, height});
    row->addChild(ui::makeInset({width, height}, 55), -1);
    return row;
}

CCLabelBMFont* rowTitle(CCNode* row, char const* text, float maxWidth) {
    auto* label = CCLabelBMFont::create(text, "bigFont.fnt");
    label->setAnchorPoint({0.f, 1.f});
    label->limitLabelWidth(maxWidth, 0.38f, 0.1f);
    label->setPosition({10.f, row->getContentSize().height - 7.f});
    row->addChild(label);
    return label;
}

CCLabelBMFont* rowNote(CCNode* row, std::string const& text, float maxWidth, float y) {
    auto* label = CCLabelBMFont::create(text.c_str(), "chatFont.fnt");
    label->setAnchorPoint({0.f, 0.5f});
    label->setColor(kit::kDescColor);
    label->limitLabelWidth(maxWidth, 0.48f, 0.2f);
    label->setPosition({10.f, y});
    row->addChild(label);
    return label;
}

std::string percent(double value) {
    return fmt::format("{}%", static_cast<int>(std::lround(value * 100.0)));
}

std::string decimal(double value) {
    return fmt::format("{:.1f}", value);
}

// title over a strip of equal buttons; the picked one turns cyan.
CCNode* makeChoiceRow(float width, char const* title, std::vector<std::string> const& options, int selected,
    std::function<void(int)> onSelect) {
    constexpr float kRowH = 46.f;
    constexpr float kGap = 4.f;
    auto* row = makeRow(width, kRowH);
    rowTitle(row, title, width - 20.f);
    auto* menu = rowMenu(row);
    int count = std::max<int>(1, static_cast<int>(options.size()));
    float segW = (width - 20.f - kGap * static_cast<float>(count - 1)) / static_cast<float>(count);
    // raw pointers only: the buttons own the callbacks that own this list.
    auto buttons = std::make_shared<std::vector<CCMenuItemSpriteExtra*>>();
    auto callback = std::make_shared<std::function<void(int)>>(std::move(onSelect));
    for (int i = 0; i < static_cast<int>(options.size()); ++i) {
        auto* button = ui::makeButton(options[static_cast<size_t>(i)].c_str(), [buttons, callback, i] {
            for (size_t j = 0; j < buttons->size(); ++j) {
                ui::setButtonSkin((*buttons)[j], static_cast<int>(j) == i ? ui::Btn::Cyan : ui::Btn::Gray);
            }
            ui::matchButtonLabels(*buttons);
            if (*callback) (*callback)(i);
        }, i == selected ? ui::Btn::Cyan : ui::Btn::Gray, segW, 0.55f, "bigFont.fnt");
        button->setPosition({10.f + static_cast<float>(i) * (segW + kGap) + segW / 2.f, 15.f});
        menu->addChild(button);
        buttons->push_back(button);
    }
    ui::matchButtonLabels(*buttons);
    return row;
}

// color swatch that opens the picker above this popup.
CCNode* makeColorRow(float width, char const* title, char const* desc, ccColor3B value,
    std::function<void(ccColor3B)> onChange) {
    float rowH = desc ? 44.f : 34.f;
    auto* row = makeRow(width, rowH);
    auto* label = CCLabelBMFont::create(title, "bigFont.fnt");
    label->setAnchorPoint({0.f, 0.5f});
    label->limitLabelWidth(width - 70.f, 0.38f, 0.1f);
    label->setPosition({10.f, desc ? rowH - 14.f : rowH / 2.f});
    row->addChild(label);
    if (desc) rowNote(row, desc, width - 70.f, 12.f);

    auto* swatch = CCSprite::createWithSpriteFrameName("GJ_colorBtn_001.png");
    if (!swatch) return row;
    float side = swatch->getContentSize().width;
    if (side > 0.f) swatch->setScale(24.f / side);
    swatch->setColor(value);
    geode::Ref<CCSprite> swatchRef = swatch;
    auto shared = std::make_shared<std::function<void(ccColor3B)>>(std::move(onChange));
    auto* button = CCMenuItemExt::createSpriteExtra(swatch, [swatchRef, shared](CCMenuItemSpriteExtra*) {
        auto current = swatchRef->getColor();
        auto* picker = geode::ColorPickPopup::create(current);
        if (!picker) return;
        picker->setCallback([swatchRef, shared](ccColor4B const& color) {
            ccColor3B rgb{color.r, color.g, color.b};
            swatchRef->setColor(rgb);
            if (*shared) (*shared)(rgb);
        });
        community::showOnTop(picker);
    });
    button->setPosition({width - 24.f, rowH / 2.f});
    rowMenu(row)->addChild(button);
    return row;
}

// a real comment cell, so the preview reads like the comment list.
CCNode* makeMockCell(std::string const& username) {
    auto* cell = CCNode::create();
    cell->setContentSize({kCellW, kCellH});
    cell->setAnchorPoint({0.5f, 0.5f});

    auto* gm = GameManager::get();
    if (auto* player = gm ? SimplePlayer::create(gm->getPlayerFrame()) : nullptr) {
        player->setColor(gm->colorForIdx(gm->getPlayerColor()));
        player->setSecondColor(gm->colorForIdx(gm->getPlayerColor2()));
        if (gm->getPlayerGlow()) player->setGlowOutline(gm->colorForIdx(gm->getPlayerGlowColor()));
        player->setScale(0.72f);
        player->setPosition({24.f, kCellH / 2.f});
        cell->addChild(player, 2);
    }

    auto* name = CCLabelBMFont::create(username.empty() ? "Player" : username.c_str(), "goldFont.fnt");
    name->setAnchorPoint({0.f, 0.5f});
    name->limitLabelWidth(180.f, 0.6f, 0.2f);
    name->setPosition({46.f, kCellH - 16.f});
    cell->addChild(name, 2);

    auto* text = CCLabelBMFont::create(tx("Este nivel esta increible, GG a todos :D", "This level is amazing, GG everyone :D"),
        "chatFont.fnt");
    text->setAnchorPoint({0.f, 0.5f});
    text->limitLabelWidth(kCellW - 60.f, 0.62f, 0.2f);
    text->setPosition({46.f, 18.f});
    cell->addChild(text, 2);

    if (auto* like = CCSprite::createWithSpriteFrameName("GJ_likesIcon_001.png")) {
        like->setScale(0.45f);
        like->setPosition({kCellW - 14.f, kCellH - 16.f});
        cell->addChild(like, 2);
    }
    auto* likes = CCLabelBMFont::create("128", "bigFont.fnt");
    likes->setScale(0.32f);
    likes->setAnchorPoint({1.f, 0.5f});
    likes->setPosition({kCellW - 24.f, kCellH - 16.f});
    cell->addChild(likes, 2);

    auto* age = CCLabelBMFont::create(tx("hace 1 minuto", "1 minute ago"), "chatFont.fnt");
    age->setScale(0.42f);
    age->setColor({185, 185, 200});
    age->setAnchorPoint({1.f, 0.5f});
    age->setPosition({kCellW - 10.f, kCellH - 30.f});
    cell->addChild(age, 2);
    return cell;
}

char const* typeLabel(CardType type) {
    switch (type) {
        case CardType::Solid: return tx("Color", "Color");
        case CardType::Gradient: return tx("Degradado", "Gradient");
        case CardType::Thumbnail: return tx("Miniatura", "Thumbnail");
        case CardType::Banner: return tx("Banner", "Banner");
        case CardType::Community: return tx("Comunidad", "Community");
        default: return tx("Ninguno", "None");
    }
}

} // namespace

CommentCardStudioPopup* CommentCardStudioPopup::create() {
    auto* ret = new CommentCardStudioPopup();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

void CommentCardStudioPopup::open() {
    if (ownAccountID() <= 0) {
        PaimonNotify::show(tx("Inicia sesion en Geometry Dash para editar tu tarjeta.", "Log in to Geometry Dash to edit your card."),
            NotificationIcon::Warning);
        return;
    }
    if (auto* popup = create()) community::showOnTop(popup);
}

bool CommentCardStudioPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    this->setID("comment-card-studio"_spr);
    m_rng.seed(std::random_device{}());
    m_accountID = ownAccountID();
    if (auto identity = community::currentIdentity()) m_username = identity->username;
    m_shareable = m_savedShareable = prefs::shareMine();

    this->setTitle(tx("Fondo de comentarios", "Comment Background"));
    this->addCorners();
    this->addInfoButton(tx("Fondo de comentarios", "Comment Background"), tx(
        "Tu <cy>tarjeta</c> es el fondo de todos tus comentarios, y la ven todos los jugadores con Paimbnails.\n\n"
        "<co>Fondo</c>: color, degradado, la miniatura de un nivel, tu banner o un fondo de la comunidad.\n"
        "<cj>Imagen</c>: desenfoque, oscuridad y que parte de la imagen se ve.\n"
        "<cp>Efectos</c>: tinte, borde y movimiento.\n"
        "<cg>Global</c>: galeria de tarjetas, copiar la de otro jugador y como ves las tarjetas de los demas.\n\n"
        "<cy>Sorprendeme</c> inventa una tarjeta nueva. Nada cambia hasta que pulses <cg>Guardar</c>.",
        "Your <cy>card</c> is the background of all your comments, and every Paimbnails player sees it.\n\n"
        "<co>Source</c>: color, gradient, a level thumbnail, your banner or a community background.\n"
        "<cj>Image</c>: blur, darkness and which part of the image shows.\n"
        "<cp>Effects</c>: tint, edge and motion.\n"
        "<cg>Global</c>: card gallery, copy another player's card and how you see everyone else's.\n\n"
        "<cy>Surprise me</c> invents a new card. Nothing changes until you press <cg>Save</c>."));

    buildPreview();

    auto* tabs = kit::makeTabBar(kContentW, {
        tx("Fondo", "Source"), tx("Imagen", "Image"), tx("Efectos", "Effects"), tx("Global", "Global")},
        m_tab, [this](int index) {
            m_tab = index;
            scheduleRebuild(false);
        });
    tabs->setPosition({kContentX, kTabY});
    m_mainLayer->addChild(tabs, 3);

    auto* reset = ui::makeButton(tx("Quitar", "Remove"), [this] { onReset(); }, ui::Btn::Gray, 0.f, 0.55f);
    m_buttonMenu->addChildAtPosition(reset, Anchor::BottomLeft, ccp(52.f, 21.f));
    auto* surprise = ui::makeButton(tx("Sorprendeme", "Surprise me"), [this] { onSurprise(); }, ui::Btn::Pink, 0.f, 0.55f);
    m_buttonMenu->addChildAtPosition(surprise, Anchor::BottomLeft, ccp(150.f, 21.f));
    auto* save = ui::makeButton(tx("Guardar", "Save"), [this] { onSave(); }, ui::Btn::Green, 0.f, 0.68f);
    m_buttonMenu->addChildAtPosition(save, Anchor::BottomRight, ccp(-58.f, 22.f));

    m_saveState = CCLabelBMFont::create("", "chatFont.fnt");
    m_saveState->setAnchorPoint({1.f, 0.5f});
    m_saveState->setScale(0.5f);
    m_saveState->setPosition({kPopupW - 112.f, 22.f});
    m_mainLayer->addChild(m_saveState, 4);

    rebuildTab(false);
    refreshSaveState();
    loadCard();
    this->scheduleUpdate();
    return true;
}

void CommentCardStudioPopup::buildPreview() {
    if (auto* frame = ui::makeInset({kCellW + 18.f, kCellH + 12.f}, 120)) {
        frame->setPosition({(kPopupW - kCellW - 18.f) / 2.f, kPreviewY - kCellH / 2.f - 6.f});
        m_mainLayer->addChild(frame, 0);
    }
    m_previewCell = makeMockCell(m_username);
    m_previewCell->setPosition({kPopupW / 2.f, kPreviewY});
    m_mainLayer->addChild(m_previewCell, 1);

    m_previewStatus = CCLabelBMFont::create("", "chatFont.fnt");
    m_previewStatus->setScale(0.45f);
    m_previewStatus->setAnchorPoint({1.f, 0.f});
    m_previewStatus->setPosition({kCellW - 6.f, 3.f});
    m_previewCell->addChild(m_previewStatus, 3);
}

void CommentCardStudioPopup::setPreviewStatus(std::string const& text, ccColor3B color) {
    if (!m_previewStatus) return;
    m_previewStatus->setString(text.c_str());
    m_previewStatus->setColor(color);
}

void CommentCardStudioPopup::markDirty() {
    // throttled, not debounced: a slider drag still redraws a dozen times a second.
    if (!m_previewDirty) {
        m_previewDirty = true;
        m_previewDelay = 0.08f;
    }
    refreshSaveState();
}

bool CommentCardStudioPopup::unsaved() const {
    return m_loaded && (!(m_style == m_savedStyle) || m_shareable != m_savedShareable);
}

void CommentCardStudioPopup::refreshSaveState() {
    if (!m_saveState) return;
    if (!m_loaded) {
        m_saveState->setString(tx("Cargando tu tarjeta...", "Loading your card..."));
        m_saveState->setColor(ui::palette::muted);
    } else if (m_saving) {
        m_saveState->setString(tx("Guardando...", "Saving..."));
        m_saveState->setColor(ui::palette::info);
    } else if (unsaved()) {
        m_saveState->setString(tx("Cambios sin guardar", "Unsaved changes"));
        m_saveState->setColor(ui::palette::warning);
    } else {
        m_saveState->setString(m_hasSavedCard ? tx("Guardado", "Saved") : "");
        m_saveState->setColor(ui::palette::success);
    }
}

void CommentCardStudioPopup::update(float dt) {
    kit::stepWheelScroll(m_scroll, m_wheelTargetY, m_wheelTargetSet, dt);
    if (!m_previewDirty) return;
    m_previewDelay -= dt;
    if (m_previewDelay <= 0.f) rebuildPreview();
}

bool CommentCardStudioPopup::scrollWheel(float y, float x) {
    return kit::queueWheelScroll(m_scroll, y, x, m_wheelTargetY, m_wheelTargetSet);
}

void CommentCardStudioPopup::showPreviewNode(CCNode* node) {
    if (m_previewShown && m_previewShown != node) m_previewShown->removeFromParent();
    if (m_previewPending == node) m_previewPending = nullptr;
    m_previewShown = node;
    if (node) node->setVisible(true);
}

void CommentCardStudioPopup::rebuildPreview() {
    m_previewDirty = false;
    if (!m_previewCell) return;
    int token = ++m_previewToken;
    if (m_previewPending) {
        m_previewPending->removeFromParent();
        m_previewPending = nullptr;
    }

    auto layout = layoutForCell({kCellW, kCellH});
    auto style = prefs::readable() ? readableStyle(m_style) : m_style;
    if (style.type == CardType::None) {
        auto* panel = makeDefaultPanel(layout);
        if (panel) m_previewCell->addChild(panel, -1);
        showPreviewNode(panel);
        setPreviewStatus("", ui::palette::muted);
        return;
    }
    auto* card = CommentCardNode::create(style, layout.size, layout.radius, prefs::motion());
    if (!card) return;
    card->setPosition(layout.origin);
    m_previewCell->addChild(card, -1);
    if (!card->needsImage() || !style.usable()) {
        showPreviewNode(card);
        if (!style.usable()) {
            setPreviewStatus(style.type == CardType::Thumbnail ? tx("Elige un nivel", "Choose a level")
                : tx("Elige un fondo", "Choose a background"), ui::palette::warning);
        } else {
            setPreviewStatus("", ui::palette::muted);
        }
        return;
    }

    // the previous card stays on screen until this one has its image.
    card->setVisible(false);
    m_previewPending = card;
    if (!m_previewShown || !m_previewShown->isVisible()) setPreviewStatus(tx("Cargando imagen...", "Loading image..."), ui::palette::muted);
    geode::Ref<CommentCardNode> cardRef = card;
    WeakRef<CommentCardStudioPopup> weak = this;
    loadCardImage(style, m_accountID, m_username, layout.size, true, [weak, token, cardRef](CCNode* image) {
        auto self = weak.lock();
        if (!self || self->m_previewToken != token || self->m_previewPending != cardRef.data()) return;
        self->showPreviewNode(cardRef.data());
        if (!image) {
            char const* hint = self->m_style.type == CardType::Thumbnail
                ? tx("Ese nivel no tiene miniatura", "That level has no thumbnail")
                : self->m_style.type == CardType::Banner
                    ? tx("Aun no tienes esa imagen", "You do not have that image yet")
                    : tx("No se pudo cargar la imagen", "Could not load the image");
            self->setPreviewStatus(hint, ui::palette::danger);
            return;
        }
        cardRef->setImage(image);
        self->setPreviewStatus("", ui::palette::muted);
    });
}

void CommentCardStudioPopup::scheduleRebuild(bool keepScroll) {
    m_keepScroll = m_rebuildQueued ? (m_keepScroll && keepScroll) : keepScroll;
    if (m_rebuildQueued) return;
    m_rebuildQueued = true;
    // the control that asked still lives in the current scroll: rebuild next frame.
    geode::Ref<CommentCardStudioPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        self->m_rebuildQueued = false;
        if (self->getParent()) self->rebuildTab(self->m_keepScroll);
    });
}

void CommentCardStudioPopup::rebuildTab(bool keepScroll) {
    float fromTop = 0.f;
    bool restore = false;
    if (m_scroll) {
        if (keepScroll && m_scroll->m_contentLayer) {
            auto* content = m_scroll->m_contentLayer;
            float top = m_scroll->getContentSize().height - content->getContentSize().height;
            fromTop = content->getPositionY() - top;
            restore = true;
        }
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }
    m_wheelTargetSet = false;

    std::vector<CCNode*> items;
    // editing before the saved card arrives would be overwritten by it.
    if (!m_loaded) items.push_back(kit::makeHint(kContentW, tx("Cargando tu tarjeta...", "Loading your card...")));
    else switch (m_tab) {
        case 1: items = buildImageTab(kContentW); break;
        case 2: items = buildEffectsTab(kContentW); break;
        case 3: items = buildGlobalTab(kContentW); break;
        default: items = buildSourceTab(kContentW); break;
    }
    m_scroll = kit::makeScrollStack({kContentW, kScrollH}, items, 6.f);
    if (!m_scroll) return;
    m_scroll->setPosition({kContentX, kScrollY});
    m_mainLayer->addChild(m_scroll, 2);
    if (restore && m_scroll->m_contentLayer) {
        auto* content = m_scroll->m_contentLayer;
        float top = kScrollH - content->getContentSize().height;
        content->setPositionY(std::clamp(top + fromTop, std::min(top, 0.f), 0.f));
    }
}

std::function<void(ccColor3B)> CommentCardStudioPopup::colorSetter(ccColor3B CommentCardStyle::* field) {
    WeakRef<CommentCardStudioPopup> weak = this;
    return [weak, field](ccColor3B color) {
        auto self = weak.lock();
        if (!self || !self->getParent()) return;
        self->m_style.*field = color;
        self->markDirty();
    };
}

CCNode* CommentCardStudioPopup::makeTypeGrid(float width) {
    constexpr float kGap = 4.f;
    constexpr float kRowH = 70.f;
    auto* row = makeRow(width, kRowH);
    rowTitle(row, tx("Tipo de fondo", "Background type"), width - 20.f);
    auto* menu = rowMenu(row);
    static constexpr CardType kOrder[] = {CardType::None, CardType::Solid, CardType::Gradient,
        CardType::Thumbnail, CardType::Banner, CardType::Community};
    float segW = (width - 20.f - kGap * 2.f) / 3.f;
    std::vector<CCMenuItemSpriteExtra*> buttons;
    for (int i = 0; i < 6; ++i) {
        CardType type = kOrder[i];
        auto* button = ui::makeButton(typeLabel(type), [this, type] { setType(type); },
            m_style.type == type ? ui::Btn::Cyan : ui::Btn::Gray, segW, 0.55f, "bigFont.fnt");
        button->setPosition({10.f + static_cast<float>(i % 3) * (segW + kGap) + segW / 2.f, i < 3 ? 39.f : 15.f});
        menu->addChild(button);
        buttons.push_back(button);
    }
    ui::matchButtonLabels(buttons);
    return row;
}

CCNode* CommentCardStudioPopup::makePresetGrid(float width) {
    constexpr float kGap = 6.f;
    constexpr float kChipH = 22.f;
    constexpr float kRowH = 26.f + (kChipH + kGap) * 2.f;
    auto* row = makeRow(width, kRowH);
    rowTitle(row, tx("Estilos rapidos", "Quick styles"), width - 20.f);
    auto* menu = rowMenu(row);
    float chipW = (width - 20.f - kGap * 2.f) / 3.f;
    auto const& list = presets();
    for (size_t i = 0; i < list.size() && i < 6; ++i) {
        auto const& preset = list[i];
        auto* face = CCNode::create();
        face->setContentSize({chipW, kChipH});
        if (auto* card = CommentCardNode::create(preset.style, {chipW, kChipH}, 4.f, false)) face->addChild(card);
        auto* label = CCLabelBMFont::create(tx(preset.nameEs, preset.nameEn), "bigFont.fnt");
        label->limitLabelWidth(chipW - 10.f, 0.34f, 0.1f);
        label->setPosition({chipW / 2.f, kChipH / 2.f});
        face->addChild(label, 2);
        CommentCardStyle style = preset.style;
        auto* button = CCMenuItemExt::createSpriteExtra(face, [this, style](CCMenuItemSpriteExtra*) {
            m_style = style;
            m_copiedFrom = 0;
            markDirty();
            scheduleRebuild(true);
        });
        button->m_scaleMultiplier = 1.05f;
        button->setPosition({10.f + static_cast<float>(i % 3) * (chipW + kGap) + chipW / 2.f,
            kRowH - 26.f - kChipH / 2.f - static_cast<float>(i / 3) * (kChipH + kGap)});
        menu->addChild(button);
    }
    return row;
}

CCNode* CommentCardStudioPopup::makeLevelRow(float width) {
    constexpr float kRowH = 50.f;
    auto* row = makeRow(width, kRowH);
    rowTitle(row, tx("Nivel de la miniatura", "Thumbnail level"), width - 200.f);
    std::string note = m_style.levelId <= 0 ? tx("Aun no elegiste un nivel.", "No level chosen yet.")
        : m_thumbLevel != m_style.levelId ? fmt::format("ID {}", m_style.levelId)
        : m_thumbCount <= 0 ? fmt::format("ID {} - {}", m_style.levelId, tx("sin miniaturas", "no thumbnails"))
        : fmt::format("ID {} - {} {} {}", m_style.levelId, tx("miniatura", "thumbnail"), m_style.thumbPos,
            fmt::format("{} {}", tx("de", "of"), m_thumbCount));
    rowNote(row, note, width - 200.f, 14.f);

    auto* menu = rowMenu(row);
    auto* change = ui::makeButton(m_style.levelId > 0 ? tx("Cambiar", "Change") : tx("Elegir", "Choose"),
        [this] { promptLevel(); }, ui::Btn::Cyan, 72.f, 0.5f, "bigFont.fnt");
    change->setPosition({width - 46.f, kRowH / 2.f});
    menu->addChild(change);

    bool canStep = m_thumbLevel == m_style.levelId && m_thumbCount > 1;
    auto step = [this](int delta) {
        if (m_thumbCount <= 1) return;
        m_style.thumbPos = ((m_style.thumbPos - 1 + delta + m_thumbCount) % m_thumbCount) + 1;
        markDirty();
        scheduleRebuild(true);
    };
    auto* prev = ui::makeButton("<", [step] { step(-1); }, ui::Btn::Gray, 30.f, 0.5f, "bigFont.fnt");
    auto* next = ui::makeButton(">", [step] { step(1); }, ui::Btn::Gray, 30.f, 0.5f, "bigFont.fnt");
    prev->setPosition({width - 132.f, kRowH / 2.f});
    next->setPosition({width - 98.f, kRowH / 2.f});
    for (auto* button : {prev, next}) {
        button->setEnabled(canStep);
        if (auto* rgba = typeinfo_cast<CCNodeRGBA*>(button->getNormalImage())) {
            rgba->setCascadeOpacityEnabled(true);
            rgba->setOpacity(canStep ? 255 : 90);
        }
        menu->addChild(button);
    }
    return row;
}

std::vector<CCNode*> CommentCardStudioPopup::buildSourceTab(float width) {
    float const inner = kit::cardInnerWidth(width);
    std::vector<CCNode*> rows;
    rows.push_back(makeTypeGrid(inner));

    switch (m_style.type) {
        case CardType::None:
            rows.push_back(kit::makeHint(inner, tx(
                "Tus comentarios usan el panel oscuro clasico. Elige un tipo, un estilo rapido o pulsa Sorprendeme.",
                "Your comments use the classic dark panel. Pick a type, a quick style or press Surprise me.")));
            break;
        case CardType::Solid:
            rows.push_back(makeColorRow(inner, tx("Color", "Color"), nullptr, m_style.color,
                colorSetter(&CommentCardStyle::color)));
            rows.push_back(kit::makeSliderRow(inner, tx("Opacidad", "Opacity"), nullptr, m_style.opacity / 255.0, 0.0, 1.0,
                percent, [this](double v) { m_style.opacity = static_cast<int>(std::lround(v * 255.0)); markDirty(); }));
            break;
        case CardType::Gradient:
            rows.push_back(makeColorRow(inner, tx("Color A", "Color A"), tx("Donde empieza el degradado.", "Where the gradient starts."),
                m_style.color, colorSetter(&CommentCardStyle::color)));
            rows.push_back(makeColorRow(inner, tx("Color B", "Color B"), nullptr, m_style.colorB,
                colorSetter(&CommentCardStyle::colorB)));
            rows.push_back(makeChoiceRow(inner, tx("Direccion", "Direction"),
                {tx("Horizontal", "Horizontal"), tx("Vertical", "Vertical"), tx("Diagonal", "Diagonal")},
                static_cast<int>(m_style.gradientDir), [this](int index) {
                    m_style.gradientDir = static_cast<GradientDir>(index);
                    markDirty();
                }));
            rows.push_back(kit::makeSliderRow(inner, tx("Opacidad", "Opacity"), nullptr, m_style.opacity / 255.0, 0.0, 1.0,
                percent, [this](double v) { m_style.opacity = static_cast<int>(std::lround(v * 255.0)); markDirty(); }));
            break;
        case CardType::Thumbnail:
            rows.push_back(makeLevelRow(inner));
            break;
        case CardType::Banner:
            rows.push_back(makeChoiceRow(inner, tx("Imagen", "Image"), {tx("Mi banner", "My banner"), tx("Mi foto de perfil", "My profile photo")},
                m_style.bannerSource == BannerSource::ProfileImage ? 1 : 0, [this](int index) {
                    m_style.bannerSource = index == 1 ? BannerSource::ProfileImage : BannerSource::Banner;
                    markDirty();
                }));
            rows.push_back(kit::makeHint(inner, tx("Si cambias tu banner, tus comentarios lo siguen solos.",
                "If you change your banner, your comments follow it on their own.")));
            break;
        case CardType::Community: {
            std::string chosen = !m_communityTitle.empty() ? m_communityTitle
                : m_style.usable() ? std::string(tx("Fondo elegido", "Background chosen"))
                : std::string(tx("Ninguno elegido", "None chosen"));
            rows.push_back(kit::makeButtonRow(inner, tx("Fondo de la comunidad", "Community background"), chosen.c_str(),
                m_style.usable() ? tx("Cambiar", "Change") : tx("Elegir", "Choose"), [this] { pickCommunity(); }, ui::Btn::Cyan));
            rows.push_back(kit::makeButtonRow(inner, tx("Sugerir un fondo", "Suggest a background"),
                tx("Un moderador lo revisa antes de que salga en la galeria.", "A moderator reviews it before it shows up."),
                tx("Sugerir", "Suggest"), [] { community::suggestBackground(); }, ui::Btn::Gray));
            break;
        }
    }

    std::vector<CCNode*> items;
    items.push_back(kit::makeCard(width, tx("Fondo", "Source"), kSourceAccent, rows));
    items.push_back(kit::makeCard(width, nullptr, kSourceAccent, {makePresetGrid(inner)}));
    return items;
}

std::vector<CCNode*> CommentCardStudioPopup::buildImageTab(float width) {
    float const inner = kit::cardInnerWidth(width);
    if (!m_style.isImage()) {
        return {kit::makeHint(width, tx(
            "Estos ajustes son para fondos con imagen: elige Miniatura, Banner o Comunidad en Fondo.",
            "These settings are for image backgrounds. Pick Thumbnail, Banner or Community in the Source tab."))};
    }
    return {kit::makeCard(width, tx("Imagen", "Image"), kImageAccent, {
        kit::makeSliderRow(inner, tx("Desenfoque", "Blur"), nullptr, m_style.blur, 0.0, limits::kBlurMax, decimal,
            [this](double v) { m_style.blur = static_cast<float>(v); markDirty(); }),
        makeChoiceRow(inner, tx("Tipo de desenfoque", "Blur type"), {tx("Gaussiano", "Gaussian"), "Paimon"},
            m_style.blurKind == BlurKind::Paimon ? 1 : 0, [this](int index) {
                m_style.blurKind = index == 1 ? BlurKind::Paimon : BlurKind::Gaussian;
                markDirty();
            }),
        kit::makeSliderRow(inner, tx("Oscuridad", "Darkness"), tx("Mas oscuro, mas facil de leer.", "Darker reads easier."),
            m_style.darkness, 0.0, limits::kDarknessMax, percent,
            [this](double v) { m_style.darkness = static_cast<float>(v); markDirty(); }),
        kit::makeSliderRow(inner, tx("Encuadre", "Framing"),
            tx("0% muestra la parte de arriba de la imagen; 100%, la de abajo.", "0% shows the top of the image; 100%, the bottom."),
            m_style.focus, 0.0, 1.0, percent, [this](double v) { m_style.focus = static_cast<float>(v); markDirty(); }),
    })};
}

std::vector<CCNode*> CommentCardStudioPopup::buildEffectsTab(float width) {
    float const inner = kit::cardInnerWidth(width);
    if (m_style.type == CardType::None) {
        return {kit::makeHint(width, tx("Elige un fondo primero: los efectos van encima de el.",
            "Choose a background first: effects sit on top of it."))};
    }
    std::vector<CCNode*> items;
    items.push_back(kit::makeCard(width, tx("Tinte", "Tint"), kEffectAccent, {
        makeColorRow(inner, tx("Color del tinte", "Tint color"), nullptr, m_style.tint,
            colorSetter(&CommentCardStyle::tint)),
        kit::makeSliderRow(inner, tx("Fuerza", "Strength"), nullptr, m_style.tintAmount, 0.0, limits::kTintMax, percent,
            [this](double v) { m_style.tintAmount = static_cast<float>(v); markDirty(); }),
    }));
    items.push_back(kit::makeCard(width, tx("Borde", "Edge"), kEffectAccent, {
        makeChoiceRow(inner, tx("Estilo", "Style"),
            {tx("Nada", "None"), tx("Contorno", "Outline"), tx("Brillo", "Glow"), tx("Franja", "Stripe")},
            static_cast<int>(m_style.edge), [this](int index) { m_style.edge = static_cast<Edge>(index); markDirty(); }),
        makeColorRow(inner, tx("Color del borde", "Edge color"), tx("Tambien colorea el pulso.", "Also colors the pulse."),
            m_style.edgeColor, colorSetter(&CommentCardStyle::edgeColor)),
    }));
    items.push_back(kit::makeCard(width, tx("Movimiento", "Motion"), kEffectAccent, {
        makeChoiceRow(inner, tx("Efecto", "Effect"), {tx("Nada", "None"), tx("Destello", "Shimmer"), tx("Pulso", "Pulse")},
            static_cast<int>(m_style.effect), [this](int index) { m_style.effect = static_cast<Effect>(index); markDirty(); }),
        kit::makeHint(inner, tx("Quien tenga los efectos animados apagados ve la tarjeta quieta.",
            "Players with animated effects off see the card still.")),
    }));
    return items;
}

std::vector<CCNode*> CommentCardStudioPopup::buildGlobalTab(float width) {
    float const inner = kit::cardInnerWidth(width);
    std::string stats = !m_hasSavedCard ? std::string(tx("Aun no guardaste una tarjeta.", "You have not saved a card yet."))
        : fmt::format("{} {} - {} {}", m_likes, tx("me gusta", "likes"), m_copies, tx("copias", "copies"));

    std::vector<CCNode*> community;
    community.push_back(kit::makeButtonRow(inner, tx("Galeria de tarjetas", "Card gallery"),
        tx("Tarjetas de otros jugadores: dales me gusta o copia la que te guste.", "Other players' cards: like them or copy the one you like."),
        tx("Abrir", "Open"), [this] { onGallery(); }, ui::Btn::Green));
    community.push_back(kit::makeButtonRow(inner, tx("Copiar de un jugador", "Copy from a player"),
        m_copiedFrom > 0 ? fmt::format("{} {}", tx("Copiada de", "Copied from"), m_copiedName).c_str()
                         : tx("Busca a alguien por su nombre de GD.", "Find someone by their GD name."),
        tx("Buscar", "Find"), [this] { onCopyFromPlayer(); }, ui::Btn::Cyan));
    community.push_back(kit::makeToggleRow(inner, tx("Compartir mi tarjeta", "Share my card"),
        tx("Sale en la galeria y otros pueden copiarla.", "It shows in the gallery and others can copy it."),
        m_shareable, [this](bool value) { m_shareable = value; refreshSaveState(); }));
    community.push_back(kit::makeHint(inner, (std::string(tx("Tu tarjeta: ", "Your card: ")) + stats).c_str()));

    std::vector<CCNode*> local;
    local.push_back(kit::makeToggleRow(inner, tx("Ver tarjetas de otros", "See other players' cards"),
        tx("Apagado, los demas usan el panel oscuro. La tuya siempre se ve.", "Off, everyone else uses the dark panel. Yours always shows."),
        prefs::showOthers(), [](bool value) {
            prefs::setShowOthers(value);
            refreshVisibleCells();
        }));
    local.push_back(kit::makeToggleRow(inner, tx("Efectos animados", "Animated effects"),
        tx("Destellos y pulsos en las tarjetas.", "Shimmers and pulses on cards."),
        prefs::motion(), [this](bool value) {
            prefs::setMotion(value);
            refreshVisibleCells();
            markDirty();
        }));
    local.push_back(kit::makeToggleRow(inner, tx("Modo legible", "Readable mode"),
        tx("Oscurece fondos claros para que el texto siempre se lea.", "Darkens light cards so the text always reads."),
        prefs::readable(), [this](bool value) {
            prefs::setReadable(value);
            refreshVisibleCells();
            markDirty();
        }));

    return {
        kit::makeCard(width, tx("Comunidad", "Community"), kGlobalAccent, community),
        kit::makeCard(width, tx("En tu pantalla", "On your screen"), kGlobalAccent, local),
    };
}

void CommentCardStudioPopup::loadCard() {
    WeakRef<CommentCardStudioPopup> weak = this;
    CommentCardStore::get().fetchOwn([weak](bool ok, CardInfo const& card, std::string const& error) {
        auto self = weak.lock();
        if (!self) return;
        if (!ok) PaimonNotify::show(error.empty() ? tx("No se pudo leer tu tarjeta.", "Could not read your card.") : error,
            NotificationIcon::Warning);
        self->m_loaded = true;
        self->m_style = self->m_savedStyle = card.style;
        self->m_hasSavedCard = ok && !card.legacy && card.style.type != CardType::None;
        if (ok && !card.legacy) self->m_shareable = self->m_savedShareable = card.shareable;
        self->m_likes = card.likes;
        self->m_copies = card.copies;
        if (self->m_style.type == CardType::Thumbnail) self->fetchThumbCount();
        self->markDirty();
        self->scheduleRebuild(false);
    });
}

void CommentCardStudioPopup::setType(CardType type) {
    if (m_style.type == type) return;
    m_style.type = type;
    m_copiedFrom = 0;
    markDirty();
    scheduleRebuild(true);
    // an image type without its image asks for it right away.
    if (type == CardType::Thumbnail && m_style.levelId <= 0) promptLevel();
    if (type == CardType::Community && !m_style.usable()) pickCommunity();
    if (type == CardType::Thumbnail && m_style.levelId > 0 && m_thumbLevel != m_style.levelId) fetchThumbCount();
}

void CommentCardStudioPopup::promptLevel() {
    WeakRef<CommentCardStudioPopup> weak = this;
    auto* prompt = community::TextPromptPopup::create(tx("ID del nivel", "Level ID"), tx("Ej: 128", "E.g. 128"), 10, true,
        [weak](std::string const& text) {
            auto self = weak.lock();
            if (!self) return;
            auto level = geode::utils::numFromString<int>(text);
            if (!level || level.unwrap() <= 0) {
                PaimonNotify::show(tx("Escribe solo el numero del ID.", "Type only the ID number."), NotificationIcon::Warning);
                return;
            }
            self->setLevel(level.unwrap());
        });
    community::showOnTop(prompt);
}

void CommentCardStudioPopup::setLevel(int levelId) {
    m_style.type = CardType::Thumbnail;
    m_style.levelId = levelId;
    m_style.thumbPos = 1;
    m_copiedFrom = 0;
    fetchThumbCount();
    markDirty();
    scheduleRebuild(true);
}

void CommentCardStudioPopup::fetchThumbCount() {
    int level = m_style.levelId;
    if (level <= 0) return;
    int token = ++m_thumbToken;
    WeakRef<CommentCardStudioPopup> weak = this;
    ThumbnailAPI::get().getThumbnails(level, [weak, token, level](bool ok, std::vector<ThumbnailInfo> const& thumbs) {
        int count = ok ? static_cast<int>(thumbs.size()) : 0;
        Loader::get()->queueInMainThread([weak, token, level, count] {
            auto self = weak.lock();
            if (!self || self->m_thumbToken != token) return;
            self->m_thumbLevel = level;
            self->m_thumbCount = count;
            if (count > 0 && self->m_style.thumbPos > count) {
                self->m_style.thumbPos = 1;
                self->markDirty();
            }
            if (self->m_tab == 0) self->scheduleRebuild(true);
        });
    });
}

void CommentCardStudioPopup::pickCommunity() {
    WeakRef<CommentCardStudioPopup> weak = this;
    auto* gallery = community::CommunityBackgroundsPopup::create([weak](std::string const& id, std::string const& title) {
        auto self = weak.lock();
        if (!self || !community::isCommunityId(id)) return;
        self->m_style.type = CardType::Community;
        self->m_style.communityId = id;
        self->m_communityTitle = title;
        self->m_copiedFrom = 0;
        self->markDirty();
        self->scheduleRebuild(true);
    });
    community::showOnTop(gallery);
}

void CommentCardStudioPopup::applyCopied(CardInfo const& card) {
    m_style = card.style;
    m_copiedFrom = card.accountID;
    m_copiedName = card.username;
    m_communityTitle.clear();
    if (m_style.type == CardType::Thumbnail) fetchThumbCount();
    markDirty();
    scheduleRebuild(true);
    // copying a banner card shows your own banner: say it before it surprises anyone.
    auto message = fmt::format("{} {}. {}", tx("Copiaste la tarjeta de", "You copied the card of"), card.username,
        card.style.type == CardType::Banner ? tx("Usara tu propio banner. Guarda para aplicarla.", "It uses your own banner. Save to apply it.")
                                            : tx("Guarda para aplicarla.", "Save to apply it."));
    PaimonNotify::show(message, NotificationIcon::Success);
}

void CommentCardStudioPopup::onCopyFromPlayer() {
    WeakRef<CommentCardStudioPopup> weak = this;
    auto* prompt = community::TextPromptPopup::create(tx("Copiar tarjeta", "Copy card"), tx("Nombre en GD", "GD username"), 20, true,
        [weak](std::string const& username) {
            PaimonNotify::show(tx("Buscando tarjeta...", "Looking for the card..."), NotificationIcon::Loading);
            CommentCardStore::get().findByUsername(username, [weak](bool ok, CardInfo const& card, std::string const& error) {
                auto self = weak.lock();
                if (!self) return;
                if (!ok) {
                    PaimonNotify::show(error, NotificationIcon::Error);
                    return;
                }
                if (card.accountID == self->m_accountID) {
                    PaimonNotify::show(tx("Esa es tu propia tarjeta.", "That is your own card."), NotificationIcon::Info);
                    return;
                }
                self->applyCopied(card);
            });
        });
    community::showOnTop(prompt);
}

void CommentCardStudioPopup::onGallery() {
    WeakRef<CommentCardStudioPopup> weak = this;
    auto* gallery = CommentCardGalleryPopup::create([weak](CardInfo const& card) {
        if (auto self = weak.lock()) self->applyCopied(card);
    });
    community::showOnTop(gallery);
}

void CommentCardStudioPopup::onSurprise() {
    if (!m_loaded) return;
    m_style = randomStyle(m_rng, m_style);
    m_copiedFrom = 0;
    markDirty();
    m_previewDelay = 0.f;
    scheduleRebuild(true);
    if (m_previewCell) {
        m_previewCell->stopAllActions();
        m_previewCell->setScale(1.f);
        m_previewCell->runAction(CCSequence::create(
            CCEaseSineOut::create(CCScaleTo::create(0.08f, 1.04f)),
            CCEaseBackOut::create(CCScaleTo::create(0.22f, 1.f)),
            nullptr));
    }
}

void CommentCardStudioPopup::onSave() {
    if (m_saving || !m_loaded) return;
    if (!m_style.usable()) {
        PaimonNotify::show(m_style.type == CardType::Thumbnail ? tx("Elige un nivel para la miniatura.", "Choose a level for the thumbnail.")
            : tx("Elige un fondo de la comunidad.", "Choose a community background."), NotificationIcon::Warning);
        return;
    }
    m_saving = true;
    refreshSaveState();
    WeakRef<CommentCardStudioPopup> weak = this;
    CommentCardStore::get().save(m_style, m_shareable, m_copiedFrom, [weak](bool ok, CardInfo const& card, std::string const& error) {
        auto self = weak.lock();
        if (ok) refreshVisibleCells(ownAccountID());
        if (!self) {
            if (!ok) PaimonNotify::show(error, NotificationIcon::Error);
            return;
        }
        self->m_saving = false;
        if (!ok) {
            self->refreshSaveState();
            PaimonNotify::show(error, NotificationIcon::Error);
            return;
        }
        self->m_savedStyle = self->m_style;
        self->m_savedShareable = self->m_shareable;
        self->m_copiedFrom = 0;
        self->m_hasSavedCard = self->m_style.type != CardType::None;
        self->m_likes = card.likes;
        self->m_copies = card.copies;
        PaimonNotify::show(card.legacy
            ? tx("Tarjeta guardada en tu perfil.", "Card saved to your profile.")
            : tx("Tarjeta guardada. Ya la ven todos.", "Card saved. Everyone sees it now."), NotificationIcon::Success);
        self->m_closeConfirmed = true;
        self->onClose(nullptr);
    });
}

void CommentCardStudioPopup::onReset() {
    if (m_saving || !m_loaded) return;
    WeakRef<CommentCardStudioPopup> weak = this;
    auto* confirm = createQuickPopup(tx("Quitar tarjeta", "Remove card"),
        tx("Tus comentarios vuelven al panel oscuro clasico para todos. Tus me gusta se conservan.",
           "Your comments go back to the classic dark panel for everyone. Your likes are kept."),
        tx("Cancelar", "Cancel"), tx("Quitar", "Remove"), [weak](auto*, bool confirmed) {
            auto self = weak.lock();
            if (!confirmed || !self) return;
            self->m_saving = true;
            self->refreshSaveState();
            CommentCardStore::get().reset([weak](bool ok, std::string const& error) {
                if (ok) refreshVisibleCells(ownAccountID());
                auto self = weak.lock();
                if (!self) return;
                self->m_saving = false;
                if (!ok) {
                    self->refreshSaveState();
                    PaimonNotify::show(error, NotificationIcon::Error);
                    return;
                }
                self->m_style = self->m_savedStyle = CommentCardStyle{};
                self->m_copiedFrom = 0;
                self->m_hasSavedCard = false;
                PaimonNotify::show(tx("Tarjeta quitada.", "Card removed."), NotificationIcon::Success);
                self->markDirty();
                self->scheduleRebuild(false);
            });
        }, false);
    community::showOnTop(confirm);
}

void CommentCardStudioPopup::onClose(CCObject* sender) {
    if (m_closeConfirmed || !unsaved() || m_saving) {
        PaimonPopup::onClose(sender);
        return;
    }
    WeakRef<CommentCardStudioPopup> weak = this;
    auto* confirm = createQuickPopup(tx("Cambios sin guardar", "Unsaved changes"),
        tx("Si sales ahora se pierden los cambios de tu tarjeta.", "If you leave now your card changes are lost."),
        tx("Seguir editando", "Keep editing"), tx("Salir", "Leave"), [weak](auto*, bool leave) {
            auto self = weak.lock();
            if (!leave || !self) return;
            self->m_closeConfirmed = true;
            self->onClose(nullptr);
        }, false);
    community::showOnTop(confirm);
}

} // namespace paimon::commentcards
