#include "TwitchMessagePopup.hpp"

#include "../TwitchRequestFilters.hpp"
#include "../TwitchRequestManager.hpp"
#include "../TwitchRequestNotify.hpp"
#include "../services/TwitchLevelBriefCache.hpp"
#include "../services/TwitchLevelOpen.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/binding/GJDifficultySprite.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextArea.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <chrono>
#include <vector>

using namespace geode::prelude;
namespace kit = paimon::configkit;
namespace ui = paimon::ui;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

constexpr float kWidth = 420.f;
constexpr float kHeight = 290.f;
constexpr float kPad = 16.f;

std::string ageText(int64_t timestamp) {
    if (timestamp <= 0) return {};
    auto const now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    auto const diff = std::max<int64_t>(0, now - timestamp);
    if (diff < 60) return tx("ahora", "now");
    if (diff < 3600) return fmt::format(fmt::runtime(tx("hace {}m", "{}m ago")), diff / 60);
    if (diff < 86400) return fmt::format(fmt::runtime(tx("hace {}h", "{}h ago")), diff / 3600);
    return fmt::format(fmt::runtime(tx("hace {}d", "{}d ago")), diff / 86400);
}

class MoveQueuePopup final : public PaimonPopup {
public:
    static MoveQueuePopup* create(std::string currentQueue, std::function<void(std::string)> onPick) {
        auto* ret = new MoveQueuePopup();
        if (ret->init(std::move(currentQueue), std::move(onPick))) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

private:
    bool init(std::string currentQueue, std::function<void(std::string)> onPick) {
        if (!PaimonPopup::init(310.f, 230.f)) return false;
        setTitle(tx("Mover a otra cola", "Move to another queue"));
        addCorners();
        paimon::markDynamicPopup(this);

        auto names = TwitchRequestManager::get().queueNames();
        std::vector<CCNode*> rows;
        for (auto const& name : names) {
            bool const isCurrent = (name == currentQueue);
            rows.push_back(kit::makeButtonRow(
                286.f,
                name.c_str(),
                isCurrent ? tx("Cola actual", "Current queue") : tx("Mover este pedido aqui", "Move this request here"),
                isCurrent ? tx("Actual", "Current") : tx("Mover", "Move"),
                [this, name, onPick, isCurrent] {
                    if (isCurrent) return;
                    Ref<MoveQueuePopup> self = this;
                    if (onPick) onPick(name);
                    this->onClose(nullptr);
                },
                isCurrent ? ui::Btn::Gray : ui::Btn::Green));
        }
        m_scroll = kit::makeScrollStack({286.f, 174.f}, rows, 6.f);
        if (m_scroll) {
            m_scroll->setPosition({12.f, 12.f});
            m_mainLayer->addChild(m_scroll);
        }
        scheduleUpdate();
        return true;
    }

    void update(float dt) override {
        if (!kit::hasPopupAbove(this)) {
            kit::stepWheelScroll(m_scroll, m_wheelTargetY, m_wheelTargetSet, dt);
        }
    }

    bool scrollWheel(float x, float y) override {
        if (kit::hasPopupAbove(this)) return false;
        if (kit::queueWheelScroll(m_scroll, x, y, m_wheelTargetY, m_wheelTargetSet)) return true;
        return PaimonPopup::scrollWheel(x, y);
    }

    geode::ScrollLayer* m_scroll = nullptr;
    float m_wheelTargetY = 0.f;
    bool m_wheelTargetSet = false;
};

} // namespace

