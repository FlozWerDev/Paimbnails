#include "CommentCardGalleryPopup.hpp"

#include "../render/CommentCardRenderer.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <memory>

using namespace geode::prelude;

namespace paimon::commentcards {

namespace {

namespace ui = paimon::ui;
using community::tx;

constexpr float kPopupW = 440.f;
constexpr float kPopupH = 290.f;
constexpr int kPageSize = 4;
constexpr float kRowW = 410.f;
constexpr float kRowH = 40.f;
constexpr float kCardW = 300.f;
constexpr float kFirstRowY = 196.f;
constexpr float kRowStep = 44.f;

void setEnabled(CCMenuItemSpriteExtra* button, bool on) {
    if (!button) return;
    button->setEnabled(on);
    if (auto* rgba = typeinfo_cast<CCNodeRGBA*>(button->getNormalImage())) {
        rgba->setCascadeOpacityEnabled(true);
        rgba->setOpacity(on ? 255 : 90);
    }
}

void paintLike(CCSprite* icon, CCLabelBMFont* label, bool liked, int likes) {
    if (icon) icon->setColor(liked ? ccColor3B{120, 255, 140} : ccColor3B{200, 200, 210});
    if (label) {
        label->setString(std::to_string(std::max(0, likes)).c_str());
        label->setColor(liked ? ccColor3B{120, 255, 140} : ccColor3B{230, 230, 240});
    }
}

} // namespace

CommentCardGalleryPopup* CommentCardGalleryPopup::create(PickCallback onPick) {
    auto* ret = new CommentCardGalleryPopup();
    if (ret->init(std::move(onPick))) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool CommentCardGalleryPopup::init(PickCallback onPick) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    m_onPick = std::move(onPick);
    this->setID("comment-card-gallery"_spr);
    this->setTitle(tx("Galeria de tarjetas", "Card gallery"));
    this->addInfoButton(tx("Galeria de tarjetas", "Card gallery"), tx(
        "Tarjetas que otros jugadores comparten, tal como se ven en sus comentarios.\n\n"
        "<cg>Me gusta</c> suma a la lista de populares. <cy>Usar</c> la copia a tu editor: "
        "nada cambia hasta que guardes. Si la tarjeta usa un banner, se vera con el tuyo.",
        "Cards other players share, exactly as they look on their comments.\n\n"
        "<cg>Like</c> counts toward the popular list. <cy>Use</c> copies it into your editor: "
        "nothing changes until you save. A banner card shows your own banner."));

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(menu, 4);

    struct Sort { char const* id; char const* es; char const* en; };
    static constexpr Sort kSorts[] = {{"top", "Populares", "Popular"}, {"new", "Nuevas", "Newest"}};
    float x = kPopupW / 2.f - 55.f;
    for (auto const& sort : kSorts) {
        std::string id = sort.id;
        auto* button = ui::makeButton(tx(sort.es, sort.en), [this, id] {
            // the current sort reloads only when its page failed or came back empty.
            if (m_sort == id && m_list->getChildrenCount() > 0) return;
            m_sort = id;
            m_offset = 0;
            load();
        }, ui::Btn::Gray, 100.f, 0.5f, "bigFont.fnt");
        button->setPosition({x, kPopupH - 50.f});
        menu->addChild(button);
        m_sortButtons.push_back(button);
        x += 110.f;
    }

    m_prev = ui::makeButton("<", [this] {
        if (m_offset == 0) return;
        m_offset = std::max(0, m_offset - kPageSize);
        load();
    }, ui::Btn::Gray, 34.f, 0.45f);
    m_prev->setPosition({kPopupW / 2.f - 70.f, 24.f});
    menu->addChild(m_prev);
    m_next = ui::makeButton(">", [this] {
        if (!m_hasMore) return;
        m_offset += kPageSize;
        load();
    }, ui::Btn::Gray, 34.f, 0.45f);
    m_next->setPosition({kPopupW / 2.f + 70.f, 24.f});
    menu->addChild(m_next);

    m_pageLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_pageLabel->setScale(0.34f);
    m_pageLabel->setPosition({kPopupW / 2.f, 24.f});
    m_mainLayer->addChild(m_pageLabel, 4);

    m_list = CCNode::create();
    m_mainLayer->addChild(m_list, 3);

    m_status = ui::makeLabel("", kPopupW - 60.f, 0.34f, ui::palette::muted);
    m_status->setPosition({kPopupW / 2.f, kPopupH / 2.f - 10.f});
    m_mainLayer->addChild(m_status, 5);

    load();
    return true;
}

void CommentCardGalleryPopup::refreshControls() {
    static char const* const kIds[] = {"top", "new"};
    for (size_t i = 0; i < m_sortButtons.size() && i < 2; ++i) {
        ui::setButtonSkin(m_sortButtons[i], m_sort == kIds[i] ? ui::Btn::Cyan : ui::Btn::Gray);
    }
    ui::matchButtonLabels(m_sortButtons);
    setEnabled(m_prev, m_offset > 0);
    setEnabled(m_next, m_hasMore);
    int pages = std::max(1, (m_total + kPageSize - 1) / kPageSize);
    m_pageLabel->setString(m_total > 0 ? fmt::format("{} / {}", m_offset / kPageSize + 1, pages).c_str() : "");
}

void CommentCardGalleryPopup::load() {
    int token = ++m_token;
    m_list->removeAllChildren();
    m_status->setString(tx("Cargando tarjetas...", "Loading cards..."));
    m_status->setVisible(true);
    m_hasMore = false;
    refreshControls();
    setEnabled(m_prev, false);
    WeakRef<CommentCardGalleryPopup> weak = this;
    CommentCardStore::get().gallery(m_sort, m_offset, [weak, token](bool ok, GalleryPage const& page, std::string const& error) {
        auto self = weak.lock();
        if (!self || self->m_token != token) return;
        if (!ok) {
            self->m_status->setString(error.c_str());
            self->refreshControls();
            return;
        }
        self->showPage(page);
    });
}

void CommentCardGalleryPopup::showPage(GalleryPage const& page) {
    m_hasMore = page.hasMore;
    m_total = page.total;
    refreshControls();
    if (page.items.empty()) {
        m_status->setString(m_offset == 0
            ? tx("Aun nadie comparte su tarjeta. Guarda la tuya y se el primero!", "Nobody shares a card yet. Save yours and be the first!")
            : tx("No hay mas tarjetas.", "No more cards."));
        return;
    }
    m_status->setVisible(false);
    float y = kFirstRowY;
    for (auto const& card : page.items) {
        auto* row = makeRow(card);
        row->setPosition({(kPopupW - kRowW) / 2.f, y - kRowH / 2.f});
        m_list->addChild(row);
        ui::animateIn(row, 0.03f * static_cast<float>(m_list->getChildrenCount() - 1));
        y -= kRowStep;
    }
}

CCNode* CommentCardGalleryPopup::makeRow(CardInfo const& card) {
    auto* row = CCNode::create();
    row->setContentSize({kRowW, kRowH});
    row->setAnchorPoint({0.f, 0.f});

    // the card exactly as it shows on that player's comments.
    auto layout = layoutForCell({kCardW, kRowH});
    auto style = prefs::readable() ? readableStyle(card.style) : card.style;
    if (auto* node = CommentCardNode::create(style, layout.size, layout.radius, prefs::motion())) {
        node->setPosition(layout.origin);
        row->addChild(node, 0);
        if (node->needsImage()) {
            geode::Ref<CommentCardNode> nodeRef = node;
            loadCardImage(style, card.accountID, card.username, layout.size, false, [nodeRef](CCNode* image) {
                if (image) nodeRef->setImage(image);
            });
        }
    }
    auto* name = CCLabelBMFont::create(card.username.c_str(), "goldFont.fnt");
    name->setAnchorPoint({0.f, 0.5f});
    name->limitLabelWidth(kCardW - 30.f, 0.52f, 0.2f);
    name->setPosition({12.f, kRowH / 2.f + 6.f});
    row->addChild(name, 2);
    auto* copies = CCLabelBMFont::create(fmt::format("{} {}", card.copies, card.copies == 1
        ? tx("copia", "copy") : tx("copias", "copies")).c_str(), "chatFont.fnt");
    copies->setScale(0.45f);
    copies->setAnchorPoint({0.f, 0.5f});
    copies->setColor({215, 215, 225});
    copies->setPosition({12.f, kRowH / 2.f - 9.f});
    row->addChild(copies, 2);

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    row->addChild(menu, 3);

    bool own = card.accountID == ownAccountID();
    auto* face = CCNode::create();
    face->setContentSize({50.f, 24.f});
    auto* icon = CCSprite::createWithSpriteFrameName("GJ_likesIcon_001.png");
    auto* count = CCLabelBMFont::create("0", "bigFont.fnt");
    count->setScale(0.36f);
    count->setAnchorPoint({0.f, 0.5f});
    count->setPosition({24.f, 12.f});
    face->addChild(count);
    if (icon) {
        icon->setScale(0.55f);
        icon->setPosition({12.f, 12.f});
        face->addChild(icon);
    }
    paintLike(icon, count, card.liked, card.likes);

    struct LikeState {
        bool liked = false;
        int likes = 0;
        bool busy = false;
    };
    auto state = std::make_shared<LikeState>(LikeState{card.liked, card.likes, false});
    geode::Ref<CCSprite> iconRef = icon;
    geode::Ref<CCLabelBMFont> countRef = count;
    int target = card.accountID;
    auto* like = CCMenuItemExt::createSpriteExtra(face, [state, iconRef, countRef, target, own](CCMenuItemSpriteExtra*) {
        if (own) {
            PaimonNotify::show(tx("No puedes darte me gusta a ti mismo.", "You cannot like your own card."), NotificationIcon::Info);
            return;
        }
        if (state->busy) return;
        state->busy = true;
        bool next = !state->liked;
        // answer right away; the server count replaces it a moment later.
        paintLike(iconRef.data(), countRef.data(), next, state->likes + (next ? 1 : -1));
        CommentCardStore::get().like(target, next, [state, iconRef, countRef](bool ok, int likes, bool liked, std::string const& error) {
            state->busy = false;
            if (!ok) {
                paintLike(iconRef.data(), countRef.data(), state->liked, state->likes);
                PaimonNotify::show(error, NotificationIcon::Error);
                return;
            }
            state->liked = liked;
            state->likes = likes;
            paintLike(iconRef.data(), countRef.data(), liked, likes);
        });
    });
    like->setPosition({kCardW + 34.f, kRowH / 2.f});
    menu->addChild(like);

    CardInfo picked = card;
    auto* use = ui::makeButton(tx("Usar", "Use"), [this, picked] {
        auto callback = m_onPick;
        onClose(nullptr);
        if (callback) callback(picked);
    }, ui::Btn::Green, 0.f, 0.45f, "bigFont.fnt");
    use->setPosition({kRowW - 22.f, kRowH / 2.f});
    setEnabled(use, !own);
    menu->addChild(use);
    return row;
}

} // namespace paimon::commentcards