TwitchMessagePopup* TwitchMessagePopup::create(
    LevelRequest const& request,
    std::string levelName,
    std::string author
) {
    auto* ret = new TwitchMessagePopup();
    if (ret->init(request, std::move(levelName), std::move(author))) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

bool TwitchMessagePopup::init(
    LevelRequest const& request,
    std::string levelName,
    std::string author
) {
    if (!PaimonPopup::init(kWidth, kHeight)) return false;
    setTitle(tx("Detalles del pedido", "Request Details"));
    addCorners();
    paimon::markDynamicPopup(this);

    m_entryID = request.entryID;
    m_levelID = request.levelID;
    m_platform = request.platform;
    m_requester = request.requester;
    m_userID = request.userID;
    m_videoUrl = request.videoUrl;
    m_queue = request.queue;
    m_pinned = request.pinned;
    m_played = request.played;

    auto const content = m_mainLayer->getContentSize();
    float const inner = content.width - kPad * 2.f;
    auto const accent = platformAccent(request.platform);

    // Header card with difficulty badge, level title, author & requester metadata.
    constexpr float kHeaderH = 68.f;
    float const headerBottom = content.height - 38.f - kHeaderH;
    if (auto* card = ui::makeInset({inner, kHeaderH}, 115)) {
        card->setPosition({kPad, headerBottom});
        m_mainLayer->addChild(card);
    }

    auto const* brief = TwitchLevelBriefCache::get().peek(request.levelID);
    int const diffSpriteId = (brief && brief->found) ? brief->difficulty : 0;
    float textLeft = kPad + 10.f;
    if (auto* face = GJDifficultySprite::create(diffSpriteId, GJDifficultyName::Short)) {
        face->setScale(0.75f);
        face->setPosition({kPad + 24.f, headerBottom + kHeaderH / 2.f + 3.f});
        m_mainLayer->addChild(face, 2);
        textLeft = kPad + 48.f;
    }

    float const textRight = content.width - kPad - 10.f;
    float const textMaxW = std::max(80.f, textRight - textLeft);

    std::string titleStr = levelName.empty()
        ? fmt::format(fmt::runtime(tx("Nivel #{}", "Level #{}")), request.levelID)
        : levelName;
    if (auto* nameLbl = ui::createUnicodeLabel(titleStr, "bigFont.fnt")) {
        nameLbl->setAnchorPoint({0.f, 0.5f});
        nameLbl->setLimitLabelWidth(textMaxW - 76.f, 0.44f, 0.22f);
        nameLbl->setPosition({textLeft, headerBottom + kHeaderH - 15.f});
        m_mainLayer->addChild(nameLbl, 2);
    }

    auto* idLbl = CCLabelBMFont::create(fmt::format("ID {}", request.levelID).c_str(), "bigFont.fnt");
    idLbl->setAnchorPoint({1.f, 0.5f});
    idLbl->setColor(ui::palette::gold);
    idLbl->limitLabelWidth(72.f, 0.34f, 0.18f);
    idLbl->setPosition({textRight, headerBottom + kHeaderH - 15.f});
    m_mainLayer->addChild(idLbl, 2);

    std::string subStr;
    if (!author.empty()) subStr = std::string(tx("por ", "by ")) + author;
    if (brief && brief->found) {
        if (!subStr.empty()) subStr += "  |  ";
        if (brief->stars > 0) subStr += fmt::format("{}*", brief->stars);
        else subStr += tx("Sin rate", "Unrated");
        if (brief->platformer) subStr += tx("  |  Plataformas", "  |  Platformer");
        else subStr += fmt::format("  |  {}", lengthSlotName(brief->length));
    }
    if (subStr.empty()) subStr = tx("Cargando datos del nivel...", "Loading level data...");
    if (auto* subLbl = ui::createUnicodeLabel(subStr, "goldFont.fnt")) {
        subLbl->setAnchorPoint({0.f, 0.5f});
        subLbl->setLimitLabelWidth(textMaxW, 0.38f, 0.2f);
        subLbl->setPosition({textLeft, headerBottom + kHeaderH - 33.f});
        m_mainLayer->addChild(subLbl, 2);
    }

    std::vector<std::string> metaParts;
    std::string who = "@" + request.requester;
    if (request.platform == Platform::Web) {
        who += request.requesterVerified ? tx(" (Verif.)", " (Verified)") : tx(" (Sin verif.)", " (Unverified)");
    }
    metaParts.push_back(std::move(who));
    metaParts.push_back(platformName(request.platform));
    std::string const src = request.sourceName.empty() ? request.command : request.sourceName;
    if (!src.empty()) metaParts.push_back(src);
    metaParts.push_back(std::string(tx("Cola: ", "Queue: ")) + request.queue);
    if (auto age = ageText(request.receivedAt); !age.empty()) metaParts.push_back(std::move(age));
    if (request.percent > 0) metaParts.push_back(fmt::format("{}%", request.percent));

    std::string metaJoined;
    for (size_t i = 0; i < metaParts.size(); ++i) {
        if (i > 0) metaJoined += "  /  ";
        metaJoined += metaParts[i];
    }
    m_metaLabel = CCLabelBMFont::create(metaJoined.c_str(), "chatFont.fnt");
    m_metaLabel->setAnchorPoint({0.f, 0.5f});
    m_metaLabel->setColor(accent);
    m_metaLabel->limitLabelWidth(textMaxW, 0.44f, 0.22f);
    m_metaLabel->setPosition({textLeft, headerBottom + 12.f});
    m_mainLayer->addChild(m_metaLabel, 2);

    // Scrollable note & full chat message box.
    constexpr float kActionsBottom = 14.f;
    constexpr float kActionsHeight = 56.f;
    float const panelBottom = kActionsBottom + kActionsHeight + 8.f;
    float const panelTop = headerBottom - 8.f;
    float const panelHeight = std::max(60.f, panelTop - panelBottom);

    if (auto* panel = ui::makeInset({inner, panelHeight}, 140)) {
        panel->setPosition({kPad, panelBottom});
        m_mainLayer->addChild(panel);
    }

    std::string bodyText = requestNote(request);
    if (bodyText.empty() && !request.message.empty()) {
        bodyText = request.message;
    }
    if (bodyText.empty()) {
        bodyText = tx("El espectador no incluyo texto adicional.", "The viewer did not include extra text.");
    }
    if (!m_videoUrl.empty()) {
        bodyText += "\n\nVideo: " + m_videoUrl;
    }

    auto* text = SimpleTextArea::create(bodyText, "chatFont.fnt", 0.54f, inner - 24.f);
    text->setAnchorPoint({0.f, 1.f});
    text->setColor({255, 255, 255, 235});

    CCSize const viewSize = {inner - 12.f, panelHeight - 10.f};
    m_scroll = ScrollLayer::create(viewSize);
    if (m_scroll) {
        m_scroll->setAnchorPoint({0.f, 0.f});
        m_scroll->setPosition({kPad + 6.f, panelBottom + 5.f});
        m_mainLayer->addChild(m_scroll, 2);

        float const textHeight = std::max(viewSize.height, text->getContentSize().height + 10.f);
        m_scroll->m_contentLayer->setContentSize({viewSize.width, textHeight});
        text->setPosition({6.f, textHeight - 5.f});
        m_scroll->m_contentLayer->addChild(text);
        m_scroll->moveToTop();
    }

    // Two clean action rows with exact hitboxes.
    auto* menu = ui::makeZeroMenu("message-actions-menu");
    menu->setTouchPriority(CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
    m_mainLayer->addChild(menu, 5);

    std::vector<CCMenuItem*> row1;
    auto* playBtn = ui::makeButton(tx("Jugar", "Play"), [this] { onPlay(); }, ui::Btn::Green, 0.f, 0.54f);
    if (playBtn) { menu->addChild(playBtn); row1.push_back(playBtn); }

    auto* copyBtn = ui::makeButton(tx("Copiar ID", "Copy ID"), [this] { onCopyID(); }, ui::Btn::Cyan, 0.f, 0.54f);
    if (copyBtn) { menu->addChild(copyBtn); row1.push_back(copyBtn); }

    if (!m_videoUrl.empty()) {
        auto* vidBtn = ui::makeButton("Video", [this] { onOpenVideo(); }, ui::Btn::Blue, 0.f, 0.54f);
        if (vidBtn) { menu->addChild(vidBtn); row1.push_back(vidBtn); }
    }

    m_pinBtn = ui::makeButton(m_pinned ? tx("Desfijar", "Unpin") : tx("Fijar", "Pin"), [this] { onTogglePin(); },
        m_pinned ? ui::Btn::Cyan : ui::Btn::Gray, 0.f, 0.54f);
    if (m_pinBtn) { menu->addChild(m_pinBtn); row1.push_back(m_pinBtn); }

    auto* moveBtn = ui::makeButton(tx("Mover cola", "Move queue"), [this] { onMoveQueue(); }, ui::Btn::Gray, 0.f, 0.54f);
    if (moveBtn) { menu->addChild(moveBtn); row1.push_back(moveBtn); }

    std::vector<CCMenuItem*> row2;
    m_reviewedBtn = ui::makeButton(m_played ? tx("Marcar pendiente", "Mark pending") : tx("Marcar revisado", "Mark reviewed"),
        [this] { onToggleReviewed(); }, m_played ? ui::Btn::Gray : ui::Btn::Green, 0.f, 0.50f);
    if (m_reviewedBtn) { menu->addChild(m_reviewedBtn); row2.push_back(m_reviewedBtn); }

    auto* banUserBtn = ui::makeButton(tx("Bloquear usuario", "Block user"), [this] { onBlockUser(); }, ui::Btn::Red, 0.f, 0.50f);
    if (banUserBtn) { menu->addChild(banUserBtn); row2.push_back(banUserBtn); }

    auto* banLvlBtn = ui::makeButton(tx("Bloquear ID", "Block ID"), [this] { onBlockLevel(); }, ui::Btn::Red, 0.f, 0.50f);
    if (banLvlBtn) { menu->addChild(banLvlBtn); row2.push_back(banLvlBtn); }

    auto* delBtn = ui::makeButton(tx("Eliminar", "Delete"), [this] { onDelete(); }, ui::Btn::Red, 0.f, 0.50f);
    if (delBtn) { menu->addChild(delBtn); row2.push_back(delBtn); }

    ui::layoutButtonRow(row1, kPad, content.width - kPad, kActionsBottom + 42.f, 6.f, ui::RowAlign::Center);
    ui::layoutButtonRow(row2, kPad, content.width - kPad, kActionsBottom + 14.f, 6.f, ui::RowAlign::Center);

    scheduleUpdate();
    return true;
}

void TwitchMessagePopup::update(float dt) {
    if (!kit::hasPopupAbove(this)) {
        kit::stepWheelScroll(m_scroll, m_wheelTargetY, m_wheelTargetSet, dt);
    }
}

bool TwitchMessagePopup::scrollWheel(float x, float y) {
    if (kit::hasPopupAbove(this)) return false;
    if (kit::queueWheelScroll(m_scroll, x, y, m_wheelTargetY, m_wheelTargetSet)) return true;
    return PaimonPopup::scrollWheel(x, y);
}

void TwitchMessagePopup::onPlay() {
    auto& mgr = TwitchRequestManager::get();
    if (auto idx = mgr.indexForEntry(m_entryID)) {
        onClose(nullptr);
        playRequestAt(*idx, false);
    } else {
        PaimonNotify::show(tx("Este pedido ya no esta en la cola", "This request is no longer in the queue"), NotificationIcon::Warning);
    }
}

void TwitchMessagePopup::onCopyID() {
    if (geode::utils::clipboard::write(std::to_string(m_levelID))) {
        PaimonNotify::show(fmt::format(fmt::runtime(tx("ID {} copiada", "Copied ID {}")), m_levelID), NotificationIcon::Success);
    }
}

void TwitchMessagePopup::onOpenVideo() {
    if (!m_videoUrl.empty()) {
        geode::utils::web::openLinkInBrowser(m_videoUrl);
    }
}

void TwitchMessagePopup::refreshPinButton() {
    if (!m_pinBtn) return;
    if (auto* sprite = typeinfo_cast<ButtonSprite*>(m_pinBtn->getNormalImage())) {
        sprite->setString(m_pinned ? tx("Desfijar", "Unpin") : tx("Fijar", "Pin"));
        ui::setButtonSkin(m_pinBtn, m_pinned ? ui::Btn::Cyan : ui::Btn::Gray);
    }
}

void TwitchMessagePopup::refreshReviewedButton() {
    if (!m_reviewedBtn) return;
    if (auto* sprite = typeinfo_cast<ButtonSprite*>(m_reviewedBtn->getNormalImage())) {
        sprite->setString(m_played ? tx("Marcar pendiente", "Mark pending") : tx("Marcar revisado", "Mark reviewed"));
        ui::setButtonSkin(m_reviewedBtn, m_played ? ui::Btn::Gray : ui::Btn::Green);
    }
}

void TwitchMessagePopup::onTogglePin() {
    auto& mgr = TwitchRequestManager::get();
    auto idx = mgr.indexForEntry(m_entryID);
    if (!idx) {
        PaimonNotify::show(tx("Este pedido ya no esta en la cola", "This request is no longer in the queue"), NotificationIcon::Warning);
        return;
    }
    mgr.togglePinned(*idx);
    m_pinned = !m_pinned;
    refreshPinButton();
    PaimonNotify::show(m_pinned ? tx("Pedido fijado arriba", "Request pinned to top") : tx("Pedido desfijado", "Request unpinned"), NotificationIcon::Success);
}

void TwitchMessagePopup::onMoveQueue() {
    Ref<TwitchMessagePopup> self = this;
    auto* popup = MoveQueuePopup::create(m_queue, [self](std::string target) {
        if (!self || !self->getParent()) return;
        auto& mgr = TwitchRequestManager::get();
        auto idx = mgr.indexForEntry(self->m_entryID);
        if (!idx) return;
        auto err = mgr.moveToQueue(*idx, target);
        if (err == "duplicate") {
            PaimonNotify::show(std::string(tx("Ese nivel ya esta en ", "That level is already in ")) + target, NotificationIcon::Warning);
            return;
        }
        self->m_queue = target;
        PaimonNotify::show(std::string(tx("Movido a ", "Moved to ")) + target, NotificationIcon::Success);
    });
    kit::showAbove(popup, this);
}

void TwitchMessagePopup::onToggleReviewed() {
    auto& mgr = TwitchRequestManager::get();
    auto idx = mgr.indexForEntry(m_entryID);
    if (!idx) {
        PaimonNotify::show(tx("Este pedido ya no esta en la cola", "This request is no longer in the queue"), NotificationIcon::Warning);
        return;
    }
    m_played = !m_played;
    mgr.setReviewed(*idx, m_played);
    refreshReviewedButton();
    PaimonNotify::show(m_played ? tx("Marcado como revisado", "Marked as reviewed") : tx("Marcado como pendiente", "Marked as pending"),
        NotificationIcon::Success);
}

void TwitchMessagePopup::onBlockUser() {
    Ref<TwitchMessagePopup> self = this;
    auto* confirm = geode::createQuickPopup(
        tx("Bloquear usuario", "Block user"),
        fmt::format(fmt::runtime(tx("Bloquear a <cr>@{}</c> en {} y quitar este pedido?", "Block <cr>@{}</c> on {} and remove this request?")),
            m_requester, platformName(m_platform)),
        tx("Cancelar", "Cancel"), tx("Bloquear", "Block"),
        [self](auto*, bool confirmed) {
            if (!confirmed || !self || !self->getParent()) return;
            auto& mgr = TwitchRequestManager::get();
            mgr.blockUser(self->m_platform, self->m_requester, self->m_userID);
            if (auto idx = mgr.indexForEntry(self->m_entryID)) mgr.remove(*idx);
            PaimonNotify::show(tx("Usuario bloqueado", "User blocked"), NotificationIcon::Success);
            self->onClose(nullptr);
        },
        false
    );
    kit::showAbove(confirm, this);
}

void TwitchMessagePopup::onBlockLevel() {
    Ref<TwitchMessagePopup> self = this;
    auto* confirm = geode::createQuickPopup(
        tx("Bloquear nivel", "Block level"),
        fmt::format(fmt::runtime(tx("Bloquear el nivel <cr>ID {}</c> para que no vuelva a entrar y quitarlo?", "Block level <cr>ID {}</c> permanently and remove it?")),
            m_levelID),
        tx("Cancelar", "Cancel"), tx("Bloquear", "Block"),
        [self](auto*, bool confirmed) {
            if (!confirmed || !self || !self->getParent()) return;
            auto& mgr = TwitchRequestManager::get();
            mgr.blockLevel(self->m_levelID);
            if (auto idx = mgr.indexForEntry(self->m_entryID)) mgr.remove(*idx);
            PaimonNotify::show(tx("Nivel bloqueado", "Level blocked"), NotificationIcon::Success);
            self->onClose(nullptr);
        },
        false
    );
    kit::showAbove(confirm, this);
}

void TwitchMessagePopup::onDelete() {
    auto& mgr = TwitchRequestManager::get();
    if (auto idx = mgr.indexForEntry(m_entryID)) {
        mgr.remove(*idx);
        PaimonNotify::show(tx("Pedido eliminado", "Request removed"), NotificationIcon::Info);
    }
    onClose(nullptr);
}

} // namespace paimon::twitch
